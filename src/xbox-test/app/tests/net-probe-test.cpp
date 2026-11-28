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

    std::puts("net-probe-test PASS");
    return 0;
}
