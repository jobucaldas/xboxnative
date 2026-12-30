// SPDX-License-Identifier: GPL-3.0-or-later
// Off-device test for resumable cooperative worker threads (#634, #637):
// 1) Runs the freestanding PE32 fixture exercising event handshakes, WaitForMultipleObjects
//    (any & all), semaphore/mutex/thread-handle wakes, multi-worker chaining, TLS/stack/
//    register/x87/SSE preservation across park/resume, TerminateThread on a parked worker,
//    and unwakeable shutdown joins; plus condition variable (SRW exclusive/shared, CS), timed
//    wait and Sleep deadline, completion port and self-SuspendThread parks.
// 2) Exercises a native-event-backed worker wake driven by a background host thread while
//    the main guest thread waits for the worker's completion event.
// 3) Checks that a condition variable waiter parked in SleepConditionVariableSRW leaves no
//    waiter count (condition_queues) or SRW lock state behind when terminated or abandoned.
// Usage: x86-worker-resume <checks-image>
#include <algorithm>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include "../host/x86/x86_play.h"
using namespace x86;

static std::vector<uint8_t> slurp(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) { std::fprintf(stderr, "cannot open %s\n", path.c_str()); std::exit(2); }
    return {std::istreambuf_iterator<char>(f), {}};
}

namespace {
struct FakeNative {
    std::mutex m;
    std::condition_variable cv;
    std::map<uintptr_t, bool> signaled, manual;
    uintptr_t create(bool manual_reset, bool initial) {
        std::lock_guard<std::mutex> lk(m);
        uintptr_t h = 0x7100u + 4u * uintptr_t(signaled.size());
        signaled[h] = initial;
        manual[h] = manual_reset;
        return h;
    }
    void set(uintptr_t h) {
        { std::lock_guard<std::mutex> lk(m); signaled[h] = true; }
        cv.notify_all();
    }
    uint32_t wait_multiple(const uintptr_t* handles, uint32_t count, bool wait_all, uint32_t timeout) {
        std::unique_lock<std::mutex> lk(m);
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
};

struct GuestRig {
    Memory mem; ThunkTable th; Host host; Registry reg; Guest g{mem, host, reg}; Cpu cpu{mem, th};
    GuestRig() {
        mem.map(0x1000, 0x30000, PROT_R | PROT_W);
        mem.map(0x40000, 0x2000, PROT_R | PROT_W | PROT_X);
        mem.stack_reserve_base = 0x10000;
        mem.stack_top = 0x30000;
        th.base = 0x7FFE0000; map_thunk_page(mem, th);
        cpu.dbt_enabled = false;
        g.cur_teb = 0x1000;
        host.tick_count = [] { return uint64_t(0); };
        g.register_all();
        cpu.reg[ESP] = 0x2f000; cpu.fs_base = 0x1000;
    }
    static std::pair<std::string, std::string> key(const char* dll, const char* name) {
        std::string d = dll, n = name;
        for (auto& ch : d) ch = char(std::tolower(static_cast<unsigned char>(ch)));
        for (auto& ch : n) ch = char(std::tolower(static_cast<unsigned char>(ch)));
        return {d, n};
    }
    uint32_t call(const char* dll, const char* name, std::initializer_list<uint32_t> args) {
        unsigned i = 0;
        for (uint32_t v : args) mem.w32(cpu.reg[ESP] + 4 + 4 * i++, v);
        return reg.map.at(key(dll, name)).fn(cpu);
    }
    uint32_t stub(const char* dll, const char* name, Conv conv, unsigned argc) {
        return th.add(Thunk{dll, name, conv, argc, reg.map.at(key(dll, name)).fn});
    }
};

// Worker parks on a native-backed event (INFINITE); a host thread signals that native event
// after 120 ms while the main thread waits INFINITE on a guest completion event that the worker
// signals once resumed. Proves native-event probe resumes work end-to-end.
static bool test_native_event_worker_resume() {
    FakeNative native;
    GuestRig rig;
    rig.host.native_events.create = [&native](bool manual_reset, bool initial) { return native.create(manual_reset, initial); };
    rig.host.native_events.set = [&native](uintptr_t h) { native.set(h); };
    rig.host.native_events.wait_multiple = [&native](const uintptr_t* hs, uint32_t n, bool all, uint32_t t) {
        return native.wait_multiple(hs, n, all, t);
    };

    const uint32_t wfso = rig.stub("kernel32.dll", "WaitForSingleObject", Conv::Stdcall, 2);
    const uint32_t setev = rig.stub("kernel32.dll", "SetEvent", Conv::Stdcall, 1);

    const uint32_t ev_host = rig.call("kernel32.dll", "CreateEventA", {0, 0, 0, 0});
    const uint32_t ev_done = rig.call("kernel32.dll", "CreateEventA", {0, 1, 0, 0});
    // Strip native backing on ev_done so main waits in main_pump_wait and probes parked ev_host!
    rig.g.sync_objects[rig.g.sync_handles[ev_done]].native_event = 0;
    const uintptr_t host_native = rig.g.sync_objects[rig.g.sync_handles[ev_host]].native_event;
    if (!host_native) { std::printf("x86-worker-resume: ev_host has no native_event\n"); return false; }

    const uint32_t code_va = 0x40000u;
    const uint32_t out_va = 0x41000u;
    std::vector<uint8_t> code;
    auto push32 = [&](uint32_t v) {
        code.push_back(0x68);
        for (int i = 0; i < 4; ++i) code.push_back(uint8_t(v >> (8 * i)));
    };
    auto call_rel = [&](uint32_t target) {
        code.push_back(0xE8);
        uint32_t rel = target - (code_va + uint32_t(code.size()) + 4u);
        for (int i = 0; i < 4; ++i) code.push_back(uint8_t(rel >> (8 * i)));
    };
    push32(0xFFFFFFFFu);
    push32(ev_host);
    call_rel(wfso);
    code.push_back(0xA3);  // mov [out_va], eax
    for (int i = 0; i < 4; ++i) code.push_back(uint8_t(out_va >> (8 * i)));
    push32(ev_done);
    call_rel(setev);
    code.push_back(0xB8);  // mov eax, 0x55
    for (int i = 0; i < 4; ++i) code.push_back(uint8_t(0x55u >> (8 * i)));
    code.push_back(0xC2); code.push_back(0x04); code.push_back(0x00);  // ret 4
    rig.mem.write_bytes(code_va, code.data(), uint32_t(code.size()));
    rig.mem.w32(out_va, 0xDEADBEEFu);

    const uint32_t h_worker = rig.call("kernel32.dll", "CreateThread", {0, 0, code_va, 0, 0, 0});
    if (!h_worker) { std::printf("x86-worker-resume: CreateThread failed\n"); return false; }

    std::thread producer([&]() {
        std::this_thread::sleep_for(std::chrono::milliseconds(120));
        native.set(host_native);
    });

    const uint32_t wait_r = rig.call("kernel32.dll", "WaitForSingleObject", {ev_done, 0xFFFFFFFFu});
    producer.join();
    const uint32_t join_r = rig.call("kernel32.dll", "WaitForSingleObject", {h_worker, 0xFFFFFFFFu});
    const uint32_t worker_wait_r = rig.mem.r32(out_va);
    const uint32_t exit_code = rig.g.thread_exit_codes.count(h_worker) ? rig.g.thread_exit_codes[h_worker] : 0u;
    if (wait_r != 0 || join_r != 0 || worker_wait_r != 0 || exit_code != 0x55u) {
        std::printf("x86-worker-resume: native wake failed wait=%u join=%u worker_r=0x%x exit=0x%x\n",
                    wait_r, join_r, worker_wait_r, exit_code);
        return false;
    }
    std::printf("x86-worker-resume: native-event worker probe wake ok\n");
    return true;
}
// Two workers park in SleepConditionVariableSRW(INFINITE): the first is ended by TerminateThread, the second is woken
// while the main thread holds the SRW lock (so it cannot resume) and then abandoned by an unwakeable INFINITE join.
// Each time the variable's waiter count must drop back, with no queue entry or lock state left behind.
static bool test_condvar_waiter_cleanup() {
    GuestRig rig;
    rig.mem.w32(0x1000 + 0x24, 0x1004u);  // the main thread's TEB thread id, so it can own the SRW lock
    const uint32_t acq = rig.stub("kernel32.dll", "AcquireSRWLockExclusive", Conv::Stdcall, 1);
    const uint32_t rel = rig.stub("kernel32.dll", "ReleaseSRWLockExclusive", Conv::Stdcall, 1);
    const uint32_t sleep_cv = rig.stub("kernel32.dll", "SleepConditionVariableSRW", Conv::Stdcall, 4);
    const uint32_t code_va = 0x40000u, cv = 0x41100u, lock = 0x41104u;
    std::vector<uint8_t> code;
    auto push32 = [&](uint32_t v) {
        code.push_back(0x68);
        for (int i = 0; i < 4; ++i) code.push_back(uint8_t(v >> (8 * i)));
    };
    auto call_rel = [&](uint32_t target) {
        code.push_back(0xE8);
        uint32_t rel32 = target - (code_va + uint32_t(code.size()) + 4u);
        for (int i = 0; i < 4; ++i) code.push_back(uint8_t(rel32 >> (8 * i)));
    };
    push32(lock); call_rel(acq);
    push32(0); push32(0xFFFFFFFFu); push32(lock); push32(cv); call_rel(sleep_cv);
    push32(lock); call_rel(rel);
    code.push_back(0xB8); for (int i = 0; i < 4; ++i) code.push_back(uint8_t(0x99u >> (8 * i)));  // mov eax, 0x99
    code.push_back(0xC2); code.push_back(0x04); code.push_back(0x00);                              // ret 4
    rig.mem.write_bytes(code_va, code.data(), uint32_t(code.size()));
    rig.mem.w32(cv, 0); rig.mem.w32(lock, 0);

    auto waiters = [&]() -> uint32_t {
        auto it = rig.g.condition_queues.find(cv);
        return it == rig.g.condition_queues.end() ? 0u : it->second.waiters;
    };
    bool ok = true;
    auto check = [&](bool cond, const char* what) {
        if (!cond) { std::printf("x86-worker-resume: condvar cleanup: %s FAILED (waiters=%u queues=%zu srw=%zu)\n", what, waiters(),
                                 rig.g.condition_queues.size(), rig.g.srw_locks.size()); ok = false; }
    };

    const uint32_t h1 = rig.call("kernel32.dll", "CreateThread", {0, 0, code_va, 0, 0, 0});
    rig.call("kernel32.dll", "SwitchToThread", {});
    check(rig.g.find_parked(h1) != rig.g.parked_workers.end() && waiters() == 1u && rig.g.srw_locks.empty() && rig.mem.r32(lock) == 0,
          "parked waiter counted with its lock released");
    rig.call("kernel32.dll", "TerminateThread", {h1, 0x78u});
    check(rig.g.find_parked(h1) == rig.g.parked_workers.end() && rig.g.thread_exit_codes[h1] == 0x78u && !rig.g.condition_queues.count(cv),
          "TerminateThread dropped the waiter");

    const uint32_t h2 = rig.call("kernel32.dll", "CreateThread", {0, 0, code_va, 0, 0, 0});
    rig.call("kernel32.dll", "SwitchToThread", {});
    check(rig.g.find_parked(h2) != rig.g.parked_workers.end() && waiters() == 1u, "second waiter parked");
    rig.call("kernel32.dll", "AcquireSRWLockExclusive", {lock});
    rig.call("kernel32.dll", "WakeConditionVariable", {cv});
    rig.call("kernel32.dll", "SwitchToThread", {});
    check(rig.g.find_parked(h2) != rig.g.parked_workers.end() && waiters() == 1u, "woken waiter stays parked while its lock is held");
    rig.g.main_infinite_wait_cap_ms = 100u;
    const uint32_t join = rig.call("kernel32.dll", "WaitForSingleObject", {h2, 0xFFFFFFFFu});
    check(join == 0 && rig.g.find_parked(h2) == rig.g.parked_workers.end() && !rig.g.thread_exit_codes.count(h2) && !rig.g.condition_queues.count(cv),
          "abandoned woken waiter dropped its count");
    rig.call("kernel32.dll", "ReleaseSRWLockExclusive", {lock});
    check(rig.g.srw_locks.empty() && rig.mem.r32(lock) == 0, "no SRW lock state left behind");
    if (ok) std::printf("x86-worker-resume: condition variable waiter counts cleaned on terminate/abandon ok\n");
    return ok;
}
}  // namespace

int main(int argc, char** argv) {
    if (argc != 2) { std::fprintf(stderr, "usage: x86-worker-resume <checks-image>\n"); return 2; }

    std::string out;
    const PlayResult ok = run_image(slurp(argv[1]), "worker-resume", "worker-resume",
                                    [&out](const std::string& s) { out += s; }, nullptr, 500ull * 1000 * 1000);
    std::printf("%s", out.c_str());
    if (!ok.fault.empty()) {
        std::printf("x86-worker-resume: fault kind=%s %s\n", ok.fault_kind.c_str(), ok.fault.c_str());
        return 1;
    }
    if (!ok.finished || ok.exit_code != 42) {
        std::printf("x86-worker-resume: finished=%d exit=%u\n", ok.finished ? 1 : 0, ok.exit_code);
        return 1;
    }
    if (out.find("worker-resume: all checks passed\n") == std::string::npos) return 1;
    if (!test_native_event_worker_resume()) return 1;
    if (!test_condvar_waiter_cleanup()) return 1;
    return 0;
}
