// SPDX-License-Identifier: GPL-3.0-or-later
// Offline checks for the wave 13 CPU and CRT items (issue #571):
//   (1) MOV r/m16, Sreg (0x8C) and MOV Sreg, r/m16 (0x8E) in the interpreter;
//   (2) a basic block whose translation outgrows one page is split in two instead of falling back to the interpreter;
//   (3) msvcrt.dll mbstowcs and _stricoll.
// Runs in-memory i686 code, so it needs no cross compiler. Built with ASan and UBSan by the .sh wrapper.
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <string>
#include <vector>
#include "../host/x86/x86_play.h"

using namespace x86;

static int failures = 0;
#define EXPECT(c, ...) do { if (!(c)) { ++failures; std::printf("FAIL %s:%d: ", __FILE__, __LINE__); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)

constexpr uint32_t CODE = 0x10000, DATA = 0x20000, PAGE_END = DATA + 0xFFE;  // PAGE_END: the last two bytes of the data page

struct Machine {
    Memory mem; ThunkTable th; Cpu cpu{mem, th};
    Machine() {
        mem.map(CODE, 0x1000, PROT_R | PROT_W);
        mem.map(DATA, 0x1000, PROT_R | PROT_W);
        cpu.dbt_enabled = false;
    }
    void load(const std::vector<uint8_t>& code) {
        mem.protect(CODE, 0x1000, PROT_R | PROT_W);
        mem.write_bytes(CODE, code.data(), uint32_t(code.size()));
        mem.protect(CODE, 0x1000, PROT_R | PROT_X);
        cpu.eip = CODE; cpu.executed = 0; cpu.eflags = 2;
    }
    // Runs `code` to its end; true when it raised an unsupported-instruction fault.
    bool run(const std::vector<uint8_t>& code) {
        load(code);
        try { cpu.run(CODE + uint32_t(code.size())); } catch (const Fault& f) { return f.kind == FaultKind::Unsupported; }
        return false;
    }
};

static std::vector<uint8_t> addr_bytes(std::vector<uint8_t> head, uint32_t addr) {
    for (int i = 0; i < 4; ++i) head.push_back(uint8_t(addr >> (8 * i)));
    return head;
}

// ---- (1) segment register moves ----

static void test_segment_moves() {
    const uint16_t defaults[6] = {0x23, 0x1b, 0x23, 0x23, 0x3b, 0x00};  // ES, CS, SS, DS, FS, GS
    {
        Machine m;
        for (unsigned s = 0; s < 6; ++s) EXPECT(m.cpu.seg_reg[s] == defaults[s], "default seg_reg[%u] is %#x", s, m.cpu.seg_reg[s]);
    }
    // MOV m16, Sreg with and without the operand-size prefix: always exactly two bytes.
    for (unsigned s = 0; s < 6; ++s) {
        for (bool p66 : {false, true}) {
            Machine m;
            std::vector<uint8_t> code;
            if (p66) code.push_back(0x66);
            code.push_back(0x8C);
            code = addr_bytes(code, DATA + 0x100);
            code.insert(code.begin() + (p66 ? 2 : 1), uint8_t(0x05 | (s << 3)));
            m.mem.w32(DATA + 0x100, 0xAAAAAAAAu); m.mem.w32(DATA + 0x104, 0xBBBBBBBBu);
            EXPECT(!m.run(code), "8c /%u mem%s faulted", s, p66 ? " 66" : "");
            EXPECT(m.mem.r(DATA + 0x100, 2) == defaults[s], "8c /%u mem%s stored %#x", s, p66 ? " 66" : "", m.mem.r(DATA + 0x100, 2));
            EXPECT(m.mem.r(DATA + 0x102, 2) == 0xAAAAu && m.mem.r32(DATA + 0x104) == 0xBBBBBBBBu, "8c /%u mem%s wrote past two bytes", s, p66 ? " 66" : "");
        }
    }
    {   // the last two bytes of a mapped page: a four-byte write would fault
        Machine m;
        EXPECT(!m.run(addr_bytes({0x8C, 0x1D}, PAGE_END)), "8c /3 at the page end faulted");  // MOV [PAGE_END], DS
        EXPECT(m.mem.r(PAGE_END, 2) == 0x23u, "8c at the page end stored %#x", m.mem.r(PAGE_END, 2));
    }
    {   // MOV r16, Sreg keeps the upper half; MOV r32, Sreg zero extends
        Machine m;
        m.cpu.reg[EBX] = 0xDEADBEEFu;
        EXPECT(!m.run({0x66, 0x8C, 0xCB}), "66 8c cb faulted");  // MOV BX, CS
        EXPECT(m.cpu.reg[EBX] == 0xDEAD001Bu, "MOV BX, CS left EBX=%#x", m.cpu.reg[EBX]);
        m.cpu.reg[EBX] = 0xDEADBEEFu;
        EXPECT(!m.run({0x8C, 0xCB}), "8c cb faulted");  // MOV EBX, CS
        EXPECT(m.cpu.reg[EBX] == 0x0000001Bu, "MOV EBX, CS left EBX=%#x", m.cpu.reg[EBX]);
        m.cpu.reg[ECX] = 0xFFFFFFFFu;
        EXPECT(!m.run({0x8C, 0xE1}), "8c e1 faulted");  // MOV ECX, FS
        EXPECT(m.cpu.reg[ECX] == 0x3Bu, "MOV ECX, FS left ECX=%#x", m.cpu.reg[ECX]);
    }
    {   // /6 and /7 are not segment registers
        Machine m;
        EXPECT(m.run({0x8C, 0xF3}), "8c /6 did not fault as unsupported");
        EXPECT(m.run({0x8C, 0xFB}), "8c /7 did not fault as unsupported");
        EXPECT(m.run(addr_bytes({0x8C, 0x35}, DATA)), "8c /6 mem did not fault as unsupported");
    }
    // MOV Sreg, r16 (the high half of the register is ignored, with or without 0x66)
    {
        const unsigned loadable[5] = {0, 2, 3, 4, 5};
        for (unsigned s : loadable) {
            for (bool p66 : {false, true}) {
                Machine m;
                m.cpu.fs_base = 0x1234; m.cpu.gs_base = 0x5678;
                m.cpu.reg[EAX] = 0x12345678u;
                std::vector<uint8_t> code;
                if (p66) code.push_back(0x66);
                code.push_back(0x8E); code.push_back(uint8_t(0xC0 | (s << 3)));  // MOV Sreg, AX
                EXPECT(!m.run(code), "8e /%u reg%s faulted", s, p66 ? " 66" : "");
                EXPECT(m.cpu.seg_reg[s] == 0x5678u, "8e /%u reg%s loaded %#x", s, p66 ? " 66" : "", m.cpu.seg_reg[s]);
                for (unsigned o = 0; o < 6; ++o) if (o != s) EXPECT(m.cpu.seg_reg[o] == defaults[o], "8e /%u changed seg_reg[%u]", s, o);
                EXPECT(m.cpu.fs_base == 0x1234u && m.cpu.gs_base == 0x5678u, "8e /%u moved a segment base", s);
            }
        }
    }
    // MOV Sreg, m16 reads only two bytes, so the last two bytes of a page are enough
    {
        Machine m;
        m.mem.write_bytes(PAGE_END, reinterpret_cast<const uint8_t*>("\x34\x12"), 2);
        EXPECT(!m.run(addr_bytes({0x8E, 0x1D}, PAGE_END)), "8e /3 at the page end faulted");  // MOV DS, [PAGE_END]
        EXPECT(m.cpu.seg_reg[3] == 0x1234u, "8e /3 mem loaded %#x", m.cpu.seg_reg[3]);
        EXPECT(!m.run(addr_bytes({0x66, 0x8E, 0x2D}, PAGE_END)), "66 8e /5 at the page end faulted");  // MOV GS, [PAGE_END]
        EXPECT(m.cpu.seg_reg[5] == 0x1234u, "66 8e /5 mem loaded %#x", m.cpu.seg_reg[5]);
    }
    // round trip through memory for every loadable register
    {
        Machine m;
        m.cpu.fs_base = 0x1000; m.cpu.gs_base = 0x2000;
        const unsigned loadable[5] = {0, 2, 3, 4, 5};
        uint16_t value = 0x0100;
        for (unsigned s : loadable) {
            value = uint16_t(value + 0x0111);
            m.mem.w(DATA + 0x200, value, 2);
            EXPECT(!m.run(addr_bytes({0x8E, uint8_t(0x05 | (s << 3))}, DATA + 0x200)), "8e /%u mem faulted", s);
            EXPECT(!m.run(addr_bytes({0x8C, uint8_t(0x05 | (s << 3))}, DATA + 0x300)), "8c /%u mem faulted", s);
            EXPECT(m.mem.r(DATA + 0x300, 2) == value, "round trip /%u gave %#x, wanted %#x", s, m.mem.r(DATA + 0x300, 2), value);
        }
        EXPECT(m.cpu.fs_base == 0x1000u && m.cpu.gs_base == 0x2000u, "round trip moved a segment base");
    }
    // CS cannot be loaded, /6 and /7 do not exist
    {
        Machine m;
        EXPECT(m.run({0x8E, 0xC8}), "8e /1 did not fault as unsupported");  // MOV CS, AX
        EXPECT(m.run({0x8E, 0xF0}), "8e /6 did not fault as unsupported");
        EXPECT(m.run({0x8E, 0xF8}), "8e /7 did not fault as unsupported");
        EXPECT(m.run(addr_bytes({0x8E, 0x0D}, DATA)), "8e /1 mem did not fault as unsupported");
        EXPECT(m.cpu.seg_reg[1] == 0x1bu, "8e /1 changed CS to %#x", m.cpu.seg_reg[1]);
    }
}

// ---- (2) oversized DBT blocks ----

#if defined(__linux__) && defined(__x86_64__)
// 27 two-byte x87 instructions (fld1, then 13 x fld1 + faddp) are about 4.2 KiB of native code, over one page.
// Then comes a store to a fixed address, which lands in the popped tail, and four NOPs that bring the block to 64 bytes.
static std::vector<uint8_t> oversized_block() {
    std::vector<uint8_t> code = {0xD9, 0xE8};
    for (int i = 0; i < 13; ++i) { code.push_back(0xD9); code.push_back(0xE8); code.push_back(0xDE); code.push_back(0xC1); }
    code.push_back(0xDD); code.push_back(0x1D);  // FSTP qword [DATA + 0x40]
    code = addr_bytes(code, DATA + 0x40);
    for (int i = 0; i < 4; ++i) code.push_back(0x90);
    code.push_back(0xF4);
    return code;
}

static void test_oversized_block() {
    const std::vector<uint8_t> code = oversized_block();
    const uint32_t stop = CODE + uint32_t(code.size() - 1);
    EXPECT(code.size() - 1 == 64, "the block is %zu bytes", code.size() - 1);
    Machine translated, interpreted;
    translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
    translated.load(code); interpreted.load(code);
    translated.cpu.run(stop); interpreted.cpu.run(stop);

    EXPECT(translated.cpu.interpreted_blocks == 0, "%llu interpreted blocks", (unsigned long long)translated.cpu.interpreted_blocks);
    EXPECT(translated.cpu.translated_blocks == 2, "%llu translated blocks", (unsigned long long)translated.cpu.translated_blocks);
    for (const auto& entry : translated.cpu.dbt_fallbacks)
        EXPECT(entry.first.find("exceeds one page") == std::string::npos, "fallback '%s' x%llu", entry.first.c_str(), (unsigned long long)entry.second);
    EXPECT(translated.cpu.dbt_unsupported.empty(), "the oversized block was cached as unsupported");

    auto first = translated.cpu.dbt_cache.find(CODE);
    EXPECT(first != translated.cpu.dbt_cache.end(), "no block at the entry");
    if (first == translated.cpu.dbt_cache.end()) return;
    const dbt::RuntimeBlock& a = first->second;
    EXPECT(a.guest_length > 0 && a.guest_length < 64 && !a.interpreter_boundary, "first half is %u bytes, boundary %d", a.guest_length, int(a.interpreter_boundary));
    auto second = translated.cpu.dbt_cache.find(CODE + a.guest_length);
    EXPECT(second != translated.cpu.dbt_cache.end(), "no block at the split point");
    if (second == translated.cpu.dbt_cache.end()) return;
    const dbt::RuntimeBlock& b = second->second;
    EXPECT(a.guest_length + b.guest_length == 64, "halves cover %u + %u bytes", a.guest_length, b.guest_length);
    EXPECT(a.code && a.code->size <= 4096 && b.code, "a half has no executable page");
    // The popped tail held the store: the first half must not claim its page, may_fault, or its generation.
    EXPECT(a.store_pages.empty() && !a.may_fault, "first half kept the store (%zu pages, may_fault %d)", a.store_pages.size(), int(a.may_fault));
    for (const auto& gen : a.memory_generations) EXPECT(gen.first != (DATA >> 12), "first half kept the data page generation");
    EXPECT(b.store_pages.size() == 1 && b.store_pages[0] == (DATA >> 12) && b.may_fault, "second half lost the store (%zu pages, may_fault %d)", b.store_pages.size(), int(b.may_fault));
    bool noted = false;
    for (const auto& gen : b.memory_generations) noted = noted || gen.first == (DATA >> 12);
    EXPECT(noted, "second half has no data page generation");

    // Bit-identical to the interpreter
    EXPECT(translated.mem.r32(DATA + 0x40) == interpreted.mem.r32(DATA + 0x40) && translated.mem.r32(DATA + 0x44) == interpreted.mem.r32(DATA + 0x44),
           "stored value differs from the interpreter");
    EXPECT(translated.mem.r32(DATA + 0x44) == 0x402C0000u && translated.mem.r32(DATA + 0x40) == 0u, "stored %#x:%#x, wanted 14.0", translated.mem.r32(DATA + 0x44), translated.mem.r32(DATA + 0x40));
    EXPECT(std::memcmp(translated.cpu.reg, interpreted.cpu.reg, sizeof translated.cpu.reg) == 0 && translated.cpu.eip == interpreted.cpu.eip && translated.cpu.eip == stop,
           "registers or EIP differ from the interpreter");

    // A second run finds both halves cached and chains the first into the second. The data page is left alone, since
    // a write from here would move its generation and retire the second half.
    translated.cpu.eip = CODE; translated.cpu.eflags = 2;
    translated.cpu.run(stop);
    EXPECT(translated.cpu.translated_blocks == 4 && translated.cpu.interpreted_blocks == 0, "after the second run %llu blocks ran, interpreted %llu",
           (unsigned long long)translated.cpu.translated_blocks, (unsigned long long)translated.cpu.interpreted_blocks);
    EXPECT(translated.cpu.dbt_cache.size() == 2 && a.linked_target == &b, "the first half is not chained to the second");
    EXPECT(translated.cpu.eip == stop && translated.mem.r32(DATA + 0x44) == 0x402C0000u, "second run ended at %#x with %#x stored", translated.cpu.eip, translated.mem.r32(DATA + 0x44));

    // A block that fits stays whole: 20 x87 instructions are one block
    {
        std::vector<uint8_t> small = {0xD9, 0xE8};
        for (int i = 0; i < 9; ++i) { small.push_back(0xD9); small.push_back(0xE8); small.push_back(0xDE); small.push_back(0xC1); }
        small.push_back(0xF4);
        Machine m;
        m.cpu.dbt_enabled = true;
        m.load(small);
        m.cpu.run(CODE + uint32_t(small.size() - 1));
        EXPECT(m.cpu.translated_blocks == 1 && m.cpu.interpreted_blocks == 0, "a small block was split into %llu", (unsigned long long)m.cpu.translated_blocks);
    }
}

// The 27 x87 instructions of oversized_block(), without the store and the padding (54 bytes, net stack depth 1).
static std::vector<uint8_t> x87_head() {
    std::vector<uint8_t> code = {0xD9, 0xE8};
    for (int i = 0; i < 13; ++i) { code.push_back(0xD9); code.push_back(0xE8); code.push_back(0xDE); code.push_back(0xC1); }
    return code;
}

// An oversized block that the decoder ends at an interpreter-only instruction (MOV EBX, FS): the size split must
// clear the boundary flag of the first half, so it chains to the second half, which keeps the flag.
static void test_oversized_block_before_fallback() {
    std::vector<uint8_t> code = x87_head();
    code.push_back(0xDD); code.push_back(0x1D);  // FSTP qword [DATA + 0x40]
    code = addr_bytes(code, DATA + 0x40);
    code.push_back(0x8C); code.push_back(0xE3);  // MOV EBX, FS
    code.push_back(0xF4);
    const uint32_t stop = CODE + uint32_t(code.size() - 1);
    Machine translated, interpreted;
    translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
    translated.load(code); interpreted.load(code);
    translated.cpu.run(stop); interpreted.cpu.run(stop);

    EXPECT(translated.cpu.interpreted_blocks == 1 && translated.cpu.translated_blocks == 2, "%llu interpreted, %llu translated blocks",
           (unsigned long long)translated.cpu.interpreted_blocks, (unsigned long long)translated.cpu.translated_blocks);
    for (const auto& entry : translated.cpu.dbt_fallbacks)
        EXPECT(entry.first.find("exceeds one page") == std::string::npos, "fallback '%s' x%llu", entry.first.c_str(), (unsigned long long)entry.second);
    EXPECT(translated.cpu.dbt_unsupported.count(stop - 2) == 1 && translated.cpu.dbt_unsupported.size() == 1, "MOV EBX, FS was not the one fallback");
    auto first = translated.cpu.dbt_cache.find(CODE);
    EXPECT(first != translated.cpu.dbt_cache.end(), "no block at the entry");
    if (first == translated.cpu.dbt_cache.end()) return;
    const dbt::RuntimeBlock& a = first->second;
    auto second = translated.cpu.dbt_cache.find(CODE + a.guest_length);
    EXPECT(second != translated.cpu.dbt_cache.end(), "no block at the split point");
    if (second == translated.cpu.dbt_cache.end()) return;
    const dbt::RuntimeBlock& b = second->second;
    EXPECT(!a.interpreter_boundary, "the first half still stops before the interpreter");
    EXPECT(b.interpreter_boundary && CODE + a.guest_length + b.guest_length == stop - 2, "second half: boundary %d, %u + %u bytes", int(b.interpreter_boundary), a.guest_length, b.guest_length);
    EXPECT(translated.cpu.reg[EBX] == 0x3Bu && std::memcmp(translated.cpu.reg, interpreted.cpu.reg, sizeof translated.cpu.reg) == 0 && translated.cpu.eip == stop,
           "registers or EIP differ from the interpreter (EBX=%#x)", translated.cpu.reg[EBX]);
    EXPECT(translated.mem.r32(DATA + 0x44) == 0x402C0000u && translated.mem.r32(DATA + 0x40) == interpreted.mem.r32(DATA + 0x40) && translated.mem.r32(DATA + 0x44) == interpreted.mem.r32(DATA + 0x44),
           "stored %#x, wanted 14.0", translated.mem.r32(DATA + 0x44));

    translated.cpu.eip = CODE; translated.cpu.eflags = 2; translated.cpu.reg[EBX] = 0;
    translated.cpu.run(stop);
    EXPECT(translated.cpu.dbt_cache.size() == 2 && a.linked_target == &b, "the first half is not chained to the second");
    EXPECT(translated.cpu.translated_blocks == 4 && translated.cpu.interpreted_blocks == 2 && translated.cpu.reg[EBX] == 0x3Bu && translated.cpu.eip == stop,
           "second run: %llu translated, %llu interpreted, EBX=%#x", (unsigned long long)translated.cpu.translated_blocks, (unsigned long long)translated.cpu.interpreted_blocks, translated.cpu.reg[EBX]);
}

// A store in the popped tail that lands on the block's own page must not reject the shrunk prefix: only the half
// that holds the store falls back.
static void test_oversized_block_tail_store_on_code_page() {
    std::vector<uint8_t> code = x87_head();
    code.push_back(0xDD); code.push_back(0x1D);  // FSTP qword [CODE + 0x800]
    code = addr_bytes(code, CODE + 0x800);
    for (int i = 0; i < 4; ++i) code.push_back(0x90);
    code.push_back(0xF4);
    const uint32_t stop = CODE + uint32_t(code.size() - 1);
    Machine translated, interpreted;
    translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
    translated.load(code); interpreted.load(code);
    translated.mem.protect(CODE, 0x1000, PROT_R | PROT_W | PROT_X); interpreted.mem.protect(CODE, 0x1000, PROT_R | PROT_W | PROT_X);
    translated.cpu.run(stop); interpreted.cpu.run(stop);

    auto prefix = translated.cpu.dbt_cache.find(CODE);
    EXPECT(prefix != translated.cpu.dbt_cache.end() && prefix->second.guest_length > 0 && prefix->second.guest_length < 60 && prefix->second.store_pages.empty(),
           "the prefix was not translated as its own block");
    for (const auto& entry : translated.cpu.dbt_fallbacks)
        EXPECT(entry.first.find("exceeds one page") == std::string::npos, "fallback '%s' x%llu", entry.first.c_str(), (unsigned long long)entry.second);
    EXPECT(translated.cpu.eip == stop && translated.cpu.eip == interpreted.cpu.eip, "ended at %#x", translated.cpu.eip);
    EXPECT(translated.mem.r32(CODE + 0x804) == 0x402C0000u && translated.mem.r32(CODE + 0x800) == interpreted.mem.r32(CODE + 0x800) && translated.mem.r32(CODE + 0x804) == interpreted.mem.r32(CODE + 0x804),
           "stored %#x, wanted 14.0", translated.mem.r32(CODE + 0x804));
}
#endif

// ---- (3) mbstowcs and _stricoll ----

struct Rig {
    Memory mem; ThunkTable th; Host host; Registry reg; Guest g{mem, host, reg}; Cpu cpu{mem, th};
    Rig() {
        mem.map(0x1000, 0x30000, PROT_R | PROT_W);
        mem.map(0x50000, 0x1000, PROT_R);  // readable, not writable
        th.base = 0x7FFE0000; map_thunk_page(mem, th);
        cpu.dbt_enabled = false;
        g.cur_teb = 0x1000;
        host.tick_count = [] { return uint64_t(0); };
        g.register_all();
        cpu.reg[ESP] = 0x2f000; cpu.fs_base = 0x1000;
    }
    uint32_t call(const char* name, std::initializer_list<uint32_t> args) {
        unsigned i = 0;
        for (uint32_t v : args) mem.w32(cpu.reg[ESP] + 4 + 4 * i++, v);
        mem.w32(g.errno_ptr, 0);
        return reg.map.at({"msvcrt.dll", Registry::key_sym(name)}).fn(cpu);
    }
    uint32_t err() { return mem.r32(g.errno_ptr); }
    void put(uint32_t at, const char* text) { mem.write_bytes(at, reinterpret_cast<const uint8_t*>(text), uint32_t(std::strlen(text) + 1)); }
    void fill_units(uint32_t at, unsigned count) { for (unsigned i = 0; i < count; ++i) mem.w(at + 2 * i, 0xEEEEu, 2); }
    uint32_t unit(uint32_t at, unsigned i) { return mem.r(at + 2 * i, 2); }
};

static void test_mbstowcs() {
    constexpr uint32_t src = 0x4000, dst = 0x4100;
    Rig r;
    EXPECT(r.g.errno_ptr != 0, "no errno cell");
    r.put(src, "abc");
    // NULL destination: the length, whatever the count says
    EXPECT(r.call("mbstowcs", {0, src, 0}) == 3u && r.err() == 0u, "length query is %u", r.call("mbstowcs", {0, src, 0}));
    EXPECT(r.call("mbstowcs", {0, src, 1}) == 3u, "length query ignores the count");
    // exact fit: no terminator
    r.fill_units(dst, 6);
    EXPECT(r.call("mbstowcs", {dst, src, 3}) == 3u, "exact fit result");
    EXPECT(r.unit(dst, 0) == 'a' && r.unit(dst, 1) == 'b' && r.unit(dst, 2) == 'c' && r.unit(dst, 3) == 0xEEEEu, "exact fit wrote a terminator or missed a unit");
    // room for the terminator
    r.fill_units(dst, 6);
    EXPECT(r.call("mbstowcs", {dst, src, 4}) == 3u, "room for NUL result");
    EXPECT(r.unit(dst, 2) == 'c' && r.unit(dst, 3) == 0u && r.unit(dst, 4) == 0xEEEEu, "terminator missing or misplaced");
    r.fill_units(dst, 6);
    EXPECT(r.call("mbstowcs", {dst, src, 100}) == 3u && r.unit(dst, 3) == 0u && r.unit(dst, 4) == 0xEEEEu, "large count");
    // shorter than the string: truncated, no terminator
    r.fill_units(dst, 6);
    EXPECT(r.call("mbstowcs", {dst, src, 2}) == 2u && r.unit(dst, 1) == 'b' && r.unit(dst, 2) == 0xEEEEu, "short count");
    // zero count writes nothing
    r.fill_units(dst, 6);
    EXPECT(r.call("mbstowcs", {dst, src, 0}) == 0u && r.unit(dst, 0) == 0xEEEEu && r.err() == 0u, "zero count wrote");
    // empty string
    r.put(src, "");
    r.fill_units(dst, 6);
    EXPECT(r.call("mbstowcs", {dst, src, 4}) == 0u && r.unit(dst, 0) == 0u && r.unit(dst, 1) == 0xEEEEu, "empty string");
    EXPECT(r.call("mbstowcs", {0, src, 4}) == 0u, "empty string length");
    // bytes above 0x7F widen without sign extension
    r.put(src, "\xE9z");
    r.fill_units(dst, 6);
    EXPECT(r.call("mbstowcs", {dst, src, 4}) == 2u && r.unit(dst, 0) == 0x00E9u && r.unit(dst, 1) == 'z', "high byte unit is %#x", r.unit(dst, 0));
    // errors
    EXPECT(r.call("mbstowcs", {dst, 0, 4}) == 0xFFFFFFFFu && r.err() == 22u, "NULL source: errno %u", r.err());
    EXPECT(r.call("mbstowcs", {0, 0, 4}) == 0xFFFFFFFFu && r.err() == 22u, "NULL source and destination: errno %u", r.err());
    r.put(src, "abc");
    EXPECT(r.call("mbstowcs", {0x50000, src, 4}) == 0xFFFFFFFFu && r.err() == 22u, "read-only destination: errno %u", r.err());
    EXPECT(r.call("mbstowcs", {dst, 0x200000u, 4}) == 0xFFFFFFFFu && r.err() == 22u, "unmapped source: errno %u", r.err());
}

static void test_stricoll() {
    constexpr uint32_t a = 0x4000, b = 0x4100;
    Rig r;
    auto cmp = [&](const char* x, const char* y) { r.put(a, x); r.put(b, y); return int32_t(r.call("_stricoll", {a, b})); };
    EXPECT(cmp("Hello", "hELLO") == 0 && r.err() == 0u, "equal text of differing case");
    EXPECT(cmp("", "") == 0, "two empty strings");
    EXPECT(cmp("abc", "abd") < 0, "abc against abd");
    EXPECT(cmp("ABC", "abd") < 0, "ABC against abd");
    EXPECT(cmp("b", "A") > 0, "b against A");
    EXPECT(cmp("abc", "abcd") < 0, "prefix is smaller");
    EXPECT(cmp("abcd", "ABC") > 0, "longer string is larger");
    EXPECT(cmp("\xE9", "\x41") > 0, "high bytes compare as unsigned");
    EXPECT(r.call("_stricoll", {0, b}) == 0x7FFFFFFFu && r.err() == 22u, "NULL first argument: errno %u", r.err());
    EXPECT(r.call("_stricoll", {a, 0}) == 0x7FFFFFFFu && r.err() == 22u, "NULL second argument: errno %u", r.err());
    EXPECT(r.call("_stricoll", {0, 0}) == 0x7FFFFFFFu, "two NULL arguments");
    EXPECT(r.call("_stricoll", {0x200000u, b}) == 0x7FFFFFFFu && r.err() == 22u, "unmapped argument: errno %u", r.err());
}

int main() {
    test_segment_moves();
#if defined(__linux__) && defined(__x86_64__)
    test_oversized_block();
    test_oversized_block_before_fallback();
    test_oversized_block_tail_store_on_code_page();
#endif
    test_mbstowcs();
    test_stricoll();
    if (failures) { std::printf("x86-wave13-cpu-crt: %d failure(s)\n", failures); return 1; }
    std::printf("x86-wave13-cpu-crt: all checks passed\n");
    return 0;
}
