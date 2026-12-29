// SPDX-License-Identifier: GPL-3.0-or-later
// Drives x86::LibrarySession against the two fixture DLLs built by x86-library-session.sh.
// Usage: x86-library-session <dir holding lib-a.dll and lib-b.dll>
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <memory>
#include <mutex>
#include <thread>
#include "../host/x86/x86_library.h"
using namespace x86;

static int g_failed = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("FAIL line %d: %s\n", __LINE__, #cond); ++g_failed; } } while (0)

// Guest stdout and the session's own notes, in arrival order. The worker thread appends, the test thread reads.
struct Log {
    std::mutex mutex;
    std::vector<std::string> lines;
    void add(const std::string& text) {
        std::lock_guard<std::mutex> lock(mutex);
        size_t at = 0;
        while (at < text.size()) {
            size_t end = text.find('\n', at); if (end == std::string::npos) end = text.size();
            if (end > at) lines.push_back(text.substr(at, end - at));
            at = end + 1;
        }
    }
    std::vector<std::string> snapshot() { std::lock_guard<std::mutex> lock(mutex); return lines; }
    size_t count(const std::string& line) { size_t n = 0; for (const auto& l : snapshot()) n += l == line; return n; }
    // Position of the first occurrence, or -1.
    long index_of(const std::string& line) {
        auto all = snapshot();
        auto it = std::find(all.begin(), all.end(), line);
        return it == all.end() ? -1 : long(it - all.begin());
    }
};

static std::vector<uint8_t> slurp(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return {};
    return std::vector<uint8_t>{std::istreambuf_iterator<char>(f), {}};
}

static LibraryOptions options_for(const std::string& dir, Log& log) {
    LibraryOptions o;
    o.exe_name = "custom-host";
    o.dll_source = [dir](const std::string& name) { return slurp(dir + "/" + name); };
    o.tee = [&log](const std::string& text) { log.add(text); };
    o.scratch_size = 8192;
    return o;
}

static void test_session(const std::string& dir) {
    Log log;
    std::atomic<LibrarySession*> probe{nullptr};
    std::atomic<int> probe_runs{0}, probe_refused{0};
    LibraryOptions o = options_for(dir, log);
    // A guest write reaches this sink on the worker thread: a call back into the session must fail, not deadlock.
    o.tee = [&](const std::string& text) {
        log.add(text);
        if (LibrarySession* s = probe.load()) {
            ++probe_runs;
            const bool refused = !s->call(0x1000, {}).ok && s->load_dll("lib-b.dll") == 0 && s->scratch_alloc(8) == 0 && !s->broken();
            if (refused) ++probe_refused;
        }
    };
    LibrarySession s(o);
    CHECK(s.ready());
    CHECK(!s.broken());

    // A missing module is an ordinary failure.
    CHECK(s.load_dll("missing.dll") == 0);
    CHECK(!s.broken());
    CHECK(s.ready());

    // lib-a pulls in lib-b: both attach, dependency first.
    const uint32_t a = s.load_dll("lib-a.dll");
    CHECK(a != 0);
    CHECK(log.count("attach lib-b") == 1 && log.count("attach lib-a") == 1);
    CHECK(log.index_of("attach lib-b") >= 0 && log.index_of("attach lib-b") < log.index_of("attach lib-a"));
    CHECK(s.load_dll("lib-a.dll") == a);  // already loaded: same base, no second attach
    CHECK(log.count("attach lib-a") == 1);
    const uint32_t b = s.load_dll("lib-b.dll");
    CHECK(b != 0 && b != a);

    const uint32_t add = s.get_proc_address(a, "add"), sum3 = s.get_proc_address(a, "sum3"), cstr_len = s.get_proc_address(a, "cstr_len");
    const uint32_t make_u64 = s.get_proc_address(a, "make_u64"), sum7 = s.get_proc_address(a, "sum7");
    const uint32_t main_base = s.get_proc_address(a, "get_main_base"), main_path = s.get_proc_address(a, "get_main_path");
    const uint32_t via_import = s.get_proc_address(a, "call_lib_b"), ping = s.get_proc_address(a, "ping");
    CHECK(add && sum3 && cstr_len && make_u64 && sum7 && main_base && main_path && via_import && ping);
    CHECK(s.get_proc_address(a, "no_such_export") == 0);
    CHECK(s.get_proc_address(a, "") == 0);
    CHECK(s.get_proc_address(a, std::string("add\0x", 5)) == 0);
    CHECK(s.get_proc_address(a, std::string(5000, 'x')) == 0);
    CHECK(s.get_proc_address(0x12340000, "add") == 0);
    CHECK(!s.broken());
    uint32_t by_ordinal = 0;
    for (uint16_t n = 1; n <= 16 && !by_ordinal; ++n) if (s.get_proc_address_ordinal(a, n) == add) by_ordinal = n;
    CHECK(by_ordinal != 0);
    CHECK(s.get_proc_address_ordinal(a, 0x7777) == 0);

    // cdecl, stdcall, an argument list longer than four, and the vector and buffer overloads.
    CHECK(s.call(add, {2, 3}).ok && s.call(add, {2, 3}).eax == 5);
    CHECK(s.call(add, std::vector<uint32_t>{40, 2}).eax == 42);
    const uint32_t two_args[2] = {7, 8};
    CHECK(s.call(add, two_args, 2).eax == 15);
    CHECK(s.call(sum3, {1, 2, 3}).eax == 6);
    CHECK(s.call(sum7, {1, 2, 3, 4, 5, 6, 7}).eax == 140);
    CHECK(s.call(via_import, {}).eax == 0xB0B);
    // The stack is balanced after each convention, so a long run of calls still works.
    bool balanced = true;
    for (uint32_t i = 0; i < 200 && balanced; ++i) balanced = s.call(sum3, {i, 1, 1}).eax == i + 2 && s.call(add, {i, 1}).eax == i + 1;
    CHECK(balanced);

    // A 64-bit return arrives in EDX:EAX.
    const CallResult wide = s.call(make_u64, {0x11223344u, 0x55667788u});
    CHECK(wide.ok && wide.eax == 0x11223344u && wide.edx == 0x55667788u && wide.eax != wide.edx);

    // Bad input is a plain failure, not a broken session.
    CHECK(!s.call(0, {}).ok);
    CHECK(!s.call(add, nullptr, 2).ok);
    // Unmapped guest memory reads as a clean failure.
    char probe_byte[4] = {};
    CHECK(!s.read_guest_bytes(0x10, probe_byte, 4));
    CHECK(!s.read_guest_bytes(0xfffffff0u, probe_byte, 4));
    CHECK(!s.read_guest_bytes(0xfffffffeu, probe_byte, 4));
    CHECK(!s.broken());

    // The main module is the stub: preferred base, and the configured name.
    CHECK(s.call(main_base, {}).eax == 0x00400000u);
    s.scratch_reset();
    const uint32_t path = s.scratch_alloc(260);
    CHECK(path != 0);
    const CallResult len = s.call(main_path, {path, 260});
    char text[32] = {};
    CHECK(len.ok && len.eax == 11 && s.read_guest_bytes(path, text, 12) && std::string(text) == "custom-host");

    // Scratch: aligned, bounded, zero-filled, reclaimable.
    s.scratch_reset();
    const uint32_t first = s.scratch_alloc(1);
    CHECK(first != 0 && first % 8 == 0);
    const uint32_t second = s.scratch_alloc(3);
    CHECK(second != 0 && second % 8 == 0 && second > first);
    const uint32_t wide_aligned = s.scratch_alloc(16, 64);
    CHECK(wide_aligned != 0 && wide_aligned % 64 == 0);
    CHECK(s.scratch_alloc(0) == 0);
    CHECK(s.scratch_alloc(0xffffffffu) == 0);
    CHECK(s.scratch_alloc(16, 3) == 0);
    CHECK(s.scratch_alloc(16, 0) == 0);
    CHECK(s.write_scratch_bytes(nullptr, 4) == 0 && s.write_scratch_bytes("ab", 0) == 0);
    CHECK(!s.broken());
    s.scratch_reset();
    CHECK(s.scratch_alloc(8192) == first);  // the whole arena, from the same start
    CHECK(s.scratch_alloc(1) == 0);
    s.scratch_reset();
    const uint32_t dirty = s.write_scratch_cstr("garbage!");
    CHECK(dirty == first);
    s.scratch_reset();
    uint8_t zeros[8] = {1, 1, 1, 1, 1, 1, 1, 1};
    CHECK(s.scratch_alloc(8) == first && s.read_guest_bytes(first, zeros, 8));
    CHECK(std::all_of(zeros, zeros + 8, [](uint8_t v) { return v == 0; }));

    // A symbol lookup leaves scratch data alone: the string written before it is still intact, and is
    // what the function it finds is handed.
    s.scratch_reset();
    const uint32_t live = s.write_scratch_cstr("persistent-string");
    CHECK(live != 0);
    const uint32_t later = s.get_proc_address(a, "cstr_len");
    CHECK(later == cstr_len);
    CHECK(s.call(later, {live}).eax == 17);
    char back[18] = {};
    CHECK(s.read_guest_bytes(live, back, 18) && std::string(back) == "persistent-string");
    const uint32_t next_alloc = s.scratch_alloc(8);
    CHECK(next_alloc >= live + 18);  // the lookup did not move the scratch offset

    // Another host thread can use the session.
    CallResult from_thread;
    std::thread other([&] { from_thread = s.call(add, {20, 22}); });
    other.join();
    CHECK(from_thread.ok && from_thread.eax == 42);

    // A call from the worker itself (here, from the output sink) is refused.
    probe = &s;
    const CallResult printed = s.call(ping, {});
    probe = nullptr;
    CHECK(printed.ok);
    CHECK(probe_runs.load() >= 1 && probe_refused.load() == probe_runs.load());
    CHECK(log.count("ping") == 1);

    // Shutdown detaches in reverse load order, once.
    CHECK(log.count("detach lib-a") == 0);
    s.shutdown();
    CHECK(!s.ready());
    CHECK(log.count("detach lib-a") == 1 && log.count("detach lib-b") == 1);
    CHECK(log.index_of("detach lib-a") >= 0 && log.index_of("detach lib-a") < log.index_of("detach lib-b"));
    CHECK(log.index_of("detach lib-a") > log.index_of("attach lib-a"));
    s.shutdown();
    CHECK(log.count("detach lib-a") == 1 && log.count("detach lib-b") == 1);
    CHECK(!s.call(add, {1, 2}).ok);
    CHECK(s.load_dll("lib-a.dll") == 0);
    CHECK(s.get_proc_address(a, "add") == 0);
    CHECK(s.scratch_alloc(8) == 0);
}

static void test_fault(const std::string& dir) {
    Log log;
    {
        LibrarySession s(options_for(dir, log));
        const uint32_t a = s.load_dll("lib-a.dll");
        CHECK(a != 0);
        const uint32_t add = s.get_proc_address(a, "add"), ping = s.get_proc_address(a, "ping"), fault = s.get_proc_address(a, "trigger_fault");
        CHECK(add && ping && fault);
        CHECK(s.call(add, {1, 1}).eax == 2);
        const size_t lines_before = log.snapshot().size();

        CallResult r;
        bool threw = false;
        try { r = s.call(fault, {}); } catch (...) { threw = true; }
        CHECK(!threw);
        CHECK(!r.ok);
        CHECK(!r.fault.empty());
        CHECK(r.eax == 0 && r.edx == 0);
        CHECK(s.broken());
        CHECK(!s.last_error().empty());
        std::printf("x86-library-session: fault reported: %s\n", r.fault.c_str());

        // Nothing enters guest code once broken.
        const size_t lines_after_fault = log.snapshot().size();
        CHECK(!s.call(add, {1, 1}).ok);
        CHECK(s.call(0, {}).fault.find("broken") != std::string::npos);  // the broken status wins over the null address
        CHECK(!s.call(ping, {}).ok);
        CHECK(s.load_dll("lib-b.dll") == 0);
        CHECK(s.load_dll("lib-a.dll") == 0);
        CHECK(s.get_proc_address(a, "add") == 0);
        CHECK(s.get_proc_address_ordinal(a, 1) == 0);
        CHECK(s.scratch_alloc(8) == 0);
        CHECK(s.write_scratch_cstr("x") == 0);
        CHECK(s.write_scratch_bytes("x", 1) == 0);
        CHECK(log.count("ping") == 0);
        CHECK(log.snapshot().size() == lines_after_fault);
        CHECK(lines_after_fault >= lines_before);
    }
    // A broken session does not run DllMain(DLL_PROCESS_DETACH).
    CHECK(log.count("detach lib-a") == 0 && log.count("detach lib-b") == 0);
}

// The instruction budget is per top-level entry: many calls together run far more instructions than the limit.
static void test_budget(const std::string& dir) {
    Log log;
    LibraryOptions o = options_for(dir, log);
    o.instruction_limit = 3000;
    LibrarySession s(o);
    const uint32_t a = s.load_dll("lib-a.dll");
    CHECK(a != 0);
    const uint32_t add = s.get_proc_address(a, "add");
    bool all_ok = add != 0;
    for (uint32_t i = 0; i < 3000 && all_ok; ++i) all_ok = s.call(add, {i, 1}).eax == i + 1;
    CHECK(all_ok);
    CHECK(!s.broken());
}

// A session whose DLL source never serves anything still starts, and shuts down cleanly.
static void test_empty(const std::string& dir) {
    Log log;
    LibraryOptions o = options_for(dir, log);
    o.dll_source = nullptr;
    o.exe_name.clear();
    o.scratch_size = 0;  // rounds up to one page
    LibrarySession s(o);
    CHECK(s.ready());
    CHECK(s.load_dll("lib-a.dll") == 0);
    CHECK(!s.broken());
    CHECK(s.scratch_alloc(4096) != 0);
    CHECK(s.scratch_alloc(1) == 0);
}

// A DllMain that ends the process fails the load, breaks the session, and nothing runs afterwards.
static void test_exit_in_dllmain(const std::string& dir) {
    Log log;
    LibrarySession s(options_for(dir, log));
    CHECK(s.load_dll("lib-exit.dll") == 0);
    CHECK(s.broken());
    CHECK(s.last_error().find("exited") != std::string::npos);
    CHECK(s.load_dll("lib-a.dll") == 0);
    CHECK(s.get_proc_address(0x24000000, "add") == 0);
    CHECK(!s.call(0x1000, {}).ok);
    CHECK(s.scratch_alloc(8) == 0);
    CHECK(log.count("attach lib-a") == 0);
}

// ExitProcess from a called function fails that call and breaks the session.
static void test_exit_in_call(const std::string& dir) {
    Log log;
    LibrarySession s(options_for(dir, log));
    const uint32_t a = s.load_dll("lib-a.dll");
    const uint32_t exit_now = s.get_proc_address(a, "exit_now"), ping = s.get_proc_address(a, "ping");
    CHECK(a != 0 && exit_now != 0 && ping != 0);
    const CallResult r = s.call(exit_now, {});
    CHECK(!r.ok);
    CHECK(r.fault.find("exited") != std::string::npos);
    CHECK(s.broken());
    CHECK(!s.call(ping, {}).ok);
    CHECK(s.load_dll("lib-b.dll") == 0);
    CHECK(s.get_proc_address(a, "add") == 0);
    CHECK(log.count("ping") == 0);
}

// A throwing host hook fails initialization: no exception reaches the caller, and every method fails.
static void test_init_failure(const std::string& dir) {
    Log log;
    LibraryOptions o = options_for(dir, log);
    o.configure_host = [](Host&) { throw std::runtime_error("configure failed"); };
    bool threw = false;
    try {
        LibrarySession s(o);
        CHECK(!s.ready());
        CHECK(s.broken());
        CHECK(s.last_error().find("configure failed") != std::string::npos);
        CHECK(s.load_dll("lib-a.dll") == 0);
        CHECK(!s.call(0x1000, {}).ok);
        CHECK(s.scratch_alloc(8) == 0);
        char byte = 0;
        CHECK(!s.read_guest_bytes(0x00400000, &byte, 1));
        s.shutdown();
    } catch (...) { threw = true; }
    CHECK(!threw);
}

// A detach that faults does not keep the earlier module from detaching, and shutdown still returns.
static void test_detach_fault(const std::string& dir) {
    Log log;
    LibrarySession s(options_for(dir, log));
    CHECK(s.load_dll("lib-d1.dll") != 0);
    CHECK(s.load_dll("lib-d2.dll") != 0);
    CHECK(log.count("attach lib-d1") == 1 && log.count("attach lib-d2") == 1);
    bool threw = false;
    try { s.shutdown(); } catch (...) { threw = true; }
    CHECK(!threw);
    CHECK(!s.ready());
    CHECK(log.count("detach lib-d1") == 1);
}

// Cpu::call_args on its own: argument order past four, EDX out, the null buffer guard, and an exited process.
static void test_call_args_direct() {
    Memory mem; ThunkTable table; map_thunk_page(mem, table);
    mem.map(0x00200000, 0x10000, PROT_R | PROT_W);
    const uint32_t code = 0x00100000;
    mem.map(code, Memory::PAGE, PROT_R | PROT_W);
    const uint8_t body[] = {0x8B, 0x44, 0x24, 0x14, 0x8B, 0x54, 0x24, 0x08, 0xC3};  // mov eax,[esp+20]; mov edx,[esp+8]; ret
    mem.write_bytes(code, body, sizeof body);
    mem.protect(code, Memory::PAGE, PROT_R | PROT_X);
    Cpu cpu(mem, table);
    cpu.reg[ESP] = 0x00208000; cpu.reg[EDX] = 0xAAAA;
    const uint32_t args[5] = {10, 20, 30, 40, 50};
    uint32_t edx = 0xdead;
    CHECK(cpu.call_args(code, args, 5, &edx) == 50);  // the fifth argument, so the order is preserved
    CHECK(edx == 20);                                 // the callee's EDX, not the restored one
    CHECK(cpu.reg[EDX] == 0xAAAA && cpu.reg[ESP] == 0x00208000);
    CHECK(cpu.call(code, {1, 2, 3, 4, 5}) == 5);
    bool unsupported = false;
    edx = 0xdead;
    try { cpu.call_args(code, nullptr, 2, &edx); } catch (const Fault& f) { unsupported = f.kind == FaultKind::Unsupported; }
    CHECK(unsupported);
    CHECK(edx == 0 && cpu.reg[ESP] == 0x00208000 && cpu.depth == 0);
    bool threw = false;
    try { cpu.call_args(code, nullptr, 0); } catch (...) { threw = true; }
    CHECK(!threw);
    cpu.exited = true;
    edx = 0xdead;
    CHECK(cpu.call_args(code, args, 5, &edx) == 0);
    CHECK(edx == 0);
}

int main(int argc, char** argv) {
    if (argc < 2) { std::printf("usage: x86-library-session <fixture dir>\n"); return 2; }
    const std::string dir = argv[1];
    if (slurp(dir + "/lib-a.dll").empty() || slurp(dir + "/lib-b.dll").empty()) { std::printf("FAIL cannot read the fixture DLLs in %s\n", dir.c_str()); return 2; }
    test_session(dir);
    test_fault(dir);
    test_budget(dir);
    test_empty(dir);
    test_exit_in_dllmain(dir);
    test_exit_in_call(dir);
    test_init_failure(dir);
    test_detach_fault(dir);
    test_call_args_direct();
    if (g_failed) { std::printf("X86-LIBRARY-SESSION FAIL: %d check(s) failed\n", g_failed); return 1; }
    std::printf("X86-LIBRARY-SESSION PASS: load order, reverse detach (once), cdecl/stdcall/7-argument calls, EDX:EAX return, "
                "scratch arena, lookup leaves scratch intact, second thread, re-entry refused, fault latches broken, per-call budget, "
                "ExitProcess in DllMain and in a call, init failure, detach fault resilience, Cpu::call_args direct\n");
    return 0;
}
