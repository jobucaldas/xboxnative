// SPDX-License-Identifier: GPL-3.0-or-later
// Off-device checks for cooperative PE32 worker threads and the PE32 watchdog:
//   (a) a worker body signals an event its creator awaits, then blocks on an INFINITE
//       wait nothing can satisfy: the creator's wait returns and the body is parked;
//   (b) MsgWaitForMultipleObjects forwards its real timeout to the heartbeat (>= 500 ms);
//   (c) the watchdog reports a stalled host call, stays quiet on a fresh heartbeat, and
//       joins on normal and exceptional exit.
// Runs in-memory i686 code and thunks, so it needs no cross compiler. Built with ASan and
// UBSan by x86-coop-wait.sh. A hang guard turns a livelock into a failure, not a stuck run.
#include <cctype>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <stdexcept>
#include <string>
#include <thread>
#include <unistd.h>
#include <vector>
#include "../host/x86/x86_play.h"

using namespace x86;

static int failures = 0;
#define EXPECT(c, ...) do { if (!(c)) { ++failures; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static void put32(std::vector<uint8_t>& code, uint32_t v) { for (unsigned i = 0; i < 4; ++i) code.push_back(uint8_t(v >> (8 * i))); }

// Guest surface on an in-memory image: TEB and stack at 0x1000-0x30000, code at 0x40000, thunks at 0x7FFE0000.
struct GuestRig {
    Memory mem; ThunkTable th; Host host; Registry reg; Guest g{mem, host, reg}; Cpu cpu{mem, th};
    GuestRig() {
        mem.map(0x1000, 0x30000, PROT_R | PROT_W);
        mem.map(0x40000, 0x1000, PROT_R | PROT_W | PROT_X);
        th.base = 0x7FFE0000; map_thunk_page(mem, th);
        cpu.dbt_enabled = false;
        g.cur_teb = 0x1000;
        host.tick_count = [] { return uint64_t(0); };
        g.register_all();
        cpu.reg[ESP] = 0x2f000; cpu.fs_base = 0x1000;
    }
    // Registry keys are lowercase; callers pass the SDK spelling.
    static std::pair<std::string, std::string> key(const char* dll, const char* name) {
        std::string d = dll, n = name;
        for (auto& ch : d) ch = char(std::tolower((unsigned char)ch));
        for (auto& ch : n) ch = char(std::tolower((unsigned char)ch));
        return {d, n};
    }
    // Calls a registered surface routine the way a stdcall caller would: arguments at ESP+4 and up.
    uint32_t call(const char* dll, const char* name, std::initializer_list<uint32_t> args) {
        unsigned i = 0;
        for (uint32_t v : args) mem.w32(cpu.reg[ESP] + 4 + 4 * i++, v);
        return reg.map.at(key(dll, name)).fn(cpu);
    }
    // A thunk stub guest code can call, backed by the registered routine.
    uint32_t stub(const char* dll, const char* name, Conv conv, unsigned argc) {
        return th.add(Thunk{dll, name, conv, argc, reg.map.at(key(dll, name)).fn});
    }
};

// (a) The body signals ev_signal, then waits forever on ev_never, which nothing signals.
// Without the park the body would fault or spin inside the creator's wait.
static void test_worker_signal_then_block() {
    GuestRig rig;
    constexpr uint32_t CODE = 0x40000;
    const uint32_t set_event = rig.stub("kernel32.dll", "SetEvent", Conv::Stdcall, 1);
    const uint32_t wait_one = rig.stub("kernel32.dll", "WaitForSingleObject", Conv::Stdcall, 2);
    const uint32_t ev_signal = rig.call("kernel32.dll", "CreateEventA", {0, 0, 0, 0});  // auto-reset, unsignaled
    const uint32_t ev_never = rig.call("kernel32.dll", "CreateEventA", {0, 0, 0, 0});
    // Body: push ev_signal; call SetEvent; push INFINITE; push ev_never; call WaitForSingleObject; ret
    std::vector<uint8_t> code;
    auto call_to = [&](uint32_t target) { code.push_back(0xE8); put32(code, target - (CODE + uint32_t(code.size()) + 4)); };
    code.push_back(0x68); put32(code, ev_signal); call_to(set_event);
    code.push_back(0x68); put32(code, 0xFFFFFFFFu);
    code.push_back(0x68); put32(code, ev_never); call_to(wait_one);
    code.push_back(0xC3);
    rig.mem.write_bytes(CODE, code.data(), uint32_t(code.size()));
    rig.mem.protect(CODE, 4096, PROT_R | PROT_W | PROT_X);

    const uint32_t thread = rig.call("kernel32.dll", "CreateThread", {0, 0, CODE, 0, 0, 0});
    uint32_t result = 0xdeadbeefu; bool threw = false;
    try { result = rig.call("kernel32.dll", "WaitForSingleObject", {ev_signal, 0xFFFFFFFFu}); }
    catch (const Fault& f) { threw = true; printf("  fault: %s\n", f.what()); }
    EXPECT(!threw, "creator wait faulted instead of parking the body");
    EXPECT(result == 0, "creator wait returned %u, want 0 (the body signaled it)", result);
    EXPECT(rig.host.err.find("worker thread parked in WaitForSingleObject") != std::string::npos,
           "no park diagnostic on stderr: %s", rig.host.err.c_str());
    EXPECT(rig.cpu.reg[ESP] == 0x2f000, "creator stack not restored after the park");
    // A parked body never finished, so GetExitCodeThread answers STILL_ACTIVE (259).
    rig.call("kernel32.dll", "GetExitCodeThread", {thread, 0x3000});
    EXPECT(rig.mem.r32(0x3000) == 259u, "parked thread exit code %u, want STILL_ACTIVE 259", rig.mem.r32(0x3000));
}

// (b) MsgWaitForMultipleObjects with no handles and a wake mask: a 499 ms wait stays under the
// heartbeat threshold, a 500 ms wait reports the heartbeat before its polling loop starts.
static void test_msgwait_heartbeat() {
    GuestRig rig;
    rig.cpu.trace_fault_context = true;
    std::vector<std::string> lines;
    rig.cpu.diag = [&](const std::string& s) { lines.push_back(s); };
    uint32_t r = rig.call("user32.dll", "MsgWaitForMultipleObjects", {0, 0, 0, 499, 0x4FF});
    EXPECT(r == 258u, "499 ms MsgWait returned %u, want WAIT_TIMEOUT", r);
    EXPECT(lines.empty(), "a 499 ms MsgWait emitted a heartbeat");
    r = rig.call("user32.dll", "MsgWaitForMultipleObjects", {0, 0, 0, 500, 0x4FF});
    EXPECT(r == 258u, "500 ms MsgWait returned %u, want WAIT_TIMEOUT", r);
    EXPECT(lines.size() == 1 && lines[0].rfind("PE32 heartbeat: ", 0) == 0,
           "a 500 ms MsgWait emitted %zu line(s), want one heartbeat", lines.size());
}

// (c) A host call stalls 300 ms with no heartbeat; a 50 ms watchdog reports it during the stall.
static void test_watchdog_stalled_host_call() {
    Memory mem; ThunkTable thunks; Cpu cpu{mem, thunks};
    constexpr uint32_t CODE = 0x10000, STACK = 0x30000;
    cpu.dbt_enabled = false; thunks.base = 0x7FFE0000; map_thunk_page(mem, thunks);
    mem.map(CODE, 4096, PROT_R | PROT_W); mem.map(STACK, 4096, PROT_R | PROT_W);
    const uint32_t stub = thunks.add(Thunk{"user32.dll", "StallForTest", Conv::Stdcall, 0, [](Cpu&) -> uint32_t {
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        return 0;
    }});
    const uint32_t rel = stub - (CODE + 5);
    const std::vector<uint8_t> code = {0xE8, uint8_t(rel), uint8_t(rel >> 8), uint8_t(rel >> 16), uint8_t(rel >> 24), 0xF4};
    mem.write_bytes(CODE, code.data(), uint32_t(code.size()));
    mem.protect(CODE, 4096, PROT_R | PROT_X);
    cpu.trace_fault_context = true;
    cpu.eip = CODE; cpu.reg[ESP] = STACK + 4096 - 16;

    std::vector<std::string> lines;  // written only by the watchdog thread until its guard joins
    bool stopped = false;
    {
        Pe32Watchdog watchdog(cpu.watch, [&](const std::string& s) { lines.push_back(s); },
                              std::chrono::milliseconds(50), std::chrono::milliseconds(5));
        try { cpu.run(0); } catch (const Fault& f) { stopped = f.kind == FaultKind::Unsupported && f.eip == CODE + 5; }
    }
    EXPECT(stopped, "stalled-call program did not reach its trailing hlt");
    EXPECT(cpu.watch.host_call_ns.load() == 0, "host call marker still set after the call returned");
    char want[48];
    snprintf(want, sizeof want, "last_import=0x%08x", stub);
    bool reported = false;
    for (const auto& l : lines)
        if (l.rfind("PE32 watchdog: ", 0) == 0 && l.find(want) != std::string::npos) reported = true;
    EXPECT(reported, "no watchdog line naming the stalled stub during the stall (%zu line(s))", lines.size());
}

// The watchdog stays silent with no host call or a fresh heartbeat, and its destructor joins
// on exceptional exit too (an unjoined std::thread would std::terminate this test).
static void test_watchdog_quiet_and_join() {
    using clock = std::chrono::steady_clock;
    std::vector<std::string> lines;
    auto sink = [&](const std::string& s) { lines.push_back(s); };

    Cpu::WatchSnapshot idle;
    { Pe32Watchdog w(idle, sink, std::chrono::milliseconds(20), std::chrono::milliseconds(5));
      std::this_thread::sleep_for(std::chrono::milliseconds(60)); }
    EXPECT(lines.empty(), "idle watchdog reported %zu line(s)", lines.size());

    Cpu::WatchSnapshot busy;
    const int64_t now_ns = Cpu::steady_ns(clock::now());
    busy.host_call_ns = now_ns; busy.heartbeat_ns = now_ns;
    { Pe32Watchdog w(busy, sink, std::chrono::seconds(5), std::chrono::milliseconds(5));
      std::this_thread::sleep_for(std::chrono::milliseconds(30)); }
    EXPECT(lines.empty(), "fresh heartbeat inside a host call still reported");

    const auto t0 = clock::now();
    try { Pe32Watchdog w(idle, sink, std::chrono::seconds(5), std::chrono::milliseconds(5)); throw std::runtime_error("unwind"); }
    catch (const std::runtime_error&) {}
    const auto joined_in = std::chrono::duration_cast<std::chrono::milliseconds>(clock::now() - t0).count();
    EXPECT(joined_in < 1000, "watchdog join after an exception took %lld ms", (long long)joined_in);
}

int main() {
    // Hang guard: a livelock fails the run rather than blocking it.
    std::signal(SIGALRM, [](int) {
        const char m[] = "x86-coop-wait: hang guard fired\n";
        (void)!write(2, m, sizeof m - 1);
        _exit(124);
    });
    alarm(60);
    test_worker_signal_then_block();
    test_msgwait_heartbeat();
    test_watchdog_stalled_host_call();
    test_watchdog_quiet_and_join();
    if (failures) { printf("X86-COOP-WAIT FAIL: %d check(s)\n", failures); return 1; }
    printf("X86-COOP-WAIT PASS: a worker that signals then blocks on an INFINITE wait is parked, not spun; MsgWaitForMultipleObjects forwards its real timeout to the heartbeat; the PE32 watchdog reports a stalled host call and joins on every exit\n");
    return 0;
}
