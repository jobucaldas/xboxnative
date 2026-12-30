// SPDX-License-Identifier: GPL-3.0-or-later
// Offline checks for the wave 12 runtime fixes (issue #565):
//   (1) a cooperative worker body that keeps timing out on finite waits is parked after kMaxWorkerIdleWaits in a row
//       (SleepConditionVariableSRW/queue_wait, WaitForSingleObject, WaitForMultipleObjects), fewer still time out at once;
//   (2) the legacy unprefixed MMX instructions, with MM0..MM7 aliased onto the x87 registers, and the SSE/SSE2 forms
//       that share their opcodes unchanged;
//   (3) Process32FirstW and Process32NextW over the same snapshot cursor as the ANSI forms;
//   (4) the bounded D3D9 mode and device-type trace sink choice (route_trace, else the PE32 diagnostics).
// Item (4) is the helper the Windows-only COM lambdas call: on Linux the helper and its sinks run here, and the lambdas
// themselves are compiled only by a Windows build (see x86-wave12-runtime-mmx.sh for the syntax-only check).
// Runs in-memory i686 code and thunks, so it needs no cross compiler. Built with ASan and UBSan by the .sh wrapper.
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <string>
#include <type_traits>
#include <vector>
#include "../host/x86/x86_play.h"

using namespace x86;
using u64 = uint64_t;

static int failures = 0;
#define EXPECT(c, ...) do { if (!(c)) { ++failures; std::printf("FAIL %s:%d: ", __FILE__, __LINE__); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)

struct Rig {
    Memory mem; ThunkTable th; Host host; Registry reg; Guest g{mem, host, reg}; Cpu cpu{mem, th};
    Rig() {
        mem.map(0x1000, 0x30000, PROT_R | PROT_W);
        mem.map(0x40000, 0x1000, PROT_R | PROT_W | PROT_X);
        mem.map(0x50000, 0x1000, PROT_R);  // readable, not writable
        th.base = 0x7FFE0000; map_thunk_page(mem, th);
        cpu.dbt_enabled = false;
        g.cur_teb = 0x1000;
        host.tick_count = [] { return uint64_t(0); };
        g.register_all();
        cpu.reg[ESP] = 0x2f000; cpu.fs_base = 0x1000;
        mem.w32(cpu.fs_base + 0x24, 5);
    }
    static std::pair<std::string, std::string> key(const char* dll, const char* name) {
        std::string d = dll, n = name;
        for (auto& ch : d) ch = char(std::tolower((unsigned char)ch));
        for (auto& ch : n) ch = char(std::tolower((unsigned char)ch));
        return {d, n};
    }
    uint32_t call(const char* dll, const char* name, std::initializer_list<uint32_t> args) {
        unsigned i = 0;
        for (uint32_t v : args) mem.w32(cpu.reg[ESP] + 4 + 4 * i++, v);
        mem.w32(cpu.fs_base + 0x34, 0);
        return reg.map.at(key(dll, name)).fn(cpu);
    }
    uint32_t error() { return mem.r32(cpu.fs_base + 0x34); }
};

// ---- (1) worker idle waits ----

// Runs `wait` (one finite worker wait that times out, true when it reported the timeout) as a worker body would:
// the first kMaxWorkerIdleWaits - 1 return at once and count, the next parks the body with the repeated-timeout note.
template <class F> static void expect_streak(Rig& r, const char* what, F wait) {
    using clock = std::chrono::steady_clock;
    const auto t = clock::now();
    r.g.in_thread_body = true; r.g.worker_idle_waits = 0; r.host.err.clear();
    for (uint32_t i = 1; i < Guest::kMaxWorkerIdleWaits; ++i) {
        bool timed_out = false;
        try { timed_out = wait(); } catch (...) { EXPECT(false, "%s: wait %u threw", what, i); }
        EXPECT(timed_out && r.g.worker_idle_waits == i, "%s: wait %u returned %d, streak %u", what, i, int(timed_out), r.g.worker_idle_waits);
        EXPECT(r.host.err.empty(), "%s: wait %u wrote a note", what, i);
    }
    bool parked = false;
    try { wait(); } catch (const Guest::ThreadPark&) { parked = true; } catch (const Fault&) {}
    EXPECT(parked, "%s: wait %u did not park the body", what, Guest::kMaxWorkerIdleWaits);
    EXPECT(r.host.err.find("repeated timed waits") != std::string::npos && r.host.err.find(what) != std::string::npos, "%s: note is '%s'", what, r.host.err.c_str());
    r.g.in_thread_body = false;
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(clock::now() - t).count();
    EXPECT(ms < 500, "%s: the streak took %lld ms", what, (long long)ms);
}

static void test_worker_idle_waits() {
    constexpr uint32_t kCv = 0x3200, kSrw = 0x3210, kHandles = 0x3000;
    {
        Rig r;
        const uint32_t e1 = r.call("kernel32.dll", "CreateEventA", {0, 0, 0, 0}), e2 = r.call("kernel32.dll", "CreateEventA", {0, 1, 0, 0});
        r.mem.w32(kHandles, e1); r.mem.w32(kHandles + 4, e2);
        // The guest-only paths: WaitForSingleObject, WaitForMultipleObjects any and all, and an empty handle list.
        expect_streak(r, "WaitForSingleObject", [&] { return r.call("kernel32.dll", "WaitForSingleObject", {e1, 30000}) == 258u; });
        expect_streak(r, "WaitForMultipleObjects", [&] { return r.call("kernel32.dll", "WaitForMultipleObjects", {2, kHandles, 0, 30000}) == 258u; });
        expect_streak(r, "WaitForMultipleObjects", [&] { return r.call("kernel32.dll", "WaitForMultipleObjects", {2, kHandles, 1, 30000}) == 258u; });
        expect_streak(r, "WaitForMultipleObjects", [&] { return r.g.sync_wait_multiple(r.cpu, 0, 0, false, 30000, true) == 258u; });
        // queue_wait through the SRW condition variable route: the lock is released for the wait and parks with it.
        expect_streak(r, "SleepConditionVariableSRW", [&] {
            if (!r.mem.r32(kSrw)) r.call("kernel32.dll", "AcquireSRWLockExclusive", {kSrw});
            const bool timed_out = r.call("kernel32.dll", "SleepConditionVariableSRW", {kCv, kSrw, 30000, 0}) == 0 && r.error() == 1460;
            return timed_out;
        });
        EXPECT(r.g.condition_queues[kCv].waiters == 0, "a parked queue_wait left a waiter behind");
        expect_streak(r, "RtlWaitOnAddress", [&] { return !r.g.queue_wait(r.cpu, r.g.address_queues, 0x3300, 30000, "RtlWaitOnAddress", nullptr); });
        EXPECT(r.g.address_queues[0x3300].waiters == 0, "a parked address wait left a waiter behind");
    }
    {
        // A success resets the streak, a zero-timeout poll does not count, and neither INFINITE nor the creator is counted.
        Rig r;
        const uint32_t ev = r.call("kernel32.dll", "CreateEventA", {0, 0, 0, 0}), sem = r.call("kernel32.dll", "CreateSemaphoreA", {0, 0, 4, 0});
        r.mem.w32(0x3000, ev);
        r.g.in_thread_body = true; r.g.worker_idle_waits = 0; r.host.err.clear();
        for (int round = 0; round < 3; ++round) {
            for (uint32_t i = 1; i < Guest::kMaxWorkerIdleWaits; ++i) EXPECT(r.call("kernel32.dll", "WaitForSingleObject", {ev, 10}) == 258u, "round %d timeout %u", round, i);
            EXPECT(r.g.worker_idle_waits == Guest::kMaxWorkerIdleWaits - 1, "streak before the wake is %u", r.g.worker_idle_waits);
            r.call("kernel32.dll", "SetEvent", {ev});
            EXPECT(r.call("kernel32.dll", "WaitForSingleObject", {ev, 10}) == 0u && r.g.worker_idle_waits == 0, "a signaled event resets the streak");
        }
        // Each acquisition kind resets it: semaphore, WaitForMultipleObjects (any and all) and queue_wait with a done() or a wake.
        auto idle = [&](uint32_t n) { r.g.worker_idle_waits = 0; for (uint32_t i = 0; i < n; ++i) r.call("kernel32.dll", "WaitForSingleObject", {ev, 10}); };
        r.call("kernel32.dll", "ReleaseSemaphore", {sem, 3, 0});
        idle(2); EXPECT(r.call("kernel32.dll", "WaitForSingleObject", {sem, 10}) == 0u && r.g.worker_idle_waits == 0, "a semaphore resets the streak");
        r.mem.w32(0x3004, sem);
        idle(2); EXPECT(r.call("kernel32.dll", "WaitForMultipleObjects", {1, 0x3004, 0, 10}) == 0u && r.g.worker_idle_waits == 0, "WaitForMultipleObjects any resets the streak");
        idle(2); EXPECT(r.call("kernel32.dll", "WaitForMultipleObjects", {1, 0x3004, 1, 10}) == 0u && r.g.worker_idle_waits == 0, "WaitForMultipleObjects all resets the streak");
        idle(2); EXPECT(r.g.queue_wait(r.cpu, r.g.condition_queues, 9, 10, "SleepConditionVariable", [] { return true; }) && r.g.worker_idle_waits == 0, "a done() queue_wait resets the streak");
        idle(2); r.g.condition_queues[9].wakes = 1;
        EXPECT(r.g.queue_wait(r.cpu, r.g.condition_queues, 9, 10, "SleepConditionVariable", nullptr) && r.g.worker_idle_waits == 0, "a woken queue_wait resets the streak");
        // Zero-timeout polls never count and never reset: any number of them leave a streak of two alone.
        idle(2);
        for (int i = 0; i < 50; ++i) {
            EXPECT(r.call("kernel32.dll", "WaitForSingleObject", {ev, 0}) == 258u, "poll %d", i);
            EXPECT(r.call("kernel32.dll", "WaitForMultipleObjects", {1, 0x3000, 0, 0}) == 258u, "multi poll %d", i);
            EXPECT(r.call("kernel32.dll", "WaitForMultipleObjects", {1, 0x3000, 1, 0}) == 258u, "multi all poll %d", i);
            EXPECT(!r.g.queue_wait(r.cpu, r.g.condition_queues, 9, 0, "SleepConditionVariable", nullptr), "queue poll %d", i);
        }
        EXPECT(r.g.worker_idle_waits == 2 && r.host.err.empty(), "polls moved the streak to %u", r.g.worker_idle_waits);
        EXPECT(r.call("kernel32.dll", "WaitForSingleObject", {ev, 10}) == 258u && r.g.worker_idle_waits == 3, "the third timeout still returns");
        // An INFINITE wait parks at once with its own note and leaves the streak out of it.
        r.g.worker_idle_waits = 0;
        bool parked = false;
        try { r.g.queue_wait(r.cpu, r.g.condition_queues, 9, 0xffffffffu, "SleepConditionVariable", nullptr); } catch (const Guest::ThreadPark&) { parked = true; } catch (const Fault&) {}
        EXPECT(parked && r.g.worker_idle_waits == 0 && r.host.err.find("INFINITE") != std::string::npos && r.host.err.find("repeated") == std::string::npos, "INFINITE note: %s", r.host.err.c_str());
        // The creator never counts and never parks.
        r.g.in_thread_body = false; r.g.worker_idle_waits = 0;
        for (int i = 0; i < 10; ++i) EXPECT(r.call("kernel32.dll", "WaitForSingleObject", {ev, 1}) == 258u, "creator wait %d", i);
        EXPECT(r.g.worker_idle_waits == 0, "the creator's waits counted %u", r.g.worker_idle_waits);
        // validate_only never waits, so it neither counts nor resets.
        r.g.in_thread_body = true; r.g.worker_idle_waits = 2;
        EXPECT(r.g.sync_wait_multiple(r.cpu, 1, 0x3000, false, 30000, false, true) == 0u && r.g.worker_idle_waits == 2, "validate_only touched the streak");
        r.g.in_thread_body = false;
    }
    {
        // Native events: the host wait times out, the streak counts, the fourth parks. A signaled host event resets it.
        Rig r;
        bool signal = false;
        r.host.native_events.create = [](bool, bool) { return uintptr_t(0x7100); };
        r.host.native_events.set = [](uintptr_t) {};
        r.host.native_events.wait_multiple = [&](const uintptr_t*, uint32_t, bool, uint32_t) { return signal ? 0u : 258u; };
        const uint32_t ev = r.call("kernel32.dll", "CreateEventA", {0, 0, 0, 0});
        r.mem.w32(0x3000, ev);
        expect_streak(r, "WaitForSingleObject", [&] { return r.call("kernel32.dll", "WaitForSingleObject", {ev, 30000}) == 258u; });
        expect_streak(r, "WaitForMultipleObjects", [&] { return r.call("kernel32.dll", "WaitForMultipleObjects", {1, 0x3000, 0, 30000}) == 258u; });
        expect_streak(r, "WaitForMultipleObjects", [&] { return r.call("kernel32.dll", "WaitForMultipleObjects", {1, 0x3000, 1, 30000}) == 258u; });
        r.g.in_thread_body = true; r.g.worker_idle_waits = 3;
        signal = true;
        EXPECT(r.call("kernel32.dll", "WaitForSingleObject", {ev, 30000}) == 0u && r.g.worker_idle_waits == 0, "a host-signaled single wait resets the streak");
        r.g.worker_idle_waits = 3;
        EXPECT(r.call("kernel32.dll", "WaitForMultipleObjects", {1, 0x3000, 0, 30000}) == 0u && r.g.worker_idle_waits == 0, "a host-signaled any wait resets the streak");
        r.g.worker_idle_waits = 3;
        EXPECT(r.call("kernel32.dll", "WaitForMultipleObjects", {1, 0x3000, 1, 30000}) == 0u && r.g.worker_idle_waits == 0, "a host-signaled all wait resets the streak");
        r.g.in_thread_body = false;
    }
    {
        // Each capped native slice counts as one wait. Three silent slices, a host signal on the fourth wait and three more
        // silent slices never reach four in a row, so the body is not parked; a fourth silent slice after that parks it.
        Rig r;
        std::vector<uint32_t> slices;
        uint32_t calls = 0;
        r.host.native_events.create = [](bool, bool) { return uintptr_t(0x7100); };
        r.host.native_events.set = [](uintptr_t) {};
        r.host.native_events.wait_multiple = [&](const uintptr_t*, uint32_t, bool, uint32_t t) { slices.push_back(t); return ++calls == 4 ? 0u : 258u; };
        const uint32_t ev = r.call("kernel32.dll", "CreateEventA", {0, 0, 0, 0});
        r.g.in_thread_body = true; r.g.worker_idle_waits = 0; r.host.err.clear();
        bool parked = false;
        try {
            for (int i = 1; i <= 7; ++i) {
                const uint32_t ret = r.call("kernel32.dll", "WaitForSingleObject", {ev, 30000});
                EXPECT(ret == (i == 4 ? 0u : 258u), "native wait %d returned %u", i, ret);
                EXPECT(r.g.worker_idle_waits == (i < 4 ? uint32_t(i) : i == 4 ? 0u : uint32_t(i - 4)), "native wait %d: streak %u", i, r.g.worker_idle_waits);
            }
        } catch (const Guest::ThreadPark&) { parked = true; } catch (const Fault&) {}
        EXPECT(!parked && r.host.err.empty() && slices.size() == 7, "a reset native streak parked the body (%zu waits, note '%s')", slices.size(), r.host.err.c_str());
        bool capped = !slices.empty();
        for (uint32_t t : slices) capped &= t == Host::WORKER_PARK_SLICE_MS;
        EXPECT(capped, "the native waits were not capped at one park slice");
        try { r.call("kernel32.dll", "WaitForSingleObject", {ev, 30000}); } catch (const Guest::ThreadPark&) { parked = true; } catch (const Fault&) {}
        EXPECT(parked && r.host.err.find("repeated timed waits") != std::string::npos, "the fourth silent slice did not park the body");
        r.g.in_thread_body = false;
    }
    {
        // ThreadScope keeps one streak per body: it starts at zero and the outer value comes back, even after a park.
        Rig r;
        r.g.worker_idle_waits = 2;
        {
            Guest::ThreadScope scope(r.g, r.cpu, 0x5000, {}, 1000000);
            EXPECT(r.g.in_thread_body && r.g.worker_idle_waits == 0, "a new body starts at zero (%u)", r.g.worker_idle_waits);
            r.g.worker_idle_waits = 3;
            try {
                Guest::ThreadScope inner(r.g, r.cpu, 0x6000, {}, 1000000);
                EXPECT(r.g.worker_idle_waits == 0, "a nested body starts at zero");
                r.g.worker_idle_waits = 1;
                throw Guest::ThreadPark{};
            } catch (const Guest::ThreadPark&) {}
            EXPECT(r.g.worker_idle_waits == 3, "the outer streak is back after a park (%u)", r.g.worker_idle_waits);
        }
        EXPECT(!r.g.in_thread_body && r.g.worker_idle_waits == 2, "the main thread's streak is back (%u)", r.g.worker_idle_waits);
    }
}

// ---- (2) MMX ----

// dst-lane reference model, written lane by lane and independent of the host SIMD the interpreter uses.
template <class T, class F> static u64 lanes(u64 a, u64 b, F f) {
    using U = std::make_unsigned_t<T>;
    constexpr unsigned bits = 8 * sizeof(T);
    u64 out = 0;
    for (unsigned i = 0; i < 64 / bits; ++i) {
        const T x = T(U(a >> (bits * i))), y = T(U(b >> (bits * i)));
        out |= u64(U(f(x, y))) << (bits * i);
    }
    return out;
}
static int64_t clampv(int64_t v, int64_t lo, int64_t hi) { return v < lo ? lo : v > hi ? hi : v; }
static u64 unpack(u64 a, u64 b, unsigned gran, bool high) {
    const unsigned n = 4 / gran;
    const u64 mask = gran == 4 ? 0xffffffffull : (u64(1) << (8 * gran)) - 1;
    u64 out = 0;
    for (unsigned i = 0; i < n; ++i) {
        const unsigned src = i + (high ? n : 0);
        out |= ((a >> (8 * gran * src)) & mask) << (8 * gran * 2 * i);
        out |= ((b >> (8 * gran * src)) & mask) << (8 * gran * (2 * i + 1));
    }
    return out;
}
static u64 pack(u64 a, u64 b, int kind) {  // 0 packsswb, 1 packuswb, 2 packssdw
    u64 out = 0;
    if (kind == 2) {
        const int32_t d[4] = {int32_t(a), int32_t(a >> 32), int32_t(b), int32_t(b >> 32)};
        for (int i = 0; i < 4; ++i) out |= u64(uint16_t(clampv(d[i], -32768, 32767))) << (16 * i);
        return out;
    }
    for (int i = 0; i < 8; ++i) {
        const u64 src = i < 4 ? a : b;
        const int16_t w = int16_t(src >> (16 * (i % 4)));
        out |= u64(uint8_t(kind == 0 ? clampv(w, -128, 127) : clampv(w, 0, 255))) << (8 * i);
    }
    return out;
}
static u64 shift(u64 a, u64 cnt, unsigned bits, int kind) {  // 0 srl, 1 sra, 2 sll
    const u64 mask = bits == 64 ? ~u64(0) : (u64(1) << bits) - 1;
    u64 out = 0;
    for (unsigned i = 0; i < 64 / bits; ++i) {
        const u64 lane = (a >> (bits * i)) & mask;
        u64 v;
        if (kind == 1) {
            const int64_t s = int64_t(lane << (64 - bits)) >> (64 - bits);  // sign-extended lane
            v = u64(s >> (cnt >= bits ? bits - 1 : cnt)) & mask;
        } else if (cnt >= bits) v = 0;
        else v = (kind == 0 ? lane >> cnt : lane << cnt) & mask;
        out |= v << (bits * i);
    }
    return out;
}
static u64 pshufw_ref(u64 src, unsigned imm) {
    u64 out = 0;
    for (unsigned i = 0; i < 4; ++i) out |= ((src >> (16 * ((imm >> (2 * i)) & 3))) & 0xffff) << (16 * i);
    return out;
}

struct MmxCase { uint8_t op; const char* name; u64 (*ref)(u64, u64); };
static const MmxCase kMmxOps[] = {
    {0x60, "punpcklbw", [](u64 a, u64 b) { return unpack(a, b, 1, false); }},
    {0x61, "punpcklwd", [](u64 a, u64 b) { return unpack(a, b, 2, false); }},
    {0x62, "punpckldq", [](u64 a, u64 b) { return unpack(a, b, 4, false); }},
    {0x68, "punpckhbw", [](u64 a, u64 b) { return unpack(a, b, 1, true); }},
    {0x69, "punpckhwd", [](u64 a, u64 b) { return unpack(a, b, 2, true); }},
    {0x6A, "punpckhdq", [](u64 a, u64 b) { return unpack(a, b, 4, true); }},
    {0x63, "packsswb", [](u64 a, u64 b) { return pack(a, b, 0); }},
    {0x67, "packuswb", [](u64 a, u64 b) { return pack(a, b, 1); }},
    {0x6B, "packssdw", [](u64 a, u64 b) { return pack(a, b, 2); }},
    {0x64, "pcmpgtb", [](u64 a, u64 b) { return lanes<int8_t>(a, b, [](int x, int y) { return x > y ? -1 : 0; }); }},
    {0x65, "pcmpgtw", [](u64 a, u64 b) { return lanes<int16_t>(a, b, [](int x, int y) { return x > y ? -1 : 0; }); }},
    {0x66, "pcmpgtd", [](u64 a, u64 b) { return lanes<int32_t>(a, b, [](int32_t x, int32_t y) { return x > y ? -1 : 0; }); }},
    {0x74, "pcmpeqb", [](u64 a, u64 b) { return lanes<uint8_t>(a, b, [](int x, int y) { return x == y ? -1 : 0; }); }},
    {0x75, "pcmpeqw", [](u64 a, u64 b) { return lanes<uint16_t>(a, b, [](int x, int y) { return x == y ? -1 : 0; }); }},
    {0x76, "pcmpeqd", [](u64 a, u64 b) { return lanes<uint32_t>(a, b, [](uint32_t x, uint32_t y) { return x == y ? 0xffffffffu : 0u; }); }},
    {0xDB, "pand", [](u64 a, u64 b) { return a & b; }},
    {0xDF, "pandn", [](u64 a, u64 b) { return ~a & b; }},
    {0xEB, "por", [](u64 a, u64 b) { return a | b; }},
    {0xEF, "pxor", [](u64 a, u64 b) { return a ^ b; }},
    {0xFC, "paddb", [](u64 a, u64 b) { return lanes<uint8_t>(a, b, [](int x, int y) { return x + y; }); }},
    {0xFD, "paddw", [](u64 a, u64 b) { return lanes<uint16_t>(a, b, [](int x, int y) { return x + y; }); }},
    {0xFE, "paddd", [](u64 a, u64 b) { return lanes<uint32_t>(a, b, [](uint32_t x, uint32_t y) { return x + y; }); }},
    {0xD4, "paddq", [](u64 a, u64 b) { return a + b; }},
    {0xF8, "psubb", [](u64 a, u64 b) { return lanes<uint8_t>(a, b, [](int x, int y) { return x - y; }); }},
    {0xF9, "psubw", [](u64 a, u64 b) { return lanes<uint16_t>(a, b, [](int x, int y) { return x - y; }); }},
    {0xFA, "psubd", [](u64 a, u64 b) { return lanes<uint32_t>(a, b, [](uint32_t x, uint32_t y) { return x - y; }); }},
    {0xFB, "psubq", [](u64 a, u64 b) { return a - b; }},
    {0xDC, "paddusb", [](u64 a, u64 b) { return lanes<uint8_t>(a, b, [](int x, int y) { return int(clampv(x + y, 0, 255)); }); }},
    {0xDD, "paddusw", [](u64 a, u64 b) { return lanes<uint16_t>(a, b, [](int x, int y) { return int(clampv(x + y, 0, 65535)); }); }},
    {0xD8, "psubusb", [](u64 a, u64 b) { return lanes<uint8_t>(a, b, [](int x, int y) { return int(clampv(x - y, 0, 255)); }); }},
    {0xD9, "psubusw", [](u64 a, u64 b) { return lanes<uint16_t>(a, b, [](int x, int y) { return int(clampv(x - y, 0, 65535)); }); }},
    {0xEC, "paddsb", [](u64 a, u64 b) { return lanes<int8_t>(a, b, [](int x, int y) { return int(clampv(x + y, -128, 127)); }); }},
    {0xED, "paddsw", [](u64 a, u64 b) { return lanes<int16_t>(a, b, [](int x, int y) { return int(clampv(x + y, -32768, 32767)); }); }},
    {0xE8, "psubsb", [](u64 a, u64 b) { return lanes<int8_t>(a, b, [](int x, int y) { return int(clampv(x - y, -128, 127)); }); }},
    {0xE9, "psubsw", [](u64 a, u64 b) { return lanes<int16_t>(a, b, [](int x, int y) { return int(clampv(x - y, -32768, 32767)); }); }},
    {0xDA, "pminub", [](u64 a, u64 b) { return lanes<uint8_t>(a, b, [](int x, int y) { return std::min(x, y); }); }},
    {0xDE, "pmaxub", [](u64 a, u64 b) { return lanes<uint8_t>(a, b, [](int x, int y) { return std::max(x, y); }); }},
    {0xEA, "pminsw", [](u64 a, u64 b) { return lanes<int16_t>(a, b, [](int x, int y) { return std::min(x, y); }); }},
    {0xEE, "pmaxsw", [](u64 a, u64 b) { return lanes<int16_t>(a, b, [](int x, int y) { return std::max(x, y); }); }},
    {0xE0, "pavgb", [](u64 a, u64 b) { return lanes<uint8_t>(a, b, [](int x, int y) { return (x + y + 1) >> 1; }); }},
    {0xE3, "pavgw", [](u64 a, u64 b) { return lanes<uint16_t>(a, b, [](int x, int y) { return (x + y + 1) >> 1; }); }},
    {0xD5, "pmullw", [](u64 a, u64 b) { return lanes<int16_t>(a, b, [](int x, int y) { return x * y; }); }},
    {0xE5, "pmulhw", [](u64 a, u64 b) { return lanes<int16_t>(a, b, [](int x, int y) { return (x * y) >> 16; }); }},
    {0xE4, "pmulhuw", [](u64 a, u64 b) { return lanes<uint16_t>(a, b, [](uint32_t x, uint32_t y) { return (x * y) >> 16; }); }},
    {0xF4, "pmuludq", [](u64 a, u64 b) { return u64(uint32_t(a)) * u64(uint32_t(b)); }},
    {0xF5, "pmaddwd", [](u64 a, u64 b) {
         u64 out = 0;
         for (int i = 0; i < 2; ++i) {
             int64_t s = 0;
             for (int k = 0; k < 2; ++k) s += int64_t(int16_t(a >> (32 * i + 16 * k))) * int16_t(b >> (32 * i + 16 * k));
             out |= u64(uint32_t(s)) << (32 * i);
         }
         return out; }},
    {0xF6, "psadbw", [](u64 a, u64 b) {
         u64 s = 0;
         for (int i = 0; i < 8; ++i) { const int x = int(uint8_t(a >> (8 * i))), y = int(uint8_t(b >> (8 * i))); s += u64(x > y ? x - y : y - x); }
         return s; }},
};
// Shifts take a full 64-bit count from the source operand.
static const MmxCase kMmxShifts[] = {
    {0xD1, "psrlw", [](u64 a, u64 c) { return shift(a, c, 16, 0); }}, {0xD2, "psrld", [](u64 a, u64 c) { return shift(a, c, 32, 0); }},
    {0xD3, "psrlq", [](u64 a, u64 c) { return shift(a, c, 64, 0); }}, {0xE1, "psraw", [](u64 a, u64 c) { return shift(a, c, 16, 1); }},
    {0xE2, "psrad", [](u64 a, u64 c) { return shift(a, c, 32, 1); }}, {0xF1, "psllw", [](u64 a, u64 c) { return shift(a, c, 16, 2); }},
    {0xF2, "pslld", [](u64 a, u64 c) { return shift(a, c, 32, 2); }}, {0xF3, "psllq", [](u64 a, u64 c) { return shift(a, c, 64, 2); }},
};
static const u64 kPairs[][2] = {
    {0x0123456789abcdefull, 0xfedcba9876543210ull}, {0x7f7f80807f80ff01ull, 0x01ff80ff7f7f0101ull}, {0xffff8000ffff7fffull, 0x00010001ffff8000ull},
    {0x8000000080000000ull, 0x7fffffff7fffffffull}, {0x00ff00ff00ff00ffull, 0xff00ff00ff00ff00ull}, {0, ~u64(0)}, {~u64(0), ~u64(0)}, {0x8081828384858687ull, 0x7f7e7d7c7b7a7978ull},
};
static const u64 kCounts[] = {0, 1, 2, 7, 8, 15, 16, 17, 31, 32, 33, 63, 64, 65, 255, 0x100000001ull, ~u64(0)};

// The code page is R|X while it runs and R|W while it loads, as the DBT sees a real image.
struct Code {
    static constexpr uint32_t CODE = 0x10000, DATA = 0x20000, PAGE = 4096;
    Memory mem; ThunkTable th; Cpu cpu{mem, th};
    uint32_t stop = CODE;
    explicit Code(bool dbt) {
        mem.map(CODE, PAGE, PROT_R | PROT_W);
        mem.map(DATA, PAGE, PROT_R | PROT_W);
        cpu.dbt_enabled = dbt;
        cpu.reg[ESP] = DATA + 0x800;
    }
    void load(std::vector<uint8_t> code) {
        stop = CODE + uint32_t(code.size());
        code.push_back(0xF4);  // hlt: the run stops before it
        mem.protect(CODE, PAGE, PROT_R | PROT_W);
        mem.write_bytes(CODE, code.data(), uint32_t(code.size()));
        mem.protect(CODE, PAGE, PROT_R | PROT_X);
    }
    void run() { cpu.eip = CODE; cpu.eflags = 2; cpu.run(stop); }
    bool faults() { try { run(); } catch (const Fault&) { return true; } return false; }
    // The registers and x87 state of a program that has not used MMX: every register empty, TOP at 5.
    void x87_idle() { cpu.fpu.init(); cpu.fpu.top = 5; }
    void set_mm_raw(int i, u64 v) { std::memcpy(cpu.fpu.st[i], &v, 8); }
    bool mmx_state() const {
        if (cpu.fpu.top != 0) return false;
        for (bool e : cpu.fpu.empty) if (e) return false;
        return true;
    }
    bool idle_state() const {
        if (cpu.fpu.top != 5) return false;
        for (bool e : cpu.fpu.empty) if (!e) return false;
        return true;
    }
};
static std::vector<uint8_t> bytes(std::initializer_list<uint8_t> b) { return std::vector<uint8_t>(b); }
static std::vector<uint8_t> with_addr(std::vector<uint8_t> head, uint32_t addr, std::initializer_list<uint8_t> tail = {}) {
    for (int i = 0; i < 4; ++i) head.push_back(uint8_t(addr >> (8 * i)));
    head.insert(head.end(), tail.begin(), tail.end());
    return head;
}

static void test_fpu_helpers() {
    Fpu f;
    f.top = 3;
    f.mm_set(5, 0x1122334455667788ull);
    EXPECT(f.top == 0 && f.mm_get(5) == 0x1122334455667788ull, "mm_set/mm_get");
    bool all_valid = true;
    for (bool e : f.empty) all_valid &= !e;
    EXPECT(all_valid, "mm_set marks every register valid");
    EXPECT(f.st[5][8] == 0xFF && f.st[5][9] == 0xFF, "mm_set sets the exponent bytes");
    f.mm_set(5, 0);
    EXPECT(f.mm_get(5) == 0 && f.st[5][8] == 0xFF, "mm_set overwrites");
    f.top = 6;
    f.mmx_enter();
    EXPECT(f.top == 0, "mmx_enter sets TOP to 0");
    f.emms();
    bool all_empty = true;
    for (bool e : f.empty) all_empty &= e;
    EXPECT(all_empty && f.top == 0, "emms empties every register");
    // x87 code runs again once EMMS has emptied the registers.
    f.push(1.0L);
    EXPECT(f.top == 7 && f.get(0) == 1.0L, "an x87 push after emms works");
}

static void run_mmx_battery(bool dbt) {
    Code m(dbt);
    const char* mode = dbt ? "dbt" : "interp";
    if (dbt && !m.mem.base()) { std::printf("x86-wave12-runtime-mmx: DBT needs reserved-base memory, skipping the DBT pass\n"); return; }
    std::printf("x86-wave12-runtime-mmx: MMX battery (%s)\n", mode);

    // The lane-wise group, register and memory forms, against the lane-by-lane model.
    for (const MmxCase& c : kMmxOps) {
        for (int form = 0; form < 2; ++form) {
            m.load(form == 0 ? bytes({0x0F, c.op, 0xC1}) : with_addr(bytes({0x0F, c.op, 0x05}), Code::DATA));
            for (const auto& p : kPairs) {
                m.x87_idle(); m.set_mm_raw(0, p[0]); m.set_mm_raw(1, form == 0 ? p[1] : 0x1111111111111111ull);
                m.mem.w64(Code::DATA, p[1]);
                m.run();
                const u64 want = c.ref(p[0], p[1]);
                EXPECT(m.cpu.fpu.mm_get(0) == want, "%s %s %s(%016llx,%016llx) = %016llx want %016llx", mode, form ? "mem" : "reg", c.name, (unsigned long long)p[0], (unsigned long long)p[1], (unsigned long long)m.cpu.fpu.mm_get(0), (unsigned long long)want);
                EXPECT(m.mmx_state() && m.cpu.fpu.st[0][8] == 0xFF && m.cpu.fpu.st[0][9] == 0xFF, "%s %s %s: MMX state", mode, form ? "mem" : "reg", c.name);
                if (form == 0) EXPECT(m.cpu.fpu.mm_get(1) == p[1], "%s %s: the source changed", mode, c.name);
            }
        }
    }
    // Shifts by a register or memory count, including counts at and past the lane width.
    for (const MmxCase& c : kMmxShifts) {
        for (int form = 0; form < 2; ++form) {
            m.load(form == 0 ? bytes({0x0F, c.op, 0xC1}) : with_addr(bytes({0x0F, c.op, 0x05}), Code::DATA));
            for (u64 cnt : kCounts) {
                m.x87_idle(); m.set_mm_raw(0, 0x8123456789abcdefull); m.set_mm_raw(1, cnt);
                m.mem.w64(Code::DATA, cnt);
                m.run();
                EXPECT(m.cpu.fpu.mm_get(0) == c.ref(0x8123456789abcdefull, cnt) && m.mmx_state(), "%s %s %s count %llx = %016llx", mode, form ? "mem" : "reg", c.name, (unsigned long long)cnt, (unsigned long long)m.cpu.fpu.mm_get(0));
            }
        }
    }
    // Shifts by imm8 (0F 71/72/73 /2 /4 /6 on mm1).
    for (uint8_t op : {0x71, 0x72, 0x73}) {
        const unsigned bits = op == 0x71 ? 16 : op == 0x72 ? 32 : 64;
        for (uint8_t sop : {2, 4, 6}) {
            if (op == 0x73 && sop == 4) continue;
            for (uint8_t cnt : {0, 1, 3, 15, 16, 31, 32, 63, 64, 255}) {
                std::vector<uint8_t> code = bytes({0x0F, op, uint8_t(0xC0 | (sop << 3) | 1), cnt});
                m.load(code);
                m.x87_idle(); m.set_mm_raw(0, 0x5555aaaa5555aaaaull); m.set_mm_raw(1, 0x8123456789abcdefull);
                m.run();
                const u64 want = shift(0x8123456789abcdefull, cnt, bits, sop == 2 ? 0 : sop == 4 ? 1 : 2);
                EXPECT(m.cpu.fpu.mm_get(1) == want && m.cpu.fpu.mm_get(0) == 0x5555aaaa5555aaaaull && m.mmx_state(), "%s 0f %02x /%u imm %u = %016llx want %016llx", mode, op, sop, cnt, (unsigned long long)m.cpu.fpu.mm_get(1), (unsigned long long)want);
            }
        }
    }
    // The imm8 forms that do not exist for MMX fault: psrad/psraq has no 73 form, psrldq/pslldq are SSE2, and memory has no imm form.
    for (const auto& code : {bytes({0x0F, 0x73, 0xE1, 1}), bytes({0x0F, 0x73, 0xD9, 1}), bytes({0x0F, 0x73, 0xF9, 1}), bytes({0x0F, 0x71, 0xC1, 1}),
                             bytes({0x0F, 0x72, 0xC9, 1}), with_addr(bytes({0x0F, 0x71, 0x15}), Code::DATA, {1})}) {
        m.load(code); m.x87_idle();
        EXPECT(m.faults(), "%s: an invalid MMX shift form did not fault", mode);
    }

    // MOVD, MOVQ, MOVNTQ.
    m.x87_idle(); m.cpu.reg[EAX] = 0xdeadbeefu; m.set_mm_raw(0, ~u64(0));
    m.load(bytes({0x0F, 0x6E, 0xC0})); m.run();
    EXPECT(m.cpu.fpu.mm_get(0) == 0x00000000deadbeefull && m.mmx_state(), "%s movd mm0, eax zero-extends (%016llx)", mode, (unsigned long long)m.cpu.fpu.mm_get(0));
    m.x87_idle(); m.set_mm_raw(0, ~u64(0)); m.mem.w32(Code::DATA, 0xcafef00du);
    m.load(with_addr(bytes({0x0F, 0x6E, 0x05}), Code::DATA)); m.run();
    EXPECT(m.cpu.fpu.mm_get(0) == 0x00000000cafef00dull && m.mmx_state(), "%s movd mm0, m32", mode);
    m.x87_idle(); m.set_mm_raw(1, 0x1122334455667788ull); m.cpu.reg[EAX] = 0;
    m.load(bytes({0x0F, 0x7E, 0xC8})); m.run();
    EXPECT(m.cpu.reg[EAX] == 0x55667788u && m.mmx_state() && m.cpu.fpu.mm_get(1) == 0x1122334455667788ull, "%s movd eax, mm1 (%08x)", mode, m.cpu.reg[EAX]);
    m.x87_idle(); m.set_mm_raw(1, 0x1122334455667788ull); m.mem.w64(Code::DATA, ~u64(0));
    m.load(with_addr(bytes({0x0F, 0x7E, 0x0D}), Code::DATA)); m.run();
    EXPECT(m.mem.r64(Code::DATA) == 0xffffffff55667788ull && m.mmx_state(), "%s movd m32, mm1 writes four bytes", mode);
    m.x87_idle(); m.set_mm_raw(0, 0); m.set_mm_raw(1, 0x0102030405060708ull);
    m.load(bytes({0x0F, 0x6F, 0xC1})); m.run();
    EXPECT(m.cpu.fpu.mm_get(0) == 0x0102030405060708ull && m.mmx_state(), "%s movq mm0, mm1", mode);
    m.x87_idle(); m.set_mm_raw(0, 0); m.mem.w64(Code::DATA, 0x1112131415161718ull);
    m.load(with_addr(bytes({0x0F, 0x6F, 0x05}), Code::DATA)); m.run();
    EXPECT(m.cpu.fpu.mm_get(0) == 0x1112131415161718ull && m.mmx_state(), "%s movq mm0, m64", mode);
    m.x87_idle(); m.set_mm_raw(0, 0x2122232425262728ull); m.set_mm_raw(1, 0);
    m.load(bytes({0x0F, 0x7F, 0xC1})); m.run();
    EXPECT(m.cpu.fpu.mm_get(1) == 0x2122232425262728ull && m.mmx_state(), "%s movq mm1, mm0", mode);
    m.x87_idle(); m.set_mm_raw(0, 0x3132333435363738ull); m.mem.w64(Code::DATA, 0);
    m.load(with_addr(bytes({0x0F, 0x7F, 0x05}), Code::DATA)); m.run();
    EXPECT(m.mem.r64(Code::DATA) == 0x3132333435363738ull && m.mmx_state(), "%s movq m64, mm0", mode);
    m.x87_idle(); m.set_mm_raw(0, 0x4142434445464748ull); m.mem.w64(Code::DATA, 0);
    m.load(with_addr(bytes({0x0F, 0xE7, 0x05}), Code::DATA)); m.run();
    EXPECT(m.mem.r64(Code::DATA) == 0x4142434445464748ull && m.mmx_state(), "%s movntq m64, mm0", mode);
    m.x87_idle(); m.load(bytes({0x0F, 0xE7, 0xC1}));
    EXPECT(m.faults(), "%s: movntq with a register operand did not fault", mode);

    // PSHUFW, PINSRW, PEXTRW, PMOVMSKB.
    for (uint8_t imm : {0x00, 0x1b, 0xe4, 0xaa, 0x4e, 0xc6}) {
        const u64 src = 0x0123456789abcdefull;
        m.x87_idle(); m.set_mm_raw(0, ~u64(0)); m.set_mm_raw(1, src);
        m.load(bytes({0x0F, 0x70, 0xC1, imm})); m.run();
        EXPECT(m.cpu.fpu.mm_get(0) == pshufw_ref(src, imm) && m.mmx_state(), "%s pshufw reg imm %02x = %016llx", mode, imm, (unsigned long long)m.cpu.fpu.mm_get(0));
        m.x87_idle(); m.set_mm_raw(0, ~u64(0)); m.mem.w64(Code::DATA, src);
        m.load(with_addr(bytes({0x0F, 0x70, 0x05}), Code::DATA, {imm})); m.run();
        EXPECT(m.cpu.fpu.mm_get(0) == pshufw_ref(src, imm) && m.mmx_state(), "%s pshufw mem imm %02x", mode, imm);
    }
    for (uint8_t imm : {0, 1, 2, 3, 5, 255}) {
        const unsigned sh = 16 * (imm & 3);
        const u64 before = 0x0123456789abcdefull, lane = 0xabcd;
        const u64 want = (before & ~(u64(0xffff) << sh)) | lane << sh;
        m.x87_idle(); m.set_mm_raw(0, before); m.cpu.reg[EAX] = 0x1234abcdu;
        m.load(bytes({0x0F, 0xC4, 0xC0, imm})); m.run();
        EXPECT(m.cpu.fpu.mm_get(0) == want && m.mmx_state(), "%s pinsrw reg imm %u = %016llx", mode, imm, (unsigned long long)m.cpu.fpu.mm_get(0));
        m.x87_idle(); m.set_mm_raw(0, before); m.mem.w(Code::DATA, 0x9999abcdu, 2);
        m.load(with_addr(bytes({0x0F, 0xC4, 0x05}), Code::DATA, {imm})); m.run();
        EXPECT(m.cpu.fpu.mm_get(0) == want && m.mmx_state(), "%s pinsrw mem imm %u", mode, imm);
        m.x87_idle(); m.set_mm_raw(1, 0x8877665544332211ull); m.cpu.reg[EAX] = 0xffffffffu;
        m.load(bytes({0x0F, 0xC5, 0xC1, imm})); m.run();
        EXPECT(m.cpu.reg[EAX] == uint32_t((0x8877665544332211ull >> sh) & 0xffff) && m.mmx_state(), "%s pextrw imm %u = %08x", mode, imm, m.cpu.reg[EAX]);
    }
    m.x87_idle(); m.load(with_addr(bytes({0x0F, 0xC5, 0x05}), Code::DATA, {0}));
    EXPECT(m.faults(), "%s: pextrw with a memory source did not fault", mode);
    for (u64 v : {u64(0), u64(0x8000000000000000ull), u64(0x80ff7f0001fe0280ull), ~u64(0)}) {
        uint32_t want = 0;
        for (int i = 0; i < 8; ++i) want |= uint32_t((v >> (8 * i + 7)) & 1) << i;
        m.x87_idle(); m.set_mm_raw(1, v); m.cpu.reg[EAX] = 0xffffffffu;
        m.load(bytes({0x0F, 0xD7, 0xC1})); m.run();
        EXPECT(m.cpu.reg[EAX] == want && m.mmx_state(), "%s pmovmskb %016llx = %02x", mode, (unsigned long long)v, m.cpu.reg[EAX]);
    }
    m.x87_idle(); m.load(with_addr(bytes({0x0F, 0xD7, 0x05}), Code::DATA));
    EXPECT(m.faults(), "%s: pmovmskb with a memory source did not fault", mode);

    // MOVQ2DQ and MOVDQ2Q move between an MM and the low half of an XMM register; the 66 0F D6 store keeps its form.
    m.x87_idle(); m.set_mm_raw(1, 0x0102030405060708ull);
    for (int k = 0; k < 4; ++k) m.cpu.xmm.r[0][k] = 0xffffffffu;
    m.load(bytes({0xF3, 0x0F, 0xD6, 0xC1})); m.run();
    EXPECT(m.cpu.xmm.u64(0) == 0x0102030405060708ull && m.cpu.xmm.r[0][2] == 0 && m.cpu.xmm.r[0][3] == 0 && m.mmx_state(), "%s movq2dq zeroes the upper half", mode);
    m.x87_idle(); m.set_mm_raw(0, ~u64(0));
    m.cpu.xmm.r[1][0] = 0x55667788u; m.cpu.xmm.r[1][1] = 0x11223344u; m.cpu.xmm.r[1][2] = 0xdeadbeefu; m.cpu.xmm.r[1][3] = 0xcafef00du;
    m.load(bytes({0xF2, 0x0F, 0xD6, 0xC1})); m.run();
    EXPECT(m.cpu.fpu.mm_get(0) == 0x1122334455667788ull && m.mmx_state(), "%s movdq2q takes the low half", mode);
    m.x87_idle(); m.load(with_addr(bytes({0xF3, 0x0F, 0xD6, 0x05}), Code::DATA));
    EXPECT(m.faults(), "%s: movq2dq with a memory operand did not fault", mode);
    m.x87_idle(); m.load(with_addr(bytes({0xF2, 0x0F, 0xD6, 0x05}), Code::DATA));
    EXPECT(m.faults(), "%s: movdq2q with a memory operand did not fault", mode);
    m.x87_idle(); m.mem.w64(Code::DATA, 0);
    m.cpu.xmm.r[0][0] = 0x01020304u; m.cpu.xmm.r[0][1] = 0x05060708u;
    m.load(with_addr(bytes({0x66, 0x0F, 0xD6, 0x05}), Code::DATA)); m.run();
    EXPECT(m.mem.r64(Code::DATA) == 0x0506070801020304ull && m.idle_state(), "%s 66 0f d6 still stores the low half and leaves x87 alone", mode);
    m.x87_idle(); m.load(bytes({0x66, 0x0F, 0xD6, 0xC1}));
    EXPECT(m.faults(), "%s: 66 0f d6 register form changed", mode);

    // CVTPI2PS, CVTTPS2PI and CVTPS2PI.
    auto fbits = [](float f) { uint32_t v; std::memcpy(&v, &f, 4); return v; };
    m.x87_idle(); m.set_mm_raw(1, u64(uint32_t(-5)) | u64(1000000) << 32);
    m.cpu.xmm.r[0][0] = 0x11111111u; m.cpu.xmm.r[0][1] = 0x22222222u; m.cpu.xmm.r[0][2] = 0x33333333u; m.cpu.xmm.r[0][3] = 0x44444444u;
    m.load(bytes({0x0F, 0x2A, 0xC1})); m.run();
    EXPECT(m.cpu.xmm.r[0][0] == fbits(-5.0f) && m.cpu.xmm.r[0][1] == fbits(1000000.0f) && m.cpu.xmm.r[0][2] == 0x33333333u && m.cpu.xmm.r[0][3] == 0x44444444u && m.mmx_state(), "%s cvtpi2ps reg", mode);
    m.x87_idle(); m.mem.w64(Code::DATA, u64(7) | u64(uint32_t(-9)) << 32);
    m.load(with_addr(bytes({0x0F, 0x2A, 0x05}), Code::DATA)); m.run();
    EXPECT(m.cpu.xmm.r[0][0] == fbits(7.0f) && m.cpu.xmm.r[0][1] == fbits(-9.0f) && m.cpu.xmm.r[0][2] == 0x33333333u && m.mmx_state(), "%s cvtpi2ps mem", mode);
    for (uint32_t rc : {0u, 3u}) {  // MXCSR.RC: nearest even, toward zero
        m.x87_idle(); m.cpu.mxcsr = 0x1f80u | (rc << 13); m.mem.w64(Code::DATA, 16777219u);
        m.load(with_addr(bytes({0x0F, 0x2A, 0x05}), Code::DATA)); m.run();
        EXPECT(m.cpu.xmm.r[0][0] == fbits(rc == 0 ? 16777220.0f : 16777218.0f), "%s cvtpi2ps honors MXCSR.RC=%u (%08x)", mode, rc, m.cpu.xmm.r[0][0]);
        m.cpu.mxcsr = 0x1f80u;
    }
    struct Cvt { uint8_t op; uint32_t rc; float a, b; int32_t wa, wb; };
    const Cvt cvts[] = {
        {0x2C, 0, 1.9f, -2.9f, 1, -2}, {0x2C, 0, -0.5f, 7.0f, 0, 7}, {0x2D, 0, 1.5f, 2.5f, 2, 2}, {0x2D, 0, -1.5f, -2.5f, -2, -2},
        {0x2D, 3, 1.9f, -2.9f, 1, -2}, {0x2D, 1, 1.1f, -1.1f, 1, -2}, {0x2D, 2, 1.1f, -1.1f, 2, -1},
        // NaN and out-of-range inputs give the masked integer indefinite, 0x80000000, in both lanes and both forms.
        {0x2C, 0, __builtin_nanf(""), 1e20f, INT32_MIN, INT32_MIN}, {0x2C, 0, -1e20f, __builtin_nanf(""), INT32_MIN, INT32_MIN},
        {0x2D, 0, __builtin_nanf(""), 1e20f, INT32_MIN, INT32_MIN}, {0x2D, 0, -1e20f, __builtin_nanf(""), INT32_MIN, INT32_MIN},
        {0x2C, 0, 1e20f, 5.0f, INT32_MIN, 5}, {0x2D, 0, 7.0f, -1e20f, 7, INT32_MIN},
    };
    for (const Cvt& c : cvts) {
        m.x87_idle(); m.set_mm_raw(0, ~u64(0)); m.cpu.mxcsr = 0x1f80u | (c.rc << 13);
        std::memcpy(&m.cpu.xmm.r[1][0], &c.a, 4); std::memcpy(&m.cpu.xmm.r[1][1], &c.b, 4); m.cpu.xmm.r[1][2] = fbits(99.0f); m.cpu.xmm.r[1][3] = fbits(98.0f);
        m.load(bytes({0x0F, c.op, 0xC1})); m.run();
        const u64 want = u64(uint32_t(c.wa)) | u64(uint32_t(c.wb)) << 32;
        EXPECT(m.cpu.fpu.mm_get(0) == want && m.mmx_state(), "%s %s reg rc=%u (%g, %g) = %016llx want %016llx", mode, c.op == 0x2C ? "cvttps2pi" : "cvtps2pi", c.rc, c.a, c.b, (unsigned long long)m.cpu.fpu.mm_get(0), (unsigned long long)want);
        m.x87_idle(); m.set_mm_raw(0, ~u64(0));
        m.mem.w32(Code::DATA, fbits(c.a)); m.mem.w32(Code::DATA + 4, fbits(c.b));
        m.load(with_addr(bytes({0x0F, c.op, 0x05}), Code::DATA)); m.run();
        EXPECT(m.cpu.fpu.mm_get(0) == want && m.mmx_state(), "%s %s mem rc=%u", mode, c.op == 0x2C ? "cvttps2pi" : "cvtps2pi", c.rc);
        m.cpu.mxcsr = 0x1f80u;
    }

    // EMMS empties the registers; any prefix on it is not an EMMS; x87 code runs again afterwards.
    m.x87_idle(); m.set_mm_raw(0, 0x00ff00ff00ff00ffull);
    m.load(bytes({0x0F, 0xEF, 0xC0, 0x0F, 0x77, 0xD9, 0xE8})); m.run();  // pxor mm0,mm0 ; emms ; fld1
    EXPECT(m.cpu.fpu.top == 7 && !m.cpu.fpu.empty[7] && m.cpu.fpu.get(0) == 1.0L, "%s fld1 after emms (top %d)", mode, m.cpu.fpu.top);
    m.x87_idle(); m.set_mm_raw(0, 0);
    m.load(bytes({0x0F, 0xEF, 0xC0, 0x0F, 0x77})); m.run();
    bool empties = true;
    for (bool e : m.cpu.fpu.empty) empties &= e;
    EXPECT(empties && m.cpu.fpu.top == 0, "%s emms leaves every register empty", mode);
    for (uint8_t prefix : {0x66, 0xF2, 0xF3}) { m.x87_idle(); m.load(bytes({prefix, 0x0F, 0x77})); EXPECT(m.faults(), "%s: prefix %02x 0f 77 did not fault", mode, prefix); }
    m.x87_idle(); m.load(bytes({0x0F, 0x6C, 0xC1}));
    EXPECT(m.faults(), "%s: unprefixed 0f 6c (punpcklqdq) has no MMX form", mode);
}

// The 66, F2 and F3 forms on the same opcodes behave as before and never touch the x87 state.
static void run_sse_battery(bool dbt) {
    Code m(dbt);
    const char* mode = dbt ? "dbt" : "interp";
    if (dbt && !m.mem.base()) return;
    auto setx = [&](int i, u64 lo, u64 hi) { m.cpu.xmm.r[i][0] = uint32_t(lo); m.cpu.xmm.r[i][1] = uint32_t(lo >> 32); m.cpu.xmm.r[i][2] = uint32_t(hi); m.cpu.xmm.r[i][3] = uint32_t(hi >> 32); };
    auto lo = [&](int i) { return m.cpu.xmm.u64(i); };
    auto hi = [&](int i) { return u64(m.cpu.xmm.r[i][2]) | u64(m.cpu.xmm.r[i][3]) << 32; };
    struct Op { uint8_t op; const char* name; u64 (*ref)(u64, u64); };
    const Op ops[] = {
        {0xFC, "paddb", [](u64 a, u64 b) { return lanes<uint8_t>(a, b, [](int x, int y) { return x + y; }); }},
        {0xEF, "pxor", [](u64 a, u64 b) { return a ^ b; }},
        {0xD4, "paddq", [](u64 a, u64 b) { return a + b; }},
        {0x74, "pcmpeqb", [](u64 a, u64 b) { return lanes<uint8_t>(a, b, [](int x, int y) { return x == y ? -1 : 0; }); }},
        {0xF9, "psubw", [](u64 a, u64 b) { return lanes<uint16_t>(a, b, [](int x, int y) { return x - y; }); }},
    };
    for (const Op& o : ops) {
        m.x87_idle(); setx(0, 0x0123456789abcdefull, 0x8081828384858687ull); setx(1, 0xfedcba9876543210ull, 0x0102030405060708ull);
        m.load(bytes({0x66, 0x0F, o.op, 0xC1})); m.run();
        EXPECT(lo(0) == o.ref(0x0123456789abcdefull, 0xfedcba9876543210ull) && hi(0) == o.ref(0x8081828384858687ull, 0x0102030405060708ull) && m.idle_state(), "%s 66 0f %02x %s", mode, o.op, o.name);
    }
    m.x87_idle(); setx(0, 1, 2); setx(1, 3, 4);
    m.load(bytes({0x66, 0x0F, 0x6C, 0xC1})); m.run();
    EXPECT(lo(0) == 1 && hi(0) == 3 && m.idle_state(), "%s 66 0f 6c punpcklqdq", mode);
    m.x87_idle(); setx(0, 0, 0); setx(1, 0x1111222233334444ull, 0x5555666677778888ull);
    m.load(bytes({0x66, 0x0F, 0x6F, 0xC1})); m.run();
    EXPECT(lo(0) == 0x1111222233334444ull && hi(0) == 0x5555666677778888ull && m.idle_state(), "%s 66 0f 6f movdqa", mode);
    m.x87_idle(); setx(0, 0, 0); m.mem.w64(Code::DATA + 0x10, 0x0a0b0c0d0e0f1011ull); m.mem.w64(Code::DATA + 0x18, 0x2021222324252627ull);
    m.load(with_addr(bytes({0xF3, 0x0F, 0x6F, 0x05}), Code::DATA + 0x10)); m.run();
    EXPECT(lo(0) == 0x0a0b0c0d0e0f1011ull && hi(0) == 0x2021222324252627ull && m.idle_state(), "%s f3 0f 6f movdqu", mode);
    m.x87_idle(); setx(0, 0xaaaaaaaabbbbbbbbull, 0xccccccccddddddddull);
    m.load(with_addr(bytes({0xF3, 0x0F, 0x7F, 0x05}), Code::DATA + 0x20)); m.run();
    EXPECT(m.mem.r64(Code::DATA + 0x20) == 0xaaaaaaaabbbbbbbbull && m.mem.r64(Code::DATA + 0x28) == 0xccccccccddddddddull && m.idle_state(), "%s f3 0f 7f movdqu store", mode);
    m.x87_idle(); setx(1, 0x0000000100000002ull, 0x0000000300000004ull);
    m.load(bytes({0x66, 0x0F, 0x70, 0xC1, 0x1b})); m.run();
    EXPECT(lo(0) == 0x0000000400000003ull && hi(0) == 0x0000000200000001ull && m.idle_state(), "%s 66 0f 70 pshufd", mode);
    m.x87_idle(); setx(1, 0x0004000300020001ull, 0x0008000700060005ull);
    m.load(bytes({0xF2, 0x0F, 0x70, 0xC1, 0x1b})); m.run();
    EXPECT(lo(0) == 0x0001000200030004ull && hi(0) == 0x0008000700060005ull && m.idle_state(), "%s f2 0f 70 pshuflw", mode);
    m.x87_idle(); setx(1, 0x8000800080008000ull, 0xffff0001ffff0001ull);
    m.load(bytes({0x66, 0x0F, 0x71, 0xD1, 4})); m.run();  // psrlw xmm1, 4
    EXPECT(lo(1) == shift(0x8000800080008000ull, 4, 16, 0) && hi(1) == shift(0xffff0001ffff0001ull, 4, 16, 0) && m.idle_state(), "%s 66 0f 71 /2 psrlw xmm", mode);
    m.x87_idle(); m.cpu.reg[EAX] = 0x12345678u; setx(0, ~u64(0), ~u64(0));
    m.load(bytes({0x66, 0x0F, 0x6E, 0xC0})); m.run();
    EXPECT(lo(0) == 0x12345678u && hi(0) == 0 && m.idle_state(), "%s 66 0f 6e movd xmm0, eax", mode);
    m.x87_idle(); setx(1, 0x1122334455667788ull, 0); m.cpu.reg[EAX] = 0;
    m.load(bytes({0x66, 0x0F, 0x7E, 0xC8})); m.run();
    EXPECT(m.cpu.reg[EAX] == 0x55667788u && m.idle_state(), "%s 66 0f 7e movd eax, xmm1", mode);
    m.x87_idle(); setx(0, ~u64(0), ~u64(0)); setx(1, 0x0102030405060708ull, 0x1111111111111111ull);
    m.load(bytes({0xF3, 0x0F, 0x7E, 0xC1})); m.run();
    EXPECT(lo(0) == 0x0102030405060708ull && hi(0) == 0 && m.idle_state(), "%s f3 0f 7e movq xmm0, xmm1", mode);
    m.x87_idle(); setx(0, 0x0123456789abcdefull, 0); m.cpu.reg[EAX] = 0xbeefu;
    m.load(bytes({0x66, 0x0F, 0xC4, 0xC0, 9})); m.run();  // pinsrw xmm0, eax, 9 -> lane 1
    EXPECT(lo(0) == 0x01234567beefcdefull && m.idle_state(), "%s 66 0f c4 pinsrw xmm", mode);
    m.x87_idle(); setx(1, 0, 0x0004000300020001ull); m.cpu.reg[EAX] = 0;
    m.load(bytes({0x66, 0x0F, 0xC5, 0xC1, 6})); m.run();
    EXPECT(m.cpu.reg[EAX] == 3 && m.idle_state(), "%s 66 0f c5 pextrw xmm", mode);
    // The scalar converts keep their forms and never touch the x87 state either.
    float f = 3.7f; std::memcpy(&m.cpu.xmm.r[1][0], &f, 4);
    m.x87_idle(); m.load(bytes({0xF3, 0x0F, 0x2C, 0xC1})); m.run();
    EXPECT(m.cpu.reg[EAX] == 3 && m.idle_state(), "%s f3 0f 2c cvttss2si", mode);
    m.x87_idle(); m.cpu.reg[EAX] = 7; m.load(bytes({0xF3, 0x0F, 0x2A, 0xC0})); m.run();
    f = 7.0f; uint32_t fb; std::memcpy(&fb, &f, 4);
    EXPECT(m.cpu.xmm.r[0][0] == fb && m.idle_state(), "%s f3 0f 2a cvtsi2ss", mode);
    double d = 2.5; std::memcpy(&m.cpu.xmm.r[1][0], &d, 8);
    m.x87_idle(); m.load(bytes({0xF2, 0x0F, 0x2D, 0xC1})); m.run();
    EXPECT(m.cpu.reg[EAX] == 2 && m.idle_state(), "%s f2 0f 2d cvtsd2si", mode);
    m.x87_idle(); m.load(bytes({0x66, 0x0F, 0x2A, 0xC1}));
    EXPECT(m.faults(), "%s: 66 0f 2a (cvtpi2pd) is still unsupported", mode);
}

// ---- (3) wide process enumeration ----

static void test_process32_wide() {
    Rig r;
    r.g.exe_path = "C:\\games\\sample\\app.exe";
    const uint32_t entry = 0x3000;
    auto fresh = [&](uint32_t size) { for (uint32_t i = 4; i < 556; i += 4) r.mem.w32(entry + i, 0xa5a5a5a5u); r.mem.w32(entry, size); };
    auto name_w = [&] { std::string s; for (uint32_t i = 0; i < 260; ++i) { const uint32_t u = r.mem.r(entry + 36 + 2 * i, 2); if (!u) break; s.push_back(char(u)); } return s; };
    for (const char* api : {"Process32FirstW", "Process32NextW"}) {
        auto it = r.reg.map.find(Rig::key("kernel32.dll", api));
        EXPECT(it != r.reg.map.end() && it->second.argc == 2, "%s is bound with two arguments", api);
    }
    const uint32_t snap = r.call("kernel32.dll", "CreateToolhelp32Snapshot", {2, 0});
    EXPECT(snap != 0xffffffffu, "process snapshot handle");

    fresh(556);
    EXPECT(r.call("kernel32.dll", "Process32FirstW", {snap, entry}) == 1 && r.error() == 0, "Process32FirstW (err %u)", r.error());
    EXPECT(r.mem.r32(entry) == 556 && r.mem.r32(entry + 4) == 0 && r.mem.r32(entry + 8) == Host::process_id && r.mem.r32(entry + 12) == 0 && r.mem.r32(entry + 16) == 0 &&
           r.mem.r32(entry + 20) == 1 && r.mem.r32(entry + 24) == 0 && r.mem.r32(entry + 28) == 8 && r.mem.r32(entry + 32) == 0, "wide entry fields");
    EXPECT(name_w() == "app.exe", "wide exe name '%s'", name_w().c_str());
    EXPECT(r.mem.r(entry + 36, 2) == 'a' && r.mem.r(entry + 38, 2) == 'p' && r.mem.r(entry + 36 + 14, 2) == 0 && r.mem.r(entry + 36 + 518, 2) == 0, "UTF-16LE units and NUL padding");
    bool cleared = true;
    for (uint32_t i = 36 + 16; i < 556; i += 2) cleared &= r.mem.r(entry + i, 2) == 0;
    EXPECT(cleared, "the rest of szExeFile is zeroed");
    EXPECT(r.call("kernel32.dll", "Process32NextW", {snap, entry}) == 0 && r.error() == 18, "the second wide call ends the list (err %u)", r.error());
    EXPECT(r.call("kernel32.dll", "Process32NextW", {snap, entry}) == 0 && r.error() == 18, "the end of list stays");
    fresh(556);
    EXPECT(r.call("kernel32.dll", "Process32FirstW", {snap, entry}) == 1 && name_w() == "app.exe", "Process32FirstW restarts the list");

    // A short or unwritable entry fails and keeps the caller's dwSize.
    fresh(555);
    EXPECT(r.call("kernel32.dll", "Process32FirstW", {snap, entry}) == 0 && r.error() == 24 && r.mem.r32(entry) == 555, "dwSize 555 (err %u)", r.error());
    EXPECT(r.call("kernel32.dll", "Process32NextW", {snap, entry}) == 0 && r.error() == 24, "dwSize 555 on Next");
    fresh(296);
    EXPECT(r.call("kernel32.dll", "Process32FirstW", {snap, entry}) == 0 && r.error() == 24 && r.mem.r32(entry) == 296, "the ANSI size is short for the wide form");
    fresh(600);
    EXPECT(r.call("kernel32.dll", "Process32FirstW", {snap, entry}) == 1 && r.mem.r32(entry) == 600, "a larger dwSize is kept");
    EXPECT(r.call("kernel32.dll", "Process32FirstW", {snap, 0}) == 0 && r.error() == 998, "null entry (err %u)", r.error());
    EXPECT(r.call("kernel32.dll", "Process32FirstW", {snap, 0x50000}) == 0 && r.error() == 998, "read-only entry (err %u)", r.error());
    EXPECT(r.call("kernel32.dll", "Process32FirstW", {snap, 0x30000 + 0x1000 - 100}) == 0 && r.error() == 998, "entry that ends past its mapping (err %u)", r.error());
    EXPECT(r.call("kernel32.dll", "Process32FirstW", {0x1234, entry}) == 0 && r.error() == 6, "not a snapshot (err %u)", r.error());
    EXPECT(r.call("kernel32.dll", "Process32NextW", {0x1234, entry}) == 0 && r.error() == 6, "not a snapshot on Next (err %u)", r.error());

    // One cursor for the ANSI and wide forms.
    fresh(556);
    EXPECT(r.call("kernel32.dll", "Process32First", {snap, entry}) == 1, "ANSI first");
    EXPECT(r.call("kernel32.dll", "Process32NextW", {snap, entry}) == 0 && r.error() == 18, "wide Next after ANSI First ends the list");
    EXPECT(r.call("kernel32.dll", "Process32FirstW", {snap, entry}) == 1, "wide First resets the cursor");
    EXPECT(r.call("kernel32.dll", "Process32Next", {snap, entry}) == 0 && r.error() == 18, "ANSI Next after wide First ends the list");
    EXPECT(r.call("kernel32.dll", "Process32First", {snap, entry}) == 1 && r.g.str(entry + 36) == "app.exe", "ANSI First resets the cursor");
    EXPECT(r.call("kernel32.dll", "Process32NextW", {snap, entry}) == 0 && r.error() == 18, "wide Next after ANSI First ends the list again");
    fresh(556);
    EXPECT(r.call("kernel32.dll", "Process32NextW", {snap, entry}) == 0 && r.error() == 18, "the shared cursor is already at the end");
    r.call("kernel32.dll", "Process32First", {snap, entry});
    // A fresh snapshot starts at the first entry for Next too.
    const uint32_t snap2 = r.call("kernel32.dll", "CreateToolhelp32Snapshot", {2, 0});
    EXPECT(r.call("kernel32.dll", "Process32NextW", {snap2, entry}) == 1 && name_w() == "app.exe", "Process32NextW on a fresh snapshot returns the first entry");

    // A long name is cut to 259 characters and stays NUL-terminated; a bare file name has no directory part.
    r.g.exe_path = "C:\\x\\" + std::string(300, 'n');
    fresh(556);
    EXPECT(r.call("kernel32.dll", "Process32FirstW", {snap, entry}) == 1 && name_w() == std::string(259, 'n') && r.mem.r(entry + 36 + 518, 2) == 0, "long name truncated");
    r.g.exe_path = "plain.exe";
    EXPECT(r.call("kernel32.dll", "Process32FirstW", {snap, entry}) == 1 && name_w() == "plain.exe", "name without a directory");
    EXPECT(r.call("kernel32.dll", "CloseHandle", {snap}) == 1 && r.call("kernel32.dll", "Process32FirstW", {snap, entry}) == 0 && r.error() == 6, "a closed snapshot is invalid");
}

// ---- (4) D3D9 trace sink choice ----

static void test_d3d9_trace_sinks() {
    Memory mem; ThunkTable th; Cpu cpu(mem, th);
    std::vector<std::string> routed, diagnosed;
    std::function<void(const std::string&)> route, none;
    route = [&](const std::string& s) { routed.push_back(s); };
    int built = 0;
    auto line = [&] { ++built; return d3d9_mode_count_trace(0, 22, 7); };
    uint32_t count = 0;

    // Neither sink: nothing is formatted and the cap is not spent.
    for (int i = 0; i < 10; ++i) d3d9_trace(cpu, none, count, line);
    EXPECT(built == 0 && count == 0 && routed.empty() && diagnosed.empty(), "no sink spent %d lines / count %u", built, count);
    // Diagnostics bound but not enabled (trace_fault_context off): still nothing.
    cpu.diag = [&](const std::string& s) { diagnosed.push_back(s); };
    for (int i = 0; i < 10; ++i) d3d9_trace(cpu, none, count, line);
    EXPECT(built == 0 && count == 0 && diagnosed.empty(), "a disabled diag sink spent %d lines / count %u", built, count);
    // Diagnostics enabled: the line goes to diag, capped at kD3d9TraceCap.
    cpu.trace_fault_context = true;
    for (uint32_t i = 0; i < kD3d9TraceCap + 36; ++i) d3d9_trace(cpu, none, count, line);
    EXPECT(diagnosed.size() == kD3d9TraceCap && count == kD3d9TraceCap && built == int(kD3d9TraceCap) && routed.empty(), "diag lines %zu, count %u, built %d", diagnosed.size(), count, built);
    EXPECT(!diagnosed.empty() && diagnosed.front() == "D3D9 GetAdapterModeCount adapter=0 fmt=22 -> 7", "diag line text");
    // route_trace bound: it wins over diag, with its own cap, and diag sees none of it.
    uint32_t count2 = 0; diagnosed.clear(); built = 0;
    for (uint32_t i = 0; i < kD3d9TraceCap + 36; ++i) d3d9_trace(cpu, route, count2, line);
    EXPECT(routed.size() == kD3d9TraceCap && count2 == kD3d9TraceCap && diagnosed.empty() && built == int(kD3d9TraceCap), "route lines %zu, diag lines %zu", routed.size(), diagnosed.size());
    // route_trace bound, diag disabled: route_trace still gets the line.
    cpu.trace_fault_context = false; routed.clear(); uint32_t count3 = 0;
    d3d9_trace(cpu, route, count3, [&] { return d3d9_check_device_type_trace(0, 1, 22, 22, 1, 0); });
    EXPECT(routed.size() == 1 && routed[0] == "D3D9 CheckDeviceType adapter=0 type=1 afmt=22 bfmt=22 win=1 -> 0x00000000" && count3 == 1, "route_trace without diag");
}

int main() {
    test_worker_idle_waits();
    test_fpu_helpers();
    run_mmx_battery(false);
    run_sse_battery(false);
    run_mmx_battery(true);
    run_sse_battery(true);
    test_process32_wide();
    test_d3d9_trace_sinks();
    if (failures) { std::printf("x86-wave12-runtime-mmx: %d check(s) failed\n", failures); return 1; }
    std::printf("x86-wave12-runtime-mmx: worker idle waits, MMX and SSE forms, wide process enumeration and D3D9 trace sinks pass\n");
    return 0;
}
