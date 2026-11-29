// SPDX-License-Identifier: GPL-3.0-or-later
// In-process socket diagnostic for the AppContainer launcher (issue #179). It
// answers one question on the console: which plain Winsock calls does the
// sandbox allow? UDP and TCP loopback must round-trip a known payload; the
// outbound route is only reported, because an offline console is not a defect.
// It never touches game code. Unless the caller names an endpoint (Options),
// it contacts no remote host: the route stage uses a UDP connect(), which sets
// a route and sends no packet. With an endpoint, the TCP dial and UDP round
// trip stages (issues #179, #180) report whether a real handshake and datagram
// get through; they are telemetry too and never change the verdict.
//
// Runs on a Linux host too (the off-device test, tests/net-probe-test.cpp), so
// the few platform differences live in the small shim below.
#pragma once
#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace net_probe {
#ifdef _WIN32
typedef SOCKET sock_t;
typedef int addr_len_t;
static const sock_t kBadSock = INVALID_SOCKET;
static const int kSendFlags = 0;
inline int last_error() { return WSAGetLastError(); }
inline void close_sock(sock_t s) { closesocket(s); }
inline bool set_nonblocking(sock_t s) { u_long on = 1; return ioctlsocket(s, FIONBIO, &on) == 0; }
inline bool would_block(int e) { return e == WSAEWOULDBLOCK || e == WSAEINPROGRESS; }
// WSAStartup/WSACleanup bracket every run, whichever stage returns.
struct Session {
    bool ok;
    int error = 0;
    Session() { WSADATA wsa; error = WSAStartup(MAKEWORD(2, 2), &wsa); ok = error == 0; }
    ~Session() { if (ok) WSACleanup(); }
};
#else
typedef int sock_t;
typedef socklen_t addr_len_t;
static const sock_t kBadSock = -1;
#ifdef MSG_NOSIGNAL
static const int kSendFlags = MSG_NOSIGNAL;
#else
static const int kSendFlags = 0;
#endif
inline int last_error() { return errno; }
inline void close_sock(sock_t s) { close(s); }
inline bool set_nonblocking(sock_t s) {
    int flags = fcntl(s, F_GETFL, 0);
    return flags >= 0 && fcntl(s, F_SETFL, flags | O_NONBLOCK) == 0;
}
inline bool would_block(int e) { return e == EINPROGRESS || e == EWOULDBLOCK || e == EAGAIN; }
struct Session {
    bool ok = true;
    int error = 0;
};
#endif

typedef void (*Sink)(const char*);

// One socket, closed on every exit path.
struct Socket {
    sock_t s;
    Socket(int type, int proto) : s(socket(AF_INET, type, proto)) {}
    explicit Socket(sock_t adopted) : s(adopted) {}
    ~Socket() { if (s != kBadSock) close_sock(s); }
    Socket(const Socket&) = delete;
    Socket& operator=(const Socket&) = delete;
    bool valid() const { return s != kBadSock; }
};

static const int kTimeoutMs = 1000;
static const char kUdpPayload[] = "xboxnative-net-probe-udp";
static const char kTcpRequest[] = "xboxnative-net-probe-tcp-request";
static const char kTcpReply[] = "xboxnative-net-probe-tcp-reply";

// "NET-PROBE STAGE <name> <PASS|FAIL|INFO> <detail>"
inline std::string stage_line(const char* name, const char* verdict, const std::string& detail) {
    std::string line = std::string("NET-PROBE STAGE ") + name + " " + verdict;
    if (!detail.empty()) line += " " + detail;
    return line;
}
inline bool stage(Sink log, const char* name, bool pass, const std::string& detail) {
    log(stage_line(name, pass ? "PASS" : "FAIL", detail).c_str());
    return pass;
}
inline std::string failure(const char* what, int err) {
    return std::string(what) + " error=" + std::to_string(err);
}

inline sockaddr_in loopback(unsigned short port_net = 0) {
    sockaddr_in a;
    std::memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    a.sin_port = port_net;
    return a;
}
inline bool bind_loopback(sock_t s, sockaddr_in& bound) {
    sockaddr_in a = loopback();
    if (bind(s, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0) return false;
    addr_len_t len = sizeof bound;
    return getsockname(s, reinterpret_cast<sockaddr*>(&bound), &len) == 0;
}
// True when `s` is readable (or, with `write`, writable) within the timeout.
inline bool wait_ready(sock_t s, bool write, int timeout_ms) {
    fd_set set;
    FD_ZERO(&set);
    FD_SET(s, &set);
    timeval tv;
    tv.tv_sec = timeout_ms / 1000;
    tv.tv_usec = (timeout_ms % 1000) * 1000;
    int n = select(static_cast<int>(s) + 1, write ? nullptr : &set, write ? &set : nullptr, nullptr, &tv);
    return n > 0;
}
// Reads exactly `len` bytes within one overall timeout per wait.
inline bool recv_exact(sock_t s, char* buf, int len, int timeout_ms, int& err) {
    int got = 0;
    while (got < len) {
        if (!wait_ready(s, false, timeout_ms)) { err = last_error(); return false; }
        int n = recv(s, buf + got, len - got, 0);
        if (n <= 0) { err = n == 0 ? 0 : last_error(); return false; }
        got += n;
    }
    return true;
}

inline bool udp_loopback(Sink log) {
    Socket server(SOCK_DGRAM, IPPROTO_UDP), client(SOCK_DGRAM, IPPROTO_UDP);
    if (!server.valid() || !client.valid()) return stage(log, "udp-loopback", false, failure("socket", last_error()));
    sockaddr_in server_addr, client_addr;
    if (!bind_loopback(server.s, server_addr)) return stage(log, "udp-loopback", false, failure("bind-server", last_error()));
    // The sender binds too, so the peer address the receiver reports is known.
    if (!bind_loopback(client.s, client_addr)) return stage(log, "udp-loopback", false, failure("bind-client", last_error()));
    const int size = static_cast<int>(sizeof kUdpPayload);
    if (sendto(client.s, kUdpPayload, size, kSendFlags, reinterpret_cast<sockaddr*>(&server_addr), sizeof server_addr) != size)
        return stage(log, "udp-loopback", false, failure("sendto", last_error()));
    if (!wait_ready(server.s, false, kTimeoutMs)) return stage(log, "udp-loopback", false, "select timeout");
    char buf[128];
    sockaddr_in from;
    addr_len_t from_len = sizeof from;
    int n = recvfrom(server.s, buf, sizeof buf, 0, reinterpret_cast<sockaddr*>(&from), &from_len);
    if (n < 0) return stage(log, "udp-loopback", false, failure("recvfrom", last_error()));
    if (n != size || std::memcmp(buf, kUdpPayload, size) != 0) return stage(log, "udp-loopback", false, "payload mismatch");
    if (from.sin_addr.s_addr != client_addr.sin_addr.s_addr || from.sin_port != client_addr.sin_port)
        return stage(log, "udp-loopback", false, "peer address mismatch");
    return stage(log, "udp-loopback", true, "port=" + std::to_string(ntohs(server_addr.sin_port)) + " bytes=" + std::to_string(n));
}

inline bool tcp_loopback(Sink log) {
    Socket listener(SOCK_STREAM, IPPROTO_TCP), client(SOCK_STREAM, IPPROTO_TCP);
    if (!listener.valid() || !client.valid()) return stage(log, "tcp-loopback", false, failure("socket", last_error()));
    sockaddr_in listen_addr;
    if (!bind_loopback(listener.s, listen_addr)) return stage(log, "tcp-loopback", false, failure("bind", last_error()));
    if (listen(listener.s, 1) != 0) return stage(log, "tcp-loopback", false, failure("listen", last_error()));
    if (!set_nonblocking(client.s)) return stage(log, "tcp-loopback", false, failure("nonblocking", last_error()));
    if (connect(client.s, reinterpret_cast<sockaddr*>(&listen_addr), sizeof listen_addr) != 0) {
        int err = last_error();
        if (!would_block(err)) return stage(log, "tcp-loopback", false, failure("connect", err));
        if (!wait_ready(client.s, true, kTimeoutMs)) return stage(log, "tcp-loopback", false, "connect timeout");
        int so_error = 0;
        addr_len_t so_len = sizeof so_error;
        if (getsockopt(client.s, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&so_error), &so_len) != 0 || so_error != 0)
            return stage(log, "tcp-loopback", false, failure("connect", so_error));
    }
    if (!wait_ready(listener.s, false, kTimeoutMs)) return stage(log, "tcp-loopback", false, "accept timeout");
    Socket accepted(accept(listener.s, nullptr, nullptr));
    if (!accepted.valid()) return stage(log, "tcp-loopback", false, failure("accept", last_error()));
    char buf[128];
    int err = 0;
    const int request = static_cast<int>(sizeof kTcpRequest), reply = static_cast<int>(sizeof kTcpReply);
    if (send(client.s, kTcpRequest, request, kSendFlags) != request) return stage(log, "tcp-loopback", false, failure("send-request", last_error()));
    if (!recv_exact(accepted.s, buf, request, kTimeoutMs, err) || std::memcmp(buf, kTcpRequest, request) != 0)
        return stage(log, "tcp-loopback", false, failure("recv-request", err));
    if (send(accepted.s, kTcpReply, reply, kSendFlags) != reply) return stage(log, "tcp-loopback", false, failure("send-reply", last_error()));
    if (!recv_exact(client.s, buf, reply, kTimeoutMs, err) || std::memcmp(buf, kTcpReply, reply) != 0)
        return stage(log, "tcp-loopback", false, failure("recv-reply", err));
    return stage(log, "tcp-loopback", true, "port=" + std::to_string(ntohs(listen_addr.sin_port)) + " bytes=" + std::to_string(request + reply));
}

// Telemetry only: none of this can fail the probe. The UDP connect() to a
// public resolver sends nothing; it asks the stack for a route.
inline void outbound_route(Sink log) {
    addrinfo hints;
    std::memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    addrinfo* res = nullptr;
    int rc = getaddrinfo("localhost", "0", &hints, &res);
    log(stage_line("dns-localhost", "INFO", rc == 0 && res ? "resolved" : "getaddrinfo=" + std::to_string(rc)).c_str());
    if (res) freeaddrinfo(res);

    Socket udp(SOCK_DGRAM, IPPROTO_UDP);
    if (!udp.valid()) { log(stage_line("outbound-route", "INFO", failure("socket", last_error())).c_str()); return; }
    sockaddr_in remote;
    std::memset(&remote, 0, sizeof remote);
    remote.sin_family = AF_INET;
    remote.sin_port = htons(53);
    inet_pton(AF_INET, "1.1.1.1", &remote.sin_addr);
    if (!set_nonblocking(udp.s)) { log(stage_line("outbound-route", "INFO", failure("nonblocking", last_error())).c_str()); return; }
    if (connect(udp.s, reinterpret_cast<sockaddr*>(&remote), sizeof remote) != 0) {
        log(stage_line("outbound-route", "INFO", "udp-connect 1.1.1.1:53 " + failure("blocked", last_error())).c_str());
        return;
    }
    sockaddr_in local;
    addr_len_t len = sizeof local;
    char text[INET_ADDRSTRLEN] = "?";
    if (getsockname(udp.s, reinterpret_cast<sockaddr*>(&local), &len) == 0) inet_ntop(AF_INET, &local.sin_addr, text, sizeof text);
    log(stage_line("outbound-route", "INFO", std::string("udp-connect 1.1.1.1:53 ok local=") + text).c_str());
}

// ---- outbound TCP dial and UDP round trip (issues #179, #180) -----------------
// No Steam address is built in: the real CM list comes from the Steam Directory
// at run time, so the caller names the endpoint. Nothing is contacted without one.
struct Endpoint {
    std::string host;
    unsigned short port = 0;
    bool set() const { return !host.empty() && port != 0; }
};
struct Options {
    Endpoint tcp;   // a Steam CM, for the TCP dial
    Endpoint udp;   // a STUN server (or any responder that answers a datagram)
    int timeout_ms = 3000;
};
enum class Outcome { Skipped, Ok, Refused, Timeout, Error };
struct Probe {
    Outcome outcome = Outcome::Skipped;
    int error = 0;            // the OS error (WSA code on Windows, errno elsewhere), 0 when none
    long long latency_ms = 0;
    int bytes = 0;            // UDP reply size
    bool stun = false;        // the reply is a STUN Binding success for our transaction
};

// The wait and the clock are injectable so every outcome, and the exact latency
// printed for it, is reproducible offline.
inline long long steady_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
// Like wait_ready, plus the error set: Windows reports a failed connect there.
inline bool wait_ready_or_error(sock_t s, bool write, int timeout_ms) {
    fd_set set, err;
    FD_ZERO(&set);
    FD_ZERO(&err);
    FD_SET(s, &set);
    FD_SET(s, &err);
    timeval tv;
    tv.tv_sec = timeout_ms / 1000;
    tv.tv_usec = (timeout_ms % 1000) * 1000;
    return select(static_cast<int>(s) + 1, write ? nullptr : &set, write ? &set : nullptr, &err, &tv) > 0;
}
struct Hooks {
    bool (*wait)(sock_t, bool write, int timeout_ms) = wait_ready_or_error;
    long long (*now_ms)() = steady_ms;
};

inline bool is_refused(int e) {
#ifdef _WIN32
    return e == WSAECONNREFUSED || e == WSAECONNRESET;   // a UDP ICMP unreachable surfaces as a reset
#else
    return e == ECONNREFUSED || e == ECONNRESET;
#endif
}
inline const char* outcome_name(Outcome o) {
    switch (o) {
        case Outcome::Skipped: return "skipped";
        case Outcome::Ok: return "ok";
        case Outcome::Refused: return "refused";
        case Outcome::Timeout: return "timeout";
        case Outcome::Error: return "failed";
    }
    return "?";
}
inline bool resolve_v4(const Endpoint& ep, int socktype, sockaddr_in& out, int& gai) {
    addrinfo hints;
    std::memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_INET;
    hints.ai_socktype = socktype;
    addrinfo* res = nullptr;
    gai = getaddrinfo(ep.host.c_str(), std::to_string(ep.port).c_str(), &hints, &res);
    if (gai != 0 || !res) { if (res) freeaddrinfo(res); return false; }
    std::memcpy(&out, res->ai_addr, sizeof out);
    freeaddrinfo(res);
    return true;
}
inline std::string address_text(const sockaddr_in& a) {
    char text[INET_ADDRSTRLEN] = "?";
    inet_ntop(AF_INET, &a.sin_addr, text, sizeof text);
    return text;
}

// One non-blocking connect with a tight timeout; the socket is closed on every path.
inline Probe tcp_dial(const sockaddr_in& remote, int timeout_ms, const Hooks& hooks = Hooks()) {
    Probe p;
    p.outcome = Outcome::Error;
    Socket sock(SOCK_STREAM, IPPROTO_TCP);
    if (!sock.valid() || !set_nonblocking(sock.s)) { p.error = last_error(); return p; }
    const long long start = hooks.now_ms();
    auto done = [&](Outcome o, int error) { p.outcome = o; p.error = error; p.latency_ms = hooks.now_ms() - start; return p; };
    if (connect(sock.s, reinterpret_cast<const sockaddr*>(&remote), sizeof remote) == 0) return done(Outcome::Ok, 0);
    int err = last_error();
    if (!would_block(err)) return done(is_refused(err) ? Outcome::Refused : Outcome::Error, err);
    if (!hooks.wait(sock.s, true, timeout_ms)) return done(Outcome::Timeout, 0);
    int so_error = 0;
    addr_len_t so_len = sizeof so_error;
    if (getsockopt(sock.s, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&so_error), &so_len) != 0) return done(Outcome::Error, last_error());
    if (so_error != 0) return done(is_refused(so_error) ? Outcome::Refused : Outcome::Error, so_error);
    return done(Outcome::Ok, 0);
}

// STUN Binding request (RFC 8489): type 0x0001, length 0, magic cookie, a
// 12-byte transaction id. RFC 8489 §6 recommends a random id; a fixed id is
// acceptable here because the result is INFO telemetry only.
static const char kStunTxn[12] = {'x', 'b', 'n', '-', 'p', 'r', 'o', 'b', 'e', '-', '0', '1'};
inline std::string stun_binding_request() {
    std::string m("\x00\x01\x00\x00\x21\x12\xa4\x42", 8);
    m.append(kStunTxn, sizeof kStunTxn);
    return m;
}
// A Binding success (0x0101) echoing our cookie and transaction id.
inline bool is_stun_success(const char* data, int n) {
    static const unsigned char head[8] = {0x01, 0x01, 0, 0, 0x21, 0x12, 0xa4, 0x42};
    return n >= 20 && std::memcmp(data, head, 2) == 0 && std::memcmp(data + 4, head + 4, 4) == 0 &&
           std::memcmp(data + 8, kStunTxn, sizeof kStunTxn) == 0;
}

// One datagram out, wait for any datagram back. The connect() only sets the
// route; the send is the first packet. An ICMP unreachable shows up as a
// refused receive.
inline Probe udp_exchange(const sockaddr_in& remote, const std::string& payload, int timeout_ms, const Hooks& hooks = Hooks()) {
    Probe p;
    p.outcome = Outcome::Error;
    Socket sock(SOCK_DGRAM, IPPROTO_UDP);
    if (!sock.valid() || connect(sock.s, reinterpret_cast<const sockaddr*>(&remote), sizeof remote) != 0) { p.error = last_error(); return p; }
    const long long start = hooks.now_ms();
    auto done = [&](Outcome o, int error) { p.outcome = o; p.error = error; p.latency_ms = hooks.now_ms() - start; return p; };
    const int size = static_cast<int>(payload.size());
    if (send(sock.s, payload.data(), size, kSendFlags) != size) return done(Outcome::Error, last_error());
    if (!hooks.wait(sock.s, false, timeout_ms)) return done(Outcome::Timeout, 0);
    char reply[512];
    int n = recv(sock.s, reply, sizeof reply, 0);
    if (n < 0) { int err = last_error(); return done(is_refused(err) ? Outcome::Refused : Outcome::Error, err); }
    p.bytes = n;
    p.stun = is_stun_success(reply, n);
    return done(Outcome::Ok, 0);
}

inline std::string describe(const Probe& p, int timeout_ms) {
    std::string text = outcome_name(p.outcome);
    if (p.outcome == Outcome::Ok && p.bytes) text += " bytes=" + std::to_string(p.bytes) + " stun=" + (p.stun ? "yes" : "no");
    if (p.outcome == Outcome::Refused || p.outcome == Outcome::Error) text += " error=" + std::to_string(p.error);
    if (p.outcome == Outcome::Timeout) text += " timeout_ms=" + std::to_string(timeout_ms);
    return text + " latency_ms=" + std::to_string(p.latency_ms);
}
// Both stages log INFO only: an offline console or a firewalled runner is not a defect.
inline Probe outbound_stage(Sink log, const char* name, const Endpoint& ep, int socktype, int timeout_ms, const Hooks& hooks) {
    Probe p;
    if (!ep.set()) { log(stage_line(name, "INFO", "not-configured").c_str()); return p; }
    const std::string target = ep.host + ":" + std::to_string(ep.port);
    sockaddr_in remote;
    int gai = 0;
    if (!resolve_v4(ep, socktype, remote, gai)) {
        p.outcome = Outcome::Error;
        p.error = gai;
        log(stage_line(name, "INFO", target + " resolve-failed getaddrinfo=" + std::to_string(gai)).c_str());
        return p;
    }
    p = socktype == SOCK_STREAM ? tcp_dial(remote, timeout_ms, hooks) : udp_exchange(remote, stun_binding_request(), timeout_ms, hooks);
    log(stage_line(name, "INFO", target + " ip=" + address_text(remote) + " " + describe(p, timeout_ms)).c_str());
    return p;
}
// On Windows, callers outside run() must hold an initialized net_probe::Session.
inline Probe cm_tcp_dial(Sink log, const Endpoint& ep, int timeout_ms, const Hooks& hooks = Hooks()) {
    return outbound_stage(log, "cm-tcp-dial", ep, SOCK_STREAM, timeout_ms, hooks);
}
inline Probe udp_roundtrip(Sink log, const Endpoint& ep, int timeout_ms, const Hooks& hooks = Hooks()) {
    return outbound_stage(log, "udp-roundtrip", ep, SOCK_DGRAM, timeout_ms, hooks);
}

// 0 when every required local stage passed. A stage that fails does not stop
// the ones after it, so one run shows the whole picture.
inline int run(Sink log, const Options& options) {
    Session session;
    if (!stage(log, "wsastartup", session.ok, session.ok ? "" : failure("WSAStartup", session.error))) return 1;
    bool udp = udp_loopback(log);
    bool tcp = tcp_loopback(log);
    outbound_route(log);
    cm_tcp_dial(log, options.tcp, options.timeout_ms);
    udp_roundtrip(log, options.udp, options.timeout_ms);
    return udp && tcp ? 0 : 1;
}
inline int run(Sink log) { return run(log, Options()); }
}
