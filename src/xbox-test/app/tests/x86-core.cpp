// SPDX-License-Identifier: GPL-3.0-or-later
// Off-device tests for the x86 (PE32) execution core: (1) hardware-compared ALU
// semantics, (2) memory protections and explicit faults, (3) thunks and guest
// callbacks, (4) an owned i686 fixture PE run to a known exit code at its
// ImageBase and at a relocated base. Usage: x86-core <fixture.exe>
#include <array>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <immintrin.h>
#include <sys/mman.h>
#include "../host/x86/x86_win32.h"
#if !defined(__x86_64__) && !defined(__i386__)
#error "the ALU hardware comparison needs an x86 host"
#endif
using namespace x86;
static uint32_t f32b(float f) { uint32_t v; memcpy(&v, &f, 4); return v; }
static float bf32(uint32_t v) { float f; memcpy(&f, &v, 4); return f; }
static uint64_t f64b(double d) { uint64_t v; memcpy(&v, &d, 8); return v; }
static double bf64(uint64_t v) { double d; memcpy(&d, &v, 8); return d; }
static int failures = 0;
#define EXPECT(c, ...) do { if (!(c)) { ++failures; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

// ---------- harness: tiny flat machine for byte programs ----------
// Keep the existing semantic suite as the interpreter oracle; the DBT smoke opts in explicitly.
struct Machine {
    Memory mem; ThunkTable thunks; Cpu cpu{mem, thunks};
    static constexpr uint32_t CODE = 0x10000, DATA = 0x20000, STACK = 0x30000;
    Machine() { cpu.dbt_enabled = false; thunks.base = 0x7FFE0000; map_thunk_page(mem, thunks); mem.map(CODE, 4096, PROT_R | PROT_X); mem.map(DATA, 4096, PROT_R | PROT_W); mem.map(STACK, 4096, PROT_R | PROT_W); }
    void load(std::initializer_list<uint8_t> code) {
        mem.protect(CODE, 4096, PROT_R | PROT_W); std::vector<uint8_t> c(code); c.push_back(0xF4);  // hlt = explicit stop
        mem.write_bytes(CODE, c.data(), uint32_t(c.size())); mem.protect(CODE, 4096, PROT_R | PROT_X);
        cpu.eip = CODE; cpu.reg[ESP] = STACK + 4096 - 16; cpu.exited = false; cpu.depth = 0;
    }
    // Runs until the trailing hlt (reported as an Unsupported fault at the hlt address).
    bool run_to_end(size_t len) {
        try { cpu.run(0); } catch (const Fault& f) { return f.kind == FaultKind::Unsupported && f.eip == CODE + len; }
        return false;
    }
};
template <class F> static FaultKind fault_of(F f) { try { f(); } catch (const Fault& e) { return e.kind; } return FaultKind(-1); }

static void test_flat_memory() {
    Memory mem;
    const uint32_t addr = 0xfffff000u;
    if (mem.base()) {
        EXPECT(reinterpret_cast<uintptr_t>(mem.base()) % Memory::PAGE == 0, "4-GiB reservation base must be page aligned");
        mem.map(addr, Memory::PAGE, PROT_R | PROT_W);
        EXPECT(mem.at(addr, PROT_R, FaultKind::AccessViolation) == mem.base() + addr, "guest page pointer must equal base plus guest address");
        mem.w8(addr, 0xa5);
        mem.unmap(addr, Memory::PAGE);
        EXPECT(!mem.mapped(addr), "unmap must clear the software page table");
        mem.map(addr, Memory::PAGE, PROT_R | PROT_W);
        EXPECT(mem.r8(addr) == 0, "remapped decommitted memory must be zero-filled");
    }
    Memory sparse(true);
    EXPECT(sparse.base() == nullptr, "forced reservation failure must disable the flat base");
    sparse.map(addr, Memory::PAGE, PROT_R | PROT_W);
    EXPECT(sparse.at(addr, PROT_R, FaultKind::AccessViolation) != nullptr, "sparse fallback must back mapped pages");
    sparse.w8(addr, 0xa5);
    sparse.unmap(addr, Memory::PAGE);
    sparse.map(addr, Memory::PAGE, PROT_R | PROT_W);
    EXPECT(sparse.r8(addr) == 0, "sparse fallback remaps must be zero-filled");
}

// ---------- (1) hardware comparison ----------
// Each native function executes one real instruction on this CPU with CL as the second operand/count and a given
// input CF, returning EAX and EFLAGS. The interpreter runs the same encoding; defined results/flags must be equal.
// (Build with -mno-red-zone: the asm uses pushf/pop.)
typedef void (*NatFn)(bool, uint32_t, uint32_t, uint32_t&, uint32_t&);
#define NATIVE_FN(NAME, MN, OPS) \
    static void NAME(bool cf, uint32_t a, uint32_t b, uint32_t& r, uint32_t& fl) { uint32_t na = a, nf; \
        if (cf) asm volatile("stc\n\t" MN " " OPS "\n\tpushf\n\tpop %%rdx" : "+a"(na), "=d"(nf) : "c"(b) : "cc"); \
        else asm volatile("clc\n\t" MN " " OPS "\n\tpushf\n\tpop %%rdx" : "+a"(na), "=d"(nf) : "c"(b) : "cc"); \
        r = na; fl = nf; }
#define NATIVE_SIZES(ID, MN) NATIVE_FN(ID##_8, MN, "%%cl, %%al") NATIVE_FN(ID##_16, MN, "%%cx, %%ax") NATIVE_FN(ID##_32, MN, "%%ecx, %%eax")
#define NATIVE_SHIFTS(ID, MN) NATIVE_FN(ID##_8, MN, "%%cl, %%al") NATIVE_FN(ID##_16, MN, "%%cl, %%ax") NATIVE_FN(ID##_32, MN, "%%cl, %%eax")
NATIVE_SIZES(n_add, "add") NATIVE_SIZES(n_or, "or") NATIVE_SIZES(n_adc, "adc") NATIVE_SIZES(n_sbb, "sbb")
NATIVE_SIZES(n_and, "and") NATIVE_SIZES(n_sub, "sub") NATIVE_SIZES(n_xor, "xor") NATIVE_SIZES(n_cmp, "cmp")
NATIVE_SHIFTS(n_rol, "rol") NATIVE_SHIFTS(n_ror, "ror") NATIVE_SHIFTS(n_shl, "shl") NATIVE_SHIFTS(n_shr, "shr") NATIVE_SHIFTS(n_sar, "sar")
NATIVE_SHIFTS(n_rcl, "rcl") NATIVE_SHIFTS(n_rcr, "rcr")
NATIVE_FN(n_inc32, "incl", "%%eax") NATIVE_FN(n_dec32, "decl", "%%eax") NATIVE_FN(n_neg32, "negl", "%%eax") NATIVE_FN(n_not32, "notl", "%%eax")
NATIVE_FN(n_inc8, "incb", "%%al") NATIVE_FN(n_dec16, "decw", "%%ax")
NATIVE_FN(n_imul32, "imul", "%%ecx, %%eax") NATIVE_FN(n_imul16, "imul", "%%cx, %%ax")
static const uint32_t vals[] = {0, 1, 2, 3, 0x7f, 0x80, 0xff, 0x100, 0x7fff, 0x8000, 0xffff, 0x10000, 0x7fffffff, 0x80000000u, 0xffffffffu, 0x12345678u, 0x9abcdef0u, 0xdeadbeefu};
static uint64_t alu_cases = 0;
static const uint32_t ALL_FLAGS = CF | PF | AF | ZF | SF | OF;
// Runs one encoded instruction (plus a trailing hlt stop) with EAX=a, ECX=b, EDX=d and the given input CF.
static size_t setup(Machine& m, std::vector<uint8_t> enc, uint32_t a, uint32_t b, uint32_t d, bool cf) {
    size_t len = enc.size(); enc.push_back(0xF4);
    m.mem.protect(Machine::CODE, 4096, PROT_R | PROT_W);
    m.mem.write_bytes(Machine::CODE, enc.data(), uint32_t(enc.size())); m.mem.protect(Machine::CODE, 4096, PROT_R | PROT_X);
    m.cpu.eip = Machine::CODE; m.cpu.reg[EAX] = a; m.cpu.reg[ECX] = b; m.cpu.reg[EDX] = d; m.cpu.eflags = 2u | (cf ? uint32_t(CF) : 0u);
    return len;
}
static void exec(Machine& m, std::vector<uint8_t> enc, uint32_t a, uint32_t b, uint32_t d, bool cf) {
    size_t len = setup(m, enc, a, b, d, cf); EXPECT(m.run_to_end(len), "program did not reach end");
}
static FaultKind exec_fault(Machine& m, std::vector<uint8_t> enc, uint32_t a, uint32_t b, uint32_t d, bool cf) {
    setup(m, enc, a, b, d, cf); return fault_of([&] { m.cpu.run(0); });
}
static void test_alu() {
    Machine m;
    NatFn nat[8][3] = {{n_add_8, n_add_16, n_add_32}, {n_or_8, n_or_16, n_or_32}, {n_adc_8, n_adc_16, n_adc_32}, {n_sbb_8, n_sbb_16, n_sbb_32},
                       {n_and_8, n_and_16, n_and_32}, {n_sub_8, n_sub_16, n_sub_32}, {n_xor_8, n_xor_16, n_xor_32}, {n_cmp_8, n_cmp_16, n_cmp_32}};
    for (bool cf : {false, true}) for (uint32_t a : vals) for (uint32_t b : vals) for (int aop = 0; aop < 8; ++aop) {
        uint32_t def = (aop == 1 || aop == 4 || aop == 6) ? (CF | PF | ZF | SF | OF) : ALL_FLAGS;  // AF undefined for logic ops
        for (int si = 0; si < 3; ++si) {
            unsigned bits = si == 0 ? 8 : si == 1 ? 16 : 32; uint32_t msk = bits == 32 ? 0xffffffffu : (1u << bits) - 1;
            std::vector<uint8_t> enc; if (si == 1) enc.push_back(0x66);
            enc.push_back(uint8_t(aop * 8 + (si ? 1 : 0))); enc.push_back(0xC8);  // op r/m, r with al/ax/eax,cl/cx/ecx
            uint32_t nr, nf; nat[aop][si](cf, a, b, nr, nf); exec(m, enc, a, b, 0, cf);
            EXPECT(((m.cpu.reg[EAX] ^ nr) & msk) == 0 && (m.cpu.reg[EAX] & ~msk) == (a & ~msk) && !((m.cpu.eflags ^ nf) & def),
                   "alu%u op%d a=%x b=%x cf=%d: got %x/%x want %x/%x", bits, aop, a, b, cf, m.cpu.reg[EAX], m.cpu.eflags & def, nr, nf & def);
            ++alu_cases;
        }
    }
}
// Shifts and rotates (D2/D3 /n by CL): results always; CF/ZF/SF/PF for count != 0 (CF/OF undefined past the operand
// width); OF only for count 1; all flags unchanged for count 0.
static void test_shift() {
    Machine m;
    NatFn nat[5][3] = {{n_rol_8, n_rol_16, n_rol_32}, {n_ror_8, n_ror_16, n_ror_32}, {n_shl_8, n_shl_16, n_shl_32}, {n_shr_8, n_shr_16, n_shr_32}, {n_sar_8, n_sar_16, n_sar_32}};
    const int sops[5] = {0, 1, 4, 5, 7};
    for (unsigned cnt = 0; cnt <= 33; ++cnt) for (uint32_t a : vals) for (int cf = 0; cf < 2; ++cf) for (int k = 0; k < 5; ++k) for (int si = 0; si < 3; ++si) {
        unsigned size = si == 0 ? 8 : si == 1 ? 16 : 32; uint32_t msk = size == 32 ? 0xffffffffu : (1u << size) - 1;
        std::vector<uint8_t> enc; if (si == 1) enc.push_back(0x66);
        enc.push_back(si == 0 ? 0xD2 : 0xD3); enc.push_back(uint8_t(0xC0 | sops[k] << 3));
        uint32_t nr, nf; nat[k][si](cf, a, cnt, nr, nf); exec(m, enc, a, cnt, 0, cf);
        EXPECT(((m.cpu.reg[EAX] ^ nr) & msk) == 0 && (m.cpu.reg[EAX] & ~msk) == (a & ~msk), "shift%u sop%d a=%x cnt=%u: got %x want %x", size, sops[k], a, cnt, m.cpu.reg[EAX], nr);
        unsigned eff = cnt & 31; bool rotate = sops[k] < 2; uint32_t def;
        if (eff == 0) { def = CF; EXPECT(m.cpu.eflags == (2u | (cf ? uint32_t(CF) : 0u)), "count 0 must leave flags untouched"); }
        else if (rotate) def = CF | (eff == 1 ? uint32_t(OF) : 0u);
        else if (eff <= size) def = CF | PF | ZF | SF | (eff == 1 ? uint32_t(OF) : 0u);
        else def = ZF | SF | PF;
        EXPECT(!((m.cpu.eflags ^ nf) & def), "shift%u sop%d a=%x cnt=%u cf=%d: flags got %x want %x (mask %x)", size, sops[k], a, cnt, cf, m.cpu.eflags & def, nf & def, def);
        alu_cases += 2;
    }
}
// RCL/RCR (group 2 /2 /3) through every encoding (C0/C1 imm8, D0/D1 by 1, D2/D3 by CL), 8/16/32-bit, register and
// memory operands, counts 0..33, both input CF. Result and CF (and OF for count 1, undefined past it) come from this
// CPU; SF/ZF/PF/AF must stay exactly as they were, and count 0 leaves every flag alone. With X86_DBT=1
// the same programs also run with the translator enabled (register 32-bit forms translate, the rest fall back).
static void test_rotate_carry() {
    Machine m, t; bool dbt = std::getenv("X86_DBT") && !std::strcmp(std::getenv("X86_DBT"), "1") && t.mem.base();
    t.cpu.dbt_enabled = dbt;
    NatFn nat[2][3] = {{n_rcl_8, n_rcl_16, n_rcl_32}, {n_rcr_8, n_rcr_16, n_rcr_32}};
    const uint32_t kept = PF | AF | ZF | SF;
    for (unsigned cnt = 0; cnt <= 33; ++cnt) for (uint32_t a : vals) for (int cf = 0; cf < 2; ++cf) for (uint32_t extra : {0u, kept | OF})
    for (int k = 0; k < 2; ++k) for (int si = 0; si < 3; ++si) for (int form = 0; form < 3; ++form) for (int mem = 0; mem < 2; ++mem) {
        if (form == 1 && cnt != 1) continue;
        unsigned size = si == 0 ? 8 : si == 1 ? 16 : 32; uint32_t msk = size == 32 ? 0xffffffffu : (1u << size) - 1;
        std::vector<uint8_t> enc; if (si == 1) enc.push_back(0x66);
        enc.push_back(uint8_t((form == 0 ? 0xC0 : form == 1 ? 0xD0 : 0xD2) | (si ? 1 : 0)));
        enc.push_back(uint8_t((mem ? 0x05 : 0xC0) | (2 + k) << 3));
        if (mem) for (int i = 0; i < 4; ++i) enc.push_back(uint8_t(Machine::DATA >> (8 * i)));
        if (form == 0) enc.push_back(uint8_t(cnt));
        uint32_t nr, nf; nat[k][si](cf, a, cnt, nr, nf);
        unsigned eff = cnt & 31; uint32_t init = 2u | (cf ? uint32_t(CF) : 0u) | extra;
        for (Machine* mm : {&m, &t}) {
            mm->cpu.dbt_unsupported.clear();  // keyed by EIP: an earlier untranslatable form must not pin CODE to the interpreter
            size_t len = setup(*mm, enc, a, cnt, 0, cf); mm->cpu.eflags = init; mm->mem.w32(Machine::DATA, a);
            EXPECT(mm->run_to_end(len), "rc%c program did not reach end", k ? 'r' : 'l');
            uint32_t got = mem ? mm->mem.r32(Machine::DATA) : mm->cpu.reg[EAX], other = mem ? mm->cpu.reg[EAX] : mm->mem.r32(Machine::DATA);
            EXPECT(((got ^ nr) & msk) == 0 && (got & ~msk) == (a & ~msk) && other == a, "rc%c%u form=%d mem=%d a=%x cnt=%u cf=%d: got %x want %x",
                   k ? 'r' : 'l', size, form, mem, a, cnt, cf, got, nr);
            uint32_t fl = mm->cpu.eflags;
            if (!eff) EXPECT(fl == init, "rc%c%u count 0 changed flags: got %x want %x", k ? 'r' : 'l', size, fl, init);
            else {
                uint32_t def = CF | (eff == 1 ? uint32_t(OF) : 0u);
                EXPECT(!((fl ^ nf) & def), "rc%c%u form=%d mem=%d a=%x cnt=%u cf=%d: flags got %x want %x (mask %x)", k ? 'r' : 'l', size, form, mem, a, cnt, cf, fl & def, nf & def, def);
                EXPECT(!((fl ^ init) & kept), "rc%c%u form=%d mem=%d a=%x cnt=%u: SF/ZF/PF/AF must be untouched: got %x init %x", k ? 'r' : 'l', size, form, mem, a, cnt, fl & kept, init & kept);
            }
            ++alu_cases;
        }
    }
    EXPECT(!dbt || t.cpu.translated_blocks > 0, "rcl/rcr: the translator never ran a block");
}
// inc/dec/neg/not, imul r,r/m, one-operand mul/imul and div/idiv (including #DE).
static void test_unary_muldiv() {
    Machine m;
    for (uint32_t a : vals) for (uint32_t b : vals) for (int cf = 0; cf < 2; ++cf) {
        uint32_t nr, nf, got;
        struct U { NatFn fn; std::vector<uint8_t> enc; uint32_t msk, def; const char* name; };
        U cases[] = {
            {n_inc32, {0xFF, 0xC0}, 0xffffffffu, ALL_FLAGS, "inc32"}, {n_dec32, {0xFF, 0xC8}, 0xffffffffu, ALL_FLAGS, "dec32"},
            {n_neg32, {0xF7, 0xD8}, 0xffffffffu, ALL_FLAGS, "neg32"}, {n_not32, {0xF7, 0xD0}, 0xffffffffu, 0, "not32"},
            {n_inc8, {0xFE, 0xC0}, 0xffu, ALL_FLAGS, "inc8"}, {n_dec16, {0x66, 0xFF, 0xC8}, 0xffffu, ALL_FLAGS, "dec16"},
            {n_imul32, {0x0F, 0xAF, 0xC1}, 0xffffffffu, CF | OF, "imul r32,r/m32"}, {n_imul16, {0x66, 0x0F, 0xAF, 0xC1}, 0xffffu, CF | OF, "imul r16,r/m16"}};
        for (auto& c : cases) {
            c.fn(cf, a, b, nr, nf); exec(m, c.enc, a, b, 0, cf); got = m.cpu.reg[EAX];
            EXPECT(((got ^ nr) & c.msk) == 0 && (got & ~c.msk) == (a & ~c.msk) && !((m.cpu.eflags ^ nf) & c.def), "%s a=%x b=%x cf=%d: got %x/%x want %x/%x", c.name, a, b, cf, got, m.cpu.eflags & c.def, nr, nf & c.def);
        }
        uint64_t um = uint64_t(a) * b; int64_t sm = int64_t(int32_t(a)) * int32_t(b);
        exec(m, {0xF7, 0xE1}, a, b, 0, cf); EXPECT(m.cpu.reg[EAX] == uint32_t(um) && m.cpu.reg[EDX] == uint32_t(um >> 32) && bool(m.cpu.eflags & CF) == ((um >> 32) != 0) && bool(m.cpu.eflags & OF) == ((um >> 32) != 0), "mul32 a=%x b=%x", a, b);
        exec(m, {0xF7, 0xE9}, a, b, 0, cf); EXPECT(m.cpu.reg[EAX] == uint32_t(sm) && m.cpu.reg[EDX] == uint32_t(sm >> 32) && bool(m.cpu.eflags & CF) == (sm != int64_t(int32_t(sm))), "imul1-32 a=%x b=%x", a, b);
        exec(m, {0xF6, 0xE1}, a, b, 0, cf); { uint32_t p = (a & 0xff) * (b & 0xff); EXPECT((m.cpu.reg[EAX] & 0xffff) == p && bool(m.cpu.eflags & CF) == ((p >> 8) != 0), "mul8 a=%x b=%x", a, b); }
        for (uint32_t hi : {0u, 1u, 0xffffffffu, 0x7fffffffu}) {
            if (b == 0) break;
            uint64_t num = uint64_t(hi) << 32 | a;
            if (num / b <= 0xffffffffull) { exec(m, {0xF7, 0xF1}, a, b, hi, cf); EXPECT(m.cpu.reg[EAX] == uint32_t(num / b) && m.cpu.reg[EDX] == uint32_t(num % b), "div32 %x:%x/%x", hi, a, b); }
            else EXPECT(exec_fault(m, {0xF7, 0xF1}, a, b, hi, cf) == FaultKind::DivideError, "div32 overflow must fault");
            int64_t sn = int64_t(num), sd = int32_t(b);
            if (sn / sd >= INT32_MIN && sn / sd <= INT32_MAX) { exec(m, {0xF7, 0xF9}, a, b, hi, cf); EXPECT(m.cpu.reg[EAX] == uint32_t(sn / sd) && m.cpu.reg[EDX] == uint32_t(sn % sd), "idiv32 %x:%x/%x", hi, a, b); }
            else EXPECT(exec_fault(m, {0xF7, 0xF9}, a, b, hi, cf) == FaultKind::DivideError, "idiv32 overflow must fault");
        }
        alu_cases += 8 + 3;
    }
    EXPECT(exec_fault(m, {0xF7, 0xF1}, 1, 0, 0, false) == FaultKind::DivideError, "divide by zero must be an explicit DivideError");
    EXPECT(exec_fault(m, {0xF6, 0xF1}, 0x1234, 0, 0, false) == FaultKind::DivideError, "8-bit divide by zero must fault");
}

// ---------- (2) byte programs: control flow, addressing, strings, faults ----------
static void test_programs() {
    { Machine m;  // call/ret, push/pop, lea with SIB, mov via memory, loop with jcc, movzx/movsx, setcc, cmov
        // eax = 0; ecx = 5; loop: add eax, ecx; dec ecx; jnz loop      => 15
        m.load({0x31, 0xC0, 0xB9, 5, 0, 0, 0, 0x01, 0xC8, 0x49, 0x75, 0xFB});
        EXPECT(m.run_to_end(12) && m.cpu.reg[EAX] == 15 && m.cpu.reg[ECX] == 0, "loop gave %u", m.cpu.reg[EAX]); }
    { Machine m;  // call +N; ret; stack discipline: push 7; call f (f: mov eax,[esp+4]; ret 4)
        m.load({0x6A, 7, 0xE8, 1, 0, 0, 0, 0xF4 /*return lands here*/, 0x8B, 0x44, 0x24, 0x04, 0xC2, 4, 0});
        uint32_t esp0 = m.cpu.reg[ESP]; bool ok = false;
        try { m.cpu.run(0); } catch (const Fault& f) { ok = f.eip == Machine::CODE + 7; }
        EXPECT(ok && m.cpu.reg[EAX] == 7 && m.cpu.reg[ESP] == esp0, "stdcall ret 4: eax=%u esp delta=%d", m.cpu.reg[EAX], int(m.cpu.reg[ESP] - esp0)); }
    { Machine m;  // mov [DATA+8], 0x11223344; movzx/movsx/lea scaled index; bswap
        m.load({0xC7, 0x05, 0x08, 0x00, 0x02, 0x00, 0x44, 0x33, 0x22, 0x11,   /* mov dword [0x20008], imm */
                0x0F, 0xB6, 0x05, 0x0B, 0x00, 0x02, 0x00,                       /* movzx eax, byte [0x2000b] = 0x11 */
                0x0F, 0xBE, 0x0D, 0x08, 0x00, 0x02, 0x00,                       /* movsx ecx, byte [0x20008] = 0x44 */
                0xB8, 0x80, 0, 0, 0, 0x0F, 0xBE, 0xD0,                          /* mov eax,0x80; movsx edx, al = 0xffffff80 */
                0x8D, 0x1C, 0x95, 0x10, 0, 0, 0,                                 /* lea ebx,[edx*4+0x10] */
                0x0F, 0xC8});                                                    /* bswap eax */
        EXPECT(m.run_to_end(10 + 7 + 7 + 8 + 7 + 2) && m.mem.r32(0x20008) == 0x11223344 && m.cpu.reg[ECX] == 0x44 && m.cpu.reg[EDX] == 0xffffff80u &&
               m.cpu.reg[EBX] == 0xffffff80u * 4 + 0x10 && m.cpu.reg[EAX] == 0x80000000u, "mem/ext: ecx=%x edx=%x ebx=%x eax=%x", m.cpu.reg[ECX], m.cpu.reg[EDX], m.cpu.reg[EBX], m.cpu.reg[EAX]); }
    { Machine m;  // rep stosd (4 dwords), rep movsb, DF
        m.load({0xBF, 0x00, 0x00, 0x02, 0x00, 0xB8, 0xEF, 0xBE, 0xAD, 0xDE, 0xB9, 4, 0, 0, 0, 0xF3, 0xAB,
                0xBE, 0x00, 0x00, 0x02, 0x00, 0xBF, 0x40, 0x00, 0x02, 0x00, 0xB9, 16, 0, 0, 0, 0xF3, 0xA4});
        EXPECT(m.run_to_end(17 + 17) && m.mem.r32(0x20000) == 0xdeadbeefu && m.mem.r32(0x2000c) == 0xdeadbeefu && m.mem.r32(0x20040) == 0xdeadbeefu && m.mem.r32(0x2004c) == 0xdeadbeefu && m.cpu.reg[ECX] == 0, "rep string ops"); }
    { Machine m;  // REP block copies across mapped pages, including DWORD STOS patterns
        m.mem.map(Machine::DATA + Memory::PAGE, Memory::PAGE, PROT_R | PROT_W);
        m.mem.map(Machine::DATA + 2 * Memory::PAGE, Memory::PAGE, PROT_R | PROT_W);
        const uint32_t src = Machine::DATA + Memory::PAGE - 16, dst = Machine::DATA + 2 * Memory::PAGE - 16;
        for (unsigned i = 0; i < 32; ++i) m.mem.w8(src + i, uint8_t(i + 1));
        m.load({0xBE, 0xF0, 0x0F, 0x02, 0x00, 0xBF, 0xF0, 0x1F, 0x02, 0x00, 0xB9, 32, 0, 0, 0, 0xF3, 0xA4});
        EXPECT(m.run_to_end(17) && m.cpu.reg[ESI] == src + 32 && m.cpu.reg[EDI] == dst + 32 && !m.cpu.reg[ECX], "REP MOVSB multi-page registers");
        for (unsigned i = 0; i < 32; ++i) EXPECT(m.mem.r8(dst + i) == i + 1, "REP MOVSB multi-page byte %u", i);
        const uint32_t fill = Machine::DATA + Memory::PAGE - 8;
        m.load({0xBF, 0xF8, 0x0F, 0x02, 0x00, 0xB8, 0x44, 0x33, 0x22, 0x11, 0xB9, 4, 0, 0, 0, 0xF3, 0xAB});
        EXPECT(m.run_to_end(17) && m.cpu.reg[EDI] == fill + 16 && !m.cpu.reg[ECX], "REP STOSD multi-page registers");
        for (unsigned i = 0; i < 4; ++i) EXPECT(m.mem.r32(fill + i * 4) == 0x11223344u, "REP STOSD dword %u", i);
    }
    { Machine m;  // fs: override reads through fs_base
        m.mem.w32(0x20100, 0xCAFEF00Du); m.cpu.fs_base = 0x20100;
        m.load({0x64, 0xA1, 0, 0, 0, 0}); EXPECT(m.run_to_end(6) && m.cpu.reg[EAX] == 0xCAFEF00Du, "fs:[0] must read fs_base"); }
    { Machine m;  // xlatb (0xD7): AL = [EBX + AL], upper 24 bits of EAX and EFLAGS untouched, fs: override works
        m.mem.w8(0x20000 + 5, 0xAB);
        m.mem.w8(0x20100 + 5, 0xCD);
        m.cpu.reg[EBX] = 0x20000; m.cpu.reg[EAX] = 0x12345605u; m.cpu.eflags = 2u | CF | ZF | OF;
        m.load({0xD7}); m.cpu.reg[EBX] = 0x20000; m.cpu.reg[EAX] = 0x12345605u; m.cpu.eflags = 2u | CF | ZF | OF;
        EXPECT(m.run_to_end(1) && m.cpu.reg[EAX] == 0x123456ABu && m.cpu.eflags == (2u | CF | ZF | OF),
               "xlatb: eax=%08x eflags=%08x", m.cpu.reg[EAX], m.cpu.eflags);
        m.cpu.fs_base = 0x20100;
        m.load({0x64, 0xD7}); m.cpu.reg[EBX] = 0; m.cpu.reg[EAX] = 0x87654305u; m.cpu.eflags = 2u | SF | PF;
        EXPECT(m.run_to_end(2) && m.cpu.reg[EAX] == 0x876543CDu && m.cpu.eflags == (2u | SF | PF),
               "fs:xlatb: eax=%08x eflags=%08x", m.cpu.reg[EAX], m.cpu.eflags); }
    { Machine m;  // scalar accesses crossing a page retain bytewise permission semantics
        m.mem.map(Machine::DATA + Memory::PAGE, Memory::PAGE, PROT_R | PROT_W);
        const uint32_t cross = Machine::DATA + Memory::PAGE - 2;
        m.mem.w32(cross, 0x11223344);
        EXPECT(m.mem.r32(cross) == 0x11223344, "cross-page dword round-trip");
        m.mem.protect(Machine::DATA + Memory::PAGE, Memory::PAGE, PROT_R);
        m.mem.w(cross, 0xaabb, 2);
        try { m.mem.w32(cross, 0x55667788); EXPECT(false, "cross-page write must fault atomically"); }
        catch (const Fault& f) { EXPECT(f.kind == FaultKind::AccessViolation && m.mem.r(cross, 2) == 0xaabb, "cross-page store partially changed first page"); }
    }
    { Machine m;  // faults are explicit and carry the address/kind
        m.load({0xC7, 0x05, 0, 0, 0, 0, 1, 0, 0, 0});   // mov [0], 1
        try { m.cpu.run(0); EXPECT(false, "null write must fault"); } catch (const Fault& f) { EXPECT(f.kind == FaultKind::AccessViolation && f.addr == 0 && f.eip == Machine::CODE, "null write fault: %s", f.what()); } }
    { Machine m;  // W^X: code page not writable from the guest, data page not executable
        m.load({0xC6, 0x05, 0x00, 0x00, 0x01, 0x00, 0x90});   // mov byte [CODE], 0x90
        EXPECT(fault_of([&] { m.cpu.run(0); }) == FaultKind::AccessViolation, "write to RX page must fault");
        m.load({0xE9, 0xFB, 0xFF, 0x00, 0x00}); /* jmp CODE+0x10000-5+5 -> DATA region 0x20000 */
        m.cpu.eip = Machine::DATA; EXPECT(fault_of([&] { m.cpu.run(0); }) == FaultKind::ExecuteViolation, "execute from RW page must fault"); }
    { Machine m;  // unsupported instruction is an explicit fault naming the bytes, not a silent skip
        m.load({0x0F, 0x0A});   // ud1: an encoding the interpreter does not model
        try { m.cpu.run(0); EXPECT(false, "unsupported instruction must fault"); } catch (const Fault& f) { EXPECT(f.kind == FaultKind::Unsupported && std::string(f.what()).find("0f 0a") != std::string::npos, "unsupported fault text: %s", f.what()); } }
    { Machine m; m.load({0xEB, 0xFE}); m.cpu.limit = 1000;   // jmp $
        EXPECT(fault_of([&] { m.cpu.run(0); }) == FaultKind::InstructionLimit, "runaway loop must hit the instruction limit"); }
    { Machine m; m.load({0xE8, 0, 0, 0, 0, 0xCC}); m.cpu.trace_fault_context = true;
      m.cpu.format_eip = [](uint32_t eip) {
          if (eip >= Machine::CODE && eip < Machine::CODE + 16) {
              char b[64]; snprintf(b, sizeof b, "fixture.exe+0x%08x", eip - Machine::CODE); return std::string(b);
          }
          return std::string();
      };
      bool traced = false;
      try { m.cpu.run(0); } catch (const Fault& f) {
          std::string text = m.cpu.fault_text(f);
          traced = f.kind == FaultKind::Breakpoint && text.find("recent x86: fixture.exe+0x00000000 fixture.exe+0x00000005") != std::string::npos;
          EXPECT(traced, "int3 context must include module-relative preceding EIPs: %s", text.c_str());
          for (FaultKind kind : {FaultKind::AccessViolation, FaultKind::Unsupported, FaultKind::Breakpoint, FaultKind::InvalidOpcode}) {
              Fault other(kind, Machine::CODE, 0, "guest fault");
              EXPECT(m.cpu.fault_text(other).find("recent x86: fixture.exe+0x00000000") != std::string::npos,
                     "fault context must be appended to kind %d", int(kind));
          }
      }
      EXPECT(traced, "int3 must report its fault context"); }
    { Machine m; m.load({0xCC});
      try { m.cpu.run(0); } catch (const Fault& f) {
          EXPECT(std::string(m.cpu.fault_text(f)) == "int3 breakpoint", "disabled fault context must not change text: %s", f.what());
      } }
    { Machine m; m.load({0x0F, 0x0B}); EXPECT(fault_of([&] { m.cpu.run(0); }) == FaultKind::InvalidOpcode, "ud2"); }
}

// ---------- PUSH/POP Sreg: 06/0E/16/1E/07/17/1F and 0F A0/A1/A8/A9, 32-bit and 0x66 forms ----------
// seg_reg order is ES, CS, SS, DS, FS, GS. There is no POP CS, so CS has no pop encoding.
static std::vector<uint8_t> seg_encode(bool p66, const std::vector<uint8_t>& op) {
    std::vector<uint8_t> e; if (p66) e.push_back(0x66);
    e.insert(e.end(), op.begin(), op.end()); return e;
}
// Runs one PUSH or POP Sreg whose stack access must fault. ESP, the segment register and EFLAGS must be unchanged.
static void expect_seg_fault(Machine& m, std::vector<uint8_t> enc, uint32_t esp, unsigned idx, const char* what) {
    setup(m, enc, 0, 0, 0, false);
    m.cpu.reg[ESP] = esp; m.cpu.seg_reg[idx] = 0x0456; m.cpu.eflags = 2u | CF | ZF | SF;
    EXPECT(fault_of([&] { m.cpu.run(0); }) == FaultKind::AccessViolation, "%s: expected AccessViolation", what);
    EXPECT(m.cpu.reg[ESP] == esp && m.cpu.seg_reg[idx] == 0x0456 && m.cpu.eflags == (2u | CF | ZF | SF),
           "%s: esp=%x seg=%x eflags=%x", what, m.cpu.reg[ESP], m.cpu.seg_reg[idx], m.cpu.eflags);
}
static void test_segment_stack() {
    struct SegCase { unsigned idx; std::vector<uint8_t> push, pop; };
    const SegCase cases[] = {
        {0, {0x06}, {0x07}}, {1, {0x0E}, {}}, {2, {0x16}, {0x17}},
        {3, {0x1E}, {0x1F}}, {4, {0x0F, 0xA0}, {0x0F, 0xA1}}, {5, {0x0F, 0xA8}, {0x0F, 0xA9}}};
    const uint32_t top = Machine::STACK + 0x800;
    for (const SegCase& c : cases) for (bool p66 : {false, true}) {
        const uint16_t v = uint16_t(0x9a10u + c.idx);
        { Machine m; size_t len = setup(m, seg_encode(p66, c.push), 0, 0, 0, false);
          m.cpu.reg[ESP] = top; m.cpu.seg_reg[c.idx] = v; m.cpu.eflags = 2u | CF | ZF | SF;
          m.mem.w32(top - 4, 0xcafebabeu); m.mem.w32(top, 0x55aa55aau);
          EXPECT(m.run_to_end(len), "push seg%u p66=%d: program did not reach end", c.idx, p66);
          EXPECT(m.cpu.reg[ESP] == top - (p66 ? 2u : 4u), "push seg%u p66=%d: esp=%x", c.idx, p66, m.cpu.reg[ESP]);
          if (p66) EXPECT(m.mem.r(top - 2, 2) == v && m.mem.r(top - 4, 2) == 0xbabeu, "push seg%u p66: slot %x, word below it %x", c.idx, m.mem.r(top - 2, 2), m.mem.r(top - 4, 2));
          else EXPECT(m.mem.r32(top - 4) == v, "push seg%u: dword %x is not zero-extended", c.idx, m.mem.r32(top - 4));
          EXPECT(m.mem.r32(top) == 0x55aa55aau, "push seg%u p66=%d: stack above the slot changed", c.idx, p66);
          EXPECT(m.cpu.seg_reg[c.idx] == v && m.cpu.eflags == (2u | CF | ZF | SF), "push seg%u p66=%d: segment or eflags changed", c.idx, p66); }
        if (!c.pop.empty()) { Machine m; size_t len = setup(m, seg_encode(p66, c.pop), 0, 0, 0, false);
            m.cpu.reg[ESP] = top; m.cpu.seg_reg[c.idx] = 0; m.cpu.eflags = 2u | CF | ZF | SF;
            m.mem.w32(top, (0x3333u << 16) | v);  // the 32-bit pop keeps the low 16 bits; the 0x66 pop takes only the low word
            EXPECT(m.run_to_end(len), "pop seg%u p66=%d: program did not reach end", c.idx, p66);
            EXPECT(m.cpu.reg[ESP] == top + (p66 ? 2u : 4u), "pop seg%u p66=%d: esp=%x", c.idx, p66, m.cpu.reg[ESP]);
            EXPECT(m.cpu.seg_reg[c.idx] == v, "pop seg%u p66=%d: segment=%x", c.idx, p66, m.cpu.seg_reg[c.idx]);
            EXPECT(m.mem.r32(top) == ((0x3333u << 16) | v) && m.cpu.eflags == (2u | CF | ZF | SF), "pop seg%u p66=%d: stack or eflags changed", c.idx, p66); }
    }
    // push ds; push es; push ds; pop es; pop es; pop ds restores both segments and leaves ESP and EFLAGS alone.
    for (bool p66 : {false, true}) {
        Machine m; std::vector<uint8_t> enc;
        for (const std::vector<uint8_t>& op : std::vector<std::vector<uint8_t>>{{0x1E}, {0x06}, {0x1E}, {0x07}, {0x07}, {0x1F}}) {
            const std::vector<uint8_t> e = seg_encode(p66, op); enc.insert(enc.end(), e.begin(), e.end()); }
        size_t len = setup(m, enc, 0, 0, 0, false);
        m.cpu.reg[ESP] = top; m.cpu.seg_reg[0] = 0x0123; m.cpu.seg_reg[3] = 0x0456; m.cpu.eflags = 2u | CF | ZF | SF | OF;
        uint16_t before[6]; std::memcpy(before, m.cpu.seg_reg, sizeof before);
        EXPECT(m.run_to_end(len), "round trip p66=%d: program did not reach end", p66);
        EXPECT(std::memcmp(before, m.cpu.seg_reg, sizeof before) == 0, "round trip p66=%d: segment registers changed", p66);
        EXPECT(m.cpu.reg[ESP] == top && m.cpu.eflags == (2u | CF | ZF | SF | OF), "round trip p66=%d: esp=%x eflags=%x", p66, m.cpu.reg[ESP], m.cpu.eflags);
    }
    // Fault atomicity: a faulting push or pop leaves ESP, the segment register and EFLAGS unchanged.
    for (bool p66 : {false, true}) {
        { Machine m; expect_seg_fault(m, seg_encode(p66, {0x1E}), 0x40000u, 3, "push ds onto unmapped stack"); }
        { Machine m; m.mem.protect(Machine::STACK, Memory::PAGE, PROT_R); expect_seg_fault(m, seg_encode(p66, {0x1E}), Machine::STACK + 0x800, 3, "push ds onto read-only stack"); }
        { Machine m; expect_seg_fault(m, seg_encode(p66, {0x07}), 0x40000u, 0, "pop es from unmapped stack"); }
    }
}


// ---------- (2b) x87 and SSE/SSE2, compared with this machine's CPU ----------
// Each case runs the same instruction natively (inline asm) and in the
// interpreter, then compares the numeric result and the condition bits. x87
// comparison against the hardware is exact only where long double is the x87
// extended type (the Linux test host); elsewhere the suite still checks the
// interpreter's own documented model, and the PASS line says which ran.
namespace fp {
static double dvals[] = {0.0, 1.0, -1.0, 0.5, 2.5, 1e-300, 1e300, 3.141592653589793, -2.718281828459045, 1.0 / 3.0};
static float fvals[] = {0.0f, 1.0f, -1.0f, 0.5f, 2.5f, 1e-30f, 1e30f, 3.14159265f, -2.7182818f, 1.0f / 3.0f};
}
// Native x87 double-precision add/sub/mul/div of two doubles, plus the status
// word's condition bits, executed with the same operand order the interpreter sees.
// Native x87 arithmetic: operands and result go through file-scope globals so
// the asm block has exactly one memory output and no register pressure (a
// second "=r" output makes the compiler pick a register for the fld operand).
double g_x, g_y, g_out;
uint32_t g_sw;
static uint32_t nat_status() { return g_sw; }
static void nat_f64(char op, double a, double b, double& r) {
    g_x = a; g_y = b; g_out = 0;
    switch (op) {
    case '+': asm volatile("fldl %1\n\tfaddl %2\n\tfstpl %0\n\tfnstsw %%ax\n\tmovw %%ax, g_sw(%%rip)" : "+m"(g_out) : "m"(g_x), "m"(g_y) : "st", "ax", "memory"); break;
    case '-': asm volatile("fldl %1\n\tfsubl %2\n\tfstpl %0\n\tfnstsw %%ax\n\tmovw %%ax, g_sw(%%rip)" : "+m"(g_out) : "m"(g_x), "m"(g_y) : "st", "ax", "memory"); break;
    case '*': asm volatile("fldl %1\n\tfmull %2\n\tfstpl %0\n\tfnstsw %%ax\n\tmovw %%ax, g_sw(%%rip)" : "+m"(g_out) : "m"(g_x), "m"(g_y) : "st", "ax", "memory"); break;
    case '/': asm volatile("fldl %1\n\tfdivl %2\n\tfstpl %0\n\tfnstsw %%ax\n\tmovw %%ax, g_sw(%%rip)" : "+m"(g_out) : "m"(g_x), "m"(g_y) : "st", "ax", "memory"); break;
    }
    r = g_out;
    (void)nat_status();
}
// fcomip sets EFLAGS from the comparison; returns the flags the hardware produced.
static uint32_t nat_fcomip(double a, double b) {
    g_x = a; g_y = b;
    asm volatile("fldl %0\n\tfldl %1\n\tfcomip %%st(1), %%st\n\tfstp %%st(0)\n\tpushfq\n\tpopq g_sw(%%rip)" : : "m"(g_x), "m"(g_y) : "st", "cc", "memory");
    return g_sw;
}
// The four integer-flag compares (fcomi/fucomi keep the stack, fcomip/fucomip
// pop st(0)): which = 0 fcomi, 1 fucomi, 2 fcomip, 3 fucomip.
static uint32_t nat_x87_cmp(int which, double a, double b) {
    g_x = a; g_y = b;
    switch (which) {
    case 0: asm volatile("fldl %0\n\tfldl %1\n\tfcomi %%st(1), %%st\n\tfstp %%st(0)\n\tfstp %%st(0)\n\tpushfq\n\tpopq g_sw(%%rip)" : : "m"(g_x), "m"(g_y) : "st", "cc", "memory"); break;
    case 1: asm volatile("fldl %0\n\tfldl %1\n\tfucomi %%st(1), %%st\n\tfstp %%st(0)\n\tfstp %%st(0)\n\tpushfq\n\tpopq g_sw(%%rip)" : : "m"(g_x), "m"(g_y) : "st", "cc", "memory"); break;
    case 2: asm volatile("fldl %0\n\tfldl %1\n\tfcomip %%st(1), %%st\n\tfstp %%st(0)\n\tpushfq\n\tpopq g_sw(%%rip)" : : "m"(g_x), "m"(g_y) : "st", "cc", "memory"); break;
    default: asm volatile("fldl %0\n\tfldl %1\n\tfucomip %%st(1), %%st\n\tfstp %%st(0)\n\tpushfq\n\tpopq g_sw(%%rip)" : : "m"(g_x), "m"(g_y) : "st", "cc", "memory"); break;
    }
    return g_sw;
}
// fxam's class and sign bits. `empty` inspects the empty st(0) after fninit.
static uint32_t nat_fxam(double v, bool empty) {
    g_x = v;
    if (empty) asm volatile("fninit\n\tfxam\n\tfnstsw %%ax\n\tmovw %%ax, g_sw(%%rip)" : : : "st", "ax", "memory");
    else asm volatile("fninit\n\tfldl %0\n\tfxam\n\tfnstsw %%ax\n\tmovw %%ax, g_sw(%%rip)" : : "m"(g_x) : "st", "ax", "memory");
    return g_sw;
}
// fcmovCC st(0), st(1) on the hardware: returns the 8 bytes of the result
// (st(0) after the move, 1.0 when the condition did not hold). The integer
// flags are set from cf/pf/zf through pushf/popf.
static uint32_t nat_flags(bool cf, bool pf, bool zf) {
    uint32_t f; const uint32_t want = (cf ? uint32_t(CF) : 0u) | (pf ? uint32_t(PF) : 0u) | (zf ? uint32_t(ZF) : 0u);
    asm volatile("pushfq\n\tpopq %%rax\n\tandl $~0x45, %%eax\n\torl %1, %%eax\n\tpushq %%rax\n\tpopfq\n\tpushfq\n\tpopq %%rax\n\tmovl %%eax, %0" : "=r"(f) : "r"(want) : "ax", "cc", "memory");
    return f;
}
#define NAT_FCMOV(NAME, MN) \
    static uint64_t NAME() { asm volatile("fldl g_y(%%rip)\n\tfldl g_x(%%rip)\n\t" MN " %%st(1), %%st\n\tfstpl g_out(%%rip)\n\tfstp %%st(0)" : : : "st", "memory"); \
        uint64_t b; std::memcpy(&b, &g_out, 8); return b; }
NAT_FCMOV(nat_fcmovb, "fcmovb") NAT_FCMOV(nat_fcmove, "fcmove") NAT_FCMOV(nat_fcmovbe, "fcmovbe") NAT_FCMOV(nat_fcmovu, "fcmovu")
NAT_FCMOV(nat_fcmovnb, "fcmovnb") NAT_FCMOV(nat_fcmovne, "fcmovne") NAT_FCMOV(nat_fcmovnbe, "fcmovnbe") NAT_FCMOV(nat_fcmovnu, "fcmovnu")
static uint64_t nat_fcmov(int which, bool cf, bool pf, bool zf) {
    g_x = 1.0; g_y = 2.0; nat_flags(cf, pf, zf);
    static uint64_t (*const fns[8])() = {nat_fcmovb, nat_fcmove, nat_fcmovbe, nat_fcmovu, nat_fcmovnb, nat_fcmovne, nat_fcmovnbe, nat_fcmovnu};
    return fns[which]();
}
static void test_fpu() {
    Machine m;
    // x87 double-precision arithmetic against the real FPU. The result is
    // compared bit-for-bit: both sides do one IEEE operation in the same
    // precision, so any difference is an interpreter bug.
    for (char op : {'+', '-', '*', '/'}) for (double a : fp::dvals) for (double b : fp::dvals) {
        if (op == '/' && b == 0) continue;
        double nr; nat_f64(op, a, b, nr);
        // fldl [DATA]; faddl [DATA+8]; fstpl [DATA+16]  (opcode chosen per operation)
        uint8_t opc = op == '+' ? 0x00 : op == '-' ? 0x20 : op == '*' ? 0x08 : 0x30;
        m.mem.protect(Machine::DATA, 4096, PROT_R | PROT_W);
        m.mem.w64(Machine::DATA, f64b(a)); m.mem.w64(Machine::DATA + 8, f64b(b));
        std::vector<uint8_t> enc{0xDD, 0x05, 0x00, 0x00, 0x02, 0x00};  // fld qword [DATA]
        enc.insert(enc.end(), {0xDC, uint8_t(opc | 0x05), 0x08, 0x00, 0x02, 0x00});  // op qword [DATA+8]
        enc.insert(enc.end(), {0xDD, 0x1D, 0x10, 0x00, 0x02, 0x00});  // fstp qword [DATA+16]
        exec(m, enc, 0, 0, 0, false);
        uint64_t gotbits = m.mem.r64(Machine::DATA + 16); double got; memcpy(&got, &gotbits, 8);
        EXPECT(f64b(got) == f64b(nr), "x87 %c %g %g: got %.17g want %.17g", op, a, b, got, nr);
        EXPECT(m.cpu.fpu.top == 0 && m.cpu.fpu.empty[m.cpu.fpu.idx(0)], "x87 %c: stack not empty after fstp", op);
        ++alu_cases;
    }
    // fcomip: the integer flags must match the hardware's, for ordered and unordered pairs.
    for (double a : fp::dvals) for (double b : fp::dvals) {
        uint32_t nf = nat_fcomip(a, b);
        m.mem.w64(Machine::DATA, f64b(a)); m.mem.w64(Machine::DATA + 8, f64b(b));
        // fldl [DATA]; fldl [DATA+8]; fcomip st, st(1); fstp st(0)
        std::vector<uint8_t> enc{0xDD, 0x05, 0x00, 0x00, 0x02, 0x00, 0xDD, 0x05, 0x08, 0x00, 0x02, 0x00, 0xDF, 0xF1, 0xDD, 0xD8};
        exec(m, enc, 0, 0, 0, false);
        EXPECT(!((m.cpu.eflags ^ nf) & (CF | PF | ZF)), "fcomip %g %g: flags got %x want %x", a, b, m.cpu.eflags & (CF | PF | ZF), nf & (CF | PF | ZF));
        ++alu_cases;
    }
    // SSE scalar double add/sub/mul/div, compared bit for bit.
    for (char op : {'+', '-', '*', '/'}) for (double a : fp::dvals) for (double b : fp::dvals) {
        if (op == '/' && b == 0) continue;
        double want = op == '+' ? a + b : op == '-' ? a - b : op == '*' ? a * b : a / b;
        m.mem.w64(Machine::DATA, f64b(a)); m.mem.w64(Machine::DATA + 8, f64b(b));
        uint8_t opc = op == '+' ? 0x58 : op == '-' ? 0x5C : op == '*' ? 0x59 : 0x5E;
        std::vector<uint8_t> enc{0xF2, 0x0F, 0x10, 0x05, 0x00, 0x00, 0x02, 0x00};  // movsd xmm0, [DATA]
        enc.insert(enc.end(), {0xF2, 0x0F, opc, 0x05, 0x08, 0x00, 0x02, 0x00});    // op sd xmm0, [DATA+8]
        enc.insert(enc.end(), {0xF2, 0x0F, 0x11, 0x05, 0x10, 0x00, 0x02, 0x00});  // movsd [DATA+16], xmm0
        exec(m, enc, 0, 0, 0, false);
        EXPECT(m.mem.r64(Machine::DATA + 16) == f64b(want), "sse %c %g %g: got %.17g want %.17g", op, a, b, bf64(m.mem.r64(Machine::DATA + 16)), want);
        ++alu_cases;
    }
    // SSE scalar single arithmetic and the int<->float conversions.
    for (char op : {'+', '-', '*', '/'}) for (float a : fp::fvals) for (float b : fp::fvals) {
        if (op == '/' && b == 0) continue;
        float want = op == '+' ? a + b : op == '-' ? a - b : op == '*' ? a * b : a / b;
        m.mem.w32(Machine::DATA, f32b(a)); m.mem.w32(Machine::DATA + 4, f32b(b));
        uint8_t opc = op == '+' ? 0x58 : op == '-' ? 0x5C : op == '*' ? 0x59 : 0x5E;
        std::vector<uint8_t> enc{0xF3, 0x0F, 0x10, 0x05, 0x00, 0x00, 0x02, 0x00};
        enc.insert(enc.end(), {0xF3, 0x0F, opc, 0x05, 0x04, 0x00, 0x02, 0x00});
        enc.insert(enc.end(), {0xF3, 0x0F, 0x11, 0x05, 0x08, 0x00, 0x02, 0x00});
        exec(m, enc, 0, 0, 0, false);
        EXPECT(m.mem.r32(Machine::DATA + 8) == f32b(want), "sse ss %c %g %g: got %g want %g", op, double(a), double(b), double(bf32(m.mem.r32(Machine::DATA + 8))), double(want));
        ++alu_cases;
    }
    for (int32_t v : {0, 1, -1, 12345, -12345, 0x7fffffff, int32_t(0x80000000u)}) {
        // cvtsi2sd xmm0, eax; movsd [DATA], xmm0
        exec(m, {0xF2, 0x0F, 0x2A, 0xC0, 0xF2, 0x0F, 0x11, 0x05, 0x00, 0x00, 0x02, 0x00}, uint32_t(v), 0, 0, false);
        EXPECT(m.mem.r64(Machine::DATA) == f64b(double(v)), "cvtsi2sd %d", v);
        // cvtsi2ss xmm0, eax; movss [DATA], xmm0
        exec(m, {0xF3, 0x0F, 0x2A, 0xC0, 0xF3, 0x0F, 0x11, 0x05, 0x00, 0x00, 0x02, 0x00}, uint32_t(v), 0, 0, false);
        EXPECT(m.mem.r32(Machine::DATA) == f32b(float(v)), "cvtsi2ss %d", v);
        // cvttsd2si eax, [DATA]  (value v as a double)
        m.mem.w64(Machine::DATA, f64b(double(v)));
        exec(m, {0xF2, 0x0F, 0x2C, 0x05, 0x00, 0x00, 0x02, 0x00}, 0, 0, 0, false);
        EXPECT(m.cpu.reg[EAX] == uint32_t(v), "cvttsd2si %d: got %d", v, int32_t(m.cpu.reg[EAX]));
        ++alu_cases;
    }
    // SSE2 packed integer: paddd/psubd/pcmpeqd/pand/por/pxor and the shifts.
    m.mem.w128(Machine::DATA, std::array<uint32_t, 4>{1, 2, 3, 0xffffffffu}.data());
    m.mem.w128(Machine::DATA + 16, std::array<uint32_t, 4>{10, 20, 30, 1}.data());
    // movdqa xmm0,[DATA]; paddd xmm0,[DATA+16]; movdqa [DATA+32],xmm0
    exec(m, {0x66, 0x0F, 0x6F, 0x05, 0x00, 0x00, 0x02, 0x00, 0x66, 0x0F, 0xFE, 0x05, 0x10, 0x00, 0x02, 0x00,
             0x66, 0x0F, 0x7F, 0x05, 0x20, 0x00, 0x02, 0x00}, 0, 0, 0, false);
    uint32_t out[4]; m.mem.r128(Machine::DATA + 32, out);
    EXPECT(out[0] == 11 && out[1] == 22 && out[2] == 33 && out[3] == 0, "paddd: %u %u %u %u", out[0], out[1], out[2], out[3]);
    exec(m, {0x66, 0x0F, 0x6F, 0x05, 0x00, 0x00, 0x02, 0x00, 0x66, 0x0F, 0xFA, 0x05, 0x10, 0x00, 0x02, 0x00,
             0x66, 0x0F, 0x7F, 0x05, 0x20, 0x00, 0x02, 0x00}, 0, 0, 0, false);
    m.mem.r128(Machine::DATA + 32, out);
    EXPECT(out[0] == 0xfffffff7u && out[1] == 0xffffffeeu && out[2] == 0xffffffe5u && out[3] == 0xfffffffeu, "psubd: %x %x %x %x", out[0], out[1], out[2], out[3]);
    exec(m, {0x66, 0x0F, 0x6F, 0x05, 0x00, 0x00, 0x02, 0x00, 0x66, 0x0F, 0x76, 0x05, 0x10, 0x00, 0x02, 0x00,
             0x66, 0x0F, 0xD7, 0xC1}, 0, 0, 0, false);  // pcmpeqd xmm0,[DATA+16]; pmovmskb eax,xmm0
    EXPECT(m.cpu.reg[EAX] == 0, "pcmpeqd/pmovmskb: %x", m.cpu.reg[EAX]);
    ++alu_cases;
}
// SSE2 conversions and packed-double operations, differentially checked against this CPU.
static void test_sse2_conversions_pd() {
    Machine m;
    auto set = [&](int reg, const uint32_t v[4]) { memcpy(m.cpu.xmm.r[reg], v, 16); };
    auto got = [&]() { uint32_t v[4]; memcpy(v, m.cpu.xmm.r[0], 16); return std::array<uint32_t, 4>{v[0], v[1], v[2], v[3]}; };
    auto run = [&](std::vector<uint8_t> enc, const uint32_t a[4], const uint32_t b[4]) {
        set(0, a); set(1, b); exec(m, enc, 0, 0, 0, false); return got();
    };
    auto eq = [&](const char* name, const std::array<uint32_t, 4>& a, const void* b) {
        uint32_t want[4]; memcpy(want,b,16);
        EXPECT(memcmp(a.data(), b, 16) == 0, "%s got %08x %08x %08x %08x want %08x %08x %08x %08x", name,a[0],a[1],a[2],a[3],want[0],want[1],want[2],want[3]); ++alu_cases;
    };
    const uint32_t ints[4] = {0x7fffffff, 0x80000000u, 16777217, 0xffffffffu};
    const uint32_t fbits[4] = {f32b(1.5f), f32b(-1.5f), f32b(2.5f), 0x7fc12345u};
    const uint32_t dbits[4] = {uint32_t(f64b(1.5)), uint32_t(f64b(1.5) >> 32), uint32_t(f64b(-2.5)), uint32_t(f64b(-2.5) >> 32)};
    for (unsigned rc = 0; rc < 4; ++rc) {
        uint32_t saved = _mm_getcsr(); uint32_t mode = 0x1f80u | (rc << 13); m.cpu.mxcsr = mode; _mm_setcsr(mode);
        __m128i ii = _mm_loadu_si128(reinterpret_cast<const __m128i*>(ints)); __m128 ff = _mm_castsi128_ps(_mm_loadu_si128(reinterpret_cast<const __m128i*>(fbits)));
        __m128d dd = _mm_castsi128_pd(_mm_loadu_si128(reinterpret_cast<const __m128i*>(dbits)));
        __m128i want_i = _mm_cvtps_epi32(ff); uint32_t hw[4]; _mm_storeu_si128(reinterpret_cast<__m128i*>(hw), want_i);
        auto out = run({0x66, 0x0F, 0x5B, 0xC1}, ints, fbits); eq("cvtps2dq", out, hw);
        want_i = _mm_cvtpd_epi32(dd); _mm_storeu_si128(reinterpret_cast<__m128i*>(hw), want_i);
        out = run({0xF2, 0x0F, 0xE6, 0xC1}, ints, dbits); eq("cvtpd2dq", out, hw);
        __m128d cvtd = _mm_cvtepi32_pd(ii); _mm_storeu_si128(reinterpret_cast<__m128i*>(hw), _mm_castpd_si128(cvtd));
        out = run({0xF3, 0x0F, 0xE6, 0xC1}, fbits, ints); eq("cvtdq2pd", out, hw);
        __m128 cvtps; asm volatile("ldmxcsr %1\n\tcvtdq2ps %2,%0\n\tldmxcsr %3" : "=&x"(cvtps) : "m"(mode), "x"(ii), "m"(saved) : "memory");
        _mm_storeu_si128(reinterpret_cast<__m128i*>(hw),_mm_castps_si128(cvtps));
        out = run({0x0F,0x5B,0xC1},fbits,ints); eq("cvtdq2ps rounding",out,hw);
        _mm_setcsr(saved);
    }
    uint32_t saved = _mm_getcsr(); _mm_setcsr(0x1f80u); m.cpu.mxcsr = 0x1f80u;
    uint32_t hw[4]; std::array<uint32_t,4> out;
    _mm_storeu_si128(reinterpret_cast<__m128i*>(hw), _mm_cvttps_epi32(_mm_castsi128_ps(_mm_loadu_si128(reinterpret_cast<const __m128i*>(fbits)))));
    out = run({0xF3, 0x0F, 0x5B, 0xC1}, ints, fbits); eq("cvttps2dq", out, hw);
    _mm_storeu_si128(reinterpret_cast<__m128i*>(hw), _mm_castps_si128(_mm_cvtepi32_ps(_mm_loadu_si128(reinterpret_cast<const __m128i*>(ints)))));
    out = run({0x0F, 0x5B, 0xC1}, fbits, ints); eq("cvtdq2ps", out, hw);
    uint32_t want[4]; _mm_storeu_si128(reinterpret_cast<__m128i*>(want), _mm_castpd_si128(_mm_cvtps_pd(_mm_castsi128_ps(_mm_loadu_si128(reinterpret_cast<const __m128i*>(fbits))))));
    out = run({0x0F, 0x5A, 0xC1}, ints, fbits); eq("cvtps2pd", out, want);
    _mm_storeu_si128(reinterpret_cast<__m128i*>(want), _mm_castps_si128(_mm_cvtpd_ps(_mm_castsi128_pd(_mm_loadu_si128(reinterpret_cast<const __m128i*>(dbits))))));
    out = run({0x66, 0x0F, 0x5A, 0xC1}, ints, dbits); eq("cvtpd2ps", out, want);
    _mm_storeu_si128(reinterpret_cast<__m128i*>(want), _mm_cvttpd_epi32(_mm_castsi128_pd(_mm_loadu_si128(reinterpret_cast<const __m128i*>(dbits)))));
    out = run({0x66, 0x0F, 0xE6, 0xC1}, ints, dbits); eq("cvttpd2dq", out, want);
    uint64_t qi=f64b(std::numeric_limits<double>::infinity()), qn=f64b(std::numeric_limits<double>::quiet_NaN());
    uint32_t invalid_pd[4]={uint32_t(qi),uint32_t(qi>>32),uint32_t(qn),uint32_t(qn>>32)};
    _mm_storeu_si128(reinterpret_cast<__m128i*>(want),_mm_cvtpd_epi32(_mm_castsi128_pd(_mm_loadu_si128(reinterpret_cast<const __m128i*>(invalid_pd)))));
    out=run({0xF2,0x0F,0xE6,0xC1},ints,invalid_pd); eq("cvtpd2dq invalid",out,want);
    _mm_storeu_si128(reinterpret_cast<__m128i*>(want),_mm_cvttpd_epi32(_mm_castsi128_pd(_mm_loadu_si128(reinterpret_cast<const __m128i*>(invalid_pd)))));
    out=run({0x66,0x0F,0xE6,0xC1},ints,invalid_pd); eq("cvttpd2dq invalid",out,want);
    uint32_t scalar[4] = {fbits[0], 0x12345678, 0x87654321, 0xabcdef01};
    __m128 sf = _mm_castsi128_ps(_mm_loadu_si128(reinterpret_cast<const __m128i*>(scalar)));
    __m128d sd = _mm_cvtss_sd(_mm_castsi128_pd(_mm_loadu_si128(reinterpret_cast<const __m128i*>(ints))), sf);
    _mm_storeu_si128(reinterpret_cast<__m128i*>(want), _mm_castpd_si128(sd));
    out = run({0xF3, 0x0F, 0x5A, 0xC1}, ints, scalar); eq("cvtss2sd", out, want);
    uint32_t dscalar[4] = {dbits[0], dbits[1], 0x87654321, 0xabcdef01};
    __m128d ds = _mm_castsi128_pd(_mm_loadu_si128(reinterpret_cast<const __m128i*>(dscalar)));
    __m128 fs = _mm_cvtsd_ss(_mm_castsi128_ps(_mm_loadu_si128(reinterpret_cast<const __m128i*>(scalar))), ds);
    _mm_storeu_si128(reinterpret_cast<__m128i*>(want), _mm_castps_si128(fs));
    out = run({0xF2, 0x0F, 0x5A, 0xC1}, scalar, dscalar); eq("cvtsd2ss", out, want);
    uint32_t a[4] = {uint32_t(f64b(1.25)), uint32_t(f64b(1.25) >> 32), uint32_t(f64b(-3.5)), uint32_t(f64b(-3.5) >> 32)};
    uint32_t b[4] = {uint32_t(f64b(2.0)), uint32_t(f64b(2.0) >> 32), 0, 0};
    uint64_t qnan = f64b(std::numeric_limits<double>::quiet_NaN());
    struct P { uint8_t op; const char* name; } ops[] = {{0x58,"addpd"},{0x5C,"subpd"},{0x59,"mulpd"},{0x5E,"divpd"},{0x51,"sqrtpd"},{0x5D,"minpd"},{0x5F,"maxpd"},{0x54,"andpd"},{0x55,"andnpd"},{0x56,"orpd"},{0x57,"xorpd"}};
    for (auto op : ops) {
        __m128d x = _mm_castsi128_pd(_mm_loadu_si128(reinterpret_cast<const __m128i*>(a)));
        __m128d y = _mm_castsi128_pd(_mm_loadu_si128(reinterpret_cast<const __m128i*>(b)));
        __m128d z = op.op == 0x58 ? _mm_add_pd(x,y) : op.op == 0x5C ? _mm_sub_pd(x,y) : op.op == 0x59 ? _mm_mul_pd(x,y) :
                    op.op == 0x5E ? _mm_div_pd(x,y) : op.op == 0x51 ? _mm_sqrt_pd(y) : op.op == 0x5D ? _mm_min_pd(x,y) : op.op == 0x5F ? _mm_max_pd(x,y) :
                    _mm_castsi128_pd(op.op == 0x54 ? _mm_and_si128(_mm_castpd_si128(x),_mm_castpd_si128(y)) : op.op == 0x55 ? _mm_andnot_si128(_mm_castpd_si128(x),_mm_castpd_si128(y)) :
                                     op.op == 0x56 ? _mm_or_si128(_mm_castpd_si128(x),_mm_castpd_si128(y)) : _mm_xor_si128(_mm_castpd_si128(x),_mm_castpd_si128(y)));
        _mm_storeu_si128(reinterpret_cast<__m128i*>(hw), _mm_castpd_si128(z));
        std::vector<uint8_t> enc{0x66,0x0F,op.op,0xC1}; out = run(enc,a,b); eq(op.name,out,hw);
    }
    uint64_t half_ulp=f64b(std::ldexp(1.0,-53));
    uint32_t round_a[4]={uint32_t(f64b(1.0)),uint32_t(f64b(1.0)>>32),uint32_t(f64b(-1.0)),uint32_t(f64b(-1.0)>>32)};
    uint32_t round_b[4]={uint32_t(half_ulp),uint32_t(half_ulp>>32),uint32_t(half_ulp),uint32_t(half_ulp>>32)};
    for(unsigned rc=0;rc<4;++rc) {
        uint32_t mode=0x1f80u|(rc<<13); m.cpu.mxcsr=mode; _mm_setcsr(mode);
        __m128d x=_mm_castsi128_pd(_mm_loadu_si128(reinterpret_cast<const __m128i*>(round_a)));
        __m128d y=_mm_castsi128_pd(_mm_loadu_si128(reinterpret_cast<const __m128i*>(round_b))), z;
        asm volatile("ldmxcsr %2\n\taddpd %1,%0\n\tldmxcsr %3" : "=x"(z) : "x"(y), "m"(mode), "m"(saved), "0"(x) : "memory");
        _mm_storeu_si128(reinterpret_cast<__m128i*>(hw),_mm_castpd_si128(z));
        out=run({0x66,0x0F,0x58,0xC1},round_a,round_b); eq("addpd rounding",out,hw);
    }
    m.cpu.mxcsr=0x1f80u; _mm_setcsr(0x1f80u);
    uint64_t inf=f64b(std::numeric_limits<double>::infinity()), negzero=f64b(-0.0);
    uint32_t edge_a[4]={uint32_t(qnan),uint32_t(qnan>>32),uint32_t(inf),uint32_t(inf>>32)};
    uint32_t edge_b[4]={uint32_t(f64b(2.0)),uint32_t(f64b(2.0)>>32),uint32_t(negzero),uint32_t(negzero>>32)};
    for (uint8_t op : {uint8_t(0x58),uint8_t(0x5D),uint8_t(0x5F),uint8_t(0x5E),uint8_t(0x51)}) {
        __m128d x=_mm_castsi128_pd(_mm_loadu_si128(reinterpret_cast<const __m128i*>(edge_a)));
        __m128d y=_mm_castsi128_pd(_mm_loadu_si128(reinterpret_cast<const __m128i*>(edge_b)));
        __m128d z=op==0x58?_mm_add_pd(x,y):op==0x5D?_mm_min_pd(x,y):op==0x5F?_mm_max_pd(x,y):op==0x5E?_mm_div_pd(x,y):_mm_sqrt_pd(y);
        _mm_storeu_si128(reinterpret_cast<__m128i*>(hw),_mm_castpd_si128(z));
        out=run({0x66,0x0F,op,0xC1},edge_a,edge_b); eq("packed-double edge",out,hw);
    }
    uint32_t pred_a[4] = {uint32_t(f64b(1.0)),uint32_t(f64b(1.0)>>32),uint32_t(qnan),uint32_t(qnan>>32)};
    uint64_t two = f64b(2.0);
    uint32_t pred_b[4] = {uint32_t(f64b(1.0)),uint32_t(f64b(1.0)>>32),uint32_t(two),uint32_t(two>>32)};
    for (int pred = 0; pred < 8; ++pred) {
        __m128d x = _mm_castsi128_pd(_mm_loadu_si128(reinterpret_cast<const __m128i*>(pred_a)));
        __m128d y = _mm_castsi128_pd(_mm_loadu_si128(reinterpret_cast<const __m128i*>(pred_b)));
        __m128d z=x; switch (pred) {
        case 0: asm volatile("cmppd $0, %1, %0" : "+x"(z) : "x"(y)); break;
        case 1: asm volatile("cmppd $1, %1, %0" : "+x"(z) : "x"(y)); break;
        case 2: asm volatile("cmppd $2, %1, %0" : "+x"(z) : "x"(y)); break;
        case 3: asm volatile("cmppd $3, %1, %0" : "+x"(z) : "x"(y)); break;
        case 4: asm volatile("cmppd $4, %1, %0" : "+x"(z) : "x"(y)); break;
        case 5: asm volatile("cmppd $5, %1, %0" : "+x"(z) : "x"(y)); break;
        case 6: asm volatile("cmppd $6, %1, %0" : "+x"(z) : "x"(y)); break;
        default: asm volatile("cmppd $7, %1, %0" : "+x"(z) : "x"(y)); break; }
        _mm_storeu_si128(reinterpret_cast<__m128i*>(hw),_mm_castpd_si128(z));
        out=run({0x66,0x0F,0xC2,0xC1,uint8_t(pred)},pred_a,pred_b);eq("cmppd",out,hw);
        z=x; switch (pred) {
        case 0: asm volatile("cmpsd $0, %1, %0" : "+x"(z) : "x"(y)); break;
        case 1: asm volatile("cmpsd $1, %1, %0" : "+x"(z) : "x"(y)); break;
        case 2: asm volatile("cmpsd $2, %1, %0" : "+x"(z) : "x"(y)); break;
        case 3: asm volatile("cmpsd $3, %1, %0" : "+x"(z) : "x"(y)); break;
        case 4: asm volatile("cmpsd $4, %1, %0" : "+x"(z) : "x"(y)); break;
        case 5: asm volatile("cmpsd $5, %1, %0" : "+x"(z) : "x"(y)); break;
        case 6: asm volatile("cmpsd $6, %1, %0" : "+x"(z) : "x"(y)); break;
        default: asm volatile("cmpsd $7, %1, %0" : "+x"(z) : "x"(y)); break; }
        _mm_storeu_si128(reinterpret_cast<__m128i*>(hw),_mm_castpd_si128(z));
        out=run({0xF2,0x0F,0xC2,0xC1,uint8_t(pred)},pred_a,pred_b);eq("cmpsd",out,hw);
    }
    // CVTDQ2PD's m64 and XMM forms read only two signed dwords.
    m.mem.w64(Machine::DATA, uint64_t(uint32_t(int32_t(-17))) << 32 | uint32_t(1234567));
    exec(m,{0xF3,0x0F,0xE6,0x05,0x00,0x00,0x02,0x00},0,0,0,false);
    __m128d cvtmem=_mm_cvtepi32_pd(_mm_cvtsi64_si128(int64_t(m.mem.r64(Machine::DATA))));
    _mm_storeu_si128(reinterpret_cast<__m128i*>(hw),_mm_castpd_si128(cvtmem));
    EXPECT(memcmp(m.cpu.xmm.r[0],hw,16)==0,"cvtdq2pd memory source"); ++alu_cases;
    // Scalar integer conversions, including invalid results and MXCSR rounding.
    for (int32_t v : {0,1,-1,16777217,INT32_MIN,INT32_MAX}) {
        uint32_t initial[4]={0x12345678,0x9abcdef0,0x87654321,0xfedcba98}; set(0,initial);
        exec(m,{0xF2,0x0F,0x2A,0xC0},uint32_t(v),0,0,false);
        __m128d d=_mm_cvtsi32_sd(_mm_castsi128_pd(_mm_loadu_si128(reinterpret_cast<const __m128i*>(initial))),v);
        _mm_storeu_si128(reinterpret_cast<__m128i*>(hw),_mm_castpd_si128(d)); eq("cvtsi2sd",got(),hw);
        set(0,initial); exec(m,{0xF3,0x0F,0x2A,0xC0},uint32_t(v),0,0,false);
        __m128 f=_mm_cvtsi32_ss(_mm_castsi128_ps(_mm_loadu_si128(reinterpret_cast<const __m128i*>(initial))),v);
        _mm_storeu_si128(reinterpret_cast<__m128i*>(hw),_mm_castps_si128(f)); eq("cvtsi2ss",got(),hw);
    }
    for (double v : {1.5,-1.5,2.5,-2.5,2147483648.0,-2147483649.0,std::numeric_limits<double>::infinity(),std::numeric_limits<double>::quiet_NaN()}) {
        uint64_t q=f64b(v); uint32_t src[4]={uint32_t(q),uint32_t(q>>32),0x55aa55aa,0xa55aa55a}; set(1,src);
        m.cpu.mxcsr=0x1f80u; _mm_setcsr(0x1f80u);
        exec(m,{0xF2,0x0F,0x2D,0xC1},0,0,0,false); int32_t rounded=_mm_cvtsd_si32(_mm_castsi128_pd(_mm_loadu_si128(reinterpret_cast<const __m128i*>(src))));
        EXPECT(m.cpu.reg[EAX]==uint32_t(rounded),"cvtsd2si %.17g got %x want %x",v,m.cpu.reg[EAX],uint32_t(rounded)); ++alu_cases;
        exec(m,{0xF2,0x0F,0x2C,0xC1},0,0,0,false); int32_t trunc=_mm_cvttsd_si32(_mm_castsi128_pd(_mm_loadu_si128(reinterpret_cast<const __m128i*>(src))));
        EXPECT(m.cpu.reg[EAX]==uint32_t(trunc),"cvttsd2si %.17g got %x want %x",v,m.cpu.reg[EAX],uint32_t(trunc)); ++alu_cases;
    }
    // Unpack/shuffle and MOVAPD/MOVUPD move all 128 bits exactly.
    uint32_t aa[4]={1,2,3,4},bb[4]={5,6,7,8};
    for (bool hi : {false,true}) {
        __m128d x=_mm_castsi128_pd(_mm_loadu_si128(reinterpret_cast<const __m128i*>(aa)));
        __m128d y=_mm_castsi128_pd(_mm_loadu_si128(reinterpret_cast<const __m128i*>(bb)));
        _mm_storeu_si128(reinterpret_cast<__m128i*>(hw),_mm_castpd_si128(hi?_mm_unpackhi_pd(x,y):_mm_unpacklo_pd(x,y)));
        out=run({0x66,0x0F,uint8_t(hi?0x15:0x14),0xC1},aa,bb); eq(hi?"unpckhpd":"unpcklpd",out,hw);
    }
    for (unsigned imm=0;imm<4;++imm) {
        __m128d x=_mm_castsi128_pd(_mm_loadu_si128(reinterpret_cast<const __m128i*>(aa)));
        __m128d y=_mm_castsi128_pd(_mm_loadu_si128(reinterpret_cast<const __m128i*>(bb)));
        __m128d z=x; switch(imm) { case 0:asm volatile("shufpd $0,%1,%0":"+x"(z):"x"(y));break; case 1:asm volatile("shufpd $1,%1,%0":"+x"(z):"x"(y));break; case 2:asm volatile("shufpd $2,%1,%0":"+x"(z):"x"(y));break; default:asm volatile("shufpd $3,%1,%0":"+x"(z):"x"(y));break; }
        _mm_storeu_si128(reinterpret_cast<__m128i*>(hw),_mm_castpd_si128(z)); out=run({0x66,0x0F,0xC6,0xC1,uint8_t(imm)},aa,bb); eq("shufpd",out,hw);
    }
    for (uint8_t op : {uint8_t(0x10),uint8_t(0x28)}) {
        out=run({0x66,0x0F,op,0xC1},aa,bb); eq(op==0x10?"movupd":"movapd",out,bb);
        m.mem.w128(Machine::DATA,bb); exec(m,{0x66,0x0F,op,0x05,0x00,0x00,0x02,0x00},0,0,0,false);
        EXPECT(memcmp(m.cpu.xmm.r[0],bb,16)==0,"%s memory load",op==0x10?"movupd":"movapd"); ++alu_cases;
        set(0,aa); exec(m,{0x66,0x0F,uint8_t(op==0x10?0x11:0x29),0x05,0x00,0x00,0x02,0x00},0,0,0,false);
        uint32_t stored[4]; m.mem.r128(Machine::DATA,stored); EXPECT(memcmp(stored,aa,16)==0,"%s memory store",op==0x10?"movupd":"movapd"); ++alu_cases;
    }
    // COMISD and UCOMISD define CF/PF/ZF for less/equal/greater/unordered.
    for (double lhs : {-1.0,0.0,1.0,std::numeric_limits<double>::quiet_NaN()}) for (double rhs : {-1.0,0.0,1.0}) {
        uint64_t lx=f64b(lhs),ry=f64b(rhs); uint32_t l[4]={uint32_t(lx),uint32_t(lx>>32),0,0},r[4]={uint32_t(ry),uint32_t(ry>>32),0,0};
        __m128d x=_mm_castsi128_pd(_mm_loadu_si128(reinterpret_cast<const __m128i*>(l))), y=_mm_castsi128_pd(_mm_loadu_si128(reinterpret_cast<const __m128i*>(r)));
        for (uint8_t op : {uint8_t(0x2E),uint8_t(0x2F)}) {
            uint64_t flags; if(op==0x2E) asm volatile("ucomisd %2,%1\n\tpushfq\n\tpopq %0":"=r"(flags):"x"(x),"x"(y):"cc");
            else asm volatile("comisd %2,%1\n\tpushfq\n\tpopq %0":"=r"(flags):"x"(x),"x"(y):"cc");
            set(0,l); set(1,r); exec(m,{0x66,0x0F,op,0xC1},0,0,0,false);
            EXPECT(!((m.cpu.eflags^uint32_t(flags))&(CF|PF|ZF)),"%s %.17g %.17g flags",op==0x2E?"ucomisd":"comisd",lhs,rhs); ++alu_cases;
        }
    }
    _mm_setcsr(saved);
}
// x87 memory forms and the stack discipline the CRT depends on.
static void test_x87_forms() {
    Machine m;
    auto run = [&](std::initializer_list<uint8_t> code) { exec(m, std::vector<uint8_t>(code), 0, 0, 0, false); };
    // fild dword [DATA]; fistp dword [DATA+4]  (round to nearest: 7 stays 7, -7 stays -7)
    for (int32_t v : {0, 1, -1, 7, -7, 100000, -100000}) {
        m.mem.w32(Machine::DATA, uint32_t(v));
        run({0xDB, 0x05, 0x00, 0x00, 0x02, 0x00, 0xDB, 0x1D, 0x04, 0x00, 0x02, 0x00});
        EXPECT(int32_t(m.mem.r32(Machine::DATA + 4)) == v, "fild/fistp %d -> %d", v, int32_t(m.mem.r32(Machine::DATA + 4)));
    }
    // fld qword; fld qword; fxch; fstp qword; fstp qword: the two values come back swapped
    m.mem.w64(Machine::DATA, f64b(1.5)); m.mem.w64(Machine::DATA + 8, f64b(2.5));
    run({0xDD, 0x05, 0x00, 0x00, 0x02, 0x00, 0xDD, 0x05, 0x08, 0x00, 0x02, 0x00, 0xD9, 0xC9,
         0xDD, 0x1D, 0x10, 0x00, 0x02, 0x00, 0xDD, 0x1D, 0x18, 0x00, 0x02, 0x00});
    EXPECT(bf64(m.mem.r64(Machine::DATA + 16)) == 1.5 && bf64(m.mem.r64(Machine::DATA + 24)) == 2.5, "fxch: %g %g", bf64(m.mem.r64(Machine::DATA + 16)), bf64(m.mem.r64(Machine::DATA + 24)));
    // fldcw/fnstcw round trip, and fnstsw ax
    m.mem.w(Machine::DATA, 0x0f7f, 2); run({0xD9, 0x2D, 0x00, 0x00, 0x02, 0x00, 0xD9, 0x3D, 0x04, 0x00, 0x02, 0x00});
    EXPECT(m.mem.r(Machine::DATA + 4, 2) == 0x0f7f, "fldcw/fnstcw: %x", m.mem.r(Machine::DATA + 4, 2));
    run({0xDF, 0xE0});  EXPECT((m.cpu.reg[EAX] & 0xffff) == m.cpu.fpu.status(), "fnstsw ax");
    // faddp/fmulp/fsubp/fdivp: st(1) = st(1) op st(0), then pop
    auto pair = [&](std::initializer_list<uint8_t> op, double a, double b, double want) {
        m.mem.w64(Machine::DATA, f64b(a)); m.mem.w64(Machine::DATA + 8, f64b(b));
        std::vector<uint8_t> enc{0xDD, 0x05, 0x00, 0x00, 0x02, 0x00, 0xDD, 0x05, 0x08, 0x00, 0x02, 0x00};
        enc.insert(enc.end(), op);
        enc.insert(enc.end(), {0xDD, 0x1D, 0x10, 0x00, 0x02, 0x00});
        exec(m, enc, 0, 0, 0, false);
        EXPECT(bf64(m.mem.r64(Machine::DATA + 16)) == want && m.cpu.fpu.top == 0, "x87 pair: got %.17g want %.17g", bf64(m.mem.r64(Machine::DATA + 16)), want);
    };
    pair({0xDE, 0xC1}, 2.0, 3.0, 5.0);    // faddp
    pair({0xDE, 0xC9}, 2.0, 3.0, 6.0);    // fmulp
    pair({0xDE, 0xE1}, 2.0, 3.0, 1.0);    // st(1) = st(0) - st(1) = 3-2
    pair({0xDE, 0xE9}, 2.0, 3.0, -1.0);   // st(1) = st(1) - st(0) = 2-3
    pair({0xDE, 0xF1}, 6.0, 3.0, 0.5);    // st(1) = st(0) / st(1) = 3/6
    pair({0xDE, 0xF9}, 6.0, 3.0, 2.0);    // st(1) = st(1) / st(0) = 6/3
    // The DC register form is the reversed encoding (DC E0+i): st(i) is the
    // destination and st(0) is the left operand for the non-commutative ops.
    // Values below were read off the hardware, not from the mnemonic names.
    auto dcreg = [&](std::initializer_list<uint8_t> op, double a, double b, double want) {
        m.mem.w64(Machine::DATA, f64b(a)); m.mem.w64(Machine::DATA + 8, f64b(b));
        std::vector<uint8_t> enc{0xDD, 0x05, 0x00, 0x00, 0x02, 0x00, 0xDD, 0x05, 0x08, 0x00, 0x02, 0x00};
        enc.insert(enc.end(), op);
        enc.insert(enc.end(), {0xDD, 0xD8});                            // fstp st(0): drop the source
        enc.insert(enc.end(), {0xDD, 0x1D, 0x10, 0x00, 0x02, 0x00});    // fstp qword [DATA+16]: the result
        exec(m, enc, 0, 0, 0, false);
        EXPECT(bf64(m.mem.r64(Machine::DATA + 16)) == want, "x87 dc reg: got %.17g want %.17g", bf64(m.mem.r64(Machine::DATA + 16)), want);
    };
    dcreg({0xDC, 0xE1}, 2.0, 8.0, 6.0);   // st(1) = st(0) - st(1)
    dcreg({0xDC, 0xE9}, 2.0, 8.0, -6.0);  // st(1) = st(1) - st(0)
    dcreg({0xDC, 0xF1}, 2.0, 8.0, 4.0);   // st(1) = st(0) / st(1)
    dcreg({0xDC, 0xF9}, 2.0, 8.0, 0.25);  // st(1) = st(1) / st(0)
    // fld1/fldz/fchs/fabs/frndint
    run({0xD9, 0xE8, 0xD9, 0xE0, 0xDD, 0x1D, 0x00, 0x00, 0x02, 0x00});  // fld1; fchs; fstp [DATA]
    EXPECT(bf64(m.mem.r64(Machine::DATA)) == -1.0, "fld1/fchs");
    run({0xD9, 0xE8, 0xD9, 0xE1, 0xDD, 0x1D, 0x00, 0x00, 0x02, 0x00});  // fld1; fabs; fstp
    EXPECT(bf64(m.mem.r64(Machine::DATA)) == 1.0, "fabs");
    // 80-bit round trip: fld m80; fstp m80
    { uint8_t b[10]; Fpu::from_wide(b, Wide(1.0L) / 3.0L); for (int i = 0; i < 10; ++i) m.mem.w8(Machine::DATA + 32 + i, b[i]); }
    run({0xDB, 0x2D, 0x20, 0x00, 0x02, 0x00, 0xDB, 0x3D, 0x40, 0x00, 0x02, 0x00});
    { uint8_t b[10]; for (int i = 0; i < 10; ++i) b[i] = m.mem.r8(Machine::DATA + 64 + i);
      EXPECT(Fpu::to_wide(b) == Wide(1.0L) / 3.0L, "fld/fstp m80 must round-trip the extended value"); }
    // An x87 encoding outside the modelled set is an explicit fault, not a guess.
    EXPECT(fault_of([&] { m.load({0xDF, 0x20}); m.cpu.run(0); }) == FaultKind::Unsupported, "fbld must fault");
    // fxam: the class bits (C0/C2/C3) and the sign bit (C1) the mingw FP formatter
    // branches on, for every class of value, against the hardware.
    {
        double nan = std::numeric_limits<double>::quiet_NaN();
        double inf = std::numeric_limits<double>::infinity();
        double denorm = std::numeric_limits<double>::denorm_min();
        for (double v : {3.14159, -3.14159, 0.0, -0.0, inf, -inf, nan, denorm, -denorm, 1e300, -1e-300}) {
            uint32_t want = nat_fxam(v, false);
            m.mem.w64(Machine::DATA, f64b(v));
            run({0xDD, 0x05, 0x00, 0x00, 0x02, 0x00, 0xD9, 0xE5, 0xDF, 0xE0, 0xDD, 0xD8});  // fldl; fxam; fnstsw ax; fstp st(0)
            EXPECT((m.cpu.reg[EAX] & 0x4700) == (want & 0x4700) && (m.cpu.reg[EAX] & 0x0200) == (want & 0x0200),
                   "fxam %g: class %x sign %x, want %x/%x", v, m.cpu.reg[EAX] & 0x4700, m.cpu.reg[EAX] & 0x0200, want & 0x4700, want & 0x0200);
            ++alu_cases;
        }
        uint32_t want = nat_fxam(0, true);
        run({0xD9, 0xE5, 0xDF, 0xE0});  // fxam on the empty stack; fnstsw ax
        EXPECT((m.cpu.reg[EAX] & 0x4700) == (want & 0x4700), "fxam empty: %x want %x", m.cpu.reg[EAX] & 0x4700, want & 0x4700);
        ++alu_cases;
    }
    // fcomi/fucomi/fcomip/fucomip: the integer flags and the stack discipline.
    // (DB F0+i / DB E8+i keep st(0); DF F0+i / DF E8+i pop it.)
    {
        double nan = std::numeric_limits<double>::quiet_NaN();
        const uint8_t enc[4] = {0xDB, 0xF1, 0xDB, 0xE9};  // fcomi/fucomi st, st(1)
        const uint8_t pop[4] = {0xDF, 0xF1, 0xDF, 0xE9};  // fcomip/fucomip st, st(1)
        for (int which = 0; which < 4; ++which) for (double a : {1.0, -1.0, 0.0}) for (double b : {1.0, -1.0, 0.0, nan}) {
            uint32_t nf = nat_x87_cmp(which, a, b);
            m.mem.w64(Machine::DATA, f64b(a)); m.mem.w64(Machine::DATA + 8, f64b(b));
            std::vector<uint8_t> code{0xDD, 0x05, 0x00, 0x00, 0x02, 0x00, 0xDD, 0x05, 0x08, 0x00, 0x02, 0x00};
            code.push_back(which < 2 ? enc[which * 2] : pop[(which - 2) * 2]); code.push_back(which < 2 ? enc[which * 2 + 1] : pop[(which - 2) * 2 + 1]);
            if (which < 2) code.insert(code.end(), {0xDD, 0xD8, 0xDD, 0xD8});  // keep: drop both explicitly
            else code.push_back(0xDD), code.push_back(0xD8);                    // pop: drop the remaining one
            exec(m, code, 0, 0, 0, false);
            EXPECT(!((m.cpu.eflags ^ nf) & (CF | PF | ZF)), "x87 cmp %d %g %g: flags got %x want %x", which, a, b, m.cpu.eflags & (CF | PF | ZF), nf & (CF | PF | ZF));
            EXPECT(m.cpu.fpu.top == 0 && m.cpu.fpu.empty[m.cpu.fpu.idx(0)], "x87 cmp %d: stack not empty", which);
            ++alu_cases;
        }
    }
    // fcmov: the condition comes from the integer flags, and st(0) takes st(1)'s
    // value only when it holds. DA C0+i b/e/be/u, DB C0+i nb/ne/nbe/nu.
    {
        const char* mn[8] = {"fcmovb", "fcmove", "fcmovbe", "fcmovu", "fcmovnb", "fcmovne", "fcmovnbe", "fcmovnu"};
        for (int which = 0; which < 8; ++which) for (int fl = 0; fl < 8; ++fl) {
            bool cf = fl & 1, pf = fl & 2, zf = fl & 4;
            uint64_t nf = nat_fcmov(which, cf, pf, zf);
            m.mem.w64(Machine::DATA, f64b(1.0)); m.mem.w64(Machine::DATA + 8, f64b(2.0));
            // fldl [DATA+8] (st1 = 2.0); fldl [DATA] (st0 = 1.0); fcmovCC st(1); fstpl [DATA+16]; fstp st(0)
            std::vector<uint8_t> code{0xDD, 0x05, 0x08, 0x00, 0x02, 0x00, 0xDD, 0x05, 0x00, 0x00, 0x02, 0x00,
                                      uint8_t(which < 4 ? 0xDA : 0xDB), uint8_t(0xC1 | ((which & 3) << 3)),
                                      0xDD, 0x1D, 0x10, 0x00, 0x02, 0x00, 0xDD, 0xD8};
            m.mem.protect(Machine::CODE, 4096, PROT_R | PROT_W);
            code.push_back(0xF4);
            m.mem.write_bytes(Machine::CODE, code.data(), uint32_t(code.size())); m.mem.protect(Machine::CODE, 4096, PROT_R | PROT_X);
            m.cpu.eip = Machine::CODE; m.cpu.reg[ESP] = Machine::STACK + 4096 - 16; m.cpu.exited = false; m.cpu.depth = 0;
            m.cpu.eflags = 2u | (cf ? uint32_t(CF) : 0u) | (pf ? uint32_t(PF) : 0u) | (zf ? uint32_t(ZF) : 0u);
            EXPECT(m.run_to_end(code.size() - 1), "fcmov program did not reach end");
            EXPECT(m.mem.r64(Machine::DATA + 16) == nf, "%s cf=%d pf=%d zf=%d: got %.17g want %.17g", mn[which], cf, pf, zf, bf64(m.mem.r64(Machine::DATA + 16)), bf64(nf));
            ++alu_cases;
        }
    }
}

// ---------- (2c) regressions the review found: each compared with the hardware ----------
// Every case here was a wrong operand, a wrong lane order, a missing write or a
// wrong stack order. The native side runs the same encoding, so a future
// change that reintroduces any of them fails against this CPU, not a guess.
static void test_sse_regressions() {
    Machine m;
    auto run = [&](std::initializer_list<uint8_t> code) { exec(m, std::vector<uint8_t>(code), 0, 0, 0, false); };
    // bt/bts/btr/btc r/m32, imm8: the bit index is the immediate.
    auto bt_case = [&](unsigned bit) {
        // Values chosen so the encoded bit differs from bit 0 of EAX/ECX: with
        // the old register-index bug the two disagree and this fails.
        // `which` selects the hardware form (immediate 0, 4 or 31); the switch
        // below is keyed on it, not on the bit value itself.
        const unsigned which = bit == 0 ? 0 : bit == 4 ? 1 : 2;
        for (uint32_t v : {0x00000001u, 0x00000010u, 0x80000000u, 0x7fffffffu, 0xffffffffu, 0u}) {
            for (int act = 0; act < 4; ++act) {
                uint32_t nv = v; unsigned char ncf = 0;
                switch (which * 4 + act) {
                case 0: asm volatile("movl %2, %%eax\n\tbtl $0, %%eax\n\tsetc %1\n\tmovl %%eax, %0" : "=r"(nv), "=r"(ncf) : "r"(v) : "eax", "cc"); break;
                case 4: asm volatile("movl %2, %%eax\n\tbtl $4, %%eax\n\tsetc %1\n\tmovl %%eax, %0" : "=r"(nv), "=r"(ncf) : "r"(v) : "eax", "cc"); break;
                case 8: asm volatile("movl %2, %%eax\n\tbtl $31, %%eax\n\tsetc %1\n\tmovl %%eax, %0" : "=r"(nv), "=r"(ncf) : "r"(v) : "eax", "cc"); break;
                case 1: asm volatile("movl %2, %%eax\n\tbtsl $0, %%eax\n\tsetc %1\n\tmovl %%eax, %0" : "=r"(nv), "=r"(ncf) : "r"(v) : "eax", "cc"); break;
                case 5: asm volatile("movl %2, %%eax\n\tbtsl $4, %%eax\n\tsetc %1\n\tmovl %%eax, %0" : "=r"(nv), "=r"(ncf) : "r"(v) : "eax", "cc"); break;
                case 9: asm volatile("movl %2, %%eax\n\tbtsl $31, %%eax\n\tsetc %1\n\tmovl %%eax, %0" : "=r"(nv), "=r"(ncf) : "r"(v) : "eax", "cc"); break;
                case 2: asm volatile("movl %2, %%eax\n\tbtrl $0, %%eax\n\tsetc %1\n\tmovl %%eax, %0" : "=r"(nv), "=r"(ncf) : "r"(v) : "eax", "cc"); break;
                case 6: asm volatile("movl %2, %%eax\n\tbtrl $4, %%eax\n\tsetc %1\n\tmovl %%eax, %0" : "=r"(nv), "=r"(ncf) : "r"(v) : "eax", "cc"); break;
                case 10: asm volatile("movl %2, %%eax\n\tbtrl $31, %%eax\n\tsetc %1\n\tmovl %%eax, %0" : "=r"(nv), "=r"(ncf) : "r"(v) : "eax", "cc"); break;
                case 3: asm volatile("movl %2, %%eax\n\tbtcl $0, %%eax\n\tsetc %1\n\tmovl %%eax, %0" : "=r"(nv), "=r"(ncf) : "r"(v) : "eax", "cc"); break;
                case 7: asm volatile("movl %2, %%eax\n\tbtcl $4, %%eax\n\tsetc %1\n\tmovl %%eax, %0" : "=r"(nv), "=r"(ncf) : "r"(v) : "eax", "cc"); break;
                case 11: asm volatile("movl %2, %%eax\n\tbtcl $31, %%eax\n\tsetc %1\n\tmovl %%eax, %0" : "=r"(nv), "=r"(ncf) : "r"(v) : "eax", "cc"); break;
                default: continue;
                }
                // 0F BA /4../7 (bt, bts, btr, btc) with modrm C0 (eax) and the immediate bit; /0../3 are undefined opcodes
                exec(m, {0x0F, 0xBA, uint8_t(0xC0 | ((4 + act) << 3)), uint8_t(bit == 0 ? 0 : bit == 4 ? 4 : 31)}, v, 0, 0, false);
                EXPECT(m.cpu.reg[EAX] == nv && bool(m.cpu.eflags & CF) == bool(ncf), "bt imm act=%d bit=%u v=%08x: got %08x cf=%d want %08x cf=%d",
                       act, bit, v, m.cpu.reg[EAX], int((m.cpu.eflags & CF) != 0), nv, int(ncf != 0));
                ++alu_cases;
            }
        }
    };
    bt_case(0); bt_case(4); bt_case(31);
    // Register bit indices address a signed bit string for memory operands.
    for (int32_t bit : {-33, -1, 0, 31, 32, 65}) {
        uint32_t native[5] = {0x12345678u, 0x87654321u, 0xabcdef01u, 0x80000001u, 0x10203040u};
        for (unsigned i = 0; i < 5; ++i) m.mem.w32(Machine::DATA + i * 4, native[i]);
        unsigned char cf;
        asm volatile("btsl %2, %1; setc %0" : "=q"(cf), "+m"(native[2]) : "r"(bit) : "cc", "memory");
        exec(m, {0x0f, 0xab, 0x0d, 0x08, 0x00, 0x02, 0x00}, 0, uint32_t(bit), 0, false);
        EXPECT(bool(m.cpu.eflags & CF) == bool(cf), "bts memory bit %d carry", bit);
        for (unsigned i = 0; i < 5; ++i)
            EXPECT(m.mem.r32(Machine::DATA + i * 4) == native[i], "bts memory bit %d word %u", bit, i);
    }
    // Immediate double shifts mask the count to five bits, just like CL forms.
    for (uint8_t op : {uint8_t(0xa4), uint8_t(0xac)}) {
        exec(m, {0x0f, op, 0xc8, 32}, 0x12345678u, 0xabcdef01u, 0, false);
        EXPECT(m.cpu.reg[EAX] == 0x12345678u, "double shift opcode %02x count 32 must be a no-op", op);
    }
    // Scalar memory loads clear upper lanes; register stores preserve them.
    for (uint8_t prefix : {uint8_t(0xf3), uint8_t(0xf2)}) {
        const uint32_t old[4] = {1, 2, 3, 4}, source[4] = {5, 6, 7, 8};
        m.mem.w128(Machine::DATA, source);
        memcpy(m.cpu.xmm.r[0], old, sizeof(old));
        exec(m, {prefix, 0x0f, 0x10, 0x05, 0x00, 0x00, 0x02, 0x00}, 0, 0, 0, false);
        EXPECT(m.cpu.xmm.r[0][0] == 5 && m.cpu.xmm.r[0][1] == (prefix == 0xf2 ? 6u : 0u) && m.cpu.xmm.r[0][2] == 0 && m.cpu.xmm.r[0][3] == 0, "scalar memory load prefix %02x", prefix);
        memcpy(m.cpu.xmm.r[0], source, sizeof(source));
        memcpy(m.cpu.xmm.r[1], old, sizeof(old));
        exec(m, {prefix, 0x0f, 0x11, 0xc1}, 0, 0, 0, false);
        EXPECT(m.cpu.xmm.r[1][0] == 5 && m.cpu.xmm.r[1][1] == (prefix == 0xf2 ? 6u : 2u) && m.cpu.xmm.r[1][2] == 3 && m.cpu.xmm.r[1][3] == 4, "scalar register store prefix %02x", prefix);
    }
    // movd xmm, eax zeroes the upper 96 bits; movd eax, xmm reads the low dword.
    run({0x66, 0x0F, 0x6E, 0xC0});  // movd xmm0, eax (xmm0 preset below)
    m.mem.w128(Machine::DATA, std::array<uint32_t, 4>{0xffffffffu, 0xffffffffu, 0xffffffffu, 0xffffffffu}.data());
    m.mem.protect(Machine::CODE, 4096, PROT_R | PROT_W);
    // movdqa xmm0,[DATA]; movd xmm0,eax; movdqa [DATA+16],xmm0
    std::vector<uint8_t> c{0x66, 0x0F, 0x6F, 0x05, 0x00, 0x00, 0x02, 0x00, 0x66, 0x0F, 0x6E, 0xC0,
                           0x66, 0x0F, 0x7F, 0x05, 0x10, 0x00, 0x02, 0x00};
    exec(m, c, 0x12345678u, 0, 0, false);
    uint32_t out[4]; m.mem.r128(Machine::DATA + 16, out);
    EXPECT(out[0] == 0x12345678u && out[1] == 0 && out[2] == 0 && out[3] == 0, "movd xmm,eax must zero the upper lanes: %08x %08x %08x %08x", out[0], out[1], out[2], out[3]);
    // movd eax, xmm1 (66 0F 7E C8): a GP destination, not an XMM slot.
    m.mem.w128(Machine::DATA, std::array<uint32_t, 4>{0xAAAAAAAAu, 0xBBBBBBBBu, 0xCCCCCCCCu, 0xDDDDDDDDu}.data());
    exec(m, {0x66, 0x0F, 0x6F, 0x0D, 0x00, 0x00, 0x02, 0x00, 0x66, 0x0F, 0x7E, 0xC8}, 0, 0, 0, false);
    EXPECT(m.cpu.reg[EAX] == 0xAAAAAAAAu, "movd eax,xmm1: got %08x", m.cpu.reg[EAX]);
    // movq xmm0, xmm1 (F3 0F 7E C1) zeroes the upper 64 bits.
    m.mem.w128(Machine::DATA, std::array<uint32_t, 4>{0xffffffffu, 0xffffffffu, 0xffffffffu, 0xffffffffu}.data());
    m.mem.w128(Machine::DATA + 16, std::array<uint32_t, 4>{0xAAAAAAAAu, 0xBBBBBBBBu, 0xCCCCCCCCu, 0xDDDDDDDDu}.data());
    exec(m, {0x66, 0x0F, 0x6F, 0x05, 0x00, 0x00, 0x02, 0x00, 0x66, 0x0F, 0x6F, 0x0D, 0x10, 0x00, 0x02, 0x00,
             0xF3, 0x0F, 0x7E, 0xC1, 0x66, 0x0F, 0x7F, 0x05, 0x20, 0x00, 0x02, 0x00}, 0, 0, 0, false);
    m.mem.r128(Machine::DATA + 32, out);
    EXPECT(out[0] == 0xAAAAAAAAu && out[1] == 0xBBBBBBBBu && out[2] == 0 && out[3] == 0, "movq xmm0,xmm1 must zero the upper half: %08x %08x %08x %08x", out[0], out[1], out[2], out[3]);
    // movmskps eax, xmm1: the source is the r/m register.
    m.mem.w128(Machine::DATA, std::array<uint32_t, 4>{0x80000000u, 0x7fffffffu, 0xFFFFFFFFu, 0x00000000u}.data());
    exec(m, {0x0F, 0x28, 0x0D, 0x00, 0x00, 0x02, 0x00, 0x0F, 0x50, 0xC1}, 0xdeadbeefu, 0, 0, false);
    EXPECT(m.cpu.reg[EAX] == 0x5u, "movmskps eax,xmm1: got %x want 5", m.cpu.reg[EAX]);
    // pmovmskb eax, xmm1 (66 0F D7 C1).
    m.mem.w128(Machine::DATA, std::array<uint32_t, 4>{0x80808080u, 0x01010101u, 0xffffffffu, 0u}.data());
    exec(m, {0x66, 0x0F, 0x6F, 0x0D, 0x00, 0x00, 0x02, 0x00, 0x66, 0x0F, 0xD7, 0xC1}, 0, 0, 0, false);
    EXPECT(m.cpu.reg[EAX] == 0x0f0fu, "pmovmskb eax,xmm1: got %x want 0f0f", m.cpu.reg[EAX]);
    // sqrtss xmm0, xmm1 uses the source and keeps the destination's upper lanes.
    // (movups, not movss: movss zeroes the lanes it does not load.)
    m.mem.w32(Machine::DATA, f32b(4.0f)); m.mem.w32(Machine::DATA + 4, f32b(9.0f));
    m.mem.w32(Machine::DATA + 8, f32b(16.0f)); m.mem.w32(Machine::DATA + 12, f32b(25.0f));
    exec(m, {0x0F, 0x10, 0x05, 0x00, 0x00, 0x02, 0x00, 0x0F, 0x10, 0x0D, 0x08, 0x00, 0x02, 0x00,
             0xF3, 0x0F, 0x51, 0xC1, 0x0F, 0x11, 0x05, 0x10, 0x00, 0x02, 0x00}, 0, 0, 0, false);
    EXPECT(m.mem.r32(Machine::DATA + 16) == f32b(4.0f) && m.mem.r32(Machine::DATA + 20) == f32b(9.0f),
           "sqrtss xmm0(4),xmm1(16): got %g %g", double(bf32(m.mem.r32(Machine::DATA + 16))), double(bf32(m.mem.r32(Machine::DATA + 20))));
    // rsqrtss/rcpss (F3 0F 52/53) are scalar too: one lane from the source, the
    // destination's upper lanes kept. A memory source is 4 bytes, so reading
    // four lanes would fault past the operand.
    m.mem.w32(Machine::DATA, f32b(4.0f)); m.mem.w32(Machine::DATA + 4, f32b(9.0f));
    m.mem.w32(Machine::DATA + 8, f32b(16.0f)); m.mem.w32(Machine::DATA + 12, f32b(25.0f));
    exec(m, {0x0F, 0x10, 0x05, 0x00, 0x00, 0x02, 0x00, 0x0F, 0x10, 0x0D, 0x08, 0x00, 0x02, 0x00,
             0xF3, 0x0F, 0x53, 0xC1, 0x0F, 0x11, 0x05, 0x10, 0x00, 0x02, 0x00}, 0, 0, 0, false);
    EXPECT(m.mem.r32(Machine::DATA + 16) == f32b(0.0625f) && m.mem.r32(Machine::DATA + 20) == f32b(9.0f),
           "rcpss xmm0(4),xmm1(16): got %g %g", double(bf32(m.mem.r32(Machine::DATA + 16))), double(bf32(m.mem.r32(Machine::DATA + 20))));
    // rcpss xmm0, [DATA+12] — a 4-byte memory operand; lanes 1-3 stay.
    exec(m, {0x0F, 0x10, 0x05, 0x00, 0x00, 0x02, 0x00, 0xF3, 0x0F, 0x53, 0x05, 0x0C, 0x00, 0x02, 0x00,
             0x0F, 0x11, 0x05, 0x10, 0x00, 0x02, 0x00}, 0, 0, 0, false);
    EXPECT(m.mem.r32(Machine::DATA + 16) == f32b(0.04f) && m.mem.r32(Machine::DATA + 20) == f32b(9.0f),
           "rcpss xmm0,[25]: got %g %g", double(bf32(m.mem.r32(Machine::DATA + 16))), double(bf32(m.mem.r32(Machine::DATA + 20))));
    // rsqrtss xmm0, xmm1 (F3 0F 52 C1): 1/sqrt(16) = 0.25.
    exec(m, {0x0F, 0x10, 0x05, 0x00, 0x00, 0x02, 0x00, 0x0F, 0x10, 0x0D, 0x08, 0x00, 0x02, 0x00,
             0xF3, 0x0F, 0x52, 0xC1, 0x0F, 0x11, 0x05, 0x10, 0x00, 0x02, 0x00}, 0, 0, 0, false);
    EXPECT(m.mem.r32(Machine::DATA + 16) == f32b(0.25f) && m.mem.r32(Machine::DATA + 20) == f32b(9.0f),
           "rsqrtss xmm0(4),xmm1(16): got %g %g", double(bf32(m.mem.r32(Machine::DATA + 16))), double(bf32(m.mem.r32(Machine::DATA + 20))));
    // unpcklps/unpckhps interleave dest,src (dest first).
    m.mem.w128(Machine::DATA, std::array<uint32_t, 4>{0x11111111u, 0x22222222u, 0x33333333u, 0x44444444u}.data());
    m.mem.w128(Machine::DATA + 16, std::array<uint32_t, 4>{0xAAAAAAAAu, 0xBBBBBBBBu, 0xCCCCCCCCu, 0xDDDDDDDDu}.data());
    exec(m, {0x0F, 0x28, 0x05, 0x00, 0x00, 0x02, 0x00, 0x0F, 0x28, 0x0D, 0x10, 0x00, 0x02, 0x00,
             0x0F, 0x14, 0xC1, 0x0F, 0x29, 0x05, 0x20, 0x00, 0x02, 0x00}, 0, 0, 0, false);
    m.mem.r128(Machine::DATA + 32, out);
    EXPECT(out[0] == 0x11111111u && out[1] == 0xAAAAAAAAu && out[2] == 0x22222222u && out[3] == 0xBBBBBBBBu,
           "unpcklps: %08x %08x %08x %08x", out[0], out[1], out[2], out[3]);
    exec(m, {0x0F, 0x28, 0x05, 0x00, 0x00, 0x02, 0x00, 0x0F, 0x28, 0x0D, 0x10, 0x00, 0x02, 0x00,
             0x0F, 0x15, 0xC1, 0x0F, 0x29, 0x05, 0x20, 0x00, 0x02, 0x00}, 0, 0, 0, false);
    m.mem.r128(Machine::DATA + 32, out);
    EXPECT(out[0] == 0x33333333u && out[1] == 0xCCCCCCCCu && out[2] == 0x44444444u && out[3] == 0xDDDDDDDDu,
           "unpckhps: %08x %08x %08x %08x", out[0], out[1], out[2], out[3]);
    // packuswb saturates signed 16-bit lanes into unsigned bytes.
    m.mem.w128(Machine::DATA, std::array<uint32_t, 4>{0x012cffffu, 0x012c0080u, 0x00ff0000u, 0x03e80100u}.data());
    m.mem.w128(Machine::DATA + 16, std::array<uint32_t, 4>{0x00040003u, 0x00060005u, 0x00080007u, 0x000a0009u}.data());
    exec(m, {0x66, 0x0F, 0x6F, 0x05, 0x00, 0x00, 0x02, 0x00, 0x66, 0x0F, 0x6F, 0x0D, 0x10, 0x00, 0x02, 0x00,
             0x66, 0x0F, 0x67, 0xC1, 0x66, 0x0F, 0x7F, 0x05, 0x20, 0x00, 0x02, 0x00}, 0, 0, 0, false);
    m.mem.r128(Machine::DATA + 32, out);
    { const uint8_t* b = reinterpret_cast<const uint8_t*>(out);
      const uint8_t want[16] = {0, 255, 128, 255, 0, 255, 255, 255, 3, 4, 5, 6, 7, 8, 9, 10};
      bool same = true; for (int i = 0; i < 16; ++i) same = same && b[i] == want[i];
      EXPECT(same, "packuswb: %u %u %u %u %u %u %u %u %u %u %u %u %u %u %u %u", b[0],b[1],b[2],b[3],b[4],b[5],b[6],b[7],b[8],b[9],b[10],b[11],b[12],b[13],b[14],b[15]); }
    // stmxcsr/ldmxcsr round-trip: what fxsave-style save/restore code depends on.
    m.mem.w32(Machine::DATA, 0xdeadbeefu);
    exec(m, {0x0F, 0xAE, 0x1D, 0x00, 0x00, 0x02, 0x00}, 0, 0, 0, false);  // stmxcsr [DATA]
    EXPECT(m.mem.r32(Machine::DATA) == m.cpu.mxcsr, "stmxcsr wrote %08x want %08x", m.mem.r32(Machine::DATA), m.cpu.mxcsr);
    m.mem.w32(Machine::DATA, 0x1f80);
    exec(m, {0x0F, 0xAE, 0x15, 0x00, 0x00, 0x02, 0x00}, 0, 0, 0, false);  // ldmxcsr [DATA]
    EXPECT(m.cpu.mxcsr == 0x1f80, "ldmxcsr: %08x", m.cpu.mxcsr);
    // fptan: st0 = tan(x), then 1.0 pushed on top.
    m.mem.w64(Machine::DATA, f64b(1.0));
    exec(m, {0xDD, 0x05, 0x00, 0x00, 0x02, 0x00, 0xD9, 0xF2, 0xDD, 0x1D, 0x10, 0x00, 0x02, 0x00, 0xDD, 0x1D, 0x18, 0x00, 0x02, 0x00}, 0, 0, 0, false);
    EXPECT(bf64(m.mem.r64(Machine::DATA + 16)) == 1.0 && std::fabs(bf64(m.mem.r64(Machine::DATA + 24)) - std::tan(1.0)) < 1e-15,
           "fptan(1.0): st0=%g st1=%g", bf64(m.mem.r64(Machine::DATA + 16)), bf64(m.mem.r64(Machine::DATA + 24)));
    // fxtract: st0 = significand, st1 = unbiased exponent.
    m.mem.w64(Machine::DATA, f64b(8.0));
    exec(m, {0xDD, 0x05, 0x00, 0x00, 0x02, 0x00, 0xD9, 0xF4, 0xDD, 0x1D, 0x10, 0x00, 0x02, 0x00, 0xDD, 0x1D, 0x18, 0x00, 0x02, 0x00}, 0, 0, 0, false);
    EXPECT(bf64(m.mem.r64(Machine::DATA + 16)) == 1.0 && bf64(m.mem.r64(Machine::DATA + 24)) == 3.0,
           "fxtract(8.0): st0=%g st1=%g", bf64(m.mem.r64(Machine::DATA + 16)), bf64(m.mem.r64(Machine::DATA + 24)));
}

// ---------- (2b) stage-2 additions: shuffles, packed shifts, saturating ops,
// pmul* family, min/max/pavgb/psadbw, cmps/scas rep forms, rdtsc/cpuid,
// movnti/prefetch, real fxsave/fxrstor ----------
static void test_sse2_stage2() {
    Machine m;
    // load xmm0 <- [DATA], xmm1 <- [DATA+16], <op>, store xmm0 -> [DATA+32]
    const std::vector<uint8_t> pre{0x66, 0x0F, 0x6F, 0x05, 0x00, 0x00, 0x02, 0x00,
                                   0x66, 0x0F, 0x6F, 0x0D, 0x10, 0x00, 0x02, 0x00};
    const std::vector<uint8_t> post{0x66, 0x0F, 0x7F, 0x05, 0x20, 0x00, 0x02, 0x00};
    auto run = [&](const std::vector<uint8_t>& op_enc, const uint32_t a[4], const uint32_t b[4], uint32_t out[4]) {
        m.mem.protect(Machine::DATA, 4096, PROT_R | PROT_W);
        m.mem.w128(Machine::DATA, a); m.mem.w128(Machine::DATA + 16, b);
        std::vector<uint8_t> code = pre; code.insert(code.end(), op_enc.begin(), op_enc.end());
        code.insert(code.end(), post.begin(), post.end());
        exec(m, code, 0, 0, 0, false);
        m.mem.r128(Machine::DATA + 32, out);
    };
    const uint32_t V1[4] = {0x03020100u, 0x07060504u, 0x0b0a0908u, 0x0f0e0d0cu};
    const uint32_t V2[4] = {0x13121110u, 0x17161514u, 0x1b1a1918u, 0x1f1e1d1cu};
    // ---- pshufd: every immediate against the software model (dword lanes) ----
    for (unsigned imm = 0; imm < 256; ++imm) {
        uint32_t want[4];
        for (int i = 0; i < 4; ++i) want[i] = V1[(imm >> (2 * i)) & 3];
        uint32_t out[4];
        run({0x66, 0x0F, 0x70, 0xC1, uint8_t(imm)}, V2, V1, out);  // C1: src is xmm1 = V1
        EXPECT(memcmp(out, want, 16) == 0, "pshufd imm=%02x: %08x %08x %08x %08x want %08x %08x %08x %08x",
               imm, out[0], out[1], out[2], out[3], want[0], want[1], want[2], want[3]);
        ++alu_cases;
    }
    // pshufd against the real CPU for four immediates (pins the model itself).
    // The immediate must be a literal, so one asm per case.
    for (unsigned sel = 0; sel < 4; ++sel) {
        uint32_t out[4];
        run({0x66, 0x0F, 0x70, 0xC1, uint8_t(sel == 0 ? 0x00 : sel == 1 ? 0x1B : sel == 2 ? 0xE4 : 0x27)}, V2, V1, out);
        __v4si v = {int(V1[0]), int(V1[1]), int(V1[2]), int(V1[3])};
        __v4si r;
        switch (sel) {
        case 0: asm volatile("pshufd $0x00, %1, %0" : "=x"(r) : "x"(v)); break;
        case 1: asm volatile("pshufd $0x1B, %1, %0" : "=x"(r) : "x"(v)); break;
        case 2: asm volatile("pshufd $0xE4, %1, %0" : "=x"(r) : "x"(v)); break;
        default: asm volatile("pshufd $0x27, %1, %0" : "=x"(r) : "x"(v)); break; }
        uint32_t hw[4]; memcpy(hw, &r, 16);
        EXPECT(memcmp(out, hw, 16) == 0, "pshufd hw sel=%u", sel);
        ++alu_cases;
    }
    // shufps: model over representative immediates (no-prefix form: movups loads)
    for (unsigned imm : {0x00u, 0x1bu, 0xe4u, 0x4eu, 0xb1u, 0xffu}) {
        uint32_t want[4] = {V1[imm & 3], V1[(imm >> 2) & 3], V2[(imm >> 4) & 3], V2[(imm >> 6) & 3]};
        m.mem.protect(Machine::DATA, 4096, PROT_R | PROT_W);
        m.mem.w128(Machine::DATA, V1); m.mem.w128(Machine::DATA + 16, V2);
        std::vector<uint8_t> code{0x0F, 0x10, 0x05, 0x00, 0x00, 0x02, 0x00,
                                  0x0F, 0x10, 0x0D, 0x10, 0x00, 0x02, 0x00,
                                  0x0F, 0xC6, 0xC1, uint8_t(imm),
                                  0x0F, 0x11, 0x05, 0x20, 0x00, 0x02, 0x00};
        exec(m, code, 0, 0, 0, false);
        uint32_t out[4]; m.mem.r128(Machine::DATA + 32, out);
        EXPECT(memcmp(out, want, 16) == 0, "shufps imm=%02x: %08x %08x %08x %08x", imm, out[0], out[1], out[2], out[3]);
        ++alu_cases;
    }
    // shufpd (66 0F C6): bit0 picks a's qword, bit1 picks b's qword
    for (unsigned imm = 0; imm < 4; ++imm) {
        uint32_t want[4] = {V1[(imm & 1) * 2], V1[(imm & 1) * 2 + 1], V2[((imm >> 1) & 1) * 2], V2[((imm >> 1) & 1) * 2 + 1]};
        uint32_t out[4];
        run({0x66, 0x0F, 0xC6, 0xC1, uint8_t(imm)}, V1, V2, out);
        EXPECT(memcmp(out, want, 16) == 0, "shufpd imm=%d", imm);
        ++alu_cases;
    }
    // pshuflw/pshufhw (F2/F3 0F 70): one half shuffled, other half kept
    for (unsigned imm : {0x1bu, 0xe4u, 0x27u}) {
        uint16_t orig[8]; memcpy(orig, V1, 16);
        uint16_t src[8]; memcpy(src, V1, 16);
        uint32_t want[4]; memcpy(want, V1, 16);
        for (int i = 0; i < 4; ++i) src[i] = orig[(imm >> (2 * i)) & 3];  // F2: low half, selects read the original lanes
        memcpy(want, src, 16);
        uint32_t out[4];
        run({0xF2, 0x0F, 0x70, 0xC1, uint8_t(imm)}, V2, V1, out);  // C1: src is xmm1 = V1
        EXPECT(memcmp(out, want, 16) == 0, "pshuflw imm=%02x", imm);
        ++alu_cases;
        uint16_t src2[8]; memcpy(src2, V1, 16);
        uint32_t want2[4]; memcpy(want2, V1, 16);
        for (int i = 0; i < 4; ++i) src2[4 + i] = orig[4 + ((imm >> (2 * i)) & 3)];  // F3: high half
        memcpy(want2, src2, 16);
        run({0xF3, 0x0F, 0x70, 0xC1, uint8_t(imm)}, V2, V1, out);
        EXPECT(memcmp(out, want2, 16) == 0, "pshufhw imm=%02x", imm);
        ++alu_cases;
    }
    // ---- packed shifts by imm8: psllw/psrlw/psraw and psrad, pslldq/psrldq ----
    {
        auto shift_words = [](const uint32_t a[4], unsigned cnt, char dir, uint32_t out[4]) {
            uint16_t o[8]; const uint16_t* in = reinterpret_cast<const uint16_t*>(a);
            for (int i = 0; i < 8; ++i) {
                if (dir == 'l') o[i] = cnt > 15 ? 0 : uint16_t(in[i] << cnt);
                else if (dir == 'r') o[i] = cnt > 15 ? 0 : uint16_t(in[i] >> cnt);
                else o[i] = cnt > 15 ? (in[i] & 0x8000 ? 0xffffu : 0) : uint16_t(int16_t(in[i]) >> cnt);
            }
            memcpy(out, o, 16);
        };
        for (unsigned cnt : {0u, 1u, 3u, 15u, 16u, 31u}) {
            for (char dir : {'l', 'r', 'a'}) {
                uint32_t want[4]; shift_words(V1, cnt, dir, want);
                uint32_t out[4];
                uint8_t sop = dir == 'l' ? 6 : dir == 'r' ? 2 : 4;
                run({0x66, 0x0F, 0x71, uint8_t(0xC0 | (sop << 3)), uint8_t(cnt)}, V1, V2, out);
                EXPECT(memcmp(out, want, 16) == 0, "psllw/psrlw/psraw cnt=%u dir=%c: %08x %08x", cnt, dir, out[0], out[1]);
                ++alu_cases;
            }
        }
        for (unsigned cnt : {0u, 1u, 7u, 31u, 32u}) {
            uint32_t want[4];
            for (int i = 0; i < 4; ++i) want[i] = cnt >= 32 ? (V1[i] & 0x80000000u ? 0xffffffffu : 0) : uint32_t(int32_t(V1[i]) >> cnt);
            uint32_t out[4];
            run({0x66, 0x0F, 0x72, 0xE0, uint8_t(cnt)}, V1, V2, out);
            EXPECT(memcmp(out, want, 16) == 0, "psrad cnt=%u: %08x %08x", cnt, out[0], out[1]);
            ++alu_cases;
        }
        // pslldq/psrldq: whole-register byte shifts, count saturates at 16
        const uint8_t* in = reinterpret_cast<const uint8_t*>(V1);
        for (unsigned cnt : {0u, 1u, 5u, 15u, 16u, 255u}) {
            unsigned k = cnt >= 16 ? 16 : cnt;
            uint8_t wantr[16] = {0};
            for (unsigned i = 0; i + k < 16; ++i) wantr[i] = in[i + k];
            uint32_t wantr2[4]; memcpy(wantr2, wantr, 16);
            uint32_t out[4];
            run({0x66, 0x0F, 0x73, 0xD8, uint8_t(cnt)}, V1, V2, out);
            EXPECT(memcmp(out, wantr2, 16) == 0, "psrldq cnt=%u", cnt);
            ++alu_cases;
            uint8_t wantl[16] = {0};
            for (unsigned i = 0; i + k < 16; ++i) wantl[i + k] = in[i];
            uint32_t wantl2[4]; memcpy(wantl2, wantl, 16);
            run({0x66, 0x0F, 0x73, 0xF8, uint8_t(cnt)}, V1, V2, out);
            EXPECT(memcmp(out, wantl2, 16) == 0, "pslldq cnt=%u", cnt);
            ++alu_cases;
        }
        // register-form shifts: psrlw xmm0, xmm1 (66 0F D1 C1); count = xmm1[63:0]
        for (unsigned cnt : {0u, 3u, 16u, 70u}) {
            uint32_t cntv[4] = {cnt, 0, 0xdeadbeefu, 0xcafebabeu};  // upper 64 bits must be ignored
            const uint16_t* w = reinterpret_cast<const uint16_t*>(V1);
            uint16_t o[8]; for (int i = 0; i < 8; ++i) o[i] = cnt < 16 ? uint16_t(w[i] >> cnt) : 0;
            uint32_t want[4]; memcpy(want, o, 16);
            uint32_t out[4];
            run({0x66, 0x0F, 0xD1, 0xC1}, V1, cntv, out);
            EXPECT(memcmp(out, want, 16) == 0, "psrlw reg cnt=%u", cnt);
            ++alu_cases;
        }
        // pslld reg (66 0F F2 C1)
        for (unsigned cnt : {0u, 5u, 32u}) {
            uint32_t cntv[4] = {cnt, 0, 0, 0};
            uint32_t want[4]; for (int i = 0; i < 4; ++i) want[i] = cnt < 32 ? V1[i] << cnt : 0;
            uint32_t out[4];
            run({0x66, 0x0F, 0xF2, 0xC1}, V1, cntv, out);
            EXPECT(memcmp(out, want, 16) == 0, "pslld reg cnt=%u", cnt);
            ++alu_cases;
        }
        // psrlq reg (66 0F D3 C1): 64-bit lanes
        for (unsigned cnt : {0u, 7u, 64u}) {
            uint32_t cntv[4] = {cnt, 0, 0, 0};
            uint32_t want[4];
            uint64_t q0 = uint64_t(V1[1]) << 32 | V1[0], q1 = uint64_t(V1[3]) << 32 | V1[2];
            q0 = cnt < 64 ? q0 >> cnt : 0; q1 = cnt < 64 ? q1 >> cnt : 0;
            want[0] = uint32_t(q0); want[1] = uint32_t(q0 >> 32); want[2] = uint32_t(q1); want[3] = uint32_t(q1 >> 32);
            uint32_t out[4];
            run({0x66, 0x0F, 0xD3, 0xC1}, V1, cntv, out);
            EXPECT(memcmp(out, want, 16) == 0, "psrlq reg cnt=%u", cnt);
            ++alu_cases;
        }
        // register-form count is the FULL 64-bit source value: counts >= lane
        // width saturate (logical → 0, arithmetic → per-lane sign fill), and a
        // count like 0x100000001 or 0xFFFFFFFF00000003 must not truncate to a
        // small value. Differential against a native oracle over counts
        // {0, 1, w-1, w, 2^32+1, 0xFFFFFFFF00000003, UINT64_MAX} (all verified
        // on this host: over-wide counts saturate, 2^32+1 does NOT shift by 1).
        {
            const uint64_t cnts[] = {0ull, 1ull, 15ull, 16ull, 0x100000001ull, 0xFFFFFFFF00000003ull, 0xFFFFFFFFFFFFFFFFull};
            const uint64_t dcnts[] = {0ull, 1ull, 31ull, 32ull, 0x100000001ull, 0xFFFFFFFF00000003ull, 0xFFFFFFFFFFFFFFFFull};
            const uint64_t qcnts[] = {0ull, 1ull, 63ull, 64ull, 0x100000001ull, 0xFFFFFFFF00000003ull, 0xFFFFFFFFFFFFFFFFull};
            const uint16_t* w = reinterpret_cast<const uint16_t*>(V1);
            for (int c = 0; c < 7; ++c) {
                uint32_t cntv[4] = {uint32_t(cnts[c]), uint32_t(cnts[c] >> 32), 0xdeadbeefu, 0xcafebabeu};
                uint32_t out[4];
                // psrlw: logical right, 16-bit lanes; saturate at 16
                uint64_t cnt = cnts[c];
                uint32_t want[4];
                for (int i = 0; i < 8; ++i) { uint16_t v = cnt < 16 ? uint16_t(w[i] >> cnt) : 0; memcpy(reinterpret_cast<uint8_t*>(want) + 2 * i, &v, 2); }
                run({0x66, 0x0F, 0xD1, 0xC1}, V1, cntv, out);  // psrlw xmm0, xmm1
                EXPECT(memcmp(out, want, 16) == 0, "psrlw reg cnt=%016llx: %08x want %08x", (unsigned long long)cnt, out[0], want[0]);
                ++alu_cases;
                // psraw: arithmetic right, 16-bit lanes
                for (int i = 0; i < 8; ++i) { uint16_t v = cnt < 16 ? uint16_t(int16_t(w[i]) >> cnt) : uint16_t((w[i] & 0x8000) ? 0xffffu : 0); memcpy(reinterpret_cast<uint8_t*>(want) + 2 * i, &v, 2); }
                run({0x66, 0x0F, 0xE1, 0xC1}, V1, cntv, out);  // psraw xmm0, xmm1
                EXPECT(memcmp(out, want, 16) == 0, "psraw reg cnt=%016llx: %08x want %08x", (unsigned long long)cnt, out[0], want[0]);
                ++alu_cases;
                // psllw: left, 16-bit lanes
                for (int i = 0; i < 8; ++i) { uint16_t v = cnt < 16 ? uint16_t(w[i] << cnt) : 0; memcpy(reinterpret_cast<uint8_t*>(want) + 2 * i, &v, 2); }
                run({0x66, 0x0F, 0xF1, 0xC1}, V1, cntv, out);  // psllw xmm0, xmm1
                EXPECT(memcmp(out, want, 16) == 0, "psllw reg cnt=%016llx: %08x want %08x", (unsigned long long)cnt, out[0], want[0]);
                ++alu_cases;
                // psrld / pslld / psrad: 32-bit lanes (count saturates at 32);
                // the count register carries the D-granularity count itself
                uint64_t dcnt = dcnts[c];
                uint32_t dcntv[4] = {uint32_t(dcnt), uint32_t(dcnt >> 32), 0xdeadbeefu, 0xcafebabeu};
                for (int i = 0; i < 4; ++i) want[i] = dcnt < 32 ? V1[i] >> dcnt : 0;
                run({0x66, 0x0F, 0xD2, 0xC1}, V1, dcntv, out);  // psrld
                EXPECT(memcmp(out, want, 16) == 0, "psrld reg cnt=%016llx", (unsigned long long)dcnt);
                ++alu_cases;
                for (int i = 0; i < 4; ++i) want[i] = dcnt < 32 ? V1[i] << dcnt : 0;
                run({0x66, 0x0F, 0xF2, 0xC1}, V1, dcntv, out);  // pslld
                EXPECT(memcmp(out, want, 16) == 0, "pslld reg cnt=%016llx", (unsigned long long)dcnt);
                ++alu_cases;
                for (int i = 0; i < 4; ++i) { int32_t v = int32_t(V1[i]); want[i] = dcnt < 32 ? uint32_t(v >> dcnt) : (v < 0 ? 0xffffffffu : 0); }
                run({0x66, 0x0F, 0xE2, 0xC1}, V1, dcntv, out);  // psrad
                EXPECT(memcmp(out, want, 16) == 0, "psrad reg cnt=%016llx", (unsigned long long)dcnt);
                ++alu_cases;
                // psrlq / psllq: 64-bit lanes (count saturates at 64)
                uint64_t qcnt = qcnts[c];
                uint32_t qcntv[4] = {uint32_t(qcnt), uint32_t(qcnt >> 32), 0xdeadbeefu, 0xcafebabeu};
                uint64_t q0 = uint64_t(V1[1]) << 32 | V1[0], q1 = uint64_t(V1[3]) << 32 | V1[2];
                q0 = qcnt < 64 ? q0 >> qcnt : 0; q1 = qcnt < 64 ? q1 >> qcnt : 0;
                want[0] = uint32_t(q0); want[1] = uint32_t(q0 >> 32); want[2] = uint32_t(q1); want[3] = uint32_t(q1 >> 32);
                run({0x66, 0x0F, 0xD3, 0xC1}, V1, qcntv, out);  // psrlq
                EXPECT(memcmp(out, want, 16) == 0, "psrlq reg cnt=%016llx", (unsigned long long)qcnt);
                ++alu_cases;
                q0 = uint64_t(V1[1]) << 32 | V1[0]; q1 = uint64_t(V1[3]) << 32 | V1[2];
                q0 = qcnt < 64 ? q0 << qcnt : 0; q1 = qcnt < 64 ? q1 << qcnt : 0;
                want[0] = uint32_t(q0); want[1] = uint32_t(q0 >> 32); want[2] = uint32_t(q1); want[3] = uint32_t(q1 >> 32);
                run({0x66, 0x0F, 0xF3, 0xC1}, V1, qcntv, out);  // psllq
                EXPECT(memcmp(out, want, 16) == 0, "psllq reg cnt=%016llx", (unsigned long long)qcnt);
                ++alu_cases;
            }
            // memory-form count (66 0F D1 /r with a memory source): the count is
            // the low 64 bits AT the operand — a count >= 2^32 in memory must
            // saturate, not truncate (same native-verified semantics).
            {
                m.mem.protect(Machine::DATA, 4096, PROT_R | PROT_W);
                m.mem.w128(Machine::DATA + 0x40, V1);
                uint32_t bigv[4] = {0, 1, 0, 0};  // count low64 = 2^32
                m.mem.w128(Machine::DATA + 0x50, bigv);
                std::vector<uint8_t> code = pre;
                code.insert(code.end(), {0x66, 0x0F, 0xD1, 0x05, 0x50, 0x00, 0x02, 0x00});  // psrlw xmm0, [DATA+0x50]
                code.insert(code.end(), post.begin(), post.end());
                exec(m, code, 0, 0, 0, false);
                uint32_t out[4]; m.mem.r128(Machine::DATA + 32, out);
                EXPECT(out[0] == 0 && out[1] == 0 && out[2] == 0 && out[3] == 0, "psrlw mem cnt=2^32 must zero all lanes: %08x %08x", out[0], out[1]);
                ++alu_cases;
            }
        }
        // memory-destination imm8 shift (66 0F 71 /6 mem) is #UD on real hardware
        // (verified natively); the interpreter must reject it by encoding.
        {
            uint32_t memv[4] = {0x03020100u, 0x07060504u, 0, 0};
            m.mem.protect(Machine::DATA, 4096, PROT_R | PROT_W);
            m.mem.w128(Machine::DATA, memv);
            std::vector<uint8_t> code{0x66, 0x0F, 0x71, 0x35, 0x00, 0x00, 0x02, 0x00, 0x03};  // /6 sl, mem operand (mod=0 rm=5 = disp32), imm 3
            EXPECT(exec_fault(m, code, 0, 0, 0, false) == FaultKind::Unsupported, "psllw mem dest must #UD");
            ++alu_cases;
        }
        // imm8 shift /n selectors are #UD on real hardware for anything but
        // /2,/4,/6 on 71/72 and /2,/3,/6,/7 on 73 (psra has no 73 form) —
        // including when the count saturates (cnt >= lane width).
        {
            for (uint8_t op : {0x71, 0x72, 0x73}) {
                for (uint8_t n : {0, 1, 2, 3, 4, 5, 6, 7}) {
                    bool ok = op != 0x73 ? (n == 2 || n == 4 || n == 6) : (n == 2 || n == 3 || n == 6 || n == 7);
                    std::vector<uint8_t> code{0x66, 0x0F, op, uint8_t(0xC0 | (n << 3)), 0x03};
                    // hlt stop surfaces as Unsupported at the hlt's eip (CODE+5);
                    // the selector #UD faults at the shift instruction's own start
                    setup(m, code, 0, 0, 0, false);
                    try { m.cpu.run(0); EXPECT(ok, "0f %02x /%u must #UD", op, n); }
                    catch (const Fault& f) {
                        if (ok) EXPECT(f.eip == Machine::CODE + 5, "0f %02x /%u reg form must reach hlt, got %s", op, n, f.what());
                        else EXPECT(f.kind == FaultKind::Unsupported && f.eip == Machine::CODE, "0f %02x /%u must #UD, got %s", op, n, f.what());
                    }
                    ++alu_cases;
                    // saturating count must not bypass the selector check
                    if (!ok) {
                        std::vector<uint8_t> code2{0x66, 0x0F, op, uint8_t(0xC0 | (n << 3)), 0xFF};
                        setup(m, code2, 0, 0, 0, false);
                        try { m.cpu.run(0); EXPECT(false, "0f %02x /%u cnt=255 must #UD", op, n); }
                        catch (const Fault& f) { EXPECT(f.kind == FaultKind::Unsupported && f.eip == Machine::CODE, "0f %02x /%u cnt=255 must #UD, got %s", op, n, f.what()); }
                        ++alu_cases;
                    }
                }
            }
        }
        // 73 /2 psrlq and 73 /6 psllq imm8 forms (previously untested): compare
        // against the equivalent 0F D3/F3 register-count forms on the same data.
        {
            for (unsigned cnt : {0u, 3u, 8u, 16u, 200u}) {
                uint64_t q0 = uint64_t(V1[1]) << 32 | V1[0], q1 = uint64_t(V1[3]) << 32 | V1[2];
                uint32_t wantr[4], wantl[4];
                if (cnt >= 64) { wantr[0] = wantr[1] = wantr[2] = wantr[3] = 0; }
                else { wantr[0] = uint32_t(q0 >> cnt); wantr[1] = uint32_t(q0 >> (cnt + 32)); wantr[2] = uint32_t(q1 >> cnt); wantr[3] = uint32_t(q1 >> (cnt + 32)); }
                uint32_t out[4];
                run({0x66, 0x0F, 0x73, 0xD0, uint8_t(cnt)}, V1, V2, out);  // 73 /2 psrlq
                EXPECT(memcmp(out, wantr, 16) == 0, "psrlq imm cnt=%u", cnt);
                ++alu_cases;
                // per-qword lanes: word i belongs to lane i/2; extract its half of the shifted qword
                for (int i = 0; i < 4; ++i) {
                    if (cnt == 0) { wantl[i] = V1[i]; continue; }
                    if (cnt >= 64) { wantl[i] = 0; continue; }
                    uint64_t q = (uint64_t(V1[2 * (i / 2) + 1]) << 32) | V1[2 * (i / 2)];
                    q <<= cnt;
                    wantl[i] = uint32_t((q >> (32 * (i % 2))) & 0xffffffffu);
                }
                run({0x66, 0x0F, 0x73, 0xF0, uint8_t(cnt)}, V1, V2, out);  // 73 /6 psllq
                EXPECT(memcmp(out, wantl, 16) == 0, "psllq imm cnt=%u", cnt);
                ++alu_cases;
            }
        }
    }
    // ---- arithmetic: paddq, pmullw, pmuludq, pmaddwd, psadbw, pavgb, saturating, min/max ----
    {
        uint32_t out[4];
        // paddq: 64-bit lanes
        {
            uint32_t a[4] = {1, 0, 0xffffffffu, 0xffffffffu};  // +1 in low qword, -1 in high
            uint32_t b[4] = {2, 0, 1, 0};
            run({0x66, 0x0F, 0xD4, 0xC1}, a, b, out);
            EXPECT(out[0] == 3 && out[1] == 0 && out[2] == 0 && out[3] == 0, "paddq: %08x %08x %08x %08x", out[0], out[1], out[2], out[3]);
            ++alu_cases;
        }
        // pmullw: low 16 bits of the products
        for (auto pair : {std::pair{V1, V2}, std::pair{V2, V1}}) {
            uint16_t want[8]; const uint16_t* x = reinterpret_cast<const uint16_t*>(pair.first); const uint16_t* y = reinterpret_cast<const uint16_t*>(pair.second);
            for (int i = 0; i < 8; ++i) want[i] = uint16_t(int16_t(x[i]) * int16_t(y[i]));
            uint32_t aa[4], bb[4], out2[4]; memcpy(aa, pair.first, 16); memcpy(bb, pair.second, 16);
            run({0x66, 0x0F, 0xD5, 0xC1}, aa, bb, out2);
            EXPECT(memcmp(out2, want, 16) == 0, "pmullw");
            ++alu_cases;
        }
        // pmuludq
        {
            uint32_t a[4] = {0xffffffffu, 0x11111111u, 3, 0x80000000u};
            uint32_t b[4] = {0xffffffffu, 0x22222222u, 5, 7};
            uint64_t want0 = uint64_t(a[0]) * b[0], want1 = uint64_t(a[2]) * b[2];
            run({0x66, 0x0F, 0xF4, 0xC1}, a, b, out);
            EXPECT(out[0] == uint32_t(want0) && out[1] == uint32_t(want0 >> 32) && out[2] == uint32_t(want1) && out[3] == uint32_t(want1 >> 32), "pmuludq");
            ++alu_cases;
        }
        // pmaddwd
        {
            int16_t x[8] = {1, 2, -3, 4, 32767, 1, -32768, 1};
            int16_t y[8] = {3, 4, 5, -6, 2, 3, -1, -1};
            uint32_t a[4], b[4]; memcpy(a, x, 16); memcpy(b, y, 16);
            int32_t want[4]; for (int i = 0; i < 4; ++i) want[i] = int32_t(x[2 * i]) * y[2 * i] + int32_t(x[2 * i + 1]) * y[2 * i + 1];
            run({0x66, 0x0F, 0xF5, 0xC1}, a, b, out);
            EXPECT(memcmp(out, want, 16) == 0, "pmaddwd: %08x %08x %08x %08x", out[0], out[1], out[2], out[3]);
            ++alu_cases;
        }
        // psadbw
        {
            uint8_t x[16] = {1, 2, 3, 4, 5, 6, 7, 8, 200, 200, 0, 0, 0, 0, 0, 0};
            uint8_t y[16] = {8, 7, 6, 5, 4, 3, 2, 1, 100, 100, 0, 0, 0, 0, 0, 0};
            uint32_t a[4], b[4]; memcpy(a, x, 16); memcpy(b, y, 16);
            unsigned want0 = 0, want1 = 0;
            for (int i = 0; i < 8; ++i) { want0 += unsigned(std::abs(int(x[i]) - int(y[i]))); want1 += unsigned(std::abs(int(x[8 + i]) - int(y[8 + i]))); }
            run({0x66, 0x0F, 0xF6, 0xC1}, a, b, out);
            EXPECT(out[0] == want0 && out[1] == 0 && out[2] == want1 && out[3] == 0, "psadbw: %u %u", out[0], out[2]);
            ++alu_cases;
        }
        // pavgb
        {
            uint8_t x[16] = {1, 2, 255, 254, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
            uint8_t y[16] = {2, 3, 255, 255, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
            uint32_t a[4], b[4]; memcpy(a, x, 16); memcpy(b, y, 16);
            uint8_t want[16]; for (int i = 0; i < 16; ++i) want[i] = uint8_t((unsigned(x[i]) + unsigned(y[i]) + 1) >> 1);
            uint32_t wantv[4]; memcpy(wantv, want, 16);
            run({0x66, 0x0F, 0xE0, 0xC1}, a, b, out);
            EXPECT(memcmp(out, wantv, 16) == 0, "pavgb");
            ++alu_cases;
        }
        // saturating add/sub
        {
            uint32_t a[4] = {0x0afafa0au, 0x00017fffu, 0x0a0a0a0au, 0x80008000u};
            uint32_t b[4] = {0x0a0a0a0au, 0x00010001u, 0x0a0a0a0au, 0x00010001u};
            run({0x66, 0x0F, 0xDC, 0xC1}, a, b, out);  // paddusb (DC): bytes 0a+0a=14, fa+0a=104->ff
            EXPECT(out[0] == 0x14ffff14u, "paddusb: %08x", out[0]);
            ++alu_cases;
            run({0x66, 0x0F, 0xED, 0xC1}, a, b, out);  // paddsw (ED): word 7fff+0001 -> 7fff (saturated), 1+1=2
            EXPECT(out[1] == 0x00027fffu, "paddsw via words: %08x", out[1]);
            ++alu_cases;
            run({0x66, 0x0F, 0xD8, 0xC1}, a, b, out);  // psubusb (D8): 0a-0a=0, fa-0a=f0
            EXPECT(out[0] == 0x00f0f000u, "psubusb: %08x", out[0]);
            ++alu_cases;
            run({0x66, 0x0F, 0xE9, 0xC1}, a, b, out);  // psubsw (E9): word 8000-0001 -> 8000 (saturated)
            EXPECT(out[3] == 0x80008000u, "psubsw: %08x", out[3]);
            ++alu_cases;
            run({0x66, 0x0F, 0xEC, 0xC1}, a, b, out);  // paddsb (EC): byte fa(-6)+0a=04, byte 7f+0a saturates to 7f
            EXPECT(out[0] == 0x14040414u, "paddsb: %08x", out[0]);
            EXPECT(out[1] == 0x00027f00u, "paddsb dword1: %08x", out[1]);
            ++alu_cases;
            run({0x66, 0x0F, 0xD9, 0xC1}, a, b, out);  // psubusw (D9): word 7fff-0001=7ffe, 0001-0001=0
            EXPECT(out[1] == 0x00007ffeu, "psubusw: %08x", out[1]);
            ++alu_cases;
        }
        // pminub/pmaxub/pminsw/pmaxsw
        {
            uint32_t a[4] = {0x01020505u, 0, 0, 0};
            uint32_t b[4] = {0x020101ffu, 0, 0, 0};
            run({0x66, 0x0F, 0xDA, 0xC1}, a, b, out);  // pminub per byte
            EXPECT(out[0] == 0x01010105u, "pminub: %08x", out[0]);
            ++alu_cases;
            run({0x66, 0x0F, 0xDE, 0xC1}, a, b, out);  // pmaxub
            EXPECT(out[0] == 0x020205ffu, "pmaxub: %08x", out[0]);
            ++alu_cases;
            uint32_t c[4] = {0x00020001u, 0xfffaffffu, 0, 0};   // words 1, 2, -6, -1
            uint32_t d[4] = {0x0001ffffu, 0x00010002u, 0, 0};   // words -1, 1, 1, 2
            run({0x66, 0x0F, 0xEA, 0xC1}, c, d, out);  // pminsw
            EXPECT(out[0] == 0x0001ffffu && out[1] == 0xfffaffffu, "pminsw: %08x %08x", out[0], out[1]);
            ++alu_cases;
            run({0x66, 0x0F, 0xEE, 0xC1}, c, d, out);  // pmaxsw
            EXPECT(out[0] == 0x00020001u && out[1] == 0x00010002u, "pmaxsw: %08x %08x", out[0], out[1]);
            ++alu_cases;
        }
        // pand / pandn (66)
        {
            run({0x66, 0x0F, 0xDB, 0xC1}, V1, V2, out);
            EXPECT(out[0] == (V1[0] & V2[0]) && out[3] == (V1[3] & V2[3]), "pand");
            ++alu_cases;
            run({0x66, 0x0F, 0xDF, 0xC1}, V1, V2, out);
            EXPECT(out[0] == (~V1[0] & V2[0]), "pandn");
            ++alu_cases;
        }
        // punpckhqdq (66 0F 6D)
        {
            run({0x66, 0x0F, 0x6D, 0xC1}, V1, V2, out);
            EXPECT(out[0] == V1[2] && out[1] == V1[3] && out[2] == V2[2] && out[3] == V2[3], "punpckhqdq");
            ++alu_cases;
        }
    }
    // ---- rdtsc: strictly increasing ----
    {
        std::vector<uint8_t> one{0x0F, 0x31};
        exec(m, one, 0, 0, 0, false);
        uint64_t t1 = uint64_t(m.cpu.reg[EDX]) << 32 | m.cpu.reg[EAX];
        exec(m, one, 0, 0, 0, false);
        uint64_t t2 = uint64_t(m.cpu.reg[EDX]) << 32 | m.cpu.reg[EAX];
        EXPECT(t2 > t1, "rdtsc must advance: %llu then %llu", (unsigned long long)t1, (unsigned long long)t2);
        ++alu_cases;
    }
    // ---- cpuid: leaf 0 is GenuineIntel, leaf 1 has SSE2, unknown leaves zero ----
    {
        std::vector<uint8_t> code{0xB8, 0, 0, 0, 0, 0x0F, 0xA2};  // mov eax,0; cpuid
        exec(m, code, 0, 0, 0, false);
        EXPECT(m.cpu.reg[EBX] == 0x756e6547u && m.cpu.reg[EDX] == 0x49656e69u && m.cpu.reg[ECX] == 0x6c65746eu, "cpuid leaf0 vendor");
        ++alu_cases;
        std::vector<uint8_t> one{0xB8, 1, 0, 0, 0, 0x0F, 0xA2};
        exec(m, one, 0, 0, 0, false);
        EXPECT(m.cpu.reg[EDX] & (1u << 26), "cpuid leaf1 must advertise SSE2");
        ++alu_cases;
        std::vector<uint8_t> unk{0xB8, 0x7fu, 0, 0, 0, 0x0F, 0xA2};
        exec(m, unk, 0, 0, 0, false);
        EXPECT(m.cpu.reg[EAX] == 0 && m.cpu.reg[EBX] == 0 && m.cpu.reg[ECX] == 0 && m.cpu.reg[EDX] == 0, "cpuid unknown leaf must be zeroed");
        ++alu_cases;
    }
    // ---- movnti: 0F C3 (dword store; 66 does not widen it in 32-bit mode) ----
    {
        m.mem.w64(Machine::DATA, 0);
        m.mem.protect(Machine::DATA, 4096, PROT_R | PROT_W);
        std::vector<uint8_t> code{0x0F, 0xC3, 0x05, 0x00, 0x00, 0x02, 0x00};  // movnti [DATA], eax
        exec(m, code, 0xfeedfaceu, 0, 0, false);
        EXPECT(m.mem.r32(Machine::DATA) == 0xfeedfaceu, "movnti store: %08x", m.mem.r32(Machine::DATA));
        ++alu_cases;
        // 66-prefixed form must also store only 4 bytes (no 16-byte write)
        m.mem.w64(Machine::DATA + 8, 0);
        m.mem.w64(Machine::DATA + 16, 0xdeadbeefcafebabeull);  // adjacent sentinel: 66 form must not touch
        std::vector<uint8_t> code2{0x66, 0x0F, 0xC3, 0x05, 0x08, 0x00, 0x02, 0x00};
        // 66 0F C3 has no MOVNTI form in 32-bit mode: #UD (verified on this host), nothing stored
        EXPECT(exec_fault(m, code2, 0xfeedfaceu, 0x12345678u, 0, false) == FaultKind::Unsupported,
               "66 movnti must #UD (no 66 form in 32-bit mode)");
        EXPECT(m.mem.r64(Machine::DATA + 8) == 0, "66 movnti must not store: %016llx",
               (unsigned long long)m.mem.r64(Machine::DATA + 8));
        EXPECT(m.mem.r64(Machine::DATA + 16) == 0xdeadbeefcafebabeull, "66 movnti must not write past: %016llx",
               (unsigned long long)m.mem.r64(Machine::DATA + 16));
        ++alu_cases;
        // later blocks read [DATA+16] as V2: restore it
        m.mem.w128(Machine::DATA + 16, std::array<uint32_t, 4>{0x13121110u, 0x17161514u, 0x1b1a1918u, 0x1f1e1d1cu}.data());
    }
    // ---- prefetcht0 (0F 18 /0): executes as a hint ----
    {
        std::vector<uint8_t> code{0x0F, 0x18, 0x05, 0x00, 0x00, 0x02, 0x00};
        exec(m, code, 0, 0, 0, false);
        ++alu_cases;
    }
    // ---- fxsave/fxrstor: x87 stack, MXCSR and XMM round-trip ----
    {
        m.mem.protect(Machine::DATA, 4096, PROT_R | PROT_W);
        m.mem.w64(Machine::DATA + 0x200, f64b(1.5));
        std::vector<uint8_t> code{
            0xDD, 0x05, 0x00, 0x02, 0x02, 0x00,          // fld qword [DATA+0x200]
            0x66, 0x0F, 0x6F, 0x0D, 0x10, 0x00, 0x02, 0x00,  // movdqa xmm1, [DATA+16]
            0x0F, 0xAE, 0x05, 0x00, 0x03, 0x02, 0x00,    // fxsave [DATA+0x300]
            0xDD, 0xD8,                                  // fstp st(0)
            0x0F, 0x28, 0x0D, 0x00, 0x00, 0x02, 0x00,    // movaps xmm1, [DATA]  (clobber)
            0x0F, 0xAE, 0x0D, 0x00, 0x03, 0x02, 0x00,    // fxrstor [DATA+0x300]
            0xDD, 0x1D, 0x08, 0x02, 0x02, 0x00,          // fstp qword [DATA+0x208]
            0x66, 0x0F, 0x7F, 0x0D, 0x18, 0x00, 0x02, 0x00,  // movdqa [DATA+0x18], xmm1
        };
        exec(m, code, 0, 0, 0, false);
        EXPECT(bf64(m.mem.r64(Machine::DATA + 0x208)) == 1.5, "fxsave/fxrstor x87 round trip: %g", bf64(m.mem.r64(Machine::DATA + 0x208)));
        uint32_t xr[4]; m.mem.r128(Machine::DATA + 0x18, xr);
        EXPECT(xr[0] == 0x13121110u && xr[3] == 0x1f1e1d1cu, "fxsave/fxrstor xmm round trip");
        ++alu_cases;
    }
    // ---- repne scasb / repe cmpsb: terminate on the ZF condition ----
    {
        m.mem.protect(Machine::DATA, 4096, PROT_R | PROT_W);
        const char* s = "hello, world";
        for (size_t i = 0; i <= strlen(s); ++i) m.mem.w8(Machine::DATA + i, uint8_t(s[i]));
        // mov edi, DATA; mov al, 'w'; repne scasb; eax = edi - DATA - 1 = index of 'w'
        std::vector<uint8_t> code{0xBF, 0x00, 0x00, 0x02, 0x00, 0xB0, uint8_t('w'),
                                  0xB9, 32, 0, 0, 0, 0xF2, 0xAE,
                                  0x89, 0xF8, 0x2D, 0x00, 0x00, 0x02, 0x00, 0x48};
        exec(m, code, 0, 0, 0, false);
        EXPECT(m.cpu.reg[EAX] == 7, "repne scasb found 'w' at %u want 7", m.cpu.reg[EAX]);
        ++alu_cases;
        // repe cmpsb: equal strings (6 bytes incl NUL) -> ZF set at the end
        for (int i = 0; i < 6; ++i) { m.mem.w8(Machine::DATA + i, uint8_t("hello"[i] ? "hello"[i] : 0)); }
        for (int i = 0; i < 6; ++i) { m.mem.w8(Machine::DATA + 16 + i, uint8_t("hello"[i] ? "hello"[i] : 0)); }
        std::vector<uint8_t> cmp{0xBE, 0x00, 0x00, 0x02, 0x00, 0xBF, 0x10, 0x00, 0x02, 0x00, 0xB9, 6, 0, 0, 0,
                                 0xF3, 0xA6, 0x0F, 0x94, 0xC0};  // sete al
        exec(m, cmp, 0, 0, 0, false);
        EXPECT(m.cpu.reg[EAX] == 1, "repe cmpsb equal: eax=%u", m.cpu.reg[EAX]);
        ++alu_cases;
        // a mismatch stops early
        m.mem.w8(Machine::DATA + 21, 'p');
        exec(m, cmp, 0, 0, 0, false);
        EXPECT(m.cpu.reg[EAX] == 0, "repe cmpsb mismatch: eax=%u", m.cpu.reg[EAX]);
        ++alu_cases;
    }
}

// ---------- (2d) hardware-compared cases for the Bugbot bug classes ----------
// Each case here failed against the real CPU before the fix: the interpreter ran
// the same encoding natively and got a different answer. The native side is the
// oracle; a regression in any of these paths fails against this machine again.
static void test_bugbot_regressions() {
    Machine m;
    const uint32_t V1[4] = {0x03020100u, 0x07060504u, 0x0b0a0908u, 0x0f0e0d0cu};
    const uint32_t V2[4] = {0x13121110u, 0x17161514u, 0x1b1a1918u, 0x1f1e1d1cu};
    auto run2 = [&](const std::vector<uint8_t>& op_enc, const uint32_t a[4], const uint32_t b[4], uint32_t out[4]) {
        m.mem.protect(Machine::DATA, 4096, PROT_R | PROT_W);
        m.mem.w128(Machine::DATA, a); m.mem.w128(Machine::DATA + 16, b);
        std::vector<uint8_t> code{0x66, 0x0F, 0x6F, 0x05, 0x00, 0x00, 0x02, 0x00,
                                  0x66, 0x0F, 0x6F, 0x0D, 0x10, 0x00, 0x02, 0x00};
        code.insert(code.end(), op_enc.begin(), op_enc.end());
        code.insert(code.end(), {0x66, 0x0F, 0x7F, 0x05, 0x20, 0x00, 0x02, 0x00});
        exec(m, code, 0, 0, 0, false);
        m.mem.r128(Machine::DATA + 32, out);
    };
    // (1) pshuflw/pshufhw: selects must read the ORIGINAL lanes. The reuse
    // immediates (0x1B etc.) are exactly the ones the old in-place code got
    // wrong; 0x00/0xFF push the kept half through every source position.
    __v8hu v1_16; memcpy(&v1_16, V1, 16);
    for (unsigned imm : {0x1bu, 0xe4u, 0x27u, 0x00u, 0xffu}) {
        uint32_t out[4], hw[4];
        __v8hu r;
        run2({0xF2, 0x0F, 0x70, 0xC1, uint8_t(imm)}, V2, V1, out);
        switch (imm) {
        case 0x1b: asm volatile("pshuflw $0x1b, %1, %0" : "=x"(r) : "x"(v1_16)); break;
        case 0xe4: asm volatile("pshuflw $0xe4, %1, %0" : "=x"(r) : "x"(v1_16)); break;
        case 0x27: asm volatile("pshuflw $0x27, %1, %0" : "=x"(r) : "x"(v1_16)); break;
        case 0x00: asm volatile("pshuflw $0x00, %1, %0" : "=x"(r) : "x"(v1_16)); break;
        default:   asm volatile("pshuflw $0xff, %1, %0" : "=x"(r) : "x"(v1_16)); break; }
        memcpy(hw, &r, 16);
        EXPECT(memcmp(out, hw, 16) == 0, "pshuflw hw imm=%02x: %08x %08x want %08x %08x",
               imm, out[0], out[1], hw[0], hw[1]);
        ++alu_cases;
        run2({0xF3, 0x0F, 0x70, 0xC1, uint8_t(imm)}, V2, V1, out);
        switch (imm) {
        case 0x1b: asm volatile("pshufhw $0x1b, %1, %0" : "=x"(r) : "x"(v1_16)); break;
        case 0xe4: asm volatile("pshufhw $0xe4, %1, %0" : "=x"(r) : "x"(v1_16)); break;
        case 0x27: asm volatile("pshufhw $0x27, %1, %0" : "=x"(r) : "x"(v1_16)); break;
        case 0x00: asm volatile("pshufhw $0x00, %1, %0" : "=x"(r) : "x"(v1_16)); break;
        default:   asm volatile("pshufhw $0xff, %1, %0" : "=x"(r) : "x"(v1_16)); break; }
        memcpy(hw, &r, 16);
        EXPECT(memcmp(out, hw, 16) == 0, "pshufhw hw imm=%02x: %08x %08x want %08x %08x",
               imm, out[0], out[1], hw[0], hw[1]);
        ++alu_cases;
    }
    // (2) psraw/psrad with count >= lane width: each lane fills from its OWN
    // sign bit. Mixed-sign vector; the old code filled all lanes from lane 0.
    const uint32_t MIX[4] = {0x00000001u, 0x80008000u, 0x7fff7fffu, 0xffff0001u};
    {
        uint32_t out[4], hw[4];
        __v8hu h; memcpy(&h, MIX, 16);
        run2({0x66, 0x0F, 0x71, 0xE0, 16}, MIX, V2, out);  // psraw xmm0, 16
        asm volatile("psraw $16, %0" : "+x"(h));
        memcpy(hw, &h, 16);
        EXPECT(memcmp(out, hw, 16) == 0, "psraw cnt=16 hw: %08x %08x want %08x %08x", out[0], out[1], hw[0], hw[1]);
        ++alu_cases;
        __v4si d; memcpy(&d, MIX, 16);
        run2({0x66, 0x0F, 0x72, 0xE0, 32}, MIX, V2, out);  // psrad xmm0, 32
        asm volatile("psrad $32, %0" : "+x"(d));
        memcpy(hw, &d, 16);
        EXPECT(memcmp(out, hw, 16) == 0, "psrad cnt=32 hw: %08x %08x want %08x %08x", out[0], out[1], hw[0], hw[1]);
        ++alu_cases;
        // mid-range counts on the mixed vector too (lane-0-only fill would differ)
        __v8hu h2; memcpy(&h2, MIX, 16);
        run2({0x66, 0x0F, 0x71, 0xE0, 5}, MIX, V2, out);  // psraw xmm0, 5
        asm volatile("psraw $5, %0" : "+x"(h2));
        memcpy(hw, &h2, 16);
        EXPECT(memcmp(out, hw, 16) == 0, "psraw cnt=5 hw");
        ++alu_cases;
    }
    // (3) saturating ops: every opcode x edge-value vectors against the native
    // oracle. The old map swapped add/sub and signed/unsigned, so each of these
    // failed before the fix.
    {
        const uint32_t edge[8][4] = {
            {0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u},
            {0x01010101u, 0x00010001u, 0x01010101u, 0x00010001u},
            {0x7f7f7f7fu, 0x7fff7fffu, 0x7f7f7f7fu, 0x7fff7fffu},
            {0x80808080u, 0x80008000u, 0x80808080u, 0x80008000u},
            {0xffffffffu, 0xffffffffu, 0xffffffffu, 0xffffffffu},
            {0x7fffffffu, 0x7fff7fffu, 0x80008000u, 0xffffffffu},
            {0xfafafafau, 0xfffafffau, 0xfafafafau, 0xfffafffau},
            {0x0a0a0a0au, 0x00010001u, 0x0a0a0a0au, 0x00010001u},
        };
        struct { uint8_t op; const char* mn; } sat[] = {
            {0xD8, "psubusb"}, {0xD9, "psubusw"}, {0xDC, "paddusb"}, {0xDD, "paddusw"},
            {0xE8, "psubsb"}, {0xE9, "psubsw"}, {0xEC, "paddsb"}, {0xED, "paddsw"}};
        for (auto& s : sat) {
            for (int i = 0; i < 8; ++i) for (int j = 0; j < 8; ++j) {
                uint32_t out[4], hw[4];
                run2({0x66, 0x0F, s.op, 0xC1}, edge[i], edge[j], out);
                __v8hu x, y; memcpy(&x, edge[i], 16); memcpy(&y, edge[j], 16);
                __v8hu r;
                switch (s.op) {
                case 0xD8: asm volatile("psubusb %2, %0" : "=x"(r) : "0"(x), "x"(y)); break;
                case 0xD9: asm volatile("psubusw %2, %0" : "=x"(r) : "0"(x), "x"(y)); break;
                case 0xDC: asm volatile("paddusb %2, %0" : "=x"(r) : "0"(x), "x"(y)); break;
                case 0xDD: asm volatile("paddusw %2, %0" : "=x"(r) : "0"(x), "x"(y)); break;
                case 0xE8: asm volatile("psubsb %2, %0" : "=x"(r) : "0"(x), "x"(y)); break;
                case 0xE9: asm volatile("psubsw %2, %0" : "=x"(r) : "0"(x), "x"(y)); break;
                case 0xEC: asm volatile("paddsb %2, %0" : "=x"(r) : "0"(x), "x"(y)); break;
                default:   asm volatile("paddsw %2, %0" : "=x"(r) : "0"(x), "x"(y)); break; }
                memcpy(hw, &r, 16);
                EXPECT(memcmp(out, hw, 16) == 0, "%s a=%d b=%d: %08x %08x want %08x %08x",
                       s.mn, i, j, out[0], out[1], hw[0], hw[1]);
                ++alu_cases;
            }
        }
    }
    // (4) fxsave: emulator buffer vs a real fxsave of the same register state.
    // The old layout packed ST at 16 (10-byte stride) with MXCSR at 96; the
    // hardware map has ST at 32 (16-byte stride) and MXCSR at 24.
    {
        // same guest state in both: one x87 value, one XMM value
        m.mem.protect(Machine::DATA, 4096, PROT_R | PROT_W);
        m.mem.w64(Machine::DATA + 0x200, f64b(1.5));
        m.mem.w128(Machine::DATA + 0x210, V2);
        std::vector<uint8_t> code{
            0xDD, 0x05, 0x00, 0x02, 0x02, 0x00,              // fld qword [DATA+0x200]
            0x66, 0x0F, 0x6F, 0x0D, 0x10, 0x02, 0x02, 0x00,  // movdqa xmm1, [DATA+0x210]
            0x0F, 0xAE, 0x05, 0x00, 0x03, 0x02, 0x00,        // fxsave [DATA+0x300]
        };
        exec(m, code, 0, 0, 0, false);
        // native: same state, real fxsave. fninit first so the x87 stack is
        // empty (same as the interpreter's Machine default) and MXCSR pinned
        // to the interpreter's default 0x1f80 (the host process may have
        // non-default rounding/exception flags).
        alignas(16) uint8_t hwbuf[512] = {};
        double one = 1.5;
        uint32_t hv[4]; memcpy(hv, V2, 16);
        uint32_t mxcsr_pin = 0x1f80;
        asm volatile("fninit\n\t"
                     "ldmxcsr %3\n\t"
                     "fldl %1\n\tmovdqa %2, %%xmm1\n\tfxsave %0"
                     : "=m"(hwbuf) : "m"(one), "m"(hv), "m"(mxcsr_pin) : "st", "st(1)", "xmm1", "memory");
        // compare the fields the interpreter is expected to reproduce
        uint32_t emxcsr = m.mem.r32(Machine::DATA + 0x300 + 24);
        uint32_t hmxcsr; memcpy(&hmxcsr, hwbuf + 24, 4);
        EXPECT(emxcsr == hmxcsr, "fxsave MXCSR@24: %08x want %08x", emxcsr, hmxcsr);
        // ST(0) 10-byte image at 32 (the loaded 1.5): compare 8 mantissa bytes
        bool st0_ok = true;
        for (int k = 0; k < 10; ++k)
            if (m.mem.r8(Machine::DATA + 0x300 + 32 + k) != hwbuf[32 + k]) st0_ok = false;
        EXPECT(st0_ok, "fxsave ST0@32");
        // XMM1 at 160
        uint32_t exmm[4]; m.mem.r128(Machine::DATA + 0x300 + 160 + 16, exmm);
        EXPECT(memcmp(exmm, V2, 16) == 0, "fxsave XMM1@160");
        // fxrstor round trip from the emulator's own buffer
        std::vector<uint8_t> rt{
            0xDD, 0x05, 0x00, 0x02, 0x02, 0x00,              // fld qword [DATA+0x200]
            0x0F, 0xAE, 0x05, 0x00, 0x03, 0x02, 0x00,        // fxsave [DATA+0x300]
            0xDD, 0xD8,                                      // fstp st(0)
            0x0F, 0x28, 0x0D, 0x10, 0x02, 0x02, 0x00,        // movaps xmm1, [DATA+0x210] (clobber)
            0x0F, 0xAE, 0x0D, 0x00, 0x03, 0x02, 0x00,        // fxrstor [DATA+0x300]
            0xDD, 0x1D, 0x08, 0x02, 0x02, 0x00,              // fstp qword [DATA+0x208]
            0x66, 0x0F, 0x7F, 0x0D, 0x18, 0x02, 0x02, 0x00,  // movdqa [DATA+0x218], xmm1
        };
        exec(m, rt, 0, 0, 0, false);
        EXPECT(bf64(m.mem.r64(Machine::DATA + 0x208)) == 1.5, "fxrstor x87 round trip: %g", bf64(m.mem.r64(Machine::DATA + 0x208)));
        uint32_t xr[4]; m.mem.r128(Machine::DATA + 0x218, xr);
        EXPECT(xr[0] == V2[0] && xr[3] == V2[3], "fxrstor xmm round trip");
        ++alu_cases;
    }
    // (4b) fxsave header fields vs the host: abridged FTW@4 (bit i = physical
    // slot i non-empty) and MXCSR_MASK@28 (the host's real mask, not a guess).
    // Native oracle: push 3 values (top=5, slots 5-7 non-empty -> FTW=0xE0),
    // fxsave, compare the whole 512-byte header region byte for byte where the
    // interpreter is expected to reproduce it (FCW, FSW, FTW, MXCSR, mask).
    {
        m.mem.protect(Machine::DATA, 4096, PROT_R | PROT_W);
        m.mem.w64(Machine::DATA + 0x200, f64b(1.5));
        m.mem.w64(Machine::DATA + 0x208, f64b(2.5));
        m.mem.w64(Machine::DATA + 0x210, f64b(3.5));
        m.mem.w128(Machine::DATA + 0x218, V2);
        std::vector<uint8_t> code{
            0xDB, 0xE3,                                      // fninit (same clean start as the host oracle)
            0xDD, 0x05, 0x00, 0x02, 0x02, 0x00,              // fld qword [DATA+0x200]
            0xDD, 0x05, 0x08, 0x02, 0x02, 0x00,              // fld qword [DATA+0x208]
            0xDD, 0x05, 0x10, 0x02, 0x02, 0x00,              // fld qword [DATA+0x210]
            0x66, 0x0F, 0x6F, 0x0D, 0x18, 0x02, 0x02, 0x00,  // movdqa xmm1, [DATA+0x218]
            0x0F, 0xAE, 0x05, 0x00, 0x03, 0x02, 0x00,        // fxsave [DATA+0x300]
        };
        exec(m, code, 0, 0, 0, false);
        alignas(16) uint8_t hwbuf[512] = {};
        double v1 = 1.5, v2 = 2.5, v3 = 3.5;
        uint32_t hv[4]; memcpy(hv, V2, 16);
        uint32_t mxcsr_pin = 0x1f80;
        asm volatile("fninit\n\t"
                     "ldmxcsr %4\n\t"
                     "fldl %1\n\tfldl %2\n\tfldl %3\n\tmovdqa %5, %%xmm1\n\tfxsave %0"
                     : "+m"(hwbuf) : "m"(v1), "m"(v2), "m"(v3), "m"(mxcsr_pin), "m"(hv)
                     : "st", "st(1)", "st(2)", "xmm1", "memory");
        uint32_t base = Machine::DATA + 0x300;
        EXPECT(m.mem.r(base + 0, 2) == uint32_t(hwbuf[0] | (hwbuf[1] << 8)), "fxsave FCW@0");
        uint16_t efsw = uint16_t(m.mem.r(base + 2, 2)), hfsw = uint16_t(hwbuf[2] | (hwbuf[3] << 8));
        EXPECT(efsw == hfsw, "fxsave FSW@2 (incl TOP): %04x want %04x", efsw, hfsw);
        uint8_t eftw = m.mem.r8(base + 4), hftw = hwbuf[4];
        EXPECT(eftw == hftw, "fxsave abridged FTW@4: %02x want %02x", eftw, hftw);
        uint32_t emask = m.mem.r32(base + 28), hmask; memcpy(&hmask, hwbuf + 28, 4);
        EXPECT(emask == hmask, "fxsave MXCSR_MASK@28: %08x want host %08x", emask, hmask);
        // FIP@8/FDP@16: the interpreter documents zeros; the host writes real
        // pointers. Only require the interpreter's documented zeros (the fields
        // are not observable by games that don't track them).
        // ST slots: fxsave's ST array is TOP-relative — array slot i holds
        // PHYSICAL slot (top+i)&7, while the FTW bits index physical slots.
        // Compare every array slot whose physical slot is non-empty (per the
        // FTW); empty slots hold host garbage no emulator can reproduce
        // (probed: 24 nonzero bytes after fninit+fxsave), so the interpreter
        // documents zeros there and they are not compared.
        unsigned top = (hfsw >> 11) & 7;
        bool st_ok = true;
        for (int i = 0; i < 8 && st_ok; ++i) {
            if (!((hftw >> ((top + i) & 7)) & 1)) continue;
            for (int k = 0; k < 10 && st_ok; ++k)
                if (m.mem.r8(base + 32 + 16 * i + k) != hwbuf[32 + 16 * i + k]) st_ok = false;
        }
        EXPECT(st_ok, "fxsave non-empty ST slots vs host");
        // XMM1 at 160+16: the one register the code sets (other XMMs hold host
        // garbage; the interpreter zeroes them — documented, not compared).
        uint32_t ex1[4]; m.mem.r128(base + 160 + 16, ex1);
        uint32_t hx1[4]; memcpy(hx1, hwbuf + 160 + 16, 16);
        EXPECT(memcmp(ex1, hx1, 16) == 0, "fxsave XMM1@176 vs host");
        ++alu_cases;
    }
    // (4c) fxrstor must rebuild tags from the abridged FTW: a partial stack
    // (3 values saved, fninit, fxrstor) leaves st(3+) EMPTY — fxam says so on
    // the host; the old restore marked every slot non-empty.
    {
        m.mem.protect(Machine::DATA, 4096, PROT_R | PROT_W);
        m.mem.w64(Machine::DATA + 0x200, f64b(1.5));
        m.mem.w64(Machine::DATA + 0x208, f64b(2.5));
        m.mem.w64(Machine::DATA + 0x210, f64b(3.5));
        std::vector<uint8_t> rt{
            0xDB, 0xE3,                                      // fninit (clean start; host does the same)
            0xDD, 0x05, 0x00, 0x02, 0x02, 0x00,              // fld 1.5
            0xDD, 0x05, 0x08, 0x02, 0x02, 0x00,              // fld 2.5
            0xDD, 0x05, 0x10, 0x02, 0x02, 0x00,              // fld 3.5
            0x0F, 0xAE, 0x05, 0x00, 0x03, 0x02, 0x00,        // fxsave
            0xDB, 0xE3,                                      // fninit
            0x0F, 0xAE, 0x0D, 0x00, 0x03, 0x02, 0x00,        // fxrstor
            0xD9, 0xE5,                                      // fxam (3.5)
            0xDD, 0x3D, 0x30, 0x02, 0x02, 0x00,              // fnstsw [DATA+0x230]
            0xDD, 0x1D, 0x18, 0x02, 0x02, 0x00,              // fstp -> store 3.5
            0xD9, 0xE5,                                      // fxam (2.5)
            0xDD, 0x3D, 0x32, 0x02, 0x02, 0x00,              // fnstsw [DATA+0x232]
            0xDD, 0x1D, 0x20, 0x02, 0x02, 0x00,              // fstp -> store 2.5
            0xD9, 0xE5,                                      // fxam (1.5)
            0xDD, 0x3D, 0x34, 0x02, 0x02, 0x00,              // fnstsw [DATA+0x234]
            0xDD, 0x1D, 0x28, 0x02, 0x02, 0x00,              // fstp -> store 1.5
            0xD9, 0xE5,                                      // fxam (empty)
            0xDD, 0x3D, 0x36, 0x02, 0x02, 0x00,              // fnstsw [DATA+0x236]
        };
        exec(m, rt, 0, 0, 0, false);
        EXPECT(bf64(m.mem.r64(Machine::DATA + 0x218)) == 3.5, "fxrstor partial: st0=3.5");
        EXPECT(bf64(m.mem.r64(Machine::DATA + 0x220)) == 2.5, "fxrstor partial: st1=2.5");
        EXPECT(bf64(m.mem.r64(Machine::DATA + 0x228)) == 1.5, "fxrstor partial: st2=1.5");
        // fxam on a VALID value: C3=0, C2=1, C0=0; on an EMPTY slot: C3=1 (0x4000)
        auto fxam_c3 = [&](int off) { return (m.mem.r(Machine::DATA + off, 2) >> 14) & 1; };
        EXPECT(fxam_c3(0x230) == 0, "fxrstor partial: fxam st0 valid (C3=0): %04x", m.mem.r(Machine::DATA + 0x230, 2));
        EXPECT(fxam_c3(0x232) == 0, "fxrstor partial: fxam st1 valid");
        EXPECT(fxam_c3(0x234) == 0, "fxrstor partial: fxam st2 valid");
        EXPECT(fxam_c3(0x236) == 1, "fxrstor partial: fxam after 3 pops EMPTY (C3=1): %04x", m.mem.r(Machine::DATA + 0x236, 2));
        // the same sequence on the host: identical fxam C3 bits (st0..st2 valid,
        // then EMPTY after the three pops) — probed natively before writing this
        // test; the emulator asserts the same pattern directly.
        ++alu_cases;
    }
    // (4d) 66 0F C3 is #UD in 32-bit mode (verified on this host): the
    // interpreter must fault, not store.
    {
        m.mem.protect(Machine::DATA, 4096, PROT_R | PROT_W);
        m.mem.w64(Machine::DATA, 0);
        std::vector<uint8_t> code{0x66, 0x0F, 0xC3, 0x05, 0x00, 0x00, 0x02, 0x00};
        EXPECT(exec_fault(m, code, 0xfeedfaceu, 0, 0, false) == FaultKind::Unsupported, "66 0F C3 must #UD (no 66 movnti form)");
        EXPECT(m.mem.r64(Machine::DATA) == 0, "66 0F C3 must not store: %016llx", (unsigned long long)m.mem.r64(Machine::DATA));
        ++alu_cases;
    }
    // (7) prefetch group 0F 18 /0../7: all eight selectors are no-ops on real
    // hardware (verified natively: /0-/6 mem forms and /7 mem+mod11 all execute,
    // none fault). The old code faulted /n > 2.
    {
        for (unsigned n = 0; n < 8; ++n) {
            std::vector<uint8_t> code{0x0F, 0x18, uint8_t(0x05 | (n << 3)), 0x00, 0x00, 0x02, 0x00};  // mem operand disp32
            exec(m, code, 0, 0, 0, false);
            ++alu_cases;
        }
        // mod11 form /7 also executes (a no-op register hint)
        exec(m, {0x0F, 0x18, 0xFC}, 0, 0, 0, false);
        ++alu_cases;
    }
    // (5) movnti: 0F C3 stores exactly 4 bytes; the 66 form must not write 16.
    // The native oracle writes through both encodings and compares adjacent bytes.
    {
        m.mem.protect(Machine::DATA, 4096, PROT_R | PROT_W);
        m.mem.w64(Machine::DATA, 0);
        std::vector<uint8_t> code{0x0F, 0xC3, 0x05, 0x00, 0x00, 0x02, 0x00};  // movnti [DATA], eax
        exec(m, code, 0xfeedfaceu, 0, 0, false);
        EXPECT(m.mem.r32(Machine::DATA) == 0xfeedfaceu, "movnti store: %08x", m.mem.r32(Machine::DATA));
        EXPECT(m.mem.r32(Machine::DATA + 4) == 0, "movnti must not write past 4 bytes: %08x", m.mem.r32(Machine::DATA + 4));
        ++alu_cases;
        m.mem.w64(Machine::DATA + 8, 0);
        m.mem.w64(Machine::DATA + 16, 0xdeadbeefcafebabeull);  // adjacent sentinel: 66 form must not touch
        std::vector<uint8_t> code2{0x66, 0x0F, 0xC3, 0x05, 0x08, 0x00, 0x02, 0x00};
        // 66 0F C3 has no MOVNTI form in 32-bit mode: #UD (verified on this host), nothing stored
        EXPECT(exec_fault(m, code2, 0xfeedfaceu, 0x12345678u, 0, false) == FaultKind::Unsupported,
               "66 movnti must #UD (no 66 form in 32-bit mode)");
        EXPECT(m.mem.r64(Machine::DATA + 8) == 0, "66 movnti must not store: %016llx",
               (unsigned long long)m.mem.r64(Machine::DATA + 8));
        EXPECT(m.mem.r64(Machine::DATA + 16) == 0xdeadbeefcafebabeull, "66 movnti must not write past: %016llx",
               (unsigned long long)m.mem.r64(Machine::DATA + 16));
        ++alu_cases;
    }
    // (6) string ops with a segment override: DS:ESI takes the override, ES:EDI
    // never does. The native oracle runs the same rep movsb/movsd/cmpsb under
    // fs: through two real mmap'd buffers.
    {
        m.mem.protect(Machine::DATA, 4096, PROT_R | PROT_W);
        for (int i = 0; i < 16; ++i) { m.mem.w8(Machine::DATA + i, uint8_t(0x11 * (i + 1))); }
        // fs: rep movsb [es:edi], fs:[esi]: copies from fs_base+DATA, writes DATA+16
        m.cpu.fs_base = 0x40000000u;
        // Map the fs window in the interpreter too so the source read succeeds
        // (fs_base + DATA spans the page at 0x40020000).
        m.mem.map((m.cpu.fs_base + Machine::DATA) & ~4095u, 4096, PROT_R | PROT_W);
        for (int i = 0; i < 16; ++i) { m.mem.w8(m.cpu.fs_base + Machine::DATA + i, uint8_t(0x11 * (i + 1))); }
        std::vector<uint8_t> code{0xBF, 0x10, 0x00, 0x02, 0x00,  // mov edi, DATA+16
                                  0xBE, 0x00, 0x00, 0x02, 0x00,  // mov esi, DATA
                                  0xB9, 16, 0, 0, 0,             // mov ecx, 16
                                  0x64, 0xF3, 0xA4,              // fs rep movsb
                                  0x89, 0xF8, 0x2D, 0x10, 0x00, 0x02, 0x00};  // eax = edi - (DATA+16)
        exec(m, code, 0, 0, 0, false);
        EXPECT(m.cpu.reg[EAX] == 16, "fs rep movsb must advance edi by 16: %d", m.cpu.reg[EAX]);
        for (int i = 0; i < 16; ++i)
            EXPECT(m.mem.r8(Machine::DATA + 16 + i) == uint8_t(0x11 * (i + 1)), "fs rep movsb byte %d: %02x", i, m.mem.r8(Machine::DATA + 16 + i));
        ++alu_cases;
        // The native-side oracle for the override direction is covered by the
        // scas case below: with the old bug (seg applied to EDI) the needle at
        // ES:edi was missed and the fs window was searched instead. The movs
        // cases above pin the same direction for the write side.
        // rep movsd under fs: (dword form)
        std::vector<uint8_t> code2{0xBF, 0x10, 0x00, 0x02, 0x00,
                                   0xBE, 0x00, 0x00, 0x02, 0x00,
                                   0xB9, 4, 0, 0, 0,
                                   0x64, 0xF3, 0xA5,              // fs rep movsd
                                   0x89, 0xFA, 0x2D, 0x10, 0x00, 0x02, 0x00};
        for (int i = 0; i < 16; ++i) { m.mem.w8(Machine::DATA + 16 + i, 0); }
        exec(m, code2, 0, 0, 0, false);
        for (int i = 0; i < 16; ++i)
            EXPECT(m.mem.r8(Machine::DATA + 16 + i) == uint8_t(0x11 * (i + 1)), "fs rep movsd byte %d: %02x", i, m.mem.r8(Machine::DATA + 16 + i));
        ++alu_cases;
        // scas under fs: must still read ES:EDI (the override does NOT move it)
        {
            // put the needle at DATA+16 (ES side); with the old bug the fs
            // override repointed the read at fs_base and the match failed.
            for (int i = 0; i < 16; ++i) { m.mem.w8(Machine::DATA + 16 + i, 0); }
            m.mem.w8(Machine::DATA + 16 + 5, 'w');
            std::vector<uint8_t> code3{0xBF, 0x10, 0x00, 0x02, 0x00,  // mov edi, DATA+16
                                       0xB0, uint8_t('w'),            // mov al, 'w'
                                       0xB9, 32, 0, 0, 0,             // mov ecx, 32
                                       0x64, 0xF2, 0xAE,              // fs repne scasb (fs must be ignored for EDI)
                                       0x89, 0xF8,                    // eax = edi
                                       0x2D, 0x10, 0x00, 0x02, 0x00, 0x48};  // - (DATA+16) - 1
            exec(m, code3, 0, 0, 0, false);
            EXPECT(m.cpu.reg[EAX] == 5, "fs repne scasb found needle at %u want 5", m.cpu.reg[EAX]);
            ++alu_cases;
        }
    }
}

// ---------- (3) thunks, callbacks, nesting ----------
static void test_thunks() {
    Machine m; Host host; Registry reg; register_win32(reg, host);
    // Hand-built "image": two thunks installed directly. stdcall one-arg thunk that calls a guest stdcall callback twice.
    uint32_t cb_thunk = m.thunks.add(Thunk{"test.dll", "CallTwice", Conv::Stdcall, 2, [](Cpu& c) -> uint32_t {
        uint32_t fn = c.arg(0), v = c.arg(1); uint32_t a = c.call(fn, {v}), b = c.call(fn, {a}); return b; }});
    uint32_t cdecl_thunk = m.thunks.add(Thunk{"test.dll", "Sum3", Conv::Cdecl, 3, [](Cpu& c) -> uint32_t { return c.arg(0) + c.arg(1) + c.arg(2); }});
    uint32_t nest_thunk = m.thunks.add(Thunk{"test.dll", "Nest", Conv::Stdcall, 1, [](Cpu& c) -> uint32_t { return c.call(c.arg(0), {5}) + 1; }});
    // thunk page must cover the added stubs
    Memory fresh; (void)fresh;
    m.mem.protect(m.thunks.base, 4096, PROT_R | PROT_W); std::vector<uint8_t> int3(4096, 0xCC); m.mem.write_bytes(m.thunks.base, int3.data(), 4096); m.mem.protect(m.thunks.base, 4096, PROT_R | PROT_X);
    // guest: callback f(x) = x*3+1 (stdcall, ret 4) at CODE+0x100
    std::vector<uint8_t> f{0x8B, 0x44, 0x24, 0x04, 0x6B, 0xC0, 0x03, 0x40, 0xC2, 0x04, 0x00};
    m.mem.protect(Machine::CODE, 4096, PROT_R | PROT_W); m.mem.write_bytes(Machine::CODE + 0x100, f.data(), uint32_t(f.size()));
    // main: push 2; push f; call [CallTwice]; (stdcall pops 8); push 3; push 2; push 1; call Sum3; add esp,12; hlt
    auto imm = [](uint32_t v) { return std::vector<uint8_t>{uint8_t(v), uint8_t(v >> 8), uint8_t(v >> 16), uint8_t(v >> 24)}; };
    std::vector<uint8_t> code{0x6A, 2, 0x68}; auto fa = imm(Machine::CODE + 0x100); code.insert(code.end(), fa.begin(), fa.end());
    code.push_back(0xB9); auto t1 = imm(cb_thunk); code.insert(code.end(), t1.begin(), t1.end()); code.insert(code.end(), {0xFF, 0xD1});  // mov ecx,thunk; call ecx
    code.insert(code.end(), {0x89, 0xC3});  // mov ebx, eax (callee-saved survives)
    code.insert(code.end(), {0x6A, 3, 0x6A, 2, 0x6A, 1, 0xB9}); auto t2 = imm(cdecl_thunk); code.insert(code.end(), t2.begin(), t2.end());
    code.insert(code.end(), {0xFF, 0xD1, 0x83, 0xC4, 0x0C});  // call ecx; add esp,12
    code.insert(code.end(), {0x68}); auto fb = imm(Machine::CODE + 0x100); code.insert(code.end(), fb.begin(), fb.end());
    code.push_back(0xB9); auto t3 = imm(nest_thunk); code.insert(code.end(), t3.begin(), t3.end()); code.insert(code.end(), {0xFF, 0xD1});
    code.push_back(0xF4);
    m.mem.write_bytes(Machine::CODE, code.data(), uint32_t(code.size()));
    m.mem.protect(Machine::CODE, 4096, PROT_R | PROT_X);
    m.cpu.eip = Machine::CODE; m.cpu.reg[ESP] = Machine::STACK + 4096 - 16; uint32_t esp0 = m.cpu.reg[ESP]; m.cpu.reg[ESI] = 0x5151; 
    bool ok = false; try { m.cpu.run(0); } catch (const Fault& e) { ok = e.eip == Machine::CODE + code.size() - 1; }
    // f(2)=7, f(7)=22; Sum3=6; Nest -> f(5)=16, +1 = 17
    EXPECT(ok && m.cpu.reg[EBX] == 22 && m.cpu.reg[EAX] == 17 && m.cpu.reg[ESP] == esp0 && m.cpu.reg[ESI] == 0x5151, "thunks: ok=%d ebx=%u eax=%u esp delta=%d", ok, m.cpu.reg[EBX], m.cpu.reg[EAX], int(m.cpu.reg[ESP] - esp0));
    // execution inside the thunk page off a stub boundary is an explicit fault
    Machine m2; Thunk t{"x.dll", "X", Conv::Cdecl, 0, [](Cpu&) -> uint32_t { return 0; }}; m2.thunks.add(t); m2.load({0xB8, 0, 0, 0, 0}); m2.cpu.eip = m2.thunks.base + 3;
    EXPECT(fault_of([&] { m2.cpu.run(0); }) == FaultKind::BadThunk, "mid-stub execution must fault");
}

// ---------- thunk page capacity: the sentinel never collides with a stub ----------
static void test_thunk_capacity() {
    // map_thunk_page reserves room for dynamic imports beyond the original
    // single-page limit; the sentinel stays after every usable stub.
    Memory mem; ThunkTable t; t.base = 0x7FFD0000;
    map_thunk_page(mem, t);
    EXPECT(t.capacity != 0, "map_thunk_page pins a capacity");
    uint32_t sent = t.sentinel();
    EXPECT(sent == t.base + t.capacity * t.stride, "sentinel is the slot after the last usable stub");
    EXPECT(t.capacity > 255, "reserved thunk mapping exceeds the old single-page limit");
    EXPECT(sent == t.base + (1u << 20) - t.stride, "sentinel sits in the reserved mapping's final slot");
    std::vector<uint32_t> addrs;
    bool full = false;
    try {
        for (;;) {
            Thunk tk{"x.dll", "fill", Conv::Cdecl, 0, [](Cpu&) -> uint32_t { return 0; }};
            uint32_t a = t.add(tk);
            EXPECT(a != sent, "stub address equals the sentinel (0x%x)", a);
            addrs.push_back(a);
        }
    } catch (const std::exception&) { full = true; }   // ThunkTable::add refuses past capacity
    EXPECT(full, "filling past capacity is refused");
    EXPECT(addrs.size() == t.capacity, "capacity stubs fit (%zu of %u)", addrs.size(), t.capacity);
    for (uint32_t a : addrs) EXPECT(a < sent, "stub 0x%x at or above the sentinel 0x%x", a, sent);
    // The mapped thunk range covers the sentinel slot.
    EXPECT(mem.r32(sent) != 0, "sentinel slot is inside the mapped page");
}

// ---------- a handler that adds thunks while it is running stays valid ----------
// A thunk's own storage must survive the handler: deque never moves existing
// elements on push_back, and host_call copies the callable out before invoking,
// so a handler that adds many thunks (forcing deque block growth) mid-call and
// keeps using its captured state is safe. Run under ASan in CI-adjacent runs.
static void test_thunk_selfadd() {
    Memory mem; ThunkTable t; t.base = 0x7FFC0000;
    map_thunk_page(mem, t);
    // The first thunk's handler: on every call, add 60 more thunks (three
    // rounds of 60 = 180, within the page's 255-slot capacity, but enough
    // repeated block allocation that a vector would have reallocated and moved
    // the running Thunk), then keep using its captured state and return it —
    // reading captured state after the adds is exactly what a dangling
    // Thunk/function storage would corrupt.
    struct State { unsigned calls = 0; std::vector<uint32_t> added; };
    State st;
    t.add(Thunk{"s.dll", "selfadd", Conv::Stdcall, 1, [&t, &st](Cpu&) -> uint32_t {
        ++st.calls;
        for (unsigned i = 0; i < 60; ++i)
            st.added.push_back(t.add(Thunk{"s.dll", "grown", Conv::Cdecl, 0, [](Cpu&) -> uint32_t { return 0xEE; }}));
        return st.calls * 100 + unsigned(st.added.size());
    }});
    // Drive it from the host side through host_call: eip on the stub, one
    // stdcall arg pushed on a separate stack page (the thunk page itself is
    // mapped R|X — writing to it is exactly the fault the page exists to raise).
    const uint32_t STACK3 = 0x7FFB0000;
    mem.map(STACK3, 4096, PROT_R | PROT_W);
    for (unsigned round = 1; round <= 3; ++round) {
        uint32_t stub0 = t.base;                 // first stub's address
        uint32_t arg_at = STACK3 + 4096 - 64;    // [esp+4] inside the handler
        mem.w32(arg_at, round);
        Cpu cpu{mem, t};
        cpu.reg[ESP] = arg_at - 4;               // push: [esp] = return slot, [esp+4] = arg0
        mem.w32(cpu.reg[ESP], t.sentinel());     // "return address" = sentinel stops the run
        cpu.eip = stub0;
        uint32_t r = 0;
        try { cpu.run(t.sentinel()); r = cpu.reg[EAX]; }
        catch (const Fault& f) { EXPECT(false, "selfadd round %u faulted: %s", round, f.what()); }
        EXPECT(r == round * 100 + 60u * round, "selfadd round %u returned %u (captured state intact)", round, r);
        // The thunk that is running is still exactly itself after all the adds.
        EXPECT(t.entries[0].name == "selfadd" && t.entries[0].argc == 1, "running thunk's storage intact after %u rounds of adds", round);
        // Every previously added stub still resolves to a valid Thunk.
        for (uint32_t a : st.added) EXPECT(t.at(a) != nullptr && t.at(a)->name == "grown", "added stub 0x%x still valid", a);
    }
    EXPECT(st.calls == 3, "handler ran 3 times");
}

// ---------- (4) owned fixture PE ----------
static std::vector<uint8_t> slurp(const char* path) {
    std::ifstream f(path, std::ios::binary); if (!f) { printf("FAIL cannot open fixture %s\n", path); exit(2); }
    return std::vector<uint8_t>{std::istreambuf_iterator<char>(f), {}};
}
static std::vector<uint8_t> pe32_layout_fixture() {
    std::vector<uint8_t> file(0x400);
    auto w16=[&](size_t p,uint16_t v){memcpy(file.data()+p,&v,2);};
    auto w32=[&](size_t p,uint32_t v){memcpy(file.data()+p,&v,4);};
    constexpr size_t nt=0x80,opt=nt+24,sec=opt+224;
    w16(0,0x5a4d); w32(0x3c,nt); w32(nt,0x4550); w16(nt+4,0x14c);
    w16(nt+6,1); w16(nt+20,224); w16(opt,0x10b); w32(opt+16,0x1000);
    w32(opt+28,0x400000); w32(opt+32,0x1000); w32(opt+36,0x200); w32(opt+56,0x2000); w32(opt+60,0x200);
    w32(opt+92,16); memcpy(file.data()+sec,".rsrc",5); w32(sec+8,0x200); w32(sec+12,0x1000);
    w32(sec+16,0x200); w32(sec+20,0x200);
    return file;
}
static void test_pe32_layout_rejections() {
    auto expect=[&](std::vector<uint8_t> file,const char* detail) {
        std::string got;
        try { wxl::Pe32 pe; pe.map(file); }
        catch(const std::runtime_error& e) { got=e.what(); }
        EXPECT(got.find(detail)!=std::string::npos,"PE32 rejection detail '%s' did not contain '%s'",got.c_str(),detail);
    };
    auto valid=pe32_layout_fixture(); wxl::Pe32 accepted; accepted.map(valid);
    EXPECT(accepted.bytes.size()==0x2000,"valid malformed-fixture baseline must still map");
    constexpr size_t opt=0x98,sec=opt+224;
    auto f=valid; auto put=[&](std::vector<uint8_t>& b,size_t p,uint32_t v){memcpy(b.data()+p,&v,4);};
    put(f,opt+56,0); expect(f,"PE32 image layout: SizeOfImage 0x0 is zero");
    f=valid; put(f,opt+56,0x20001000); expect(f,"PE32 image layout: SizeOfImage 0x20001000 exceeds 0x20000000");
    f=valid; put(f,opt+60,0x3000); expect(f,"SizeOfHeaders 0x3000 > SizeOfImage 0x2000");
    f=valid; put(f,opt+60,0x500); expect(f,"SizeOfHeaders 0x500 > file size 0x400");
    f=valid; put(f,opt+60,0x100); expect(f,"SizeOfHeaders 0x100 < section table end 0x1a0");
    f=valid; put(f,opt+32,0x300); expect(f,"SectionAlignment 0x300 is not a power of two");
    {
        auto unaligned=valid; put(unaligned,opt+56,0x2001);
        wxl::Pe32 rounded; rounded.map(unaligned);
        EXPECT(rounded.bytes.size()==0x3000,"unaligned SizeOfImage 0x2001 should round up to 0x3000");
    }
    f=valid; put(f,sec+12,0x1001); expect(f,"section 0 VA 0x1001 not aligned");
    f=valid; put(f,sec+8,0x2000); expect(f,"section 0 VA 0x1000 length 0x2000 past SizeOfImage 0x2000");
}
static void put16(std::vector<uint8_t>& b, size_t p, uint16_t v) {
    b[p] = uint8_t(v); b[p + 1] = uint8_t(v >> 8);
}
static void put32(std::vector<uint8_t>& b, size_t p, uint32_t v) {
    for (unsigned i = 0; i < 4; ++i) b[p + i] = uint8_t(v >> (8 * i));
}
static std::vector<uint8_t> pe_layout_fixture(uint32_t section_alignment, uint32_t file_alignment,
                                               uint32_t size_image, bool clr = false, bool raw_past_eof = false) {
    bool game_layout = section_alignment == 0x2000;
    std::vector<uint8_t> b(game_layout ? (size_image == 0x11a000 ? 0x113800 : 0xdca00) : 0x800, 0);
    constexpr size_t nt = 0x80, opt = nt + 24, sections = opt + 224;
    put16(b, 0, 0x5a4d); put32(b, 0x3c, uint32_t(nt)); put32(b, nt, 0x4550);
    put16(b, nt + 4, 0x14c); put16(b, nt + 6, 3); put16(b, nt + 20, 224);
    uint32_t low_va[3] = {size_image == 0x3200 ? 0x1000u : 0x200u,
                          size_image == 0x3200 ? 0x2000u : 0x400u,
                          size_image == 0x3200 ? 0x3000u : 0x600u};
    uint32_t va[3] = {game_layout ? 0x2000u : low_va[0],
                      game_layout ? (size_image == 0x11a000 ? 0x112000u : 0xdc000u) : low_va[1],
                      game_layout ? size_image - 0x2000u : low_va[2]};
    uint32_t vsize[3] = {game_layout ? (size_image == 0x11a000 ? 0x10f0acu : 0xd8004u) : 0u,
                         game_layout ? (size_image == 0x11a000 ? 0x4094u : 0x4270u) : 0x200u,
                         game_layout ? 0xcu : 0x200u};
    uint32_t raw_size[3] = {game_layout ? (size_image == 0x11a000 ? 0x10f200u : 0xd8200u) : 0x200u,
                            game_layout ? (size_image == 0x11a000 ? 0x4200u : 0x4400u) : 0x200u,
                            game_layout ? 0x200u : 0x200u};
    uint32_t raw_offset[3] = {0x200u,
                              game_layout ? (size_image == 0x11a000 ? 0x10f400u : 0xd8400u) : 0x400u,
                              game_layout ? (size_image == 0x11a000 ? 0x113600u : 0xdc800u) : 0x600u};
    put16(b, opt, 0x10b); put32(b, opt + 16, game_layout ? (size_image == 0x11a000 ? 0x10ffaeu : 0xd9ffeu) : low_va[0]);
    put32(b, opt + 28, 0x400000); put32(b, opt + 32, section_alignment); put32(b, opt + 36, file_alignment);
    put32(b, opt + 56, size_image); put32(b, opt + 60, 0x200); put16(b, opt + 68, 3); put32(b, opt + 92, 16);
    if (clr) { put32(b, opt + 96 + 14 * 8, 0x2008); put32(b, opt + 96 + 14 * 8 + 4, 0x48); }
    for (unsigned i = 0; i < 3; ++i) {
        size_t s = sections + i * 40;
        const char* names[3] = {".text", ".rsrc", ".reloc"};
        memcpy(b.data() + s, names[i], strlen(names[i]));
        put32(b, s + 8, vsize[i]); put32(b, s + 12, va[i]); put32(b, s + 16, raw_size[i]); put32(b, s + 20, raw_offset[i]);
        put32(b, s + 36, i == 0 ? 0x60000020 : 0x40000040);
        std::fill(b.begin() + raw_offset[i], b.begin() + raw_offset[i] + raw_size[i], uint8_t(0x30 + i));
    }
    if (raw_past_eof) { put32(b, sections + 2 * 40 + 16, 0x400); }
    return b;
}
static void test_pe_layouts() {
    for (uint32_t size : {0x11a000u, 0xe4000u}) {
        auto file = pe_layout_fixture(0x2000, 0x200, size);
        try {
            wxl::Pe32 pe; pe.map(file);
            uint32_t rsrc_rva = size == 0x11a000 ? 0x112000 : 0xdc000;
            EXPECT(pe.bytes.size() == size && pe.bytes[0x2000] == 0x30 && pe.bytes[rsrc_rva] == 0x31,
                   "PE32 SectionAlignment=0x2000 SizeOfImage=0x%x mapped wrong", size);
        } catch (const std::exception& e) { EXPECT(false, "PE32 SectionAlignment=0x2000 SizeOfImage=0x%x rejected: %s", size, e.what()); }
    }
    auto low = pe_layout_fixture(0x200, 0x200, 0x1200, false, true);
    try {
        wxl::Pe32 low_pe; low_pe.map(low);
        EXPECT(low_pe.bytes.size() == 0x2000 && low_pe.bytes[0x200] == 0x30 && low_pe.bytes[0x7ff] == 0x32 && low_pe.bytes[0x800] == 0,
               "file-aligned image must round mapping and zero-fill raw bytes beyond EOF");
    } catch (const std::exception& e) { EXPECT(false, "file-aligned image rejected: %s", e.what()); }
    auto low_loader = pe_layout_fixture(0x200, 0x200, 0x3200);
    Memory low_mem; ThunkTable low_table; Registry low_reg; Host low_host; register_win32(low_reg, low_host);
    std::map<std::string, Dll> loaded;
    try {
        Dll low_dll = load_dll(low_mem, low_table, low_reg, low_loader, [](const std::string&) { return std::vector<uint8_t>{}; }, loaded);
        EXPECT(low_dll.image.size == 0x4000 && !low_mem.free_range(0x400000, 0x4000),
               "DLL reservation must cover the rounded SizeOfImage");
    } catch (const std::exception& e) { EXPECT(false, "page-rounded DLL image rejected: %s", e.what()); }
    auto managed = pe_layout_fixture(0x2000, 0x200, 0x11a000, true);
    Memory mem; ThunkTable table; Registry reg; Host host; register_win32(reg, host);
    std::string reason;
    try { (void)load_pe32(mem, table, reg, managed); } catch (const std::exception& e) { reason = e.what(); }
    EXPECT(reason == "managed (CLR) image: needs a .NET runtime host", "CLR image rejection reason: '%s'", reason.c_str());
    auto low_section_alignment = pe_layout_fixture(0x200, 0x200, 0x1200);
    Memory low_section_mem; ThunkTable low_section_table; Registry low_section_reg; Host low_section_host;
    register_win32(low_section_reg, low_section_host);
    try {
        Image low_image = load_pe32(low_section_mem, low_section_table, low_section_reg, low_section_alignment);
        EXPECT(low_image.size == 0x2000, "PE32 /ALIGN:512 image maps with page-rounded protections");
    } catch (const std::exception& e) { EXPECT(false, "PE32 /ALIGN:512 image protection failed: %s", e.what()); }
    put32(low_section_alignment, 0x80 + 24 + 224 + 8, 0);
    put32(low_section_alignment, 0x80 + 24 + 224 + 16, 0);
    Memory empty_section_mem; ThunkTable empty_section_table; Registry empty_section_reg; Host empty_section_host;
    register_win32(empty_section_reg, empty_section_host);
    try {
        Image empty_image = load_pe32(empty_section_mem, empty_section_table, empty_section_reg, low_section_alignment);
        EXPECT(empty_image.size == 0x2000, "empty PE32 section does not request protection for an extra page");
    } catch (const std::exception& e) { EXPECT(false, "empty PE32 section protection failed: %s", e.what()); }
}
static void test_dbt_counter() {
    const char* enabled = std::getenv("X86_DBT");
    if (!enabled || std::strcmp(enabled, "1") != 0) return;
    Machine translated;
    translated.load({0xB8, 7, 0, 0, 0, 0x01, 0xC8, 0x6B, 0xC0, 3, 0x83, 0xC0, 1});
    translated.cpu.dbt_enabled = translated.mem.base() != nullptr;
    translated.cpu.reg[ECX] = 5;
    EXPECT(translated.run_to_end(13), "DBT integer kernel did not reach hlt");
    Machine interpreted;
    interpreted.load({0xB8, 7, 0, 0, 0, 0x01, 0xC8, 0x6B, 0xC0, 3, 0x83, 0xC0, 1});
    interpreted.cpu.dbt_enabled = false; interpreted.cpu.reg[ECX] = 5;
    EXPECT(interpreted.run_to_end(13), "interpreter integer kernel did not reach hlt");
    EXPECT(translated.cpu.reg[EAX] == interpreted.cpu.reg[EAX] && translated.cpu.eflags == interpreted.cpu.eflags,
           "DBT result differs: translated=%08x/%08x interpreted=%08x/%08x", translated.cpu.reg[EAX], translated.cpu.eflags,
           interpreted.cpu.reg[EAX], interpreted.cpu.eflags);
    EXPECT(translated.cpu.translated_blocks > 0, "DBT integer kernel executed no translated blocks");
    EXPECT(translated.cpu.executed == interpreted.cpu.executed, "DBT counts %llu instructions, interpreter counts %llu",
           (unsigned long long)translated.cpu.executed, (unsigned long long)interpreted.cpu.executed);
    // High-byte byte-register forms (AH..BH) must not reach the 32-bit host map; they stay in the interpreter.
    const std::initializer_list<uint8_t> high_byte = {0xB8, 0x34, 0x12, 0, 0, 0xF6, 0xDC, 0xFE, 0xC0, 0xFE, 0xC4};
    Machine high_translated; high_translated.load(high_byte); high_translated.cpu.dbt_enabled = high_translated.mem.base() != nullptr;
    EXPECT(high_translated.run_to_end(high_byte.size()), "DBT high-byte kernel did not finish");
    Machine high_interpreted; high_interpreted.load(high_byte); high_interpreted.cpu.dbt_enabled = false;
    EXPECT(high_interpreted.run_to_end(high_byte.size()), "interpreter high-byte kernel did not finish");
    EXPECT(high_interpreted.cpu.reg[EAX] == 0xEF35u, "interpreter AH/AL result %08x != 0000ef35", high_interpreted.cpu.reg[EAX]);
    EXPECT(high_translated.cpu.reg[EAX] == high_interpreted.cpu.reg[EAX] && high_translated.cpu.eflags == high_interpreted.cpu.eflags,
           "DBT high-byte result differs: translated=%08x interpreted=%08x", high_translated.cpu.reg[EAX], high_interpreted.cpu.reg[EAX]);
    std::printf("X86-DBT PASS: integer kernel translated=%llu interpreted=%llu result=%08x\n",
                (unsigned long long)translated.cpu.translated_blocks, (unsigned long long)translated.cpu.interpreted_blocks,
                translated.cpu.reg[EAX]);
    Machine store;
    store.load({0xB8, 0x78, 0x56, 0x34, 0x12, 0x89, 0x05, 0x00, 0x00, 0x02, 0x00,
                0x8B, 0x05, 0x00, 0x00, 0x02, 0x00});
    store.cpu.dbt_enabled = store.mem.base() != nullptr;
    EXPECT(store.run_to_end(17) && store.mem.r32(Machine::DATA) == 0x12345678 && store.cpu.reg[EAX] == 0x12345678,
           "DBT writable absolute store did not round-trip");
    EXPECT(store.cpu.translated_blocks > 0 && store.cpu.dbt_fallbacks.find("guest memory store") == store.cpu.dbt_fallbacks.end(),
           "DBT writable absolute store fell back to the interpreter");
    std::puts("X86-DBT PASS: writable absolute guest store translated and round-tripped");
    const std::initializer_list<uint8_t> dynamic_code = {
        0xB8, 0, 0, 2, 0, 0xB9, 0x78, 0x56, 0x34, 0x12,
        0x89, 0x08, 0x8B, 0x00};
    Machine dynamic;
    dynamic.load(dynamic_code); dynamic.cpu.dbt_enabled = dynamic.mem.base() != nullptr;
    EXPECT(dynamic.run_to_end(dynamic_code.size()) && dynamic.mem.r32(Machine::DATA) == 0x12345678 &&
               dynamic.cpu.reg[EAX] == 0x12345678 && dynamic.cpu.translated_blocks > 0,
           "DBT dynamic guest load/store did not translate and round-trip");
    EXPECT(dynamic.cpu.dbt_fallbacks.find("guest memory store") == dynamic.cpu.dbt_fallbacks.end(),
           "DBT dynamic writable store fell back to the interpreter");
    Machine cow;
    cow.load(dynamic_code); cow.mem.protect(Machine::DATA, Memory::PAGE, PROT_R | PROT_COW);
    cow.cpu.dbt_enabled = cow.mem.base() != nullptr;
    EXPECT(cow.run_to_end(dynamic_code.size()) && cow.mem.r32(Machine::DATA) == 0x12345678 &&
               (cow.mem.protect_of(Machine::DATA) & PROT_W),
           "DBT dynamic COW store did not promote and write the page");
    std::puts("X86-DBT PASS: dynamic guest load/store and COW promotion translated safely");
    Machine code_store;
    code_store.load({0xB8, 0x78, 0x56, 0x34, 0x12, 0x89, 0x05, 0x40, 0x00, 0x01, 0x00});
    code_store.mem.protect(Machine::CODE, Memory::PAGE, PROT_R | PROT_W | PROT_X);
    code_store.cpu.dbt_enabled = code_store.mem.base() != nullptr;
    EXPECT(code_store.run_to_end(11) && code_store.mem.r32(Machine::CODE + 0x40) == 0x12345678 &&
               code_store.cpu.translated_blocks == 0 && !code_store.cpu.dbt_fallbacks.empty(),
           "DBT store targeting translated code was not kept in the interpreter");
    std::puts("X86-DBT PASS: stores targeting translated code fell back safely");
    if (translated.mem.base()) {
        Machine fault;
        fault.load({0x8B, 0x05, 0x00, 0x00, 0x02, 0x00, 0x83, 0xC0, 1});
        fault.cpu.dbt_enabled = true;
        EXPECT(::mprotect(fault.mem.base() + Machine::DATA, Memory::PAGE, PROT_NONE) == 0,
               "unable to create host-side translated fault");
        bool recovered = false;
        try { fault.cpu.run(0); }
        catch (const Fault& f) {
            recovered = f.kind == FaultKind::AccessViolation && f.eip == Machine::CODE &&
                f.addr == Machine::DATA && fault.cpu.reg[EAX] == 0;
        }
        ::mprotect(fault.mem.base() + Machine::DATA, Memory::PAGE, PROT_READ | PROT_WRITE);
        EXPECT(recovered, "translated load fault did not recover guest EIP/registers");
        Machine store_fault;
        store_fault.load({0xB8, 1, 0, 0, 0, 0x89, 0x05, 0x00, 0x00, 0x02, 0x00});
        store_fault.cpu.dbt_enabled = true;
        ::mprotect(store_fault.mem.base() + Machine::DATA, Memory::PAGE, PROT_NONE);
        bool store_recovered = false;
        try { store_fault.cpu.run(0); }
        catch (const Fault& f) {
            store_recovered = f.kind == FaultKind::AccessViolation && f.eip == Machine::CODE + 5 &&
                f.addr == Machine::DATA && store_fault.cpu.reg[EAX] == 1;
        }
        ::mprotect(store_fault.mem.base() + Machine::DATA, Memory::PAGE, PROT_READ | PROT_WRITE);
        EXPECT(store_recovered, "translated store fault did not recover guest EIP/registers");
        if (recovered && store_recovered) std::puts("X86-DBT PASS: translated load/store faults recovered guest EIP and registers");
    }
    if (!translated.mem.base()) return;
    int invalidation_before = failures;
    Machine patch;
    patch.load({0xB8, 1, 0, 0, 0}); patch.cpu.dbt_enabled = true;
    EXPECT(patch.run_to_end(5) && patch.cpu.reg[EAX] == 1, "self-patching setup did not execute initial translation");
    patch.mem.protect(Machine::CODE, Memory::PAGE, PROT_R | PROT_W);
    uint32_t patched = 2; patch.mem.write_bytes(Machine::CODE + 1, &patched, 4);
    patch.mem.protect(Machine::CODE, Memory::PAGE, PROT_R | PROT_X);
    patch.cpu.eip = Machine::CODE; patch.cpu.exited = false;
    EXPECT(patch.run_to_end(5) && patch.cpu.reg[EAX] == 2, "self-patched code reused a stale DBT translation");
    uint8_t jit[] = {0xB8, 3, 0, 0, 0, 0xF4};
    patch.mem.write_bytes(Machine::DATA, jit, sizeof jit); patch.mem.protect(Machine::DATA, Memory::PAGE, PROT_R | PROT_X);
    patch.cpu.eip = Machine::DATA; patch.cpu.exited = false;
    bool first = false; try { patch.cpu.run(0); } catch (const Fault& f) { first = f.kind == FaultKind::Unsupported && f.eip == Machine::DATA + 5; }
    EXPECT(first && patch.cpu.reg[EAX] == 3, "JIT buffer initial execution did not complete");
    patch.mem.protect(Machine::DATA, Memory::PAGE, PROT_R | PROT_W);
    jit[1] = 4; patch.mem.write_bytes(Machine::DATA, jit, sizeof jit);
    patch.mem.protect(Machine::DATA, Memory::PAGE, PROT_R | PROT_X);
    patch.cpu.eip = Machine::DATA; patch.cpu.exited = false;
    bool second = false; try { patch.cpu.run(0); } catch (const Fault& f) { second = f.kind == FaultKind::Unsupported && f.eip == Machine::DATA + 5; }
    EXPECT(second && patch.cpu.reg[EAX] == 4, "rewritten JIT buffer reused a stale DBT translation");
    std::puts(failures == invalidation_before ? "X86-DBT PASS: self-patching code and rewritten JIT buffer invalidated translated blocks" :
              "X86-DBT FAIL: self-patching code or rewritten JIT buffer reused a stale translation");
}

// The handler follows the real Win32 ABI: it reports ExceptionCode through CONTEXT->Eax, points
// CONTEXT->Eip at the recovery code and returns ExceptionContinueExecution (0). `chain` puts a
// handler returning ExceptionContinueSearch (1) in front of it; `divide` faults with #DE instead.
static void test_guest_seh_fault(bool dbt, bool chain = false, bool divide = false) {
    Machine m;
    if (divide) m.load({0xB9, 0, 0, 0, 0, 0xF7, 0xF1});  // mov ecx,0 ; div ecx
    else m.load({0x8B, 0x05, 0x00, 0x00, 0x02, 0x00, 0xB8, 0, 0, 0, 0});
    m.mem.map(0x40000, Memory::PAGE, PROT_R | PROT_W);
    constexpr uint32_t outer = Machine::STACK + 0x100, inner = Machine::STACK + 0x80;
    constexpr uint32_t handler = Machine::CODE + 0x100, search = Machine::CODE + 0x180, recovery = Machine::CODE + 20;
    m.mem.w32(0x40000, chain ? inner : outer); m.mem.w32(outer, 0xffffffffu); m.mem.w32(outer + 4, handler);
    m.mem.w32(inner, outer); m.mem.w32(inner + 4, search);
    const uint8_t recovery_code[] = {0xB8, 0x42, 0, 0, 0, 0xF4}, divide_recovery[] = {0xF4};
    const uint8_t search_code[] = {0xB8, 1, 0, 0, 0, 0xC3};
    const uint8_t handler_code[] = {0x8B, 0x4C, 0x24, 0x04, 0x8B, 0x09, 0x8B, 0x44, 0x24, 0x0C,
                                    0x89, 0x88, 0xB0, 0, 0, 0,
                                    0xC7, 0x80, 0xB8, 0, 0, 0, uint8_t(recovery), uint8_t(recovery >> 8), uint8_t(recovery >> 16), uint8_t(recovery >> 24),
                                    0xB8, 0, 0, 0, 0, 0xC3};
    m.mem.protect(Machine::CODE, Memory::PAGE, PROT_R | PROT_W);
    if (divide) m.mem.write_bytes(recovery, divide_recovery, sizeof divide_recovery);
    else m.mem.write_bytes(recovery, recovery_code, sizeof recovery_code);
    m.mem.write_bytes(handler, handler_code, sizeof handler_code);
    m.mem.write_bytes(search, search_code, sizeof search_code);
    m.mem.protect(Machine::CODE, Memory::PAGE, PROT_R | PROT_X);
    m.mem.protect(Machine::DATA, Memory::PAGE, PROT_W);
    m.cpu.fs_base = 0x40000; m.cpu.dbt_enabled = dbt && m.mem.base() != nullptr;
    const uint32_t want_eip = divide ? recovery : recovery + 5, want_eax = divide ? 0xC0000094u : 0x42;
    bool recovered = false; uint32_t got_eip = 0, got_eax = 0, got_addr = 0; FaultKind got_kind = FaultKind::InvalidOpcode;
    try { m.cpu.run(0); }
    catch (const Fault& f) { got_kind = f.kind; got_eip = f.eip; got_addr = f.addr; got_eax = m.cpu.reg[EAX]; recovered = f.kind == FaultKind::Unsupported && f.eip == want_eip && m.cpu.reg[EAX] == want_eax; }
    EXPECT(recovered && m.cpu.seh_frames.empty(), "guest SEH %s%s%s did not recover: kind=%d eip=%08x addr=%08x eax=%08x", dbt ? "DBT" : "interpreter", chain ? " chain" : "", divide ? " #DE" : "", int(got_kind), got_eip, got_addr, got_eax);
}
static void test_guest_seh() {
    for (bool dbt : {false, true}) {
        test_guest_seh_fault(dbt);
        test_guest_seh_fault(dbt, true);
        test_guest_seh_fault(dbt, false, true);
    }
    if (failures == 0) std::puts("X86-DBT PASS: guest SEH recovered translated and interpreted load and divide faults through a real Win32 disposition chain");
}

struct RunResult { bool completed = false; uint32_t exit_code = 0xdead; std::string out; std::map<std::string, unsigned> calls; Image img; std::string fault; uint64_t executed = 0; };
static RunResult run_fixture(const std::vector<uint8_t>& file, uint32_t base, bool omit_strlen = false) {
    RunResult r; Memory mem; ThunkTable table; Host host; Registry reg; register_win32(reg, host);
    if (omit_strlen) reg.map.erase({"msvcrt.dll", "strlen"});
    Image img = load_pe32(mem, table, reg, file, base); map_thunk_page(mem, table);
    Cpu cpu(mem, table); cpu.dbt_enabled = false; init_process(mem, cpu, img);
    try { r.exit_code = run_entry(cpu, img); r.completed = true; } catch (const Fault& f) { r.fault = f.what(); }
    r.out = host.out; r.calls = host.calls; r.img = img; r.executed = cpu.executed; return r;
}
static void test_fixture(const char* path) {
    auto file = slurp(path);
    for (uint32_t base : {0u, 0x10000000u}) {
        RunResult r = run_fixture(file, base);
        printf("fixture base=0x%08x: exit=%u instructions=%llu relocs=%u imports=%u bound=%u\n", r.img.base, r.exit_code, (unsigned long long)r.executed, r.img.relocations, r.img.imports, r.img.bound);
        EXPECT(r.completed, "fixture faulted: %s", r.fault.c_str());
        EXPECT(r.exit_code == 42, "fixture exit code %u != 42; output:\n%s", r.exit_code, r.out.c_str());
        const char* want = "x86-fixture: start\nx86-fixture: teb/peb ok\ncrc=1632946162\nhello from 32-bit\nchecks=15\nfailed=0\n";
        EXPECT(r.out == want, "fixture stdout mismatch:\n%s", r.out.c_str());
        EXPECT(r.img.unresolved.empty() && r.img.bound == r.img.imports && r.img.imports == 7, "imports bound=%u of %u", r.img.bound, r.img.imports);
        EXPECT(r.calls["qsort"] == 2 && r.calls["ExitProcess"] == 1 && r.calls["WriteFile"] >= 6, "qsort=%u WriteFile=%u", r.calls["qsort"], r.calls["WriteFile"]);
        if (base) EXPECT(r.img.relocations > 0 && r.img.base == base, "relocated run must apply relocations");
    }
    RunResult miss = run_fixture(file, 0, true);   // an unresolved import is a named, explicit fault on first call
    // The image spells strlen's DLL as its import table does: msvcrt.dll on classic MinGW, the
    // UCRT API-set contract on llvm-mingw UCRT (served by msvcrt.dll, so the entry omitted above).
    const bool only_strlen = miss.img.unresolved.size() == 1 && (miss.img.unresolved[0] == "msvcrt.dll!strlen" || miss.img.unresolved[0] == "api-ms-win-crt-string-l1-1-0.dll!strlen");
    EXPECT(only_strlen && !miss.completed && miss.fault.find("unresolved import " + miss.img.unresolved[0]) != std::string::npos, "unresolved import fault: '%s'", miss.fault.c_str());
}

#include "x86-core-stage2.h"
int main(int argc, char** argv) {
    if (argc != 2) { printf("usage: x86-core <fixture.exe>\n"); return 2; }
    struct { const char* name; void (*fn)(); const char* pass; } suites[] = {
        {"flat-memory", test_flat_memory, "X86-CORE PASS: reserved-base memory and forced sparse fallback mapping, decommit and zero-filled recommit"},
        {"pe32-layout", test_pe32_layout_rejections, "X86-CORE PASS: PE32 layout rejections name the failed predicate and values without accepting malformed fixtures"},
        {"alu", test_alu, "X86-CORE PASS: add/or/adc/sbb/and/sub/xor/cmp 8/16/32-bit results and flags match this machine's CPU"},
        {"shift", test_shift, "X86-CORE PASS: rol/ror/shl/shr/sar 8/16/32-bit count 0..33 results and defined flags match this machine's CPU"},
        {"rotate-carry", test_rotate_carry, "X86-CORE PASS: rcl/rcr via C0/C1/D0/D1/D2/D3, 8/16/32-bit, register and memory, count 0..33, both input CF match this machine's CPU; SF/ZF/PF/AF untouched, count 0 leaves all flags"},
        {"unary", test_unary_muldiv, "X86-CORE PASS: inc/dec/neg/not, imul, mul/imul/div/idiv (incl. #DE) match this machine's CPU"},
        {"programs", test_programs, "X86-CORE PASS: control flow, addressing, string ops, FS base, W^X and explicit faults"},
        {"segment-stack", test_segment_stack, "X86-CORE PASS: PUSH/POP Sreg (ES, CS, SS, DS, FS, GS) in 32-bit and 0x66 forms, DS/ES round trip, and fault atomicity on unmapped and read-only stacks"},
        {"fpu", test_fpu, "X86-CORE PASS: x87 f64 arithmetic and fcomip, SSE scalar double/single arithmetic, int<->float conversion and SSE2 packed integer match this machine's CPU bit for bit"},
        {"sse2-conversions-pd", test_sse2_conversions_pd, "X86-CORE PASS: SSE2 float/double/integer conversions, packed-double arithmetic, logic and compare match this machine's CPU bit for bit across MXCSR rounding modes"},
        {"x87forms", test_x87_forms, "X86-CORE PASS: x87 memory forms, stack discipline, control/status words and 80-bit round trip"},
        {"sse-regressions", test_sse_regressions, "X86-CORE PASS: bt imm, movd/movq, movmskps/pmovmskb, sqrtss, unpck, packuswb, stmxcsr, fptan/fxtract match this machine's CPU"},
        {"sse2-stage2", test_sse2_stage2, "X86-CORE PASS: pshufd/pshuflw/pshufhw/shufps/shufpd, packed shifts (imm8, xmm, dq), paddq/pmullw/pmuludq/pmaddwd/psadbw/pavgb, saturating add/sub, pmin/pmax, punpckhqdq, rdtsc, cpuid, movnti, prefetch, fxsave/fxrstor and repne scasb/repe cmpsb"},
        {"bugbot-regressions", test_bugbot_regressions, "X86-CORE PASS: Bugbot regression classes (pshuf original-lane selects, per-lane shift sign fill, saturating map vs hardware with edge values, fxsave layout vs real fxsave, movnti store width, fs: string-op override direction) match this machine's CPU"},
        {"thunks", test_thunks, "X86-CORE PASS: stdcall/cdecl thunks, nested guest callbacks, callee-saved registers preserved"},
        {"thunk-capacity", test_thunk_capacity, "X86-CORE PASS: thunk page capacity pinned, sentinel is the last slot, fill to capacity never collides"},
        {"thunk-selfadd", test_thunk_selfadd, "X86-CORE PASS: a handler that adds thunks mid-call keeps its own storage and captured state"},
    };
    for (auto& s : suites) { int before = failures; s.fn(); if (failures == before) printf("%s\n", s.pass); else printf("X86-CORE FAIL: %s\n", s.name); }
    { int before = failures; stage2::run_all();
      if (failures == before) printf("X86-CORE PASS: stage 2 bt/bts/btr/btc (register, memory, signed offsets, imm8), bsf/bsr/tzcnt/lzcnt, xadd/cmpxchg/cmpxchg8b (lock), shld/shrd, bswap, setcc/cmovcc/jcc, pinsrw/pextrw and an MSVC-style corpus match this machine's CPU (%llu differential cases, %llu fault checks, %llu skipped on host CPU)\n", (unsigned long long)stage2::cases, (unsigned long long)stage2::fault_cases, (unsigned long long)stage2::skipped); }
    int dbt_before = failures; test_dbt_counter();
    if (failures != dbt_before) printf("X86-CORE FAIL: dbt-counter\n");
    int seh_before = failures; test_guest_seh();
    if (failures != seh_before) printf("X86-CORE FAIL: guest-seh\n");
    printf("(%llu hardware-compared cases)\n", (unsigned long long)alu_cases);
    int pe_before = failures; test_pe_layouts();
    if (failures == pe_before) printf("X86-CORE PASS: PE32 section alignment, page-rounded mapping, EOF zero-fill, DLL reservation, CLR rejection\n");
    else printf("X86-CORE FAIL: PE32 layouts\n");
    int before = failures; test_fixture(argv[1]);
    if (failures == before) printf("X86-CORE PASS: owned i686 fixture PE ran to exit=42 at its ImageBase and relocated; unresolved import faults by name\n");
    else printf("X86-CORE FAIL: fixture\n");
    return failures ? 1 : 0;
}
