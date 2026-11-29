// SPDX-License-Identifier: GPL-3.0-or-later
// The launcher's socket diagnostic (net_probe.h), off-device: the same Winsock
// calls the console runs, here on the host's loopback. Only the local stages
// can fail the probe; the outbound route is telemetry and must never decide it.
#include "../net_probe.h"
#include <cassert>
#include <cstdio>
#include <string>
#include <vector>

static std::vector<std::string> g_lines;
static void sink(const char* line) { g_lines.push_back(line); }

static bool has(const std::string& prefix) {
    for (auto& l : g_lines) if (l.rfind(prefix, 0) == 0) return true;
    return false;
}

// ---- outbound TCP dial and UDP round trip (issues #179, #180) ----------------
// Offline and deterministic: the "remote" is always a listener this test owns on
// loopback, the clock is faked (every reading advances 5 ms, so a dial's latency
// is exactly 5), and the timeout path injects a wait that never becomes ready.
static long long g_clock;
static long long fake_now() { return g_clock += 5; }
static bool never_ready(net_probe::sock_t, bool, int) { return false; }
static net_probe::Hooks fake_clock_hooks() { net_probe::Hooks h; h.now_ms = fake_now; return h; }

// UDP responder: serviced from inside the client's wait, so no threads are needed.
static net_probe::sock_t g_server = net_probe::kBadSock;
static int g_reply_mode;   // 0 STUN success, 1 garbage, 2 silence
static std::string g_seen;
static bool responder_wait(net_probe::sock_t client, bool write, int ms) {
    using namespace net_probe;
    if (g_reply_mode == 2) return false;
    char buf[512];
    sockaddr_in from;
    addr_len_t len = sizeof from;
    const bool ready = wait_ready(g_server, false, kTimeoutMs);
    if (!ready) return false;
    int n = recvfrom(g_server, buf, sizeof buf, 0, reinterpret_cast<sockaddr*>(&from), &len);
    if (n <= 0) return false;
    g_seen.assign(buf, n);
    std::string reply("\x01\x01\x00\x00\x21\x12\xa4\x42", 8);
    reply.append(kStunTxn, sizeof kStunTxn);
    if (g_reply_mode == 1) reply = "nope";
    const int sent = sendto(g_server, reply.data(), static_cast<int>(reply.size()), kSendFlags, reinterpret_cast<sockaddr*>(&from), len);
    if (sent != static_cast<int>(reply.size())) return false;
    return wait_ready_or_error(client, write, ms);
}
// A loopback port nobody listens on: bind, note the port, close.
static unsigned short closed_port(int type, int proto) {
    using namespace net_probe;
    Socket s(type, proto);
    sockaddr_in bound;
    assert(s.valid() && bind_loopback(s.s, bound));
    return ntohs(bound.sin_port);
}

static void outbound_dial_and_udp() {
    using namespace net_probe;
    Session session;
    assert(session.ok);

    // Nothing is contacted without an endpoint.
    g_lines.clear();
    assert(cm_tcp_dial(sink, Endpoint(), 1000).outcome == Outcome::Skipped);
    assert(udp_roundtrip(sink, Endpoint(), 1000).outcome == Outcome::Skipped);
    assert(has("NET-PROBE STAGE cm-tcp-dial INFO not-configured"));
    assert(has("NET-PROBE STAGE udp-roundtrip INFO not-configured"));

    // TCP success against a listener that never accepts: the handshake is the kernel's.
    Socket listener(SOCK_STREAM, IPPROTO_TCP);
    sockaddr_in listen_addr;
    assert(listener.valid() && bind_loopback(listener.s, listen_addr) && listen(listener.s, 4) == 0);
    Endpoint tcp{"127.0.0.1", ntohs(listen_addr.sin_port)};
    const std::string target = "127.0.0.1:" + std::to_string(tcp.port);
    g_lines.clear();
    Probe p = cm_tcp_dial(sink, tcp, 1000, fake_clock_hooks());
    assert(p.outcome == Outcome::Ok && p.error == 0 && p.latency_ms == 5);
    assert(has("NET-PROBE STAGE cm-tcp-dial INFO " + target + " ip=127.0.0.1 ok latency_ms=5"));

    // TCP timeout: the wait reports no answer, so the dial gives up and says how long it waited.
    Hooks silent = fake_clock_hooks();
    silent.wait = never_ready;
    g_lines.clear();
    p = cm_tcp_dial(sink, tcp, 1000, silent);
    assert(p.outcome == Outcome::Timeout && p.latency_ms == 5);
    assert(has("NET-PROBE STAGE cm-tcp-dial INFO " + target + " ip=127.0.0.1 timeout timeout_ms=1000 latency_ms=5"));

    // TCP refused: the port was just freed, so the stack answers with a reset.
    // Use >=3000 ms because Windows retries SYN after RST for ~2 s before failing.
    Endpoint shut{"127.0.0.1", closed_port(SOCK_STREAM, IPPROTO_TCP)};
    g_lines.clear();
    p = cm_tcp_dial(sink, shut, 3000, fake_clock_hooks());
    assert(p.outcome == Outcome::Refused && is_refused(p.error) && p.error != 0 && p.latency_ms == 5);
    assert(has("NET-PROBE STAGE cm-tcp-dial INFO 127.0.0.1:" + std::to_string(shut.port) + " ip=127.0.0.1 refused error=" + std::to_string(p.error) + " latency_ms=5"));

    // The STUN message the UDP stage sends, and what counts as an answer to it.
    const std::string request = stun_binding_request();
    assert(request.size() == 20 && request.compare(0, 8, std::string("\x00\x01\x00\x00\x21\x12\xa4\x42", 8)) == 0);
    std::string success("\x01\x01\x00\x00\x21\x12\xa4\x42", 8);
    success.append(kStunTxn, sizeof kStunTxn);
    assert(is_stun_success(success.data(), 20));
    assert(!is_stun_success(success.data(), 19));
    std::string wrong_txn = success; wrong_txn[19] ^= 1;
    assert(!is_stun_success(wrong_txn.data(), 20));
    std::string error_type = success; error_type[1] = 0x11;
    assert(!is_stun_success(error_type.data(), 20));

    // UDP round trip against a loopback responder: the datagram really arrives and a reply really returns.
    Socket server(SOCK_DGRAM, IPPROTO_UDP);
    sockaddr_in server_addr;
    assert(server.valid() && bind_loopback(server.s, server_addr));
    g_server = server.s;
    Endpoint udp{"127.0.0.1", ntohs(server_addr.sin_port)};
    Hooks answering = fake_clock_hooks();
    answering.wait = responder_wait;
    g_reply_mode = 0; g_seen.clear(); g_lines.clear();
    p = udp_roundtrip(sink, udp, 1000, answering);
    assert(p.outcome == Outcome::Ok && p.bytes == 20 && p.stun && p.latency_ms == 5);
    assert(g_seen == request);
    assert(has("NET-PROBE STAGE udp-roundtrip INFO 127.0.0.1:" + std::to_string(udp.port) + " ip=127.0.0.1 ok bytes=20 stun=yes latency_ms=5"));

    // A reply that is not STUN still proves the path, and is labelled as such.
    g_reply_mode = 1; g_lines.clear();
    p = udp_roundtrip(sink, udp, 1000, answering);
    assert(p.outcome == Outcome::Ok && p.bytes == 4 && !p.stun);
    assert(has("NET-PROBE STAGE udp-roundtrip INFO 127.0.0.1:" + std::to_string(udp.port) + " ip=127.0.0.1 ok bytes=4 stun=no latency_ms=5"));

    // UDP timeout: the responder stays silent.
    g_reply_mode = 2; g_lines.clear();
    p = udp_roundtrip(sink, udp, 1000, answering);
    assert(p.outcome == Outcome::Timeout && p.bytes == 0 && p.latency_ms == 5);
    assert(has("NET-PROBE STAGE udp-roundtrip INFO 127.0.0.1:" + std::to_string(udp.port) + " ip=127.0.0.1 timeout timeout_ms=1000 latency_ms=5"));

    // UDP refused: nothing listens, so the stack reports the ICMP unreachable.
    Endpoint dead{"127.0.0.1", closed_port(SOCK_DGRAM, IPPROTO_UDP)};
    g_lines.clear();
    p = udp_roundtrip(sink, dead, 1000, fake_clock_hooks());
    assert(p.outcome == Outcome::Refused && is_refused(p.error) && p.error != 0);
    assert(has("NET-PROBE STAGE udp-roundtrip INFO 127.0.0.1:" + std::to_string(dead.port) + " ip=127.0.0.1 refused error=" + std::to_string(p.error)));

    // Inside run(): the stages follow the route stage and can never decide the verdict.
    Options options;
    options.tcp = shut;
    options.udp = dead;
    g_lines.clear();
    assert(run(sink, options) == 0);
    size_t route = 0, dial = 0, round = 0;
    for (size_t i = 0; i < g_lines.size(); ++i) {
        if (g_lines[i].rfind("NET-PROBE STAGE outbound-route INFO", 0) == 0) route = i;
        if (g_lines[i].rfind("NET-PROBE STAGE cm-tcp-dial INFO", 0) == 0) dial = i;
        if (g_lines[i].rfind("NET-PROBE STAGE udp-roundtrip INFO", 0) == 0) round = i;
    }
    assert(route != 0 && dial > route && round > dial);
    assert(g_lines[dial].find(" refused error=") != std::string::npos && g_lines[round].find(" refused error=") != std::string::npos);
    for (size_t i = dial; i <= round; ++i) assert(g_lines[i].find(" PASS") == std::string::npos && g_lines[i].find(" FAIL") == std::string::npos);

    // run() without options contacts no one and says so.
    g_lines.clear();
    assert(run(sink) == 0);
    assert(has("NET-PROBE STAGE cm-tcp-dial INFO not-configured") && has("NET-PROBE STAGE udp-roundtrip INFO not-configured"));
}

int main() {
    using namespace net_probe;

    // Line format: one grep-able prefix, verdict word, optional detail.
    assert(stage_line("x", "PASS", "") == "NET-PROBE STAGE x PASS");
    assert(stage_line("x", "FAIL", "a=1") == "NET-PROBE STAGE x FAIL a=1");

    assert(udp_loopback(sink));
    assert(has("NET-PROBE STAGE udp-loopback PASS "));
    g_lines.clear();
    assert(tcp_loopback(sink));
    assert(has("NET-PROBE STAGE tcp-loopback PASS "));

    // The outbound stage is informational: whatever the host's network does,
    // it logs INFO lines and nothing in it can read as PASS or FAIL.
    g_lines.clear();
    outbound_route(sink);
    assert(has("NET-PROBE STAGE dns-localhost INFO"));
    assert(has("NET-PROBE STAGE outbound-route INFO"));
    for (auto& l : g_lines) assert(l.find(" PASS") == std::string::npos && l.find(" FAIL") == std::string::npos);

    // The whole run passes on loopback alone, in stage order.
    g_lines.clear();
    assert(run(sink) == 0);
    assert(g_lines.size() >= 5);
    assert(g_lines[0].rfind("NET-PROBE STAGE wsastartup PASS", 0) == 0);
    assert(g_lines[1].rfind("NET-PROBE STAGE udp-loopback PASS", 0) == 0);
    assert(g_lines[2].rfind("NET-PROBE STAGE tcp-loopback PASS", 0) == 0);
    assert(has("NET-PROBE STAGE outbound-route INFO"));

    outbound_dial_and_udp();

    std::puts("net-probe-test PASS");
    return 0;
}
