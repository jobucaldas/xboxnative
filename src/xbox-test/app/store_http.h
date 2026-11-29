// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Shared pieces for the Epic / GOG / Amazon store clients: store and session
// types, the injected HTTP transport, URL/base64/hex/SHA-256 helpers and a
// compact strict JSON parser.  Pure C++17; the only platform code is the
// random source.  Transport is injected (HttpFn) so the protocol code runs the
// same under test, in the launcher, and off-device.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <initializer_list>
#include <random>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>
#ifdef _WIN32
#include <windows.h>
#include <bcrypt.h>
#else
#include <cstdio>
#endif

namespace store {

enum class StoreKind : uint8_t { Steam = 0, Epic = 1, Gog = 2, Amazon = 3 };

inline const char* store_id(StoreKind k) {
    switch (k) {
    case StoreKind::Steam: return "steam";
    case StoreKind::Epic: return "epic";
    case StoreKind::Gog: return "gog";
    case StoreKind::Amazon: return "amazon";
    }
    return "steam";
}

inline const char* store_label(StoreKind k) {
    switch (k) {
    case StoreKind::Steam: return "Steam";
    case StoreKind::Epic: return "Epic Games";
    case StoreKind::Gog: return "GOG";
    case StoreKind::Amazon: return "Amazon Games";
    }
    return "Steam";
}

inline bool store_from_id(std::string_view id, StoreKind& out) {
    for (StoreKind k : {StoreKind::Steam, StoreKind::Epic, StoreKind::Gog, StoreKind::Amazon})
        if (id == store_id(k)) { out = k; return true; }
    return false;
}

struct StoreGame {
    StoreKind store = StoreKind::Steam;
    std::string id;         // Epic appName, GOG product id, Amazon product.id
    std::string catalogId;  // Epic catalogItemId
    std::string ns;         // Epic namespace
    std::string title;
    std::string developer;
    std::string coverUrl;   // portrait box art
    std::string heroUrl;    // wide art, optional
    std::string version;    // build/version tag, optional
};

struct StoreSession {
    StoreKind store = StoreKind::Steam;
    std::string accessToken;
    std::string refreshToken;
    std::string accountId;
    std::string displayName;
    int64_t expiresAt = 0;  // Unix epoch seconds
    std::string extraJson;  // store-specific JSON object (Amazon device fields)
    bool valid() const { return !refreshToken.empty() || !accessToken.empty(); }
};

struct HttpReq {
    std::string method;  // "GET" or "POST"
    std::string url;
    std::vector<std::pair<std::string, std::string>> headers;
    std::string body;
    std::string contentType;
};

struct HttpResp {
    int status = 0;
    std::string body;
    std::string error;  // transport-level error when status == 0
};

using HttpFn = std::function<HttpResp(const HttpReq&)>;

inline bool http_ok(const HttpResp& r) { return r.status >= 200 && r.status < 300; }

// ---- strings --------------------------------------------------------------

inline std::string ascii_lower(std::string_view s) {
    std::string o(s);
    for (char& c : o) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return o;
}

inline bool starts_with(std::string_view s, std::string_view p) {
    return s.size() >= p.size() && s.compare(0, p.size(), p) == 0;
}

inline bool is_ws(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

inline std::string_view trim_ws(std::string_view s) {
    while (!s.empty() && is_ws(s.front())) s.remove_prefix(1);
    while (!s.empty() && is_ws(s.back())) s.remove_suffix(1);
    return s;
}

// Whitespace plus any wrapping quotes/backticks a user may have pasted.
inline std::string_view trim_input(std::string_view s) {
    for (;;) {
        std::string_view t = trim_ws(s);
        while (!t.empty() && (t.front() == '"' || t.front() == '\'' || t.front() == '`')) t.remove_prefix(1);
        while (!t.empty() && (t.back() == '"' || t.back() == '\'' || t.back() == '`')) t.remove_suffix(1);
        t = trim_ws(t);
        if (t.size() == s.size()) return t;
        s = t;
    }
}

inline bool is_alnum(char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

// ---- URL / form encoding ----------------------------------------------------

inline std::string url_encode(std::string_view s) {
    static const char* hex = "0123456789ABCDEF";
    std::string o;
    o.reserve(s.size() + s.size() / 2);
    for (unsigned char c : s) {
        if (is_alnum(static_cast<char>(c)) || c == '-' || c == '_' || c == '.' || c == '~') o += static_cast<char>(c);
        else { o += '%'; o += hex[c >> 4]; o += hex[c & 15]; }
    }
    return o;
}

namespace detail {
inline int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}
inline std::string percent_decode(std::string_view s, bool plusIsSpace) {
    std::string o;
    o.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        char c = s[i];
        if (c == '%' && i + 2 < s.size() && hex_val(s[i + 1]) >= 0 && hex_val(s[i + 2]) >= 0) {
            o += static_cast<char>(hex_val(s[i + 1]) * 16 + hex_val(s[i + 2]));
            i += 2;
        } else if (c == '+' && plusIsSpace) o += ' ';
        else o += c;
    }
    return o;
}
}  // namespace detail

// %XX only; '+' stays '+'.  Malformed escapes are kept literally.
inline std::string url_decode(std::string_view s) { return detail::percent_decode(s, false); }
// application/x-www-form-urlencoded: '+' is a space.
inline std::string form_decode(std::string_view s) { return detail::percent_decode(s, true); }

inline std::string form_encode(std::initializer_list<std::pair<std::string_view, std::string_view>> kv) {
    std::string o;
    for (const auto& p : kv) {
        if (!o.empty()) o += '&';
        o += url_encode(p.first);
        o += '=';
        o += url_encode(p.second);
    }
    return o;
}

// Value of `key` in a full URL or a bare query string, URL-decoded; "" if absent.
// Drops any #fragment, and everything before the first '?'.
inline std::string query_param(std::string_view urlOrQuery, std::string_view key) {
    size_t h = urlOrQuery.find('#');
    if (h != std::string_view::npos) urlOrQuery = urlOrQuery.substr(0, h);
    size_t q = urlOrQuery.find('?');
    if (q != std::string_view::npos) urlOrQuery.remove_prefix(q + 1);
    while (!urlOrQuery.empty()) {
        size_t amp = urlOrQuery.find('&');
        std::string_view pair = urlOrQuery.substr(0, amp);
        urlOrQuery = amp == std::string_view::npos ? std::string_view{} : urlOrQuery.substr(amp + 1);
        size_t eq = pair.find('=');
        std::string_view k = pair.substr(0, eq);
        if (form_decode(k) == key)
            return eq == std::string_view::npos ? std::string() : form_decode(pair.substr(eq + 1));
    }
    return {};
}

// ---- base64 / hex -------------------------------------------------------------

namespace detail {
inline std::string b64(const uint8_t* d, size_t n, const char* tbl, bool pad) {
    std::string o;
    o.reserve((n + 2) / 3 * 4);
    size_t i = 0;
    for (; i + 2 < n; i += 3) {
        uint32_t v = (uint32_t(d[i]) << 16) | (uint32_t(d[i + 1]) << 8) | d[i + 2];
        o += tbl[v >> 18]; o += tbl[(v >> 12) & 63]; o += tbl[(v >> 6) & 63]; o += tbl[v & 63];
    }
    if (i + 1 == n) {
        uint32_t v = uint32_t(d[i]) << 16;
        o += tbl[v >> 18]; o += tbl[(v >> 12) & 63];
        if (pad) o += "==";
    } else if (i + 2 == n) {
        uint32_t v = (uint32_t(d[i]) << 16) | (uint32_t(d[i + 1]) << 8);
        o += tbl[v >> 18]; o += tbl[(v >> 12) & 63]; o += tbl[(v >> 6) & 63];
        if (pad) o += '=';
    }
    return o;
}
}  // namespace detail

// Standard alphabet, '=' padded (HTTP Basic auth needs the padding).
inline std::string base64_encode(const uint8_t* d, size_t n, bool pad = true) {
    return detail::b64(d, n, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/", pad);
}
// URL-safe alphabet, unpadded (PKCE).
inline std::string base64url_encode(const uint8_t* d, size_t n, bool pad = false) {
    return detail::b64(d, n, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_", pad);
}
inline std::string base64_encode(std::string_view s, bool pad = true) {
    return base64_encode(reinterpret_cast<const uint8_t*>(s.data()), s.size(), pad);
}
inline std::string base64url_encode(std::string_view s, bool pad = false) {
    return base64url_encode(reinterpret_cast<const uint8_t*>(s.data()), s.size(), pad);
}

inline std::string hex_encode(const uint8_t* d, size_t n, bool upper = false) {
    const char* tbl = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    std::string o;
    o.reserve(n * 2);
    for (size_t i = 0; i < n; ++i) { o += tbl[d[i] >> 4]; o += tbl[d[i] & 15]; }
    return o;
}
inline std::string hex_encode(std::string_view s, bool upper = false) {
    return hex_encode(reinterpret_cast<const uint8_t*>(s.data()), s.size(), upper);
}

// ---- SHA-256 (FIPS 180-4) -------------------------------------------------------

inline std::array<uint8_t, 32> sha256(const uint8_t* data, size_t len) {
    static const uint32_t K[64] = {
        0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
        0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
        0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
        0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
        0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
        0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
        0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
        0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
    uint32_t h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    auto rotr = [](uint32_t x, int n) { return (x >> n) | (x << (32 - n)); };
    auto block = [&](const uint8_t* p) {
        uint32_t w[64];
        for (int i = 0; i < 16; ++i)
            w[i] = (uint32_t(p[i * 4]) << 24) | (uint32_t(p[i * 4 + 1]) << 16) | (uint32_t(p[i * 4 + 2]) << 8) | p[i * 4 + 3];
        for (int i = 16; i < 64; ++i) {
            uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
            uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
        for (int i = 0; i < 64; ++i) {
            uint32_t S1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
            uint32_t ch = (e & f) ^ (~e & g);
            uint32_t t1 = hh + S1 + ch + K[i] + w[i];
            uint32_t S0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
            uint32_t mj = (a & b) ^ (a & c) ^ (b & c);
            uint32_t t2 = S0 + mj;
            hh = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
    };
    size_t full = len / 64;
    for (size_t i = 0; i < full; ++i) block(data + i * 64);
    uint8_t tail[128] = {};
    size_t rem = len % 64;
    if (rem) std::memcpy(tail, data + full * 64, rem);
    tail[rem] = 0x80;
    size_t tailLen = rem < 56 ? 64 : 128;
    uint64_t bits = uint64_t(len) * 8;
    for (int i = 0; i < 8; ++i) tail[tailLen - 1 - i] = static_cast<uint8_t>(bits >> (8 * i));
    block(tail);
    if (tailLen == 128) block(tail + 64);
    std::array<uint8_t, 32> out{};
    for (int i = 0; i < 8; ++i) {
        out[i * 4] = static_cast<uint8_t>(h[i] >> 24);
        out[i * 4 + 1] = static_cast<uint8_t>(h[i] >> 16);
        out[i * 4 + 2] = static_cast<uint8_t>(h[i] >> 8);
        out[i * 4 + 3] = static_cast<uint8_t>(h[i]);
    }
    return out;
}

inline std::string sha256_hex(std::string_view s, bool upper = false) {
    auto d = sha256(reinterpret_cast<const uint8_t*>(s.data()), s.size());
    return hex_encode(d.data(), d.size(), upper);
}

// ---- randomness -----------------------------------------------------------------

// Cryptographically strong bytes: BCryptGenRandom on Windows/UWP, /dev/urandom on
// POSIX with std::random_device as a last resort.  Returns false only if every
// source failed (the buffer is then zeroed).
inline bool random_bytes(uint8_t* out, size_t n) {
#ifdef _WIN32
    if (BCryptGenRandom(nullptr, out, static_cast<ULONG>(n), BCRYPT_USE_SYSTEM_PREFERRED_RNG) >= 0) return true;
#else
    if (std::FILE* f = std::fopen("/dev/urandom", "rb")) {
        size_t got = std::fread(out, 1, n, f);
        std::fclose(f);
        if (got == n) return true;
    }
#endif
    try {
        std::random_device rd;
        for (size_t i = 0; i < n; ++i) out[i] = static_cast<uint8_t>(rd());
        return true;
    } catch (...) {
        std::memset(out, 0, n);
        return false;
    }
}

// ---- JSON -------------------------------------------------------------------------

struct JsonVal {
    enum class Type : uint8_t { Null, Bool, Number, String, Array, Object };
    Type type = Type::Null;
    bool b = false;
    std::string s;  // String contents, or the raw numeric text of a Number
    std::vector<JsonVal> arr;
    std::vector<std::pair<std::string, JsonVal>> obj;

    bool is_null() const { return type == Type::Null; }
    bool is_obj() const { return type == Type::Object; }
    bool is_arr() const { return type == Type::Array; }
    bool is_str() const { return type == Type::String; }
    bool is_num() const { return type == Type::Number; }

    static const JsonVal& null_val() { static const JsonVal n; return n; }

    // Missing key or non-object yields a shared Null value, so chains are safe.
    const JsonVal& get(std::string_view key) const {
        if (type == Type::Object)
            for (const auto& kv : obj) if (kv.first == key) return kv.second;
        return null_val();
    }
    const JsonVal& at(size_t i) const { return type == Type::Array && i < arr.size() ? arr[i] : null_val(); }
    size_t size() const { return type == Type::Array ? arr.size() : type == Type::Object ? obj.size() : 0; }

    // Strings and numbers (as their text) convert; anything else yields `def`.
    std::string as_str(std::string def = {}) const {
        return type == Type::String || type == Type::Number ? s : def;
    }
    int64_t as_i64(int64_t def = 0) const;
    bool as_bool(bool def = false) const {
        if (type == Type::Bool) return b;
        if (type == Type::String) { if (s == "true") return true; if (s == "false") return false; }
        return def;
    }
};

namespace detail {
// Integer text -> int64; accepts fraction/exponent forms (truncated).  False if unparsable/out of range.
inline bool parse_i64(std::string_view t, int64_t& out) {
    if (t.empty()) return false;
    size_t i = 0;
    bool neg = false;
    if (t[0] == '-' || t[0] == '+') { neg = t[0] == '-'; i = 1; }
    if (i >= t.size()) return false;
    bool plain = true;
    for (size_t j = i; j < t.size(); ++j) if (t[j] < '0' || t[j] > '9') { plain = false; break; }
    if (plain) {
        uint64_t v = 0;
        for (size_t j = i; j < t.size(); ++j) {
            uint64_t d = uint64_t(t[j] - '0');
            if (v > (UINT64_MAX - d) / 10) return false;
            v = v * 10 + d;
        }
        if (neg) { if (v > uint64_t(INT64_MAX) + 1) return false; out = v == uint64_t(INT64_MAX) + 1 ? INT64_MIN : -static_cast<int64_t>(v); }
        else { if (v > uint64_t(INT64_MAX)) return false; out = static_cast<int64_t>(v); }
        return true;
    }
    std::string copy(t);
    char* end = nullptr;
    double d = std::strtod(copy.c_str(), &end);
    if (end != copy.c_str() + copy.size() || !std::isfinite(d) || d < -9.2e18 || d > 9.2e18) return false;
    out = static_cast<int64_t>(d);
    return true;
}
}  // namespace detail

inline int64_t JsonVal::as_i64(int64_t def) const {
    int64_t v = 0;
    if ((type == Type::Number || type == Type::String) && detail::parse_i64(s, v)) return v;
    return def;
}

constexpr int kJsonMaxDepth = 64;

namespace detail {
inline void append_utf8(std::string& o, uint32_t cp) {
    if (cp < 0x80) o += static_cast<char>(cp);
    else if (cp < 0x800) { o += static_cast<char>(0xC0 | (cp >> 6)); o += static_cast<char>(0x80 | (cp & 0x3F)); }
    else if (cp < 0x10000) {
        o += static_cast<char>(0xE0 | (cp >> 12)); o += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        o += static_cast<char>(0x80 | (cp & 0x3F));
    } else {
        o += static_cast<char>(0xF0 | (cp >> 18)); o += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
        o += static_cast<char>(0x80 | ((cp >> 6) & 0x3F)); o += static_cast<char>(0x80 | (cp & 0x3F));
    }
}

struct JsonParser {
    const char* p;
    const char* end;

    void ws() { while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) ++p; }

    bool hex4(uint32_t& v) {
        if (end - p < 4) return false;
        v = 0;
        for (int i = 0; i < 4; ++i) {
            int h = hex_val(p[i]);
            if (h < 0) return false;
            v = v * 16 + uint32_t(h);
        }
        p += 4;
        return true;
    }

    // Lone surrogates decode to U+FFFD rather than failing the whole document.
    bool string(std::string& o) {
        ++p;  // opening quote
        for (;;) {
            if (p >= end) return false;
            unsigned char c = static_cast<unsigned char>(*p++);
            if (c == '"') return true;
            if (c < 0x20) return false;
            if (c != '\\') { o += static_cast<char>(c); continue; }
            if (p >= end) return false;
            char e = *p++;
            switch (e) {
            case '"': o += '"'; break;
            case '\\': o += '\\'; break;
            case '/': o += '/'; break;
            case 'b': o += '\b'; break;
            case 'f': o += '\f'; break;
            case 'n': o += '\n'; break;
            case 'r': o += '\r'; break;
            case 't': o += '\t'; break;
            case 'u': {
                uint32_t cp;
                if (!hex4(cp)) return false;
                if (cp >= 0xD800 && cp <= 0xDBFF) {
                    uint32_t lo = 0;
                    if (end - p >= 6 && p[0] == '\\' && p[1] == 'u') {
                        const char* save = p;
                        p += 2;
                        if (hex4(lo) && lo >= 0xDC00 && lo <= 0xDFFF) cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                        else { p = save; cp = 0xFFFD; }
                    } else cp = 0xFFFD;
                } else if (cp >= 0xDC00 && cp <= 0xDFFF) cp = 0xFFFD;
                append_utf8(o, cp);
                break;
            }
            default: return false;
            }
        }
    }

    bool number(JsonVal& out) {
        const char* st = p;
        if (p < end && *p == '-') ++p;
        if (p >= end) return false;
        if (*p == '0') ++p;
        else if (*p >= '1' && *p <= '9') while (p < end && *p >= '0' && *p <= '9') ++p;
        else return false;
        if (p < end && *p == '.') {
            ++p;
            if (p >= end || *p < '0' || *p > '9') return false;
            while (p < end && *p >= '0' && *p <= '9') ++p;
        }
        if (p < end && (*p == 'e' || *p == 'E')) {
            ++p;
            if (p < end && (*p == '+' || *p == '-')) ++p;
            if (p >= end || *p < '0' || *p > '9') return false;
            while (p < end && *p >= '0' && *p <= '9') ++p;
        }
        out.type = JsonVal::Type::Number;
        out.s.assign(st, p);
        return true;
    }

    bool literal(const char* lit) {
        size_t n = std::strlen(lit);
        if (size_t(end - p) < n || std::memcmp(p, lit, n) != 0) return false;
        p += n;
        return true;
    }

    bool value(JsonVal& out, int depth) {
        ws();
        if (p >= end) return false;
        switch (*p) {
        case '{': {
            if (depth >= kJsonMaxDepth) return false;
            ++p;
            out.type = JsonVal::Type::Object;
            ws();
            if (p < end && *p == '}') { ++p; return true; }
            for (;;) {
                ws();
                if (p >= end || *p != '"') return false;
                std::string key;
                if (!string(key)) return false;
                ws();
                if (p >= end || *p != ':') return false;
                ++p;
                out.obj.emplace_back(std::move(key), JsonVal{});
                if (!value(out.obj.back().second, depth + 1)) return false;
                ws();
                if (p >= end) return false;
                if (*p == ',') { ++p; continue; }
                if (*p == '}') { ++p; return true; }
                return false;
            }
        }
        case '[': {
            if (depth >= kJsonMaxDepth) return false;
            ++p;
            out.type = JsonVal::Type::Array;
            ws();
            if (p < end && *p == ']') { ++p; return true; }
            for (;;) {
                out.arr.emplace_back();
                if (!value(out.arr.back(), depth + 1)) return false;
                ws();
                if (p >= end) return false;
                if (*p == ',') { ++p; continue; }
                if (*p == ']') { ++p; return true; }
                return false;
            }
        }
        case '"': out.type = JsonVal::Type::String; return string(out.s);
        case 't': out.type = JsonVal::Type::Bool; out.b = true; return literal("true");
        case 'f': out.type = JsonVal::Type::Bool; out.b = false; return literal("false");
        case 'n': out.type = JsonVal::Type::Null; return literal("null");
        default: return number(out);
        }
    }
};
}  // namespace detail

// Strict RFC 8259 parse of one complete document (no trailing garbage, no
// comments, no trailing commas); nesting deeper than kJsonMaxDepth is rejected.
// `out` is reset to Null on failure.
inline bool json_parse(std::string_view text, JsonVal& out) {
    out = JsonVal{};
    detail::JsonParser ps{text.data(), text.data() + text.size()};
    bool ok = ps.value(out, 0);
    if (ok) { ps.ws(); ok = ps.p == ps.end; }
    if (!ok) out = JsonVal{};
    return ok;
}

// Escapes for use between double quotes in a JSON string.
inline std::string json_escape(std::string_view s) {
    static const char* hex = "0123456789abcdef";
    std::string o;
    o.reserve(s.size() + 2);
    for (unsigned char c : s) {
        switch (c) {
        case '"': o += "\\\""; break;
        case '\\': o += "\\\\"; break;
        case '\n': o += "\\n"; break;
        case '\r': o += "\\r"; break;
        case '\t': o += "\\t"; break;
        case '\b': o += "\\b"; break;
        case '\f': o += "\\f"; break;
        default:
            if (c < 0x20) { o += "\\u00"; o += hex[c >> 4]; o += hex[c & 15]; }
            else o += static_cast<char>(c);
        }
    }
    return o;
}

// json_escape wrapped in quotes.
inline std::string json_str(std::string_view s) { return "\"" + json_escape(s) + "\""; }

// ---- session persistence --------------------------------------------------------------

inline std::string session_to_json(const StoreSession& s) {
    std::string o = "{";
    o += "\"store\":" + json_str(store_id(s.store));
    o += ",\"access_token\":" + json_str(s.accessToken);
    o += ",\"refresh_token\":" + json_str(s.refreshToken);
    o += ",\"account_id\":" + json_str(s.accountId);
    o += ",\"display_name\":" + json_str(s.displayName);
    o += ",\"expires_at\":" + std::to_string(s.expiresAt);
    o += ",\"extra_json\":" + json_str(s.extraJson);
    o += "}";
    return o;
}

inline bool session_from_json(std::string_view text, StoreSession& out) {
    JsonVal j;
    StoreSession s;
    if (!json_parse(text, j) || !j.is_obj() || !store_from_id(j.get("store").as_str(), s.store)) return false;
    s.accessToken = j.get("access_token").as_str();
    s.refreshToken = j.get("refresh_token").as_str();
    s.accountId = j.get("account_id").as_str();
    s.displayName = j.get("display_name").as_str();
    s.expiresAt = j.get("expires_at").as_i64();
    s.extraJson = j.get("extra_json").as_str();
    out = std::move(s);
    return true;
}

// ---- shared client helpers -----------------------------------------------------------------

// Short human error for a failed response; never echoes the whole body.
inline std::string describe_http_error(std::string_view what, const HttpResp& r) {
    std::string o(what);
    if (r.status == 0) return o + ": " + (r.error.empty() ? "no response" : r.error);
    o += ": HTTP " + std::to_string(r.status);
    JsonVal j;
    if (json_parse(r.body, j) && j.is_obj()) {
        std::string code = j.get("errorCode").as_str();
        if (code.empty()) code = j.get("error").as_str();
        std::string msg = j.get("errorMessage").as_str();
        if (msg.empty()) msg = j.get("error_description").as_str();
        if (!code.empty()) o += " " + code.substr(0, 120);
        if (!msg.empty()) o += " (" + msg.substr(0, 160) + ")";
    }
    return o;
}

// Case-insensitive title order, then id, so lists are stable between fetches.
inline void finish_games(std::vector<StoreGame>& games) {
    std::vector<StoreGame> uniq;
    std::unordered_set<std::string> seen;
    uniq.reserve(games.size());
    for (auto& g : games)
        if (seen.insert(g.id).second) uniq.push_back(std::move(g));
    std::stable_sort(uniq.begin(), uniq.end(), [](const StoreGame& a, const StoreGame& b) {
        std::string x = ascii_lower(a.title), y = ascii_lower(b.title);
        return x != y ? x < y : a.id < b.id;
    });
    games = std::move(uniq);
}

}  // namespace store
