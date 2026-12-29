// SPDX-License-Identifier: GPL-3.0-or-later
// Off-device contract checks for five PE32 runtime fixes:
//   (a) VirtualQuery reports the process stack as one MEM_PRIVATE reservation (AllocationBase is the reserve base;
//       commit, guard and reserve pages are told apart) and never as an image;
//   (b) null-State safety in the host runtime (source contract: that code only builds for the Windows host);
//   (c) EFLAGS.ID (bit 21) survives pushfd/popfd in the interpreter and the translator, popfw leaves it alone, and
//       the CPUID availability probe (toggle ID, read it back) leaves DF clear;
//   (d) a worker body caps host sleeping at kWorkerSleepBudgetMs (100 ms) per body: short delays honor elapsed time,
//       finite or active Sleep-paced workers finish, an endless poller parks on its 64th poll, and the per-body
//       instruction budget is 300M;
//   (e) an import descriptor with OriginalFirstThunk == FirstThunk keeps its Hint/Name RVAs for the donor rebind.
// Runs in-memory i686 code, so it needs no cross compiler. Built with ASan and UBSan by x86-stack-eflags-loader.sh.
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>
#include "../host/x86/x86_guest.h"

#if !defined(__linux__) || !defined(__x86_64__)
#error "x86-stack-eflags-loader runs off-device on Linux x86-64"
#endif

using namespace x86;

static int failures = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #cond); ++failures; } } while (0)

static constexpr uint32_t PAGE = Memory::PAGE, TEB = 0x2000, MBI = 0x2c00;
static constexpr uint32_t MEM_COMMIT = 0x1000, MEM_RESERVE = 0x2000, MEM_PRIVATE = 0x20000, MEM_IMAGE = 0x1000000;
static constexpr uint32_t PAGE_READWRITE = 0x04, PAGE_GUARD_RW = 0x104;

static void put32(std::vector<uint8_t>& code, uint32_t v) { for (unsigned i = 0; i < 4; ++i) code.push_back(uint8_t(v >> (8 * i))); }

// ---- (a) VirtualQuery on the process stack ----

struct Env {
    Memory mem; ThunkTable table; Host host; Registry reg; Guest guest{mem, host, reg}; Cpu cpu{mem, table};
    using Fn = std::function<uint32_t(Cpu&)>;
    Fn* query_fn = nullptr;
    Env() {
        map_thunk_page(mem, table);
        guest.register_all();
        guest.cur_teb = TEB;
        mem.map(TEB, PAGE, PROT_R | PROT_W);
        cpu.fs_base = TEB; cpu.reg[ESP] = TEB + 0x800;
        auto q = reg.map.find({"kernel32.dll", "virtualquery"});
        CHECK(q != reg.map.end());
        if (q != reg.map.end()) query_fn = &q->second.fn;
    }
    struct Info { uint32_t base, allocation_base, alloc_protect, size, state, protect, type; };
    Info query(uint32_t addr) {
        if (!query_fn) return {};
        mem.w32(cpu.reg[ESP] + 4, addr); mem.w32(cpu.reg[ESP] + 8, MBI); mem.w32(cpu.reg[ESP] + 12, 28);
        (*query_fn)(cpu);
        return {mem.r32(MBI), mem.r32(MBI + 4), mem.r32(MBI + 8), mem.r32(MBI + 12), mem.r32(MBI + 16), mem.r32(MBI + 20), mem.r32(MBI + 24)};
    }
};

// A 1 MiB reservation ending at 0x300000 with three committed pages and a guard page below them.
static void check_stack_layout(Env& e, uint32_t reserve_base, uint32_t top) {
    const uint32_t limit = top - 3 * PAGE, guard = limit - PAGE;
    // Committed: the run extends to the stack top, and AllocationBase is the reserve base, not the page.
    auto c = e.query(top - PAGE + 0x123);
    CHECK(c.base == top - PAGE && c.allocation_base == reserve_base && c.alloc_protect == PAGE_READWRITE);
    CHECK(c.size == PAGE && c.state == MEM_COMMIT && c.protect == PAGE_READWRITE && c.type == MEM_PRIVATE);
    auto c0 = e.query(limit);
    CHECK(c0.base == limit && c0.allocation_base == reserve_base && c0.size == 3 * PAGE && c0.state == MEM_COMMIT && c0.type == MEM_PRIVATE);
    // The guard page is committed with PAGE_GUARD, one page long.
    auto g = e.query(guard + 0x10);
    CHECK(g.base == guard && g.allocation_base == reserve_base && g.alloc_protect == PAGE_READWRITE);
    CHECK(g.size == PAGE && g.state == MEM_COMMIT && g.protect == PAGE_GUARD_RW && g.type == MEM_PRIVATE);
    // Below the guard the pages are reserved, up to the guard page.
    auto r = e.query(reserve_base + 0x50000);
    CHECK(r.base == reserve_base + 0x50000 && r.allocation_base == reserve_base && r.alloc_protect == PAGE_READWRITE);
    CHECK(r.size == guard - (reserve_base + 0x50000) && r.state == MEM_RESERVE && r.protect == 0 && r.type == MEM_PRIVATE);
    auto lowest = e.query(reserve_base);
    CHECK(lowest.allocation_base == reserve_base && lowest.state == MEM_RESERVE);
    // Outside the reservation the answer is unchanged: the page below the reserve base is free.
    auto below = e.query(reserve_base - PAGE);
    CHECK(below.allocation_base != reserve_base && below.state == 0x10000u);
    // A stack floor derived from AllocationBase plus a safety margin stays inside the reservation.
    CHECK(c.allocation_base + 0x20000 < top);
}

static void stack_checks() {
    constexpr uint32_t TOP = 0x00300000, RESERVE_BASE = 0x00200000;
    {   // The reservation top is recorded by configure_stack.
        Env e;
        e.mem.map(TOP - 3 * PAGE, 3 * PAGE, PROT_R | PROT_W);
        e.mem.configure_stack(RESERVE_BASE, TOP - 3 * PAGE, TEB + 8, TOP);
        CHECK(e.mem.stack_top == TOP);
        check_stack_layout(e, RESERVE_BASE, TOP);
    }
    {   // Stack growth: touching the guard page commits it and moves the guard down one page. The commit run, the
        // guard page and the reserved run below it follow, and AllocationBase stays the reserve base throughout.
        Env e;
        const uint32_t limit = TOP - 3 * PAGE, guard = limit - PAGE;
        e.mem.map(limit, 3 * PAGE, PROT_R | PROT_W);
        e.mem.configure_stack(RESERVE_BASE, limit, TEB + 8, TOP);
        CHECK(e.mem.stack_guard == guard);
        e.mem.w8(guard + 8, 0x5A);
        CHECK(e.mem.stack_limit == guard && e.mem.stack_guard == guard - PAGE && e.mem.r32(TEB + 8) == guard);
        auto grown = e.query(guard);
        CHECK(grown.base == guard && grown.allocation_base == RESERVE_BASE && grown.size == 4 * PAGE);
        CHECK(grown.state == MEM_COMMIT && grown.protect == PAGE_READWRITE && grown.type == MEM_PRIVATE);
        auto next = e.query(guard - PAGE);
        CHECK(next.base == guard - PAGE && next.allocation_base == RESERVE_BASE && next.size == PAGE);
        CHECK(next.state == MEM_COMMIT && next.protect == PAGE_GUARD_RW && next.type == MEM_PRIVATE);
        auto below = e.query(RESERVE_BASE + 0x50000);
        CHECK(below.allocation_base == RESERVE_BASE && below.state == MEM_RESERVE && below.size == (guard - PAGE) - (RESERVE_BASE + 0x50000));
    }
    {   // Without a recorded top, VirtualQuery falls back to STACK_TOP.
        Env e;
        e.mem.map(STACK_TOP - 3 * PAGE, 3 * PAGE, PROT_R | PROT_W);
        e.mem.configure_stack(STACK_TOP - 0x100000, STACK_TOP - 3 * PAGE, TEB + 8);
        CHECK(e.mem.stack_top == 0);
        check_stack_layout(e, STACK_TOP - 0x100000, STACK_TOP);
    }
    {   // An executable image window that overlaps the stack never claims stack pages as MEM_IMAGE.
        Env e;
        e.mem.map(TOP - 3 * PAGE, 3 * PAGE, PROT_R | PROT_W);
        e.mem.configure_stack(RESERVE_BASE, TOP - 3 * PAGE, TEB + 8, TOP);
        e.guest.image_base = RESERVE_BASE; e.guest.image_size = 0x100000;
        auto c = e.query(TOP - PAGE);
        CHECK(c.type == MEM_PRIVATE && c.type != MEM_IMAGE && c.allocation_base == RESERVE_BASE);
    }
    {   // init_process wires the real process stack: the reserve base reads back as the allocation base.
        Env e;
        constexpr uint32_t BASE = 0x00400000;
        std::vector<uint8_t> f(0x400, 0);
        auto put = [&f](size_t at, uint32_t v, int n) { for (int i = 0; i < n; ++i) f[at + i] = uint8_t(v >> (8 * i)); };
        put(0, 0x5a4d, 2); put(0x3c, 0x80, 4);
        put(0x80, 0x4550, 4); put(0x84, 0x14c, 2); put(0x86, 1, 2); put(0x94, 224, 2); put(0x96, 0x102, 2);
        const size_t opt = 0x98;
        put(opt, 0x10b, 2); put(opt + 16, 0x1000, 4); put(opt + 28, BASE, 4); put(opt + 32, 0x1000, 4); put(opt + 36, 0x200, 4);
        put(opt + 56, 0x2000, 4); put(opt + 60, 0x200, 4); put(opt + 92, 16, 4);
        const size_t sec = opt + 224;
        std::memcpy(&f[sec], ".text", 5); put(sec + 8, 0x1000, 4); put(sec + 12, 0x1000, 4);
        put(sec + 16, 0x200, 4); put(sec + 20, 0x200, 4); put(sec + 36, 0x60000020u, 4);
        f[0x200] = 0xF4;
        Memory pm; ThunkTable pt; Registry pr; Cpu pc{pm, pt};
        map_thunk_page(pm, pt);
        Image img = load_pe32(pm, pt, pr, f, BASE);
        init_process(pm, pc, img);
        CHECK(pm.stack_top == STACK_TOP && pm.stack_reserve_base != 0);
    }
}

// ---- (b) null-State safety: the host runtime only builds for Windows, so this checks the guards in place ----

static std::string slurp(const std::string& rel) {
    std::string here = __FILE__; here = here.substr(0, here.find_last_of("/\\") + 1);
    std::ifstream in(here + rel, std::ios::binary);
    std::stringstream ss; ss << in.rdbuf();
    return ss.str();
}
static size_t occurrences(const std::string& hay, const std::string& needle) {
    size_t n = 0;
    for (size_t at = hay.find(needle); at != std::string::npos; at = hay.find(needle, at + needle.size())) ++n;
    return n;
}

static void null_state_checks() {
    const std::string rt = slurp("../host/play_runtime.h"), fn = slurp("../../uwph/kernel32/guest_module_filename.h");
    CHECK(!rt.empty() && !fn.empty());
    CHECK(rt.find("static Module* find(HMODULE h) { if(!state) return nullptr;") != std::string::npos);
    const size_t named = rt.find("static Module* named(const std::wstring& name) {");
    CHECK(named != std::string::npos && rt.find("if(!state) return nullptr;", named) < named + 120);
    CHECK(occurrences(fn, "handle?find(handle):(state?state->exe:nullptr)") == 2);
    CHECK(fn.find("find(handle):state->exe") == std::string::npos);
    // Every note() that evaluates describe() as an argument is behind a state check.
    size_t guarded = 0, total = 0;
    for (size_t at = rt.find("note(\"guest "); at != std::string::npos; at = rt.find("note(\"guest ", at + 1)) {
        const size_t eol = rt.find('\n', at), line_start = rt.rfind('\n', at) + 1;
        if (rt.substr(at, eol - at).find("describe(") == std::string::npos) continue;
        ++total; guarded += rt.compare(line_start, at - line_start, "    if(state)") == 0;
    }
    CHECK(total >= 4 && guarded == total);
}

// ---- (c) EFLAGS.ID ----

static void run_code(Cpu& cpu, Memory& mem, const std::vector<uint8_t>& code, uint32_t at) {
    mem.write_bytes(at, code.data(), uint32_t(code.size()));
    mem.protect(at, PAGE, PROT_R | PROT_X);
    cpu.eip = at;
    try { cpu.run(0); } catch (const Fault& f) { CHECK(f.kind == FaultKind::Unsupported && f.eip == at + code.size() - 1); }
}

static void eflags_checks() {
    CHECK(ID == 0x200000u);
    for (bool dbt : {false, true}) {
        constexpr uint32_t CODE = 0x40000, STACK = 0x10000;
        Memory mem; ThunkTable table; Cpu cpu{mem, table};
        mem.map(STACK, 0x2000, PROT_R | PROT_W); mem.map(CODE, PAGE, PROT_R | PROT_W);
        cpu.dbt_enabled = dbt && mem.base() != nullptr;
        // The availability probe a CRT runs before CPUID: save eax and ecx, toggle ID, read it back, compare, restore.
        // The `je` is taken only when ID did not toggle: then the `push ecx` is skipped and popfd restores a stale value.
        std::vector<uint8_t> code = {
            0x50, 0x51,                          // push eax; push ecx
            0x9C, 0x58, 0x89, 0xC1,              // pushfd; pop eax; mov ecx, eax
            0x35, 0x00, 0x00, 0x20, 0x00,        // xor eax, 0x200000
            0x50, 0x9D, 0x9C, 0x58,              // push eax; popfd; pushfd; pop eax
            0x39, 0xC8,                          // cmp eax, ecx
            0x74, 0x08,                          // je +8
            0xC7, 0x45, 0xBC, 0x01, 0, 0, 0,     // mov dword [ebp-0x44], 1: ID is writable, CPUID exists
            0x51, 0x9D, 0x59, 0x58, 0xF4};       // push ecx; popfd; pop ecx; pop eax; hlt
        cpu.reg[ESP] = STACK + 0x1000; cpu.reg[EBP] = STACK + 0x1800;
        cpu.reg[EAX] = 0x11111111u; cpu.reg[ECX] = 0x00000402u;   // a saved ecx that holds DF
        cpu.eflags = 2;
        mem.w32(cpu.reg[EBP] - 0x44, 0);
        run_code(cpu, mem, code, CODE);
        CHECK(mem.r32(cpu.reg[EBP] - 0x44) == 1);        // the probe saw ID toggle
        CHECK((cpu.eflags & DF) == 0);                    // and DF stayed clear
        CHECK((cpu.eflags & ID) == 0 && cpu.reg[EAX] == 0x11111111u && cpu.reg[ECX] == 0x402u);
        CHECK(cpu.reg[ESP] == STACK + 0x1000);

        // popfd sets and clears ID; pushfd reports it.
        Memory m2; ThunkTable t2; Cpu c2{m2, t2};
        m2.map(STACK, 0x2000, PROT_R | PROT_W); m2.map(CODE, PAGE, PROT_R | PROT_W);
        c2.dbt_enabled = dbt && m2.base() != nullptr;
        std::vector<uint8_t> set_id = {0x68}; put32(set_id, 0x00200002u);
        set_id.insert(set_id.end(), {0x9D, 0x9C, 0x58,                   // popfd; pushfd; pop eax
                                     0x6A, 0x00, 0x66, 0x9D,             // push 0; popfw: the low 16 bits only
                                     0x9C, 0x5B,                         // pushfd; pop ebx
                                     0x68});
        put32(set_id, 0x00000002u);
        set_id.insert(set_id.end(), {0x9D, 0x9C, 0x59, 0xF4});           // popfd; pushfd; pop ecx; hlt
        c2.reg[ESP] = STACK + 0x1000; c2.eflags = 2;
        run_code(c2, m2, set_id, CODE);
        CHECK((c2.reg[EAX] & ID) != 0);                   // popfd set ID
        CHECK((c2.reg[EBX] & ID) != 0);                   // popfw kept it
        CHECK((c2.reg[ECX] & ID) == 0 && (c2.eflags & ID) == 0);  // a popfd without the bit clears it
    }
}

// ---- (d) cooperative workers ----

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
    static std::pair<std::string, std::string> key(std::string d, std::string n) {
        for (auto& ch : d) ch = char(std::tolower((unsigned char)ch));
        for (auto& ch : n) ch = char(std::tolower((unsigned char)ch));
        return {d, n};
    }
    uint32_t call(const char* dll, const char* name, std::initializer_list<uint32_t> args) {
        unsigned i = 0;
        for (uint32_t v : args) mem.w32(cpu.reg[ESP] + 4 + 4 * i++, v);
        return reg.map.at(key(dll, name)).fn(cpu);
    }
    uint32_t stub(const char* dll, const char* name, Conv conv, unsigned argc) { return th.add(Thunk{dll, name, conv, argc, reg.map.at(key(dll, name)).fn}); }
};

// Runs `body` as a worker thread: the creator's zero sleep runs the pending body. Reports whether the body parked,
// the marker (0x3000) and counter (0x3004) words it left, and the host time the run took.
struct WorkerRun { bool parked; uint32_t marker, counter; long long ms; uint32_t esp; };
static std::vector<uint8_t> body_with_sleep_loop(GuestRig& rig, uint32_t code_at, uint32_t timeout, unsigned iterations, uint32_t work_loops, bool marker) {
    const uint32_t sleep_stub = rig.stub("kernel32.dll", "Sleep", Conv::Stdcall, 1);
    std::vector<uint8_t> code;
    if (iterations) { code.push_back(0xBB); put32(code, iterations); }                 // mov ebx, iterations
    const size_t top = code.size();
    code.insert(code.end(), {0xFF, 0x05}); put32(code, 0x3004);                         // inc dword [counter]
    if (work_loops) {
        code.push_back(0xB9); put32(code, work_loops);                                  // mov ecx, work_loops
        const size_t spin = code.size();
        code.push_back(0x49); code.push_back(0x75); code.push_back(uint8_t(spin - (code.size() + 1)));  // dec ecx; jnz spin
    }
    code.push_back(0x68); put32(code, timeout);                                         // push timeout
    code.push_back(0xE8); put32(code, sleep_stub - (code_at + uint32_t(code.size()) + 4));  // call Sleep
    if (iterations) { code.push_back(0x4B); code.push_back(0x75); code.push_back(uint8_t(top - (code.size() + 1))); }  // dec ebx; jnz top
    else { code.push_back(0xEB); code.push_back(uint8_t(top - (code.size() + 1))); }    // jmp top: endless poller
    if (marker) { code.insert(code.end(), {0xC7, 0x05}); put32(code, 0x3000); put32(code, 1); }  // mov dword [marker], 1
    code.push_back(0xC3);
    return code;
}
static WorkerRun run_worker(uint32_t timeout, unsigned iterations, uint32_t work_loops) {
    using Clock = std::chrono::steady_clock;
    GuestRig rig;
    constexpr uint32_t CODE = 0x40000;
    const std::vector<uint8_t> code = body_with_sleep_loop(rig, CODE, timeout, iterations, work_loops, iterations != 0);
    rig.mem.write_bytes(CODE, code.data(), uint32_t(code.size()));
    rig.mem.w32(0x3000, 0); rig.mem.w32(0x3004, 0);
    rig.call("kernel32.dll", "CreateThread", {0, 0, CODE, 0, 0, 0});
    const auto t0 = Clock::now();
    rig.call("kernel32.dll", "Sleep", {0});
    const long long ms = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - t0).count();
    return {rig.host.err.find("worker thread parked in Sleep") != std::string::npos, rig.mem.r32(0x3000), rig.mem.r32(0x3004), ms, rig.cpu.reg[ESP]};
}

static void worker_checks() {
    CHECK(Guest::kThreadBudget == 300ull * 1000 * 1000);
    CHECK(Guest::kMaxWorkerSleepPolls == 64 && Guest::kSleepProgressInsns == 10000);
    CHECK(Guest::kWorkerSleepBudgetMs == 100);
    // A single short sleep inside a worker honors real elapsed time within the per-body budget.
    {
        const WorkerRun r = run_worker(25, 1, 0);
        CHECK(!r.parked && r.marker == 1 && r.counter == 1 && r.ms >= 20 && r.ms < 500);
    }
    // A finite Sleep-paced worker: 5 short sleeps, then it records completion. It must not park.
    {
        const WorkerRun r = run_worker(10, 5, 0);
        CHECK(!r.parked && r.marker == 1 && r.counter == 5 && r.esp == 0x2f000);
        CHECK(r.ms < 500);
    }
    // An active worker: more than kSleepProgressInsns instructions of work between 80 sleeps. Progress restarts the
    // poll count, so it never reaches the limit even though it sleeps more often than kMaxWorkerSleepPolls.
    {
        const WorkerRun r = run_worker(10, 80, 6000);
        CHECK(!r.parked && r.marker == 1 && r.counter == 80);
        CHECK(r.ms < 600);   // 80 sleeps of 10 ms would take 800 ms on the host clock
    }
    // An endless poller parks on the 64th poll, and neither 60 s sleep touches the host clock.
    {
        const WorkerRun r = run_worker(60000, 0, 0);
        CHECK(r.parked && r.marker == 0 && r.counter == Guest::kMaxWorkerSleepPolls && r.esp == 0x2f000);
        CHECK(r.ms < 5000);
    }
    // The diagnostic names the repeated timed wait.
    {
        GuestRig rig;
        constexpr uint32_t CODE = 0x40000;
        const std::vector<uint8_t> code = body_with_sleep_loop(rig, CODE, 60000, 0, 0, false);
        rig.mem.write_bytes(CODE, code.data(), uint32_t(code.size()));
        rig.call("kernel32.dll", "CreateThread", {0, 0, CODE, 0, 0, 0});
        rig.call("kernel32.dll", "Sleep", {0});
        CHECK(rig.host.err.find("worker thread parked in Sleep") != std::string::npos);
        CHECK(rig.host.err.find("repeated timed waits") != std::string::npos);
        // The creator's own Sleep still waits on the host clock.
        using Clock = std::chrono::steady_clock;
        const auto t1 = Clock::now();
        rig.call("kernel32.dll", "Sleep", {60});
        CHECK(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - t1).count() >= 50);
    }
}

// ---- (e) OriginalFirstThunk == FirstThunk ----

// A PE32 DLL with one data section (RVA 0x1000). Every import's descriptor names the same RVA for its
// OriginalFirstThunk and FirstThunk, so the hint/name RVA lives only in the IAT until the loader binds it.
struct Export { std::string name; uint32_t rva; };
struct Import { std::string dll, sym; };
static uint32_t iat_rva(unsigned i) { return 0x1500 + 0x10 * i; }
static std::vector<uint8_t> make_dll(uint32_t base, const std::string& self, const std::vector<Export>& exports, const std::vector<Import>& imports) {
    std::vector<uint8_t> f(0x1200, 0);
    auto put = [&f](size_t at, uint32_t v, int n) { for (int i = 0; i < n; ++i) f[at + i] = uint8_t(v >> (8 * i)); };
    auto str = [&f](size_t at, const std::string& v) { std::memcpy(&f[at], v.c_str(), v.size() + 1); };
    auto at = [](uint32_t rva) { return size_t(rva - 0x1000 + 0x200); };
    put(0, 0x5a4d, 2); put(0x3c, 0x80, 4);
    put(0x80, 0x4550, 4); put(0x84, 0x14c, 2); put(0x86, 1, 2); put(0x94, 224, 2); put(0x96, 0x2102, 2);
    const size_t opt = 0x98;
    put(opt, 0x10b, 2); put(opt + 28, base, 4); put(opt + 32, 0x1000, 4); put(opt + 36, 0x200, 4);
    put(opt + 56, 0x2000, 4); put(opt + 60, 0x200, 4); put(opt + 92, 16, 4);
    if (!exports.empty()) { put(opt + 96, 0x1200, 4); put(opt + 100, 40, 4); }
    if (!imports.empty()) { put(opt + 104, 0x1400, 4); put(opt + 108, uint32_t(20 * (imports.size() + 1)), 4); }
    const size_t sec = opt + 224;
    std::memcpy(&f[sec], ".data", 5); put(sec + 8, 0x1000, 4); put(sec + 12, 0x1000, 4);
    put(sec + 16, 0x1000, 4); put(sec + 20, 0x200, 4); put(sec + 36, 0xc0000040u, 4);
    if (!exports.empty()) {
        const size_t n = exports.size(), dir = at(0x1200);
        put(dir + 12, 0x1380, 4); put(dir + 16, 1, 4); put(dir + 20, uint32_t(n), 4); put(dir + 24, uint32_t(n), 4);
        put(dir + 28, 0x1240, 4); put(dir + 32, 0x1260, 4); put(dir + 36, 0x1280, 4);
        for (size_t i = 0; i < n; ++i) {
            put(at(0x1240 + uint32_t(4 * i)), exports[i].rva, 4);
            put(at(0x1260 + uint32_t(4 * i)), 0x12a0 + uint32_t(0x10 * i), 4);
            put(at(0x1280 + uint32_t(2 * i)), uint32_t(i), 2);
            str(at(0x12a0 + uint32_t(0x10 * i)), exports[i].name);
        }
        str(at(0x1380), self);
    }
    for (size_t i = 0; i < imports.size(); ++i) {
        const uint32_t desc = 0x1400 + uint32_t(20 * i), iat = iat_rva(unsigned(i));
        const uint32_t hint = 0x1600 + uint32_t(0x40 * i), dll = hint + 0x20;
        put(at(desc), iat, 4); put(at(desc) + 12, dll, 4); put(at(desc) + 16, iat, 4);   // OriginalFirstThunk == FirstThunk
        put(at(iat), hint, 4);
        put(at(hint), 0, 2); str(at(hint + 2), imports[i].sym); str(at(dll), imports[i].dll);
    }
    return f;
}

static void loader_checks() {
    // load_pe32 keeps the hint/name RVA of an in-place import list before it writes the stub over it.
    {
        Memory mem; ThunkTable table; Registry reg;
        mem.map(0x1000, 0x30000, PROT_R | PROT_W); map_thunk_page(mem, table);
        Image img = load_pe32(mem, table, reg, make_dll(0x30000000u, "imp.dll", {}, {{"b.dll", "bdata"}}), 0x30000000u);
        auto it = img.unbound_thunks.find(iat_rva(0));
        CHECK(it != img.unbound_thunks.end() && it->second == 0x1600u);
    }
    // load_dll rebinds the same slot from the donor's export instead of failing on the overwritten IAT.
    {
        std::map<std::string, std::vector<uint8_t>> files = {{"b.dll", make_dll(0x30020000u, "b.dll", {{"bdata", 0x1100}}, {})}};
        Memory mem; ThunkTable table; Registry reg;
        mem.map(0x1000, 0x30000, PROT_R | PROT_W); map_thunk_page(mem, table);
        std::map<std::string, Dll> loaded;
        DllSource source = [&files](const std::string& name) { auto f = files.find(name); return f == files.end() ? std::vector<uint8_t>{} : f->second; };
        std::string error;
        try { load_dll(mem, table, reg, make_dll(0x30000000u, "imp.dll", {}, {{"b.dll", "bdata"}}), source, loaded, 0, nullptr, nullptr, "imp.dll"); }
        catch (const std::exception& e) { error = e.what(); }
        CHECK(error.empty());
        CHECK(loaded.count("b.dll") && loaded.count("imp.dll"));
        if (loaded.count("imp.dll")) {
            CHECK(mem.r32(loaded.at("imp.dll").image.base + iat_rva(0)) == 0x30020000u + 0x1100);
            CHECK(loaded.at("imp.dll").image.unresolved.empty());
        }
    }
}

int main() {
    try {
        stack_checks();
        null_state_checks();
        eflags_checks();
        worker_checks();
        loader_checks();
    } catch (const std::exception& e) {
        std::printf("X86-STACK-EFLAGS-LOADER FAIL: %s\n", e.what()); return 1;
    }
    if (failures) { std::printf("X86-STACK-EFLAGS-LOADER: %d failure(s)\n", failures); return 1; }
    std::printf("X86-STACK-EFLAGS-LOADER OK\n");
    return 0;
}
