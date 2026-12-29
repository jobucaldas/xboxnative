// SPDX-License-Identifier: GPL-3.0-or-later
#include "../host/mono_pinvoke_x86.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <initializer_list>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using namespace mono_pinvoke_x86;
using ThunkFn = ThunkPool::ThunkFn;

namespace {

int checks = 0;
int failures = 0;

#define CHECK(cond)                                                                    \
    do {                                                                               \
        ++checks;                                                                      \
        if (!(cond)) {                                                                 \
            ++failures;                                                                \
            std::fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #cond); \
        }                                                                              \
    } while (0)

constexpr uint16_t kWinapi = 0x0100;
constexpr uint16_t kCdecl = 0x0200;
constexpr uint16_t kStdcall = 0x0300;
constexpr uint16_t kThiscall = 0x0400;
constexpr uint16_t kFastcall = 0x0500;
constexpr uint16_t kNotSpec = 0x0000;
constexpr uint16_t kAnsi = 0x0002;
constexpr uint16_t kUnicode = 0x0004;
constexpr uint16_t kAuto = 0x0006;

ClassifyResult classify(uint16_t flags, uint8_t ret, const std::vector<uint8_t>& params,
                        bool ret_byref = false) {
    bool byref[kMaxParams + 1] = {};
    return classify_pinvoke(flags, ret, ret_byref, params.data(), byref, params.size());
}

Signature make_sig(RetKind ret, std::initializer_list<ArgKind> args,
                   CallConv conv = CallConv::Stdcall) {
    Signature sig;
    sig.conv = conv;
    sig.ret = ret;
    sig.argc = static_cast<uint8_t>(args.size());
    size_t i = 0;
    for (ArgKind kind : args) sig.args[i++] = kind;
    return sig;
}

uint64_t addr(const void* p) { return static_cast<uint64_t>(reinterpret_cast<uintptr_t>(p)); }

uint64_t call(ThunkFn fn, std::initializer_list<uint64_t> values = {}) {
    std::array<uint64_t, kMaxParams> a{};
    size_t i = 0;
    for (uint64_t v : values) a[i++] = v;
    return fn(a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7]);
}

// Fake guest: records every backend call and every scratch operation.
struct Recorder {
    struct Call {
        uint32_t fn;
        CallConv conv;
        std::vector<uint32_t> args;
    };
    std::vector<Call> calls;
    std::vector<std::string> logs;
    std::vector<std::string> scratch;
    std::function<void()> on_call;
    int resets = 0;
    uint32_t eax = 0;
    uint32_t edx = 0;
    bool call_ok = true;
    std::string fault;
    bool alloc_ok = true;
    bool call_throws = false;
    bool alloc_throws = false;
    bool reset_throws = false;
    bool log_throws = false;
    uint32_t next_guest = 0x10000;

    ThunkPool::Backend backend() {
        ThunkPool::Backend b;
        b.call = [this](uint32_t fn, CallConv conv, const uint32_t* args, size_t argc,
                        uint32_t& eax_out, uint32_t& edx_out, std::string& fault_out) {
            calls.push_back(Call{fn, conv, std::vector<uint32_t>(args, args + argc)});
            if (call_throws) throw std::runtime_error("backend call");
            if (on_call) on_call();
            if (!call_ok) {
                fault_out = fault;
                return false;
            }
            eax_out = eax;
            edx_out = edx;
            return true;
        };
        b.alloc_scratch = [this](const char* data, size_t bytes, uint32_t& guest) {
            if (alloc_throws) throw std::runtime_error("alloc");
            if (!alloc_ok) return false;
            scratch.emplace_back(data, bytes);
            guest = next_guest;
            next_guest += 0x100;
            return true;
        };
        b.reset_scratch = [this] {
            ++resets;
            if (reset_throws) throw std::runtime_error("reset");
        };
        b.log = [this](const std::string& msg) {
            logs.push_back(msg);
            if (log_throws) throw std::runtime_error("log");
        };
        return b;
    }

    int count_logs(const std::string& needle) const {
        int n = 0;
        for (const std::string& line : logs) {
            if (line.find(needle) != std::string::npos) ++n;
        }
        return n;
    }
};

void test_calling_conventions_and_charsets() {
    CHECK(classify(kWinapi, kMonoVoid, {}).ok);
    CHECK(classify(kWinapi, kMonoVoid, {}).sig.conv == CallConv::Stdcall);
    CHECK(classify(kStdcall, kMonoVoid, {}).ok);
    CHECK(classify(kStdcall, kMonoVoid, {}).sig.conv == CallConv::Stdcall);
    CHECK(classify(kCdecl, kMonoVoid, {}).ok);
    CHECK(classify(kCdecl, kMonoVoid, {}).sig.conv == CallConv::Cdecl);
    CHECK(!classify(kNotSpec, kMonoVoid, {}).ok);
    CHECK(!classify(kNotSpec, kMonoVoid, {}).reason.empty());
    CHECK(!classify(kThiscall, kMonoVoid, {}).ok);
    CHECK(!classify(kFastcall, kMonoVoid, {}).ok);

    CHECK(classify(kStdcall | kNotSpec, kMonoVoid, {kMonoString}).ok);
    CHECK(classify(kStdcall | kAnsi, kMonoVoid, {kMonoString}).ok);
    CHECK(classify(kStdcall | kNotSpec, kMonoVoid, {kMonoString}).sig.args[0] == ArgKind::AnsiStr);
    CHECK(!classify(kStdcall | kUnicode, kMonoVoid, {kMonoString}).ok);
    CHECK(!classify(kStdcall | kAuto, kMonoVoid, {kMonoString}).ok);
    CHECK(classify(kStdcall | kUnicode, kMonoVoid, {kMonoI4, kMonoPtr}).ok);
    CHECK(classify(kStdcall | kAuto, kMonoVoid, {kMonoI4, kMonoPtr}).ok);
    CHECK(!classify(kStdcall | kAnsi, kMonoString, {}).ok);
}

void test_param_count_and_descriptors() {
    CHECK(classify(kStdcall, kMonoVoid, std::vector<uint8_t>(kMaxParams, kMonoI4)).ok);
    CHECK(classify(kStdcall, kMonoVoid, std::vector<uint8_t>(kMaxParams, kMonoI4)).sig.argc == 8);
    CHECK(!classify(kStdcall, kMonoVoid, std::vector<uint8_t>(kMaxParams + 1, kMonoI4)).ok);

    const uint8_t one_i4[1] = {kMonoI4};
    const bool no_byref[1] = {false};
    const bool is_byref[1] = {true};
    CHECK(!classify_pinvoke(kStdcall, kMonoVoid, false, nullptr, no_byref, 1).ok);
    CHECK(!classify_pinvoke(kStdcall, kMonoVoid, false, one_i4, nullptr, 1).ok);
    CHECK(classify_pinvoke(kStdcall, kMonoVoid, false, nullptr, nullptr, 0).ok);
    CHECK(!classify_pinvoke(kStdcall, kMonoVoid, false, one_i4, is_byref, 1).ok);
    CHECK(!classify(kStdcall, kMonoI4, {}, true).ok);
}

void test_param_and_return_tables() {
    const std::vector<uint8_t> params_ok = {kMonoBoolean, kMonoChar, kMonoI1, kMonoU1, kMonoI2,
                                            kMonoU2,      kMonoI4,   kMonoU4, kMonoPtr, kMonoI,
                                            kMonoU,       kMonoString};
    for (int t = 0; t < 256; ++t) {
        const uint8_t mono = static_cast<uint8_t>(t);
        const bool want = std::find(params_ok.begin(), params_ok.end(), mono) != params_ok.end();
        CHECK(classify(kStdcall | kNotSpec, kMonoVoid, {mono}).ok == want);
    }
    for (uint8_t mono : {kMonoBoolean, kMonoChar, kMonoI1, kMonoU1, kMonoI2, kMonoU2, kMonoI4, kMonoU4}) {
        CHECK(classify(kStdcall, kMonoVoid, {mono}).sig.args[0] == ArgKind::I32);
    }
    for (uint8_t mono : {kMonoPtr, kMonoI, kMonoU}) {
        CHECK(classify(kStdcall, kMonoVoid, {mono}).sig.args[0] == ArgKind::Ptr32Opaque);
    }

    const std::vector<uint8_t> rets_ok = {kMonoVoid, kMonoBoolean, kMonoChar, kMonoI1, kMonoU1,
                                          kMonoI2,   kMonoU2,      kMonoI4,   kMonoU4, kMonoI8,
                                          kMonoU8};
    for (int t = 0; t < 256; ++t) {
        const uint8_t mono = static_cast<uint8_t>(t);
        const bool want = std::find(rets_ok.begin(), rets_ok.end(), mono) != rets_ok.end();
        CHECK(classify(kStdcall | kNotSpec, mono, {}).ok == want);
    }
    CHECK(classify(kStdcall, kMonoVoid, {}).sig.ret == RetKind::Void);
    CHECK(classify(kStdcall, kMonoU4, {}).sig.ret == RetKind::I32);
    CHECK(classify(kStdcall, kMonoI8, {}).sig.ret == RetKind::I64);
    CHECK(classify(kStdcall, kMonoU8, {}).sig.ret == RetKind::I64);
    CHECK(classify(kStdcall, kMonoI1, {}).sig.ret == RetKind::I8);
    CHECK(classify(kStdcall, kMonoU1, {}).sig.ret == RetKind::U8);
    CHECK(classify(kStdcall, kMonoI2, {}).sig.ret == RetKind::I16);
    CHECK(classify(kStdcall, kMonoU2, {}).sig.ret == RetKind::U16);
    CHECK(classify(kStdcall, kMonoChar, {}).sig.ret == RetKind::U16);
    CHECK(classify(kStdcall, kMonoBoolean, {}).sig.ret == RetKind::I32);
}

void test_calls_and_returns() {
    Recorder rec;
    ThunkPool pool(rec.backend());
    pool.activate();

    ThunkFn v0 = pool.bind("testlib.dll", "Void0", 0x1000, make_sig(RetKind::Void, {}));
    CHECK(v0 != nullptr);
    rec.eax = 0x1234;
    CHECK(call(v0) == 0);
    CHECK(rec.calls.size() == 1 && rec.calls[0].fn == 0x1000 && rec.calls[0].args.empty());

    ThunkFn i1 = pool.bind("testlib.dll", "I32One", 0x1100, make_sig(RetKind::I32, {ArgKind::I32}));
    CHECK(i1 != nullptr);
    rec.eax = 0xDEADBEEF;
    CHECK(call(i1, {0x100000007ULL}) == 0xDEADBEEFULL);
    CHECK(rec.calls.back().args == std::vector<uint32_t>{7});

    Signature eight = make_sig(RetKind::I64, {});
    eight.argc = 8;
    for (size_t i = 0; i < kMaxParams; ++i) eight.args[i] = ArgKind::I32;
    ThunkFn i8 = pool.bind("testlib.dll", "I64Eight", 0x1200, eight);
    CHECK(i8 != nullptr);
    rec.eax = 0x11111111;
    rec.edx = 0x22222222;
    CHECK(call(i8, {1, 2, 3, 4, 5, 6, 7, 8}) == 0x2222222211111111ULL);
    CHECK(rec.calls.back().args == (std::vector<uint32_t>{1, 2, 3, 4, 5, 6, 7, 8}));

    ThunkFn cd = pool.bind("testlib.dll", "Cdecl", 0x1300, make_sig(RetKind::Void, {}, CallConv::Cdecl));
    CHECK(cd != nullptr);
    call(cd);
    CHECK(rec.calls.back().conv == CallConv::Cdecl);

    const ClassifyResult c = classify(kStdcall | kNotSpec, kMonoI4, {kMonoString, kMonoI4});
    CHECK(c.ok);
    ThunkFn mixed = pool.bind("testlib.dll", "Mixed", 0x1400, c.sig);
    CHECK(mixed != nullptr);
    rec.eax = 42;
    CHECK(call(mixed, {0, 7}) == 42);
    CHECK(rec.calls.back().args == (std::vector<uint32_t>{0, 7}));
}

void test_ansi_strings() {
    Recorder rec;
    ThunkPool pool(rec.backend());
    pool.activate();
    ThunkFn str = pool.bind("testlib.dll", "Str", 0x2000, make_sig(RetKind::I32, {ArgKind::AnsiStr}));
    CHECK(str != nullptr);
    rec.eax = 5;

    CHECK(call(str, {0}) == 5);
    CHECK(rec.calls.back().args == std::vector<uint32_t>{0});
    CHECK(rec.resets == 0);

    const char hello[] = "hello";
    CHECK(call(str, {addr(hello)}) == 5);
    CHECK(rec.calls.back().args == std::vector<uint32_t>{0x10000});
    CHECK(rec.scratch.size() == 1 && rec.scratch[0] == std::string("hello\0", 6));
    CHECK(rec.resets == 1);

    std::vector<char> longest(kMaxAnsiBytes, 'a');
    longest[kMaxAnsiBytes - 1] = '\0';
    CHECK(call(str, {addr(longest.data())}) == 5);
    CHECK(rec.scratch.back().size() == kMaxAnsiBytes);
    CHECK(rec.resets == 2);

    std::vector<char> over(kMaxAnsiBytes + 1, 'a');
    over[kMaxAnsiBytes] = '\0';
    const size_t calls_before = rec.calls.size();
    CHECK(call(str, {addr(over.data())}) == 0);
    CHECK(rec.calls.size() == calls_before);
    CHECK(rec.count_logs("refusing") == 1);
    CHECK(rec.resets == 2);

    // First string copies, second is refused: the scratch arena still resets.
    ThunkFn pair = pool.bind("testlib.dll", "Pair", 0x2001,
                             make_sig(RetKind::Void, {ArgKind::AnsiStr, ArgKind::AnsiStr}));
    CHECK(pair != nullptr);
    const int resets_before = rec.resets;
    CHECK(call(pair, {addr(hello), addr(over.data())}) == 0);
    CHECK(rec.calls.size() == calls_before);
    CHECK(rec.resets == resets_before + 1);

    // A failed copy also resets the arena.
    rec.alloc_ok = false;
    CHECK(call(str, {addr(hello)}) == 0);
    CHECK(rec.calls.size() == calls_before);
    CHECK(rec.resets == resets_before + 2);
}

void test_opaque_pointers() {
    Recorder rec;
    ThunkPool pool(rec.backend());
    pool.activate();
    ThunkFn p = pool.bind("testlib.dll", "Ptr", 0x2100, make_sig(RetKind::I32, {ArgKind::Ptr32Opaque}));
    CHECK(p != nullptr);
    rec.eax = 9;
    CHECK(call(p, {0xDEADBEEFULL}) == 9);
    CHECK(rec.calls.back().args == std::vector<uint32_t>{0xDEADBEEFu});

    const size_t before = rec.calls.size();
    CHECK(call(p, {0x100000000ULL}) == 0);
    CHECK(rec.calls.size() == before);
    CHECK(rec.count_logs("above 32 bits") == 1);
}

void test_binding() {
    Recorder rec;
    ThunkPool pool(rec.backend());
    pool.activate();
    const Signature sig = make_sig(RetKind::I32, {ArgKind::I32});

    size_t slot_a = kMaxSlots;
    size_t slot_b = kMaxSlots;
    ThunkFn a = pool.bind("TestLib.DLL", "Fn", 0x3000, sig, &slot_a);
    ThunkFn b = pool.bind("testlib.dll", "Fn", 0x3000, sig, &slot_b);
    CHECK(a != nullptr && a == b);
    CHECK(slot_a == 0 && slot_b == 0);

    ThunkFn c = pool.bind("testlib.dll", "fn", 0x3000, sig);  // symbols are case sensitive
    CHECK(c != nullptr && c != a);

    CHECK(pool.bind("testlib.dll", "Fn", 0x4000, sig) == nullptr);
    Signature wider = sig;
    wider.ret = RetKind::I64;
    CHECK(pool.bind("testlib.dll", "Fn", 0x3000, wider) == nullptr);
    CHECK(rec.count_logs("refusing testlib.dll!Fn: conflicting binding") == 2);

    CHECK(pool.bind("testlib.dll", "Zero", 0, sig) == nullptr);
    CHECK(rec.count_logs("refusing testlib.dll!Zero: null guest address") == 1);

    Signature nine = sig;
    nine.argc = 9;
    CHECK(pool.bind("testlib.dll", "TooMany", 0x3001, nine) == nullptr);
    CHECK(rec.count_logs("refusing testlib.dll!TooMany: more than 8 arguments") == 1);
}

void test_slot_exhaustion() {
    Recorder rec;
    ThunkPool pool(rec.backend());
    pool.activate();
    const Signature sig = make_sig(RetKind::Void, {});

    std::vector<ThunkFn> fns;
    for (size_t i = 0; i < kMaxSlots; ++i) {
        size_t slot = kMaxSlots;
        ThunkFn fn = pool.bind("testlib.dll", "Sym" + std::to_string(i),
                               static_cast<uint32_t>(0x10000 + i), sig, &slot);
        CHECK(fn != nullptr && slot == i);
        fns.push_back(fn);
    }

    CHECK(pool.bind("testlib.dll", "Overflow", 0x20000, sig) == nullptr);
    CHECK(pool.bind("testlib.dll", "Overflow2", 0x20001, sig) == nullptr);
    CHECK(rec.count_logs("slots exhausted") == 1);
    CHECK(pool.bind("testlib.dll", "Sym0", 0x10000, sig) == fns[0]);

    for (size_t i = 0; i < kMaxSlots; ++i) {
        rec.calls.clear();
        CHECK(call(fns[i]) == 0);
        CHECK(rec.calls.size() == 1 && rec.calls[0].fn == 0x10000 + i);
    }
}

void test_fault_latches() {
    Recorder rec;
    ThunkPool pool(rec.backend());
    pool.activate();
    const Signature sig = make_sig(RetKind::I32, {});
    ThunkFn bad = pool.bind("testlib.dll", "Bad", 0x5000, sig);
    ThunkFn good = pool.bind("testlib.dll", "Good", 0x5001, sig);
    CHECK(bad != nullptr && good != nullptr);

    rec.call_ok = false;
    rec.fault = "access violation";
    CHECK(call(bad) == 0);
    CHECK(rec.calls.size() == 1);
    CHECK(rec.count_logs("testlib.dll!Bad fault: access violation") == 1);

    // The backend would succeed now, but the pool stays latched.
    rec.call_ok = true;
    CHECK(call(good) == 0);
    CHECK(call(bad) == 0);
    CHECK(rec.calls.size() == 1);

    // A latched pool refuses new bindings too.
    CHECK(pool.bind("testlib.dll", "Late", 0x5002, sig) == nullptr);
    CHECK(rec.count_logs("refusing bind after a guest fault") == 1);
}

void test_reentry_refused() {
    Recorder rec;
    ThunkPool pool(rec.backend());
    pool.activate();
    const Signature sig = make_sig(RetKind::I32, {});
    ThunkFn outer = pool.bind("testlib.dll", "Outer", 0x6000, sig);
    ThunkFn inner = pool.bind("testlib.dll", "Inner", 0x6001, sig);
    CHECK(outer != nullptr && inner != nullptr);

    bool bind_inside_refused = false;
    rec.on_call = [&] {
        static_cast<void>(call(inner));
        bind_inside_refused = pool.bind("testlib.dll", "Late", 0x6002, sig) == nullptr;
    };
    CHECK(call(outer) == 0);
    CHECK(rec.calls.size() == 1);
    CHECK(rec.count_logs("refusing re-entrant thunk call") == 1);
    CHECK(bind_inside_refused);

    rec.on_call = nullptr;
    CHECK(call(inner) == 0);
    CHECK(rec.calls.size() == 2 && rec.calls.back().fn == 0x6001);
}

void test_activation() {
    Recorder rec;
    const Signature sig = make_sig(RetKind::Void, {});
    ThunkFn fn = nullptr;
    {
        ThunkPool pool(rec.backend());
        fn = pool.bind("testlib.dll", "Route", 0x7000, sig);
        CHECK(fn != nullptr);
        CHECK(call(fn) == 0);
        CHECK(rec.calls.empty());  // not active yet
        pool.activate();
        CHECK(call(fn) == 0);
        CHECK(rec.calls.size() == 1);
    }
    CHECK(call(fn) == 0);
    CHECK(rec.calls.size() == 1);  // destroyed pool no longer routes

    // An empty pool has no bindings, so slot 0 is out of range there.
    ThunkPool other(rec.backend());
    other.activate();
    CHECK(call(fn) == 0);
    CHECK(rec.calls.size() == 1);
}

// A thunk call blocked inside the backend on a worker thread. deactivate() or destruction on this thread must wait
// until the call returns, and a call that starts after that is refused. ASan and UBSan watch the teardown.
void drain_in_flight_call(bool explicit_deactivate) {
    std::mutex gate_mutex;
    std::condition_variable gate;
    bool entered = false;
    bool released = false;
    std::atomic<bool> call_finished{false};
    std::atomic<int> backend_calls{0};
    ThunkPool::Backend backend;
    backend.call = [&](uint32_t, CallConv, const uint32_t*, size_t, uint32_t& eax, uint32_t& edx, std::string&) {
        ++backend_calls;
        std::unique_lock<std::mutex> lock(gate_mutex);
        entered = true;
        gate.notify_all();
        gate.wait(lock, [&] { return released; });
        lock.unlock();
        eax = 42;
        edx = 0;
        call_finished = true;
        return true;
    };
    auto pool = std::make_unique<ThunkPool>(std::move(backend));
    CHECK(pool->activate());
    const ThunkFn fn = pool->bind("testlib.dll", "Block", 0x9000, make_sig(RetKind::I32, {}));
    CHECK(fn != nullptr);
    if (!fn) return;

    uint64_t worker_result = 0;
    std::thread worker([&] { worker_result = call(fn); });
    {
        std::unique_lock<std::mutex> lock(gate_mutex);
        gate.wait(lock, [&] { return entered; });
    }
    // The call is in flight and stays blocked until this thread has started waiting on it.
    std::thread releaser([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
        {
            std::lock_guard<std::mutex> lock(gate_mutex);
            released = true;
        }
        gate.notify_all();
    });
    if (explicit_deactivate) {
        pool->deactivate();
        CHECK(call_finished.load());  // returned only after the in-flight call did
        CHECK(call(fn) == 0);         // refused now
        CHECK(backend_calls.load() == 1);
    }
    pool.reset();                     // destruction drains too, and the pool is gone while its thunk is still held
    CHECK(call_finished.load());
    releaser.join();
    worker.join();
    CHECK(worker_result == 42);
    CHECK(call(fn) == 0);
    CHECK(backend_calls.load() == 1);
}

void test_deactivate_drains_in_flight_call() {
    drain_in_flight_call(true);
    drain_in_flight_call(false);
}

void test_deactivate_inside_thunk_refused() {
    Recorder rec;
    ThunkPool pool(rec.backend());
    CHECK(pool.activate());
    ThunkFn fn = pool.bind("testlib.dll", "Self", 0x9100, make_sig(RetKind::I32, {}));
    CHECK(fn != nullptr);
    rec.on_call = [&] { pool.deactivate(); };  // would wait on itself
    static_cast<void>(call(fn));
    CHECK(rec.count_logs("refusing to deactivate during a thunk call") == 1);
    rec.on_call = nullptr;
    static_cast<void>(call(fn));
    CHECK(rec.calls.size() == 2);  // still active
}

void test_missing_backend_call() {
    ThunkPool::Backend empty;
    ThunkPool pool(empty);
    pool.activate();
    ThunkFn fn = pool.bind("testlib.dll", "NoCall", 0x8000, make_sig(RetKind::I32, {}));
    CHECK(fn != nullptr);
    CHECK(call(fn) == 0);
}

void test_narrowed_returns() {
    Recorder rec;
    ThunkPool pool(rec.backend());
    pool.activate();
    const uint32_t upper_80 = 0xDEADBE80u;
    const uint32_t upper_01 = 0xDEAD8001u;
    struct Case {
        uint8_t mono;
        uint32_t eax;
        uint64_t want;
    };
    const Case cases[] = {
        {kMonoI1, upper_80, 0xFFFFFFFFFFFFFF80ULL},
        {kMonoU1, upper_80, 0x80ULL},
        {kMonoI2, upper_01, 0xFFFFFFFFFFFF8001ULL},
        {kMonoU2, upper_01, 0x8001ULL},
        {kMonoChar, upper_01, 0x8001ULL},
        {kMonoBoolean, upper_80, 0xDEADBE80ULL},
        {kMonoI4, upper_80, 0xDEADBE80ULL},
        {kMonoU4, upper_01, 0xDEAD8001ULL},
    };
    for (const Case& c : cases) {
        const ClassifyResult r = classify(kStdcall, c.mono, {});
        ThunkFn fn = pool.bind("testlib.dll", "Ret" + std::to_string(c.mono),
                               static_cast<uint32_t>(0xA000u + c.mono), r.sig);
        CHECK(r.ok && fn != nullptr);
        if (fn == nullptr) continue;
        rec.eax = c.eax;
        CHECK(call(fn) == c.want);
    }
}

void test_activation_refuses_switch() {
    Recorder rec_a;
    Recorder rec_b;
    ThunkPool a(rec_a.backend());
    ThunkPool b(rec_b.backend());
    const Signature sig = make_sig(RetKind::Void, {});
    ThunkFn fa = a.bind("testlib.dll", "A", 0xB000, sig);
    ThunkFn fb = b.bind("testlib.dll", "B", 0xB100, sig);
    CHECK(fa != nullptr && fb != nullptr);

    CHECK(a.activate());
    CHECK(!b.activate());
    CHECK(rec_b.count_logs("refusing activation") == 1);
    CHECK(call(fa) == 0);
    CHECK(rec_a.calls.size() == 1 && rec_b.calls.empty());
    CHECK(a.activate());  // activating the active pool again succeeds

    a.deactivate();
    CHECK(b.activate());
    CHECK(call(fb) == 0);
    CHECK(rec_b.calls.size() == 1 && rec_a.calls.size() == 1);
}

void test_throwing_backend() {
    const char hello[] = "hello";

    {
        // A throwing call returns 0, resets scratch, logs and latches the pool.
        Recorder rec;
        ThunkPool pool(rec.backend());
        pool.activate();
        ThunkFn thr = pool.bind("testlib.dll", "Throws", 0x9000, make_sig(RetKind::I32, {ArgKind::AnsiStr}));
        ThunkFn after = pool.bind("testlib.dll", "After", 0x9001, make_sig(RetKind::I32, {}));
        CHECK(thr != nullptr && after != nullptr);
        rec.call_throws = true;
        CHECK(call(thr, {addr(hello)}) == 0);
        CHECK(rec.resets == 1);
        CHECK(rec.count_logs("testlib.dll!Throws backend threw") == 1);
        rec.call_throws = false;
        CHECK(call(after) == 0);
        CHECK(rec.calls.size() == 1);  // latched: only the throwing call reached the backend
        CHECK(pool.bind("testlib.dll", "Late", 0x9002, make_sig(RetKind::Void, {})) == nullptr);
    }
    {
        // A throwing scratch copy returns 0, latches the pool and never reaches the call.
        Recorder rec;
        ThunkPool pool(rec.backend());
        pool.activate();
        ThunkFn str = pool.bind("testlib.dll", "AllocThrows", 0x9100, make_sig(RetKind::I32, {ArgKind::AnsiStr}));
        CHECK(str != nullptr);
        rec.alloc_throws = true;
        CHECK(call(str, {addr(hello)}) == 0);
        CHECK(rec.calls.empty());
        CHECK(rec.resets == 1);
        CHECK(rec.count_logs("testlib.dll!AllocThrows ANSI copy threw") == 1);
        CHECK(pool.bind("testlib.dll", "Late", 0x9101, make_sig(RetKind::Void, {})) == nullptr);
    }
    {
        // A throwing scratch reset is contained in the destructor and latches the pool.
        Recorder rec;
        ThunkPool pool(rec.backend());
        pool.activate();
        ThunkFn str = pool.bind("testlib.dll", "ResetThrows", 0x9200, make_sig(RetKind::I32, {ArgKind::AnsiStr}));
        CHECK(str != nullptr);
        rec.eax = 7;
        rec.reset_throws = true;
        CHECK(call(str, {addr(hello)}) == 7);
        CHECK(rec.resets == 1);
        rec.reset_throws = false;
        CHECK(call(str, {addr(hello)}) == 0);
        CHECK(rec.calls.size() == 1);
    }
    {
        // A throwing log raised by a refusal is contained by the thunk itself.
        Recorder rec;
        ThunkPool pool(rec.backend());
        pool.activate();
        ThunkFn ptr = pool.bind("testlib.dll", "PtrRefused", 0x9300, make_sig(RetKind::I32, {ArgKind::Ptr32Opaque}));
        CHECK(ptr != nullptr);
        rec.log_throws = true;
        bool escaped = false;
        uint64_t result = 1;
        try {
            result = call(ptr, {1ULL << 32});
        } catch (...) {
            escaped = true;
        }
        CHECK(!escaped);
        CHECK(result == 0);
        CHECK(rec.calls.empty());
        CHECK(rec.count_logs("exception contained at thunk boundary") == 1);
        rec.log_throws = false;
        CHECK(pool.bind("testlib.dll", "Late", 0x9301, make_sig(RetKind::Void, {})) == nullptr);
    }
}

void test_stale_thunk_refused() {
    const Signature sig = make_sig(RetKind::Void, {});
    ThunkFn fa = nullptr;
    Recorder rec_b;
    {
        Recorder rec_a;
        ThunkPool a(rec_a.backend());
        a.activate();
        fa = a.bind("testlib.dll", "A", 0xB000, sig);
        CHECK(fa != nullptr);
        a.deactivate();
    }  // pool A is destroyed; fa is now a stale thunk

    ThunkPool b(rec_b.backend());
    b.activate();
    ThunkFn fb = b.bind("testlib.dll", "B", 0xB100, sig);
    CHECK(fb != nullptr);

    CHECK(call(fa) == 0);
    CHECK(rec_b.calls.empty());
    CHECK(rec_b.count_logs("stale thunk refused") == 1);

    CHECK(call(fb) == 0);
    CHECK(rec_b.calls.size() == 1 && rec_b.calls[0].fn == 0xB100);
}

}  // namespace

int main() {
    test_calling_conventions_and_charsets();
    test_param_count_and_descriptors();
    test_param_and_return_tables();
    test_calls_and_returns();
    test_narrowed_returns();
    test_ansi_strings();
    test_opaque_pointers();
    test_binding();
    test_slot_exhaustion();
    test_fault_latches();
    test_reentry_refused();
    test_throwing_backend();
    test_activation();
    test_activation_refuses_switch();
    test_stale_thunk_refused();
    test_deactivate_drains_in_flight_call();
    test_deactivate_inside_thunk_refused();
    test_missing_backend_call();

    if (failures != 0) {
        std::fprintf(stderr, "mono pinvoke x86: %d of %d checks failed\n", failures, checks);
        return 1;
    }
    std::printf("PASS mono pinvoke x86 classifier and thunk pool (%d checks)\n", checks);
    return 0;
}
