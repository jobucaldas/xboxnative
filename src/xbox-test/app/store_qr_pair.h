// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Off-device LAN pairing page for store sign-in.  The console shows a QR code
// for http://<lan-ip>:<port>/pair/<nonce>; the phone opens it, signs in to the
// store, and posts the resulting code/URL back.  One short-lived listener,
// one unguessable path, one accepted submission.
//
// Transport is plain HTTP on the local network.  GOG's OAuth client has no
// PKCE, so its pasted login URL/code crosses the LAN unencrypted; Epic uses a
// direct device-code QR and Amazon uses PKCE, so neither depends on this page.
//
// Windows: include this header before <windows.h>, or define WIN32_LEAN_AND_MEAN,
// so winsock2.h does not collide with winsock.h.
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <poll.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>
#endif
#include "store_http.h"
#include <atomic>
#include <cerrno>
#include <chrono>
#include <mutex>
#include <thread>

namespace store::qrpair {

constexpr size_t kMaxRequestBytes = 32 * 1024;
constexpr size_t kMaxBodyBytes = 16 * 1024;

inline std::string html_escape(std::string_view s) {
    std::string o;
    o.reserve(s.size());
    for (char c : s) {
        switch (c) {
        case '&': o += "&amp;"; break;
        case '<': o += "&lt;"; break;
        case '>': o += "&gt;"; break;
        case '"': o += "&quot;"; break;
        case '\'': o += "&#39;"; break;
        default: o += c;
        }
    }
    return o;
}

namespace detail {
inline const char* css() {
    return "*{box-sizing:border-box}body{margin:0;padding:20px 16px 40px;background:#0e1116;color:#e8ecf2;"
           "font:16px/1.5 system-ui,-apple-system,Segoe UI,Roboto,sans-serif}"
           "main{max-width:560px;margin:0 auto}h1{font-size:1.4rem;margin:0 0 20px}"
           "h2{font-size:1rem;margin:28px 0 8px;color:#9fb0c6;font-weight:600}"
           "p{margin:0 0 12px;color:#c4cedb}.btn{display:block;width:100%;padding:16px;border:0;border-radius:12px;"
           "background:#107c10;color:#fff;font-size:1.1rem;font-weight:600;text-align:center;text-decoration:none}"
           "textarea{width:100%;min-height:140px;padding:12px;border-radius:10px;border:1px solid #2c3544;"
           "background:#161b22;color:#e8ecf2;font:14px/1.4 ui-monospace,Menlo,Consolas,monospace;margin-bottom:12px}"
           ".note{padding:12px;border-radius:10px;background:#1b2330;margin-bottom:16px}"
           ".ok{color:#7ee787}.bad{color:#ff7b72}";
}

inline const char* instructions(StoreKind k) {
    switch (k) {
    case StoreKind::Epic:
        return "After you sign in, Epic shows a short block of text that contains <code>authorizationCode</code>. "
               "Select all of it, copy it, and paste it below. The full address or JSON both work.";
    case StoreKind::Gog:
        return "After you sign in, GOG sends you to a mostly blank page. Copy the full address from the address "
               "bar (it contains <code>on_login_success</code> and <code>code=</code>) and paste it below.";
    case StoreKind::Amazon:
        return "After you sign in, Amazon sends you to amazon.com. Copy the full address from the address bar "
               "(it contains <code>openid.oa2.authorization_code</code>) and paste it below.";
    default:
        return "Sign in, then paste the resulting code or address below.";
    }
}

inline std::string page_head(std::string_view title) {
    return "<!doctype html><html lang=\"en\"><head><meta charset=\"utf-8\">"
           "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
           "<meta name=\"referrer\" content=\"no-referrer\"><title>" + html_escape(title) + "</title><style>" + css() +
           "</style></head><body><main>";
}
}  // namespace detail

inline std::string render_pair_page(StoreKind store, std::string_view storeSignInUrl, std::string_view postPath,
                                    std::string_view statusMsg = "") {
    std::string label = html_escape(store_label(store));
    // Only web links are ever offered as the sign-in target.
    std::string_view href = starts_with(storeSignInUrl, "https://") || starts_with(storeSignInUrl, "http://")
                                ? storeSignInUrl : std::string_view("#");
    std::string o = detail::page_head(label + " Sign-In for Xbox");
    o += "<h1>" + label + " Sign-In for Xbox</h1>";
    if (!statusMsg.empty()) o += "<p class=\"note\">" + html_escape(statusMsg) + "</p>";
    o += "<h2>Step 1</h2><p>Sign in to your " + label + " account on this phone.</p>";
    o += "<a class=\"btn\" href=\"" + html_escape(href) + "\" target=\"_blank\" rel=\"noopener\">Open " + label +
         " Sign-In</a>";
    o += "<h2>Step 2</h2><p>";
    o += detail::instructions(store);
    o += "</p><form method=\"POST\" action=\"" + html_escape(postPath) + "\">";
    o += "<textarea name=\"code\" required autocomplete=\"off\" autocapitalize=\"off\" spellcheck=\"false\" "
         "placeholder=\"Paste here\"></textarea>";
    o += "<button class=\"btn\" type=\"submit\">Send to Xbox</button></form></main></body></html>";
    return o;
}

inline std::string render_done_page(StoreKind store, bool ok, std::string_view msg) {
    std::string label = html_escape(store_label(store));
    std::string o = detail::page_head(label + " Sign-In for Xbox");
    o += "<h1>" + label + " Sign-In for Xbox</h1><p class=\"" + std::string(ok ? "ok" : "bad") + "\">" +
         std::string(ok ? "Done. " : "Not sent. ") + html_escape(msg) + "</p></main></body></html>";
    return o;
}

struct ParsedHttpRequest {
    std::string method;
    std::string path;
    std::string body;
};

namespace detail {
enum class Parse { NeedMore, Done, Bad };

inline Parse parse_request(std::string_view raw, ParsedHttpRequest& out) {
    if (raw.size() > kMaxRequestBytes) return Parse::Bad;
    size_t hdrEnd = raw.find("\r\n\r\n");
    if (hdrEnd == std::string_view::npos) return raw.size() >= kMaxRequestBytes ? Parse::Bad : Parse::NeedMore;
    std::string_view head = raw.substr(0, hdrEnd);
    size_t eol = head.find("\r\n");
    std::string_view line = head.substr(0, eol);
    size_t s1 = line.find(' ');
    size_t s2 = s1 == std::string_view::npos ? s1 : line.find(' ', s1 + 1);
    if (s1 == std::string_view::npos || s2 == std::string_view::npos || s1 == 0 || s2 == s1 + 1) return Parse::Bad;
    ParsedHttpRequest r;
    r.method = std::string(line.substr(0, s1));
    r.path = std::string(line.substr(s1 + 1, s2 - s1 - 1));
    size_t contentLength = 0;
    std::string_view rest = eol == std::string_view::npos ? std::string_view{} : head.substr(eol + 2);
    while (!rest.empty()) {
        size_t n = rest.find("\r\n");
        std::string_view h = rest.substr(0, n);
        rest = n == std::string_view::npos ? std::string_view{} : rest.substr(n + 2);
        size_t colon = h.find(':');
        if (colon == std::string_view::npos || ascii_lower(h.substr(0, colon)) != "content-length") continue;
        std::string_view v = trim_ws(h.substr(colon + 1));
        if (v.empty() || v.size() > 9) return Parse::Bad;
        size_t len = 0;
        for (char c : v) { if (c < '0' || c > '9') return Parse::Bad; len = len * 10 + size_t(c - '0'); }
        contentLength = len;
    }
    if (contentLength > kMaxBodyBytes) return Parse::Bad;
    std::string_view body = raw.substr(hdrEnd + 4);
    if (body.size() < contentLength) return Parse::NeedMore;
    r.body = std::string(body.substr(0, contentLength));
    out = std::move(r);
    return Parse::Done;
}
}  // namespace detail

// True once `raw` holds one complete request (headers plus Content-Length body)
// within the size caps.  False for partial, malformed or oversized input.
inline bool parse_http_request(std::string_view raw, ParsedHttpRequest& out) {
    return detail::parse_request(raw, out) == detail::Parse::Done;
}

// Value of `key` in an application/x-www-form-urlencoded body, decoded ("" if absent).
inline std::string extract_form_field(std::string_view body, std::string_view key) {
    while (!body.empty()) {
        size_t amp = body.find('&');
        std::string_view pair = body.substr(0, amp);
        body = amp == std::string_view::npos ? std::string_view{} : body.substr(amp + 1);
        size_t eq = pair.find('=');
        if (form_decode(pair.substr(0, eq)) == key)
            return eq == std::string_view::npos ? std::string() : form_decode(pair.substr(eq + 1));
    }
    return {};
}

namespace detail {
#ifdef _WIN32
using sock_t = SOCKET;
using socklen = int;
constexpr sock_t kBadSock = INVALID_SOCKET;
inline void close_sock(sock_t s) { closesocket(s); }
constexpr int kSendFlags = 0;
#else
using sock_t = int;
using socklen = socklen_t;
constexpr sock_t kBadSock = -1;
inline void close_sock(sock_t s) { ::close(s); }
#ifdef MSG_NOSIGNAL
constexpr int kSendFlags = MSG_NOSIGNAL;
#else
constexpr int kSendFlags = 0;
#endif
#endif

// Waits up to `ms` for the socket to become readable: >0 readable, 0 timeout, <0 error.
inline int readable(sock_t s, int ms) {
#ifdef _WIN32
    fd_set rf;
    FD_ZERO(&rf);
    FD_SET(s, &rf);
    timeval tv;
    tv.tv_sec = 0;
    tv.tv_usec = ms * 1000;
    return select(0, &rf, nullptr, nullptr, &tv);
#else
    pollfd pfd{s, POLLIN, 0};
    int r = ::poll(&pfd, 1, ms);
    if (r < 0) return errno == EINTR ? 0 : -1;
    return r;
#endif
}

// UDP connect() sends nothing; it only makes the OS pick the outgoing interface.
inline std::string lan_ipv4() {
    sock_t s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s == kBadSock) return "127.0.0.1";
    std::string ip = "127.0.0.1";
    sockaddr_in to{};
    to.sin_family = AF_INET;
    to.sin_port = htons(53);
    inet_pton(AF_INET, "192.0.2.1", &to.sin_addr);
    if (connect(s, reinterpret_cast<sockaddr*>(&to), sizeof to) == 0) {
        sockaddr_in me{};
        socklen len = sizeof me;
        if (getsockname(s, reinterpret_cast<sockaddr*>(&me), &len) == 0 && me.sin_addr.s_addr != 0) {
            char buf[INET_ADDRSTRLEN] = {};
            if (inet_ntop(AF_INET, &me.sin_addr, buf, sizeof buf)) ip = buf;
        }
    }
    close_sock(s);
    return ip;
}

inline bool const_time_eq(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    unsigned char diff = 0;
    for (size_t i = 0; i < a.size(); ++i) diff |= static_cast<unsigned char>(a[i] ^ b[i]);
    return diff == 0;
}
}  // namespace detail

class PairingServer {
public:
    PairingServer() = default;
    PairingServer(const PairingServer&) = delete;
    PairingServer& operator=(const PairingServer&) = delete;
    ~PairingServer() { stop(); }

    bool start(StoreKind store, std::string_view storeSignInUrl, std::string& outPairUrl, std::string& err,
               bool bindLoopbackOnly = false) {
        if (running_) { err = "pairing server already running"; return false; }
        uint8_t raw[16];
        if (!random_bytes(raw, sizeof raw)) { err = "no secure random source"; return false; }
#ifdef _WIN32
        WSADATA wsa;
        if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) { err = "WSAStartup failed"; return false; }
        wsa_ = true;
#endif
        detail::sock_t s = socket(AF_INET, SOCK_STREAM, 0);
        if (s == detail::kBadSock) { err = "socket() failed"; cleanup_net(); return false; }
#ifndef _WIN32
        int one = 1;
        setsockopt(s, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&one), sizeof one);
#endif
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_port = 0;
        addr.sin_addr.s_addr = htonl(bindLoopbackOnly ? INADDR_LOOPBACK : INADDR_ANY);
        detail::socklen len = sizeof addr;
        if (bind(s, reinterpret_cast<sockaddr*>(&addr), sizeof addr) != 0 || listen(s, 4) != 0 ||
            getsockname(s, reinterpret_cast<sockaddr*>(&addr), &len) != 0) {
            err = "could not listen on a local port";
            detail::close_sock(s);
            cleanup_net();
            return false;
        }
        listen_ = s;
        port_ = ntohs(addr.sin_port);
        nonce_ = hex_encode(raw, sizeof raw, false);
        store_ = store;
        signInUrl_ = std::string(storeSignInUrl);
        postPath_ = "/pair/" + nonce_;
        pairUrl_ = "http://" + (bindLoopbackOnly ? std::string("127.0.0.1") : detail::lan_ipv4()) + ":" +
                   std::to_string(port_) + postPath_;
        {
            std::lock_guard<std::mutex> lk(mu_);
            code_.clear();
            have_ = false;
            received_ = false;
        }
        running_ = true;
        thread_ = std::thread([this] { serve(); });
        outPairUrl = pairUrl_;
        return true;
    }

    // Non-blocking.  True exactly once after the phone submitted a code.
    bool take_code(std::string& outCode) {
        std::lock_guard<std::mutex> lk(mu_);
        if (!have_) return false;
        outCode = std::move(code_);
        code_.clear();
        have_ = false;
        return true;
    }

    void stop() {
        running_ = false;
        if (thread_.joinable()) thread_.join();
        if (listen_ != detail::kBadSock) { detail::close_sock(listen_); listen_ = detail::kBadSock; }
        cleanup_net();
    }

    uint16_t port() const { return port_; }
    const std::string& nonce() const { return nonce_; }
    const std::string& pair_url() const { return pairUrl_; }

private:
    void cleanup_net() {
#ifdef _WIN32
        if (wsa_) { WSACleanup(); wsa_ = false; }
#endif
    }

    static void send_all(detail::sock_t c, const std::string& data) {
        size_t at = 0;
        while (at < data.size()) {
            int n = static_cast<int>(send(c, data.data() + at, static_cast<int>(data.size() - at), detail::kSendFlags));
            if (n <= 0) break;
            at += size_t(n);
        }
    }

    static std::string response(int status, const char* reason, const std::string& body) {
        return "HTTP/1.1 " + std::to_string(status) + " " + reason +
               "\r\nContent-Type: text/html; charset=utf-8\r\nContent-Length: " + std::to_string(body.size()) +
               "\r\nCache-Control: no-store\r\nReferrer-Policy: no-referrer\r\nX-Content-Type-Options: nosniff"
               "\r\nContent-Security-Policy: default-src 'none'; style-src 'unsafe-inline'; form-action 'self'"
               "\r\nConnection: close\r\n\r\n" + body;
    }

    void handle(detail::sock_t c) {
        std::string raw;
        ParsedHttpRequest req;
        detail::Parse st = detail::Parse::NeedMore;
        auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
        while (running_ && st == detail::Parse::NeedMore && std::chrono::steady_clock::now() < deadline) {
            int rd = detail::readable(c, 100);
            if (rd < 0) return;
            if (rd == 0) continue;
            char buf[4096];
            int n = static_cast<int>(recv(c, buf, sizeof buf, 0));
            if (n <= 0) return;
            raw.append(buf, size_t(n));
            st = detail::parse_request(raw, req);
        }
        if (st == detail::Parse::NeedMore) return;  // stalled client or shutting down
        if (st == detail::Parse::Bad) {
            send_all(c, response(400, "Bad Request", render_done_page(store_, false, "Malformed request.")));
            return;
        }
        if (!detail::const_time_eq(req.path, postPath_)) {
            send_all(c, response(404, "Not Found", render_done_page(store_, false, "Not found.")));
            return;
        }
        if (req.method == "GET") {
            send_all(c, response(200, "OK", render_pair_page(store_, signInUrl_, postPath_)));
        } else if (req.method == "POST") {
            std::string code(trim_ws(extract_form_field(req.body, "code")));
            if (code.empty()) {
                send_all(c, response(400, "Bad Request", render_done_page(store_, false, "Nothing was pasted. Go back and try again.")));
                return;
            }
            bool first = false;
            {
                std::lock_guard<std::mutex> lk(mu_);
                if (!received_) { received_ = true; have_ = true; code_ = std::move(code); first = true; }
            }
            send_all(c, response(200, "OK", render_done_page(store_, true,
                                                             first ? "Received! Check your Xbox." : "Already received. Check your Xbox.")));
        } else {
            send_all(c, response(405, "Method Not Allowed", render_done_page(store_, false, "Method not allowed.")));
        }
    }

    void serve() {
        while (running_) {
            if (detail::readable(listen_, 100) <= 0) continue;
            detail::sock_t c = accept(listen_, nullptr, nullptr);
            if (c == detail::kBadSock) continue;
            handle(c);
#ifdef _WIN32
            shutdown(c, SD_SEND);
#else
            shutdown(c, SHUT_WR);
#endif
            detail::close_sock(c);
        }
    }

    detail::sock_t listen_ = detail::kBadSock;
    uint16_t port_ = 0;
    StoreKind store_ = StoreKind::Epic;
    std::string nonce_, signInUrl_, postPath_, pairUrl_;
    std::atomic<bool> running_{false};
    std::thread thread_;
    std::mutex mu_;
    std::string code_;
    bool have_ = false;
    bool received_ = false;
#ifdef _WIN32
    bool wsa_ = false;
#endif
};

}  // namespace store::qrpair
