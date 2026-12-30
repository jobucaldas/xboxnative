// SPDX-License-Identifier: GPL-3.0-or-later
// Off-device checks for cooperative PE32 worker threads and the PE32 watchdog:
//   (a) a worker body signals an event its creator awaits, then blocks on an INFINITE
//       wait nothing can satisfy: the creator's wait returns and the body is parked;
//   (b) MsgWaitForMultipleObjects forwards its real timeout to the heartbeat (>= 500 ms);
//   (c) the watchdog reports a stalled host call, stays quiet on a fresh heartbeat, and
//       joins on normal and exceptional exit.
// Runs in-memory i686 code and thunks, so it needs no cross compiler. Built with ASan and
// UBSan by x86-coop-wait.sh. A hang guard turns a livelock into a failure, not a stuck run.
#include <algorithm>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <map>
#include <mutex>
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

// Host-side native event backend. Events are flags, and wait_multiple blocks on a condition variable up to the
// caller's timeout, the way a host event object does. Any-mode waits take the lowest signaled handle; wait-all
// acquires only once every handle is signaled. Auto-reset events are consumed by the handles that were acquired.
struct FakeNative {
    std::mutex m; std::condition_variable cv;
    std::map<uintptr_t, bool> signaled, manual;
    std::vector<uint32_t> timeouts;  // every timeout a wait asked for, in order
    uintptr_t last = 0;
    uintptr_t create(bool manual_reset, bool initial) {
        std::lock_guard<std::mutex> lk(m);
        last = 0x7100u + 4u * uintptr_t(signaled.size());
        signaled[last] = initial; manual[last] = manual_reset;
        return last;
    }
    void set(uintptr_t h) {
        { std::lock_guard<std::mutex> lk(m); signaled[h] = true; }
        cv.notify_all();
    }
    size_t waits() { std::lock_guard<std::mutex> lk(m); return timeouts.size(); }
    uint32_t wait_multiple(const uintptr_t* handles, uint32_t count, bool wait_all, uint32_t timeout) {
        std::unique_lock<std::mutex> lk(m);
        timeouts.push_back(timeout);
        if (hook) { auto h = hook; lk.unlock(); h(); lk.lock(); }
        auto first = [&]() -> uint32_t {
            if (wait_all) {
                for (uint32_t i = 0; i < count; ++i) if (!signaled[handles[i]]) return 0xffffffffu;
                return 0u;
            }
            for (uint32_t i = 0; i < count; ++i) if (signaled[handles[i]]) return i;
            return 0xffffffffu;
        };
        auto ready = [&] { return first() != 0xffffffffu; };
        if (timeout == 0xffffffffu) cv.wait(lk, ready);
        else if (timeout) cv.wait_for(lk, std::chrono::milliseconds(timeout), ready);
        const uint32_t hit = first();
        if (hit == 0xffffffffu) return 258u;
        for (uint32_t i = wait_all ? 0u : hit; i < (wait_all ? count : hit + 1u); ++i)
            if (!manual[handles[i]]) signaled[handles[i]] = false;
        return hit;
    }
    uint32_t max_timeout() { std::lock_guard<std::mutex> lk(m); uint32_t r = 0; for (uint32_t t : timeouts) if (t != 0xffffffffu) r = std::max(r, t); return r; }
    bool saw_infinite() { std::lock_guard<std::mutex> lk(m); return std::count(timeouts.begin(), timeouts.end(), 0xffffffffu) != 0; }
    std::function<void()> hook;  // runs on the waiting thread at the start of each wait, before it blocks
};

// Guest surface on an in-memory image: TEB and stack at 0x1000-0x30000, code at 0x40000, thunks at 0x7FFE0000.
struct GuestRig {
    Memory mem; ThunkTable th; Host host; Registry reg; Guest g{mem, host, reg}; Cpu cpu{mem, th};
    void enable_native(FakeNative& f) {
        host.native_events.create = [&f](bool manual_reset, bool initial) { return f.create(manual_reset, initial); };
        host.native_events.set = [&f](uintptr_t h) { f.set(h); };
        host.native_events.wait_multiple = [&f](const uintptr_t* hs, uint32_t n, bool all, uint32_t t) { return f.wait_multiple(hs, n, all, t); };
    }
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

// (a2) A worker's INFINITE native wait that a host producer signals inside the bounded slice returns
// normally: the body is not parked and finishes with its own exit code (77).
static void test_worker_native_wait_satisfied_by_host() {
    FakeNative native;
    GuestRig rig;
    rig.enable_native(native);
    constexpr uint32_t CODE = 0x40000;
    const uint32_t wait_one = rig.stub("kernel32.dll", "WaitForSingleObject", Conv::Stdcall, 2);
    const uint32_t ev = rig.call("kernel32.dll", "CreateEventA", {0, 0, 0, 0});
    const uintptr_t native_h = native.last;
    // Body: push INFINITE; push ev; call WaitForSingleObject; mov eax, 77; ret
    std::vector<uint8_t> code;
    code.push_back(0x68); put32(code, 0xFFFFFFFFu);
    code.push_back(0x68); put32(code, ev);
    code.push_back(0xE8); put32(code, wait_one - (CODE + uint32_t(code.size()) + 4));
    code.push_back(0xB8); put32(code, 77);
    code.push_back(0xC3);
    rig.mem.write_bytes(CODE, code.data(), uint32_t(code.size()));
    rig.mem.protect(CODE, 4096, PROT_R | PROT_W | PROT_X);
    // The host producer signals after the worker's first bounded wait has started (bounded so a regression cannot stall it).
    std::thread producer([&] {
        for (int i = 0; i < 2000 && native.waits() == 0; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        native.set(native_h);
    });
    const uint32_t thread = rig.call("kernel32.dll", "CreateThread", {0, 0, CODE, 0, 0, 0});
    rig.call("kernel32.dll", "GetExitCodeThread", {thread, 0x3000});  // a poll is a yield point: the body runs here
    producer.join();
    EXPECT(rig.mem.r32(0x3000) == 77u, "worker exit code %u, want 77 (its wait completed)", rig.mem.r32(0x3000));
    EXPECT(rig.host.err.find("parked") == std::string::npos, "worker parked although the host signaled inside the slice: %s", rig.host.err.c_str());
    EXPECT(std::count(native.timeouts.begin(), native.timeouts.end(), uint32_t(Host::WORKER_PARK_SLICE_MS)) > 0,
           "the worker's INFINITE native wait never used the bounded slice");
}

// (c) A worker that parks without signaling the creator's object leaves the creator's own INFINITE wait
// unsatisfied, so that wait faults. A main-thread INFINITE wait on an unsignaled object faults with no worker.
static void test_creator_wait_faults_after_park() {
    constexpr uint32_t CODE = 0x40000;
    {
        GuestRig rig;
        const uint32_t wait_one = rig.stub("kernel32.dll", "WaitForSingleObject", Conv::Stdcall, 2);
        const uint32_t ev_other = rig.call("kernel32.dll", "CreateEventA", {0, 0, 0, 0});
        const uint32_t ev_never = rig.call("kernel32.dll", "CreateEventA", {0, 0, 0, 0});
        // Body: push INFINITE; push ev_never; call WaitForSingleObject; ret (parks; never signals ev_other)
        std::vector<uint8_t> code;
        code.push_back(0x68); put32(code, 0xFFFFFFFFu);
        code.push_back(0x68); put32(code, ev_never);
        code.push_back(0xE8); put32(code, wait_one - (CODE + uint32_t(code.size()) + 4));
        code.push_back(0xC3);
        rig.mem.write_bytes(CODE, code.data(), uint32_t(code.size()));
        rig.mem.protect(CODE, 4096, PROT_R | PROT_W | PROT_X);
        rig.call("kernel32.dll", "CreateThread", {0, 0, CODE, 0, 0, 0});
        bool faulted = false;
        try { rig.call("kernel32.dll", "WaitForSingleObject", {ev_other, 0xFFFFFFFFu}); }
        catch (const Fault& f) { faulted = std::string(f.what()).find("unsignaled infinite wait") != std::string::npos; }
        EXPECT(faulted, "creator's INFINITE wait after a worker park did not fault cleanly");
        EXPECT(rig.host.err.find("worker thread parked in WaitForSingleObject") != std::string::npos,
               "worker park not reported before the creator's fault");
    }
    {
        GuestRig solo;  // no worker at all: the main thread is never parked
        const uint32_t lone = solo.call("kernel32.dll", "CreateEventA", {0, 0, 0, 0});
        bool faulted = false;
        try { solo.call("kernel32.dll", "WaitForSingleObject", {lone, 0xFFFFFFFFu}); }
        catch (const Fault& f) { faulted = std::string(f.what()).find("unsignaled infinite wait") != std::string::npos; }
        EXPECT(faulted, "main-thread INFINITE wait on an unsignaled object did not fault");
    }
}

// A main-thread INFINITE wait on a native-backed event is sliced (never a host INFINITE), so these hold:
// a host producer wakes it within a slice, nothing-can-wake faults within the cap, and a worker queued during
// the wait is pumped between slices.
static long elapsed_ms(std::chrono::steady_clock::time_point t0) {
    return (long)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
}
static bool faults_unsupported(const std::function<void()>& fn, const char* needle) {
    try { fn(); }
    catch (const Fault& f) { return f.kind == FaultKind::Unsupported && std::string(f.what()).find(needle) != std::string::npos; }
    return false;
}

static void test_main_infinite_native_wait_woken_by_host() {
    FakeNative native;
    GuestRig rig;
    rig.enable_native(native);
    const uint32_t ev = rig.call("kernel32.dll", "CreateEventA", {0, 0, 0, 0});
    const uintptr_t native_h = native.last;
    std::thread producer([&] { std::this_thread::sleep_for(std::chrono::milliseconds(80)); native.set(native_h); });
    const auto t0 = std::chrono::steady_clock::now();
    uint32_t r = rig.call("kernel32.dll", "WaitForSingleObject", {ev, 0xFFFFFFFFu});
    const long took = elapsed_ms(t0);
    producer.join();
    EXPECT(r == 0u, "main INFINITE native wait returned %u, want WAIT_OBJECT_0", r);
    EXPECT(took < 1000, "wake took %ld ms", took);
    EXPECT(!native.saw_infinite(), "main INFINITE wait reached the host unsliced");
    EXPECT(native.max_timeout() <= Guest::kMainWaitSliceMs, "slice %u ms exceeds %u", native.max_timeout(), Guest::kMainWaitSliceMs);
    // The auto-reset event was consumed by the wake.
    EXPECT(rig.call("kernel32.dll", "WaitForSingleObject", {ev, 0}) == 258u, "auto-reset native event not consumed by the wake");

    // The same for WaitForMultipleObjects (any and all).
    const uint32_t ev2 = rig.call("kernel32.dll", "CreateEventA", {0, 0, 0, 0});
    const uintptr_t native_h2 = native.last;
    rig.mem.w32(0x3100, ev); rig.mem.w32(0x3104, ev2);
    std::thread producer2([&] { std::this_thread::sleep_for(std::chrono::milliseconds(80)); native.set(native_h2); });
    r = rig.call("kernel32.dll", "WaitForMultipleObjects", {2, 0x3100, 0, 0xFFFFFFFFu});
    producer2.join();
    EXPECT(r == 1u, "WaitForMultipleObjects(any) returned %u, want 1", r);
    std::thread producer3([&] { std::this_thread::sleep_for(std::chrono::milliseconds(80)); native.set(native_h); native.set(native_h2); });
    r = rig.call("kernel32.dll", "WaitForMultipleObjects", {2, 0x3100, 1, 0xFFFFFFFFu});
    producer3.join();
    EXPECT(r == 0u, "WaitForMultipleObjects(all) returned %u, want 0", r);
    EXPECT(!native.saw_infinite(), "a main INFINITE multi wait reached the host unsliced");
}

static void test_main_infinite_native_wait_bounded() {
    FakeNative native;
    GuestRig rig;
    rig.enable_native(native);
    rig.g.main_infinite_wait_cap_ms = 150;
    const uint32_t ev = rig.call("kernel32.dll", "CreateEventA", {0, 0, 0, 0});
    const uint32_t ev2 = rig.call("kernel32.dll", "CreateEventA", {0, 0, 0, 0});
    const uintptr_t native_h2 = native.last;
    const uint32_t guest_only = rig.call("kernel32.dll", "CreateSemaphoreA", {0, 0, 1, 0});  // guest-only, unsignaled
    rig.mem.w32(0x3100, ev); rig.mem.w32(0x3104, ev2); rig.mem.w32(0x3108, guest_only);

    auto t0 = std::chrono::steady_clock::now();
    EXPECT(faults_unsupported([&] { rig.call("kernel32.dll", "WaitForSingleObject", {ev, 0xFFFFFFFFu}); }, "unsignaled infinite wait"),
           "single native INFINITE wait with no producer did not fault");
    EXPECT(faults_unsupported([&] { rig.call("kernel32.dll", "WaitForMultipleObjects", {2, 0x3100, 0, 0xFFFFFFFFu}); }, "unsignaled infinite wait"),
           "any-mode native INFINITE wait with no producer did not fault");
    EXPECT(faults_unsupported([&] { rig.call("kernel32.dll", "WaitForMultipleObjects", {2, 0x3100, 1, 0xFFFFFFFFu}); }, "unsignaled infinite wait"),
           "wait-all native INFINITE wait with no producer did not fault");
    EXPECT(faults_unsupported([&] { rig.call("kernel32.dll", "WaitForMultipleObjects", {3, 0x3100, 0, 0xFFFFFFFFu}); }, "unsignaled infinite wait"),
           "mixed native+guest any-mode INFINITE wait with no producer did not fault");
    const long took = elapsed_ms(t0);
    EXPECT(took < 2000, "four bounded faults took %ld ms", took);
    EXPECT(!native.saw_infinite(), "a bounded main wait reached the host unsliced");

    // A faulted wait-all consumed nothing: one signaled auto-reset event is still signaled, and the guest semaphore keeps its count.
    native.set(native_h2);
    EXPECT(faults_unsupported([&] { rig.call("kernel32.dll", "WaitForMultipleObjects", {2, 0x3100, 1, 0xFFFFFFFFu}); }, "unsignaled infinite wait"),
           "wait-all with one unsignaled event did not fault");
    EXPECT(rig.call("kernel32.dll", "WaitForSingleObject", {ev2, 0}) == 0u, "a faulted wait-all consumed a signaled native event");

    // Finite timeouts stay exact: a short timed native wait times out in roughly its own length, not the cap.
    t0 = std::chrono::steady_clock::now();
    EXPECT(rig.call("kernel32.dll", "WaitForSingleObject", {ev, 30}) == 258u, "finite native wait did not time out");
    EXPECT(rig.call("kernel32.dll", "WaitForMultipleObjects", {2, 0x3100, 0, 30}) == 258u, "finite any-mode wait did not time out");
    EXPECT(elapsed_ms(t0) < 140, "finite waits took %ld ms", elapsed_ms(t0));
}

// A worker queued while the main thread is inside its sliced wait (here from the host wait hook, on the main thread)
// is pumped after an idle slice, signals the awaited event, and satisfies the wait before the 150 ms cap expires.
static void test_main_infinite_native_wait_pumps_workers() {
    constexpr uint32_t CODE = 0x40000;
    for (int variant = 0; variant < 3; ++variant) {  // 0: single, 1: any, 2: all
        FakeNative native;
        GuestRig rig;
        rig.enable_native(native);
        rig.g.main_infinite_wait_cap_ms = 150;
        const uint32_t set_event = rig.stub("kernel32.dll", "SetEvent", Conv::Stdcall, 1);
        const uint32_t ev = rig.call("kernel32.dll", "CreateEventA", {0, 0, 0, 0});
        // Body: push ev; call SetEvent; ret
        std::vector<uint8_t> code;
        code.push_back(0x68); put32(code, ev);
        code.push_back(0xE8); put32(code, set_event - (CODE + uint32_t(code.size()) + 4));
        code.push_back(0xC3);
        rig.mem.write_bytes(CODE, code.data(), uint32_t(code.size()));
        rig.mem.protect(CODE, 4096, PROT_R | PROT_W | PROT_X);
        rig.mem.w32(0x3100, ev);
        int waits = 0;
        native.hook = [&] { if (++waits == 2) rig.call("kernel32.dll", "CreateThread", {0, 0, CODE, 0, 0, 0}); };  // after the first slice timed out
        uint32_t r = 0xdeadbeefu; bool threw = false;
        const auto t0 = std::chrono::steady_clock::now();
        try {
            r = variant == 0 ? rig.call("kernel32.dll", "WaitForSingleObject", {ev, 0xFFFFFFFFu})
                             : rig.call("kernel32.dll", "WaitForMultipleObjects", {1, 0x3100, variant == 2 ? 1u : 0u, 0xFFFFFFFFu});
        } catch (const Fault& f) { threw = true; printf("  fault: %s\n", f.what()); }
        EXPECT(!threw && r == 0u, "variant %d: wait with a queued worker returned %u (threw=%d), want 0", variant, r, int(threw));
        EXPECT(elapsed_ms(t0) < 1000, "variant %d: pumped wait took %ld ms", variant, elapsed_ms(t0));
    }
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
    test_worker_native_wait_satisfied_by_host();
    test_creator_wait_faults_after_park();
    test_main_infinite_native_wait_woken_by_host();
    test_main_infinite_native_wait_bounded();
    test_main_infinite_native_wait_pumps_workers();
    test_msgwait_heartbeat();
    test_watchdog_stalled_host_call();
    test_watchdog_quiet_and_join();
    if (failures) { printf("X86-COOP-WAIT FAIL: %d check(s)\n", failures); return 1; }
    printf("X86-COOP-WAIT PASS: a worker that signals then blocks on an INFINITE wait is parked, not spun; a main-thread INFINITE native wait is sliced (host wake, bounded fault, worker pump); MsgWaitForMultipleObjects forwards its real timeout to the heartbeat; the PE32 watchdog reports a stalled host call and joins on every exit\n");
    return 0;
}
