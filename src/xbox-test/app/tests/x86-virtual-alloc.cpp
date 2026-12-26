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
static constexpr uint32_t RESERVE_COMMIT = 0x3000, COMMIT = 0x1000, RESERVE = 0x2000, DECOMMIT = 0x4000, RELEASE = 0x8000, RESET = 0x80000, RWX = 0x40, RW = 0x04;
static constexpr uint32_t MBI = 0x2c00, STATE_COMMIT = 0x1000, STATE_RESERVE = 0x2000;

struct Env {
    Memory mem; ThunkTable table; Host host; Registry reg; Guest guest{mem, host, reg}; Cpu cpu{mem, table};
    std::vector<std::pair<uint32_t, uint32_t>> invalidated;
    using Fn = std::function<uint32_t(Cpu&)>;
    Fn* alloc = nullptr; Fn* release = nullptr; Fn* query_fn = nullptr;
    Env() {
        guest.register_all();
        guest.cur_teb = TEB;
        mem.map(TEB, PAGE, PROT_R | PROT_W);
        cpu.fs_base = TEB; cpu.reg[ESP] = TEB + 0x800;
        cpu.dbt_enabled = mem.base() != nullptr;
        guest.invalidate_dbt = [this](uint32_t base, uint32_t size) { invalidated.emplace_back(base, size); cpu.invalidate_dbt_range(base, size); };
        auto a = reg.map.find({"kernel32.dll", "virtualalloc"}), f = reg.map.find({"kernel32.dll", "virtualfree"}), q = reg.map.find({"kernel32.dll", "virtualquery"});
        EXPECT(a != reg.map.end() && f != reg.map.end() && q != reg.map.end(), "VirtualAlloc/VirtualFree/VirtualQuery are not routed");
        if (a != reg.map.end()) alloc = &a->second.fn;
        if (f != reg.map.end()) release = &f->second.fn;
        if (q != reg.map.end()) query_fn = &q->second.fn;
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
    struct Info { uint32_t base, allocation_base, size, state, protect; };
    Info query(uint32_t addr) {
        call(*query_fn, {addr, MBI, 28});
        return {mem.r32(MBI), mem.r32(MBI + 4), mem.r32(MBI + 12), mem.r32(MBI + 16), mem.r32(MBI + 20)};
    }
    bool faults(uint32_t addr) {
        try { mem.r8(addr); } catch (const Fault&) { return true; }
        return false;
    }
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
    EXPECT(e.va(0xFFFFF000u, 0x1000) == 0xFFFFF000u, "the last page could not be reserved and committed");
    EXPECT(e.mem.mapped(0xFFFFF000u) && !e.mem.mapped(0xFFFF0000u), "only the last page should be mapped");
    EXPECT(e.vf(0xFFFFF000u, 0x2000, DECOMMIT) == 0 && e.last_error() == 487 && e.mem.mapped(0xFFFFF000u), "decommit across 4 GiB must fail with 487");
    EXPECT(e.vf(0xFFFF0000u, 0, RELEASE) == 1 && !e.mem.mapped(0xFFFFF000u), "the last granule could not be released");
    bool threw = false;
    try { e.mem.unmap(0xFFFFF000u, 0x2000); } catch (const std::runtime_error&) { threw = true; }
    EXPECT(threw, "Memory::unmap past 4 GiB must throw instead of indexing out of range");
    // An 8-byte store (FPU environment zeros) shifts a 32-bit value by 32 or more.
    e.mem.map(0x30000, PAGE, PROT_R | PROT_W);
    e.mem.w(0x30000, 0x11223344u, 8);
    EXPECT(e.mem.r32(0x30000) == 0x11223344u && e.mem.r32(0x30004) == 0, "8-byte store did not zero-extend");
}

// An explicit low reserve and its release must not pull the NULL search into the DLL arena below 0x60000000.
static void test_low_reserve_does_not_drag_hint() {
    Env e; if (!e.alloc) return;
    EXPECT(e.va(0x5fff1000u, 0x1000, RESERVE) == 0x5fff0000u, "explicit reserve was not rounded down to 64 KiB");
    EXPECT(e.vf(0x5fff0000u, 0, RELEASE) == 1, "release of the low reservation failed");
    uint32_t p = e.va(0, 0x1000);
    EXPECT(p >= 0x60000000u && (p & 0xffffu) == 0, "NULL allocation 0x%x is below the arena or unaligned after a low release", p);
    // A committed low range that spans into the arena behaves the same.
    EXPECT(e.vf(p, 0, RELEASE) == 1, "release failed");
    EXPECT(e.va(0x5fff8000u, 0x20000) == 0x5fff8000u, "committed low reserve failed");
    EXPECT(e.vf(0x5fff0000u, 0, RELEASE) == 1, "release of the spanning reservation failed");
    p = e.va(0, 0x1000);
    EXPECT(p == 0x60000000u, "NULL allocation 0x%x is not the arena base after a spanning release", p);
}

// Explicit MEM_RESERVE: 64 KiB base, exact commit range, and a refusal instead of a silent move.
static void test_explicit_reserve() {
    Env e; if (!e.alloc) return;
    EXPECT(e.va(0x10012345u, 0x1000, RESERVE) == 0x10010000u && !e.mem.mapped(0x10010000u), "reserve-only must return the 64 KiB base and map nothing");
    EXPECT(e.va(0x10052000u, 0x1000) == 0x10052000u, "reserve+commit must return the committed page");
    EXPECT(e.mem.mapped(0x10052000u) && !e.mem.mapped(0x10050000u) && !e.mem.mapped(0x10053000u), "only the requested page is committed");
    Env::Info i = e.query(0x10052000u);
    EXPECT(i.allocation_base == 0x10050000u && i.state == STATE_COMMIT, "committed page reports base 0x%x state 0x%x", i.allocation_base, i.state);
    // Overlaps never move the allocation elsewhere.
    EXPECT(e.va(0x10052000u, 0x1000) == 0 && e.last_error() == 487, "reserve over a committed page must fail with 487 (got %u)", e.last_error());
    EXPECT(e.va(0x10010000u, 0x1000, RESERVE) == 0 && e.last_error() == 487, "reserve over a reservation must fail with 487 (got %u)", e.last_error());
    EXPECT(e.va(0x10040000u, 0x20000) == 0 && e.last_error() == 487, "reserve running into a reservation must fail with 487 (got %u)", e.last_error());
    EXPECT(e.va(0x10011000u, 0x1000) == 0 && e.last_error() == 487, "reserve inside another reservation's 64 KiB span must fail with 487");
    e.mem.map(0x70000000u, PAGE, PROT_R | PROT_W);
    EXPECT(e.va(0x70000000u, 0x1000) == 0 && e.last_error() == 487 && e.mem.mapped(0x70000000u), "reserve over a mapped page must fail with 487 (got %u)", e.last_error());
    EXPECT(e.va(0x1000u, 0x1000) == 0 && e.last_error() == 487, "reserve in the null region must fail with 487");
    // Unsupported types are ERROR_INVALID_PARAMETER, never a silent NULL-style allocation.
    EXPECT(e.va(0, 0x1000, 0) == 0 && e.last_error() == 87, "type 0 must fail with 87 (got %u)", e.last_error());
    EXPECT(e.va(0x10100000u, 0x1000, 0) == 0 && e.last_error() == 87 && !e.mem.mapped(0x10100000u), "type 0 at an address must fail with 87");
    EXPECT(e.va(0, 0x1000, RESERVE | 0x400000u) == 0 && e.last_error() == 87, "an unsupported type bit must fail with 87 (got %u)", e.last_error());
    EXPECT(e.va(0, 0x1000, RESET) == 0 && e.last_error() == 87, "MEM_RESET without an address must fail with 87");
}

// MEM_COMMIT needs a reservation; already-mapped interpreter pages may still be re-protected.
static void test_commit_needs_reservation() {
    Env e; if (!e.alloc) return;
    EXPECT(e.va(0x71000000u, 0x1000, COMMIT) == 0 && e.last_error() == 487 && !e.mem.mapped(0x71000000u), "commit at a free address must fail with 487 (got %u)", e.last_error());
    e.mem.map(0x72000000u, PAGE, PROT_R);
    EXPECT(e.va(0x72000000u, 0x1000, COMMIT, RW) == 0x72000000u && e.mem.protect_of(0x72000000u) == (PROT_R | PROT_W), "commit over an already mapped page did not re-protect it");
    uint32_t r = e.va(0, 2 * PAGE, RESERVE);
    EXPECT(e.va(r + PAGE, 2 * PAGE, COMMIT) == 0 && e.last_error() == 487 && !e.mem.mapped(r + PAGE), "commit running past the reservation must fail with 487");
    EXPECT(e.va(r + PAGE, PAGE, COMMIT, RW) == r + PAGE && e.mem.mapped(r + PAGE) && !e.mem.mapped(r), "commit inside a reservation failed or mapped the wrong page");
    EXPECT(e.va(r, PAGE, RESET) == 0 && e.last_error() == 487, "MEM_RESET of an uncommitted page must fail with 487");
    EXPECT(e.va(r + PAGE, PAGE, RESET) == r + PAGE, "MEM_RESET of a committed page failed");
}

// A reserve-only range maps nothing; VirtualQuery tells reserved, committed and decommitted pages apart.
static void test_reserve_only_and_query() {
    Env e; if (!e.alloc) return;
    uint32_t r = e.va(0, 4 * PAGE, RESERVE);
    EXPECT(r >= 0x60000000u && !e.mem.mapped(r) && !e.mem.mapped(r + 3 * PAGE), "reserve-only allocation mapped pages");
    EXPECT(e.faults(r), "reading reserved memory must fail");
    Env::Info i = e.query(r + PAGE);
    EXPECT(i.base == r + PAGE && i.allocation_base == r && i.state == STATE_RESERVE && i.protect == 0 && i.size == 3 * PAGE,
           "reserved page: base 0x%x alloc 0x%x state 0x%x protect 0x%x size 0x%x", i.base, i.allocation_base, i.state, i.protect, i.size);
    EXPECT(e.va(r + PAGE, PAGE, COMMIT, RW) == r + PAGE && e.mem.mapped(r + PAGE), "committing one reserved page failed");
    i = e.query(r);
    EXPECT(i.allocation_base == r && i.state == STATE_RESERVE && i.size == PAGE, "page before the commit: alloc 0x%x state 0x%x size 0x%x", i.allocation_base, i.state, i.size);
    i = e.query(r + PAGE);
    EXPECT(i.allocation_base == r && i.state == STATE_COMMIT && i.protect == RW && i.size == PAGE, "committed page: alloc 0x%x state 0x%x protect 0x%x size 0x%x", i.allocation_base, i.state, i.protect, i.size);
    i = e.query(r + 2 * PAGE);
    EXPECT(i.allocation_base == r && i.state == STATE_RESERVE && i.size == 2 * PAGE, "pages after the commit: alloc 0x%x state 0x%x size 0x%x", i.allocation_base, i.state, i.size);
    // Decommit hands the page back to MEM_RESERVE and the reserved runs join again.
    EXPECT(e.vf(r + PAGE, PAGE, DECOMMIT) == 1, "decommit failed");
    i = e.query(r + PAGE);
    EXPECT(i.allocation_base == r && i.state == STATE_RESERVE && i.protect == 0 && i.size == 3 * PAGE, "decommitted page: alloc 0x%x state 0x%x protect 0x%x size 0x%x", i.allocation_base, i.state, i.protect, i.size);
    i = e.query(r);
    EXPECT(i.state == STATE_RESERVE && i.size == 4 * PAGE, "reserved run did not rejoin (size 0x%x)", i.size);
    // Pages with different protections are separate regions.
    EXPECT(e.va(r, 2 * PAGE, COMMIT, RW) == r && e.va(r + 2 * PAGE, PAGE, COMMIT, 0x02) == r + 2 * PAGE, "commit with two protections failed");
    EXPECT(e.query(r).size == 2 * PAGE && e.query(r + 2 * PAGE).size == PAGE && e.query(r + 3 * PAGE).size == PAGE, "regions do not follow protection changes");
    // Outside any reservation: free memory stays MEM_FREE with its own allocation base.
    i = e.query(0x50000000u);
    EXPECT(i.state == 0x10000u && i.allocation_base == 0x50000000u, "free page reports state 0x%x", i.state);
    EXPECT(e.vf(r, 0, RELEASE) == 1 && e.query(r).state == 0x10000u, "released range must read as MEM_FREE");
}

int main() {
    test_granularity();
    test_release_and_rereserve();
    test_decommit_subrange();
    test_four_gib_edges();
    test_low_reserve_does_not_drag_hint();
    test_explicit_reserve();
    test_commit_needs_reservation();
    test_reserve_only_and_query();
    if (failures) { printf("X86-VIRTUAL-ALLOC FAIL: %d check(s)\n", failures); return 1; }
    printf("X86-VIRTUAL-ALLOC PASS: 64 KiB granularity, release unmaps and invalidates, re-reserve, sub-range decommit, 4 GiB edges, low-reserve hint, explicit reserve, reserve-only query\n");
    return 0;
}
