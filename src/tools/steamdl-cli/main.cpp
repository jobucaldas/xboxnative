// SPDX-License-Identifier: GPL-3.0-or-later
// Native Linux CLI for Steam CM WebSocket and CDN content downloads,
// reusing xboxnative's pure session/wire/depot/library/ticket headers.
// Tokens, tickets, and SteamIDs are never logged or printed.
#include <curl/curl.h>
#include <fcntl.h>
#include <openssl/evp.h>
#include <poll.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>
#include <zlib.h>
#include <zstd.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "app_helpers.h"
#include "depot_select.h"
#include "host/steam_app_ticket.h"
#include "library_ops.h"
#include "qrcodegen.hpp"
#include "session_store.h"
#include "steam_cm_frame.h"
#include "steam_wire.h"
#include "vendor/lzma/LzmaDec.h"

namespace {

enum {
    EMSG_ServiceMethodCall = 151,
    EMSG_ClientHeartBeat = 703,
    EMSG_ClientGetAppOwnershipTicket = 857,
    EMSG_ClientGetAppOwnershipTicketResp = 858,
    EMSG_GetDepotKey = 5438,
    EMSG_GetDepotKeyResp = 5439,
    EMSG_PICSProductInfo = 8903,
    EMSG_PICSProductInfoResp = 8904,
    EMSG_PICSAccessToken = 8905,
    EMSG_PICSAccessTokenResp = 8906,
};

using Clock = std::chrono::steady_clock;

static double now_s() {
    return std::chrono::duration<double>(Clock::now().time_since_epoch()).count();
}

static std::string tolower_s(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

static bool all_digits(const std::string& s) {
    if (s.empty()) return false;
    for (char c : s) if (c < '0' || c > '9') return false;
    return true;
}

static std::string hex_of(const std::string& b) {
    static const char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(b.size() * 2);
    for (unsigned char c : b) {
        out.push_back(kHex[c >> 4]);
        out.push_back(kHex[c & 15]);
    }
    return out;
}

static std::string url_encode(const std::string& in) {
    static const char kHex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(in.size() * 3);
    for (unsigned char c : in) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('%');
            out.push_back(kHex[c >> 4]);
            out.push_back(kHex[c & 15]);
        }
    }
    return out;
}

static std::string base64_encode(const std::string& in) {
    static const char kTbl[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((in.size() + 2) / 3) * 4);
    for (size_t i = 0; i < in.size(); i += 3) {
        uint32_t v = static_cast<uint32_t>(static_cast<unsigned char>(in[i])) << 16;
        if (i + 1 < in.size()) v |= static_cast<uint32_t>(static_cast<unsigned char>(in[i + 1])) << 8;
        if (i + 2 < in.size()) v |= static_cast<uint32_t>(static_cast<unsigned char>(in[i + 2]));
        out.push_back(kTbl[(v >> 18) & 63]);
        out.push_back(kTbl[(v >> 12) & 63]);
        out.push_back(i + 1 < in.size() ? kTbl[(v >> 6) & 63] : '=');
        out.push_back(i + 2 < in.size() ? kTbl[v & 63] : '=');
    }
    return out;
}

static bool mkdir_p(const std::string& path) {
    if (path.empty()) return false;
    std::string cur;
    size_t i = 0;
    if (path[0] == '/') {
        cur = "/";
        i = 1;
    }
    while (i <= path.size()) {
        size_t slash = path.find('/', i);
        std::string part = path.substr(i, slash == std::string::npos ? std::string::npos : slash - i);
        if (!part.empty()) {
            if (!cur.empty() && cur.back() != '/') cur.push_back('/');
            cur += part;
            if (mkdir(cur.c_str(), 0755) != 0 && errno != EEXIST) return false;
        }
        if (slash == std::string::npos) break;
        i = slash + 1;
    }
    return true;
}

static bool write_file_atomic(const std::string& path, const void* data, size_t size, mode_t mode) {
    std::string tmp = path + ".tmp";
    int fd = open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC, mode);
    if (fd < 0) return false;
    const auto* p = static_cast<const uint8_t*>(data);
    size_t off = 0;
    while (off < size) {
        ssize_t w = write(fd, p + off, size - off);
        if (w <= 0) {
            close(fd);
            unlink(tmp.c_str());
            return false;
        }
        off += static_cast<size_t>(w);
    }
    fchmod(fd, mode);
    if (close(fd) != 0) {
        unlink(tmp.c_str());
        return false;
    }
    if (rename(tmp.c_str(), path.c_str()) != 0) {
        unlink(tmp.c_str());
        return false;
    }
    return true;
}

static bool read_file_all(const std::string& path, std::string& out) {
    out.clear();
    int fd = open(path.c_str(), O_RDONLY);
    if (fd < 0) return false;
    char buf[65536];
    for (;;) {
        ssize_t n = read(fd, buf, sizeof buf);
        if (n < 0) { close(fd); return false; }
        if (n == 0) break;
        out.append(buf, static_cast<size_t>(n));
    }
    close(fd);
    return true;
}

static bool pread_exact(int fd, uint64_t off, void* buf, size_t len) {
    auto* p = static_cast<uint8_t*>(buf);
    size_t done = 0;
    while (done < len) {
        ssize_t n = pread(fd, p + done, len - done, static_cast<off_t>(off + done));
        if (n <= 0) return false;
        done += static_cast<size_t>(n);
    }
    return true;
}

static bool pwrite_exact(int fd, uint64_t off, const void* buf, size_t len) {
    const auto* p = static_cast<const uint8_t*>(buf);
    size_t done = 0;
    while (done < len) {
        ssize_t n = pwrite(fd, p + done, len - done, static_cast<off_t>(off + done));
        if (n <= 0) return false;
        done += static_cast<size_t>(n);
    }
    return true;
}

// ---------------------------------------------------------------- crypto (OpenSSL)
struct Sha1 {
    EVP_MD_CTX* ctx = nullptr;
    Sha1() : ctx(EVP_MD_CTX_new()) {
        if (ctx) EVP_DigestInit_ex(ctx, EVP_sha1(), nullptr);
    }
    ~Sha1() {
        if (ctx) EVP_MD_CTX_free(ctx);
    }
    void upd(const void* p, size_t n) {
        if (ctx && n) EVP_DigestUpdate(ctx, p, n);
    }
    std::string fin() {
        unsigned char digest[20]{};
        unsigned int len = 0;
        if (ctx) EVP_DigestFinal_ex(ctx, digest, &len);
        return std::string(reinterpret_cast<char*>(digest), 20);
    }
};

static std::string sha1_of(const void* p, size_t n) {
    Sha1 s;
    s.upd(p, n);
    return s.fin();
}

struct AesKey {
    std::string key;
    bool init(const std::string& k) {
        if (k.size() != 32) return false;
        key = k;
        return true;
    }
    bool decrypt(const std::string& in, std::string& out) const {
        if (key.size() != 32 || in.size() < 32 || ((in.size() - 16) % 16) != 0) return false;
        unsigned char iv[16]{};
        int out_len = 0, fin_len = 0;
        EVP_CIPHER_CTX* ecb = EVP_CIPHER_CTX_new();
        if (!ecb) return false;
        bool ok = EVP_DecryptInit_ex(ecb, EVP_aes_256_ecb(), nullptr,
                                     reinterpret_cast<const unsigned char*>(key.data()), nullptr) == 1 &&
                  EVP_CIPHER_CTX_set_padding(ecb, 0) == 1 &&
                  EVP_DecryptUpdate(ecb, iv, &out_len,
                                    reinterpret_cast<const unsigned char*>(in.data()), 16) == 1 &&
                  EVP_DecryptFinal_ex(ecb, iv + out_len, &fin_len) == 1 &&
                  (out_len + fin_len) == 16;
        EVP_CIPHER_CTX_free(ecb);
        if (!ok) return false;

        EVP_CIPHER_CTX* cbc = EVP_CIPHER_CTX_new();
        if (!cbc) return false;
        const int enc_len = static_cast<int>(in.size() - 16);
        out.resize(static_cast<size_t>(enc_len + 16));
        out_len = 0;
        fin_len = 0;
        ok = EVP_DecryptInit_ex(cbc, EVP_aes_256_cbc(), nullptr,
                                reinterpret_cast<const unsigned char*>(key.data()), iv) == 1 &&
             EVP_DecryptUpdate(cbc, reinterpret_cast<unsigned char*>(&out[0]), &out_len,
                               reinterpret_cast<const unsigned char*>(in.data() + 16), enc_len) == 1 &&
             EVP_DecryptFinal_ex(cbc, reinterpret_cast<unsigned char*>(&out[0]) + out_len, &fin_len) == 1;
        EVP_CIPHER_CTX_free(cbc);
        if (!ok) return false;
        out.resize(static_cast<size_t>(out_len + fin_len));
        return true;
    }
};

// ---------------------------------------------------------------- compression (gzip, zip, VZa, VSZa)
static bool gunzip_steam(const std::string& in, std::string& out, size_t hint) {
    out.clear();
    out.resize(hint ? hint : 1024);
    z_stream s{};
    if (inflateInit2(&s, 16 + MAX_WBITS) != Z_OK) return false;
    s.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(in.data()));
    s.avail_in = static_cast<uInt>(in.size());
    for (;;) {
        if (s.total_out >= out.size()) out.resize(out.size() * 2 + 1024);
        s.next_out = reinterpret_cast<Bytef*>(&out[0]) + s.total_out;
        s.avail_out = static_cast<uInt>(out.size() - s.total_out);
        int rc = inflate(&s, Z_NO_FLUSH);
        if (rc == Z_STREAM_END) {
            out.resize(s.total_out);
            inflateEnd(&s);
            return true;
        }
        if (rc != Z_OK) {
            inflateEnd(&s);
            return false;
        }
    }
}

static void* lz_alloc(ISzAllocPtr, size_t n) { return std::malloc(n); }
static void lz_free(ISzAllocPtr, void* p) { std::free(p); }
static uint32_t rd16(const std::string& s, size_t o) {
    return static_cast<uint32_t>(static_cast<uint8_t>(s[o])) |
           (static_cast<uint32_t>(static_cast<uint8_t>(s[o + 1])) << 8);
}

static bool unzip_first(const std::string& z, std::string& out) {
    if (z.size() < 22) return false;
    size_t e = std::string::npos;
    for (size_t i = z.size() - 22 + 1; i-- > 0;) {
        if (get_u32le(z, i) == 0x06054b50u) { e = i; break; }
        if (z.size() - i > 70000) break;
    }
    if (e == std::string::npos) return false;
    size_t cd = get_u32le(z, e + 16);
    if (cd + 46 > z.size() || get_u32le(z, cd) != 0x02014b50u) return false;
    uint32_t method = rd16(z, cd + 10), csize = get_u32le(z, cd + 20), usize = get_u32le(z, cd + 24);
    size_t lo = get_u32le(z, cd + 42);
    if (lo + 30 > z.size() || get_u32le(z, lo) != 0x04034b50u) return false;
    size_t data = lo + 30 + rd16(z, lo + 26) + rd16(z, lo + 28);
    if (data + csize > z.size()) return false;
    out.resize(usize);
    if (method == 0) {
        if (csize != usize) return false;
        std::memcpy(&out[0], z.data() + data, usize);
        return true;
    }
    if (method != 8) return false;
    z_stream s{};
    if (inflateInit2(&s, -15) != Z_OK) return false;
    s.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(z.data())) + data;
    s.avail_in = csize;
    s.next_out = reinterpret_cast<Bytef*>(&out[0]);
    s.avail_out = usize;
    int rc = inflate(&s, Z_FINISH);
    bool ok = rc == Z_STREAM_END && s.total_out == usize;
    inflateEnd(&s);
    return ok;
}

static bool chunk_decompress(const std::string& d, size_t expect, std::string& out) {
    if (d.size() > 4 && std::memcmp(d.data(), "VSZa", 4) == 0) {
        if (d.size() < 8 + 15) return false;
        size_t dn = d.size() - 8 - 15;
        out.resize(expect);
        size_t r = ZSTD_decompress(&out[0], expect, d.data() + 8, dn);
        return !ZSTD_isError(r) && r == expect;
    }
    if (d.size() > 3 && std::memcmp(d.data(), "VZa", 3) == 0) {
        if (d.size() < 12 + 10) return false;
        uint32_t osz = get_u32le(d, d.size() - 6);
        if (osz != expect) return false;
        out.resize(osz);
        SizeT dl = osz, sl = d.size() - 12 - 10;
        ELzmaStatus st{};
        ISzAlloc al = {lz_alloc, lz_free};
        SRes r = LzmaDecode(reinterpret_cast<Byte*>(&out[0]), &dl,
                            reinterpret_cast<const Byte*>(d.data() + 12), &sl,
                            reinterpret_cast<const Byte*>(d.data() + 7), 5,
                            LZMA_FINISH_ANY, &st, &al);
        return r == SZ_OK && dl == osz;
    }
    if (d.size() > 2 && d[0] == 'P' && d[1] == 'K') {
        return unzip_first(d, out) && out.size() == expect;
    }
    return false;
}

// ---------------------------------------------------------------- HTTP + minimal JSON helpers
struct HttpResp {
    long status = 0;
    long eresult = 0;
    std::string body;
};

static size_t write_cb(char* ptr, size_t size, size_t nmemb, void* userdata) {
    auto* out = static_cast<std::string*>(userdata);
    out->append(ptr, size * nmemb);
    return size * nmemb;
}

static size_t hdr_cb(char* buf, size_t size, size_t nmemb, void* userdata) {
    size_t n = size * nmemb;
    auto* r = static_cast<HttpResp*>(userdata);
    std::string line(buf, n);
    if (line.size() > 11 && tolower_s(line.substr(0, 11)) == "x-eresult: ") {
        r->eresult = std::strtol(line.c_str() + 11, nullptr, 10);
    }
    return n;
}

static HttpResp http_get(CURL* curl, const std::string& url, long timeout_s = 30) {
    HttpResp r;
    curl_easy_reset(curl);
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_cb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &r.body);
    curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, hdr_cb);
    curl_easy_setopt(curl, CURLOPT_HEADERDATA, &r);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, timeout_s);
    if (curl_easy_perform(curl) == CURLE_OK) {
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &r.status);
    }
    return r;
}

static HttpResp steam_post(CURL* curl, const char* method, const std::string& proto_req) {
    HttpResp r;
    std::string url = session_store::steam_api_url("https://api.steampowered.com/", "IAuthenticationService", method);
    std::string form = session_store::steam_protobuf_form(url_encode(base64_encode(proto_req)));
    curl_easy_reset(curl);
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_POST, 1L);
    curl_easy_setopt(curl, CURLOPT_POSTFIELDS, form.c_str());
    curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, static_cast<long>(form.size()));
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_cb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &r.body);
    curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, hdr_cb);
    curl_easy_setopt(curl, CURLOPT_HEADERDATA, &r);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 20L);
    if (curl_easy_perform(curl) == CURLE_OK) {
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &r.status);
    }
    return r;
}

static bool json_extract_string(const std::string& obj, const char* key, std::string& out) {
    std::string needle = std::string("\"") + key + "\"";
    size_t p = obj.find(needle);
    if (p == std::string::npos) return false;
    p = obj.find(':', p + needle.size());
    if (p == std::string::npos) return false;
    p++;
    while (p < obj.size() && (obj[p] == ' ' || obj[p] == '\t')) p++;
    if (p >= obj.size() || obj[p] != '"') return false;
    p++;
    out.clear();
    while (p < obj.size() && obj[p] != '"') {
        if (obj[p] == '\\' && p + 1 < obj.size()) {
            p++;
            out.push_back(obj[p]);
        } else {
            out.push_back(obj[p]);
        }
        p++;
    }
    return p < obj.size();
}

static bool json_extract_int(const std::string& obj, const char* key, long& out) {
    std::string needle = std::string("\"") + key + "\"";
    size_t p = obj.find(needle);
    if (p == std::string::npos) return false;
    p = obj.find(':', p + needle.size());
    if (p == std::string::npos) return false;
    p++;
    while (p < obj.size() && (obj[p] == ' ' || obj[p] == '\t')) p++;
    char* end = nullptr;
    out = std::strtol(obj.c_str() + p, &end, 10);
    return end != obj.c_str() + p;
}

static std::vector<std::string> json_array_objects(const std::string& body, const char* key) {
    std::vector<std::string> objs;
    std::string needle = std::string("\"") + key + "\"";
    size_t p = body.find(needle);
    if (p == std::string::npos) return objs;
    p = body.find('[', p + needle.size());
    if (p == std::string::npos) return objs;
    p++;
    while (p < body.size()) {
        while (p < body.size() && (body[p] == ' ' || body[p] == '\t' || body[p] == '\r' || body[p] == '\n' || body[p] == ',')) p++;
        if (p >= body.size() || body[p] == ']') break;
        if (body[p] != '{') break;
        size_t start = p;
        int depth = 0;
        bool in_str = false;
        while (p < body.size()) {
            char c = body[p++];
            if (in_str) {
                if (c == '\\' && p < body.size()) p++;
                else if (c == '"') in_str = false;
            } else {
                if (c == '"') in_str = true;
                else if (c == '{') depth++;
                else if (c == '}') {
                    if (--depth == 0) {
                        objs.push_back(body.substr(start, p - start));
                        break;
                    }
                }
            }
        }
    }
    return objs;
}

// ---------------------------------------------------------------- PNG QR output
static void append_be32(std::vector<uint8_t>& out, uint32_t v) {
    out.push_back(static_cast<uint8_t>((v >> 24) & 0xff));
    out.push_back(static_cast<uint8_t>((v >> 16) & 0xff));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xff));
    out.push_back(static_cast<uint8_t>(v & 0xff));
}

static void append_chunk(std::vector<uint8_t>& out, const char type[4], const uint8_t* data, uint32_t len) {
    append_be32(out, len);
    size_t crc_start = out.size();
    out.insert(out.end(), type, type + 4);
    if (len) out.insert(out.end(), data, data + len);
    uLong crc = crc32(0L, Z_NULL, 0);
    crc = crc32(crc, out.data() + crc_start, static_cast<uInt>(4 + len));
    append_be32(out, static_cast<uint32_t>(crc));
}

static bool write_qr_png(const std::string& text, const std::string& path) {
    const auto qr = qrcodegen::QrCode::encodeText(text.c_str(), qrcodegen::QrCode::Ecc::MEDIUM);
    const int scale = 10, border = 4;
    const int dim = (qr.getSize() + border * 2) * scale;
    std::vector<uint8_t> raw(static_cast<size_t>(dim) * static_cast<size_t>(dim + 1), 0xff);
    for (int y = 0; y < dim; ++y) {
        uint8_t* row = raw.data() + static_cast<size_t>(y) * static_cast<size_t>(dim + 1);
        row[0] = 0;
        int my = y / scale - border;
        for (int x = 0; x < dim; ++x) {
            int mx = x / scale - border;
            bool dark = (mx >= 0 && my >= 0 && mx < qr.getSize() && my < qr.getSize() && qr.getModule(mx, my));
            row[1 + x] = dark ? 0x00 : 0xff;
        }
    }
    uLongf zlen = compressBound(static_cast<uLong>(raw.size()));
    std::vector<uint8_t> zbuf(zlen);
    if (compress2(zbuf.data(), &zlen, raw.data(), static_cast<uLong>(raw.size()), 6) != Z_OK) return false;
    zbuf.resize(zlen);
    static const uint8_t sig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    std::vector<uint8_t> png(sig, sig + 8);
    uint8_t ihdr[13]{};
    for (int i = 0; i < 4; ++i) {
        uint8_t b = static_cast<uint8_t>((dim >> (24 - i * 8)) & 0xff);
        ihdr[i] = b;
        ihdr[4 + i] = b;
    }
    ihdr[8] = 8;
    append_chunk(png, "IHDR", ihdr, sizeof(ihdr));
    append_chunk(png, "IDAT", zbuf.data(), static_cast<uint32_t>(zbuf.size()));
    append_chunk(png, "IEND", nullptr, 0);
    return write_file_atomic(path, png.data(), png.size(), 0644);
}

// ---------------------------------------------------------------- Steam CM WebSocket session
struct JobMsg {
    uint32_t emsg = 0;
    int32_t eresult = 0;
    std::string body;
};

struct CmSession {
    CURL* ws = nullptr;
    std::thread io_thread;
    std::atomic<bool> stop{false};
    std::atomic<bool> up{false};
    uint64_t steamid = 0;
    int32_t session_id = 0;
    int hb_sec = 30;
    std::atomic<uint64_t> next_job{1};

    std::mutex out_m;
    std::deque<std::string> outq;

    std::mutex jm;
    std::condition_variable jcv;
    std::map<uint64_t, std::deque<JobMsg>> jobs;

    ~CmSession() { close(); }

    bool start(const std::string& host, uint64_t sid) {
        steamid = sid;
        ws = curl_easy_init();
        if (!ws) return false;
        std::string url = "wss://" + host + "/cmsocket/";
        curl_easy_setopt(ws, CURLOPT_URL, url.c_str());
        curl_easy_setopt(ws, CURLOPT_CONNECT_ONLY, 2L);
        curl_easy_setopt(ws, CURLOPT_TIMEOUT, 15L);
        CURLcode rc = curl_easy_perform(ws);
        if (rc != CURLE_OK) {
            curl_easy_cleanup(ws);
            ws = nullptr;
            return false;
        }
        up = true;
        stop = false;
        io_thread = std::thread([this] { run_io(); });
        return true;
    }

    void close() {
        stop = true;
        up = false;
        jcv.notify_all();
        if (io_thread.joinable()) io_thread.join();
        if (ws) {
            curl_easy_cleanup(ws);
            ws = nullptr;
        }
    }

    void enqueue_frame(std::string frame) {
        std::lock_guard<std::mutex> l(out_m);
        outq.push_back(std::move(frame));
    }

    void send_raw(uint32_t emsg, const std::string& body, uint64_t job, const std::string& jobname) {
        std::string h;
        pb_fixed64(h, 1, steamid);
        pb_u(h, 2, static_cast<uint64_t>(static_cast<uint32_t>(session_id)));
        pb_fixed64(h, 10, job ? job : UINT64_MAX);
        pb_fixed64(h, 11, UINT64_MAX);
        if (!jobname.empty()) pb_s(h, 12, jobname);
        enqueue_frame(cm_build_frame(emsg, h, body));
    }

    void handle_frame(const std::string& frame) {
        std::vector<std::string> subs;
        cm_flatten(frame, subs, gunzip_steam);
        for (auto& sf : subs) {
            CmHeader h;
            if (!cm_parse_frame(sf, h)) continue;
            auto hf = pb_parse(h.headerBytes);
            JobMsg m;
            m.emsg = h.emsg;
            m.body = std::move(h.bodyBytes);
            if (auto e = pb_get(hf, 13)) m.eresult = static_cast<int32_t>(e->u);
            else m.eresult = 2;
            uint64_t tgt = UINT64_MAX;
            if (auto t = pb_get(hf, 11)) tgt = t->u;
            if (m.emsg == EMSG_ClientLogOnResponse) {
                if (auto s = pb_get(hf, 1)) steamid = s->u;
                if (auto s = pb_get(hf, 2)) session_id = static_cast<int32_t>(s->u);
                std::lock_guard<std::mutex> l(jm);
                jobs[0].push_back(std::move(m));
                jcv.notify_all();
                continue;
            }
            if (tgt == UINT64_MAX) continue;
            std::lock_guard<std::mutex> l(jm);
            auto it = jobs.find(tgt);
            if (it != jobs.end()) {
                it->second.push_back(std::move(m));
                jcv.notify_all();
            }
        }
    }

    void run_io() {
        std::string pending;
        std::string recv_buf(65536, '\0');
        double last_hb = now_s();
        while (!stop) {
            // Drain outgoing frames.
            for (;;) {
                std::string f;
                {
                    std::lock_guard<std::mutex> l(out_m);
                    if (outq.empty()) break;
                    f = std::move(outq.front());
                    outq.pop_front();
                }
                size_t off = 0;
                while (off < f.size() && !stop) {
                    size_t sent = 0;
                    CURLcode rc = curl_ws_send(ws, f.data() + off, f.size() - off, &sent, 0, CURLWS_BINARY);
                    if (rc == CURLE_OK) {
                        off += sent;
                    } else if (rc == CURLE_AGAIN) {
                        std::this_thread::sleep_for(std::chrono::milliseconds(5));
                    } else {
                        up = false;
                        jcv.notify_all();
                        return;
                    }
                }
            }
            // Receive incoming frames.
            bool got_any = false;
            for (;;) {
                size_t nread = 0;
                const curl_ws_frame* meta = nullptr;
                CURLcode rc = curl_ws_recv(ws, &recv_buf[0], recv_buf.size(), &nread, &meta);
                if (rc == CURLE_AGAIN) break;
                if (rc != CURLE_OK) {
                    up = false;
                    jcv.notify_all();
                    return;
                }
                got_any = true;
                if (meta && (meta->flags & CURLWS_CLOSE)) {
                    up = false;
                    jcv.notify_all();
                    return;
                }
                if (meta && (meta->flags & CURLWS_PING)) {
                    size_t sent = 0;
                    curl_ws_send(ws, recv_buf.data(), nread, &sent, 0, CURLWS_PONG);
                    continue;
                }
                if (nread) pending.append(recv_buf.data(), nread);
                if (meta && meta->bytesleft == 0 && !(meta->flags & CURLWS_CONT)) {
                    if (!pending.empty()) {
                        std::string full = std::move(pending);
                        pending.clear();
                        handle_frame(full);
                    }
                }
            }
            if (session_id != 0 && now_s() - last_hb >= hb_sec) {
                last_hb = now_s();
                send_raw(EMSG_ClientHeartBeat, "", 0, "");
            }
            if (!got_any) {
                curl_socket_t sock = CURL_SOCKET_BAD;
                if (curl_easy_getinfo(ws, CURLINFO_ACTIVESOCKET, &sock) == CURLE_OK && sock != CURL_SOCKET_BAD) {
                    struct pollfd pfd{};
                    pfd.fd = static_cast<int>(sock);
                    pfd.events = POLLIN;
                    poll(&pfd, 1, 20);
                } else {
                    std::this_thread::sleep_for(std::chrono::milliseconds(10));
                }
            }
        }
        up = false;
        jcv.notify_all();
    }

    uint64_t begin_job() {
        uint64_t id = next_job++;
        std::lock_guard<std::mutex> l(jm);
        jobs[id];
        return id;
    }

    void end_job(uint64_t id) {
        std::lock_guard<std::mutex> l(jm);
        jobs.erase(id);
    }

    bool wait_job(uint64_t id, int timeout_ms, JobMsg& out) {
        std::unique_lock<std::mutex> l(jm);
        bool ok = jcv.wait_for(l, std::chrono::milliseconds(timeout_ms), [&] {
            auto it = jobs.find(id);
            return (it != jobs.end() && !it->second.empty()) || (!up && id != 0);
        });
        auto it = jobs.find(id);
        if (!ok || it == jobs.end() || it->second.empty()) return false;
        out = std::move(it->second.front());
        it->second.pop_front();
        return true;
    }

    bool call(uint32_t emsg, const std::string& body, const std::string& jobname, int timeout_ms, JobMsg& out) {
        if (!up) return false;
        uint64_t id = begin_job();
        send_raw(emsg, body, id, jobname);
        bool ok = wait_job(id, timeout_ms, out);
        end_job(id);
        return ok;
    }

    bool service(const std::string& method, const std::string& body, int timeout_ms, JobMsg& out) {
        return call(EMSG_ServiceMethodCall, body, method, timeout_ms, out);
    }
};

static std::vector<std::string> fetch_cm_hosts(CURL* curl) {
    std::vector<std::string> hosts;
    HttpResp r = http_get(curl, "https://api.steampowered.com/ISteamDirectory/GetCMListForConnect/v1/?cellid=0&cmtype=websockets&format=json");
    if (r.status != 200) return hosts;
    for (const auto& obj : json_array_objects(r.body, "serverlist")) {
        std::string realm, endpoint;
        json_extract_string(obj, "realm", realm);
        if (!realm.empty() && realm != "steamglobal") continue;
        if (json_extract_string(obj, "endpoint", endpoint) && !endpoint.empty()) {
            hosts.push_back(endpoint);
        }
    }
    return hosts;
}

static bool load_session_refresh(const std::string& state_dir, std::string& refresh, uint64_t& steamid) {
    std::string text;
    if (!read_file_all(state_dir + "/steam_session.bin", text)) return false;
    std::string access;
    if (!app_helpers::parse_token_pair(text, refresh, access)) return false;
    std::string sub = app_helpers::jwt_sub(refresh);
    if (sub.empty()) return false;
    steamid = std::strtoull(sub.c_str(), nullptr, 10);
    return steamid != 0;
}

static std::unique_ptr<CmSession> cm_logon(const std::string& state_dir) {
    std::string refresh;
    uint64_t sid = 0;
    if (!load_session_refresh(state_dir, refresh, sid)) {
        std::fprintf(stderr, "session missing or invalid in %s\n", state_dir.c_str());
        return nullptr;
    }
    CURL* curl = curl_easy_init();
    if (!curl) return nullptr;
    auto hosts = fetch_cm_hosts(curl);
    curl_easy_cleanup(curl);
    if (hosts.empty()) {
        std::fprintf(stderr, "GetCMListForConnect failed\n");
        return nullptr;
    }
    for (size_t i = 0; i < hosts.size() && i < 6; ++i) {
        auto s = std::make_unique<CmSession>();
        if (!s->start(hosts[i], sid)) continue;
        std::string body;
        pb_u(body, 1, SteamClientProtocolVersion);
        pb_u(body, 3, 0);
        pb_s(body, 6, "english");
        pb_u(body, 7, 20);
        pb_u(body, 8, 1);
        pb_u(body, 33, 2);
        pb_u(body, 102, 1);
        pb_s(body, 108, refresh);
        std::string h;
        pb_fixed64(h, 1, sid);
        pb_u(h, 2, 0);
        pb_fixed64(h, 10, UINT64_MAX);
        pb_fixed64(h, 11, UINT64_MAX);
        s->enqueue_frame(cm_build_frame(EMSG_ClientLogon, h, body));
        JobMsg m;
        if (!s->wait_job(0, 12000, m)) {
            s->close();
            continue;
        }
        auto f = pb_parse(m.body);
        int er = pb_get(f, 1) ? static_cast<int>(pb_get(f, 1)->u) : 2;
        if (auto hb = pb_get(f, 3)) s->hb_sec = std::max(5, static_cast<int>(hb->u));
        if (er == 1) return s;
        std::fprintf(stderr, "CM logon refused eresult=%d\n", er);
        s->close();
        if (er == 15 || er == 5 || er == 84 || er == 63 || er == 65 || er == 18 || er == 50 || er == 43) {
            return nullptr;
        }
    }
    return nullptr;
}

// ---------------------------------------------------------------- CDN / manifest / download
struct CdnServer {
    std::string host;
    long load = 0;
};

static std::vector<CdnServer> fetch_cdn_servers(CURL* curl) {
    std::vector<CdnServer> out;
    HttpResp r = http_get(curl, "https://api.steampowered.com/IContentServerDirectoryService/GetServersForSteamPipe/v1/?cell_id=0&max_servers=20&format=json");
    if (r.status != 200) return out;
    for (const auto& obj : json_array_objects(r.body, "servers")) {
        std::string type, https, host;
        json_extract_string(obj, "type", type);
        if (type != "CDN" && type != "SteamCache") continue;
        if (obj.find("\"allowed_app_ids\"") != std::string::npos) continue;
        json_extract_string(obj, "https_support", https);
        if (https == "none") continue;
        if (!json_extract_string(obj, "host", host) || host.empty()) continue;
        long load = 0;
        json_extract_int(obj, "weighted_load", load);
        out.push_back({host, load});
    }
    std::stable_sort(out.begin(), out.end(), [](const CdnServer& a, const CdnServer& b) { return a.load < b.load; });
    return out;
}

struct ChunkInfo {
    std::string sha;
    uint32_t cb_orig = 0;
    uint32_t cb_comp = 0;
    uint64_t off = 0;
};

struct DlFile {
    std::string path;
    std::string full_path;
    uint64_t size = 0;
    uint32_t flags = 0;
    std::string sha;
    std::string link;
    std::vector<ChunkInfo> chunks;
    std::atomic<int> remaining{0};
};

static bool parse_manifest(const std::string& raw, const AesKey& key,
                           std::vector<std::unique_ptr<DlFile>>& files,
                           bool& enc_names, uint64_t& total_bytes) {
    size_t i = 0;
    enc_names = false;
    total_bytes = 0;
    while (i + 4 <= raw.size()) {
        uint32_t magic = get_u32le(raw, i);
        i += 4;
        if (magic == 0x32C415ABu) break;
        if (i + 4 > raw.size()) return false;
        uint32_t len = get_u32le(raw, i);
        i += 4;
        if (i + len > raw.size()) return false;
        std::string sec = raw.substr(i, len);
        i += len;
        if (magic == 0x1F4812BEu) {
            auto m = pb_parse(sec);
            if (auto e = pb_get(m, 4)) enc_names = e->u != 0;
        } else if (magic == 0x71F617D0u) {
            for (auto& mf : pb_parse(sec)) {
                if (mf.f != 1) continue;
                auto d = std::make_unique<DlFile>();
                for (auto& x : pb_parse(mf.s)) {
                    if (x.f == 1) d->path = x.s;
                    else if (x.f == 2) d->size = x.u;
                    else if (x.f == 3) d->flags = static_cast<uint32_t>(x.u);
                    else if (x.f == 5) d->sha = x.s;
                    else if (x.f == 7) d->link = x.s;
                    else if (x.f == 6) {
                        ChunkInfo c;
                        for (auto& y : pb_parse(x.s)) {
                            if (y.f == 1) c.sha = y.s;
                            else if (y.f == 3) c.off = y.u;
                            else if (y.f == 4) c.cb_orig = static_cast<uint32_t>(y.u);
                            else if (y.f == 5) c.cb_comp = static_cast<uint32_t>(y.u);
                        }
                        d->chunks.push_back(c);
                    }
                }
                files.push_back(std::move(d));
            }
        }
    }
    if (enc_names) {
        for (auto& f : files) {
            std::string p;
            if (!key.decrypt(app_helpers::unb64url(f->path), p)) return false;
            size_t z = p.find('\0');
            f->path = p.substr(0, z);
        }
    }
    for (auto& f : files) total_bytes += f->size;
    return true;
}

static std::string pics_appinfo(CmSession& cm, uint32_t appid) {
    uint64_t token = 0;
    JobMsg m;
    {
        std::string b;
        pb_u(b, 2, appid);
        if (cm.call(EMSG_PICSAccessToken, b, "", 15000, m) && m.emsg == EMSG_PICSAccessTokenResp) {
            for (auto& f : pb_parse(m.body)) {
                if (f.f == 3) {
                    for (auto& x : pb_parse(f.s)) {
                        if (x.f == 2) token = x.u;
                    }
                }
            }
        }
    }
    std::string app_buf;
    std::string req;
    std::string a;
    pb_u(a, 1, appid);
    if (token) pb_u(a, 2, token);
    pb_s(req, 2, a);
    uint64_t id = cm.begin_job();
    cm.send_raw(EMSG_PICSProductInfo, req, id, "");
    for (int guard = 0; guard < 20; ++guard) {
        if (!cm.wait_job(id, 20000, m)) break;
        bool pending = false;
        for (auto& f : pb_parse(m.body)) {
            if (f.f == 1) {
                uint32_t aid = 0;
                std::string buf;
                for (auto& x : pb_parse(f.s)) {
                    if (x.f == 1) aid = static_cast<uint32_t>(x.u);
                    else if (x.f == 5) buf = x.s;
                }
                if (aid == appid) app_buf = std::move(buf);
            } else if (f.f == 6) {
                pending = f.u != 0;
            }
        }
        if (!pending) break;
    }
    cm.end_job(id);
    return app_buf;
}

static bool safe_rel_path(std::string rel, std::string& out) {
    for (char& c : rel) if (c == '\\') c = '/';
    while (!rel.empty() && rel[0] == '/') rel.erase(0, 1);
    if (rel.empty()) return false;
    size_t i = 0;
    while (i <= rel.size()) {
        size_t slash = rel.find('/', i);
        std::string seg = rel.substr(i, slash == std::string::npos ? std::string::npos : slash - i);
        if (seg == "..") return false;
        if (slash == std::string::npos) break;
        i = slash + 1;
    }
    out = std::move(rel);
    return true;
}

// ---------------------------------------------------------------- Subcommands
static int cmd_qr_login(const std::string& state_dir) {
    if (!mkdir_p(state_dir)) {
        std::fprintf(stderr, "cannot create %s\n", state_dir.c_str());
        return 1;
    }
    chmod(state_dir.c_str(), 0700);
    CURL* curl = curl_easy_init();
    if (!curl) return 1;
    session_store::QrSession q;
    HttpResp begin = steam_post(curl, "BeginAuthSessionViaQR", session_store::build_begin_qr_request());
    if (begin.status != 200 || begin.eresult != 1 || !session_store::parse_begin_qr_response(begin.body, q)) {
        std::fprintf(stderr, "QR_BEGIN_FAIL status=%ld eresult=%ld\n", begin.status, begin.eresult);
        curl_easy_cleanup(curl);
        return 1;
    }
    std::string png = state_dir + "/qr.png";
    if (!write_qr_png(q.url, png)) {
        std::fprintf(stderr, "QR_PNG_FAIL\n");
        curl_easy_cleanup(curl);
        return 1;
    }
    std::printf("QR_PNG_OK %s\n", png.c_str());
    std::fflush(stdout);
    bool scanned = false;
    auto deadline = Clock::now() + std::chrono::minutes(10);
    while (Clock::now() < deadline) {
        int sleep_ms = std::clamp(static_cast<int>(q.interval * 1000.0f), 2000, 10000);
        std::this_thread::sleep_for(std::chrono::milliseconds(sleep_ms));
        HttpResp poll = steam_post(curl, "PollAuthSessionStatus",
                                   session_store::build_poll_qr_request(q.clientId, q.requestId));
        if (poll.status != 200 || poll.eresult != 1) {
            if (session_store::is_transient_http_error(static_cast<int>(poll.status))) continue;
            std::fprintf(stderr, "QR_AUTH_FAIL status=%ld eresult=%ld\n", poll.status, poll.eresult);
            curl_easy_cleanup(curl);
            return 1;
        }
        std::string refresh, access;
        auto out = session_store::parse_poll_qr_response(poll.body, q, refresh, access);
        if (out.urlRotated) {
            write_qr_png(q.url, png);
            std::printf("QR_ROTATED %s\n", png.c_str());
            std::fflush(stdout);
        }
        if (out.result == session_store::PollResult::scanned && !scanned) {
            scanned = true;
            std::printf("QR_SCANNED\n");
            std::fflush(stdout);
        }
        if (out.result == session_store::PollResult::ok) {
            std::string pair = session_store::format_token_pair(refresh, access);
            if (!write_file_atomic(state_dir + "/steam_session.bin", pair.data(), pair.size(), 0600)) {
                std::fprintf(stderr, "QR_SAVE_FAIL\n");
                curl_easy_cleanup(curl);
                return 1;
            }
            std::printf("QR_AUTH_OK\n");
            curl_easy_cleanup(curl);
            return 0;
        }
        if (out.result == session_store::PollResult::fail) {
            std::fprintf(stderr, "QR_AUTH_FAIL\n");
            curl_easy_cleanup(curl);
            return 1;
        }
    }
    std::fprintf(stderr, "QR_TIMEOUT\n");
    curl_easy_cleanup(curl);
    return 1;
}

static int cmd_list_owned(const std::string& state_dir) {
    auto cm = cm_logon(state_dir);
    if (!cm) return 1;
    JobMsg m;
    if (!cm->service("Player.GetOwnedGames#1", library_ops::build_owned_games_cm_request(cm->steamid), 30000, m)) {
        std::fprintf(stderr, "Player.GetOwnedGames timed out\n");
        return 1;
    }
    if (m.eresult != 1) {
        std::fprintf(stderr, "Player.GetOwnedGames eresult=%d\n", m.eresult);
        return 1;
    }
    uint32_t count = 0;
    std::vector<library_ops::OwnedGame> games;
    library_ops::parse_owned_games_cm_response(m.body, count, games);
    std::stable_sort(games.begin(), games.end(), [](const auto& a, const auto& b) {
        return a.appid < b.appid;
    });
    for (const auto& g : games) {
        std::string name = g.name;
        for (char& c : name) if (c == '\t' || c == '\r' || c == '\n') c = ' ';
        std::printf("%u\t%u\t%s\n", g.appid, g.playtime, name.c_str());
    }
    std::fprintf(stderr, "OWNED_COUNT %u\n", count);
    return 0;
}

static int cmd_app_ticket(const std::string& state_dir, uint32_t appid, const std::string& out_file) {
    auto cm = cm_logon(state_dir);
    if (!cm) return 1;
    std::string body;
    pb_u(body, 1, appid);
    JobMsg m;
    if (!cm->call(EMSG_ClientGetAppOwnershipTicket, body, "", 15000, m) || m.emsg != EMSG_ClientGetAppOwnershipTicketResp) {
        std::fprintf(stderr, "ticket request failed\n");
        return 1;
    }
    uint64_t eresult = 2, app = 0;
    std::string bytes;
    for (auto& f : pb_parse(m.body)) {
        if (f.f == 1) eresult = f.u;
        else if (f.f == 2) app = f.u;
        else if (f.f == 3) bytes = f.s;
    }
    steam_app_ticket::Layout layout;
    if (eresult != 1 || app != appid || !steam_app_ticket::parse(bytes, layout) ||
        layout.appid != appid || layout.steamid != cm->steamid) {
        std::fprintf(stderr, "ticket refused eresult=%llu\n", static_cast<unsigned long long>(eresult));
        return 1;
    }
    if (!write_file_atomic(out_file, bytes.data(), bytes.size(), 0600)) {
        std::fprintf(stderr, "failed writing ticket file\n");
        return 1;
    }
    std::printf("APP_TICKET_OK appid=%u bytes=%zu\n", appid, bytes.size());
    return 0;
}

struct DlCtx {
    uint32_t depot = 0;
    std::string depot_key;
    std::vector<CdnServer> servers;
    std::vector<std::unique_ptr<DlFile>>* files = nullptr;
    std::vector<std::pair<int, int>> tasks;
    std::atomic<size_t> next{0};
    std::atomic<uint64_t> done_bytes{0};
    std::atomic<int> files_done{0};
    std::atomic<int> fatal{0};
    std::mutex err_m;
    std::string first_err;
};

static void dl_worker(DlCtx* cx, int wid) {
    AesKey key;
    if (!key.init(cx->depot_key)) {
        cx->fatal = 1;
        std::lock_guard<std::mutex> l(cx->err_m);
        if (cx->first_err.empty()) cx->first_err = "AES init failed";
        return;
    }
    CURL* curl = curl_easy_init();
    if (!curl) {
        cx->fatal = 1;
        return;
    }
    int open_fi = -1;
    int fd = -1;
    for (;;) {
        if (cx->fatal) break;
        size_t t = cx->next++;
        if (t >= cx->tasks.size()) break;
        int fi = cx->tasks[t].first;
        int ci = cx->tasks[t].second;
        DlFile& f = *(*cx->files)[fi];
        ChunkInfo& c = f.chunks[ci];
        std::string plain, err, hexsha = hex_of(c.sha);
        bool ok = false;
        for (int attempt = 0; attempt < 6 && !ok; ++attempt) {
            const auto& s = cx->servers[(wid + attempt) % cx->servers.size()];
            std::string url = "https://" + s.host + "/depot/" + std::to_string(cx->depot) + "/chunk/" + hexsha;
            HttpResp resp = http_get(curl, url, 30);
            if (resp.status != 200) {
                err = s.host + ": HTTP " + std::to_string(resp.status);
                if (attempt) std::this_thread::sleep_for(std::chrono::milliseconds(300 * attempt));
                continue;
            }
            std::string dec;
            if (!key.decrypt(resp.body, dec)) { err = "decrypt failed"; continue; }
            if (!chunk_decompress(dec, c.cb_orig, plain)) { err = "decompress failed"; continue; }
            if (sha1_of(plain.data(), plain.size()) != c.sha) { err = "chunk SHA1 mismatch"; continue; }
            ok = true;
        }
        if (!ok) {
            cx->fatal = 1;
            std::lock_guard<std::mutex> l(cx->err_m);
            if (cx->first_err.empty()) cx->first_err = f.path + ": " + err;
            break;
        }
        if (open_fi != fi) {
            if (fd >= 0) close(fd);
            fd = open(f.full_path.c_str(), O_RDWR);
            open_fi = fi;
        }
        if (fd < 0 || !pwrite_exact(fd, c.off, plain.data(), plain.size())) {
            cx->fatal = 1;
            std::lock_guard<std::mutex> l(cx->err_m);
            if (cx->first_err.empty()) cx->first_err = "write failed: " + f.path;
            break;
        }
        cx->done_bytes += c.cb_orig;
        if (--f.remaining == 0) cx->files_done++;
    }
    if (fd >= 0) close(fd);
    curl_easy_cleanup(curl);
}

static int cmd_download(const std::string& state_dir, uint32_t appid, const std::string& dest_dir) {
    const char* dry_env = std::getenv("STEAMDL_DRY_RUN");
    const bool dry_run = dry_env && dry_env[0] == '1';
    auto cm = cm_logon(state_dir);
    if (!cm) return 1;

    std::string app_buf = pics_appinfo(*cm, appid);
    if (app_buf.empty()) {
        std::fprintf(stderr, "no product info for app %u\n", appid);
        return 1;
    }
    while (!app_buf.empty() && app_buf.back() == 0) app_buf.pop_back();
    Vdf root;
    if (!vdf_parse(app_buf, root)) {
        std::fprintf(stderr, "failed parsing product info\n");
        return 1;
    }
    const Vdf* ai = root.get("appinfo");
    if (!ai) ai = &root;
    std::string name = ai->str({"common", "name"}, "App " + std::to_string(appid));
    std::string build = ai->str({"depots", "branches", "public", "buildid"}, "?");
    std::vector<depot_select::Depot> listed;
    if (const Vdf* dv = ai->get("depots")) {
        for (size_t i = 0; i < dv->keys.size(); ++i) {
            if (!all_digits(dv->keys[i])) continue;
            const Vdf& d = dv->kids[i];
            if (!d.obj) continue;
            depot_select::Depot x;
            x.id = static_cast<uint32_t>(std::strtoul(dv->keys[i].c_str(), nullptr, 10));
            x.oslist = d.str({"config", "oslist"});
            x.osarch = d.str({"config", "osarch"});
            x.language = tolower_s(d.str({"config", "language"}));
            x.lowviolence = d.str({"config", "lowviolence"}) == "1";
            x.dlc = d.get("dlcappid") != nullptr;
            x.sharedFrom = d.str({"depotfromapp"});
            if (const Vdf* pm = d.at({"manifests", "public"})) x.gid = pm->obj ? pm->str({"gid"}) : pm->val;
            listed.push_back(x);
        }
    }
    auto deps = depot_select::choose(listed, nullptr);
    if (deps.empty()) {
        std::fprintf(stderr, "no downloadable Windows depot for app %u\n", appid);
        return 1;
    }
    CURL* curl = curl_easy_init();
    if (!curl) return 1;
    auto servers = fetch_cdn_servers(curl);
    if (servers.empty()) {
        curl_easy_cleanup(curl);
        std::fprintf(stderr, "no Steam content servers available\n");
        return 1;
    }

    struct Prep {
        uint32_t depot = 0;
        std::string key;
        std::vector<std::unique_ptr<DlFile>> files;
        uint64_t bytes = 0;
    };
    std::vector<Prep> preps;
    for (const auto& d : deps) {
        std::string kb;
        pb_u(kb, 1, d.id);
        pb_u(kb, 2, appid);
        JobMsg km;
        if (!cm->call(EMSG_GetDepotKey, kb, "", 15000, km)) {
            curl_easy_cleanup(curl);
            std::fprintf(stderr, "depot %u key timeout\n", d.id);
            return 1;
        }
        auto kf = pb_parse(km.body);
        int ker = pb_get(kf, 1) ? static_cast<int>(pb_get(kf, 1)->u) : 2;
        auto kk = pb_get(kf, 3);
        if (ker != 1 || !kk || kk->s.size() != 32) {
            std::fprintf(stderr, "depot %u skipped (key refused eresult=%d)\n", d.id, ker);
            continue;
        }
        std::string rb;
        pb_u(rb, 1, appid);
        pb_u(rb, 2, d.id);
        pb_u(rb, 3, std::strtoull(d.gid.c_str(), nullptr, 10));
        pb_s(rb, 4, "public");
        JobMsg rm;
        if (!cm->service("ContentServerDirectory.GetManifestRequestCode#1", rb, 15000, rm) || rm.eresult != 1) {
            std::fprintf(stderr, "depot %u skipped (manifest code eresult=%d)\n", d.id, rm.eresult);
            continue;
        }
        uint64_t code = 0;
        for (auto& f : pb_parse(rm.body)) if (f.f == 1) code = f.u;
        HttpResp mresp;
        bool got = false;
        for (size_t si = 0; si < servers.size() && si < 4 && !got; ++si) {
            std::string url = "https://" + servers[si].host + "/depot/" + std::to_string(d.id) +
                              "/manifest/" + d.gid + "/5/" + std::to_string(code);
            mresp = http_get(curl, url, 30);
            got = (mresp.status == 200);
        }
        if (!got) {
            curl_easy_cleanup(curl);
            std::fprintf(stderr, "depot %u manifest download failed\n", d.id);
            return 1;
        }
        std::string raw;
        if (!unzip_first(mresp.body, raw)) {
            curl_easy_cleanup(curl);
            std::fprintf(stderr, "depot %u manifest unzip failed\n", d.id);
            return 1;
        }
        Prep p;
        p.depot = d.id;
        p.key = kk->s;
        AesKey ak;
        bool enc = false;
        if (!ak.init(p.key) || !parse_manifest(raw, ak, p.files, enc, p.bytes)) {
            curl_easy_cleanup(curl);
            std::fprintf(stderr, "depot %u manifest parse failed\n", d.id);
            return 1;
        }
        std::printf("DEPOT %u files=%zu bytes=%llu\n", p.depot, p.files.size(),
                    static_cast<unsigned long long>(p.bytes));
        preps.push_back(std::move(p));
    }
    curl_easy_cleanup(curl);
    if (preps.empty()) {
        std::fprintf(stderr, "no licensed Windows depots granted for app %u\n", appid);
        return 1;
    }

    uint64_t total = 0;
    int total_files = 0;
    for (const auto& p : preps) {
        total += p.bytes;
        for (const auto& f : p.files) if (!(f->flags & 64) && f->link.empty()) total_files++;
    }
    std::printf("PLAN appid=%u build=%s depots=%zu files=%d bytes=%llu name=%s\n",
                appid, build.c_str(), preps.size(), total_files,
                static_cast<unsigned long long>(total), name.c_str());
    std::fflush(stdout);
    if (dry_run) return 0;

    if (!mkdir_p(dest_dir)) {
        std::fprintf(stderr, "cannot create %s\n", dest_dir.c_str());
        return 1;
    }
    struct statvfs vfs{};
    if (statvfs(dest_dir.c_str(), &vfs) == 0) {
        uint64_t avail = static_cast<uint64_t>(vfs.f_bavail) * static_cast<uint64_t>(vfs.f_frsize);
        if (avail < total + (100ull << 20)) {
            std::fprintf(stderr, "insufficient free space: need=%llu avail=%llu\n",
                         static_cast<unsigned long long>(total), static_cast<unsigned long long>(avail));
            return 1;
        }
    }

    double t0 = now_s();
    for (auto& p : preps) {
        DlCtx cx;
        cx.depot = p.depot;
        cx.depot_key = p.key;
        cx.servers = servers;
        cx.files = &p.files;

        for (size_t fi = 0; fi < p.files.size(); ++fi) {
            DlFile& f = *p.files[fi];
            std::string rel;
            if (!safe_rel_path(f.path, rel)) {
                f.path.clear();
                continue;
            }
            f.path = rel;
            f.full_path = dest_dir + "/" + rel;
            if (f.flags & 64) {
                mkdir_p(f.full_path);
                continue;
            }
            if (!f.link.empty()) continue;
            size_t sl = f.full_path.find_last_of('/');
            if (sl != std::string::npos && !mkdir_p(f.full_path.substr(0, sl))) {
                std::fprintf(stderr, "cannot create parent dir for %s\n", rel.c_str());
                return 1;
            }
            struct stat st{};
            bool existed = (stat(f.full_path.c_str(), &st) == 0);
            int fd = open(f.full_path.c_str(), O_RDWR | O_CREAT, 0644);
            if (fd < 0) {
                std::fprintf(stderr, "cannot open %s\n", rel.c_str());
                return 1;
            }
            if (!existed || static_cast<uint64_t>(st.st_size) != f.size) {
                if (ftruncate(fd, static_cast<off_t>(f.size)) != 0) {
                    close(fd);
                    std::fprintf(stderr, "ftruncate failed for %s\n", rel.c_str());
                    return 1;
                }
            }
            int rem = 0;
            std::string buf;
            for (size_t ci = 0; ci < f.chunks.size(); ++ci) {
                const auto& c = f.chunks[ci];
                bool valid = false;
                if (existed && static_cast<uint64_t>(st.st_size) == f.size) {
                    buf.resize(c.cb_orig);
                    if (pread_exact(fd, c.off, &buf[0], c.cb_orig) && sha1_of(buf.data(), buf.size()) == c.sha) {
                        valid = true;
                        cx.done_bytes += c.cb_orig;
                    }
                }
                if (!valid) {
                    cx.tasks.emplace_back(static_cast<int>(fi), static_cast<int>(ci));
                    rem++;
                }
            }
            close(fd);
            f.remaining = rem;
            if (rem == 0 && f.size) cx.files_done++;
        }

        int nw = static_cast<int>(std::min<size_t>(8, std::max<size_t>(1, cx.tasks.size())));
        std::vector<std::thread> workers;
        for (int i = 0; i < nw; ++i) workers.emplace_back(dl_worker, &cx, i);
        for (auto& w : workers) w.join();
        if (cx.fatal) {
            std::fprintf(stderr, "depot %u failed: %s\n", p.depot, cx.first_err.c_str());
            return 1;
        }
    }

    int ok_files = 0, bad_files = 0;
    uint64_t ok_bytes = 0;
    std::string buf(4u << 20, '\0');
    for (const auto& p : preps) {
        for (const auto& fp : p.files) {
            const DlFile& f = *fp;
            if ((f.flags & 64) || !f.link.empty() || f.path.empty()) continue;
            if (f.size == 0) { ok_files++; continue; }
            int fd = open(f.full_path.c_str(), O_RDONLY);
            bool ok = false;
            if (fd >= 0) {
                Sha1 s;
                uint64_t left = f.size;
                ok = true;
                while (left) {
                    size_t want = static_cast<size_t>(std::min<uint64_t>(left, buf.size()));
                    ssize_t n = read(fd, &buf[0], want);
                    if (n <= 0) { ok = false; break; }
                    s.upd(buf.data(), static_cast<size_t>(n));
                    left -= static_cast<uint64_t>(n);
                }
                close(fd);
                if (ok) ok = (s.fin() == f.sha);
            }
            if (ok) { ok_files++; ok_bytes += f.size; }
            else { bad_files++; std::fprintf(stderr, "VERIFY_FAIL %s\n", f.path.c_str()); }
        }
    }
    if (bad_files) {
        std::fprintf(stderr, "VERIFY_FAILED bad=%d\n", bad_files);
        return 1;
    }
    std::printf("DOWNLOAD_OK appid=%u files=%d bytes=%llu secs=%.1f\n",
                appid, ok_files, static_cast<unsigned long long>(ok_bytes), now_s() - t0);
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 3) {
        std::fprintf(stderr,
                     "usage:\n"
                     "  steamdl-cli qr-login <state-dir>\n"
                     "  steamdl-cli list-owned <state-dir>\n"
                     "  steamdl-cli download <state-dir> <appid> <dest-dir>\n"
                     "  steamdl-cli app-ticket <state-dir> <appid> <out-file>\n");
        return 2;
    }
    curl_global_init(CURL_GLOBAL_DEFAULT);
    std::string cmd = argv[1];
    std::string state_dir = argv[2];
    int rc = 2;
    if (cmd == "qr-login" && argc == 3) {
        rc = cmd_qr_login(state_dir);
    } else if (cmd == "list-owned" && argc == 3) {
        rc = cmd_list_owned(state_dir);
    } else if (cmd == "download" && argc == 5) {
        rc = cmd_download(state_dir, static_cast<uint32_t>(std::strtoul(argv[3], nullptr, 10)), argv[4]);
    } else if (cmd == "app-ticket" && argc == 5) {
        rc = cmd_app_ticket(state_dir, static_cast<uint32_t>(std::strtoul(argv[3], nullptr, 10)), argv[4]);
    } else {
        std::fprintf(stderr, "invalid arguments\n");
    }
    curl_global_cleanup();
    return rc;
}
