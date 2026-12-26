// SPDX-License-Identifier: GPL-3.0-or-later
// Off-device regression checks for PE32 performance guards: no-op page
// protection keeps translated code, VirtualProtect reports the real old
// protection, range invalidation drops only overlapping blocks, a rejected
// block keeps its translatable prefix, Wine debug channels resolve to off, and
// guest code a host call runs never reads as a stalled host call.
// Built with ASan and UBSan by x86-perf-guards.sh.
#include <cstdio>
#include <string>
#include <vector>
#include "../host/x86/x86_play.h"

#if !defined(__linux__) || !defined(__x86_64__)
#error "x86-perf-guards runs off-device on Linux x86-64"
#endif

using namespace x86;

static int failures = 0;
#define EXPECT(c, ...) do { if (!(c)) { ++failures; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static constexpr uint32_t PAGE = Memory::PAGE, CODE = 0x10000, CODE2 = 0x11000, DATA = 0x20000;

struct Machine {
    Memory mem; ThunkTable thunks; Cpu cpu{mem, thunks};
    Machine() {
        mem.map(CODE, 2 * PAGE, PROT_R | PROT_W);
        mem.map(DATA, 4 * PAGE, PROT_R | PROT_W);
        cpu.dbt_enabled = mem.base() != nullptr;
        cpu.reg[ESP] = DATA + 4 * PAGE - 16;
    }
    void load(uint32_t at, const std::vector<uint8_t>& code) {
        const uint32_t page = at & ~(PAGE - 1);
        mem.protect(page, PAGE, PROT_R | PROT_W);
        mem.write_bytes(at, code.data(), uint32_t(code.size()));
        mem.protect(page, PAGE, PROT_R | PROT_X);
    }
    void run(uint32_t from, uint32_t stop) { cpu.eip = from; cpu.eflags = 2; cpu.run(stop); }
};

// Re-protecting a page with its current protection must not move its generation.
static void test_noop_protect_keeps_generation() {
    Machine m;
    m.load(CODE, {0xB8, 5, 0, 0, 0, 0xF4});
    m.run(CODE, CODE + 5);
    const uint32_t gen = m.mem.page_generation(CODE);
    m.mem.protect(CODE, PAGE, PROT_R | PROT_X);
    EXPECT(m.mem.page_generation(CODE) == gen, "no-op protect moved the code page generation");
    EXPECT(m.cpu.dbt_cache.count(CODE), "block at CODE was not translated");
    const uint64_t before = m.cpu.translated_blocks;
    m.run(CODE, CODE + 5);
    EXPECT(m.cpu.translated_blocks == before + 1 && m.cpu.reg[EAX] == 5, "cached block did not run after a no-op protect");
    m.mem.protect(CODE, PAGE, PROT_R | PROT_W | PROT_X);
    EXPECT(m.mem.page_generation(CODE) != gen, "a real protection change kept the generation");
}

// VirtualProtect answers the first page's real old protection, so a guest's restore is exact.
static void test_virtual_protect_old_value() {
    Memory mem; ThunkTable table; Host host; Registry reg; Guest guest(mem, host, reg); guest.register_all();
    guest.cur_teb = 0x2000;
    mem.map(0x2000, PAGE, PROT_R | PROT_W);
    mem.map(0x40000, PAGE, PROT_R | PROT_X);
    Cpu cpu(mem, table); cpu.reg[ESP] = 0x2800;
    auto it = reg.map.find({"kernel32.dll", "virtualprotect"});
    EXPECT(it != reg.map.end(), "VirtualProtect is not routed");
    if (it == reg.map.end()) return;
    auto protect = [&](uint32_t prot) {
        const uint32_t args[4] = {0x40000, PAGE, prot, 0x2f00};
        for (unsigned i = 0; i < 4; ++i) mem.w32(cpu.reg[ESP] + 4 + 4 * i, args[i]);
        mem.w32(0x2f00, 0xdeadbeef);
        EXPECT(it->second.fn(cpu) == 1, "VirtualProtect(0x%x) failed", prot);
        return mem.r32(0x2f00);
    };
    EXPECT(protect(0x40) == 0x20, "RX page did not report PAGE_EXECUTE_READ");
    EXPECT(protect(0x20) == 0x40, "RWX page did not report PAGE_EXECUTE_READWRITE");
    EXPECT(mem.protect_of(0x40000) == (PROT_R | PROT_X), "restoring the old value did not restore RX");
    const uint32_t gen = mem.page_generation(0x40000);
    EXPECT(protect(0x20) == 0x20, "RX page did not report PAGE_EXECUTE_READ again");
    EXPECT(mem.page_generation(0x40000) == gen, "no-op VirtualProtect moved the page generation");
    mem.protect(0x40000, PAGE, PROT_R | PROT_COW);
    EXPECT(protect(0x02) == 0x08, "copy-on-write page did not report PAGE_WRITECOPY");
    // A range extending past 4 GiB must fail with ERROR_INVALID_ADDRESS instead of overflowing page tables.
    mem.map(0xFFFFF000u, PAGE, PROT_R | PROT_W);
    const uint32_t oob[4] = {0xFFFFF000u, 0x2000u, 0x02u, 0x2f00u};
    for (unsigned i = 0; i < 4; ++i) mem.w32(cpu.reg[ESP] + 4 + 4 * i, oob[i]);
    mem.w32(0x2034, 0u);
    cpu.fs_base = 0x2000;
    EXPECT(it->second.fn(cpu) == 0, "VirtualProtect past 4 GiB should fail");
    EXPECT(mem.r32(0x2034) == 487u, "VirtualProtect past 4 GiB last error %u, want 487", mem.r32(0x2034));
}

// Invalidating one code page drops only its blocks and clears chain links into them.
static void test_range_invalidation_is_local() {
    Machine m;
    if (!m.cpu.dbt_enabled) { printf("SKIP range invalidation: no reserved-base memory\n"); return; }
    const uint32_t rel = CODE2 - (CODE + 10);
    m.load(CODE, {0xB8, 5, 0, 0, 0, 0xE9, uint8_t(rel), uint8_t(rel >> 8), uint8_t(rel >> 16), uint8_t(rel >> 24)});
    m.load(CODE2, {0xB8, 7, 0, 0, 0, 0xF4});
    m.run(CODE, CODE2 + 5);
    m.run(CODE, CODE2 + 5);  // second pass links CODE's jmp to the CODE2 block
    EXPECT(m.cpu.dbt_cache.count(CODE) && m.cpu.dbt_cache.count(CODE2), "both blocks were not translated");
    if (!m.cpu.dbt_cache.count(CODE) || !m.cpu.dbt_cache.count(CODE2)) return;
    EXPECT(m.cpu.dbt_cache[CODE].linked_target == &m.cpu.dbt_cache[CODE2], "jmp block was not linked to its target");
    m.cpu.invalidate_dbt_range(DATA, PAGE);
    EXPECT(m.cpu.dbt_cache.size() == 2, "invalidating a data page dropped code blocks");
    m.cpu.invalidate_dbt_range(CODE2, 1);
    EXPECT(m.cpu.dbt_cache.count(CODE) && !m.cpu.dbt_cache.count(CODE2), "invalidating CODE2 did not drop only its block");
    EXPECT(m.cpu.dbt_cache.count(CODE) && !m.cpu.dbt_cache[CODE].linked_target, "link into the dropped block survived");
    EXPECT(m.cpu.dbt_code_pages.count(CODE >> 12) && !m.cpu.dbt_code_pages.count(CODE2 >> 12), "code page index is stale");
    m.cpu.reg[EAX] = 0;
    m.run(CODE, CODE2 + 5);
    EXPECT(m.cpu.reg[EAX] == 7 && m.cpu.dbt_cache.count(CODE2), "rerun after invalidation did not retranslate CODE2");
    m.cpu.clear_dbt_cache();
    EXPECT(m.cpu.dbt_code_pages.empty(), "clearing the cache kept the code page index");
}

// A block ending in a call through a register keeps its prefix translated.
static void test_rejected_block_keeps_prefix() {
    Machine m;
    if (!m.cpu.dbt_enabled) { printf("SKIP prefix retry: no reserved-base memory\n"); return; }
    m.load(CODE, {0xB8, 1, 0, 0, 0, 0xBA, 2, 0, 0, 0, 0xFF, 0x51, 0x04, 0xF4});  // mov eax,1; mov edx,2; call [ecx+4]; hlt
    m.load(CODE2, {0xC3});
    m.mem.w32(DATA + 4, CODE2);
    m.cpu.reg[ECX] = DATA;
    m.run(CODE, CODE + 13);
    EXPECT(m.cpu.reg[EAX] == 1 && m.cpu.reg[EDX] == 2, "prefix did not run");
    auto block = m.cpu.dbt_cache.find(CODE);
    EXPECT(block != m.cpu.dbt_cache.end() && block->second.guest_length == 10 && block->second.interpreter_boundary,
           "rejected block did not keep its 10-byte prefix");
    EXPECT(!m.cpu.dbt_unsupported.count(CODE) && !m.cpu.dbt_unsupported.count(CODE + 5), "prefix instructions fell back to the interpreter");
    EXPECT(m.cpu.dbt_unsupported.count(CODE + 10), "the indirect call itself was not cached as unsupported");
}

// Wine's macros only call in while the channel's flags byte holds the lazy-init bit.
static void test_wine_channel_flags_resolve_off() {
    Memory mem; ThunkTable table; Host host; Registry reg; Guest guest(mem, host, reg); guest.register_all();
    guest.cur_teb = 0x2000;
    mem.map(0x2000, PAGE, PROT_R | PROT_W);
    mem.map(0x5000, PAGE, PROT_R);
    Cpu cpu(mem, table); cpu.reg[ESP] = 0x2800;
    auto call = [&](const char* name, std::initializer_list<uint32_t> args) {
        auto it = reg.map.find({"ntdll.dll", name});
        if (it == reg.map.end()) { EXPECT(false, "%s is not routed", name); return 0u; }
        unsigned i = 0; for (uint32_t arg : args) mem.w32(cpu.reg[ESP] + 4 + 4 * i++, arg);
        return it->second.fn(cpu);
    };
    const uint32_t channel = 0x2100, other = 0x2200, fixed = 0x2300;
    mem.w8(channel, 0xff); mem.w8(other, 0xff); mem.w8(fixed, 0x0f);
    EXPECT(call("__wine_dbg_get_channel_flags", {channel}) == 0, "channel flags were not 0");
    EXPECT(mem.r8(channel) == 0, "channel flags byte kept 0x%02x", mem.r8(channel));
    EXPECT(call("__wine_dbg_header", {3, other, 0}) == 0xffffffffu, "header did not return -1");
    EXPECT(mem.r8(other) == 0, "header left channel flags byte 0x%02x", mem.r8(other));
    EXPECT(call("__wine_dbg_get_channel_flags", {fixed}) == 0 && mem.r8(fixed) == 0x0f, "a resolved channel was rewritten");
    EXPECT(call("__wine_dbg_get_channel_flags", {0xffffffffu}) == 0, "an unmapped channel pointer was not tolerated");
    EXPECT(call("__wine_dbg_get_channel_flags", {0x5000}) == 0, "a read-only channel pointer was not tolerated");
    EXPECT(host.out.empty() && host.err.empty(), "debug routes wrote host output");
}

// A DllMain under LoadLibrary is guest time: the watchdog's host call start is 0 while it runs.
static void test_guest_callback_is_not_host_time() {
    Memory mem; ThunkTable thunks; Cpu cpu{mem, thunks};
    cpu.dbt_enabled = false; thunks.base = 0x7FFE0000; map_thunk_page(mem, thunks);
    mem.map(CODE, PAGE, PROT_R | PROT_W); mem.map(DATA, PAGE, PROT_R | PROT_W);
    const uint32_t fn = CODE + 0x100;
    int64_t before = 0, after = 0; std::vector<int64_t> during;
    uint32_t thunk = thunks.add(Thunk{"kernel32.dll", "LoadLibraryA", Conv::Stdcall, 0, [&](Cpu& c) -> uint32_t {
        before = c.watch.host_call_ns.load(); c.call(fn, {}); after = c.watch.host_call_ns.load(); return 0;
    }});
    const uint32_t rel = thunk - (CODE + 5);
    std::vector<uint8_t> code = {0xE8, uint8_t(rel), uint8_t(rel >> 8), uint8_t(rel >> 16), uint8_t(rel >> 24), 0xF4};
    std::vector<uint8_t> loop = {0xB9, 0x00, 0x00, 0x20, 0x00, 0x49, 0x75, 0xFD, 0xC3};  // mov ecx,2^21; dec/jnz; ret
    mem.write_bytes(CODE, code.data(), uint32_t(code.size()));
    mem.write_bytes(fn, loop.data(), uint32_t(loop.size()));
    mem.protect(CODE, PAGE, PROT_R | PROT_X);
    cpu.trace_fault_context = true;
    cpu.diag = [&](const std::string& line) { if (line.rfind("PE32 heartbeat: ", 0) == 0) during.push_back(cpu.watch.host_call_ns.load()); };
    cpu.eip = CODE; cpu.reg[ESP] = DATA + PAGE - 16;
    try { cpu.run(0); } catch (const Fault&) {}
    EXPECT(before != 0 && after == before, "host call start was not restored after the callback (%lld vs %lld)", (long long)after, (long long)before);
    EXPECT(!during.empty(), "no heartbeat inside the guest callback");
    for (int64_t value : during) EXPECT(value == 0, "guest callback still read as host time (%lld)", (long long)value);
    EXPECT(cpu.watch.host_call_ns.load() == 0, "host call start leaked after the outer call returned");
}

int main() {
    test_noop_protect_keeps_generation();
    test_virtual_protect_old_value();
    test_range_invalidation_is_local();
    test_rejected_block_keeps_prefix();
    test_wine_channel_flags_resolve_off();
    test_guest_callback_is_not_host_time();
    if (failures) { printf("X86-PERF-GUARDS FAIL: %d check(s)\n", failures); return 1; }
    printf("X86-PERF-GUARDS PASS: no-op protect, VirtualProtect old value, local range invalidation, prefix retry, Wine channel flags, guest callback watchdog\n");
    return 0;
}
