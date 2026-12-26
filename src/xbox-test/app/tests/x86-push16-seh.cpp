// SPDX-License-Identifier: GPL-3.0-or-later
// Off-device checks for the 66 operand-size prefix on PUSH and POP (r16, r/m16, imm16, imm8, PUSHFW,
// POPFW) and for SEH delivery of STATUS_PRIVILEGED_INSTRUCTION and STATUS_BREAKPOINT, caught and
// uncaught. Interpreter only (DBT off), so each ESP and EIP move is the instruction's own.
#include <cstdio>
#include <initializer_list>
#include <string>
#include <vector>
#include "../host/x86/x86_win32.h"
using namespace x86;

using Bytes = std::vector<uint8_t>;
static int checks = 0, failures = 0;
#define EXPECT(c, ...) do { ++checks; if (!(c)) { ++failures; std::printf("FAIL %s:%d: ", __FILE__, __LINE__); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)

static Bytes le32(uint32_t v) { return {uint8_t(v), uint8_t(v >> 8), uint8_t(v >> 16), uint8_t(v >> 24)}; }
static Bytes cat(std::initializer_list<Bytes> parts) {
    Bytes out;
    for (const Bytes& p : parts) out.insert(out.end(), p.begin(), p.end());
    return out;
}

struct Machine {
    Memory mem; ThunkTable thunks; Cpu cpu{mem, thunks};
    static constexpr uint32_t CODE = 0x10000, DATA = 0x20000, STACK = 0x30000, TOP = STACK + 4096 - 16;
    Machine() {
        cpu.dbt_enabled = false; thunks.base = 0x7FFE0000; map_thunk_page(mem, thunks);
        mem.map(CODE, 4096, PROT_R | PROT_W); mem.map(DATA, 4096, PROT_R | PROT_W); mem.map(STACK, 4096, PROT_R | PROT_W);
        mem.w32(DATA, 0x5566u);  // the r/m16 source of the FF /6 forms
    }
    // Writes code at CODE+off; the page is writable only while the copy happens.
    void put(uint32_t off, const Bytes& code) {
        mem.protect(CODE, 4096, PROT_R | PROT_W); mem.write_bytes(CODE + off, code.data(), uint32_t(code.size()));
        mem.protect(CODE, 4096, PROT_R | PROT_X);
    }
    // Program, then a ud2 stop right after it; EIP at CODE with the given ESP.
    void load(const Bytes& code, uint32_t esp) {
        put(0, code); put(uint32_t(code.size()), {0x0F, 0x0B});
        cpu.eip = CODE; cpu.reg[ESP] = esp; cpu.exited = false; cpu.depth = 0;
    }
    // True when the run ends on the ud2 stop at CODE+stop.
    bool stopped_at(uint32_t stop) {
        try { cpu.run(0); } catch (const Fault& f) { return f.kind == FaultKind::InvalidOpcode && f.eip == CODE + stop; }
        return false;
    }
    // FS:[0] chain with one registration whose handler sits at CODE+0x400.
    void seh(const Bytes& handler) {
        put(0x400, handler);
        mem.w32(DATA + 0x200, 0xFFFFFFFFu); mem.w32(DATA + 0x204, CODE + 0x400);
        mem.w32(DATA + 0x100, DATA + 0x200); cpu.fs_base = DATA + 0x100;
    }
    uint32_t calls() { return mem.r32(DATA + 0x44); }   // handler invocations
    uint32_t caught() { return mem.r32(DATA + 0x40); }  // ExceptionCode the handler took, 0 if none
};

// Guest SEH handler, stdcall (record, frame, context, dispatcher). Every call bumps DATA+44h. When
// ExceptionCode == want it stores the code at DATA+40h, ExceptionAddress at DATA+60h and the CONTEXT
// Eip at DATA+64h, then adds `step` to that Eip (0: no edit). It returns ExceptionContinueExecution.
// Any other code gets ExceptionContinueSearch.
static Bytes seh_handler(uint32_t want, uint8_t step) {
    Bytes match = cat({{0xA3}, le32(Machine::DATA + 0x40),          // mov [DATA+40h],eax
                       {0x8B, 0x4C, 0x24, 0x0C},                    // mov ecx,[esp+0Ch]  CONTEXT
                       {0x8B, 0x54, 0x24, 0x04, 0x8B, 0x52, 0x0C},  // mov edx,[esp+4]; mov edx,[edx+0Ch]  ExceptionAddress
                       {0x89, 0x15}, le32(Machine::DATA + 0x60),    // mov [DATA+60h],edx
                       {0x8B, 0x91}, le32(0xB8),                    // mov edx,[ecx+0B8h]  CONTEXT.Eip
                       {0x89, 0x15}, le32(Machine::DATA + 0x64)});  // mov [DATA+64h],edx
    if (step) match = cat({match, {0x83, 0x81}, le32(0xB8), {step}});  // add dword [ecx+0B8h],step
    match = cat({match, {0x31, 0xC0, 0xC2, 0x10, 0x00}});               // xor eax,eax; ret 10h
    return cat({
        {0xFF, 0x05}, le32(Machine::DATA + 0x44),           // inc dword [DATA+44h]
        {0x8B, 0x44, 0x24, 0x04, 0x8B, 0x00},               // mov eax,[esp+4]; mov eax,[eax]
        {0x3D}, le32(want),                                 // cmp eax,want
        {0x75, uint8_t(match.size())}, match,               // jne pass
        {0xB8, 0x01, 0x00, 0x00, 0x00, 0xC2, 0x10, 0x00},  // pass: mov eax,1; ret 10h
    });
}

struct Raised { bool any; FaultKind kind; uint32_t eip; std::string text; };
static Raised run_fault(Machine& m) {
    try { m.cpu.run(0); } catch (const Fault& f) { return {true, f.kind, f.eip, f.what()}; }
    return {false, FaultKind::AccessViolation, 0, ""};
}

// PUSH forms: ESP moves by the operand size, the stored value is its low bytes, EIP moves by the length.
static void test_pushes() {
    struct Row { const char* name; Bytes code; uint32_t len; int32_t delta; unsigned size; uint32_t value; };
    const uint32_t base = Machine::STACK + 0x800;
    const Row rows[] = {
        {"50 push eax", {0x50}, 1, -4, 4, 0xA1B2C3D4u},
        {"66 50 push ax", {0x66, 0x50}, 2, -2, 2, 0xA1B2C3D4u},
        {"66 68 push imm16", {0x66, 0x68, 0x34, 0x12}, 4, -2, 2, 0x1234u},
        {"68 push imm32", {0x68, 0x78, 0x56, 0x34, 0x12}, 5, -4, 4, 0x12345678u},
        {"66 6A push imm8", {0x66, 0x6A, 0xFF}, 3, -2, 2, 0xFFFFu},
        {"6A push imm8", {0x6A, 0xFF}, 2, -4, 4, 0xFFFFFFFFu},
        {"66 FF 35 push r/m16", cat({{0x66, 0xFF, 0x35}, le32(Machine::DATA)}), 7, -2, 2, 0x5566u},
        {"FF 35 push r/m32", cat({{0xFF, 0x35}, le32(Machine::DATA)}), 6, -4, 4, 0x5566u},
        {"66 9C pushfw", {0x66, 0x9C}, 2, -2, 2, 0x43u},
        {"9C pushfd", {0x9C}, 1, -4, 4, 0x43u},
    };
    for (const Row& r : rows) {
        Machine m;
        m.cpu.reg[EAX] = 0xA1B2C3D4u; m.cpu.eflags = 0x43u;
        m.load(r.code, base);
        EXPECT(m.stopped_at(r.len), "%s: EIP must advance %u bytes", r.name, r.len);
        const uint32_t esp = base + uint32_t(r.delta), mask = r.size == 4 ? 0xFFFFFFFFu : 0xFFFFu;
        EXPECT(m.cpu.reg[ESP] == esp, "%s: ESP moved %d, want %d", r.name, int(m.cpu.reg[ESP] - base), r.delta);
        EXPECT(m.mem.r(esp, r.size) == (r.value & mask), "%s: stored %08x, want %08x", r.name, m.mem.r(esp, r.size), r.value & mask);
    }
}

// POP forms: ESP moves up by the operand size; a 16-bit pop writes only the low half of its target.
static void test_pops() {
    const uint32_t base = Machine::STACK + 0x800;
    { Machine m; m.cpu.reg[EAX] = 0xFFFF0000u; m.mem.w32(base, 0x1234u);
      m.load({0x66, 0x58}, base);  // pop ax
      EXPECT(m.stopped_at(2) && m.cpu.reg[ESP] == base + 2 && m.cpu.reg[EAX] == 0xFFFF1234u,
             "66 58 pop ax: esp %08x eax %08x", m.cpu.reg[ESP], m.cpu.reg[EAX]); }
    { Machine m; m.mem.w32(base, 0x12345678u);
      m.load({0x58}, base);  // pop eax
      EXPECT(m.stopped_at(1) && m.cpu.reg[ESP] == base + 4 && m.cpu.reg[EAX] == 0x12345678u,
             "58 pop eax: esp %08x eax %08x", m.cpu.reg[ESP], m.cpu.reg[EAX]); }
    { Machine m; m.mem.w32(base, 0xCAFEu);
      m.load(cat({{0x66, 0x8F}, {0x05}, le32(Machine::DATA + 0x10)}), base);  // pop word [DATA+10h]
      EXPECT(m.stopped_at(7) && m.cpu.reg[ESP] == base + 2 && m.mem.r32(Machine::DATA + 0x10) == 0xCAFEu,
             "66 8F pop r/m16: esp %08x word %08x", m.cpu.reg[ESP], m.mem.r32(Machine::DATA + 0x10)); }
    { Machine m; m.mem.w32(base, 0xCAFEBABEu);
      m.load(cat({{0x8F}, {0x05}, le32(Machine::DATA + 0x10)}), base);  // pop dword [DATA+10h]
      EXPECT(m.stopped_at(6) && m.cpu.reg[ESP] == base + 4 && m.mem.r32(Machine::DATA + 0x10) == 0xCAFEBABEu,
             "8F pop r/m32: esp %08x dword %08x", m.cpu.reg[ESP], m.mem.r32(Machine::DATA + 0x10)); }
    { Machine m; m.mem.w32(base, 0x0841u); m.cpu.eflags = 2u;
      m.load({0x66, 0x9D}, base);  // popfw
      EXPECT(m.stopped_at(2) && m.cpu.reg[ESP] == base + 2 && (m.cpu.eflags & 0x0cd5u) == 0x841u,
             "66 9D popfw: esp %08x flags %08x", m.cpu.reg[ESP], m.cpu.eflags); }
    { Machine m; m.mem.w32(base, 0x0841u); m.cpu.eflags = 2u;
      m.load({0x9D}, base);  // popfd
      EXPECT(m.stopped_at(1) && m.cpu.reg[ESP] == base + 4 && (m.cpu.eflags & 0x0cd5u) == 0x841u,
             "9D popfd: esp %08x flags %08x", m.cpu.reg[ESP], m.cpu.eflags); }
}

static void test_seh() {
    const Bytes marker = cat({{0xC7, 0x05}, le32(Machine::DATA + 0x50), {0x42, 0x00, 0x00, 0x00}});  // mov dword [DATA+50h],42h
    {  // STATUS_PRIVILEGED_INSTRUCTION caught: the handler resumes after in al,60h
        Machine m;
        m.seh(seh_handler(0xC0000096u, 2));
        m.load(cat({{0xE4, 0x60}, marker}), Machine::TOP);
        EXPECT(m.stopped_at(12), "caught privileged: no stop at the ud2 after the marker");
        EXPECT(m.caught() == 0xC0000096u && m.mem.r32(Machine::DATA + 0x50) == 0x42u,
               "caught privileged: code %08x marker %08x", m.caught(), m.mem.r32(Machine::DATA + 0x50));
        EXPECT(m.mem.r32(Machine::DATA + 0x60) == Machine::CODE && m.mem.r32(Machine::DATA + 0x64) == Machine::CODE,
               "caught privileged: ExceptionAddress %08x, CONTEXT.Eip %08x, want the instruction", m.mem.r32(Machine::DATA + 0x60), m.mem.r32(Machine::DATA + 0x64));
    }
    {  // STATUS_PRIVILEGED_INSTRUCTION uncaught: one handler call, then the original Unsupported fault
        Machine m; m.seh(seh_handler(0x80000003u, 0));
        m.load({0xE4, 0x60}, Machine::TOP);
        Raised r = run_fault(m);
        EXPECT(r.any && r.kind == FaultKind::Unsupported && r.eip == Machine::CODE && r.text.find("in/out") != std::string::npos,
               "uncaught privileged: %s", r.text.c_str());
        EXPECT(m.calls() == 1 && m.caught() == 0, "uncaught privileged: calls %u caught %08x", m.calls(), m.caught());
    }
    {  // hlt stays a plain Unsupported fault (the harness stop sentinel), never SEH
        Machine m; m.load({0xF4}, Machine::TOP);
        Raised r = run_fault(m);
        EXPECT(r.any && r.kind == FaultKind::Unsupported && r.eip == Machine::CODE && r.text.find("hlt") != std::string::npos,
               "uncaught hlt: %s", r.text.c_str());
    }
    {  // STATUS_BREAKPOINT caught: ExceptionAddress and CONTEXT.Eip are both the int3; the handler steps Eip by one
        Machine m; m.seh(seh_handler(0x80000003u, 1));
        m.load(cat({{0xCC}, marker}), Machine::TOP);
        EXPECT(m.stopped_at(11), "caught breakpoint: did not resume after the int3 byte");
        EXPECT(m.caught() == 0x80000003u && m.mem.r32(Machine::DATA + 0x50) == 0x42u,
               "caught breakpoint: code %08x marker %08x", m.caught(), m.mem.r32(Machine::DATA + 0x50));
        EXPECT(m.mem.r32(Machine::DATA + 0x60) == Machine::CODE && m.mem.r32(Machine::DATA + 0x64) == Machine::CODE,
               "caught breakpoint: ExceptionAddress %08x, CONTEXT.Eip %08x, want the int3 at CODE", m.mem.r32(Machine::DATA + 0x60), m.mem.r32(Machine::DATA + 0x64));
    }
    {  // STATUS_BREAKPOINT uncaught with no chain: the Breakpoint fault is kept
        Machine m; m.load({0xCC}, Machine::TOP);
        Raised r = run_fault(m);
        EXPECT(r.any && r.kind == FaultKind::Breakpoint && r.eip == Machine::CODE, "uncaught breakpoint: %s", r.text.c_str());
    }
    {  // STATUS_BREAKPOINT with a chain that does not take it: still the Breakpoint fault, one call
        Machine m; m.seh(seh_handler(0xC0000096u, 0));
        m.load({0xCC}, Machine::TOP);
        Raised r = run_fault(m);
        EXPECT(r.any && r.kind == FaultKind::Breakpoint && r.eip == Machine::CODE && m.calls() == 1,
               "breakpoint with a non-matching chain: %s calls %u", r.text.c_str(), m.calls());
    }
}

// Faulting 66 stack writes leave ESP where it was; 66 forms with SP, the register ModRM and the
// DBT fallback; cli through SEH with STATUS_PRIVILEGED_INSTRUCTION.
static void test_faults_and_forms() {
    const uint32_t base = Machine::STACK + 0x800;
    const Bytes marker = cat({{0xC7, 0x05}, le32(Machine::DATA + 0x50), {0x42, 0x00, 0x00, 0x00}});  // mov dword [DATA+50h],42h
    {  // 66 8F to an unmapped address: the store faults, ESP stays put
        Machine m; m.mem.w32(base, 0x1234u);
        m.load(cat({{0x66, 0x8F}, {0x05}, le32(0x40000)}), base);
        Raised r = run_fault(m);
        EXPECT(r.any && r.kind == FaultKind::AccessViolation && m.cpu.reg[ESP] == base,
               "66 8F unmapped: kind %d esp %08x want %08x", int(r.kind), m.cpu.reg[ESP], base);
    }
    {  // 66 8F to a read-only page: the store faults, ESP stays put
        Machine m; m.mem.map(0x40000, Memory::PAGE, PROT_R); m.mem.w32(base, 0x1234u);
        m.load(cat({{0x66, 0x8F}, {0x05}, le32(0x40000)}), base);
        Raised r = run_fault(m);
        EXPECT(r.any && r.kind == FaultKind::AccessViolation && m.cpu.reg[ESP] == base,
               "66 8F read-only: kind %d esp %08x want %08x", int(r.kind), m.cpu.reg[ESP], base);
    }
    {  // 66 50 onto a read-only stack page: the push faults, ESP stays put
        Machine m; m.mem.map(0x40000, Memory::PAGE, PROT_R); m.cpu.reg[EAX] = 0xA1B2C3D4u;
        m.load({0x66, 0x50}, 0x40100);
        Raised r = run_fault(m);
        EXPECT(r.any && r.kind == FaultKind::AccessViolation && m.cpu.reg[ESP] == 0x40100u,
               "66 50 read-only stack: kind %d esp %08x", int(r.kind), m.cpu.reg[ESP]);
    }
    {  // 66 54 pushes SP as it was before the decrement
        Machine m; m.load({0x66, 0x54}, base);
        EXPECT(m.stopped_at(2) && m.cpu.reg[ESP] == base - 2 && m.mem.r(base - 2, 2) == (base & 0xFFFFu),
               "66 54 push sp: esp %08x word %04x", m.cpu.reg[ESP], m.mem.r(base - 2, 2));
    }
    {  // 66 5C pops into SP: the popped word replaces the low half of SP
        Machine m; m.mem.w32(base, 0x1234u);
        m.load({0x66, 0x5C}, base);
        EXPECT(m.stopped_at(2) && m.cpu.reg[ESP] == ((base & 0xFFFF0000u) | 0x1234u),
               "66 5C pop sp: esp %08x", m.cpu.reg[ESP]);
    }
    {  // 66 8F C0 pops into AX and keeps the upper half of EAX
        Machine m; m.cpu.reg[EAX] = 0xFFFF0000u; m.mem.w32(base, 0x5678u);
        m.load({0x66, 0x8F, 0xC0}, base);
        EXPECT(m.stopped_at(3) && m.cpu.reg[ESP] == base + 2 && m.cpu.reg[EAX] == 0xFFFF5678u,
               "66 8F C0 pop ax: esp %08x eax %08x", m.cpu.reg[ESP], m.cpu.reg[EAX]);
    }
    {  // 66 FF F0 pushes AX and leaves EAX whole
        Machine m; m.cpu.reg[EAX] = 0xABCD1234u;
        m.load({0x66, 0xFF, 0xF0}, base);
        EXPECT(m.stopped_at(3) && m.cpu.reg[ESP] == base - 2 && m.mem.r(base - 2, 2) == 0x1234u && m.cpu.reg[EAX] == 0xABCD1234u,
               "66 FF F0 push ax: esp %08x eax %08x", m.cpu.reg[ESP], m.cpu.reg[EAX]);
    }
    {  // cli is privileged: caught through SEH as STATUS_PRIVILEGED_INSTRUCTION, resumed after its byte
        Machine m; m.seh(seh_handler(0xC0000096u, 1));
        m.load(cat({{0xFA}, marker}), Machine::TOP);
        EXPECT(m.stopped_at(11) && m.caught() == 0xC0000096u && m.mem.r32(Machine::DATA + 0x60) == Machine::CODE
               && m.mem.r32(Machine::DATA + 0x50) == 0x42u,
               "cli caught: code %08x address %08x marker %08x", m.caught(), m.mem.r32(Machine::DATA + 0x60), m.mem.r32(Machine::DATA + 0x50));
    }
    {  // 66 FF 35 with the DBT on when the 4-GiB reservation exists; the translator must fall back to the interpreter
        Machine m; m.cpu.dbt_enabled = m.mem.base() != nullptr;
        m.load(cat({{0x66, 0xFF, 0x35}, le32(Machine::DATA)}), base);
        EXPECT(m.stopped_at(7) && m.cpu.reg[ESP] == base - 2 && m.mem.r(base - 2, 2) == 0x5566u,
               "66 FF 35 (DBT %s): esp %08x word %04x", m.cpu.dbt_enabled ? "on" : "off", m.cpu.reg[ESP], m.mem.r(base - 2, 2));
    }
}

int main() {
    test_pushes();
    test_pops();
    test_seh();
    test_faults_and_forms();
    if (failures) { std::printf("x86-push16-seh: %d of %d checks failed\n", failures, checks); return 1; }
    std::printf("x86-push16-seh: %d checks passed\n", checks);
    return 0;
}
