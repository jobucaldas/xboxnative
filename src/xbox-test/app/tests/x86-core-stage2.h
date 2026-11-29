// SPDX-License-Identifier: GPL-3.0-or-later
// Stage 2 instruction coverage for the x86 core (issue #169): the bit-test, bit-scan, exchange-add, compare-exchange,
// double-shift, bswap, setcc, cmovcc and jcc families, each run through the interpreter and on this machine's CPU
// with the same encoding. Registers, memory and the architecturally defined flags must be identical. An MSVC-style
// routine (assembled once, executed both ways) must produce the same registers, memory and checksum.
// Included by x86-core.cpp after Machine, setup and EXPECT; it is not a standalone translation unit.
#pragma once
#include <cpuid.h>
#include <cstring>

namespace stage2 {

constexpr uint32_t WINDOW = 1024, CENTER = 512;  // scratch window; pointer registers hold its centre
static uint8_t* jit_page = nullptr;
static uint64_t cases = 0;
static uint64_t fault_cases = 0;
static uint64_t skipped = 0;
static int printed = 0;

// Runs `code` (an instruction sequence, `ret` appended) natively with the given registers, flags and memory.
// r[] holds EAX..EDI in x86 order; ptr_reg (or -1) is loaded with the address of the window centre.
static void native_run(const std::vector<uint8_t>& code, uint32_t r[8], uint32_t& fl, uint8_t* mem, int ptr_reg) {
    if (!jit_page) jit_page = static_cast<uint8_t*>(mmap(nullptr, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0));
    mprotect(jit_page, 4096, PROT_READ | PROT_WRITE);
    memcpy(jit_page, code.data(), code.size()); jit_page[code.size()] = 0xC3;
    mprotect(jit_page, 4096, PROT_READ | PROT_EXEC);
    uint64_t v[8];
    for (int i = 0; i < 8; ++i) v[i] = r[i];
    if (ptr_reg >= 0) v[ptr_reg] = reinterpret_cast<uint64_t>(mem + CENTER);
    uint64_t rax = v[EAX], rcx = v[ECX], rdx = v[EDX], rbx = v[EBX], rsi = v[ESI], rdi = v[EDI], out;
    asm volatile("push %[fi]\n\tpopfq\n\tcall *%[fn]\n\tpushfq\n\tpop %[fo]"
                 : "+a"(rax), "+c"(rcx), "+d"(rdx), "+b"(rbx), "+S"(rsi), "+D"(rdi), [fo] "=&r"(out)
                 : [fi] "r"(uint64_t(fl | 2u)), [fn] "r"(jit_page) : "cc", "memory", "xmm1");
    r[EAX] = uint32_t(rax); r[ECX] = uint32_t(rcx); r[EDX] = uint32_t(rdx); r[EBX] = uint32_t(rbx); r[ESI] = uint32_t(rsi); r[EDI] = uint32_t(rdi);
    fl = uint32_t(out);
}

static uint32_t lcg_state = 0x2545f491u;
static uint32_t lcg() { lcg_state = lcg_state * 1664525u + 1013904223u; return lcg_state; }
static void fill_window(uint8_t* mem) { for (uint32_t i = 0; i < WINDOW; ++i) mem[i] = uint8_t(lcg() >> 24); }
static void poke(uint8_t* mem, uint32_t value, unsigned size = 4, int byte_offset = 0) { for (unsigned i = 0; i < size; ++i) mem[CENTER + byte_offset + i] = uint8_t(value >> (8 * i)); }

struct Probe { std::vector<uint8_t> code; int ptr_reg; const char* what; };

static std::string hex(const std::vector<uint8_t>& b) { std::string s; char t[4]; for (uint8_t x : b) { snprintf(t, sizeof t, "%02x", x); s += t; } return s; }

// One probe on both sides with identical inputs; compares registers (except the pointer register and `ignore_regs`
// bits), the whole window and the flags in `defmask`.
static void diff(Machine& m, const Probe& p, const uint32_t in[8], uint32_t fl_in, const uint8_t* init, uint32_t defmask, uint32_t ignore_regs = 0) {
    uint8_t nmem[WINDOW]; uint32_t nr[8], nfl = fl_in;
    memcpy(nmem, init, WINDOW); memcpy(nr, in, sizeof nr);
    native_run(p.code, nr, nfl, nmem, p.ptr_reg);
    size_t len = setup(m, p.code, in[EAX], in[ECX], in[EDX], false);
    m.cpu.eflags = 2u | fl_in;
    for (int i : {EBX, ESI, EDI}) m.cpu.reg[i] = in[i];
    if (p.ptr_reg >= 0) m.cpu.reg[p.ptr_reg] = Machine::DATA + CENTER;
    m.mem.write_bytes(Machine::DATA, init, WINDOW);
    bool ran = m.run_to_end(len);
    bool ok = ran;
    for (int i : {EAX, ECX, EDX, EBX, ESI, EDI}) if (i != p.ptr_reg && !(ignore_regs >> i & 1) && m.cpu.reg[i] != nr[i]) ok = false;
    std::vector<uint8_t> gmem = m.mem.read_bytes(Machine::DATA, WINDOW);
    if (memcmp(gmem.data(), nmem, WINDOW)) ok = false;
    if ((m.cpu.eflags ^ nfl) & defmask) ok = false;
    ++cases;
    if (!ok) {
        ++failures;
        if (printed++ < 12) {
            printf("FAIL stage2 %s enc=%s ran=%d fl_in=%x\n  in  eax=%08x ecx=%08x edx=%08x ebx=%08x esi=%08x edi=%08x\n", p.what, hex(p.code).c_str(), ran, fl_in,
                   in[EAX], in[ECX], in[EDX], in[EBX], in[ESI], in[EDI]);
            printf("  want eax=%08x ecx=%08x edx=%08x ebx=%08x esi=%08x edi=%08x flags=%x (mask %x)\n", nr[EAX], nr[ECX], nr[EDX], nr[EBX], nr[ESI], nr[EDI], nfl & defmask, defmask);
            printf("  got  eax=%08x ecx=%08x edx=%08x ebx=%08x esi=%08x edi=%08x flags=%x\n", m.cpu.reg[EAX], m.cpu.reg[ECX], m.cpu.reg[EDX], m.cpu.reg[EBX], m.cpu.reg[ESI], m.cpu.reg[EDI], m.cpu.eflags & defmask);
            for (uint32_t i = 0; i < WINDOW; ++i) if (gmem[i] != nmem[i]) { printf("  memory differs at centre%+d: got %02x want %02x\n", int(i) - int(CENTER), gmem[i], nmem[i]); break; }
        }
    }
}

static void regs(uint32_t r[8]) { for (int i = 0; i < 8; ++i) r[i] = lcg(); }
static const uint32_t some[] = {0, 1, 2, 0x7f, 0x80, 0xff, 0x8000, 0xffff, 0x7fffffffu, 0x80000000u, 0xffffffffu, 0x12345678u, 0x9abcdef0u};
static const uint32_t flag_sets[] = {0, CF, ZF | PF, CF | OF | SF | AF};
static std::vector<uint8_t> with66(unsigned sz, std::vector<uint8_t> body) { if (sz == 2) body.insert(body.begin(), 0x66); return body; }

// BT/BTS/BTR/BTC r/m, r. Register operands mask the index to the operand width; memory operands treat the index as a
// signed offset into a bit string that spans memory below as well as above the operand's own address.
static void test_bt_register_index(Machine& m) {
    const int32_t offsets[] = {0, 1, 7, 8, 15, 16, 17, 31, 32, 33, 63, 64, 65, 255, 1000, 4000, -1, -8, -15, -16, -17, -31, -32, -33, -63, -64, -65, -255, -1000, -4000};
    for (unsigned sz : {4u, 2u}) for (uint8_t opc : {0xA3, 0xAB, 0xB3, 0xBB}) for (int mem = 0; mem < 2; ++mem) {
        Probe p{with66(sz, {0x0F, opc, uint8_t(mem ? 0x0B : 0xC8)}), mem ? EBX : -1, "bt* r/m, r"};
        auto one = [&](uint32_t index, uint32_t dst) {
            uint32_t in[8]; regs(in); in[ECX] = sz == 2 ? ((lcg() & 0xffff0000u) | (index & 0xffffu)) : index; in[EAX] = dst;
            uint8_t init[WINDOW]; fill_window(init);
            for (uint32_t fl : flag_sets) diff(m, p, in, fl, init, CF);
        };
        if (mem) for (int32_t o : offsets) one(uint32_t(o), 0);
        else { for (int32_t o : offsets) one(uint32_t(o), lcg()); for (uint32_t v : some) one(v, lcg()); }
    }
}
// BT/BTS/BTR/BTC r/m, imm8 (0F BA /4../7): the immediate is masked to the operand width and never moves the address.
// /0../3 are undefined opcodes and must fault.
static void test_bt_immediate(Machine& m) {
    const uint8_t imms[] = {0, 1, 7, 8, 15, 16, 17, 31, 32, 33, 63, 64, 127, 128, 255};
    for (unsigned sz : {4u, 2u}) for (int digit = 4; digit < 8; ++digit) for (int mem = 0; mem < 2; ++mem) for (uint8_t imm : imms) {
        Probe p{with66(sz, {0x0F, 0xBA, uint8_t((mem ? 0x03 : 0xC0) | digit << 3), imm}), mem ? EBX : -1, "bt* r/m, imm8"};
        uint32_t in[8]; regs(in); uint8_t init[WINDOW]; fill_window(init);
        for (uint32_t fl : flag_sets) diff(m, p, in, fl, init, CF);
    }
    for (int digit = 0; digit < 4; ++digit) for (int mem = 0; mem < 2; ++mem) {
        std::vector<uint8_t> enc{0x0F, 0xBA, uint8_t((mem ? 0x03 : 0xC0) | digit << 3), 3};
        FaultKind k = exec_fault(m, enc, 0, 0, 0, false);
        EXPECT(k == FaultKind::InvalidOpcode, "0f ba /%d must be an invalid opcode, got fault kind %d", digit, int(k));
        ++fault_cases;
    }
}
// BSF/BSR (and TZCNT/LZCNT with F3 on hosts that have them). A zero source sets ZF and leaves the destination alone.
static void test_bit_scan(Machine& m) {
    unsigned a, b, c, d; bool bmi = false, lzcnt = false;
    if (__get_cpuid_count(7, 0, &a, &b, &c, &d)) bmi = b >> 3 & 1;
    if (__get_cpuid(0x80000001u, &a, &b, &c, &d)) lzcnt = c >> 5 & 1;
    for (unsigned sz : {4u, 2u}) for (uint8_t opc : {0xBC, 0xBD}) for (int mem = 0; mem < 2; ++mem) for (int f3 = 0; f3 < 2; ++f3) {
        if (f3 && ((opc == 0xBC && !bmi) || (opc == 0xBD && !lzcnt))) { skipped += (std::size(some) + 12) * std::size(flag_sets); continue; }
        std::vector<uint8_t> body{0x0F, opc, uint8_t(mem ? 0x03 : 0xC1)};
        std::vector<uint8_t> enc = with66(sz, body); if (f3) enc.insert(enc.begin(), 0xF3);
        Probe p{enc, mem ? EBX : -1, f3 ? "tzcnt/lzcnt" : "bsf/bsr"};
        std::vector<uint32_t> srcs(std::begin(some), std::end(some));
        for (int i = 0; i < 6; ++i) srcs.push_back(1u << (lcg() % 32));
        for (int i = 0; i < 6; ++i) srcs.push_back(lcg());
        for (uint32_t src : srcs) {
            uint32_t in[8]; regs(in); in[ECX] = src; uint8_t init[WINDOW]; fill_window(init); poke(init, src);
            for (uint32_t fl : flag_sets) diff(m, p, in, fl, init, f3 ? CF | ZF : ZF);
        }
    }
}
// XADD and CMPXCHG, 8/16/32-bit, register, memory, lock-prefixed memory, and the aliasing forms.
static void test_xadd_cmpxchg(Machine& m) {
    for (int cmp = 0; cmp < 2; ++cmp) for (unsigned sz : {1u, 2u, 4u}) for (int form = 0; form < 5; ++form) {
        uint8_t opc = uint8_t((cmp ? 0xB0 : 0xC0) | (sz == 1 ? 0 : 1));
        // forms: 0 dst=edx; 1 [ebx]; 2 lock [ebx]; 3 dst=src (modrm C8 for cmpxchg: dst is the accumulator; xadd eax,eax);
        //        4 dst=ecx,src=edx with the accumulator elsewhere
        std::vector<uint8_t> enc = {0x0F, opc, uint8_t(form == 0 ? 0xCA : form == 3 ? (cmp ? 0xC8 : 0xC0) : form == 4 ? 0xD1 : 0x0B)};
        enc = with66(sz, enc); if (form == 2) enc.insert(enc.begin(), 0xF0);
        Probe p{enc, form == 1 || form == 2 ? EBX : -1, cmp ? "cmpxchg" : "xadd"};
        for (uint32_t x : some) for (uint32_t y : some) for (int equal = 0; equal < (cmp ? 2 : 1); ++equal) {
            uint32_t in[8]; regs(in); in[ECX] = x; in[EDX] = y; in[EAX] = equal ? (form == 4 ? x : y) : lcg();
            uint8_t init[WINDOW]; fill_window(init); poke(init, y);
            for (uint32_t fl : {0u, CF | ZF | SF | OF | PF | AF}) diff(m, p, in, fl, init, CF | PF | AF | ZF | SF | OF);
        }
    }
    // Precise fault check: a faulting xadd store to a read-only page must leave the source register and memory unchanged.
    for (int lock = 0; lock < 2; ++lock) for (unsigned sz : {1u, 2u, 4u}) {
        std::vector<uint8_t> enc = with66(sz, {0x0F, uint8_t(sz == 1 ? 0xC0 : 0xC1), 0x0B});
        if (lock) enc.insert(enc.begin(), 0xF0);
        m.mem.protect(Machine::DATA, Memory::PAGE, PROT_R | PROT_W);
        m.mem.w32(Machine::DATA + CENTER, 0x11223344u);
        m.mem.protect(Machine::DATA, Memory::PAGE, PROT_R);
        setup(m, enc, 0, 0x55667788u, 0, false);
        m.cpu.reg[EBX] = Machine::DATA + CENTER;
        m.cpu.eflags = 2u | CF | OF;
        FaultKind fk = fault_of([&] { m.cpu.run(0); });
        EXPECT(fk == FaultKind::AccessViolation, "xadd [ro] sz=%u lock=%d must fault with AccessViolation, got %d", sz, lock, int(fk));
        EXPECT(m.cpu.reg[ECX] == 0x55667788u, "xadd [ro] sz=%u lock=%d clobbered src reg: got %08x", sz, lock, m.cpu.reg[ECX]);
        EXPECT(m.cpu.eflags == (2u | CF | OF), "xadd [ro] sz=%u lock=%d clobbered eflags: got %x", sz, lock, m.cpu.eflags);
        EXPECT(m.mem.r32(Machine::DATA + CENTER) == 0x11223344u, "xadd [ro] sz=%u lock=%d modified read-only memory", sz, lock);
        m.mem.protect(Machine::DATA, Memory::PAGE, PROT_R | PROT_W);
        ++fault_cases;
    }
}
static void test_cmpxchg8b(Machine& m) {
    for (int lock = 0; lock < 2; ++lock) {
        std::vector<uint8_t> enc{0x0F, 0xC7, 0x0E}; if (lock) enc.insert(enc.begin(), 0xF0);
        Probe p{enc, ESI, "cmpxchg8b"};
        for (int equal = 0; equal < 2; ++equal) for (uint32_t lo : some) for (uint32_t hi : {0u, 0x80000000u, 0xdeadbeefu}) {
            uint32_t in[8]; regs(in); in[EAX] = lo; in[EDX] = hi; uint8_t init[WINDOW]; fill_window(init);
            poke(init, equal ? lo : lo ^ 1); poke(init, hi, 4, 4);
            for (uint32_t fl : {0u, CF | ZF | SF | OF | PF | AF}) diff(m, p, in, fl, init, ZF);
        }
    }
    EXPECT(exec_fault(m, {0x0F, 0xC7, 0xCE}, 0, 0, 0, false) == FaultKind::InvalidOpcode, "cmpxchg8b with a register operand must be an invalid opcode");
    ++fault_cases;
}
// SHLD/SHRD by imm8 and by CL. Count 0 changes nothing; OF is defined for count 1 only; 16-bit counts above 16 are
// architecturally undefined and skipped.
static void test_double_shifts(Machine& m) {
    const uint32_t vals2[] = {0, 1, 0x7fffffffu, 0x80000000u, 0xffffffffu, 0x12345678u, 0x9abcdef0u, 0x8001u};
    for (unsigned sz : {4u, 2u}) for (int right = 0; right < 2; ++right) for (int by_cl = 0; by_cl < 2; ++by_cl) for (int mem = 0; mem < 2; ++mem)
    for (unsigned cnt = 0; cnt <= 33; ++cnt) {
        unsigned eff = cnt & 31; if (sz == 2 && eff > 16) continue;
        uint8_t opc = uint8_t((right ? 0xAC : 0xA4) | by_cl);
        std::vector<uint8_t> enc{0x0F, opc, uint8_t(mem ? 0x13 : 0xD0)}; if (!by_cl) enc.push_back(uint8_t(cnt));
        enc = with66(sz, enc);
        Probe p{enc, mem ? EBX : -1, right ? "shrd" : "shld"};
        uint32_t def = eff == 0 ? ALL_FLAGS : eff == 1 ? (CF | OF | SF | ZF | PF) : (CF | SF | ZF | PF);
        for (uint32_t a : vals2) for (uint32_t b : vals2) {
            uint32_t in[8]; regs(in); in[EAX] = a; in[EDX] = b; in[ECX] = (lcg() & ~0xffu) | cnt;
            uint8_t init[WINDOW]; fill_window(init); poke(init, a);
            for (uint32_t fl : {0u, CF | ZF | SF | OF | PF | AF}) diff(m, p, in, fl, init, def);
        }
    }
    // The immediate form masks 255 to 31, like CL.
    for (uint8_t opc : {0xA4, 0xAC}) { Probe p{{0x0F, opc, 0xD0, 0xff}, -1, "double shift imm 255"}; uint32_t in[8]; regs(in); uint8_t init[WINDOW]; fill_window(init); diff(m, p, in, 0, init, CF | SF | ZF | PF); }
}
static void test_bswap_setcc_cmov_jcc(Machine& m) {
    for (int r = 0; r < 8; ++r) if (r != ESP && r != EBP) {
        Probe p{{0x0F, uint8_t(0xC8 + r)}, -1, "bswap"};
        for (uint32_t v : some) { uint32_t in[8]; regs(in); in[r] = v; uint8_t init[WINDOW]; fill_window(init); diff(m, p, in, CF | ZF, init, ALL_FLAGS); }
    }
    for (unsigned cc = 0; cc < 16; ++cc) for (uint32_t fl = 0; fl < 64; ++fl) {
        uint32_t f = (fl & 1 ? CF : 0u) | (fl & 2 ? PF : 0u) | (fl & 4 ? AF : 0u) | (fl & 8 ? ZF : 0u) | (fl & 16 ? SF : 0u) | (fl & 32 ? OF : 0u);
        uint32_t in[8]; regs(in); uint8_t init[WINDOW]; fill_window(init);
        diff(m, Probe{{0x0F, uint8_t(0x90 + cc), 0xC2}, -1, "setcc reg"}, in, f, init, ALL_FLAGS);
        diff(m, Probe{{0x0F, uint8_t(0x90 + cc), 0x03}, EBX, "setcc mem"}, in, f, init, ALL_FLAGS);
        diff(m, Probe{{0x0F, uint8_t(0x40 + cc), 0xC1}, -1, "cmovcc r32"}, in, f, init, ALL_FLAGS);
        diff(m, Probe{{0x0F, uint8_t(0x40 + cc), 0x03}, EBX, "cmovcc m32"}, in, f, init, ALL_FLAGS);
        diff(m, Probe{{0x66, 0x0F, uint8_t(0x40 + cc), 0xC1}, -1, "cmovcc r16"}, in, f, init, ALL_FLAGS);
        diff(m, Probe{{0x66, 0x0F, uint8_t(0x40 + cc), 0x03}, EBX, "cmovcc m16"}, in, f, init, ALL_FLAGS);
        // jcc rel32 over a mov edx, imm32: EDX changes only when the branch is not taken.
        diff(m, Probe{{0x0F, uint8_t(0x80 + cc), 5, 0, 0, 0, 0xBA, 0x11, 0x11, 0x11, 0x11}, -1, "jcc rel32"}, in, f, init, ALL_FLAGS);
        diff(m, Probe{{uint8_t(0x70 + cc), 5, 0xBA, 0x11, 0x11, 0x11, 0x11}, -1, "jcc rel8"}, in, f, init, ALL_FLAGS);
    }
}

// pinsrw / pextrw (66 0F C4 / C5): every lane (and imm >= 8 masking), register and memory sources,
// run differentially against this machine's CPU via movdqu load/store around xmm1. pextrw from memory is invalid.
static void test_pinsrw_pextrw(Machine& m) {
    for (unsigned lane = 0; lane < 8; ++lane) for (uint8_t hi : {uint8_t(0), uint8_t(0xf8)}) {
        uint8_t imm = uint8_t(lane | hi);
        uint32_t in[8]; regs(in); uint8_t init[WINDOW]; fill_window(init);
        // movdqu xmm1, [ebx]; pextrw eax, xmm1, imm
        diff(m, Probe{{0xF3, 0x0F, 0x6F, 0x0B, 0x66, 0x0F, 0xC5, 0xC1, imm}, EBX, "pextrw"}, in, 0, init, ALL_FLAGS);
        // movdqu xmm1, [ebx]; pinsrw xmm1, ecx, imm; movdqu [ebx+16], xmm1
        diff(m, Probe{{0xF3, 0x0F, 0x6F, 0x0B, 0x66, 0x0F, 0xC4, 0xC9, imm, 0xF3, 0x0F, 0x7F, 0x4B, 0x10}, EBX, "pinsrw reg"}, in, 0, init, ALL_FLAGS);
        // movdqu xmm1, [ebx]; pinsrw xmm1, word ptr [ebx+32], imm; movdqu [ebx+16], xmm1
        diff(m, Probe{{0xF3, 0x0F, 0x6F, 0x0B, 0x66, 0x0F, 0xC4, 0x4B, 0x20, imm, 0xF3, 0x0F, 0x7F, 0x4B, 0x10}, EBX, "pinsrw mem"}, in, 0, init, ALL_FLAGS);
    }
    EXPECT(exec_fault(m, {0x66, 0x0F, 0xC5, 0x01, 0}, 0, 0, 0, false) == FaultKind::InvalidOpcode, "pextrw with a memory source must be invalid");
    ++fault_cases;
}

// ---- MSVC-style corpus ----
// One routine in the shape cl.exe emits for bit sets, hashing, reference counts and branch-free selection, written
// with only EAX/ECX/EDX/ESI/EDI and EBX as the window centre so the same bytes run natively and in the interpreter.
// EAX is an LCG state, ECX the loop count, EDI the running checksum. No stack, no absolute addresses.
// IMPORTANT: native_run executes these bytes in 64-bit mode, while the interpreter decodes them as 32-bit x86.
// Keep the corpus REX-free (no 0x40-0x4F bytes, which are 1-byte inc/dec in 32-bit mode but REX prefixes in 64-bit)
// and avoid 64-bit-only encodings (r8-r15, 64-bit operand sizes, RIP-relative addressing) so both sides decode identically.
asm(".text\n.globl x86_corpus_begin\n.globl x86_corpus_end\n.intel_syntax noprefix\n"
    "x86_corpus_begin:\n"
    "  mov ecx, 160\n"
    "  mov edi, 0x9e3779b9\n"
    "1:\n"
    "  imul eax, eax, 1664525\n"
    "  add eax, 1013904223\n"
    // bit-set walk: signed bit offsets into the window, every flavour of bt*, dword and word operands
    "  mov edx, eax\n  sar edx, 21\n  bts [rbx], edx\n  adc edi, edi\n"
    "  mov edx, eax\n  sar edx, 22\n  btr [rbx], edx\n  adc edi, edi\n"
    "  mov edx, eax\n  sar edx, 23\n  btc [rbx], edx\n  adc edi, edi\n"
    "  mov edx, eax\n  sar edx, 20\n  bt [rbx], edx\n  sbb edi, edi\n  add edi, eax\n"
    "  mov edx, eax\n  sar edx, 21\n  bts [rbx+100], dx\n  adc edi, edx\n"
    "  mov esi, eax\n  mov edx, eax\n  shr edx, 3\n  bts esi, edx\n  adc edi, esi\n"
    "  btr esi, eax\n  adc edi, esi\n  btc esi, 7\n  sbb edi, esi\n  bt esi, 31\n  adc edi, esi\n"
    "  bts dword ptr [rbx+4], 9\n  adc edi, edi\n  btr dword ptr [rbx+4], 3\n  adc edi, edi\n"
    // bit scans on a guaranteed non-zero value
    "  mov esi, eax\n  or esi, 0x100\n  bsf edx, esi\n  add edi, edx\n  bsr edx, esi\n  xor edi, edx\n"
    // byte swap, reference counts, compare-and-swap
    "  bswap esi\n  lock xadd [rbx+200], esi\n  add edi, esi\n"
    "  mov edx, 1\n  lock xadd [rbx+204], edx\n  add edi, edx\n"
    "  mov edx, eax\n  xor edx, edi\n  lock cmpxchg [rbx+208], edx\n  sete dl\n  movzx edx, dl\n  add edi, edx\n"
    "  mov edx, edi\n  cmpxchg [rbx+212], edx\n  setne dl\n  movzx edx, dl\n  adc edi, edx\n"
    // double shifts and rotates (hash mixing)
    "  mov esi, edi\n  shld esi, eax, 5\n  add edi, esi\n"
    "  shrd esi, eax, cl\n  xor edi, esi\n"
    "  shld [rbx+216], eax, cl\n  shrd [rbx+216], edi, 3\n"
    "  mov edx, [rbx+216]\n  rol edx, 13\n  xor edi, edx\n"
    // branch-free min/max/clamp/abs and a conditional ladder
    "  mov esi, eax\n  mov edx, edi\n  cmp esi, edx\n  cmovl esi, edx\n  cmovge edx, eax\n  add edi, esi\n  sub edi, edx\n"
    "  mov edx, eax\n  neg edx\n  cmovs edx, eax\n  add edi, edx\n"
    "  cmp eax, 0x40000000\n  seta dl\n  movzx edx, dl\n  lea edi, [rdi+rdx*2+1]\n"
    "  test eax, 0x100\n  jz 2f\n  inc edi\n  jmp 3f\n"
    "2:\n  dec edi\n"
    "3:\n  dec ecx\n  jnz 1b\n"
    "  ret\n"
    "x86_corpus_end:\n"
    ".att_syntax prefix\n");
extern "C" const uint8_t x86_corpus_begin[], x86_corpus_end[];

static void test_msvc_corpus(Machine& m) {
    std::vector<uint8_t> code(x86_corpus_begin, x86_corpus_end);
    EXPECT(!code.empty() && code.back() == 0xC3, "corpus must end with ret");
    if (code.empty() || code.back() != 0xC3) return;
    code.pop_back();
    EXPECT(code.size() < 3000, "corpus must fit the 4 KiB code page, got %zu bytes", code.size());
    Probe p{code, EBX, "msvc-style corpus"};
    for (uint32_t seed : {1u, 0xdeadbeefu, 0x80000000u, 0x2545f491u}) {
        uint32_t in[8]; regs(in); in[EAX] = seed; uint8_t init[WINDOW]; fill_window(init);
        // Interpreter and CPU must agree on everything: registers, the full window and the final flags.
        diff(m, p, in, 0, init, ALL_FLAGS & ~AF);
    }
}

static void run_all() {
    Machine m;
    lcg_state = 0x2545f491u;
    auto section = [&](const char* name, void (*fn)(Machine&)) {
        int before = failures; uint64_t c0 = cases; printed = 0; fn(m);
        if (failures != before) printf("X86-CORE FAIL: stage2 %s\n", name); else (void)c0;
    };
    section("bt/bts/btr/btc r/m,r", test_bt_register_index);
    section("bt/bts/btr/btc r/m,imm8", test_bt_immediate);
    section("bsf/bsr/tzcnt/lzcnt", test_bit_scan);
    section("xadd/cmpxchg", test_xadd_cmpxchg);
    section("cmpxchg8b", test_cmpxchg8b);
    section("shld/shrd", test_double_shifts);
    section("bswap/setcc/cmovcc/jcc", test_bswap_setcc_cmov_jcc);
    section("pinsrw/pextrw", test_pinsrw_pextrw);
    section("msvc-style corpus", test_msvc_corpus);
}

}  // namespace stage2
