// SPDX-License-Identifier: GPL-3.0-or-later
// Offline checks for the wave 14 interpreter items (issue #578):
//   (1) 16-bit ModR/M addressing under the 0x67 prefix: the register pairs, [disp16], disp8 and disp16 forms, the 16-bit wrap of the
//       offset before the segment base is added, and the forms that must stay with the interpreter;
//   (2) the x87 environment and state instructions FNSTENV (D9 /6), FLDENV (D9 /4), FNSAVE (DD /6) and FRSTOR (DD /4): the 28 and
//       108 byte layouts, the special register values, the masking and re-initialisation, and that a fault leaves memory and the
//       FPU untouched.
// Runs in-memory i686 code, so it needs no cross compiler. Built with ASan and UBSan by the .sh wrapper.
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <random>
#include <string>
#include <vector>
#include "../host/x86/x86_win32.h"

using namespace x86;
using Bytes = std::vector<uint8_t>;

static int checks = 0, failures = 0;
#define EXPECT(c, ...) do { ++checks; if (!(c)) { ++failures; std::printf("FAIL %s:%d: ", __FILE__, __LINE__); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)

constexpr uint32_t CODE = 0x10000, SEG = 0x20000, SEG_SIZE = 0x11000, LOW = 0x1000, STACK = 0x40000, ENV = 0x50000, PAGE = 0x1000;

static Bytes cat(std::initializer_list<Bytes> parts) {
    Bytes out;
    for (const Bytes& p : parts) out.insert(out.end(), p.begin(), p.end());
    return out;
}
static Bytes le32(uint32_t v) { return {uint8_t(v), uint8_t(v >> 8), uint8_t(v >> 16), uint8_t(v >> 24)}; }
static uint8_t pattern(uint32_t off) { return uint8_t(((off + 1) * 2654435761u) >> 24); }

struct Outcome { bool faulted = false; FaultKind kind = FaultKind::AccessViolation; uint32_t addr = 0, eip = 0; bool write = false; };

struct Machine {
    Memory mem; ThunkTable thunks; Cpu cpu{mem, thunks};
    explicit Machine(bool dbt = false) {
        cpu.dbt_enabled = dbt;
        mem.map(CODE, PAGE, PROT_R | PROT_W); mem.map(LOW, PAGE, PROT_R | PROT_W); mem.map(STACK, PAGE, PROT_R | PROT_W);
        mem.map(SEG, SEG_SIZE, PROT_R | PROT_W); mem.map(ENV, 2 * PAGE, PROT_R | PROT_W);
        for (uint32_t i = 0; i != SEG_SIZE; ++i) mem.w8(SEG + i, pattern(i));
        for (uint32_t i = 0; i != PAGE; ++i) mem.w8(LOW + i, pattern(0x30000 + i));
    }
    // Runs `code` to its end; reports the fault it raised, if any.
    Outcome run(const Bytes& code) {
        mem.protect(CODE, PAGE, PROT_R | PROT_W); mem.write_bytes(CODE, code.data(), uint32_t(code.size())); mem.protect(CODE, PAGE, PROT_R | PROT_X);
        cpu.eip = CODE; cpu.executed = 0; cpu.exited = false; cpu.depth = 0;
        try { cpu.run(CODE + uint32_t(code.size())); } catch (const Fault& f) { Outcome o; o.faulted = true; o.kind = f.kind; o.addr = f.addr; o.write = f.write; o.eip = f.eip; return o; }
        return {};
    }
};

// ---- (1) 16-bit ModR/M ----

// The effective address the 16-bit forms name, computed with plain 16-bit arithmetic.
static uint32_t ea16_ref(unsigned mod, unsigned rm, const uint32_t r[8], uint32_t disp) {
    if (mod == 0 && rm == 6) return disp & 0xFFFFu;
    const uint16_t bx = uint16_t(r[EBX]), bp = uint16_t(r[EBP]), si = uint16_t(r[ESI]), di = uint16_t(r[EDI]);
    uint16_t off;
    switch (rm) {
    case 0: off = uint16_t(bx + si); break; case 1: off = uint16_t(bx + di); break;
    case 2: off = uint16_t(bp + si); break; case 3: off = uint16_t(bp + di); break;
    case 4: off = si; break; case 5: off = di; break; case 6: off = bp; break; default: off = bx; break;
    }
    if (mod == 1) off = uint16_t(off + uint16_t(int16_t(int8_t(disp))));
    else if (mod == 2) off = uint16_t(off + uint16_t(disp));
    return off;
}
static Bytes modrm16(unsigned mod, unsigned reg, unsigned rm, uint32_t disp) {
    Bytes b = {uint8_t(mod << 6 | reg << 3 | rm)};
    if ((mod == 0 && rm == 6) || mod == 2) { b.push_back(uint8_t(disp)); b.push_back(uint8_t(disp >> 8)); }
    else if (mod == 1) b.push_back(uint8_t(disp));
    return b;
}
static uint32_t edge16(std::mt19937& rng) {
    static const uint32_t low[] = {0, 1, 0x7FFF, 0x8000, 0xFFFF, 0xFFF0, 0xFFFE, 0x0100};
    return (uint32_t(rng()) & 0xFFFF0000u) | ((rng() & 1) ? low[rng() % 8] : (uint32_t(rng()) & 0xFFFFu));
}
static void random_regs(Machine& m, std::mt19937& rng) {
    for (unsigned i = 0; i != 8; ++i) m.cpu.reg[i] = edge16(rng);
    m.cpu.reg[ESP] = STACK + 0x800;
}
static const char* name_of(unsigned mod, unsigned rm) { static char b[16]; std::snprintf(b, sizeof b, "mod %u rm %u", mod, rm); return b; }

// Every addressing form with FS: and a 16-bit wrap: MOV EAX, [..], MOV [..], EAX, ADD [..], EAX, ADD EAX, [..] and PUSH [..].
static void test_addressing_forms() {
    Machine m; std::mt19937 rng(0x3637u);
    for (unsigned mod = 0; mod != 3; ++mod) {
        for (unsigned rm = 0; rm != 8; ++rm) {
            for (unsigned n = 0; n != 40; ++n) {
                random_regs(m, rng);
                m.cpu.fs_base = SEG;
                const uint32_t disp = uint32_t(rng()) & 0xFFFFu;
                const uint32_t ea = ea16_ref(mod, rm, m.cpu.reg, disp);
                const uint32_t want = m.mem.r32(SEG + ea);
                const Bytes tail = modrm16(mod, 0, rm, disp);
                { m.cpu.reg[EAX] = 0; Outcome o = m.run(cat({{0x64, 0x67, 0x8B}, tail}));  // mov eax, fs:[..]
                  EXPECT(!o.faulted && m.cpu.reg[EAX] == want && m.cpu.eip == CODE + 3 + tail.size(), "%s: mov load got %08x want %08x ea %04x", name_of(mod, rm), m.cpu.reg[EAX], want, ea); }
                { const uint32_t v = uint32_t(rng()); m.cpu.reg[EAX] = v;
                  uint32_t keep[8]; std::memcpy(keep, m.cpu.reg, sizeof keep);
                  Outcome o = m.run(cat({{0x64, 0x67, 0x89}, tail}));  // mov fs:[..], eax
                  EXPECT(!o.faulted && m.mem.r32(SEG + ea) == v, "%s: mov store wrote %08x want %08x at %04x", name_of(mod, rm), m.mem.r32(SEG + ea), v, ea);
                  EXPECT(std::memcmp(keep, m.cpu.reg, sizeof keep) == 0, "%s: mov store changed a register", name_of(mod, rm));
                  for (uint32_t k = 0; k != 4; ++k) m.mem.w8(SEG + ea + k, pattern(ea + k)); }
                { const uint32_t v = uint32_t(rng()), old = m.mem.r32(SEG + ea); m.cpu.reg[EAX] = v;
                  Outcome o = m.run(cat({{0x64, 0x67, 0x01}, tail}));  // add fs:[..], eax
                  EXPECT(!o.faulted && m.mem.r32(SEG + ea) == old + v, "%s: add store got %08x want %08x", name_of(mod, rm), m.mem.r32(SEG + ea), old + v);
                  EXPECT(((m.cpu.eflags & CF) != 0) == (uint64_t(old) + v > 0xFFFFFFFFull), "%s: add carry", name_of(mod, rm));
                  for (uint32_t k = 0; k != 4; ++k) m.mem.w8(SEG + ea + k, pattern(ea + k)); }
                { const uint32_t v = uint32_t(rng()); m.cpu.reg[EAX] = v;
                  Outcome o = m.run(cat({{0x64, 0x67, 0x03}, tail}));  // add eax, fs:[..]
                  EXPECT(!o.faulted && m.cpu.reg[EAX] == v + want, "%s: add load got %08x want %08x", name_of(mod, rm), m.cpu.reg[EAX], v + want); }
                { const uint32_t esp = m.cpu.reg[ESP];
                  Outcome o = m.run(cat({{0x64, 0x67, 0xFF}, modrm16(mod, 6, rm, disp)}));  // push dword fs:[..]
                  EXPECT(!o.faulted && m.cpu.reg[ESP] == esp - 4 && m.mem.r32(esp - 4) == want, "%s: push got %08x want %08x", name_of(mod, rm), m.mem.r32(m.cpu.reg[ESP]), want); }
                { const uint32_t esp = m.cpu.reg[ESP]; m.mem.w32(esp, 0x5A5A1234u);
                  Outcome o = m.run(cat({{0x64, 0x67, 0x8F}, modrm16(mod, 0, rm, disp)}));  // pop dword fs:[..]
                  EXPECT(!o.faulted && m.cpu.reg[ESP] == esp + 4 && m.mem.r32(SEG + ea) == 0x5A5A1234u, "%s: pop stored %08x at %04x", name_of(mod, rm), m.mem.r32(SEG + ea), ea);
                  for (uint32_t k = 0; k != 4; ++k) m.mem.w8(SEG + ea + k, pattern(ea + k)); }
            }
        }
    }
}

// pop dword ptr fs:[0] as an SEH prologue encodes it, and the wrap of the offset itself.
static void test_seh_pop_and_wrap() {
    Machine m;
    m.cpu.fs_base = SEG; m.cpu.reg[ESP] = STACK + 0x100; m.mem.w32(STACK + 0x100, 0xA1B2C3D4u);
    Outcome o = m.run({0x64, 0x67, 0x8F, 0x06, 0x00, 0x00});
    EXPECT(!o.faulted && m.mem.r32(SEG) == 0xA1B2C3D4u && m.cpu.reg[ESP] == STACK + 0x104 && m.cpu.eip == CODE + 6, "64 67 8f 06 00 00: fs:[0]=%08x esp %08x eip %08x", m.mem.r32(SEG), m.cpu.reg[ESP], m.cpu.eip);
    // BX + SI = 0x10003 wraps to 3, not to a store 64 KiB further on
    m.cpu.reg[EBX] = 0xFFFFu; m.cpu.reg[ESI] = 4u; m.cpu.reg[EAX] = 0;
    const uint32_t at3 = m.mem.r32(SEG + 3), far = m.mem.r32(SEG + 0x10003);
    EXPECT(at3 != far, "the pattern must tell offset 3 from offset 0x10003");
    o = m.run({0x64, 0x67, 0x8B, 0x00});  // mov eax, fs:[bx+si]
    EXPECT(!o.faulted && m.cpu.reg[EAX] == at3, "[bx+si] past 0xFFFF read %08x, want the dword at 3 (%08x)", m.cpu.reg[EAX], at3);
    // disp16 pushes the sum past 0xFFFF as well
    m.cpu.reg[EBX] = 0x8001u; m.cpu.reg[EAX] = 0;
    o = m.run({0x64, 0x67, 0x8B, 0x87, 0x00, 0x80});  // mov eax, fs:[bx+0x8000]
    EXPECT(!o.faulted && m.cpu.reg[EAX] == m.mem.r32(SEG + 1), "[bx+disp16] past 0xFFFF read %08x, want the dword at 1", m.cpu.reg[EAX]);
    // a negative disp8 below zero wraps to the top of the 64 KiB
    m.cpu.reg[EBX] = 0x70000u + 2u; m.cpu.reg[EAX] = 0;
    o = m.run({0x64, 0x67, 0x8B, 0x47, 0xFC});  // mov eax, fs:[bx-4]
    EXPECT(!o.faulted && m.cpu.reg[EAX] == m.mem.r32(SEG + 0xFFFE), "[bx-4] below zero read %08x, want the dword at 0xFFFE", m.cpu.reg[EAX]);
    // no segment override: the offset alone, with the upper register bits ignored
    m.cpu.fs_base = 0; m.cpu.reg[EBP] = 0xBEEF0000u + LOW + 4; m.cpu.reg[EDI] = 4; m.cpu.reg[EAX] = 0;
    o = m.run({0x67, 0x8B, 0x03});  // mov eax, [bp+di]
    EXPECT(!o.faulted && m.cpu.reg[EAX] == m.mem.r32(LOW + 8), "[bp+di] without a segment read %08x, want %08x", m.cpu.reg[EAX], m.mem.r32(LOW + 8));
}

// LEA returns the 16-bit offset, zero extended (32-bit operand) or merged into the low half (66).
static void test_lea() {
    Machine m; std::mt19937 rng(0x6C65u);
    for (unsigned mod = 0; mod != 3; ++mod) {
        for (unsigned rm = 0; rm != 8; ++rm) {
            for (unsigned n = 0; n != 30; ++n) {
                random_regs(m, rng);
                const uint32_t disp = uint32_t(rng()) & 0xFFFFu, ea = ea16_ref(mod, rm, m.cpu.reg, disp);
                const Bytes tail = modrm16(mod, 3, rm, disp);  // reg field 3: EBX / BX
                const uint32_t before = m.cpu.reg[EBX];
                uint32_t regs[8]; std::memcpy(regs, m.cpu.reg, sizeof regs);
                Outcome o = m.run(cat({{0x67, 0x8D}, tail}));
                EXPECT(!o.faulted && m.cpu.reg[EBX] == ea, "lea ebx, %s: %08x want %04x", name_of(mod, rm), m.cpu.reg[EBX], ea);
                std::memcpy(m.cpu.reg, regs, sizeof regs); m.cpu.reg[EBX] = before;
                o = m.run(cat({{0x66, 0x67, 0x8D}, tail}));
                EXPECT(!o.faulted && m.cpu.reg[EBX] == ((before & 0xFFFF0000u) | ea), "lea bx, %s: %08x want %08x", name_of(mod, rm), m.cpu.reg[EBX], (before & 0xFFFF0000u) | ea);
            }
        }
    }
    m.cpu.reg[EBX] = 0xFFFFu; m.cpu.reg[ESI] = 1u;  // 0xFFFF + 1 wraps to zero
    m.run({0x67, 0x8D, 0x00}); EXPECT(m.cpu.reg[EAX] == 0, "lea eax, [bx+si] with 0xFFFF + 1 gave %08x", m.cpu.reg[EAX]);
    m.cpu.reg[EBX] = 0x1u;
    m.run({0x67, 0x8D, 0x47, 0xFF}); EXPECT(m.cpu.reg[EAX] == 0, "lea eax, [bx-1] gave %08x", m.cpu.reg[EAX]);
    m.cpu.reg[EBX] = 0u;
    m.run({0x67, 0x8D, 0x47, 0xFF}); EXPECT(m.cpu.reg[EAX] == 0xFFFFu, "lea eax, [bx-1] with bx=0 gave %08x", m.cpu.reg[EAX]);
}

// The moffs forms take a 16-bit address under 0x67; the string, XLAT and loop forms stay unsupported; plain forms still run.
static void test_moffs_and_refusals() {
    Machine m;
    m.cpu.fs_base = SEG; m.cpu.reg[EAX] = 0;
    Outcome o = m.run({0x64, 0x67, 0xA1, 0x34, 0x12});  // mov eax, fs:[0x1234]
    EXPECT(!o.faulted && m.cpu.reg[EAX] == m.mem.r32(SEG + 0x1234) && m.cpu.eip == CODE + 5, "67 A1 read %08x eip %08x", m.cpu.reg[EAX], m.cpu.eip);
    m.cpu.reg[EAX] = 0xC0DEC0DEu;
    o = m.run({0x64, 0x67, 0xA3, 0xFE, 0xFF});  // mov fs:[0xFFFE], eax
    EXPECT(!o.faulted && m.mem.r32(SEG + 0xFFFE) == 0xC0DEC0DEu && m.cpu.eip == CODE + 5, "67 A3 stored %08x eip %08x", m.mem.r32(SEG + 0xFFFE), m.cpu.eip);
    m.cpu.fs_base = 0;
    o = m.run({0x67, 0x90, 0xB8, 0x01, 0x00, 0x00, 0x00});
    EXPECT(!o.faulted && m.cpu.reg[EAX] == 1, "67 90 then mov eax, 1");
    o = m.run({0x67, 0xA8, 0x01});
    EXPECT(!o.faulted && m.cpu.eip == CODE + 3, "67 a8 test al, imm8 must still decode");
    for (const Bytes& code : {Bytes{0x67, 0xA4}, Bytes{0x67, 0xA5}, Bytes{0x67, 0xAA}, Bytes{0x67, 0xAB}, Bytes{0x67, 0xAC}, Bytes{0x67, 0xAE},
                              Bytes{0x67, 0xD7}, Bytes{0x67, 0xE0, 0x00}, Bytes{0x67, 0xE2, 0x00}, Bytes{0x67, 0xE3, 0x00}, Bytes{0xF3, 0x67, 0xA4}}) {
        m.cpu.reg[ECX] = 1; o = m.run(code);
        EXPECT(o.faulted && o.kind == FaultKind::Unsupported, "67 %02x must be refused, not run with 32-bit registers", code[1]);
    }
    // x87 memory operands use the 16-bit form too: fnstcw [bx+si]
    m.cpu.fs_base = SEG; m.cpu.fpu.cw = 0x0C7Fu; m.cpu.reg[EBX] = 0xFFF0u; m.cpu.reg[ESI] = 0x0020u;  // wraps to 0x10
    o = m.run({0x64, 0x67, 0xD9, 0x38});  // fnstcw fs:[bx+si]
    EXPECT(!o.faulted && m.mem.r(SEG + 0x10, 2) == 0x0C7Fu, "67 d9 /7 stored %04x at the wrapped offset", m.mem.r(SEG + 0x10, 2));
}

#if defined(__linux__) && defined(__x86_64__)
// The translator refuses 0x67 everywhere, so a block starting on it runs in the interpreter with the same result.
static void test_translator_refuses_addr16() {
    const std::vector<Bytes> forms = {{0x67, 0x8B, 0x07}, {0x67, 0x89, 0x07}, {0x67, 0x8D, 0x00}, {0x64, 0x67, 0x8F, 0x06, 0x00, 0x00}, {0x64, 0x67, 0x8B, 0x07},
                                      {0x66, 0x67, 0x8B, 0x07}, {0x67, 0x01, 0x07}, {0x67, 0xFF, 0x30}, {0x67, 0xA1, 0x00, 0x00}, {0xF3, 0x67, 0xA4}, {0x67, 0xD9, 0x07},
                                      {0xF0, 0x67, 0xFF, 0x00}, {0x67, 0x0F, 0xB6, 0x00}, {0x67}};
    for (const Bytes& f : forms) {
        bool refused = false;
        try { (void)dbt::runtime_translate(f, CODE); } catch (const std::runtime_error&) { refused = true; }
        EXPECT(refused, "runtime_translate accepted a 0x67 form starting %02x %02x", f[0], f.size() > 1 ? f[1] : 0);
    }
    Machine translated(true), interpreted(false);
    for (Machine* m : {&translated, &interpreted}) {
        m->cpu.fs_base = SEG; m->cpu.reg[ESP] = STACK + 0x100; m->mem.w32(STACK + 0x100, 0x11223344u);
        m->cpu.reg[EBX] = 0xFFFFu; m->cpu.reg[ESI] = 2u;
    }
    const Bytes code = {0x64, 0x67, 0x8B, 0x00, 0x64, 0x67, 0x8F, 0x06, 0x00, 0x00, 0x64, 0x67, 0x01, 0x00};  // mov eax,[bx+si]; pop [0]; add [bx+si], eax
    Outcome a = translated.run(code), b = interpreted.run(code);
    EXPECT(!a.faulted && !b.faulted, "0x67 blocks faulted");
    EXPECT(std::memcmp(translated.cpu.reg, interpreted.cpu.reg, sizeof translated.cpu.reg) == 0 && translated.mem.r32(SEG) == interpreted.mem.r32(SEG) &&
           translated.mem.r32(SEG + 1) == interpreted.mem.r32(SEG + 1), "a 0x67 block differed between the translator path and the interpreter");
    EXPECT(translated.cpu.translated_blocks == 0 && !translated.cpu.dbt_fallbacks.empty(), "a 0x67 block must fall back to the interpreter (translated %llu)", (unsigned long long)translated.cpu.translated_blocks);
}
#endif

// ---- (2) x87 environment and state ----

static void put80(Fpu& f, int phys, uint16_t se, uint64_t sig) { std::memcpy(f.st[phys], &sig, 8); std::memcpy(f.st[phys] + 8, &se, 2); }
static uint16_t rd16(const uint8_t* p) { return uint16_t(p[0] | p[1] << 8); }
static Bytes mem_bytes(Machine& m, uint32_t at, uint32_t n) { Bytes b(n); for (uint32_t i = 0; i != n; ++i) b[i] = m.mem.r8(at + i); return b; }
static bool same_fpu(const Fpu& a, const Fpu& b) {
    return !std::memcmp(a.st, b.st, sizeof a.st) && !std::memcmp(a.empty, b.empty, sizeof a.empty) && a.top == b.top && a.cw == b.cw && a.sw == b.sw;
}
static Bytes fpu_op(uint8_t op, unsigned reg, uint32_t addr) { return cat({{op, uint8_t(reg << 3 | 5)}, le32(addr)}); }  // op /reg [addr32]

// Registers holding every kind of value the tag word tells apart, with TOP at 3: tags 1 1 2 2 2 2 0 and an empty slot.
static void fill_specials(Fpu& f, bool last_empty) {
    f.init(); f.top = 3; f.cw = 0x0C7Fu; f.sw = 0x4100u | 0x0021u;
    put80(f, 0, 0x0000, 0);                                  // +0.0
    put80(f, 1, 0x8000, 0);                                  // -0.0
    put80(f, 2, 0x7FFF, 0x8000000000000000ull);              // +inf
    put80(f, 3, 0xFFFF, 0x8000000000000000ull);              // -inf
    put80(f, 4, 0x7FFF, 0xC000000000000000ull);              // quiet NaN
    put80(f, 5, 0x0000, 0x0000000000000001ull);              // smallest denormal
    put80(f, 6, 0x3FFF, 0x8000000000000000ull);              // 1.0
    if (last_empty) { put80(f, 7, 0x4000, 0xDEADBEEF12345678ull); }  // stale bytes under an empty tag
    else put80(f, 7, 0x3FFF, 0x4000000000000000ull);         // an unnormal: exponent set, integer bit clear
    for (int p = 0; p != 8; ++p) f.empty[p] = last_empty && p == 7;
}
static const unsigned SPECIAL_TAGS[2][8] = {{1, 1, 2, 2, 2, 2, 0, 3}, {1, 1, 2, 2, 2, 2, 0, 2}};

static void test_known_answers() {
    Machine m;
    Outcome o = m.run(fpu_op(0xD9, 6, ENV));  // fnstenv after reset
    const Bytes env = mem_bytes(m, ENV, 28);
    const Bytes want = {0x7F, 0x03, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    EXPECT(!o.faulted && env == want, "FNSTENV after FNINIT is not the 7F 03 / 00 / FF FF image");
    EXPECT(m.cpu.fpu.cw == 0x037Fu, "FNSTENV changed an already masked control word to %04x", m.cpu.fpu.cw);
    o = m.run(fpu_op(0xDD, 6, ENV));  // fnsave after reset: eight empty registers of zero bytes
    const Bytes save = mem_bytes(m, ENV, 108);
    EXPECT(!o.faulted && Bytes(save.begin(), save.begin() + 28) == want && std::all_of(save.begin() + 28, save.end(), [](uint8_t b) { return b == 0; }), "FNSAVE after FNINIT is not the reset image");
    EXPECT(same_fpu(m.cpu.fpu, Fpu()), "FNSAVE did not leave a reset FPU");
}

static void test_fnstenv_layout_and_masking() {
    for (int variant = 0; variant != 2; ++variant) {
        Machine m; fill_specials(m.cpu.fpu, variant == 0);
        for (uint32_t i = 0; i != 28; ++i) m.mem.w8(ENV + i, 0xEE);
        const uint16_t sw = m.cpu.fpu.status(), cw = m.cpu.fpu.cw;
        Outcome o = m.run(fpu_op(0xD9, 6, ENV));
        const Bytes env = mem_bytes(m, ENV, 28);
        uint16_t tw = 0; for (unsigned p = 0; p != 8; ++p) tw = uint16_t(tw | SPECIAL_TAGS[variant][p] << (2 * p));
        EXPECT(!o.faulted, "FNSTENV faulted");
        EXPECT(rd16(&env[0]) == cw && rd16(&env[2]) == 0, "CW at +0 is %04x, wanted %04x with a clear upper half", rd16(&env[0]), cw);
        EXPECT(rd16(&env[4]) == sw && ((sw >> 11) & 7) == 3, "SW at +4 is %04x, wanted %04x (TOP 3)", rd16(&env[4]), sw);
        EXPECT(rd16(&env[8]) == tw, "TW at +8 is %04x, wanted %04x", rd16(&env[8]), tw);
        EXPECT(rd16(&env[6]) == 0 && rd16(&env[10]) == 0 && std::all_of(env.begin() + 12, env.end(), [](uint8_t b) { return b == 0; }), "reserved or untracked env bytes are not zero");
        EXPECT(m.cpu.fpu.cw == (cw | 0x3Fu), "FNSTENV left CW %04x, wanted %04x with every exception masked", m.cpu.fpu.cw, cw | 0x3Fu);
        EXPECT(m.cpu.fpu.status() == sw, "FNSTENV changed SW from %04x to %04x", sw, m.cpu.fpu.status());
    }
    {   // an all-exceptions-unmasked word is stored as it was and masked afterwards
        Machine m; m.cpu.fpu.cw = 0x0000u;
        m.run(fpu_op(0xD9, 6, ENV));
        EXPECT(m.mem.r(ENV, 2) == 0x0000u && m.cpu.fpu.cw == 0x003Fu, "FNSTENV with CW 0 stored %04x and left %04x", m.mem.r(ENV, 2), m.cpu.fpu.cw);
        m.run(fpu_op(0xD9, 4, ENV));  // FLDENV brings the unmasked word back
        EXPECT(m.cpu.fpu.cw == 0x0000u, "FLDENV restored CW %04x, wanted 0", m.cpu.fpu.cw);
    }
}

static void test_fldenv() {
    Machine m;
    const unsigned tags[8] = {3, 0, 1, 2, 3, 3, 0, 1};
    uint16_t tw = 0; for (unsigned p = 0; p != 8; ++p) tw = uint16_t(tw | tags[p] << (2 * p));
    const uint16_t cw = 0x0C7Fu, sw = uint16_t(0x4500u | 0x0004u | 6u << 11);
    const Bytes env = cat({{uint8_t(cw), uint8_t(cw >> 8), 0, 0, uint8_t(sw), uint8_t(sw >> 8), 0, 0, uint8_t(tw), uint8_t(tw >> 8), 0, 0}, Bytes(16, 0x77)});
    m.mem.write_bytes(ENV, env.data(), uint32_t(env.size()));
    fill_specials(m.cpu.fpu, true);
    Fpu before = m.cpu.fpu;
    Outcome o = m.run(fpu_op(0xD9, 4, ENV));
    EXPECT(!o.faulted && m.cpu.fpu.cw == cw, "FLDENV CW %04x", m.cpu.fpu.cw);
    EXPECT(m.cpu.fpu.top == 6 && m.cpu.fpu.sw == (0x4500u | 0x0004u), "FLDENV TOP %d SW %04x, wanted TOP 6 and SW %04x", m.cpu.fpu.top, m.cpu.fpu.sw, 0x4504u);
    EXPECT(m.cpu.fpu.status() == sw, "FLDENV status %04x, wanted %04x", m.cpu.fpu.status(), sw);
    for (unsigned p = 0; p != 8; ++p) EXPECT(m.cpu.fpu.empty[p] == (tags[p] == 3), "FLDENV empty[%u] is %d for tag %u", p, int(m.cpu.fpu.empty[p]), tags[p]);
    EXPECT(!std::memcmp(m.cpu.fpu.st, before.st, sizeof before.st), "FLDENV changed a register value");
}

static void test_fnsave_frstor() {
    for (int variant = 0; variant != 2; ++variant) {
        Machine m; fill_specials(m.cpu.fpu, variant == 0);
        const Fpu original = m.cpu.fpu;
        Outcome o = m.run(fpu_op(0xDD, 6, ENV));
        const Bytes img = mem_bytes(m, ENV, 108);
        EXPECT(!o.faulted, "FNSAVE faulted");
        for (int i = 0; i != 8; ++i) {  // ST(i) is physical register (TOP + i) & 7
            const uint8_t* want = original.st[(original.top + i) & 7];
            EXPECT(!std::memcmp(&img[28 + 10 * i], want, 10), "FNSAVE ST(%d) bytes differ (variant %d)", i, variant);
        }
        EXPECT(rd16(&img[0]) == original.cw && rd16(&img[4]) == original.status(), "FNSAVE env CW/SW");
        uint16_t tw = 0; for (unsigned p = 0; p != 8; ++p) tw = uint16_t(tw | SPECIAL_TAGS[variant][p] << (2 * p));
        EXPECT(rd16(&img[8]) == tw, "FNSAVE TW %04x, wanted %04x", rd16(&img[8]), tw);
        EXPECT(same_fpu(m.cpu.fpu, Fpu()), "FNSAVE did not re-initialise the FPU (cw %04x top %d)", m.cpu.fpu.cw, m.cpu.fpu.top);
        o = m.run(fpu_op(0xDD, 4, ENV));
        EXPECT(!o.faulted && same_fpu(m.cpu.fpu, original), "FRSTOR did not restore the FPU exactly (variant %d)", variant);
    }
    {   // TOP is part of the image: registers come back to the same physical slots whatever TOP the restore starts from
        Machine m; fill_specials(m.cpu.fpu, false); m.cpu.fpu.top = 5;
        const Fpu original = m.cpu.fpu;
        m.run(fpu_op(0xDD, 6, ENV)); m.cpu.fpu.top = 1;
        m.run(fpu_op(0xDD, 4, ENV));
        EXPECT(same_fpu(m.cpu.fpu, original), "FRSTOR with a different starting TOP");
    }
    {   // a real sequence: values pushed with FLD, saved, clobbered and restored
        Machine m;
        m.run({0xD9, 0xE8, 0xD9, 0xEE, 0xD9, 0xEB});  // fld1; fldz; fldpi
        const Fpu original = m.cpu.fpu;
        m.run(cat({fpu_op(0xDD, 6, ENV), {0xD9, 0xE8, 0xD9, 0xE8}}));  // fnsave; fld1; fld1 (after the reset)
        EXPECT(m.cpu.fpu.top == 6, "FNSAVE reset TOP (then two pushes) left %d", m.cpu.fpu.top);
        m.run(fpu_op(0xDD, 4, ENV));
        EXPECT(same_fpu(m.cpu.fpu, original), "FRSTOR after a reset and two pushes");
        EXPECT(m.cpu.fpu.get(0) == Wide(3.14159265358979323846L) && m.cpu.fpu.get(1) == 0 && m.cpu.fpu.get(2) == 1, "ST(0..2) after FRSTOR");
    }
}

// A fault anywhere in the span leaves memory and the FPU exactly as they were: no byte of the part on the good page, no register, no word.
static void test_fault_atomicity() {
    struct Row { const char* name; uint8_t op; unsigned reg; uint32_t size; bool store; };
    const Row rows[] = {{"FNSTENV", 0xD9, 6, 28, true}, {"FNSAVE", 0xDD, 6, 108, true}, {"FLDENV", 0xD9, 4, 28, false}, {"FRSTOR", 0xDD, 4, 108, false}};
    for (const Row& row : rows) {
        for (int mode = 0; mode != 3; ++mode) {  // the second page: read-only / write-only / unmapped
            if (row.store ? mode == 1 : mode == 0) continue;  // that page would allow the access
            Machine m;
            const uint32_t second = ENV + PAGE, start = second - row.size / 2;
            if (mode == 0) m.mem.protect(second, PAGE, PROT_R);
            else if (mode == 1) m.mem.protect(second, PAGE, PROT_W);
            else m.mem.unmap(second, PAGE);
            for (uint32_t i = 0; i != row.size / 2; ++i) m.mem.w8(start + i, 0xAA);
            fill_specials(m.cpu.fpu, true);
            const Fpu before = m.cpu.fpu;
            Outcome o = m.run(fpu_op(row.op, row.reg, start));
            EXPECT(o.faulted && o.kind == FaultKind::AccessViolation && o.addr == second && o.write == row.store, "%s mode %d: fault %d at %08x (write %d), wanted a %s fault at %08x", row.name, mode, int(o.faulted), o.addr, int(o.write), row.store ? "write" : "read", second);
            EXPECT(same_fpu(m.cpu.fpu, before), "%s mode %d changed the FPU on a fault", row.name, mode);
            bool intact = true; for (uint32_t i = 0; i != row.size / 2; ++i) intact = intact && m.mem.r8(start + i) == 0xAA;
            EXPECT(intact, "%s mode %d wrote the part on the good page before faulting", row.name, mode);
        }
    }
    {   // an exact fit on the last bytes of a mapped page works
        Machine m; fill_specials(m.cpu.fpu, true);
        Outcome o = m.run(fpu_op(0xDD, 6, ENV + 2 * PAGE - 108));
        EXPECT(!o.faulted, "FNSAVE into the last 108 bytes of a page faulted");
    }
}

#if defined(__linux__) && defined(__x86_64__)
// The translator leaves these to the interpreter; with it enabled they must behave the same.
static void test_with_translator_enabled() {
    Machine translated(true), interpreted(false);
    for (Machine* m : {&translated, &interpreted}) fill_specials(m->cpu.fpu, true);
    const Bytes code = cat({fpu_op(0xD9, 6, ENV), fpu_op(0xDD, 6, ENV + 0x100), fpu_op(0xDD, 4, ENV + 0x100), fpu_op(0xD9, 4, ENV)});
    Outcome a = translated.run(code), b = interpreted.run(code);
    EXPECT(!a.faulted && !b.faulted && same_fpu(translated.cpu.fpu, interpreted.cpu.fpu), "the FPU after the sequence differs with the translator on");
    EXPECT(mem_bytes(translated, ENV, 0x200) == mem_bytes(interpreted, ENV, 0x200), "the saved images differ with the translator on");
    EXPECT(translated.cpu.translated_blocks == 0 && !translated.cpu.dbt_fallbacks.empty(), "an x87 environment instruction must fall back to the interpreter");
}
#endif

int main() {
    test_addressing_forms();
    test_seh_pop_and_wrap();
    test_lea();
    test_moffs_and_refusals();
#if defined(__linux__) && defined(__x86_64__)
    test_translator_refuses_addr16();
#endif
    test_known_answers();
    test_fnstenv_layout_and_masking();
    test_fldenv();
    test_fnsave_frstor();
    test_fault_atomicity();
#if defined(__linux__) && defined(__x86_64__)
    test_with_translator_enabled();
#endif
    if (failures) { std::printf("x86-wave14-cpu: %d of %d checks failed\n", failures, checks); return 1; }
    std::printf("x86-wave14-cpu: all %d checks passed\n", checks);
    return 0;
}
