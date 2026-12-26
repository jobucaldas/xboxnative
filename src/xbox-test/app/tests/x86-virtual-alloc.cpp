// SPDX-License-Identifier: GPL-3.0-or-later
// Off-device regression checks for the PE32 VirtualAlloc lifecycle: 64 KiB
// allocation granularity, MEM_RELEASE unmapping and invalidating translated
// code, re-reserving a released address, sub-range MEM_DECOMMIT, and the
// 4 GiB edges. Built with ASan and UBSan by x86-virtual-alloc.sh.
#include <cstdio>
#include <utility>
#include <vector>
#include "../host/x86/x86_play.h"

#if !defined(__linux__) || !defined(__x86_64__)
#error "x86-virtual-alloc runs off-device on Linux x86-64"
#endif

using namespace x86;

static int failures = 0;
#define EXPECT(c, ...) do { if (!(c)) { ++failures; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static constexpr uint32_t PAGE = Memory::PAGE, TEB = 0x2000;
static constexpr uint32_t RESERVE_COMMIT = 0x3000, COMMIT = 0x1000, DECOMMIT = 0x4000, RELEASE = 0x8000, RWX = 0x40;

struct Env {
    Memory mem; ThunkTable table; Host host; Registry reg; Guest guest{mem, host, reg}; Cpu cpu{mem, table};
    std::vector<std::pair<uint32_t, uint32_t>> invalidated;
    using Fn = std::function<uint32_t(Cpu&)>;
    Fn* alloc = nullptr; Fn* release = nullptr;
    Env() {
        guest.register_all();
        guest.cur_teb = TEB;
        mem.map(TEB, PAGE, PROT_R | PROT_W);
        cpu.fs_base = TEB; cpu.reg[ESP] = TEB + 0x800;
        cpu.dbt_enabled = mem.base() != nullptr;
        guest.invalidate_dbt = [this](uint32_t base, uint32_t size) { invalidated.emplace_back(base, size); cpu.invalidate_dbt_range(base, size); };
        auto a = reg.map.find({"kernel32.dll", "virtualalloc"}), f = reg.map.find({"kernel32.dll", "virtualfree"});
        EXPECT(a != reg.map.end() && f != reg.map.end(), "VirtualAlloc/VirtualFree are not routed");
        if (a != reg.map.end()) alloc = &a->second.fn;
        if (f != reg.map.end()) release = &f->second.fn;
    }
    uint32_t call(Fn& fn, std::initializer_list<uint32_t> args) {
        unsigned i = 0;
        for (uint32_t v : args) mem.w32(cpu.reg[ESP] + 4 + 4 * i++, v);
        mem.w32(TEB + 0x34, 0);
        return fn(cpu);
    }
    uint32_t va(uint32_t addr, uint32_t size, uint32_t type = RESERVE_COMMIT, uint32_t prot = RWX) { return call(*alloc, {addr, size, type, prot}); }
    uint32_t vf(uint32_t addr, uint32_t size, uint32_t type) { return call(*release, {addr, size, type}); }
    uint32_t last_error() { return mem.r32(TEB + 0x34); }
    // Writes `mov eax, value; hlt` at `at` and runs it; the guest page must be executable.
    uint32_t run_code(uint32_t at, uint32_t value) {
        const uint8_t code[6] = {0xB8, uint8_t(value), uint8_t(value >> 8), uint8_t(value >> 16), uint8_t(value >> 24), 0xF4};
        mem.write_bytes(at, code, sizeof code);
        cpu.eip = at; cpu.eflags = 2; cpu.run(at + 5);
        return cpu.reg[EAX];
    }
};

// NULL-address allocations are 64 KiB aligned and 64 KiB apart, whatever their size.
static void test_granularity() {
    Env e; if (!e.alloc) return;
    uint32_t a = e.va(0, 0x1000), b = e.va(0, 0x1000), c = e.va(0, 0x11000), d = e.va(0, 0x1000);
    EXPECT(a >= 0x60000000u && (a & 0xffffu) == 0, "first allocation 0x%x is not 64 KiB aligned", a);
    EXPECT(b == a + 0x10000u, "second allocation 0x%x is not one granule after 0x%x", b, a);
    EXPECT(c == b + 0x10000u && d == c + 0x20000u, "17-page allocation did not take two granules (0x%x, 0x%x)", c, d);
    EXPECT(e.mem.mapped(a) && !e.mem.mapped(a + PAGE), "only the requested page should be mapped");
    // An obstacle that is mapped but not tracked (a section view, an image) is skipped, not overlapped.
    Env o; o.mem.map(0x60010000u, PAGE, PROT_R | PROT_W);
    uint32_t p = o.va(0, 0x20000);
    EXPECT(p == 0x60020000u, "allocation 0x%x did not skip the mapped page at 0x60010000", p);
}

// MEM_RELEASE unmaps, drops translated blocks and frees the address for a new reservation.
static void test_release_and_rereserve() {
    Env e; if (!e.alloc) return;
    uint32_t a = e.va(0, 0x2000);
    EXPECT(e.run_code(a, 5) == 5, "code in the first allocation did not run");
    if (e.cpu.dbt_enabled) EXPECT(e.cpu.dbt_cache.count(a), "block at the allocation was not translated");
    EXPECT(e.vf(a, 0x1000, RELEASE) == 0 && e.last_error() == 87, "MEM_RELEASE with a size must fail with 87 (got %u)", e.last_error());
    EXPECT(e.vf(a + PAGE, 0, RELEASE) == 0 && e.last_error() == 87, "MEM_RELEASE of a non-base address must fail with 87 (got %u)", e.last_error());
    EXPECT(e.mem.mapped(a), "a rejected release unmapped the allocation");
    EXPECT(e.vf(a, 0, RELEASE) == 1, "MEM_RELEASE at the base failed");
    EXPECT(!e.mem.mapped(a) && !e.mem.mapped(a + PAGE), "released pages are still mapped");
    EXPECT(!e.invalidated.empty() && e.invalidated.back() == std::make_pair(a, 0x2000u), "release did not invalidate the whole allocation");
    EXPECT(!e.cpu.dbt_cache.count(a), "release left a translated block behind");
    EXPECT(e.vf(a, 0, RELEASE) == 0 && e.last_error() == 487, "double release must fail with 487 (got %u)", e.last_error());
    // Re-reserve exactly the released address and run different code there.
    EXPECT(e.va(a, 0x1000) == a, "re-reserve at the released address was refused");
    EXPECT(e.run_code(a, 7) == 7, "re-reserved memory ran stale translated code");
    EXPECT(e.vf(a, 0, RELEASE) == 1, "release after re-reserve failed");
    // The NULL search reuses the released range instead of growing forever.
    EXPECT(e.va(0, 0x1000) == a, "a released range was not reused by a NULL allocation");
}

// MEM_DECOMMIT of a page-aligned sub-range keeps the reservation and drops translated code in it.
static void test_decommit_subrange() {
    Env e; if (!e.alloc) return;
    uint32_t r = e.va(0, 4 * PAGE), mid = r + 2 * PAGE;
    EXPECT(e.run_code(mid, 11) == 11, "code in the middle page did not run");
    EXPECT(e.vf(mid, PAGE, DECOMMIT) == 1, "sub-range MEM_DECOMMIT failed");
    EXPECT(e.mem.mapped(r) && e.mem.mapped(r + PAGE) && !e.mem.mapped(mid) && e.mem.mapped(r + 3 * PAGE), "decommit touched the wrong pages");
    EXPECT(!e.invalidated.empty() && e.invalidated.back() == std::make_pair(mid, PAGE), "decommit did not invalidate exactly the sub-range");
    EXPECT(!e.cpu.dbt_cache.count(mid), "decommit left a translated block behind");
    EXPECT(e.va(mid, PAGE, COMMIT) == mid && e.mem.mapped(mid), "recommit inside the reservation failed");
    EXPECT(e.mem.r8(mid) == 0, "recommitted page is not zero-filled");
    EXPECT(e.run_code(mid, 13) == 13, "recommitted page ran stale translated code");
    // An unaligned range covers every page it touches.
    EXPECT(e.vf(r + 0x1800, 0x1000, DECOMMIT) == 1 && !e.mem.mapped(r + PAGE) && !e.mem.mapped(mid), "unaligned decommit did not cover both pages");
    // Bad ranges fail without side effects.
    EXPECT(e.vf(r + 3 * PAGE, 2 * PAGE, DECOMMIT) == 0 && e.last_error() == 487 && e.mem.mapped(r + 3 * PAGE), "decommit past the reservation must fail with 487");
    EXPECT(e.vf(r, 0xffffffffu, DECOMMIT) == 0 && e.last_error() == 487, "decommit with a wrapping size must fail with 487");
    EXPECT(e.vf(r + PAGE, 0, DECOMMIT) == 0 && e.last_error() == 87, "size 0 decommit of a non-base address must fail with 87");
    EXPECT(e.vf(r, 0x1000, 0) == 0 && e.last_error() == 87, "VirtualFree without a free type must fail with 87");
    // Size 0 at the base decommits the whole reservation; the region is still releasable.
    EXPECT(e.vf(r, 0, DECOMMIT) == 1 && !e.mem.mapped(r) && !e.mem.mapped(r + 3 * PAGE), "size 0 decommit at the base left pages mapped");
    EXPECT(e.vf(r, 0, RELEASE) == 1, "release after a full decommit failed");
}

// Sizes and addresses at the 4 GiB edge fail cleanly; the last page is usable.
static void test_four_gib_edges() {
    Env e; if (!e.alloc) return;
    EXPECT(e.va(0, 0xffffffffu) == 0 && e.last_error() == 8, "a 4 GiB request must fail with 8 (got %u)", e.last_error());
    EXPECT(e.va(0, 0xfffff001u) == 0 && e.last_error() == 8, "a size that rounds to 4 GiB must fail with 8 (got %u)", e.last_error());
    EXPECT(e.va(0, 0xfffff000u) == 0, "a request that cannot fit above the arena base must fail");
    EXPECT(e.va(0xFFFFF000u, 0x2000) == 0 && e.last_error() == 487, "a range past 4 GiB must fail with 487 (got %u)", e.last_error());
    EXPECT(e.va(0xFFFFF000u, 0x1000, COMMIT) == 0xFFFFF000u, "the last page could not be committed");
    EXPECT(e.mem.mapped(0xFFFFF000u), "the last page is not mapped");
    EXPECT(e.vf(0xFFFFF000u, 0, RELEASE) == 1 && !e.mem.mapped(0xFFFFF000u), "the last page could not be released");
    EXPECT(e.vf(0xFFFFF000u, 0x2000, DECOMMIT) == 0 && e.last_error() == 487, "decommit across 4 GiB must fail with 487");
    bool threw = false;
    try { e.mem.unmap(0xFFFFF000u, 0x2000); } catch (const std::runtime_error&) { threw = true; }
    EXPECT(threw, "Memory::unmap past 4 GiB must throw instead of indexing out of range");
    // An 8-byte store (FPU environment zeros) shifts a 32-bit value by 32 or more.
    e.mem.map(0x30000, PAGE, PROT_R | PROT_W);
    e.mem.w(0x30000, 0x11223344u, 8);
    EXPECT(e.mem.r32(0x30000) == 0x11223344u && e.mem.r32(0x30004) == 0, "8-byte store did not zero-extend");
}

int main() {
    test_granularity();
    test_release_and_rereserve();
    test_decommit_subrange();
    test_four_gib_edges();
    if (failures) { printf("X86-VIRTUAL-ALLOC FAIL: %d check(s)\n", failures); return 1; }
    printf("X86-VIRTUAL-ALLOC PASS: 64 KiB granularity, release unmaps and invalidates, re-reserve, sub-range decommit, 4 GiB edges\n");
    return 0;
}
