// SPDX-License-Identifier: GPL-3.0-or-later
// Linux-only proof of concept: translate a bounded PE32 integer block to x86-64
// long-mode code, compare it with the existing interpreter, and benchmark it.
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>
#include "../host/x86/x86_dbt.h"
#include "../host/x86/x86_win32.h"

#if !defined(__linux__) || !defined(__x86_64__)
#error "x86-dbt is an off-device Linux x86-64 proof of concept"
#endif

using namespace x86;
namespace {
constexpr uint32_t CODE = 0x10000;
constexpr uint32_t DATA = 0x20000;
constexpr uint32_t PAGE = 4096;
constexpr uint32_t EIP_OFFSET = 32;
constexpr uint32_t FLAGS_OFFSET = 36;
constexpr uint32_t MEMORY_OFFSET = 40;
constexpr uint32_t FLAG_MASK = CF | PF | AF | ZF | SF | DF | OF;
constexpr uint8_t host_reg[8] = {0, 1, 2, 6, 7, 8, 9, 10};

struct State {
    uint32_t reg[8] = {};
    uint32_t eip = 0;
    uint32_t eflags = 2;
    uint8_t* memory = nullptr;
};
static_assert(offsetof(State, eip) == EIP_OFFSET, "generated-code state layout");
static_assert(offsetof(State, eflags) == FLAGS_OFFSET, "generated-code state layout");
static_assert(offsetof(State, memory) == MEMORY_OFFSET, "generated-code state layout");

using dbt::Emitter;
using dbt::Executable;

static void mov_reg_mem(Emitter& out, uint8_t dst, uint8_t base, uint8_t disp) {
    out.rex(dst, 0, base); out.b(0x8B); out.modrm(1, dst, base);
    if ((base & 7) == 4) out.b(0x24);
    out.b(disp);
}
static void store_reg_mem(Emitter& out, uint8_t base, uint32_t disp, uint8_t src) {
    out.rex(src, 0, base); out.b(0x89); out.modrm(2, src, base);
    if ((base & 7) == 4) out.b(0x24);
    out.d(disp);
}
static void mov_imm(Emitter& out, uint8_t dst, uint32_t value) {
    out.rex(0, 0, dst); out.b(uint8_t(0xB8 + (dst & 7))); out.d(value);
}
static void register_op(Emitter& out, uint8_t opcode, uint8_t dst, uint8_t src) {
    out.rex(src, 0, dst); out.b(opcode); out.modrm(3, src, dst);
}
static uint32_t read32(const std::vector<uint8_t>& code, size_t& pc) {
    if (pc + 4 > code.size()) throw std::runtime_error("truncated disp32/immediate");
    uint32_t v = uint32_t(code[pc]) | (uint32_t(code[pc + 1]) << 8) |
                 (uint32_t(code[pc + 2]) << 16) | (uint32_t(code[pc + 3]) << 24);
    pc += 4; return v;
}
static uint8_t read8(const std::vector<uint8_t>& code, size_t& pc) {
    if (pc >= code.size()) throw std::runtime_error("truncated instruction");
    return code[pc++];
}
static void emit_binary(Emitter& out, uint8_t opcode, uint8_t dst, uint8_t src) {
    register_op(out, opcode, host_reg[dst], host_reg[src]);
}
static void emit_absolute_memory(Emitter& out, uint8_t opcode, uint8_t reg, uint32_t address,
                                 uint32_t data_base) {
    if (address < data_base || uint64_t(address) + 4 > uint64_t(data_base) + PAGE)
        throw std::runtime_error("memory operand outside the PoC data page");
    uint8_t host = host_reg[reg];
    out.rex(host, 0, 11); out.b(opcode); out.modrm(2, host, 3); out.d(address - data_base);
}

// Decode only the explicitly listed guest encodings. Register numbers are
// translated to caller-saved host registers; guest stack operations and
// control transfers other than block-ending jz/jnz exits are not part of this spike.
static std::vector<uint8_t> translate(const std::vector<uint8_t>& guest, uint32_t guest_pc,
                                      uint32_t data_base) {
    if (guest.empty() || guest.size() > 128) throw std::runtime_error("invalid block size");
    Emitter out;
    out.b(0x57);                         // save state* (RDI)
    out.b(0x48); out.b(0x83); out.b(0xEC); out.b(8); // local exit-EIP slot; aligned stack
    mov_reg_mem(out, 11, 7, FLAGS_OFFSET); // R11D = guest EFLAGS
    out.b(0x41); out.b(0x53); out.b(0x9D); // push R11; popfq
    out.rex(11, 0, 7, true); out.b(0x8B); out.modrm(1, 11, 7); out.b(MEMORY_OFFSET); // R11 = memory base
    for (unsigned i : {0u, 1u, 2u, 3u, 5u, 6u, 7u, 4u}) mov_reg_mem(out, host_reg[i], 7, uint8_t(i * 4));

    size_t pc = 0; bool branched = false;
    while (pc < guest.size()) {
        const uint8_t op = read8(guest, pc);
        if (op >= 0xB8 && op <= 0xBF) {
            uint8_t reg = uint8_t(op - 0xB8); mov_imm(out, host_reg[reg], read32(guest, pc));
        } else if (op == 0x8B) { // mov r32,r/m32 (register form)
            uint8_t m = read8(guest, pc);
            if ((m >> 6) != 3) throw std::runtime_error("mov memory form not supported");
            register_op(out, 0x8B, host_reg[m & 7], host_reg[(m >> 3) & 7]);
        } else if (op == 0x01 || op == 0x29 || op == 0x21 || op == 0x09 || op == 0x31 || op == 0x39) {
            uint8_t m = read8(guest, pc);
            if ((m >> 6) != 3) throw std::runtime_error("ALU memory form not supported");
            emit_binary(out, op, uint8_t(m & 7), uint8_t((m >> 3) & 7));
        } else if (op == 0x03 || op == 0x89) {
            uint8_t m = read8(guest, pc);
            uint32_t address;
            if ((m >> 6) != 0 || (m & 7) != 5) throw std::runtime_error("only absolute dword memory is supported");
            address = read32(guest, pc);
            if (op == 0x03) emit_absolute_memory(out, 0x03, uint8_t((m >> 3) & 7), address, data_base);
            else emit_absolute_memory(out, 0x89, uint8_t((m >> 3) & 7), address, data_base);
        } else if (op == 0x8D) { // lea r32,[base + index*scale + disp8]
            uint8_t m = read8(guest, pc);
            if (((m >> 6) != 1) || ((m & 7) != 4)) throw std::runtime_error("unsupported lea addressing form");
            uint8_t sib = read8(guest, pc), scale = uint8_t(sib >> 6);
            uint8_t index = uint8_t((sib >> 3) & 7), base = uint8_t(sib & 7);
            if (index == 4 || base == 5) throw std::runtime_error("unsupported lea SIB register");
            int8_t disp = static_cast<int8_t>(read8(guest, pc));
            uint8_t dst = host_reg[(m >> 3) & 7], idx = host_reg[index], bas = host_reg[base];
            out.rex(dst, idx, bas); out.b(0x8D); out.modrm(1, dst, 4);
            out.b(uint8_t((scale << 6) | ((idx & 7) << 3) | (bas & 7))); out.b(uint8_t(disp));
        } else if (op == 0x81 || op == 0x83) { // immediate ALU on a register
            uint8_t m = read8(guest, pc);
            if ((m >> 6) != 3) throw std::runtime_error("immediate ALU memory form not supported");
            uint8_t group = uint8_t((m >> 3) & 7), reg = host_reg[m & 7];
            if (op == 0x81 && group != 0 && group != 1 && group != 4 && group != 5 && group != 6 && group != 7)
                throw std::runtime_error("unsupported immediate ALU group");
            if (op == 0x83 && group != 0 && group != 1 && group != 4 && group != 5 && group != 6 && group != 7)
                throw std::runtime_error("unsupported immediate ALU group");
            if (op == 0x83) {
                out.rex(0, 0, reg); out.b(0x83); out.modrm(3, group, reg); out.b(read8(guest, pc));
            } else {
                out.rex(0, 0, reg); out.b(0x81); out.modrm(3, group, reg); out.d(read32(guest, pc));
            }
        } else if (op == 0x6B) { // imul r32,r/m32,imm8 (register source)
            uint8_t m = read8(guest, pc);
            if ((m >> 6) != 3) throw std::runtime_error("imul memory form not supported");
            uint8_t dst = host_reg[(m >> 3) & 7], src = host_reg[m & 7];
            out.rex(dst, 0, src); out.b(0x6B); out.modrm(3, dst, src); out.b(read8(guest, pc));
        } else if (op == 0xC1) { // immediate shifts on a register
            uint8_t m = read8(guest, pc);
            if ((m >> 6) != 3) throw std::runtime_error("shift memory form not supported");
            uint8_t group = uint8_t((m >> 3) & 7), reg = host_reg[m & 7];
            if (group != 4 && group != 5 && group != 7) throw std::runtime_error("unsupported shift group");
            out.rex(0, 0, reg); out.b(0xC1); out.modrm(3, group, reg); out.b(read8(guest, pc));
        } else if (op == 0x74 || op == 0x75) { // jz/jnz ends the translated block
            int8_t rel = static_cast<int8_t>(read8(guest, pc));
            int64_t target_off = int64_t(pc) + rel;
            if (target_off < 0 || target_off >= int64_t(guest.size())) throw std::runtime_error("conditional target outside test block");
            const uint32_t fallthrough = guest_pc + uint32_t(pc);
            const uint32_t target = guest_pc + uint32_t(target_off);
            out.b(0x0F); out.b(op == 0x74 ? 0x84 : 0x85);
            size_t to_taken = out.bytes.size(); out.d(0);
            mov_imm(out, 11, fallthrough);
            out.b(0xE9); size_t to_end = out.bytes.size(); out.d(0);
            size_t taken = out.bytes.size(); mov_imm(out, 11, target);
            size_t end = out.bytes.size();
            out.patch32(to_taken, int32_t(taken - (to_taken + 4)));
            out.patch32(to_end, int32_t(end - (to_end + 4)));
            branched = true; break;
        } else {
            char message[80]; std::snprintf(message, sizeof message, "unsupported guest opcode %02x at +%zx", op, pc - 1);
            throw std::runtime_error(message);
        }
    }
    if (pc == guest.size() && !branched) mov_imm(out, 11, guest_pc + uint32_t(pc));

    // The selected EIP is in R11D. Save architectural state without allowing
    // the host ABI's extra flags or callee-saved register rules to leak in.
    out.b(0x44); out.b(0x89); out.b(0x1C); out.b(0x24); // save selected EIP in local slot
    out.b(0x4C); out.b(0x8B); out.b(0x5C); out.b(0x24); out.b(8); // R11 = saved state*
    for (unsigned i = 0; i != 8; ++i) store_reg_mem(out, 11, i * 4, host_reg[i]);
    out.b(0x9C); out.b(0x58); // pushfq; pop rax
    out.b(0x25); out.d(0x00000CD7); // keep defined x86 EFLAGS and reserved bit 1
    store_reg_mem(out, 11, FLAGS_OFFSET, 0);
    out.b(0xFC); // clear DF before returning to the host ABI
    out.b(0x8B); out.b(0x04); out.b(0x24); // eax = local selected EIP
    store_reg_mem(out, 11, EIP_OFFSET, 0);
    out.b(0x48); out.b(0x83); out.b(0xC4); out.b(8); // discard local EIP
    out.b(0x5F);                           // restore RDI state*
    out.b(0x8B); out.b(0x47); out.b(EIP_OFFSET); // return state.eip
    out.b(0xC3);
    return out.bytes;
}


struct Machine {
    Memory memory;
    ThunkTable thunks;
    Cpu cpu{memory, thunks};
    Machine(const std::vector<uint8_t>& program) {
        memory.map(CODE, PAGE, PROT_R | PROT_W);
        memory.write_bytes(CODE, program.data(), uint32_t(program.size()));
        memory.protect(CODE, PAGE, PROT_R | PROT_X);
        memory.map(DATA, PAGE, PROT_R | PROT_W);
    }
    void run_steps(unsigned count) { while (count--) cpu.step(); }
};

static std::vector<uint8_t> compare_program() {
    std::vector<uint8_t> c = {
        0xB8, 0x78, 0x56, 0x34, 0x12,       // mov eax,0x12345678
        0x01, 0xC8,                           // add eax,ecx
        0x29, 0xD0,                           // sub eax,edx
        0x21, 0xF0,                           // and eax,esi
        0x09, 0xF8,                           // or eax,edi
        0x31, 0xD8,                           // xor eax,ebx
        0x03, 0x05, 0x04, 0x00, 0x02, 0x00, // add eax,[DATA+4]
        0x8D, 0x44, 0x48, 0x08,              // lea eax,[eax+ecx*2+8]
        0x89, 0x05, 0x08, 0x00, 0x02, 0x00, // mov [DATA+8],eax
        0x39, 0xE8,                           // cmp eax,ebp
        0x74, 0x03,                           // jz hlt; otherwise add eax,3
        0x83, 0xC0, 0x03,                     // add eax,3 (interpreter tail)
        0xF4                                  // hlt (explicit test stop)
    };
    return c;
}
static std::vector<uint8_t> integer_kernel() {
    return {
        0x8B, 0xF0,                           // mov esi,eax (old x)
        0x8B, 0xD1,                           // mov edx,ecx (i)
        0x81, 0xC2, 0xB9, 0x79, 0x37, 0x9E, // add edx,0x9e3779b9
        0x31, 0xD0,                           // xor eax,edx
        0x6B, 0xC0, 0x21,                     // imul eax,eax,33
        0xC1, 0xEE, 0x07,                     // shr esi,7
        0x01, 0xF0                            // add eax,esi
    };
}
static State initial_state(Machine& machine, std::mt19937& random) {
    State state; for (uint32_t& r : state.reg) r = random();
    state.eflags = 2u | ((random() & 1) ? uint32_t(CF) : 0u); state.eip = CODE;
    state.memory = machine.memory.page[DATA >> 12];
    machine.memory.w32(DATA + 4, random()); machine.memory.w32(DATA + 8, random());
    std::memcpy(machine.cpu.reg, state.reg, sizeof state.reg);
    machine.cpu.eflags = state.eflags; machine.cpu.eip = CODE;
    return state;
}
static bool run_to_hlt(Cpu& cpu, uint32_t hlt) {
    try { while (true) cpu.step(); }
    catch (const Fault& f) { return f.kind == FaultKind::Unsupported && f.eip == hlt; }
}
static int differential_test(const Executable& executable) {
    const auto program = compare_program();
    std::mt19937 random(0x58424E31u);
    for (unsigned n = 0; n != 1000; ++n) {
        Machine interpreted(program), translated(program);
        State state = initial_state(translated, random);
        // The interpreter and translator see identical data bytes.
        std::memcpy(interpreted.memory.page[DATA >> 12], translated.memory.page[DATA >> 12], PAGE);
        std::memcpy(interpreted.cpu.reg, state.reg, sizeof state.reg);
        interpreted.cpu.eip = state.eip; interpreted.cpu.eflags = state.eflags;
        const uint32_t exit_eip = executable(state);
        if (exit_eip != state.eip) throw std::runtime_error("generated function return did not match guest EIP");
        std::memcpy(translated.cpu.reg, state.reg, sizeof state.reg);
        translated.cpu.eip = state.eip; translated.cpu.eflags = state.eflags;
        if (!run_to_hlt(translated.cpu, CODE + uint32_t(program.size() - 1))) throw std::runtime_error("translated tail did not reach hlt");
        if (!run_to_hlt(interpreted.cpu, CODE + uint32_t(program.size() - 1))) throw std::runtime_error("interpreter did not reach hlt");
        State final_state;
        std::memcpy(final_state.reg, translated.cpu.reg, sizeof final_state.reg);
        final_state.eflags = translated.cpu.eflags; final_state.eip = translated.cpu.eip;
        final_state.memory = translated.memory.page[DATA >> 12];
        if (std::memcmp(final_state.reg, interpreted.cpu.reg, sizeof final_state.reg) != 0 ||
            ((final_state.eflags ^ interpreted.cpu.eflags) & FLAG_MASK) != 0 ||
            final_state.eip != interpreted.cpu.eip ||
            std::memcmp(translated.memory.page[DATA >> 12], interpreted.memory.page[DATA >> 12], PAGE) != 0) {
            std::fprintf(stderr, "DBT differential mismatch at case %u (translated eip=%08x interp eip=%08x)\n",
                         n, final_state.eip, interpreted.cpu.eip);
            return 1;
        }
    }
    std::puts("X86-DBT PASS: translated integer block matched interpreter on 1000 randomized states (including memory, LEA and JZ exit)");
    return 0;
}

struct RuntimeMachine {
    Memory memory;
    ThunkTable thunks;
    Cpu cpu{memory, thunks};
    RuntimeMachine() {
        if (!memory.base()) throw std::runtime_error("DBT randomized tests require reserved-base memory");
        memory.map(CODE, PAGE, PROT_R | PROT_W);
        memory.map(DATA, 3 * PAGE, PROT_R | PROT_W);
    }
    void load(const std::vector<uint8_t>& code) {
        memory.protect(CODE, PAGE, PROT_R | PROT_W);
        memory.write_bytes(CODE, code.data(), uint32_t(code.size()));
        memory.protect(CODE, PAGE, PROT_R | PROT_X);
        cpu.eip = CODE; cpu.executed = 0; cpu.eflags = 2;
    }
};
static void runtime_compare(const std::vector<uint8_t>& code, unsigned instructions, std::mt19937& rng,
                            const uint32_t initial[8], uint32_t flags, const uint8_t data[3 * PAGE],
                            uint64_t& translated_cases, uint32_t compared_flags = FLAG_MASK,
                            const uint32_t initial_xmm[8][4] = nullptr,
                            const Fpu* initial_fpu = nullptr, uint32_t fs_base = 0) {
    static RuntimeMachine translated, interpreted;
    translated.load(code); interpreted.load(code);
    translated.cpu.fs_base = interpreted.cpu.fs_base = fs_base;
    translated.memory.write_bytes(DATA, data, 3 * PAGE); interpreted.memory.write_bytes(DATA, data, 3 * PAGE);
    std::memcpy(translated.cpu.reg, initial, sizeof translated.cpu.reg);
    std::memcpy(interpreted.cpu.reg, initial, sizeof interpreted.cpu.reg);
    if (initial_xmm) {
        std::memcpy(translated.cpu.xmm.r, initial_xmm, sizeof translated.cpu.xmm.r);
        std::memcpy(interpreted.cpu.xmm.r, initial_xmm, sizeof interpreted.cpu.xmm.r);
    }
    if (initial_fpu) {
        translated.cpu.fpu = *initial_fpu;
        interpreted.cpu.fpu = *initial_fpu;
    }
    translated.cpu.eflags = interpreted.cpu.eflags = flags;
    dbt::RuntimeState state;
    std::memcpy(state.reg, initial, sizeof state.reg);
    if (initial_xmm) std::memcpy(state.xmm, initial_xmm, sizeof state.xmm);
    if (initial_fpu) state.fpu = *initial_fpu;
    state.eip = CODE; state.eflags = flags; state.memory = translated.memory.base(); state.fs_base = fs_base;
    std::vector<uint8_t> translated_code = dbt::runtime_translate(code, CODE);
    dbt::Executable executable(translated_code);
    uint32_t next = executable(state);
    if (next != state.eip) throw std::runtime_error("runtime DBT returned a different EIP");
    for (unsigned i = 0; i < instructions; ++i) interpreted.cpu.step();
    const bool fpu_mismatch = initial_fpu && (std::memcmp(state.fpu.st, interpreted.cpu.fpu.st, sizeof state.fpu.st) ||
        std::memcmp(state.fpu.empty, interpreted.cpu.fpu.empty, sizeof state.fpu.empty) ||
        state.fpu.top != interpreted.cpu.fpu.top || state.fpu.cw != interpreted.cpu.fpu.cw ||
        state.fpu.sw != interpreted.cpu.fpu.sw);
    if (std::memcmp(state.reg, interpreted.cpu.reg, sizeof state.reg) ||
        (initial_xmm && std::memcmp(state.xmm, interpreted.cpu.xmm.r, sizeof state.xmm)) ||
        fpu_mismatch || ((state.eflags ^ interpreted.cpu.eflags) & compared_flags) || state.eip != interpreted.cpu.eip ||
        std::memcmp(translated.memory.base() + DATA, interpreted.memory.base() + DATA, 3 * PAGE)) {
        std::fprintf(stderr,"mismatch case=%llu code:",static_cast<unsigned long long>(translated_cases));
        for(uint8_t b:code) std::fprintf(stderr," %02x",b);
        std::fprintf(stderr,"\nflags=%08x/%08x eip=%08x/%08x\n",state.eflags,interpreted.cpu.eflags,state.eip,interpreted.cpu.eip);
        for(unsigned i=0;i<8;++i) if(state.reg[i]!=interpreted.cpu.reg[i]) std::fprintf(stderr,"reg%u=%08x/%08x\n",i,state.reg[i],interpreted.cpu.reg[i]);
        (void)rng;
        throw std::runtime_error("randomized runtime DBT state differs from interpreter");
    }
    ++translated_cases;
}
static void direct_jump_differential() {
    std::mt19937 rng(0x4A4D5021u); uint8_t data[3 * PAGE] = {}; uint64_t cases = 0;
    const uint32_t regs[8] = {};
    runtime_compare({0xEB, 0x05, 0xB8, 1, 0, 0, 0, 0xB8, 2, 0, 0, 0}, 1, rng, regs, 2, data, cases);
    runtime_compare({0xB8, 1, 0, 0, 0, 0xEB, 0xF9, 0xB8, 2, 0, 0, 0}, 2, rng, regs, 2, data, cases);
    runtime_compare({0xE9, 0x05, 0, 0, 0, 0xB8, 1, 0, 0, 0, 0xB8, 2, 0, 0, 0}, 1, rng, regs, 2, data, cases);
    runtime_compare({0xB8, 1, 0, 0, 0, 0xE9, 0xF6, 0xff, 0xff, 0xff, 0xB8, 2, 0, 0, 0}, 2, rng, regs, 2, data, cases);

    auto run = [](const std::vector<uint8_t>& code, uint32_t stop, uint32_t expected_eax,
                  const char* failure) {
        RuntimeMachine translated, interpreted;
        translated.load(code); interpreted.load(code);
        translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
        translated.cpu.run(stop); interpreted.cpu.run(stop);
        if (translated.cpu.reg[EAX] != expected_eax ||
            std::memcmp(translated.cpu.reg, interpreted.cpu.reg, sizeof translated.cpu.reg) ||
            translated.cpu.eip != interpreted.cpu.eip || translated.cpu.eflags != interpreted.cpu.eflags ||
            translated.cpu.translated_blocks < 2 || translated.cpu.interpreted_blocks != 0)
            throw std::runtime_error(failure);
    };
    run({0xEB, 0x02, 0x90, 0x90, 0xB8, 0x2a, 0, 0, 0, 0xF4}, CODE + 9, 42,
        "forward jmp target was not translated by the DBT dispatcher");
    {
        RuntimeMachine m; m.load({0xEB, 0x05, 0xB8, 1, 0, 0, 0, 0xB8, 0x2a, 0, 0, 0, 0xF4});
        m.cpu.dbt_enabled = true; m.cpu.run(CODE + 12);
        auto block = m.cpu.dbt_cache.find(CODE);
        if (block == m.cpu.dbt_cache.end() || block->second.guest_length != 2)
            throw std::runtime_error("jmp did not end the collected DBT block");
    }
    run({0xB9, 3, 0, 0, 0, 0x83, 0xE9, 1, 0x75, 0x02, 0xEB, 0x02, 0xEB, 0xF7, 0xF4}, CODE + 14, 0,
        "jcc+jmp loop differed from the interpreter");
    std::printf("X86-DBT PASS: direct rel8/rel32 forward/backward block exits, block-start jmp, late target and jcc+jmp loop matched interpreter (%llu cases)\n",
                static_cast<unsigned long long>(cases));
}

static void randomized_sse_differential() {
    std::mt19937 rng(0x53534532u); uint8_t data[3 * PAGE]; uint64_t cases = 0;
    auto one = [&](const std::vector<uint8_t>& code, bool memory = false) {
        uint32_t regs[8] = {}; uint32_t xmm[8][4];
        for (uint32_t& r : regs) r = rng();
        for (auto& row : xmm) for (uint32_t& r : row) r = rng();
        for (uint8_t& b : data) b = uint8_t(rng());
        if (memory) { regs[EAX] = DATA + 0x200; regs[ECX] = 0; }
        runtime_compare(code, 1, rng, regs, 2u | (rng() & FLAG_MASK), data, cases, FLAG_MASK, xmm);
    };
    for (unsigned n = 0; n != 5000; ++n) {
        unsigned dst = rng() & 7, src = rng() & 7;
        one({0x66, 0x0F, 0x6E, uint8_t(0xC0 | (dst << 3) | src)});
    }
    for (unsigned n = 0; n != 5000; ++n) {
        unsigned dst = rng() & 7, src = rng() & 7;
        one({0x66, 0x0F, 0x70, uint8_t(0xC0 | (dst << 3) | src), uint8_t(rng())});
    }
    for (unsigned n = 0; n != 5000; ++n) {
        unsigned dst = rng() & 7, src = rng() & 7;
        one({0x0F, uint8_t(0x58 + (rng() & 1)), uint8_t(0xC0 | (dst << 3) | src)});
        one({0x0F, uint8_t(0x58 + (rng() & 1)), uint8_t((dst << 3) | 4), 0x20}, true);
    }
    for (unsigned n = 0; n != 5000; ++n) {
        unsigned group = n & 1, dst = rng() & 7;
        one({0x66, 0x0F, 0x72, uint8_t(0xC0 | (group ? 6 : 2) << 3 | dst), uint8_t(rng())});
    }
    for (unsigned n = 0; n != 5000; ++n) {
        unsigned dst = rng() & 7;
        one({0x66, 0x0F, 0x73, uint8_t(0xC0 | (2 << 3) | dst), uint8_t(rng())});
    }
    for (unsigned n = 0; n != 5000; ++n) {
        unsigned dst = rng() & 7, src = rng() & 7;
        one({0x66, 0x0F, 0x6F, uint8_t(0xC0 | (dst << 3) | src)});
        one({0x66, 0x0F, 0x7F, uint8_t(0xC0 | (dst << 3) | src)});
    }
    for (unsigned n = 0; n != 5000; ++n) {
        unsigned dst = rng() & 7, src = rng() & 7;
        one({0x66, 0x0F, 0x6F, uint8_t((dst << 3) | 4), 0x20}, true);
        one({0x66, 0x0F, 0x7F, uint8_t((src << 3) | 4), 0x20}, true);
    }
    for (uint8_t op : {uint8_t(0x62), uint8_t(0x76), uint8_t(0xDB), uint8_t(0xEB), uint8_t(0xF4), uint8_t(0xFA), uint8_t(0xFE)}) {
        for (unsigned n = 0; n != 5000; ++n) {
            unsigned dst = rng() & 7, src = rng() & 7;
            one({0x66, 0x0F, op, uint8_t(0xC0 | (dst << 3) | src)});
        }
    }
    std::printf("X86-DBT PASS: SSE2 DBT differential families matched interpreter (5000 cases per family)\n");
}

static void extended_sse_differential() {
    std::mt19937 rng(0x45585453u); uint8_t data[3 * PAGE]; uint64_t cases = 0;
    auto one = [&](std::vector<uint8_t> code, bool memory) {
        uint32_t regs[8] = {}; uint32_t xmm[8][4];
        for (uint32_t& r : regs) r = rng();
        for (auto& row : xmm) for (uint32_t& r : row) r = rng();
        for (uint8_t& b : data) b = uint8_t(rng());
        if (memory) { regs[EAX] = DATA + 0x200; regs[ECX] = 0; }
        runtime_compare(code, 1, rng, regs, 2u | (rng() & FLAG_MASK), data, cases, FLAG_MASK, xmm);
    };
    for (unsigned n = 0; n != 5000; ++n) {
        unsigned dst = rng() & 7, src = rng() & 7;
        one({0x0f, 0x10, uint8_t(0xc0 | (dst << 3) | src)}, false);
        one({0x0f, 0x10, uint8_t((dst << 3) | 4), 0x20}, true);
        one({0x0f, 0x28, uint8_t(0xc0 | (dst << 3) | src)}, false);
        one({0x0f, 0x28, uint8_t((dst << 3) | 4), 0x20}, true);
    }
    for (unsigned n = 0; n != 5000; ++n) {
        unsigned dst = rng() & 7, src = rng() & 7;
        one({0x0f, 0x11, uint8_t(0xc0 | (dst << 3) | src)}, false);
        one({0x0f, 0x11, uint8_t((dst << 3) | 4), 0x20}, true);
        one({0x0f, 0x29, uint8_t(0xc0 | (dst << 3) | src)}, false);
        one({0x0f, 0x29, uint8_t((dst << 3) | 4), 0x20}, true);
    }
    for (uint8_t prefix : {uint8_t(0xf2), uint8_t(0xf3)}) {
        for (unsigned n = 0; n != 5000; ++n) {
            unsigned dst = rng() & 7, src = rng() & 7;
            one({prefix, 0x0f, 0x10, uint8_t(0xc0 | (dst << 3) | src)}, false);
            one({prefix, 0x0f, 0x10, uint8_t((dst << 3) | 4), 0x20}, true);
            one({prefix, 0x0f, 0x58, uint8_t(0xc0 | (dst << 3) | src)}, false);
            one({prefix, 0x0f, 0x59, uint8_t((dst << 3) | 4), 0x20}, true);
        }
    }
    for (unsigned n = 0; n != 5000; ++n) {
        unsigned xmm_src = rng() & 7, gp_dst = rng() & 7;
        one({0x66, 0x0f, 0x7e, uint8_t(0xc0 | (xmm_src << 3) | gp_dst)}, false);
        one({0x66, 0x0f, 0x7e, uint8_t((xmm_src << 3) | 4), 0x20}, true);
    }
    for (uint8_t prefix : {uint8_t(0), uint8_t(0x66)}) {
        for (unsigned n = 0; n != 5000; ++n) {
            unsigned dst = rng() & 7, src = rng() & 7;
            std::vector<uint8_t> reg = {0x0f, 0xc6, uint8_t(0xc0 | (dst << 3) | src), uint8_t(rng())};
            std::vector<uint8_t> mem = {0x0f, 0xc6, uint8_t((dst << 3) | 4), 0x20, uint8_t(rng())};
            if (prefix) { reg.insert(reg.begin(), prefix); mem.insert(mem.begin(), prefix); }
            one(reg, false);
            one(mem, true);
        }
    }
    std::printf("X86-DBT PASS: extended SSE/x87 opcode families matched interpreter (5000 cases per family)\n");
}

static void partial_block_differential() {
    static RuntimeMachine translated, interpreted;
    std::mt19937 rng(0x50415254u);
    for (unsigned n = 0; n != 5000; ++n) {
        std::vector<uint8_t> code = {0xB8, uint8_t(rng()), uint8_t(rng()), uint8_t(rng()), uint8_t(rng()),
                                     0xF8, 0x83, 0xC0, 0x02, 0xF4};  // clc: still an interpreter boundary
        translated.load(code); interpreted.load(code);
        translated.cpu.clear_dbt_cache(); interpreted.cpu.clear_dbt_cache();
        translated.cpu.translated_blocks = translated.cpu.interpreted_blocks = 0;
        interpreted.cpu.translated_blocks = interpreted.cpu.interpreted_blocks = 0;
        translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
        translated.cpu.run(CODE + uint32_t(code.size() - 1));
        interpreted.cpu.run(CODE + uint32_t(code.size() - 1));
        if (translated.cpu.reg[EAX] != interpreted.cpu.reg[EAX] ||
            translated.cpu.eip != interpreted.cpu.eip || translated.cpu.eflags != interpreted.cpu.eflags ||
            translated.cpu.interpreted_blocks != 1 || translated.cpu.translated_blocks != 2) {
            throw std::runtime_error("partial DBT block did not resume after one interpreted instruction");
        }
    }
    std::printf("X86-DBT PASS: partial blocks resumed after one interpreter instruction (5000 cases)\n");
}

static bool same_fpu(const Fpu& a, const Fpu& b) {
    return !std::memcmp(a.st, b.st, sizeof a.st) && !std::memcmp(a.empty, b.empty, sizeof a.empty) &&
        a.top == b.top && a.cw == b.cw && a.sw == b.sw;
}
static void scalar_load_preserves_live_scratch() {
    std::mt19937 rng(0x5343414cu); uint8_t data[3 * PAGE] = {}; uint64_t cases = 0;
    for (uint8_t prefix : {uint8_t(0xf2), uint8_t(0xf3)}) {
        uint32_t regs[8] = {}, xmm[8][4] = {}; regs[EAX] = 0xa5a5c3c3u;
        std::memset(xmm[6], 0x5a, sizeof xmm[6]);
        std::vector<uint8_t> code = {0x66, 0x0f, 0x6e, 0xf0, prefix, 0x0f, 0x10, 0x0d,
                                     uint8_t(DATA + 0x200), uint8_t((DATA + 0x200) >> 8),
                                     uint8_t((DATA + 0x200) >> 16), uint8_t((DATA + 0x200) >> 24),
                                     0x66, 0x0f, 0x7e, 0xf0};
        runtime_compare(code, 3, rng, regs, 2, data, cases, FLAG_MASK, xmm);
    }
    std::puts("X86-DBT PASS: scalar movsd/movss loads preserve live scratch XMM state");
}
static void chained_state_differential() {
    RuntimeMachine translated, interpreted;
    std::vector<uint8_t> code = {0x66, 0x0f, 0x6e, 0xf0, 0xb8, 1, 0, 0, 0, 0x39, 0xc0, 0x74, 0,
                                 0xd9, 0x05, uint8_t(DATA + 0x100), uint8_t((DATA + 0x100) >> 8),
                                 uint8_t((DATA + 0x100) >> 16), uint8_t((DATA + 0x100) >> 24),
                                 0xbb, 2, 0, 0, 0, 0x39, 0xdb, 0x74, 0,
                                 0xb9, 3, 0, 0, 0, 0x39, 0xc9, 0x74, 0};
    const uint32_t block_b = CODE + 13, stop = CODE + 28, stop2 = stop + 9;
    translated.load(code); interpreted.load(code); translated.memory.w32(DATA + 0x100, 0x40400000u);
    interpreted.memory.w32(DATA + 0x100, 0x40400000u);
    translated.cpu.reg[EAX] = interpreted.cpu.reg[EAX] = 0x13579bdfu;
    translated.cpu.reg[ESP] = interpreted.cpu.reg[ESP] = DATA + 0x1800;
    translated.cpu.xmm.r[6][0] = interpreted.cpu.xmm.r[6][0] = 0xfeedfaceu;
    translated.cpu.fpu = interpreted.cpu.fpu = Fpu{};
    translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
    translated.cpu.eip = stop; translated.cpu.run(stop2);
    translated.cpu.eip = block_b; translated.cpu.run(stop2);
    std::memset(translated.cpu.reg, 0, sizeof translated.cpu.reg);
    translated.cpu.reg[EAX] = 0x13579bdfu; translated.cpu.reg[ESP] = DATA + 0x1800;
    std::memset(translated.cpu.xmm.r, 0, sizeof translated.cpu.xmm.r);
    translated.cpu.xmm.r[6][0] = 0xfeedfaceu; translated.cpu.fpu = Fpu{}; translated.cpu.eflags = 2;
    translated.cpu.eip = interpreted.cpu.eip = CODE;
    translated.cpu.run(stop); interpreted.cpu.run(stop);
    if (std::memcmp(translated.cpu.reg, interpreted.cpu.reg, sizeof translated.cpu.reg) ||
        std::memcmp(translated.cpu.xmm.r, interpreted.cpu.xmm.r, sizeof translated.cpu.xmm.r) ||
        !same_fpu(translated.cpu.fpu, interpreted.cpu.fpu) || translated.cpu.eip != interpreted.cpu.eip)
        throw std::runtime_error("chained DBT state was not synchronized at stop");
    std::puts("X86-DBT PASS: chained stop synchronized GPR, XMM and x87 state");
}
static void chained_fault_preserves_xmm() {
    RuntimeMachine translated, interpreted;
    const uint32_t fault_ea = DATA + 0x200;
    std::vector<uint8_t> code = {0x66, 0x0f, 0x6e, 0xf0, 0x39, 0xc0, 0x74, 0,
                                 0x8b, 0x05, uint8_t(fault_ea), uint8_t(fault_ea >> 8),
                                 uint8_t(fault_ea >> 16), uint8_t(fault_ea >> 24), 0xf4};
    const uint32_t block_b = CODE + 8, stop = block_b + 6;
    translated.load(code); interpreted.load(code);
    translated.cpu.reg[EAX] = interpreted.cpu.reg[EAX] = 0x2468ace0u;
    std::memset(translated.cpu.xmm.r, 0x33, sizeof translated.cpu.xmm.r);
    std::memcpy(interpreted.cpu.xmm.r, translated.cpu.xmm.r, sizeof translated.cpu.xmm.r);
    translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
    translated.cpu.eip = block_b; translated.cpu.run(stop);
    if (::mprotect(translated.memory.base() + DATA, PAGE, PROT_NONE) != 0)
        throw std::runtime_error("could not make the cached fault page inaccessible");
    interpreted.memory.protect(DATA, PAGE, 0);
    translated.cpu.reg[EAX] = 0x2468ace0u; translated.cpu.eflags = 2;
    translated.cpu.eip = interpreted.cpu.eip = CODE;
    bool translated_fault = false, interpreted_fault = false;
    try { translated.cpu.run(stop); } catch (const Fault& f) { translated_fault = f.kind == FaultKind::AccessViolation; }
    try { interpreted.cpu.run(stop); } catch (const Fault& f) { interpreted_fault = f.kind == FaultKind::AccessViolation; }
    if (!translated_fault || !interpreted_fault ||
        std::memcmp(translated.cpu.xmm.r, interpreted.cpu.xmm.r, sizeof translated.cpu.xmm.r))
        throw std::runtime_error("non-XMM host fault lost XMM state from an earlier chained block");
    std::puts("X86-DBT PASS: non-XMM host fault preserved earlier chained XMM state");
}
// XMM written earlier in the faulting block lives only in host registers until the epilogue.
static void mid_block_fault_recovers_xmm() {
    RuntimeMachine translated, interpreted;
    const uint32_t fault_ea = DATA + 0x200;
    std::vector<uint8_t> code = {0x66, 0x0f, 0x6e, 0xc0, 0x66, 0x0f, 0x6e, 0xc9, 0x66, 0x0f, 0x6e, 0xf2,
                                 0x8b, 0x05, uint8_t(fault_ea), uint8_t(fault_ea >> 8),
                                 uint8_t(fault_ea >> 16), uint8_t(fault_ea >> 24), 0xf4};
    const uint32_t stop = CODE + 18;
    auto reset = [](Cpu& cpu) {
        cpu.reg[EAX] = 0x11111111u; cpu.reg[ECX] = 0x22222222u; cpu.reg[EDX] = 0x66666666u;
        std::memset(cpu.xmm.r, 0x33, sizeof cpu.xmm.r); cpu.eflags = 2; cpu.eip = CODE;
    };
    translated.load(code); interpreted.load(code);
    translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
    reset(translated.cpu); translated.cpu.run(stop);
    if (::mprotect(translated.memory.base() + DATA, PAGE, PROT_NONE) != 0)
        throw std::runtime_error("could not make the cached fault page inaccessible");
    interpreted.memory.protect(DATA, PAGE, 0);
    reset(translated.cpu); reset(interpreted.cpu);
    bool translated_fault = false, interpreted_fault = false;
    try { translated.cpu.run(stop); } catch (const Fault& f) { translated_fault = f.kind == FaultKind::AccessViolation && f.eip == CODE + 12 &&
                                                                     std::strstr(f.what(), "translated") != nullptr; }
    try { interpreted.cpu.run(stop); } catch (const Fault& f) { interpreted_fault = f.kind == FaultKind::AccessViolation && f.eip == CODE + 12; }
    if (!translated_fault || !interpreted_fault ||
        std::memcmp(translated.cpu.reg, interpreted.cpu.reg, sizeof translated.cpu.reg) ||
        std::memcmp(translated.cpu.xmm.r, interpreted.cpu.xmm.r, sizeof translated.cpu.xmm.r) ||
        translated.cpu.xmm.r[6][0] != 0x66666666u)
        throw std::runtime_error("mid-block host fault lost XMM writes from the same DBT block");
    std::puts("X86-DBT PASS: mid-block host fault recovered XMM0/1/6 written earlier in the block");
}
// movaps/movdqa and aligned SSE arithmetic must not #GP the host on a misaligned guest address.
static void aligned_sse_memory_alignment() {
    std::mt19937 rng(0x414c4e31u); static uint8_t data[3 * PAGE];
    const std::vector<std::vector<uint8_t>> forms = {
        {0x0f, 0x28, 0x08}, {0x0f, 0x29, 0x08}, {0x66, 0x0f, 0x28, 0x08}, {0x66, 0x0f, 0x29, 0x08},
        {0x66, 0x0f, 0x6f, 0x08}, {0x66, 0x0f, 0x7f, 0x08}, {0x0f, 0x58, 0x08}, {0x66, 0x0f, 0xdb, 0x08}, {0x0f, 0x57, 0x08}};
    unsigned cases = 0;
    for (const auto& form : forms) {
        for (uint32_t offset : {0x200u, 0x204u, 0x209u}) {
            std::vector<uint8_t> code = form; code.push_back(0xf4);
            RuntimeMachine translated, interpreted;
            translated.load(code); interpreted.load(code);
            for (uint8_t& b : data) b = uint8_t(rng());
            translated.memory.write_bytes(DATA, data, 3 * PAGE); interpreted.memory.write_bytes(DATA, data, 3 * PAGE);
            for (auto& row : translated.cpu.xmm.r) for (uint32_t& r : row) r = rng();
            std::memcpy(interpreted.cpu.xmm.r, translated.cpu.xmm.r, sizeof translated.cpu.xmm.r);
            translated.cpu.reg[EAX] = interpreted.cpu.reg[EAX] = DATA + offset;
            translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
            const uint32_t stop = CODE + uint32_t(form.size());
            translated.cpu.run(stop); interpreted.cpu.run(stop);
            const bool misaligned = (offset & 15) != 0;
            if (std::memcmp(translated.cpu.reg, interpreted.cpu.reg, sizeof translated.cpu.reg) ||
                std::memcmp(translated.cpu.xmm.r, interpreted.cpu.xmm.r, sizeof translated.cpu.xmm.r) ||
                std::memcmp(translated.memory.base() + DATA, interpreted.memory.base() + DATA, 3 * PAGE) ||
                translated.cpu.eip != interpreted.cpu.eip || translated.cpu.translated_blocks != 1 ||
                translated.cpu.interpreted_blocks != (misaligned ? 1u : 0u))
                throw std::runtime_error("aligned SSE memory form differed from the interpreter");
            ++cases;
        }
    }
    // A misaligned fixed address is known at translation time: the block hands that instruction back.
    RuntimeMachine m; const uint32_t absolute = DATA + 0x204;
    std::vector<uint8_t> code = {0x0f, 0x28, 0x0d, uint8_t(absolute), uint8_t(absolute >> 8), uint8_t(absolute >> 16), uint8_t(absolute >> 24)};
    dbt::Executable executable(dbt::runtime_translate(code, CODE));
    dbt::RuntimeState state; state.eip = CODE; state.memory = m.memory.base();
    std::memset(state.xmm, 0x44, sizeof state.xmm);
    if (executable(state) != CODE || state.fallback_eip != CODE || state.xmm[1][0] != 0x44444444u)
        throw std::runtime_error("misaligned absolute movaps did not fall back to the interpreter");
    std::printf("X86-DBT PASS: movaps/movapd/movdqa/addps/pand memory forms ran natively when aligned and fell back when misaligned, fixed misaligned movaps too (%u cases)\n", cases);
}

static void randomized_runtime_differential() {
    std::mt19937 rng(0x58424454u); uint64_t address_cases = 0, alu_cases = 0;
    uint8_t data[3 * PAGE];
    for (unsigned n = 0; n != 5000; ++n) {
        uint32_t regs[8]; for (uint32_t& r : regs) r = rng();
        for (uint8_t& b : data) b = uint8_t(rng());
        uint32_t flags = 2u | (rng() & FLAG_MASK);
        std::vector<uint8_t> code; unsigned count = 1;
        unsigned which = n % 6, address_mode = (n / 6) % 8;
        auto emit_mapped_address=[&](uint8_t opcode,uint8_t field,unsigned mode) {
            uint8_t mod=0,rm=0; uint32_t disp=0; bool has_sib=false;
            static const uint8_t bases[]={0,1,2,3,6,7};
            uint8_t base=bases[rng()%6], index=uint8_t(rng()%3);
            uint8_t scale=uint8_t(rng()&3);
            switch(mode) {
            case 0: disp=DATA+(rng()%(3*PAGE-4)); rm=5; break;
            case 1: base=bases[rng()%6]; regs[base]=DATA+0x400; rm=base; break;
            case 2: mod=1; regs[base]=DATA+0x400; disp=uint32_t(rng()%128); rm=base; break;
            case 3: mod=2; regs[base]=DATA+0x400; disp=uint32_t(rng()%512); rm=base; break;
            case 4: mod=1; has_sib=true; base=4; index=uint8_t(rng()%3); regs[base]=DATA+0x400; regs[index]=3; disp=8; break;
            case 5: has_sib=true; base=5; index=uint8_t(rng()%3); regs[index]=3; disp=DATA+0x300; break;
            case 6: mod=2; has_sib=true; base=uint8_t(3+ rng()%5); if(base==4 || base==5) base=6; index=uint8_t(rng()%3); regs[base]=DATA+0x400; regs[index]=3; disp=32; break;
            default: has_sib=true; base=4; index=4; regs[base]=DATA+0x400; break;
            }
            rm=has_sib?4:rm; code={opcode,uint8_t((mod<<6)|(field<<3)|rm)};
            if(has_sib) code.push_back(uint8_t((scale<<6)|(index<<3)|base));
            if(mod==1) code.push_back(uint8_t(disp));
            else if(mod==2 || (mod==0 && (rm==5 || (has_sib && base==5))))
                for(unsigned k=0;k<4;++k) code.push_back(uint8_t(disp>>(8*k)));
        };
        if (which == 0) { // mov r32,r/m32 across mapped base/SIB forms
            unsigned dst=rng()&7; emit_mapped_address(0x8B,uint8_t(dst),address_mode);
        } else if (which == 1) { // mov r/m32,r32 across mapped base/SIB forms
            unsigned src=rng()&7; emit_mapped_address(0x89,uint8_t(src),address_mode);
        } else if (which == 2) { // movzx/movsx register or mapped memory source
            uint8_t op2[] = {0xB6,0xB7,0xBE,0xBF}; uint8_t x = op2[rng() & 3]; unsigned dst=rng()&7;
            if ((n/6)&1) emit_mapped_address(0x0F,uint8_t(dst),address_mode), code.insert(code.begin()+1,x);
            else code={0x0F,x,uint8_t(0xC0 | (dst<<3) | (rng()&7))};
        } else if (which == 3) { // LEA exercises every ModRM/SIB displacement shape
            unsigned dst=rng()&7, mode=rng()%5, base=rng()&7, index=rng()&7, scale=rng()&3;
            int32_t disp=int32_t(rng());
            if (mode==0) { code={0x8D,uint8_t((dst<<3)|5)}; for(unsigned k=0;k<4;++k) code.push_back(uint8_t(uint32_t(disp)>>(8*k))); }
            else if (mode==1) { regs[base]=DATA+0x300; code={0x8D,uint8_t(0x40|(dst<<3)|(base==4?4:base))}; if(base==4) code.push_back(0x24); code.push_back(uint8_t(disp)); }
            else if (mode==2) { regs[base]=DATA+0x300; code={0x8D,uint8_t(0x80|(dst<<3)|(base==4?4:base))}; if(base==4) code.push_back(0x24); for(unsigned k=0;k<4;++k) code.push_back(uint8_t(uint32_t(disp)>>(8*k))); }
            else if (mode==3) { regs[base]=DATA+0x300; regs[index]=3; code={0x8D,uint8_t(0x40|(dst<<3)|4),uint8_t((scale<<6)|(index<<3)|base),uint8_t(disp)}; }
            else { regs[index]=3; code={0x8D,uint8_t((dst<<3)|4),uint8_t((scale<<6)|(index<<3)|5)}; for(unsigned k=0;k<4;++k) code.push_back(uint8_t(uint32_t(disp)>>(8*k))); }
        } else { // LEA also covers register-indirect and base+disp8/disp32
            unsigned dst=rng()&7, base=rng()&7; regs[base]=DATA+0x300; int32_t disp=int32_t(rng());
            bool wide=which==5; code={0x8D,uint8_t((wide?0x80:0x40)|(dst<<3)|(base==4?4:base))}; if(base==4) code.push_back(0x24);
            if(wide) for(unsigned k=0;k<4;++k) code.push_back(uint8_t(uint32_t(disp)>>(8*k))); else code.push_back(uint8_t(disp));
        }
        runtime_compare(code,count,rng,regs,flags,data,address_cases);
    }
    for (unsigned n = 0; n != 5000; ++n) {
        uint32_t regs[8]; for (uint32_t& r : regs) r = rng();
        for (uint8_t& b : data) b = uint8_t(rng());
        uint32_t flags = 2u | (rng() & FLAG_MASK); std::vector<uint8_t> code;
        unsigned kind=n%4, op=rng()%8, dst=rng()&7, src=rng()&7; bool memory=(rng()%4)==0;
        static const uint8_t rmreg[8]={0x01,0x11,0x19,0x21,0x09,0x29,0x31,0x39};
        auto emit_memory_operand=[&](uint8_t opcode,uint8_t field) {
            uint32_t ea=DATA+(rng()%(3*PAGE-4)); code={opcode,uint8_t((field<<3)|5)};
            for(unsigned k=0;k<4;++k) code.push_back(uint8_t(ea>>(8*k)));
        };
        if (kind==0) { // add/adc/sub/sbb/and/or/xor/cmp r/m32,r32
            uint8_t opcode=rmreg[op];
            if(memory) emit_memory_operand(opcode,src);
            else code={opcode,uint8_t(0xC0|(src<<3)|dst)};
        } else if (kind==1) { // immediate arithmetic/logical groups, including cmp
            unsigned group=rng()&7; bool short_imm=rng()&1; uint8_t opcode=uint8_t(short_imm?0x83:0x81);
            if(memory) emit_memory_operand(opcode,uint8_t(group));
            else code={opcode,uint8_t(0xC0|(group<<3)|dst)};
            if(short_imm) code.push_back(uint8_t(rng()));
            else { uint32_t imm=rng(); for(unsigned k=0;k<4;++k) code.push_back(uint8_t(imm>>(8*k))); }
        } else if (kind==2) { // test r/m32,r32 and test r/m32,imm32
            if(rng()&1) {
                if(memory) emit_memory_operand(0x85,uint8_t(src));
                else code={0x85,uint8_t(0xC0|(src<<3)|dst)};
            } else {
                uint8_t opcode=0xF7;
                if(memory) emit_memory_operand(opcode,0);
                else code={opcode,uint8_t(0xC0|dst)};
                uint32_t imm=rng(); for(unsigned k=0;k<4;++k) code.push_back(uint8_t(imm>>(8*k)));
            }
        } else { // not/neg/inc/dec r/m32
            bool arithmetic=(rng()&1)!=0; unsigned group=arithmetic?(rng()&1):2+(rng()&1);
            uint8_t opcode=arithmetic?0xFF:0xF7;
            if(memory) emit_memory_operand(opcode,uint8_t(group));
            else code={opcode,uint8_t(0xC0|(group<<3)|dst)};
        }
        runtime_compare(code,1,rng,regs,flags,data,alu_cases);
    }
    uint64_t shift_cases = 0;
    for (unsigned n = 0; n != 5000; ++n) {
        uint32_t regs[8]; for (uint32_t& r : regs) r = rng();
        for (uint8_t& b : data) b = uint8_t(rng());
        uint32_t flags = 2u | (rng() & FLAG_MASK); std::vector<uint8_t> code;
        unsigned group = n % 8, target = rng() & 7, form = n % 3;
        if (group == 6) group = 0;  // /6 is the SAL alias, kept with the interpreter (see new_family_fallback_contract)
        unsigned count = form == 0 ? 1 : unsigned(rng() & 0xff);
        if (form == 0) code = {0xD1, uint8_t(0xC0 | (group << 3) | target)};
        else if (form == 1) code = {0xC1, uint8_t(0xC0 | (group << 3) | target), uint8_t(count)};
        else { code = {0xD3, uint8_t(0xC0 | (group << 3) | target)}; regs[ECX] = count; }
        unsigned effective = (form == 2 ? regs[ECX] : count) & 31;
        uint32_t compared = FLAG_MASK;
        if (effective) {
            if (group <= 3) { if (effective != 1) compared &= ~uint32_t(OF); }
            else {
                compared = DF | CF | PF | ZF | SF;
                if (effective == 1) compared |= OF;
            }
        }
        runtime_compare(code,1,rng,regs,flags,data,shift_cases,compared);
    }
    uint64_t stack_cases = 0;
    for (unsigned n = 0; n != 5000; ++n) {
        uint32_t regs[8]; for (uint32_t& r : regs) r = rng();
        for (uint8_t& b : data) b = uint8_t(rng());
        regs[ESP] = DATA + 0x1800; regs[EBP] = DATA + 0x1c00;
        std::vector<uint8_t> code; unsigned kind = n % 9;
        switch (kind) {
        case 0: code = {uint8_t(0x50 | (rng() & 7))}; break;
        case 1: code = {uint8_t(0x58 | (rng() & 7))}; break;
        case 2: code = {0x68, uint8_t(rng()), uint8_t(rng()), uint8_t(rng()), uint8_t(rng())}; break;
        case 3: code = {0x6A, uint8_t(rng())}; break;
        case 4: { uint32_t ea = DATA + 0x200 + (rng() & 0x3fc); code = {0xFF, 0x35, uint8_t(ea), uint8_t(ea >> 8), uint8_t(ea >> 16), uint8_t(ea >> 24)}; break; }
        case 5: { uint32_t ea = DATA + 0x200 + (rng() & 0x3fc); code = {0x8F, 0x05, uint8_t(ea), uint8_t(ea >> 8), uint8_t(ea >> 16), uint8_t(ea >> 24)}; break; }
        case 6: code = {0xE8, 0x05, 0x00, 0x00, 0x00}; break;
        case 7: code = (rng() & 1) ? std::vector<uint8_t>{0xC3} : std::vector<uint8_t>{0xC2, 0x08, 0x00}; break;
        default: code = {0xC9}; break;
        }
        if (kind == 1 || kind == 5 || kind == 7) {
            uint32_t target = CODE + 0x400 + (rng() & 0x3fc); uint32_t at = regs[ESP];
            data[at - DATA] = uint8_t(target); data[at - DATA + 1] = uint8_t(target >> 8);
            data[at - DATA + 2] = uint8_t(target >> 16); data[at - DATA + 3] = uint8_t(target >> 24);
        } else if (kind == 8) {
            uint32_t target = CODE + 0x400 + (rng() & 0x3fc); uint32_t at = regs[EBP];
            data[at - DATA] = uint8_t(target); data[at - DATA + 1] = uint8_t(target >> 8);
            data[at - DATA + 2] = uint8_t(target >> 16); data[at - DATA + 3] = uint8_t(target >> 24);
        }
        runtime_compare(code, 1, rng, regs, 2u | (rng() & FLAG_MASK), data, stack_cases);
    }
    std::printf("X86-DBT PASS: randomized runtime differential blocks address=%llu alu=%llu shifts=%llu stack=%llu (5000 each)\n",
                (unsigned long long)address_cases, (unsigned long long)alu_cases,
                (unsigned long long)shift_cases, (unsigned long long)stack_cases);
}

static void x87_differential() {
    std::mt19937 rng(0x58383744u);
    uint8_t data[3 * PAGE];
    uint64_t cases = 0;
    auto append_address = [](std::vector<uint8_t>& code, uint32_t address) {
        for (unsigned i = 0; i != 4; ++i) code.push_back(uint8_t(address >> (i * 8)));
    };
    auto set32 = [](uint8_t* p, uint32_t value) {
        for (unsigned i = 0; i != 4; ++i) p[i] = uint8_t(value >> (i * 8));
    };
    auto set64 = [](uint8_t* p, uint64_t value) {
        for (unsigned i = 0; i != 8; ++i) p[i] = uint8_t(value >> (i * 8));
    };
    for (unsigned n = 0; n != 50000; ++n) {
        uint32_t regs[8] = {};
        for (uint32_t& r : regs) r = rng();
        for (uint8_t& b : data) b = uint8_t(rng());
        Fpu fpu;
        fpu.cw = uint16_t(0x037f | ((rng() & 3u) << 10));
        fpu.sw = uint16_t(rng() & 0x4700u);
        for (unsigned i = 0; i != 3; ++i) {
            int value = int(rng() % 199) - 99;
            if (!value) value = 1;
            fpu.push(Wide(value));
        }
        std::vector<uint8_t> code;
        const uint32_t address = DATA + 0x100;
        const unsigned family = n % 10;
        if (family == 0) {
            int value = int(rng() % 199) - 99; if (!value) value = 1;
            float input = float(value); uint32_t bits; std::memcpy(&bits, &input, 4); set32(data + 0x100, bits);
            unsigned group = n % 8;
            code = {0xD8, uint8_t((group << 3) | 5)}; append_address(code, address);
        } else if (family == 1) {
            int value = int(rng() % 199) - 99; if (!value) value = 1;
            double input = double(value) + 0.25; uint64_t bits; std::memcpy(&bits, &input, 8); set64(data + 0x100, bits);
            unsigned group = n % 8;
            code = {0xDC, uint8_t((group << 3) | 5)}; append_address(code, address);
        } else if (family == 2) {
            unsigned group = n % 8;
            code = {0xD8, uint8_t(0xC0 | (group << 3) | 1)};
        } else if (family == 3) {
            code = {0xD9, uint8_t(0xC0 | ((n & 1) ? 8 : 0) | 1)};
        } else if (family == 4) {
            unsigned group = 1 + (n % 5);
            code = {0xDD, uint8_t(0xC0 | (group << 3) | 1)};
        } else if (family == 5) {
            int value = int(rng() % 200000) - 100000; if (!value) value = 7;
            set32(data + 0x100, uint32_t(value));
            uint8_t op = (n & 1) ? 0xDF : 0xDB;
            unsigned group = (n & 2) ? 3 : 0;
            code = {op, uint8_t((group << 3) | 5)}; append_address(code, address);
        } else if (family == 6) {
            int value = int(rng() % 199) - 99; if (!value) value = 1;
            float input = float(value); uint32_t bits; std::memcpy(&bits, &input, 4); set32(data + 0x100, bits);
            unsigned group = n % 4 == 0 ? 0 : (n % 4 == 1 ? 2 : 3);
            code = {0xD9, uint8_t((group << 3) | 5)}; append_address(code, address);
        } else if (family == 7) {
            int value = int(rng() % 199) - 99; if (!value) value = 1;
            double input = double(value) + 0.5; uint64_t bits; std::memcpy(&bits, &input, 8); set64(data + 0x100, bits);
            unsigned group = n % 4 == 0 ? 0 : (n % 4 == 1 ? 2 : (n % 4 == 2 ? 3 : 7));
            code = {0xDD, uint8_t((group << 3) | 5)}; append_address(code, address);
        } else if (family == 8) {
            uint8_t op = (n & 1) ? 0xDF : 0xDB;
            unsigned group = (n & 2) ? 6 : 5;
            code = {op, uint8_t(0xC0 | (group << 3) | 1)};
        } else {
            code = {0xD9, (n & 1) ? uint8_t(0xEE) : uint8_t(0xE8)};
        }
        runtime_compare(code, 1, rng, regs, 2u | (rng() & FLAG_MASK), data, cases, FLAG_MASK, nullptr, &fpu);
    }
    std::printf("X86-DBT PASS: x87 differential matched interpreter on 5000 cases per family (%llu total)\n",
                (unsigned long long)cases);
}

static uint32_t native_integer() {
    uint32_t x = 0x12345678u;
    for (uint32_t i = 0; i < 200000; ++i) x = (x ^ (i + 0x9e3779b9u)) * 33u + (x >> 7);
    return x;
}
static int benchmark() {
    auto code = integer_kernel();
    auto translated_bytes = translate(code, CODE, DATA);
    Executable executable(translated_bytes);
    constexpr unsigned iterations = 200000;
    std::array<double, 5> interpreted_ms{}, dbt_ms{};
    uint32_t expected = native_integer();
    for (unsigned sample = 0; sample != interpreted_ms.size(); ++sample) {
        Machine interpreted(code), translated(code);
        interpreted.cpu.reg[EAX] = translated.cpu.reg[EAX] = 0x12345678u;
        State state; state.reg[EAX] = 0x12345678u; state.memory = translated.memory.page[DATA >> 12];
        auto start = std::chrono::steady_clock::now();
        for (uint32_t i = 0; i < iterations; ++i) {
            interpreted.cpu.reg[ECX] = i; interpreted.cpu.eip = CODE;
            interpreted.run_steps(7);
        }
        auto mid = std::chrono::steady_clock::now();
        for (uint32_t i = 0; i < iterations; ++i) {
            state.reg[ECX] = i; state.eip = CODE; executable(state);
        }
        auto end = std::chrono::steady_clock::now();
        interpreted_ms[sample] = std::chrono::duration<double, std::milli>(mid - start).count();
        dbt_ms[sample] = std::chrono::duration<double, std::milli>(end - mid).count();
        if (interpreted.cpu.reg[EAX] != expected || state.reg[EAX] != expected)
            throw std::runtime_error("integer kernel result disagrees with native reference");
    }
    std::sort(interpreted_ms.begin(), interpreted_ms.end()); std::sort(dbt_ms.begin(), dbt_ms.end());
    const double speedup = interpreted_ms[2] / dbt_ms[2];
    std::printf("X86-DBT BENCH integer: iterations=%u interpreter_ms=%.3f dbt_ms=%.3f speedup=%.2fx native_result=%08x\n",
                iterations, interpreted_ms[2], dbt_ms[2], speedup, expected);
    return 0;
}
}

// inc bl must hit guest BL (host RSI low byte, which needs a REX prefix), not DH.
static void byte_register_unary_differential() {
    RuntimeMachine translated, interpreted;
    const std::vector<uint8_t> code = {0xBB, 0x11, 0, 0, 0, 0xFE, 0xC3, 0xF4};
    translated.load(code); interpreted.load(code);
    translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
    translated.cpu.run(CODE + 7); interpreted.cpu.run(CODE + 7);
    if (translated.cpu.reg[EBX] != 0x12 || std::memcmp(translated.cpu.reg, interpreted.cpu.reg, sizeof translated.cpu.reg) ||
        translated.cpu.interpreted_blocks != 0)
        throw std::runtime_error("inc bl differed from the interpreter");
    std::printf("X86-DBT PASS: byte-register inc bl matched the interpreter\n");
}

// A faulting cvtss2si must not leave the guest MXCSR on the host.
static void faulted_sse_convert_restores_host_mxcsr() {
    RuntimeMachine m;
    m.load({0xF3, 0x0F, 0x2D, 0x05, 0x00, 0x00, 0x00, 0x70, 0xF4});
    m.cpu.mxcsr = 0x3f80 | 0x2000;  // guest rounds toward +infinity
    const uint32_t host = _mm_getcsr();
    bool faulted = false;
    try { m.cpu.run(CODE + 8); } catch (const Fault&) { faulted = true; }
    if (!faulted || _mm_getcsr() != host) throw std::runtime_error("faulting cvtss2si leaked guest MXCSR to the host");
    std::printf("X86-DBT PASS: faulting cvtss2si restored the host MXCSR\n");
}

// SEH access-violation records need the read/write bit: a guest store fault is a write.
static void fault_reports_write_access() {
    RuntimeMachine m;
    bool store_is_write = false, load_is_read = false;
    try { m.memory.w32(0x70000000, 1); } catch (const Fault& f) { store_is_write = f.write; }
    try { m.memory.r32(0x70000000); } catch (const Fault& f) { load_is_read = !f.write; }
    if (!store_is_write || !load_is_read) throw std::runtime_error("unmapped store fault was not reported as a write");
    std::printf("X86-DBT PASS: unmapped store fault reports write access, load reports read\n");
}

// Rewrites guest code the way a loader or self-modifying guest does: only page
// generations move, nothing calls invalidate_dbt_range.
static void patch_code(RuntimeMachine& m, uint32_t addr, const std::vector<uint8_t>& bytes) {
    const uint32_t page = addr & ~(PAGE - 1);
    m.memory.protect(page, PAGE, PROT_R | PROT_W);
    m.memory.write_bytes(addr, bytes.data(), uint32_t(bytes.size()));
    m.memory.protect(page, PAGE, PROT_R | PROT_X);
}
static void run_from(RuntimeMachine& m, uint32_t eip, uint32_t stop) {
    m.cpu.eip = eip; m.cpu.eflags = 2; m.cpu.run(stop);
}

// clc is interpreter-only; overwriting it must retire the cached fallback.
static void unsupported_entry_retires_on_code_overwrite() {
    RuntimeMachine m;
    m.cpu.dbt_enabled = true;
    m.load({0xF8, 0xB8, 5, 0, 0, 0, 0xF4});
    run_from(m, CODE, CODE + 6);
    if (m.cpu.reg[EAX] != 5 || !m.cpu.dbt_unsupported.count(CODE)) throw std::runtime_error("clc was not cached as unsupported");
    patch_code(m, CODE, {0xB8, 7, 0, 0, 0, 0xF4});
    const uint64_t before = m.cpu.translated_blocks;
    run_from(m, CODE, CODE + 5);
    if (m.cpu.reg[EAX] != 7 || m.cpu.translated_blocks != before + 1 || m.cpu.dbt_unsupported.count(CODE))
        throw std::runtime_error("overwritten unsupported instruction stayed on the interpreter");
    std::printf("X86-DBT PASS: overwriting an unsupported instruction retranslates it\n");
}

// A 66-prefixed instruction whose opcode is on the next page depends on that page.
static void unsupported_entry_tracks_straddled_page() {
    RuntimeMachine m;
    m.memory.map(CODE + PAGE, PAGE, PROT_R | PROT_W);
    m.cpu.dbt_enabled = true;
    const uint32_t at = CODE + PAGE - 1;
    patch_code(m, at, {0x66}); patch_code(m, CODE + PAGE, {0x98, 0xF4});  // 66 98 is CBW, which the DBT leaves to the interpreter
    run_from(m, at, CODE + PAGE + 1);
    if (!m.cpu.dbt_unsupported.count(at)) throw std::runtime_error("straddling 66 98 was not cached as unsupported");
    m.cpu.invalidate_dbt_range(CODE + PAGE, 1);
    if (m.cpu.dbt_unsupported.count(at)) throw std::runtime_error("invalidating the second page kept the entry");
    run_from(m, at, CODE + PAGE + 1);
    if (!m.cpu.dbt_unsupported.count(at)) throw std::runtime_error("straddling 66 98 was not re-cached");
    patch_code(m, CODE + PAGE, {0x0F, 0x6E, 0xC0, 0xF4});
    const uint64_t before = m.cpu.translated_blocks;
    m.cpu.reg[EAX] = 0x1234;
    run_from(m, at, CODE + PAGE + 3);
    if (m.cpu.translated_blocks != before + 1 || m.cpu.xmm.r[0][0] != 0x1234 || m.cpu.dbt_unsupported.count(at))
        throw std::runtime_error("changing the second page did not retranslate the straddling instruction");
    std::printf("X86-DBT PASS: unsupported entry follows a straddled second page\n");
}

// A stable unsupported opcode must keep hitting the cache instead of retrying translation.
static void unsupported_loop_keeps_cache_hit() {
    RuntimeMachine m;
    m.cpu.dbt_enabled = true;
    m.load({0xF8, 0xFF, 0xC9, 0x75, 0xFB, 0xF4});  // loop: clc; dec ecx; jnz loop
    m.cpu.reg[ECX] = 10;
    run_from(m, CODE, CODE + 5);
    if (m.cpu.dbt_unsupported.size() != 1 || !m.cpu.dbt_unsupported.count(CODE)) throw std::runtime_error("clc loop was not cached as unsupported");
    m.cpu.dbt_unsupported[CODE].key = "cached";
    m.cpu.reg[ECX] = 10;
    run_from(m, CODE, CODE + 5);
    if (m.cpu.dbt_fallbacks["cached"] != 10 || m.cpu.dbt_unsupported[CODE].key != "cached")
        throw std::runtime_error("unchanged unsupported entry was retranslated");
    std::printf("X86-DBT PASS: unsupported loop keeps hitting the fallback cache\n");
}

// The interpreter's store makes a copy-on-write page writable and bumps its generation,
// so an absolute store the DBT first refused must translate afterwards.
static void transient_store_refusal_is_retried() {
    RuntimeMachine m;
    m.cpu.dbt_enabled = true;
    const uint32_t target = DATA + 0x40;
    m.memory.protect(DATA, PAGE, PROT_R | PROT_COW);
    m.load({0x89, 0x05, uint8_t(target), uint8_t(target >> 8), uint8_t(target >> 16), uint8_t(target >> 24), 0xF4});
    m.cpu.reg[EAX] = 0x1234;
    run_from(m, CODE, CODE + 6);
    if (m.cpu.translated_blocks != 0 || !m.cpu.dbt_unsupported.count(CODE) || m.memory.r32(target) != 0x1234)
        throw std::runtime_error("copy-on-write store was not interpreted and cached");
    m.cpu.reg[EAX] = 0x5678;
    run_from(m, CODE, CODE + 6);
    if (m.cpu.translated_blocks != 1 || m.cpu.dbt_unsupported.count(CODE) || m.memory.r32(target) != 0x5678)
        throw std::runtime_error("store stayed blacklisted after the page became writable");
    std::printf("X86-DBT PASS: transient absolute-store refusal is retried after the page changes\n");
}

// Edge values for carry, overflow, sign and zero, mixed with full-width noise.
static uint32_t edge_value(std::mt19937& rng) {
    static const uint32_t edges[] = {0u, 1u, 0x7fu, 0x80u, 0xffu, 0x7fffffffu, 0x80000000u, 0xffffffffu};
    return (rng() & 1) ? edges[rng() % 8] : uint32_t(rng());
}
// ModRM, SIB and displacement bytes for a memory operand. The address stays inside DATA, and the
// base and index registers it uses are written into regs so runtime_compare sees the same operand.
static std::vector<uint8_t> address_bytes(std::mt19937& rng, uint8_t field, uint32_t regs[8]) {
    static const uint8_t bases[] = {0, 1, 2, 3, 5, 6, 7};  // no ESP: rm 4 always means a SIB byte follows
    std::vector<uint8_t> out;
    auto disp32 = [&](uint32_t d) { for (unsigned k = 0; k != 4; ++k) out.push_back(uint8_t(d >> (8 * k))); };
    const uint8_t base = bases[rng() % 7];
    switch (rng() % 4) {
    case 0: out.push_back(uint8_t((field << 3) | 5)); disp32(DATA + rng() % (3 * PAGE - 16)); break;  // [disp32]
    case 1: regs[base] = DATA + 0x400; out.push_back(uint8_t(0x80 | (field << 3) | base)); disp32(rng() % 0x400); break;  // [base+disp32]
    case 2: regs[base] = DATA + 0x400; out.push_back(uint8_t(0x40 | (field << 3) | base)); out.push_back(uint8_t(rng() % 0x80)); break;  // [base+disp8]
    default: {  // [base+index*scale+disp32]
        uint8_t index = base;
        while (index == base) index = bases[rng() % 7];
        regs[base] = DATA + 0x400; regs[index] = 0;
        out.push_back(uint8_t(0x84 | (field << 3))); out.push_back(uint8_t(((rng() & 3) << 6) | (index << 3) | base));
        disp32(rng() % 0x400);
        break;
    }
    }
    return out;
}
// Opcodes emitted for the hot Sweep #3 fallbacks: NOP, MOV r/m32 imm32, ALU eAX imm32, MOV moffs32,
// Jcc rel8, low-byte MOV, and 0x83 with SIB+disp32 memory operands.
static void randomized_hot_opcode_differential() {
    std::mt19937 rng(0x484f5443u); uint8_t data[3 * PAGE];
    uint64_t nop_cases = 0, mov_imm_cases = 0, eax_cases = 0, moffs_cases = 0, jcc_cases = 0, byte_cases = 0, group83_cases = 0;
    auto fresh = [&](uint32_t regs[8]) {
        for (unsigned i = 0; i != 8; ++i) regs[i] = (rng() & 1) ? edge_value(rng) : uint32_t(rng());
        for (uint8_t& b : data) b = uint8_t(rng());
    };
    auto push_imm32 = [](std::vector<uint8_t>& code, uint32_t imm) { for (unsigned k = 0; k != 4; ++k) code.push_back(uint8_t(imm >> (8 * k))); };
    for (unsigned n = 0; n != 5000; ++n) {  // 0x90, one to three in a row
        uint32_t regs[8]; fresh(regs);
        const unsigned count = 1 + n % 3;
        std::vector<uint8_t> code(count, uint8_t(0x90));
        runtime_compare(code, count, rng, regs, 2u | (rng() & FLAG_MASK), data, nop_cases);
    }
    for (unsigned n = 0; n != 5000; ++n) {  // MOV r/m32, imm32 (C7 /0), register and memory forms
        uint32_t regs[8]; fresh(regs);
        std::vector<uint8_t> code = {0xC7};
        if (n & 1) code.push_back(uint8_t(0xC0 | (rng() & 7)));
        else { auto address = address_bytes(rng, 0, regs); code.insert(code.end(), address.begin(), address.end()); }
        push_imm32(code, edge_value(rng));
        runtime_compare(code, 1, rng, regs, 2u | (rng() & FLAG_MASK), data, mov_imm_cases);
    }
    for (unsigned n = 0; n != 5000; ++n) {  // ADD/OR/ADC/SBB/AND/SUB/XOR/CMP eAX, imm32
        uint32_t regs[8]; fresh(regs); regs[EAX] = edge_value(rng);
        std::vector<uint8_t> code = {uint8_t((n % 8) * 8 + 5)};
        push_imm32(code, edge_value(rng));
        runtime_compare(code, 1, rng, regs, 2u | (rng() & FLAG_MASK), data, eax_cases);
    }
    for (unsigned n = 0; n != 5000; ++n) {  // MOV eAX, moffs32 and MOV moffs32, eAX
        uint32_t regs[8]; fresh(regs);
        std::vector<uint8_t> code = {uint8_t(n & 1 ? 0xA3 : 0xA1)};
        push_imm32(code, DATA + rng() % (3 * PAGE - 4));
        runtime_compare(code, 1, rng, regs, 2u | (rng() & FLAG_MASK), data, moffs_cases);
    }
    for (unsigned n = 0; n != 5000; ++n) {  // Jcc rel8, every condition, taken and not taken
        uint32_t regs[8]; fresh(regs);
        std::vector<uint8_t> code = {uint8_t(0x70 | (n & 15)), uint8_t(rng())};
        runtime_compare(code, 1, rng, regs, 2u | (rng() & FLAG_MASK), data, jcc_cases);
    }
    for (unsigned n = 0; n != 5000; ++n) {  // MOV r/m8, r8 and MOV r8, r/m8 on AL..BL
        uint32_t regs[8]; fresh(regs);
        const uint8_t reg = uint8_t(rng() & 3);
        std::vector<uint8_t> code = {uint8_t(n & 1 ? 0x8A : 0x88)};
        if (n & 2) code.push_back(uint8_t(0xC0 | (reg << 3) | (rng() & 3)));
        else { auto address = address_bytes(rng, reg, regs); code.insert(code.end(), address.begin(), address.end()); }
        runtime_compare(code, 1, rng, regs, 2u | (rng() & FLAG_MASK), data, byte_cases);
    }
    for (unsigned n = 0; n != 5000; ++n) {  // 0x83 group forms with SIB+disp32 memory operands and imm8
        uint32_t regs[8]; fresh(regs);
        std::vector<uint8_t> code = {0x83};
        auto address = address_bytes(rng, uint8_t(n & 7), regs);
        code.insert(code.end(), address.begin(), address.end());
        code.push_back(uint8_t(rng()));
        runtime_compare(code, 1, rng, regs, 2u | (rng() & FLAG_MASK), data, group83_cases);
    }
    std::printf("X86-DBT PASS: 0x90, mov r/m32 imm32, eAX imm32 ALU, moffs32, jcc rel8, low-byte mov and 0x83 SIB+disp32 matched interpreter (nop=%llu mov=%llu eax=%llu moffs=%llu jcc=%llu byte=%llu group83=%llu)\n",
                (unsigned long long)nop_cases, (unsigned long long)mov_imm_cases, (unsigned long long)eax_cases,
                (unsigned long long)moffs_cases, (unsigned long long)jcc_cases, (unsigned long long)byte_cases,
                (unsigned long long)group83_cases);
}
// 0x83 /7 with SIB+disp32+imm8 is 8 bytes: it must translate at block start rather than fall back as truncated.
static void long_form_block_is_translated() {
    RuntimeMachine translated, interpreted;
    const std::vector<uint8_t> code = {0x83, 0xBC, 0x23, 0x00, 0x04, 0x00, 0x00, 0x05, 0xF4};  // cmp dword [ebx+0x400], 5; hlt
    translated.load(code); interpreted.load(code);
    translated.cpu.reg[EBX] = interpreted.cpu.reg[EBX] = DATA;
    translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
    translated.cpu.run(CODE + 8); interpreted.cpu.run(CODE + 8);
    if (translated.cpu.translated_blocks != 1 || translated.cpu.interpreted_blocks != 0 || !translated.cpu.dbt_fallbacks.empty() ||
        std::memcmp(translated.cpu.reg, interpreted.cpu.reg, sizeof translated.cpu.reg) ||
        translated.cpu.eflags != interpreted.cpu.eflags || translated.cpu.eip != interpreted.cpu.eip)
        throw std::runtime_error("cmp with SIB+disp32+imm8 fell back instead of translating");
    std::printf("X86-DBT PASS: 8-byte cmp with SIB+disp32+imm8 translated at block start\n");
}
// A block that starts at a conditional branch is translated, and AH..BH byte moves are translated too.
static void standalone_jcc_and_high_byte_fallback() {
    RuntimeMachine translated, interpreted;
    const std::vector<uint8_t> jcc = {0x31, 0xC0, 0xEB, 0x00, 0x74, 0x02, 0x90, 0x90, 0xBB, 0x07, 0, 0, 0, 0xF4};
    translated.load(jcc); interpreted.load(jcc);
    translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
    translated.cpu.run(CODE + 13); interpreted.cpu.run(CODE + 13);
    if (translated.cpu.reg[EBX] != 7 || std::memcmp(translated.cpu.reg, interpreted.cpu.reg, sizeof translated.cpu.reg) ||
        translated.cpu.eflags != interpreted.cpu.eflags || translated.cpu.eip != interpreted.cpu.eip ||
        translated.cpu.dbt_cache.find(CODE + 4) == translated.cpu.dbt_cache.end())
        throw std::runtime_error("standalone jz block was not translated");
    RuntimeMachine high_translated, high_interpreted;
    const std::vector<uint8_t> high = {0xBB, 0x11, 0x22, 0x33, 0x44, 0xB8, 0x55, 0x66, 0x77, 0x88,
                                       0x88, 0xDC, 0x8A, 0xC4, 0xF4};  // mov ah,bl; mov al,ah
    high_translated.load(high); high_interpreted.load(high);
    high_translated.cpu.dbt_enabled = true; high_interpreted.cpu.dbt_enabled = false;
    high_translated.cpu.run(CODE + 14); high_interpreted.cpu.run(CODE + 14);
    if (high_translated.cpu.reg[EAX] != 0x88771111u || std::memcmp(high_translated.cpu.reg, high_interpreted.cpu.reg, sizeof high_translated.cpu.reg) ||
        high_translated.cpu.eflags != high_interpreted.cpu.eflags || high_translated.cpu.eip != high_interpreted.cpu.eip ||
        !high_translated.cpu.dbt_fallbacks.empty() || high_translated.cpu.interpreted_blocks != 0)
        throw std::runtime_error("AH..BH byte moves differed from the interpreter or fell back");
    std::printf("X86-DBT PASS: standalone jz block translated and AH..BH byte moves were translated and matched the interpreter\n");
}

// A translated store through a register or absolute address into a read-only page must fault like the interpreter.
static void readonly_store_faults_like_interpreter() {
    const std::vector<std::vector<uint8_t>> stores = {
        {0xC7, 0x03, 0x05, 0, 0, 0, 0xF4},                          // mov [ebx], 5
        {0x88, 0x03, 0xF4},                                         // mov [ebx], al
        {0xA3, 0x00, 0x10, 0x02, 0x00, 0xF4},                       // mov [0x21000], eax
        {0xC7, 0x05, 0x00, 0x10, 0x02, 0x00, 0x05, 0, 0, 0, 0xF4},  // mov [0x21000], 5
        {0x88, 0x05, 0x00, 0x10, 0x02, 0x00, 0xF4},                 // mov [0x21000], al
        {0xC6, 0x03, 0x05, 0xF4},                                   // mov byte [ebx], 5
        {0xC6, 0x05, 0x00, 0x10, 0x02, 0x00, 0x05, 0xF4},           // mov byte [0x21000], 5
    };
    for (const auto& code : stores) {
        RuntimeMachine translated, interpreted;
        translated.load(code); interpreted.load(code);
        translated.memory.protect(DATA + PAGE, PAGE, PROT_R); interpreted.memory.protect(DATA + PAGE, PAGE, PROT_R);
        translated.cpu.reg[EBX] = interpreted.cpu.reg[EBX] = DATA + PAGE;
        translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
        const uint32_t stop = CODE + uint32_t(code.size() - 1);
        bool translated_faulted = false, interpreted_faulted = false;
        uint32_t translated_addr = 0, interpreted_addr = 0; bool translated_write = false, interpreted_write = false;
        try { translated.cpu.run(stop); } catch (const Fault& f) { translated_faulted = true; translated_addr = f.addr; translated_write = f.write; }
        try { interpreted.cpu.run(stop); } catch (const Fault& f) { interpreted_faulted = true; interpreted_addr = f.addr; interpreted_write = f.write; }
        if (!translated_faulted || !interpreted_faulted || translated_addr != interpreted_addr ||
            translated_write != interpreted_write || !translated_write || translated_addr != DATA + PAGE)
            throw std::runtime_error("translated store to a read-only page did not fault like the interpreter");
    }
    // Verify moffs32 (0xA1/0xA3) at a high address (>= 0x80000000) does not sign-extend.
    RuntimeMachine high_t, high_i;
    const std::vector<uint8_t> high_code = {
        0xB8, 0x78, 0x56, 0x34, 0x12,
        0xA3, 0x00, 0x00, 0x00, 0x80,
        0x31, 0xC0,
        0xA1, 0x00, 0x00, 0x00, 0x80,
        0xF4,
    };
    high_t.load(high_code); high_i.load(high_code);
    high_t.memory.map(0x80000000u, PAGE, PROT_R | PROT_W); high_i.memory.map(0x80000000u, PAGE, PROT_R | PROT_W);
    high_t.cpu.dbt_enabled = true; high_i.cpu.dbt_enabled = false;
    high_t.cpu.run(CODE + uint32_t(high_code.size() - 1)); high_i.cpu.run(CODE + uint32_t(high_code.size() - 1));
    if (high_t.cpu.reg[EAX] != 0x12345678u || high_i.cpu.reg[EAX] != 0x12345678u ||
        high_t.memory.r32(0x80000000u) != 0x12345678u || high_t.cpu.eflags != high_i.cpu.eflags)
        throw std::runtime_error("high-address moffs32 load/store differed from interpreter");
    std::printf("X86-DBT PASS: translated stores to read-only memory and high-address moffs32 matched the interpreter\n");
}

// Jcc condition table, used only to steer cases toward taken and not taken.
static bool jcc_taken(unsigned cc, uint32_t f) {
    const bool cf = (f & CF) != 0, pf = (f & PF) != 0, zf = (f & ZF) != 0, sf = (f & SF) != 0, of = (f & OF) != 0;
    switch (cc) {
    case 0: return of;
    case 1: return !of;
    case 2: return cf;
    case 3: return !cf;
    case 4: return zf;
    case 5: return !zf;
    case 6: return cf || zf;
    case 7: return !cf && !zf;
    case 8: return sf;
    case 9: return !sf;
    case 10: return pf;
    case 11: return !pf;
    case 12: return sf != of;
    case 13: return sf == of;
    case 14: return zf || sf != of;
    default: return !zf && sf == of;
    }
}

static void randomized_incdec_differential() {
    std::mt19937 rng(0x494E4344u); uint8_t data[3 * PAGE]; uint64_t cases = 0;
    const uint32_t edges[4] = {0u, 0x7FFFFFFFu, 0x80000000u, 0xFFFFFFFFu};
    for (unsigned n = 0; n != 5000; ++n) {
        const unsigned reg = n & 7, carry = (n >> 3) & 1, dec = (n >> 4) & 1;
        uint32_t regs[8];
        for (uint32_t& r : regs) r = rng();
        if (n & 0x20) regs[reg] = edges[(n >> 6) & 3];
        for (uint8_t& b : data) b = uint8_t(rng());
        const uint32_t flags = 2u | (carry ? uint32_t(CF) : 0u) | (rng() & FLAG_MASK & ~uint32_t(CF));
        runtime_compare({uint8_t(0x40 | (dec << 3) | reg)}, 1, rng, regs, flags, data, cases);
    }
    std::printf("X86-DBT PASS: INC/DEC r32 kept CF=0 and CF=1 and matched the interpreter (5000 cases)\n");
}

static void randomized_jcc_differential() {
    std::mt19937 rng(0x4A43434Cu); uint8_t data[3 * PAGE]; uint64_t cases = 0;
    for (unsigned n = 0; n != 5000; ++n) {
        const unsigned cc = n & 15, taken = (n >> 4) & 1, forward = (n >> 5) & 1;
        uint32_t flags = 0;
        do flags = 2u | (rng() & FLAG_MASK); while (jcc_taken(cc, flags) != (taken != 0));
        const uint32_t rel = forward ? (rng() & 0x7FFu) : uint32_t(-int32_t((rng() & 0x7FFu) + 1));
        uint32_t regs[8];
        for (uint32_t& r : regs) r = rng();
        for (uint8_t& b : data) b = uint8_t(rng());
        runtime_compare({0x0F, uint8_t(0x80 | cc), uint8_t(rel), uint8_t(rel >> 8), uint8_t(rel >> 16), uint8_t(rel >> 24)},
                        1, rng, regs, flags, data, cases);
    }
    std::printf("X86-DBT PASS: all 16 near Jcc rel32 conditions, taken and not taken, forward and backward, matched the interpreter (5000 cases)\n");
}

static void randomized_byte_alu_differential() {
    std::mt19937 rng(0x42414C55u); uint8_t data[3 * PAGE]; uint64_t cases = 0;
    for (unsigned group = 0; group != 8; ++group) {
        for (unsigned n = 0; n != 5000; ++n) {
            uint32_t regs[8];
            for (uint32_t& r : regs) r = rng();
            for (uint8_t& b : data) b = uint8_t(rng());
            const uint8_t imm = uint8_t(rng());
            const uint32_t flags = 2u | (rng() & FLAG_MASK);
            std::vector<uint8_t> code;
            switch (n % 3) {
            case 0:  // low-byte register: AL, CL, DL, BL (BL lives in host RSI)
                code = {0x80, uint8_t(0xC0 | (group << 3) | (rng() & 3)), imm};
                break;
            case 1: {  // absolute DATA address, mod 00 rm 101
                const uint32_t address = DATA + (rng() % (3 * PAGE));
                code = {0x80, uint8_t((group << 3) | 5), uint8_t(address), uint8_t(address >> 8),
                        uint8_t(address >> 16), uint8_t(address >> 24), imm};
                break;
            }
            default:  // [eax + disp8] inside DATA
                regs[EAX] = DATA + (rng() % (2 * PAGE));
                code = {0x80, uint8_t(0x40 | (group << 3)), uint8_t(rng() & 0x7F), imm};
                break;
            }
            runtime_compare(code, 1, rng, regs, flags, data, cases);
        }
    }
    for (unsigned rm = 4; rm != 8; ++rm) {  // AH..BH are translated since Sweep #10; high_byte_immediate_differential compares them
        try { (void)dbt::runtime_translate({0x80, uint8_t(0xC0 | rm), 0x01}, CODE); }
        catch (const std::runtime_error&) { throw std::runtime_error("AH..BH byte ALU form fell back instead of translating"); }
    }
    std::printf("X86-DBT PASS: all 8 0x80 byte ALU ops on low-byte registers and memory matched the interpreter (5000 cases per op), AH..BH translated\n");
}

static void byte_alu_readonly_differential() {
    static RuntimeMachine translated, interpreted;
    std::mt19937 rng(0x524F4D42u);
    translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
    for (unsigned n = 0; n != 5000; ++n) {
        const unsigned group = n & 7;
        const std::vector<uint8_t> code = {0x80, uint8_t((group << 3) | 3), uint8_t(rng()), 0xF4};  // [ebx] byte ALU
        uint32_t regs[8];
        for (uint32_t& r : regs) r = rng();
        regs[EBX] = DATA + PAGE + (rng() % PAGE);
        const uint32_t flags = 2u | (rng() & FLAG_MASK);
        translated.load(code); interpreted.load(code);
        for (RuntimeMachine* m : {&translated, &interpreted}) {
            m->memory.protect(DATA + PAGE, PAGE, PROT_R);
            m->cpu.clear_dbt_cache();
            std::memcpy(m->cpu.reg, regs, sizeof regs);
            m->cpu.eflags = flags;
        }
        bool translated_faulted = false, interpreted_faulted = false;
        uint32_t translated_addr = 0, interpreted_addr = 0;
        const uint32_t stop = CODE + uint32_t(code.size() - 1);
        try { translated.cpu.run(stop); } catch (const Fault& f) { translated_faulted = true; translated_addr = f.addr; }
        try { interpreted.cpu.run(stop); } catch (const Fault& f) { interpreted_faulted = true; interpreted_addr = f.addr; }
        const bool store = group != 7;
        if (translated_faulted != store || interpreted_faulted != store ||
            (store && (translated_addr != regs[EBX] || interpreted_addr != regs[EBX])))
            throw std::runtime_error("byte ALU store to a read-only page did not fault like the interpreter");
        if (!store && (std::memcmp(translated.cpu.reg, interpreted.cpu.reg, sizeof regs) ||
                       ((translated.cpu.eflags ^ interpreted.cpu.eflags) & FLAG_MASK) ||
                       translated.cpu.eip != interpreted.cpu.eip))
            throw std::runtime_error("byte ALU CMP against a read-only page differed from the interpreter");
    }
    std::printf("X86-DBT PASS: 0x80 non-CMP stores faulted on a read-only page and CMP matched the interpreter (5000 cases)\n");
}

static void byte_alu_high_address_differential() {
    static RuntimeMachine translated, interpreted;
    static const bool mapped = [] {
        translated.memory.map(0x80000000u, PAGE, PROT_R | PROT_W);
        interpreted.memory.map(0x80000000u, PAGE, PROT_R | PROT_W);
        return true;
    }();
    (void)mapped;
    std::mt19937 rng(0x48494748u); uint8_t data[PAGE];
    for (unsigned n = 0; n != 5000; ++n) {
        const unsigned group = n & 7, absolute = (n >> 3) & 1;
        const uint32_t address = 0x80000000u + (rng() % PAGE);
        uint32_t regs[8];
        for (uint32_t& r : regs) r = rng();
        std::vector<uint8_t> code;
        if (absolute) {
            code = {0x80, uint8_t((group << 3) | 5), uint8_t(address), uint8_t(address >> 8),
                    uint8_t(address >> 16), uint8_t(address >> 24), uint8_t(rng()), 0xF4};
        } else {
            regs[EBX] = address;
            code = {0x80, uint8_t((group << 3) | 3), uint8_t(rng()), 0xF4};
        }
        for (uint8_t& b : data) b = uint8_t(rng());
        const uint32_t flags = 2u | (rng() & FLAG_MASK);
        translated.memory.write_bytes(0x80000000u, data, PAGE); interpreted.memory.write_bytes(0x80000000u, data, PAGE);
        translated.load(code); interpreted.load(code);
        for (RuntimeMachine* m : {&translated, &interpreted}) {
            m->cpu.clear_dbt_cache();
            std::memcpy(m->cpu.reg, regs, sizeof regs);
            m->cpu.eflags = flags;
        }
        translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
        const uint32_t stop = CODE + uint32_t(code.size() - 1);
        translated.cpu.run(stop); interpreted.cpu.run(stop);
        if (std::memcmp(translated.cpu.reg, interpreted.cpu.reg, sizeof regs) ||
            ((translated.cpu.eflags ^ interpreted.cpu.eflags) & FLAG_MASK) ||
            translated.cpu.eip != interpreted.cpu.eip ||
            std::memcmp(translated.memory.base() + 0x80000000u, interpreted.memory.base() + 0x80000000u, PAGE))
            throw std::runtime_error("byte ALU at a high address differed from the interpreter");
    }
    std::printf("X86-DBT PASS: 0x80 byte ALU at addresses >= 0x80000000 matched the interpreter (5000 cases)\n");
}

// A 0F 84 rel32 must end its own DBT block with the taken and fallthrough exits, like 74 rel8.
static void jcc_rel32_ends_block() {
    const std::vector<uint8_t> code = {0x0F, 0x84, 0x05, 0, 0, 0, 0xB8, 1, 0, 0, 0, 0xB9, 2, 0, 0, 0, 0xF4};
    for (uint32_t zf : {0u, uint32_t(ZF)}) {
        RuntimeMachine translated, interpreted;
        translated.load(code); interpreted.load(code);
        translated.cpu.eflags = interpreted.cpu.eflags = 2u | zf;
        translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
        translated.cpu.run(CODE + 16); interpreted.cpu.run(CODE + 16);
        auto block = translated.cpu.dbt_cache.find(CODE);
        if (block == translated.cpu.dbt_cache.end() || block->second.guest_length != 6)
            throw std::runtime_error("0F 84 rel32 did not end its DBT block");
        if (std::memcmp(translated.cpu.reg, interpreted.cpu.reg, sizeof translated.cpu.reg) ||
            translated.cpu.eip != interpreted.cpu.eip || translated.cpu.eflags != interpreted.cpu.eflags)
            throw std::runtime_error("0F 84 rel32 block exits differed from the interpreter");
    }
    std::printf("X86-DBT PASS: 0F 84 rel32 ends its own block with taken and fallthrough exits\n");
}

// SUB/CMP AL, MOV AL..BL imm8, TEST/CMP r/m8, MOV r/m8 imm8 and IMUL r32 against the interpreter, mod 3 or memory.
static void randomized_hot_byte_and_imul_differential() {
    std::mt19937 rng(0x48425949u); uint8_t data[3 * PAGE]; uint64_t cases = 0;
    auto fresh = [&](uint32_t regs[8]) {
        for (unsigned i = 0; i != 8; ++i) regs[i] = (rng() & 1) ? edge_value(rng) : uint32_t(rng());
        for (uint8_t& b : data) b = uint8_t(rng());
    };
    // ModRM operand: mod 3 on AL..BL, or a memory form, with the reg field set to field.
    auto byte_operand = [&](uint8_t opcode, uint8_t field, bool imm, uint32_t regs[8]) {
        std::vector<uint8_t> code = {opcode};
        if (rng() & 1) code.push_back(uint8_t(0xC0 | (field << 3) | (rng() & 3)));
        else { auto address = address_bytes(rng, field, regs); code.insert(code.end(), address.begin(), address.end()); }
        if (imm) code.push_back(uint8_t(rng()));
        return code;
    };
    for (uint8_t opcode : {uint8_t(0x2C), uint8_t(0x3C), uint8_t(0xB0), uint8_t(0xB1), uint8_t(0xB2), uint8_t(0xB3)}) {
        for (unsigned n = 0; n != 5000; ++n) {
            uint32_t regs[8]; fresh(regs);
            runtime_compare({opcode, uint8_t(rng())}, 1, rng, regs, 2u | (rng() & FLAG_MASK), data, cases);
        }
    }
    for (uint8_t opcode : {uint8_t(0x84), uint8_t(0x38), uint8_t(0x3A)}) {
        for (unsigned n = 0; n != 5000; ++n) {
            uint32_t regs[8]; fresh(regs);
            runtime_compare(byte_operand(opcode, uint8_t(rng() & 3), false, regs), 1, rng, regs, 2u | (rng() & FLAG_MASK), data, cases);
        }
    }
    for (unsigned n = 0; n != 5000; ++n) {
        uint32_t regs[8]; fresh(regs);
        runtime_compare(byte_operand(0xC6, 0, true, regs), 1, rng, regs, 2u | (rng() & FLAG_MASK), data, cases);
    }
    for (unsigned n = 0; n != 5000; ++n) {
        uint32_t regs[8]; fresh(regs);
        const uint8_t reg = uint8_t(rng() & 7);
        std::vector<uint8_t> code = {0x0F, 0xAF};
        if (rng() & 1) code.push_back(uint8_t(0xC0 | (reg << 3) | (rng() & 7)));
        else { auto address = address_bytes(rng, reg, regs); code.insert(code.end(), address.begin(), address.end()); }
        runtime_compare(code, 1, rng, regs, 2u | (rng() & FLAG_MASK), data, cases);
    }
    std::printf("X86-DBT PASS: SUB/CMP AL, MOV AL..BL imm8, TEST/CMP r/m8, MOV r/m8 imm8 and IMUL r32 matched the interpreter (%llu cases)\n",
                (unsigned long long)cases);
}

// The same byte forms and IMUL at addresses >= 0x80000000, absolute and based, stores included.
static void hot_byte_high_address_differential() {
    static RuntimeMachine translated, interpreted;
    static const bool mapped = [] {
        translated.memory.map(0x80000000u, PAGE, PROT_R | PROT_W);
        interpreted.memory.map(0x80000000u, PAGE, PROT_R | PROT_W);
        return true;
    }();
    (void)mapped;
    std::mt19937 rng(0x48483830u); uint8_t data[PAGE]; uint64_t cases = 0;
    for (unsigned n = 0; n != 5000; ++n) {
        const unsigned form = n % 4;  // 0: TEST, 1: CMP (38/3A), 2: MOV r/m8 imm8, 3: IMUL
        const bool absolute = (n >> 3) & 1;
        const uint32_t address = 0x80000000u + (rng() % (PAGE - 4));
        const uint8_t reg = form == 2 ? 0 : uint8_t(rng() & (form == 3 ? 7 : 3));
        std::vector<uint8_t> code = form == 3 ? std::vector<uint8_t>{0x0F, 0xAF}
            : std::vector<uint8_t>{uint8_t(form == 0 ? 0x84 : form == 1 ? 0x38 + (n & 2) : 0xC6)};
        uint32_t regs[8];
        for (uint32_t& r : regs) r = rng();
        if (absolute) {
            code.push_back(uint8_t((reg << 3) | 5));
            for (unsigned k = 0; k != 4; ++k) code.push_back(uint8_t(address >> (8 * k)));
        } else {
            regs[EBX] = address;
            code.push_back(uint8_t((reg << 3) | 3));
        }
        if (form == 2) code.push_back(uint8_t(rng()));
        code.push_back(0xF4);
        for (uint8_t& b : data) b = uint8_t(rng());
        const uint32_t flags = 2u | (rng() & FLAG_MASK);
        translated.memory.write_bytes(0x80000000u, data, PAGE); interpreted.memory.write_bytes(0x80000000u, data, PAGE);
        translated.load(code); interpreted.load(code);
        for (RuntimeMachine* m : {&translated, &interpreted}) {
            m->cpu.clear_dbt_cache();
            std::memcpy(m->cpu.reg, regs, sizeof regs);
            m->cpu.eflags = flags;
        }
        translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
        const uint32_t stop = CODE + uint32_t(code.size() - 1);
        const uint64_t native_before = translated.cpu.translated_blocks;
        translated.cpu.run(stop); interpreted.cpu.run(stop);
        if (translated.cpu.translated_blocks == native_before)
            throw std::runtime_error("hot byte or IMUL form at a high address fell back instead of translating");
        if (std::memcmp(translated.cpu.reg, interpreted.cpu.reg, sizeof regs) ||
            ((translated.cpu.eflags ^ interpreted.cpu.eflags) & FLAG_MASK) ||
            translated.cpu.eip != interpreted.cpu.eip ||
            std::memcmp(translated.memory.base() + 0x80000000u, interpreted.memory.base() + 0x80000000u, PAGE))
            throw std::runtime_error("hot byte or IMUL form at a high address differed from the interpreter");
        ++cases;
    }
    std::printf("X86-DBT PASS: TEST, CMP, MOV r/m8 imm8 and IMUL at addresses >= 0x80000000 matched the interpreter (%llu cases)\n",
                (unsigned long long)cases);
}

// AND/OR/XOR on a PROT_X page exit to the dispatcher; the saved flags must already have AF cleared.
static void logic_store_exit_clears_af() {
    static RuntimeMachine translated, interpreted;
    std::mt19937 rng(0x41464C47u); uint8_t data[PAGE]; uint64_t cases = 0;
    translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
    for (unsigned n = 0; n != 5000; ++n) {
        const unsigned group = (n & 1) ? 4u : (n & 2) ? 1u : 6u;  // AND, OR, XOR
        std::vector<uint8_t> code;
        switch (n % 3) {
        case 0: code = {0x80, uint8_t((group << 3) | 3), uint8_t(rng()), 0xF4}; break;  // byte group 1 on [ebx]
        case 1: code = {0x81, uint8_t((group << 3) | 3), uint8_t(rng()), uint8_t(rng()), uint8_t(rng()), uint8_t(rng()), 0xF4}; break;
        default: code = {uint8_t(0x09 + (group == 4 ? 0x18 : group == 6 ? 0x28 : 0)), uint8_t(((rng() & 7) << 3) | 3), 0xF4}; break;
        }
        const uint32_t ebx = DATA + PAGE + (rng() % (PAGE - 4));
        uint32_t regs[8];
        for (uint32_t& r : regs) r = rng();
        regs[EBX] = ebx;
        for (uint8_t& b : data) b = uint8_t(rng());
        const uint32_t flags = 2u | uint32_t(AF) | (rng() & FLAG_MASK);
        for (RuntimeMachine* m : {&translated, &interpreted}) {
            m->memory.write_bytes(DATA + PAGE, data, PAGE);
            m->memory.protect(DATA + PAGE, PAGE, PROT_R | PROT_W | PROT_X);
        }
        translated.load(code); interpreted.load(code);
        for (RuntimeMachine* m : {&translated, &interpreted}) {
            m->cpu.clear_dbt_cache();
            std::memcpy(m->cpu.reg, regs, sizeof regs);
            m->cpu.eflags = flags;
        }
        const uint32_t stop = CODE + uint32_t(code.size() - 1);
        const uint64_t native_before = translated.cpu.translated_blocks;
        translated.cpu.run(stop); interpreted.cpu.run(stop);
        if (translated.cpu.translated_blocks == native_before)
            throw std::runtime_error("logic-op store to a PROT_X page fell back instead of translating");
        if (translated.cpu.eflags & uint32_t(AF))
            throw std::runtime_error("AND/OR/XOR left AF set when the store exited a PROT_X page");
        if (std::memcmp(translated.cpu.reg, interpreted.cpu.reg, sizeof regs) ||
            ((translated.cpu.eflags ^ interpreted.cpu.eflags) & FLAG_MASK) ||
            translated.cpu.eip != interpreted.cpu.eip ||
            std::memcmp(translated.memory.base() + DATA + PAGE, interpreted.memory.base() + DATA + PAGE, PAGE))
            throw std::runtime_error("logic-op store to a PROT_X page differed from the interpreter");
        ++cases;
    }
    std::printf("X86-DBT PASS: AND/OR/XOR stores to PROT_X pages exited with AF clear and matched the interpreter (%llu cases)\n",
                (unsigned long long)cases);
}

// Reserved C6 groups and 66-prefixed new forms must fall back, not translate (AH..BH are translated since Sweep #10).
static void hot_byte_fallback_contract() {
    const std::vector<std::vector<uint8_t>> forms = {
        {0xC6, 0x08, 0x01},                                            // C6 /1 is reserved
        {0x66, 0x3C, 0x01}, {0x66, 0x2C, 0x01}, {0x66, 0xB0, 0x01},    // 66 prefix on the new forms
        {0x66, 0x84, 0xC0}, {0x66, 0x38, 0xC0}, {0x66, 0xC6, 0xC0, 0x01},
        {0x66, 0x32, 0xC0}, {0xF2, 0x32, 0xC0}, {0xF3, 0x32, 0xC0},  // prefixed XOR r8, r/m8
        {0x66, 0x1A, 0xC0}, {0xF2, 0x1A, 0xC0}, {0xF3, 0x1A, 0xC0},  // prefixed SBB r8, r/m8
        {0x66, 0x86, 0xC0}, {0xF2, 0x86, 0xC0}, {0xF3, 0x86, 0xC0},  // prefixed XCHG r/m8, r8
        {0xF2, 0x0F, 0x57, 0xC0}, {0xF3, 0x0F, 0x57, 0xC0},          // F2/F3-prefixed XORPS
    };
    for (const auto& code : forms) {
        bool fell_back = false;
        try { (void)dbt::runtime_translate(code, CODE); } catch (const std::runtime_error&) { fell_back = true; }
        if (!fell_back) throw std::runtime_error("unsupported byte or prefixed form was translated instead of falling back");
    }
    std::printf("X86-DBT PASS: reserved C6 groups and 66-prefixed new forms fell back to the interpreter\n");
}

// MOV eAX, moffs32 from an unreadable page and MOV moffs32, eAX to a read-only page fault like the interpreter.
static void moffs_fault_differential() {
    static RuntimeMachine translated, interpreted;
    std::mt19937 rng(0x4D4F4646u); uint64_t cases = 0;
    translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
    for (unsigned n = 0; n != 5000; ++n) {
        const bool store = n & 1;
        const uint32_t address = DATA + PAGE + uint32_t(rng() % (PAGE - 4));
        std::vector<uint8_t> code = {uint8_t(store ? 0xA3 : 0xA1)};
        for (unsigned k = 0; k != 4; ++k) code.push_back(uint8_t(address >> (8 * k)));
        code.push_back(0xF4);
        uint32_t regs[8];
        for (uint32_t& r : regs) r = uint32_t(rng());
        const uint32_t flags = 2u | (rng() & FLAG_MASK);
        for (RuntimeMachine* m : {&translated, &interpreted}) {
            m->memory.protect(DATA + PAGE, PAGE, store ? PROT_R : 0);
        }
        translated.load(code); interpreted.load(code);
        for (RuntimeMachine* m : {&translated, &interpreted}) {
            m->cpu.clear_dbt_cache();
            std::memcpy(m->cpu.reg, regs, sizeof regs);
            m->cpu.eflags = flags;
        }
        bool translated_faulted = false, interpreted_faulted = false;
        uint32_t translated_addr = 0, interpreted_addr = 0;
        const uint32_t stop = CODE + uint32_t(code.size() - 1);
        try { translated.cpu.run(stop); } catch (const Fault& f) { translated_faulted = true; translated_addr = f.addr; }
        try { interpreted.cpu.run(stop); } catch (const Fault& f) { interpreted_faulted = true; interpreted_addr = f.addr; }
        if (!translated_faulted || !interpreted_faulted || translated_addr != address || interpreted_addr != address)
            throw std::runtime_error("moffs32 access to an inaccessible page did not fault like the interpreter");
        if (std::memcmp(translated.cpu.reg, regs, sizeof regs) || std::memcmp(interpreted.cpu.reg, regs, sizeof regs) ||
            ((translated.cpu.eflags ^ flags) & FLAG_MASK))
            throw std::runtime_error("moffs32 fault changed a register or a flag");
        ++cases;
    }
    std::printf("X86-DBT PASS: MOV eAX, moffs32 loads and MOV moffs32, eAX stores faulted like the interpreter (%llu cases)\n",
                (unsigned long long)cases);
}

// XOR r8, r/m8 (0x32), SBB r8, r/m8 (0x1A) and XCHG r/m8, r8 (0x86) on AL..BL, register and memory forms.
static void randomized_byte_xor_sbb_xchg_differential() {
    std::mt19937 rng(0x58534258u); uint8_t data[3 * PAGE]; uint64_t cases = 0;
    for (uint8_t opcode : {uint8_t(0x32), uint8_t(0x1A), uint8_t(0x86)}) {
        for (unsigned n = 0; n != 5000; ++n) {
            uint32_t regs[8];
            for (uint32_t& r : regs) r = uint32_t(rng());
            for (uint8_t& b : data) b = uint8_t(rng());
            const uint8_t field = uint8_t(rng() & 3);
            std::vector<uint8_t> code = {opcode};
            if (n & 1) code.push_back(uint8_t(0xC0 | (field << 3) | (rng() & 3)));
            else { auto address = address_bytes(rng, field, regs); code.insert(code.end(), address.begin(), address.end()); }
            runtime_compare(code, 1, rng, regs, 2u | (rng() & FLAG_MASK), data, cases);
        }
    }
    std::printf("X86-DBT PASS: XOR r8, SBB r8 and XCHG r/m8 on AL..BL matched the interpreter (%llu cases)\n",
                (unsigned long long)cases);
}

// XCHG to a read-only page must fault before either operand changes, as the interpreter does.
static void byte_xchg_readonly_differential() {
    static RuntimeMachine translated, interpreted;
    std::mt19937 rng(0x58434852u); uint8_t data[PAGE]; uint64_t cases = 0;
    for (uint8_t& b : data) b = uint8_t(rng());
    for (RuntimeMachine* m : {&translated, &interpreted}) {
        m->memory.protect(DATA + PAGE, PAGE, PROT_R | PROT_W);
        m->memory.write_bytes(DATA + PAGE, data, PAGE);
        m->memory.protect(DATA + PAGE, PAGE, PROT_R);
    }
    translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
    for (unsigned n = 0; n != 5000; ++n) {
        const uint8_t field = uint8_t(rng() & 3);
        const bool absolute = n & 1;
        const uint32_t address = DATA + PAGE + uint32_t(rng() % PAGE);
        std::vector<uint8_t> code = {0x86};
        uint32_t regs[8];
        for (uint32_t& r : regs) r = uint32_t(rng());
        if (absolute) { code.push_back(uint8_t((field << 3) | 5)); for (unsigned k = 0; k != 4; ++k) code.push_back(uint8_t(address >> (8 * k))); }
        else { regs[EBX] = address; code.push_back(uint8_t((field << 3) | 3)); }
        code.push_back(0xF4);
        const uint32_t flags = 2u | (rng() & FLAG_MASK);
        translated.load(code); interpreted.load(code);
        for (RuntimeMachine* m : {&translated, &interpreted}) {
            m->cpu.clear_dbt_cache();
            std::memcpy(m->cpu.reg, regs, sizeof regs);
            m->cpu.eflags = flags;
        }
        bool translated_faulted = false, interpreted_faulted = false;
        uint32_t translated_addr = 0, interpreted_addr = 0;
        const uint32_t stop = CODE + uint32_t(code.size() - 1);
        try { translated.cpu.run(stop); } catch (const Fault& f) { translated_faulted = true; translated_addr = f.addr; }
        try { interpreted.cpu.run(stop); } catch (const Fault& f) { interpreted_faulted = true; interpreted_addr = f.addr; }
        if (!translated_faulted || !interpreted_faulted || translated_addr != address || interpreted_addr != address)
            throw std::runtime_error("XCHG to a read-only page did not fault like the interpreter");
        if (std::memcmp(translated.cpu.reg, regs, sizeof regs) || std::memcmp(interpreted.cpu.reg, regs, sizeof regs) ||
            ((translated.cpu.eflags ^ flags) & FLAG_MASK) || ((interpreted.cpu.eflags ^ flags) & FLAG_MASK) ||
            std::memcmp(translated.memory.base() + DATA + PAGE, data, PAGE))
            throw std::runtime_error("XCHG fault changed a register, a flag or the read-only page");
        ++cases;
    }
    std::printf("X86-DBT PASS: XCHG r/m8 to a read-only page faulted with no partial update (%llu cases)\n",
                (unsigned long long)cases);
}

// DIV r/m32 whose quotient fits: the divisor is nonzero and EDX is below it, in register and memory forms.
static void randomized_div32_differential() {
    std::mt19937 rng(0x44495633u); uint8_t data[3 * PAGE]; uint64_t cases = 0;
    for (unsigned n = 0; n != 5000; ++n) {
        uint32_t regs[8];
        for (uint32_t& r : regs) r = uint32_t(rng());
        for (uint8_t& b : data) b = uint8_t(1 + rng() % 255);  // nonzero bytes: every memory divisor is nonzero
        std::vector<uint8_t> code = {0xF7};
        if (n % 3 == 0) {
            uint8_t rm = uint8_t(rng() & 7);
            if (rm == EDX) rm = EAX;  // a divisor in EDX always overflows
            code.push_back(uint8_t(0xC0 | (6 << 3) | rm));
            const uint32_t divisor = rng() % 3 == 0 ? uint32_t(rng()) | 1u : 1u + uint32_t(rng() % 0xFFFu);
            regs[rm] = divisor; regs[EDX] = uint32_t(rng() % divisor);
        } else if (n % 3 == 1) {
            const uint32_t address = DATA + 0x800 + 4 * uint32_t(rng() % 64);
            code.push_back(uint8_t((6 << 3) | 5));
            for (unsigned k = 0; k != 4; ++k) code.push_back(uint8_t(address >> (8 * k)));
            regs[EDX] = uint32_t(rng() & 1);
        } else {
            static const uint8_t bases[] = {0, 1, 3, 5, 6, 7};
            const uint8_t base = bases[rng() % 6];
            regs[base] = DATA + 0x400;
            code.push_back(uint8_t(0x40 | (6 << 3) | base)); code.push_back(uint8_t(4 * (rng() % 16)));
            regs[EDX] = uint32_t(rng() & 1);
        }
        runtime_compare(code, 1, rng, regs, 2u | (rng() & FLAG_MASK), data, cases);
    }
    std::printf("X86-DBT PASS: DIV r/m32 with a fitting quotient matched the interpreter (%llu cases)\n",
                (unsigned long long)cases);
}

// Zero divisors and quotients above 0xFFFFFFFF must raise #DE through the interpreter, never a host SIGFPE.
static void div32_fault_differential() {
    static RuntimeMachine translated, interpreted;
    std::mt19937 rng(0x44495646u); uint64_t cases = 0;
    translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
    for (unsigned n = 0; n != 5000; ++n) {
        const uint32_t divisor = n % 3 == 0 ? 0u : uint32_t(rng());
        // n & 2 pins EDX to the divisor, the boundary where the quotient reaches 2^32 (or the divisor is zero).
        const bool equal = (n & 2) != 0;
        uint32_t high = divisor ? uint32_t(divisor + uint64_t(rng()) % (0x100000000ull - divisor)) : uint32_t(rng());
        if (equal) high = divisor;
        const bool memory = n & 1;
        uint32_t regs[8];
        for (uint32_t& r : regs) r = uint32_t(rng());
        std::vector<uint8_t> code = {0xF7};
        uint8_t divisor_bytes[4];
        for (unsigned k = 0; k != 4; ++k) divisor_bytes[k] = uint8_t(divisor >> (8 * k));
        if (memory) {
            code.push_back(uint8_t((6 << 3) | 5));
            for (unsigned k = 0; k != 4; ++k) code.push_back(uint8_t((DATA + 0x800) >> (8 * k)));
        } else {
            uint8_t rm = uint8_t(rng() & 7);
            if (rm == EDX && !equal) rm = EBX;  // DIV EDX is only generated as the EDX == divisor boundary
            code.push_back(uint8_t(0xC0 | (6 << 3) | rm));
            regs[rm] = divisor;
        }
        regs[EDX] = high;
        code.push_back(0xF4);
        const uint32_t flags = 2u | (rng() & FLAG_MASK);
        for (RuntimeMachine* m : {&translated, &interpreted}) {
            m->load(code);
            m->memory.write_bytes(DATA + 0x800, divisor_bytes, 4);
            m->cpu.clear_dbt_cache();
            std::memcpy(m->cpu.reg, regs, sizeof regs);
            m->cpu.eflags = flags;
        }
        bool translated_faulted = false, interpreted_faulted = false;
        FaultKind translated_kind = FaultKind::AccessViolation, interpreted_kind = FaultKind::AccessViolation;
        const uint32_t stop = CODE + uint32_t(code.size() - 1);
        try { translated.cpu.run(stop); } catch (const Fault& f) { translated_faulted = true; translated_kind = f.kind; }
        try { interpreted.cpu.run(stop); } catch (const Fault& f) { interpreted_faulted = true; interpreted_kind = f.kind; }
        if (!translated_faulted || !interpreted_faulted || translated_kind != FaultKind::DivideError || interpreted_kind != FaultKind::DivideError)
            throw std::runtime_error("DIV that overflows or divides by zero did not raise #DE through the interpreter");
        if (std::memcmp(translated.cpu.reg, regs, sizeof regs) || std::memcmp(interpreted.cpu.reg, regs, sizeof regs) ||
            ((translated.cpu.eflags ^ flags) & FLAG_MASK) || ((interpreted.cpu.eflags ^ flags) & FLAG_MASK))
            throw std::runtime_error("DIV fault changed a register or a flag");
        ++cases;
    }
    std::printf("X86-DBT PASS: DIV by zero and quotient overflow raised #DE through the interpreter (%llu cases)\n",
                (unsigned long long)cases);
}

// XORPS xmm, xmm/m128 (0F 57) in register and aligned memory forms against the interpreter.
static void randomized_xorps_differential() {
    std::mt19937 rng(0x58505331u); uint8_t data[3 * PAGE]; uint64_t cases = 0;
    for (unsigned n = 0; n != 5000; ++n) {
        uint32_t regs[8]; uint32_t xmm[8][4];
        for (uint32_t& r : regs) r = uint32_t(rng());
        for (auto& row : xmm) for (uint32_t& r : row) r = uint32_t(rng());
        for (uint8_t& b : data) b = uint8_t(rng());
        const uint8_t dst = uint8_t(rng() & 7), src = uint8_t(rng() & 7);
        std::vector<uint8_t> code = {0x0F, 0x57};
        if (n % 3 == 0) code.push_back(uint8_t(0xC0 | (dst << 3) | src));
        else if (n % 3 == 1) {
            const uint32_t address = DATA + 16 * uint32_t(rng() % ((3 * PAGE - 16) / 16));
            code.push_back(uint8_t((dst << 3) | 5));
            for (unsigned k = 0; k != 4; ++k) code.push_back(uint8_t(address >> (8 * k)));
        } else {
            regs[EBX] = DATA + 0x400;
            code.push_back(uint8_t(0x40 | (dst << 3) | 3)); code.push_back(uint8_t(16 * (rng() % 7)));
        }
        runtime_compare(code, 1, rng, regs, 2u | (rng() & FLAG_MASK), data, cases, FLAG_MASK, xmm);
    }
    std::printf("X86-DBT PASS: XORPS register and aligned memory forms matched the interpreter (%llu cases)\n",
                (unsigned long long)cases);
}

// Reads from unmapped memory fault like the interpreter: same address, no register, XMM or flag change.
static void unmapped_read_fault_differential() {
    static RuntimeMachine translated, interpreted;
    std::mt19937 rng(0x554E4D52u); uint64_t cases = 0;
    translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
    for (unsigned n = 0; n != 5000; ++n) {
        const unsigned form = n % 3;  // 0: XOR r8, m8   1: SBB r8, m8   2: XORPS xmm, m128
        const bool absolute = (n >> 2) & 1;
        // DATA + 3 * PAGE is past the three mapped DATA pages, so every access here is unmapped.
        const uint32_t address = DATA + 3 * PAGE + (form == 2 ? 16 * uint32_t(rng() % (PAGE / 16)) : uint32_t(rng() % PAGE));
        const uint8_t field = form == 2 ? uint8_t(rng() & 7) : uint8_t(rng() & 3);
        std::vector<uint8_t> code = form == 0 ? std::vector<uint8_t>{0x32} : form == 1 ? std::vector<uint8_t>{0x1A} : std::vector<uint8_t>{0x0F, 0x57};
        uint32_t regs[8]; uint32_t xmm[8][4];
        for (uint32_t& r : regs) r = uint32_t(rng());
        for (auto& row : xmm) for (uint32_t& r : row) r = uint32_t(rng());
        if (absolute) {
            code.push_back(uint8_t((field << 3) | 5));
            for (unsigned k = 0; k != 4; ++k) code.push_back(uint8_t(address >> (8 * k)));
        } else {
            regs[EBX] = address; code.push_back(uint8_t((field << 3) | 3));
        }
        code.push_back(0xF4);
        const uint32_t flags = 2u | (rng() & FLAG_MASK);
        translated.load(code); interpreted.load(code);
        for (RuntimeMachine* m : {&translated, &interpreted}) {
            m->cpu.clear_dbt_cache();
            std::memcpy(m->cpu.reg, regs, sizeof regs);
            std::memcpy(m->cpu.xmm.r, xmm, sizeof xmm);
            m->cpu.eflags = flags;
        }
        bool translated_faulted = false, interpreted_faulted = false;
        uint32_t translated_addr = 0, interpreted_addr = 0;
        const uint32_t stop = CODE + uint32_t(code.size() - 1);
        try { translated.cpu.run(stop); } catch (const Fault& f) { translated_faulted = true; translated_addr = f.addr; }
        try { interpreted.cpu.run(stop); } catch (const Fault& f) { interpreted_faulted = true; interpreted_addr = f.addr; }
        if (!translated_faulted || !interpreted_faulted || translated_addr != address || interpreted_addr != address)
            throw std::runtime_error("read from unmapped memory did not fault like the interpreter");
        if (std::memcmp(translated.cpu.reg, regs, sizeof regs) || std::memcmp(interpreted.cpu.reg, regs, sizeof regs) ||
            std::memcmp(translated.cpu.xmm.r, xmm, sizeof xmm) || std::memcmp(interpreted.cpu.xmm.r, xmm, sizeof xmm) ||
            ((translated.cpu.eflags ^ flags) & FLAG_MASK) || ((interpreted.cpu.eflags ^ flags) & FLAG_MASK))
            throw std::runtime_error("read fault from unmapped memory changed a register, an XMM register or a flag");
        ++cases;
    }
    std::printf("X86-DBT PASS: XOR/SBB r8, m8 and XORPS reads from unmapped memory faulted like the interpreter with no state change (%llu cases)\n",
                (unsigned long long)cases);
}

// CMOVcc, BSWAP, SETcc /0, SUB r8, r/m8, IMUL imm8/imm32 and SHL/SHR/SAR r/m32, 1: register and memory forms with
// random and edge-case operands and random incoming flags (AF included).
static void randomized_hot_families_differential() {
    std::mt19937 rng(0x48464d31u); uint8_t data[3 * PAGE];
    uint64_t cmov_cases = 0, bswap_cases = 0, setcc_cases = 0, sub_cases = 0, imul_cases = 0, shift_cases = 0;
    auto fresh = [&](uint32_t regs[8]) {
        for (unsigned i = 0; i != 8; ++i) regs[i] = (rng() & 1) ? edge_value(rng) : uint32_t(rng());
        for (uint8_t& b : data) b = uint8_t(rng());
    };
    // ModRM with a register rm below rm_limit, or a memory operand from address_bytes. field is the reg/opcode field.
    auto operand = [&](uint8_t field, unsigned rm_limit, uint32_t regs[8]) -> std::vector<uint8_t> {
        if (rng() & 1) return {uint8_t(0xC0 | (field << 3) | (rng() % rm_limit))};
        return address_bytes(rng, field, regs);
    };
    for (unsigned n = 0; n != 5000; ++n) {  // CMOVcc r32, r/m32
        uint32_t regs[8]; fresh(regs);
        std::vector<uint8_t> code = {0x0F, uint8_t(0x40 | (rng() & 15))};
        const auto tail = operand(uint8_t(rng() & 7), 8, regs);
        code.insert(code.end(), tail.begin(), tail.end());
        runtime_compare(code, 1, rng, regs, uint32_t(2u | (rng() & FLAG_MASK)), data, cmov_cases);
    }
    for (unsigned n = 0; n != 5000; ++n) {  // BSWAP r32
        uint32_t regs[8]; fresh(regs);
        runtime_compare({0x0F, uint8_t(0xC8 | (rng() & 7))}, 1, rng, regs, uint32_t(2u | (rng() & FLAG_MASK)), data, bswap_cases);
    }
    for (unsigned n = 0; n != 5000; ++n) {  // SETcc r/m8 (/0): AL..BL in registers, any memory operand
        uint32_t regs[8]; fresh(regs);
        std::vector<uint8_t> code = {0x0F, uint8_t(0x90 | (rng() & 15))};
        const auto tail = operand(0, 4, regs);
        code.insert(code.end(), tail.begin(), tail.end());
        runtime_compare(code, 1, rng, regs, uint32_t(2u | (rng() & FLAG_MASK)), data, setcc_cases);
    }
    for (unsigned n = 0; n != 5000; ++n) {  // SUB r8, r/m8 on AL..BL
        uint32_t regs[8]; fresh(regs);
        std::vector<uint8_t> code = {0x2A};
        const auto tail = operand(uint8_t(rng() & 3), 4, regs);
        code.insert(code.end(), tail.begin(), tail.end());
        runtime_compare(code, 1, rng, regs, uint32_t(2u | (rng() & FLAG_MASK)), data, sub_cases);
    }
    for (unsigned n = 0; n != 5000; ++n) {  // IMUL r32, r/m32, imm32 (0x69) and imm8 (0x6B)
        uint32_t regs[8]; fresh(regs);
        const bool wide = (rng() & 1) != 0;
        std::vector<uint8_t> code = {uint8_t(wide ? 0x69 : 0x6B)};
        const auto tail = operand(uint8_t(rng() & 7), 8, regs);
        code.insert(code.end(), tail.begin(), tail.end());
        const unsigned bytes = wide ? 4u : 1u;
        for (unsigned k = 0; k != bytes; ++k) code.push_back(uint8_t(rng() >> (8 * k)));
        runtime_compare(code, 1, rng, regs, uint32_t(2u | (rng() & FLAG_MASK)), data, imul_cases);
    }
    static const uint8_t shift_groups[] = {4, 5, 7};
    for (unsigned n = 0; n != 5000; ++n) {  // SHL/SHR/SAR r/m32, 1
        uint32_t regs[8]; fresh(regs);
        std::vector<uint8_t> code = {0xD1};
        const auto tail = operand(shift_groups[rng() % 3], 8, regs);
        code.insert(code.end(), tail.begin(), tail.end());
        runtime_compare(code, 1, rng, regs, uint32_t(2u | (rng() & FLAG_MASK)), data, shift_cases);
    }
    std::printf("X86-DBT PASS: CMOVcc, BSWAP, SETcc /0, SUB r8, IMUL imm and SHL/SHR/SAR by one matched the interpreter (cmov=%llu bswap=%llu setcc=%llu sub=%llu imul=%llu shift=%llu)\n",
                (unsigned long long)cmov_cases, (unsigned long long)bswap_cases, (unsigned long long)setcc_cases,
                (unsigned long long)sub_cases, (unsigned long long)imul_cases, (unsigned long long)shift_cases);
}

// Operands of the hot families on an unreadable or read-only page fault like the interpreter. Reads target an
// unreadable page; the write side of SETcc and of the shift targets a read-only page. Registers, flags and memory match.
static void new_family_fault_differential() {
    static RuntimeMachine translated, interpreted;
    std::mt19937 rng(0x4e464641u); uint8_t data[PAGE]; uint64_t cases = 0;
    translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
    static const uint8_t shift_groups[] = {4, 5, 7};
    for (unsigned n = 0; n != 5000; ++n) {
        const unsigned form = n % 5;  // 0 CMOVcc, 1 SUB r8, 2 IMUL imm32, 3 SETcc, 4 shift by one
        const bool absolute = ((n / 5) & 1) != 0, write = form == 3 || form == 4;
        const uint32_t target = DATA + PAGE + uint32_t(rng() % (PAGE - 4));
        uint8_t field = uint8_t(rng() & 7);
        if (form == 1) field &= 3;
        if (form == 3) field = 0;
        if (form == 4) field = shift_groups[rng() % 3];
        std::vector<uint8_t> code;
        if (form == 0) code = {0x0F, uint8_t(0x40 | (rng() & 15))};
        else if (form == 3) code = {0x0F, uint8_t(0x90 | (rng() & 15))};
        else code = {uint8_t(form == 1 ? 0x2A : form == 2 ? 0x69 : 0xD1)};
        code.push_back(uint8_t((field << 3) | (absolute ? 5 : 3)));  // [disp32] or [EBX]
        uint32_t regs[8];
        for (uint32_t& r : regs) r = uint32_t(rng());
        if (absolute) { for (unsigned k = 0; k != 4; ++k) code.push_back(uint8_t(target >> (8 * k))); }
        else regs[EBX] = target;
        if (form == 2) for (unsigned k = 0; k != 4; ++k) code.push_back(uint8_t(rng() >> (8 * k)));
        code.push_back(0xF4);
        const uint32_t flags = uint32_t(2u | (rng() & FLAG_MASK));
        for (uint8_t& b : data) b = uint8_t(rng());
        for (RuntimeMachine* m : {&translated, &interpreted}) {
            m->memory.protect(DATA + PAGE, PAGE, PROT_R | PROT_W);
            m->memory.write_bytes(DATA + PAGE, data, PAGE);
            m->memory.protect(DATA + PAGE, PAGE, write ? PROT_R : 0);
        }
        translated.load(code); interpreted.load(code);
        for (RuntimeMachine* m : {&translated, &interpreted}) {
            m->cpu.clear_dbt_cache();
            std::memcpy(m->cpu.reg, regs, sizeof regs);
            m->cpu.eflags = flags;
        }
        bool translated_faulted = false, interpreted_faulted = false;
        uint32_t translated_addr = 0, interpreted_addr = 0;
        const uint32_t stop = CODE + uint32_t(code.size() - 1);
        try { translated.cpu.run(stop); } catch (const Fault& f) { translated_faulted = true; translated_addr = f.addr; }
        try { interpreted.cpu.run(stop); } catch (const Fault& f) { interpreted_faulted = true; interpreted_addr = f.addr; }
        if (!translated_faulted || !interpreted_faulted || translated_addr != target || interpreted_addr != target)
            throw std::runtime_error("hot-family operand on an unreadable or read-only page did not fault like the interpreter");
        if (std::memcmp(translated.cpu.reg, interpreted.cpu.reg, sizeof regs) || std::memcmp(translated.cpu.reg, regs, sizeof regs) ||
            ((translated.cpu.eflags ^ interpreted.cpu.eflags) & FLAG_MASK) ||
            (write && std::memcmp(translated.memory.base() + DATA + PAGE, interpreted.memory.base() + DATA + PAGE, PAGE)))
            throw std::runtime_error("hot-family fault changed a register, a flag or memory differently from the interpreter");
        if (form != 4 && ((translated.cpu.eflags ^ flags) & FLAG_MASK))
            throw std::runtime_error("hot-family fault changed a flag before the operand was accessed");
        ++cases;
    }
    std::printf("X86-DBT PASS: CMOVcc, SUB r8, IMUL and SETcc operands on unreadable pages and SETcc/shift operands on read-only pages faulted like the interpreter (%llu cases)\n",
                (unsigned long long)cases);
}

// SETcc and SHL/SHR/SAR by one stored into a PROT_X page take the dispatcher exit and match the interpreter.
static void new_family_store_exit_differential() {
    static RuntimeMachine translated, interpreted;
    std::mt19937 rng(0x4e465853u); uint8_t data[PAGE]; uint64_t cases = 0;
    translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
    static const uint8_t shift_groups[] = {4, 5, 7};
    for (unsigned n = 0; n != 5000; ++n) {
        std::vector<uint8_t> code = (n & 1) ? std::vector<uint8_t>{0x0F, uint8_t(0x90 | (rng() & 15)), 0x03}  // SETcc [EBX]
                                            : std::vector<uint8_t>{0xD1, uint8_t((shift_groups[rng() % 3] << 3) | 3)};  // shift [EBX]
        code.push_back(0xF4);
        const uint32_t ebx = DATA + PAGE + uint32_t(rng() % (PAGE - 4));
        uint32_t regs[8];
        for (uint32_t& r : regs) r = uint32_t(rng());
        regs[EBX] = ebx;
        for (uint8_t& b : data) b = uint8_t(rng());
        const uint32_t flags = uint32_t(2u | (rng() & FLAG_MASK));
        for (RuntimeMachine* m : {&translated, &interpreted}) {
            m->memory.protect(DATA + PAGE, PAGE, PROT_R | PROT_W | PROT_X);
            m->memory.write_bytes(DATA + PAGE, data, PAGE);
        }
        translated.load(code); interpreted.load(code);
        for (RuntimeMachine* m : {&translated, &interpreted}) {
            m->cpu.clear_dbt_cache();
            std::memcpy(m->cpu.reg, regs, sizeof regs);
            m->cpu.eflags = flags;
        }
        const uint32_t stop = CODE + uint32_t(code.size() - 1);
        const uint64_t native_before = translated.cpu.translated_blocks;
        translated.cpu.run(stop); interpreted.cpu.run(stop);
        if (translated.cpu.translated_blocks == native_before)
            throw std::runtime_error("SETcc or shift store to a PROT_X page fell back instead of translating");
        if (std::memcmp(translated.cpu.reg, interpreted.cpu.reg, sizeof regs) ||
            ((translated.cpu.eflags ^ interpreted.cpu.eflags) & FLAG_MASK) ||
            translated.cpu.eip != interpreted.cpu.eip ||
            std::memcmp(translated.memory.base() + DATA + PAGE, interpreted.memory.base() + DATA + PAGE, PAGE))
            throw std::runtime_error("SETcc or shift store to a PROT_X page differed from the interpreter");
        ++cases;
    }
    std::printf("X86-DBT PASS: SETcc and SHL/SHR/SAR stores to PROT_X pages exited to the dispatcher and matched the interpreter (%llu cases)\n",
                (unsigned long long)cases);
}

// Prefixed, segment-overridden and LOCKed forms of the hot families, plus reserved SETcc and shift
// groups, must fall back to the interpreter rather than translate.
static void new_family_fallback_contract() {
    const std::vector<std::vector<uint8_t>> forms = {
        {0x66, 0x0F, 0x40, 0xC1}, {0xF3, 0x0F, 0x41, 0xC1}, {0xF2, 0x0F, 0x4F, 0x00},  // prefixed CMOVcc
        {0x66, 0x0F, 0x90, 0xC0}, {0xF2, 0x0F, 0x94, 0xC0},                            // prefixed SETcc
        {0x66, 0x0F, 0xC8}, {0xF3, 0x0F, 0xC9},                                        // prefixed BSWAP
        {0x66, 0x69, 0xC0, 1, 0, 0, 0}, {0xF3, 0x6B, 0xC0, 1},                         // prefixed IMUL
        {0x66, 0x2A, 0xC1}, {0xF2, 0x2A, 0xC1}, {0xF3, 0x2A, 0xC1},                   // prefixed SUB r8, r/m8
        {0xF3, 0xD1, 0x20}, {0xF2, 0xD1, 0xE0},                                        // F2/F3-prefixed shift by one (66 D1 translates)
        {0x64, 0x0F, 0x40, 0xC1}, {0x65, 0x2A, 0xC1}, {0x2E, 0xD1, 0xE0},              // segment overrides
        {0xF0, 0xD1, 0x20}, {0xF0, 0x2A, 0x00},                                        // LOCK
        {0x0F, 0x90, 0xC8}, {0x0F, 0x9F, 0xD0},                                        // SETcc /1, /2
        {0xD1, 0x00}, {0xD1, 0x08}, {0xD1, 0x18}, {0xD1, 0x30}, {0xD1, 0xF0},                        // reserved shift groups (D1 /6 in both forms)
    };
    for (const auto& code : forms) {
        bool fell_back = false;
        try { (void)dbt::runtime_translate(code, CODE); } catch (const std::runtime_error&) { fell_back = true; }
        if (!fell_back) throw std::runtime_error("prefixed, segment, LOCK or reserved form of a hot family was translated");
    }
    std::printf("X86-DBT PASS: prefixed, segment, LOCK and reserved-group forms of the hot families fell back (%zu forms)\n", forms.size());
}

static void append32(std::vector<uint8_t>& code, uint32_t v) { for (unsigned k = 0; k != 4; ++k) code.push_back(uint8_t(v >> (8 * k))); }
static uint32_t sext8(uint8_t v) { return uint32_t(int32_t(int8_t(v))); }
// Register value with the 16-bit boundaries mixed into the low word.
static uint32_t word_edge_value(std::mt19937& rng) {
    static const uint32_t words[] = {0u, 1u, 0x7fu, 0x80u, 0xffu, 0x7fffu, 0x8000u, 0xffffu, 0xff80u};
    if (rng() & 1) return edge_value(rng);
    return (uint32_t(rng()) & 0xffff0000u) | words[rng() % 9];
}
// ModRM tail addressing `target` as [disp32] or [ebx].
static std::vector<uint8_t> plain_operand(std::mt19937& rng, uint8_t field, uint32_t regs[8], uint32_t target) {
    std::vector<uint8_t> out;
    if (rng() & 1) { out.push_back(uint8_t((field << 3) | 5)); append32(out, target); }
    else { regs[EBX] = target; out.push_back(uint8_t((field << 3) | 3)); }
    return out;
}
// ModRM tail for an FS: operand. fs_base is chosen so that fs_base + address (mod 2^32) is `target`, with the address
// taken from [disp32], [ebx + disp8] or [esp + disp8]; regs are set to match (ESP must already hold its final value).
static std::vector<uint8_t> fs_operand(std::mt19937& rng, uint8_t field, uint32_t regs[8], uint32_t target, uint32_t& fs_base) {
    std::vector<uint8_t> out;
    const uint8_t d8 = uint8_t(rng());
    switch (rng() % 3) {
    case 0: { const uint32_t disp = uint32_t(rng()); out.push_back(uint8_t((field << 3) | 5)); append32(out, disp); fs_base = target - disp; break; }
    case 1: regs[EBX] = uint32_t(rng()); out.push_back(uint8_t(0x40 | (field << 3) | 3)); out.push_back(d8); fs_base = target - (regs[EBX] + sext8(d8)); break;
    default: out.push_back(uint8_t(0x40 | (field << 3) | 4)); out.push_back(0x24); out.push_back(d8); fs_base = target - (regs[ESP] + sext8(d8)); break;
    }
    return out;
}

// 66-prefixed MOV r/m16, r16 / MOV r16, r/m16 / CMP r/m16, r16 / CMP r16, r/m16 / TEST r/m16, r16 / ALU r/m16, imm8 (all
// eight groups) / MOV r/m16, imm16, in register and memory forms with 16-bit edge values and random incoming flags (AF
// included). The upper halves of the 32-bit registers and every flag must match the interpreter.
static void randomized_word_differential() {
    std::mt19937 rng(0x57443136u); uint8_t data[3 * PAGE];
    static const uint8_t opcodes[] = {0x89, 0x8B, 0x39, 0x3B, 0x85, 0x83, 0xC7};
    uint64_t cases[7] = {};
    for (unsigned k = 0; k != 7; ++k) {
        const uint8_t op = opcodes[k];
        for (unsigned n = 0; n != 5000; ++n) {
            uint32_t regs[8];
            for (uint32_t& r : regs) r = word_edge_value(rng);
            for (uint8_t& b : data) b = uint8_t(rng());
            const uint8_t field = op == 0xC7 ? uint8_t(0) : uint8_t(rng() & 7);
            const bool memory = (rng() & 1) != 0;
            const uint8_t rm = uint8_t(rng() & 7);
            std::vector<uint8_t> code = {0x66, op};
            if (memory) { const auto tail = address_bytes(rng, field, regs); code.insert(code.end(), tail.begin(), tail.end()); }
            else code.push_back(uint8_t(0xC0 | (field << 3) | rm));
            uint8_t imm = 0;
            if (op == 0x83) { imm = uint8_t(rng()); code.push_back(imm); }
            if (op == 0xC7) { code.push_back(uint8_t(rng())); code.push_back(uint8_t(rng())); }
            if (!memory && (rng() & 3) == 0) {  // equal low words, so CMP, SUB and XOR reach zero
                const uint32_t other = op == 0x83 ? sext8(imm) : regs[field];
                regs[rm] = (regs[rm] & 0xffff0000u) | (other & 0xffffu);
            }
            runtime_compare(code, 1, rng, regs, uint32_t(2u | (rng() & FLAG_MASK)), data, cases[k]);
        }
    }
    std::printf("X86-DBT PASS: 66-prefixed MOV, CMP, TEST, ALU imm8 and MOV imm16 kept the upper halves and matched the interpreter flags (mov_st=%llu mov_ld=%llu cmp_rm=%llu cmp_r=%llu test=%llu alu=%llu mov_imm=%llu)\n",
                (unsigned long long)cases[0], (unsigned long long)cases[1], (unsigned long long)cases[2], (unsigned long long)cases[3],
                (unsigned long long)cases[4], (unsigned long long)cases[5], (unsigned long long)cases[6]);
}

// FS: MOV eAX, [moffs32] / MOV [moffs32], eAX / MOV [m32], r32 / MOV r32, [m32] / PUSH m32 / POP m32 and PUSH m32 at a
// computed address without a prefix. The FS base wraps modulo 2^32, the operand may be the stack slot itself, and ESP-based
// operands use ESP from before the push or pop.
static void randomized_fs_and_push_differential() {
    std::mt19937 rng(0x46535053u); uint8_t data[3 * PAGE]; uint64_t cases[7] = {};
    static const uint8_t ops[] = {0xA1, 0xA3, 0x89, 0x8B, 0xFF, 0x8F, 0xFF};
    for (unsigned k = 0; k != 7; ++k) {
        for (unsigned n = 0; n != 5000; ++n) {
            uint32_t regs[8];
            for (uint32_t& r : regs) r = edge_value(rng);
            for (uint8_t& b : data) b = uint8_t(rng());
            regs[ESP] = DATA + PAGE + 0x100 + 4 * uint32_t(rng() % 0x1c0);
            uint32_t target = DATA + 4 * uint32_t(rng() % 0x300), fs_base = 0;
            if ((rng() & 7) == 0) target = k == 5 ? regs[ESP] : regs[ESP] - 4;  // the operand is the stack slot itself
            std::vector<uint8_t> code;
            if (k < 2) {
                const uint32_t disp = uint32_t(rng());
                code = {0x64, ops[k]}; append32(code, disp); fs_base = target - disp;
            } else if (k == 6) {
                code = {0xFF}; const auto tail = address_bytes(rng, 6, regs); code.insert(code.end(), tail.begin(), tail.end());
            } else {
                const uint8_t field = k == 4 ? uint8_t(6) : k == 5 ? uint8_t(0) : uint8_t(rng() & 7);
                code = {0x64, ops[k]}; const auto tail = fs_operand(rng, field, regs, target, fs_base);
                code.insert(code.end(), tail.begin(), tail.end());
            }
            runtime_compare(code, 1, rng, regs, uint32_t(2u | (rng() & FLAG_MASK)), data, cases[k], FLAG_MASK, nullptr, nullptr, fs_base);
        }
    }
    std::printf("X86-DBT PASS: FS: A1/A3/89/8B/FF /6/8F /0 and plain PUSH m32 matched the interpreter with a wrapping FS base (a1=%llu a3=%llu mov_st=%llu mov_ld=%llu push_fs=%llu pop_fs=%llu push=%llu)\n",
                (unsigned long long)cases[0], (unsigned long long)cases[1], (unsigned long long)cases[2], (unsigned long long)cases[3],
                (unsigned long long)cases[4], (unsigned long long)cases[5], (unsigned long long)cases[6]);
}

// Runs `code` (ending in HLT) through the translating dispatcher and through the interpreter from the same state.
struct PairRun { bool translated_faulted = false, interpreted_faulted = false; uint32_t translated_addr = 0, interpreted_addr = 0; };
static PairRun run_pair(RuntimeMachine& translated, RuntimeMachine& interpreted, const std::vector<uint8_t>& code,
                        const uint32_t regs[8], uint32_t flags, uint32_t fs_base) {
    translated.load(code); interpreted.load(code);
    for (RuntimeMachine* m : {&translated, &interpreted}) {
        m->cpu.clear_dbt_cache(); m->cpu.dbt_fallbacks.clear();
        std::memcpy(m->cpu.reg, regs, sizeof m->cpu.reg);
        m->cpu.eflags = flags; m->cpu.fs_base = fs_base;
    }
    PairRun run; const uint32_t stop = CODE + uint32_t(code.size() - 1);
    try { translated.cpu.run(stop); } catch (const Fault& f) { run.translated_faulted = true; run.translated_addr = f.addr; }
    try { interpreted.cpu.run(stop); } catch (const Fault& f) { run.interpreted_faulted = true; run.interpreted_addr = f.addr; }
    return run;
}
// Resets the three DATA pages to `data` and then gives page i the protection prot[i].
static void prepare_pages(RuntimeMachine& m, const uint8_t data[3 * PAGE], const uint8_t prot[3]) {
    m.memory.protect(DATA, 3 * PAGE, PROT_R | PROT_W);
    m.memory.write_bytes(DATA, data, 3 * PAGE);
    for (unsigned i = 0; i != 3; ++i) m.memory.protect(DATA + i * PAGE, PAGE, prot[i]);
}
// True when registers, flags or any readable DATA page differ.
static bool pair_state_differs(RuntimeMachine& translated, RuntimeMachine& interpreted, const uint8_t prot[3]) {
    if (std::memcmp(translated.cpu.reg, interpreted.cpu.reg, sizeof translated.cpu.reg) ||
        ((translated.cpu.eflags ^ interpreted.cpu.eflags) & FLAG_MASK)) return true;
    for (unsigned i = 0; i != 3; ++i)
        if ((prot[i] & PROT_R) && std::memcmp(translated.memory.base() + DATA + i * PAGE, interpreted.memory.base() + DATA + i * PAGE, PAGE)) return true;
    return false;
}

// Word and FS: operands on unreadable, read-only and write-only pages, unwritable or unreadable stack slots, and a word
// access that straddles into an unreadable page. The translated run must fault at the interpreter's address with the
// interpreter's registers, flags and memory, and a PUSH whose source faults must leave ESP alone.
static void word_and_fs_fault_differential() {
    static RuntimeMachine translated, interpreted;
    std::mt19937 rng(0x57464654u); uint8_t data[3 * PAGE]; uint64_t cases = 0;
    translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
    static const uint8_t word_reads[] = {0x8B, 0x39, 0x3B, 0x85, 0x83};
    static const uint8_t word_writes[] = {0x89, 0xC7, 0x83};
    for (unsigned n = 0; n != 13000; ++n) {
        const unsigned form = n % 13;
        uint8_t prot[3] = {PROT_R | PROT_W, PROT_R | PROT_W, PROT_R | PROT_W};
        uint32_t regs[8];
        for (uint32_t& r : regs) r = uint32_t(rng());
        regs[ESP] = DATA + 2 * PAGE + 0x100 + 4 * uint32_t(rng() % 0x100);
        const uint32_t initial_esp = regs[ESP];
        const uint32_t target = DATA + PAGE + uint32_t(rng() % (PAGE - 4));  // page 1 is the faulting page
        const uint32_t fine = DATA + 4 * uint32_t(rng() % 0x200);            // an accessible operand in page 0
        uint32_t fs_base = 0;
        std::vector<uint8_t> code;
        auto word = [&](uint8_t op, uint32_t address, bool compare_only = false) {
            const uint8_t field = op == 0xC7 ? uint8_t(0) : op == 0x83 ? uint8_t(compare_only ? 7 : rng() % 7) : uint8_t(rng() & 7);
            code = {0x66, op};
            const auto tail = plain_operand(rng, field, regs, address); code.insert(code.end(), tail.begin(), tail.end());
            if (op == 0x83) code.push_back(uint8_t(rng()));
            if (op == 0xC7) { code.push_back(uint8_t(rng())); code.push_back(uint8_t(rng())); }
        };
        auto fs_moffs = [&](uint8_t op, uint32_t address) {
            const uint32_t disp = uint32_t(rng()); code = {0x64, op}; append32(code, disp); fs_base = address - disp;
        };
        auto fs_rm = [&](uint8_t op, uint8_t field, uint32_t address) {
            code = {0x64, op}; const auto tail = fs_operand(rng, field, regs, address, fs_base);
            code.insert(code.end(), tail.begin(), tail.end());
        };
        switch (form) {
        case 0: prot[1] = 0; word(word_reads[rng() % 5], target, true); break;                                                       // reads, CMP for 83
        case 1: prot[1] = PROT_R; word(word_writes[rng() % 3], target); break;                                                     // writes
        case 2: prot[1] = PROT_W; word(0x83, target); break;                                                                       // RMW on a write-only page
        case 3: prot[1] = 0; if (rng() & 1) fs_moffs(0xA1, target); else fs_rm(0x8B, uint8_t(rng() & 7), target); break;
        case 4: prot[1] = PROT_R; if (rng() & 1) fs_moffs(0xA3, target); else fs_rm(0x89, uint8_t(rng() & 7), target); break;
        case 5: prot[1] = 0; fs_rm(0xFF, 6, target); break;                                                                        // PUSH source unreadable
        case 6: prot[2] = PROT_R; fs_rm(0xFF, 6, fine); break;                                                                     // PUSH stack slot unwritable
        case 7: prot[1] = PROT_R; fs_rm(0x8F, 0, target); break;                                                                   // POP destination read-only
        case 8: prot[2] = 0; fs_rm(0x8F, 0, fine); break;                                                                          // POP stack slot unreadable
        case 9: prot[1] = 0; code = {0xFF}; { const auto tail = plain_operand(rng, 6, regs, target); code.insert(code.end(), tail.begin(), tail.end()); } break;
        case 10: prot[2] = PROT_R; code = {0xFF}; { const auto tail = plain_operand(rng, 6, regs, fine); code.insert(code.end(), tail.begin(), tail.end()); } break;
        case 11: { const bool store = (rng() & 1) != 0; prot[1] = store ? uint8_t(PROT_R) : uint8_t(0); word(store ? 0x89 : 0x8B, DATA + PAGE - 1); } break;  // straddles into page 1
        default: prot[1] = PROT_R; code = {0x8F}; { const auto tail = plain_operand(rng, 0, regs, target); code.insert(code.end(), tail.begin(), tail.end()); } break;  // plain POP m32 into a read-only page
        }
        code.push_back(0xF4);
        for (uint8_t& b : data) b = uint8_t(rng());
        prepare_pages(translated, data, prot); prepare_pages(interpreted, data, prot);
        const uint32_t flags = uint32_t(2u | (rng() & FLAG_MASK));
        const PairRun run = run_pair(translated, interpreted, code, regs, flags, fs_base);
        if (!run.translated_faulted || !run.interpreted_faulted || run.translated_addr != run.interpreted_addr)
            throw std::runtime_error("word or FS: access to an inaccessible page did not fault like the interpreter");
        if (pair_state_differs(translated, interpreted, prot))
            throw std::runtime_error("word or FS: fault left registers, flags or memory different from the interpreter");
        if (form >= 5 && form != 11 && (translated.cpu.reg[ESP] != initial_esp || interpreted.cpu.reg[ESP] != initial_esp))
            throw std::runtime_error("PUSH or POP that faulted moved ESP");
        ++cases;
    }
    std::printf("X86-DBT PASS: word and FS: operands on inaccessible pages faulted like the interpreter, and a faulting PUSH or POP left ESP alone (%llu cases)\n",
                (unsigned long long)cases);
}

// Translated word, FS: and PUSH/POP m32 forms through the dispatcher: no interpreter fallback, same registers, flags, memory
// and EIP, and a store into a PROT_X page leaves the block with the page generation advanced like the interpreter's write.
static void word_and_fs_dispatch_differential() {
    static RuntimeMachine translated, interpreted;
    std::mt19937 rng(0x57464453u); uint8_t data[3 * PAGE]; uint64_t cases = 0, code_stores = 0;
    translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
    for (unsigned n = 0; n != 20000; ++n) {
        const unsigned form = n % 10;
        const bool executable = ((n / 10) & 1) != 0;
        uint8_t prot[3] = {PROT_R | PROT_W, uint8_t(PROT_R | PROT_W | (executable ? PROT_X : 0)), PROT_R | PROT_W};
        uint32_t regs[8];
        for (uint32_t& r : regs) r = word_edge_value(rng);
        const uint32_t target = DATA + PAGE + 4 * uint32_t(rng() % 0x3f0);   // page 1
        const uint32_t fine = DATA + 4 * uint32_t(rng() % 0x200);            // page 0
        regs[ESP] = DATA + PAGE + 0x100 + 4 * uint32_t(rng() % 0x1c0);       // page 1, so a PUSH can store into code
        uint32_t fs_base = 0; bool writes_page1 = true;
        std::vector<uint8_t> code;
        auto fs_rm = [&](uint8_t op, uint8_t field, uint32_t address) {
            code = {0x64, op}; const auto tail = fs_operand(rng, field, regs, address, fs_base);
            code.insert(code.end(), tail.begin(), tail.end());
        };
        switch (form) {
        case 0: {  // 66 89 / C7 / 83 RMW to page 1
            static const uint8_t ops[] = {0x89, 0xC7, 0x83};
            const uint8_t op = ops[rng() % 3]; code = {0x66, op};
            const auto tail = plain_operand(rng, op == 0xC7 ? uint8_t(0) : op == 0x83 ? uint8_t(rng() % 7) : uint8_t(rng() & 7), regs, target);
            code.insert(code.end(), tail.begin(), tail.end());
            if (op == 0x83) code.push_back(uint8_t(rng()));
            if (op == 0xC7) { code.push_back(uint8_t(rng())); code.push_back(uint8_t(rng())); }
            break; }
        case 1: {  // 66 8B / 39 / 3B / 85 / 83 /7 from page 1
            static const uint8_t ops[] = {0x8B, 0x39, 0x3B, 0x85, 0x83};
            const uint8_t op = ops[rng() % 5]; code = {0x66, op}; writes_page1 = false;
            const auto tail = plain_operand(rng, op == 0x83 ? uint8_t(7) : uint8_t(rng() & 7), regs, target);
            code.insert(code.end(), tail.begin(), tail.end());
            if (op == 0x83) code.push_back(uint8_t(rng()));
            break; }
        case 2: { const uint32_t disp = uint32_t(rng()); code = {0x64, 0xA1}; append32(code, disp); fs_base = target - disp; writes_page1 = false; break; }
        case 3: { const uint32_t disp = uint32_t(rng()); code = {0x64, 0xA3}; append32(code, disp); fs_base = target - disp; break; }
        case 4: fs_rm(0x89, uint8_t(rng() & 7), target); break;
        case 5: fs_rm(0x8B, uint8_t(rng() & 7), target); writes_page1 = false; break;
        case 6: fs_rm(0xFF, 6, fine); break;                                          // PUSH fs:[page 0]; the stack is in page 1
        case 7: { code = {0xFF}; const auto tail = plain_operand(rng, 6, regs, fine); code.insert(code.end(), tail.begin(), tail.end()); break; }
        case 8: regs[ESP] = DATA + 2 * PAGE + 0x100 + 4 * uint32_t(rng() % 0x100); fs_rm(0x8F, 0, target); break;  // POP fs:[page 1]
        default: {  // POP [page 1] without a prefix, at a fixed address or through EBX
            regs[ESP] = DATA + 2 * PAGE + 0x100 + 4 * uint32_t(rng() % 0x100); code = {0x8F};
            const auto tail = plain_operand(rng, 0, regs, target); code.insert(code.end(), tail.begin(), tail.end()); break; }
        }
        code.push_back(0xF4);
        for (uint8_t& b : data) b = uint8_t(rng());
        prepare_pages(translated, data, prot); prepare_pages(interpreted, data, prot);
        const uint32_t generation_before = translated.memory.page_generation(DATA + PAGE);
        const uint32_t interpreted_generation_before = interpreted.memory.page_generation(DATA + PAGE);
        const uint64_t native_before = translated.cpu.translated_blocks, interpreted_before = translated.cpu.interpreted_blocks;
        const PairRun run = run_pair(translated, interpreted, code, regs, uint32_t(2u | (rng() & FLAG_MASK)), fs_base);
        if (run.translated_faulted || run.interpreted_faulted)
            throw std::runtime_error("word, FS: or PUSH/POP access to accessible memory faulted");
        if (translated.cpu.translated_blocks == native_before || translated.cpu.interpreted_blocks != interpreted_before ||
            !translated.cpu.dbt_fallbacks.empty())
            throw std::runtime_error("word, FS: or PUSH/POP m32 form fell back to the interpreter instead of translating");
        if (pair_state_differs(translated, interpreted, prot) || translated.cpu.eip != interpreted.cpu.eip)
            throw std::runtime_error("word, FS: or PUSH/POP m32 form differed from the interpreter");
        if (executable && writes_page1) {
            const bool translated_moved = translated.memory.page_generation(DATA + PAGE) != generation_before;
            const bool interpreted_moved = interpreted.memory.page_generation(DATA + PAGE) != interpreted_generation_before;
            if (!translated_moved || !interpreted_moved)
                throw std::runtime_error(std::string("store into a PROT_X page did not advance the page generation (form ") +
                                         std::to_string(form) + (translated_moved ? "" : ", translated") + (interpreted_moved ? "" : ", interpreter") + ")");
            ++code_stores;
        }
        ++cases;
    }
    std::printf("X86-DBT PASS: word, FS: and PUSH/POP m32 forms translated and matched the interpreter, including %llu stores into PROT_X pages (%llu cases)\n",
                (unsigned long long)code_stores, (unsigned long long)cases);
}

// FS: on anything but A1/A3/89/8B/FF /6/8F /0 memory forms, a second prefix, other segments, LOCK, and 66 forms outside the
// translated set must not translate; the fallback key must keep the segment and LOCK prefixes out of the opcode.
static void word_and_fs_fallback_contract() {
    const std::vector<uint8_t> abs4 = {0, 0, 0, 0};
    auto with_tail = [&](std::vector<uint8_t> head) { head.insert(head.end(), abs4.begin(), abs4.end()); return head; };
    const std::vector<std::vector<uint8_t>> forms = {
        {0x64, 0x8B, 0xC0}, {0x64, 0x89, 0xC0}, {0x64, 0xFF, 0xF0}, {0x64, 0x8F, 0xC0},     // FS: register operands
        with_tail({0x64, 0x03, 0x05}), with_tail({0x64, 0x01, 0x05}), with_tail({0x64, 0x3B, 0x05}),   // FS: other ALU
        with_tail({0x64, 0x8D, 0x05}), with_tail({0x64, 0x88, 0x05}), with_tail({0x64, 0x8A, 0x05}),   // FS: LEA, byte MOV
        with_tail({0x64, 0xA0}), with_tail({0x64, 0xA2}),                                               // FS: byte moffs
        with_tail({0x64, 0xFF, 0x15}), with_tail({0x64, 0xFF, 0x25}), with_tail({0x64, 0xFF, 0x05}),   // FS: call, jmp, inc
        with_tail({0x64, 0x8F, 0x0D}), with_tail({0x64, 0x0F, 0xB6, 0x05}), with_tail({0x64, 0x0F, 0x40, 0x05}),
        with_tail({0x64, 0x66, 0x8B, 0x05}), with_tail({0x66, 0x64, 0x8B, 0x05}), with_tail({0x64, 0x64, 0x8B, 0x05}),  // stacked prefixes
        with_tail({0x65, 0x8B, 0x05}), with_tail({0x65, 0xA1}), with_tail({0x65, 0xFF, 0x35}), with_tail({0x65, 0x89, 0x05}),  // GS:
        {0xF0, 0x01, 0x08}, with_tail({0xF0, 0x89, 0x05}), {0xF0, 0xFF, 0x30}, with_tail({0xF0, 0x64, 0xA1}),  // LOCK
        {0x66, 0xC7, 0x08, 1, 0}, {0x66, 0xC7, 0x48, 0x04, 1, 0},                                       // C7 /1
        {0x66, 0x8D, 0x00}, {0x66, 0xFF, 0x30}, {0x66, 0x8F, 0x00},                                     // LEA r16, push/pop word
        {0x66, 0xF7, 0xD0}, with_tail({0x66, 0xA1}),                                                    // NOT r/m16, moffs16
        {0xF3, 0x89, 0xC0}, {0xF2, 0x8B, 0xC0}, {0xF3, 0xC7, 0xC0, 1, 0, 0, 0}, {0xF2, 0x83, 0xC0, 1},  // F2/F3 on the same opcodes
    };
    for (const auto& code : forms) {
        bool fell_back = false;
        try { (void)dbt::runtime_translate(code, CODE); } catch (const std::runtime_error&) { fell_back = true; }
        if (!fell_back) throw std::runtime_error("FS:, GS:, LOCK or unsupported 66 form was translated instead of falling back");
    }
    static RuntimeMachine m;
    const std::pair<std::vector<uint8_t>, const char*> keys[] = {
        {with_tail({0x64, 0xFF, 0x15}), "prefix=64 opcode=00ff /2 reason=r"}, {with_tail({0x65, 0x8B, 0x05}), "prefix=65 opcode=008b /0 reason=r"},
        {{0xF0, 0x01, 0x08}, "prefix=f0 opcode=0001 /1 reason=r"}, {with_tail({0x64, 0xA1}), "prefix=64 opcode=00a1 reason=r"},
        {with_tail({0x66, 0x89, 0x05}), "prefix=66 opcode=0089 /0 reason=r"}, {{0xF3, 0x0F, 0xAF, 0xC8}, "prefix=f3 opcode=0faf /1 reason=r"},
        {{0x66, 0xF0, 0x64, 0x01, 0x08}, "prefix=66f064 opcode=0001 /1 reason=r"},  // stacked prefixes keep their order
        {{0x64, 0x65, 0x8F, 0x00}, "prefix=6465 opcode=008f /0 reason=r"},
        {{0x2E, 0x3E, 0x67, 0x66, 0x89, 0x00}, "prefix=2e3e6766 opcode=0089 /0 reason=r"}, {{0x36, 0x26, 0x8B, 0x00}, "prefix=3626 opcode=008b /0 reason=r"},
        {with_tail({0x8B, 0x05}), "opcode=008b /0 reason=r"}, {{0x0F, 0xAF, 0xC0}, "opcode=0faf /0 reason=r"}, {{0x90}, "opcode=0090 reason=r"},  // unprefixed
    };
    for (const auto& entry : keys) {
        m.load(entry.first);
        const std::string key = m.cpu.dbt_fallback_key(CODE, "r");
        if (key != entry.second) throw std::runtime_error("fallback key for a segment or LOCK prefixed instruction was " + key);
    }
    // End to end: the dispatcher records the same key and still executes the instruction.
    RuntimeMachine& run = m;
    run.cpu.dbt_enabled = true; run.cpu.clear_dbt_cache(); run.cpu.dbt_fallbacks.clear();
    std::vector<uint8_t> program = {0x65, 0x8B, 0x05}; append32(program, DATA);   // mov eax, gs:[DATA]  (GS base is 0)
    program.insert(program.end(), {0xF0, 0x01, 0x08, 0xF4});                      // lock add [eax], ecx
    run.load(program);
    uint8_t pointer[4]; for (unsigned k = 0; k != 4; ++k) pointer[k] = uint8_t((DATA + 0x100) >> (8 * k));
    run.memory.write_bytes(DATA, pointer, 4);
    const uint8_t zero[4] = {}; run.memory.write_bytes(DATA + 0x100, zero, 4);
    run.cpu.reg[ECX] = 0x1234; run.cpu.run(CODE + uint32_t(program.size() - 1));
    if (run.cpu.dbt_fallbacks["prefix=65 opcode=008b /0 reason=unsupported DBT opcode"] != 1 ||
        run.cpu.dbt_fallbacks["prefix=f0 opcode=0001 /1 reason=unsupported DBT opcode"] != 1 || run.memory.r32(DATA + 0x100) != 0x1234u)
        throw std::runtime_error("dispatcher did not record and interpret the GS: and LOCK fallbacks");
    std::printf("X86-DBT PASS: FS:, GS:, LOCK, stacked-prefix and unsupported 66 forms fell back (%zu forms), and the fallback key names the real opcode\n", forms.size());
}

// Sweep #9: JMP/CALL r/m32 (register, memory and ESP-relative targets), 66 90, 0F 1F /0, CDQ, TEST AL imm8, OR/ADD r8 r/m8,
// MUL r/m32, MOVQ m64 xmm and MOVDQU against the interpreter with random incoming flags (AF included), 5000 cases per form.
static void randomized_sweep9_differential() {
    std::mt19937 rng(0x53393044u); uint8_t data[3 * PAGE];
    enum : unsigned { JMP_REG, JMP_MEM, CALL_REG, CALL_MEM, CALL_ESP, NOP66, NOP0F_REG, NOP0F_MEM, CDQ, TEST_AL, OR8, ADD8,
                      MUL_REG, MUL_MEM, MOVQ, MOVDQU_REG, MOVDQU_MEM, FORMS };
    uint64_t cases[FORMS] = {};
    for (unsigned form = 0; form != FORMS; ++form) {
        for (unsigned n = 0; n != 5000; ++n) {
            uint32_t regs[8], xmm[8][4];
            for (uint32_t& r : regs) r = (rng() & 1) ? edge_value(rng) : uint32_t(rng());
            for (auto& row : xmm) for (uint32_t& r : row) r = uint32_t(rng());
            for (uint8_t& b : data) b = uint8_t(rng());
            regs[ESP] = DATA + PAGE + 0x100 + 4 * uint32_t(rng() % 0x100);  // the stack and [esp+disp] stay inside page 1
            std::vector<uint8_t> code; bool vector_form = false;
            auto reg_form = [&](uint8_t field, unsigned rm_mask) { code.push_back(uint8_t(0xC0 | (field << 3) | (rng() & rm_mask))); };
            auto mem_form = [&](uint8_t field) { const auto tail = address_bytes(rng, field, regs); code.insert(code.end(), tail.begin(), tail.end()); };
            switch (form) {
            case JMP_REG: code = {0xFF}; reg_form(4, 7); break;
            case JMP_MEM: code = {0xFF}; mem_form(4); break;
            case CALL_REG: code = {0xFF}; reg_form(2, 7); break;
            case CALL_MEM: code = {0xFF}; mem_form(2); break;
            case CALL_ESP:  // [esp], [esp+disp8], [esp+disp32] and [esp-4], the slot the call overwrites: the target is read before ESP moves
                switch (rng() % 4) {
                case 0: code = {0xFF, 0x14, 0x24}; break;
                case 1: code = {0xFF, 0x54, 0x24, uint8_t(rng())}; break;
                case 2: code = {0xFF, 0x94, 0x24}; append32(code, uint32_t(int32_t(rng() % 0x300) - 0x100)); break;
                default: code = {0xFF, 0x54, 0x24, 0xFC}; break;
                }
                break;
            case NOP66: code = {0x66, 0x90}; break;
            case NOP0F_REG: code = {0x0F, 0x1F}; reg_form(0, 7); break;
            case NOP0F_MEM:  // the operand is never read, so wild addresses must not fault
                switch (rng() % 4) {
                case 0: code = {0x0F, 0x1F}; mem_form(0); break;
                case 1: code = {0x0F, 0x1F, 0x05}; append32(code, uint32_t(rng())); break;
                case 2: code = {0x0F, 0x1F, 0x84, 0x00}; append32(code, uint32_t(rng())); break;
                default: code = {0x0F, 0x1F, 0x44, 0x00, 0x00}; break;
                }
                break;
            case CDQ: code = {0x99}; break;
            case TEST_AL: code = {0xA8, uint8_t(rng())}; break;
            case OR8: case ADD8: {
                code = {uint8_t(form == OR8 ? 0x0A : 0x02)};
                const uint8_t field = uint8_t(rng() & 3);  // AL..BL only
                if (rng() & 1) reg_form(field, 3); else mem_form(field);
                break; }
            case MUL_REG: code = {0xF7}; reg_form(4, 7); break;
            case MUL_MEM: code = {0xF7}; mem_form(4); break;
            case MOVQ: code = {0x66, 0x0F, 0xD6}; mem_form(uint8_t(rng() & 7)); vector_form = true; break;
            case MOVDQU_REG: code = {0xF3, 0x0F, 0x7F}; reg_form(uint8_t(rng() & 7), 7); vector_form = true; break;
            default: code = {0xF3, 0x0F, 0x7F}; mem_form(uint8_t(rng() & 7)); vector_form = true; break;  // any alignment, page straddles included
            }
            runtime_compare(code, 1, rng, regs, uint32_t(2u | (rng() & FLAG_MASK)), data, cases[form], FLAG_MASK, vector_form ? xmm : nullptr);
        }
    }
    std::printf("X86-DBT PASS: JMP/CALL r/m32, 66 90, 0F 1F /0, CDQ, TEST AL imm8, OR/ADD r8, MUL r/m32, MOVQ m64 and MOVDQU matched the interpreter "
                "(jmp=%llu/%llu call=%llu/%llu/%llu nop=%llu/%llu/%llu cdq=%llu test=%llu or8=%llu add8=%llu mul=%llu/%llu movq=%llu movdqu=%llu/%llu)\n",
                (unsigned long long)cases[JMP_REG], (unsigned long long)cases[JMP_MEM], (unsigned long long)cases[CALL_REG],
                (unsigned long long)cases[CALL_MEM], (unsigned long long)cases[CALL_ESP], (unsigned long long)cases[NOP66],
                (unsigned long long)cases[NOP0F_REG], (unsigned long long)cases[NOP0F_MEM], (unsigned long long)cases[CDQ],
                (unsigned long long)cases[TEST_AL], (unsigned long long)cases[OR8], (unsigned long long)cases[ADD8],
                (unsigned long long)cases[MUL_REG], (unsigned long long)cases[MUL_MEM], (unsigned long long)cases[MOVQ],
                (unsigned long long)cases[MOVDQU_REG], (unsigned long long)cases[MOVDQU_MEM]);
}

// FF /4 and FF /2 end the block with exit_opcode 0xFF and never fall back, and a repeated target is found through
// dbt_inline_cache. Each loop runs the indirect transfer four times: JMP and CALL, register and memory source.
static void indirect_branch_dispatch_contract() {
    static RuntimeMachine translated, interpreted;
    translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
    const uint32_t entry = CODE + 0x40;
    for (unsigned form = 0; form != 4; ++form) {  // jmp eax, call eax, jmp [ebx], call [ebx]
        const bool call = (form & 1) != 0, memory = (form & 2) != 0;
        std::vector<uint8_t> code(0x44, 0xCC);
        size_t at = 0;
        auto emit = [&](std::initializer_list<uint8_t> bytes) { for (uint8_t b : bytes) code[at++] = b; };
        emit({uint8_t(memory ? 0xBB : 0xB8)}); { std::vector<uint8_t> imm; append32(imm, memory ? DATA : entry); emit({imm[0], imm[1], imm[2], imm[3]}); }
        const uint8_t modrm = uint8_t((call ? 0x10 : 0x20) | (memory ? 3 : 0xC0));  // FF /2 or /4 on [ebx] or eax
        emit({0xFF, modrm});
        uint32_t stop;
        if (call) { emit({0x49, 0x75, 0xF6, 0xF4}); stop = CODE + 0xA; code[0x40] = 0xC3; }  // return point: dec ecx; jnz CODE; hlt, and entry is RET
        else { code[0x40] = 0x49; code[0x41] = 0x75; code[0x42] = 0xBD; code[0x43] = 0xF4; stop = CODE + 0x43; }  // entry: dec ecx; jnz CODE; hlt
        for (RuntimeMachine* m : {&translated, &interpreted}) {
            m->load(code); m->cpu.clear_dbt_cache(); m->cpu.dbt_fallbacks.clear();
            m->cpu.reg[ECX] = 4; m->cpu.reg[ESP] = DATA + 0x800;
            uint8_t pointer[4]; for (unsigned k = 0; k != 4; ++k) pointer[k] = uint8_t(entry >> (8 * k));
            m->memory.write_bytes(DATA, pointer, 4);
        }
        const uint64_t interpreted_before = translated.cpu.interpreted_blocks;
        translated.cpu.run(stop); interpreted.cpu.run(stop);
        if (translated.cpu.eip != stop || interpreted.cpu.eip != stop || std::memcmp(translated.cpu.reg, interpreted.cpu.reg, sizeof translated.cpu.reg) ||
            translated.cpu.reg[ECX] != 0 || translated.cpu.reg[ESP] != DATA + 0x800)
            throw std::runtime_error("indirect JMP/CALL loop differed from the interpreter");
        if (!translated.cpu.dbt_fallbacks.empty() || translated.cpu.interpreted_blocks != interpreted_before)
            throw std::runtime_error("FF /4 or FF /2 fell back to the interpreter instead of translating");
        const auto head = translated.cpu.dbt_cache.find(CODE);
        if (head == translated.cpu.dbt_cache.end() || head->second.exit_opcode != 0xFF || head->second.interpreter_boundary)
            throw std::runtime_error("FF /4 or FF /2 did not end its block with exit_opcode 0xFF");
        const auto target = translated.cpu.dbt_cache.find(entry);
        const dbt::RuntimeBlock* cached = translated.cpu.dbt_inline_cache[entry & 3];
        if (target == translated.cpu.dbt_cache.end() || cached != &target->second)
            throw std::runtime_error("the indirect target was not found through dbt_inline_cache");
    }
    std::printf("X86-DBT PASS: FF /4 and FF /2, register and memory source, translated without fallback and hit dbt_inline_cache\n");
}

// An unreadable JMP/CALL source, an unwritable CALL stack slot, read-only, straddling and unmapped MOVQ/MOVDQU stores, and an
// unreadable OR/ADD r8, MUL source must fault like the interpreter with no state change, and a faulting CALL must leave ESP alone.
static void sweep9_fault_differential() {
    static RuntimeMachine translated, interpreted;
    std::mt19937 rng(0x53394641u); uint8_t data[3 * PAGE]; uint64_t cases = 0;
    translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
    for (unsigned n = 0; n != 12000; ++n) {
        const unsigned form = n % 12;
        uint8_t prot[3] = {PROT_R | PROT_W, PROT_R | PROT_W, PROT_R | PROT_W};
        uint32_t regs[8], xmm[8][4];
        for (uint32_t& r : regs) r = uint32_t(rng());
        for (auto& row : xmm) for (uint32_t& r : row) r = uint32_t(rng());
        regs[ESP] = DATA + 2 * PAGE + 0x100 + 4 * uint32_t(rng() % 0x100);  // the stack is page 2
        const uint32_t target = DATA + PAGE + uint32_t(rng() % (PAGE - 16));  // page 1 is the faulting page
        const uint32_t fine = DATA + 4 * uint32_t(rng() % 0x200);             // an accessible dword in page 0
        const uint8_t xmm_field = uint8_t(rng() & 7), byte_field = uint8_t(rng() & 3);
        uint32_t expected = 0;  // the interpreter's fault address when it is a plain access
        std::vector<uint8_t> code;
        auto operand = [&](std::vector<uint8_t> head, uint8_t field, uint32_t address) {
            code = std::move(head); const auto tail = plain_operand(rng, field, regs, address); code.insert(code.end(), tail.begin(), tail.end());
        };
        switch (form) {
        case 0: prot[1] = 0; operand({0xFF}, 4, target); expected = target; break;                          // JMP source unreadable
        case 1: prot[1] = 0; operand({0xFF}, 2, target); expected = target; break;                          // CALL source unreadable
        case 2: prot[2] = PROT_R; operand({0xFF}, 2, fine); expected = regs[ESP] - 4; break;                // CALL stack slot unwritable
        case 3: prot[1] = 0; regs[ESP] = DATA + 2 * PAGE + 0x10; code = {0xFF, 0x54, 0x24, 0xC0}; expected = regs[ESP] - 0x40; break;  // CALL [esp-0x40], stack slot writable
        case 4: prot[1] = PROT_R; operand({0x66, 0x0F, 0xD6}, xmm_field, target); expected = target; break;  // MOVQ to a read-only page
        case 5: prot[1] = PROT_R; operand({0x66, 0x0F, 0xD6}, xmm_field, DATA + PAGE - 4); break;           // MOVQ straddling into it
        case 6: { const uint32_t address = DATA + 3 * PAGE + uint32_t(rng() % (PAGE - 16)); operand({0x66, 0x0F, 0xD6}, xmm_field, address); expected = address; break; }  // unmapped
        case 7: prot[1] = PROT_R; operand({0xF3, 0x0F, 0x7F}, xmm_field, target); expected = target; break;  // MOVDQU to a read-only page
        case 8: prot[1] = PROT_R; operand({0xF3, 0x0F, 0x7F}, xmm_field, DATA + PAGE - 8); break;           // MOVDQU straddling into it
        case 9: { const uint32_t address = DATA + 3 * PAGE + uint32_t(rng() % (PAGE - 16)); operand({0xF3, 0x0F, 0x7F}, xmm_field, address); expected = address; break; }  // unmapped
        case 10: prot[1] = 0; operand({rng() & 1 ? uint8_t(0x0A) : uint8_t(0x02)}, byte_field, target); expected = target; break;  // OR/ADD r8, unreadable m8
        default: prot[1] = 0; operand({0xF7}, 4, target); expected = target; break;                          // MUL unreadable m32
        }
        code.push_back(0xF4);
        const uint32_t initial_esp = regs[ESP];
        for (uint8_t& b : data) b = uint8_t(rng());
        prepare_pages(translated, data, prot); prepare_pages(interpreted, data, prot);
        for (RuntimeMachine* m : {&translated, &interpreted}) std::memcpy(m->cpu.xmm.r, xmm, sizeof xmm);
        const PairRun run = run_pair(translated, interpreted, code, regs, uint32_t(2u | (rng() & FLAG_MASK)), 0);
        if (!run.translated_faulted || !run.interpreted_faulted || run.translated_addr != run.interpreted_addr ||
            (expected && run.translated_addr != expected))
            throw std::runtime_error("sweep 9: access to an inaccessible page did not fault like the interpreter (form " + std::to_string(form) + ")");
        if (pair_state_differs(translated, interpreted, prot) ||
            std::memcmp(translated.cpu.xmm.r, interpreted.cpu.xmm.r, sizeof xmm) || std::memcmp(translated.cpu.xmm.r, xmm, sizeof xmm))
            throw std::runtime_error("sweep 9: fault left registers, flags, XMM or memory different from the interpreter (form " + std::to_string(form) + ")");
        if (form < 4 && (translated.cpu.reg[ESP] != initial_esp || interpreted.cpu.reg[ESP] != initial_esp))
            throw std::runtime_error("a faulting CALL or JMP moved ESP");
        if (form != 5 && form != 8)
            for (unsigned i = 0; i != 3; ++i)
                if ((prot[i] & PROT_R) && std::memcmp(translated.memory.base() + DATA + i * PAGE, data + i * PAGE, PAGE))
                    throw std::runtime_error("sweep 9: a faulting instruction modified memory");
        ++cases;
    }
    std::printf("X86-DBT PASS: unreadable JMP/CALL sources, unwritable CALL stacks, read-only, straddling and unmapped MOVQ/MOVDQU stores and unreadable OR/ADD/MUL sources faulted like the interpreter, and ESP stayed put (%llu cases)\n",
                (unsigned long long)cases);
}

// CALL r/m32, MOVQ m64 and MOVDQU m128 through the dispatcher: no interpreter fallback, the interpreter's registers, flags, XMM,
// memory and EIP, and a store into a PROT_X page advances that page's generation like the interpreter's write.
static void sweep9_dispatch_differential() {
    static RuntimeMachine translated, interpreted;
    std::mt19937 rng(0x53394453u); uint8_t data[3 * PAGE]; uint64_t cases = 0, code_stores = 0;
    translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
    for (unsigned n = 0; n != 15000; ++n) {
        const unsigned form = n % 5;  // 0 CALL reg, 1 CALL [mem], 2 CALL [esp+disp8], 3 MOVQ m64, 4 MOVDQU m128
        const bool executable = ((n / 5) & 1) != 0;
        uint8_t prot[3] = {PROT_R | PROT_W, uint8_t(PROT_R | PROT_W | (executable ? PROT_X : 0)), PROT_R | PROT_W};
        uint32_t regs[8], xmm[8][4];
        for (uint32_t& r : regs) r = word_edge_value(rng);
        for (auto& row : xmm) for (uint32_t& r : row) r = uint32_t(rng());
        for (uint8_t& b : data) b = uint8_t(rng());
        regs[ESP] = DATA + PAGE + 0x100 + 4 * uint32_t(rng() % 0x1c0);        // page 1, so a CALL can store into code
        const uint32_t target = DATA + PAGE + uint32_t(rng() % (PAGE - 16));  // store target in page 1, any alignment
        const uint32_t fine = DATA + 4 * uint32_t(rng() % 0x200);             // CALL source in page 0
        const uint8_t xmm_field = uint8_t(rng() & 7), d8 = uint8_t(rng());
        static const uint8_t call_regs[] = {0, 1, 2, 3, 5, 6, 7};              // not ESP: its value is no code address
        const uint8_t call_reg = call_regs[rng() % 7];
        std::vector<uint8_t> code;
        auto operand = [&](std::vector<uint8_t> head, uint8_t field, uint32_t address) {
            code = std::move(head); const auto tail = plain_operand(rng, field, regs, address); code.insert(code.end(), tail.begin(), tail.end());
        };
        switch (form) {
        case 0: code = {0xFF, uint8_t(0xD0 | call_reg)}; break;
        case 1: operand({0xFF}, 2, fine); break;
        case 2: code = {0xFF, 0x54, 0x24, d8}; break;
        case 3: operand({0x66, 0x0F, 0xD6}, xmm_field, target); break;
        default: operand({0xF3, 0x0F, 0x7F}, xmm_field, target); break;
        }
        code.push_back(0xF4);
        const uint32_t stop = CODE + uint32_t(code.size() - 1);  // every CALL lands on the HLT
        if (form == 0) regs[call_reg] = stop;
        else if (form == 1) std::memcpy(data + (fine - DATA), &stop, 4);
        else if (form == 2) std::memcpy(data + (regs[ESP] + sext8(d8) - DATA), &stop, 4);
        prepare_pages(translated, data, prot); prepare_pages(interpreted, data, prot);
        for (RuntimeMachine* m : {&translated, &interpreted}) std::memcpy(m->cpu.xmm.r, xmm, sizeof xmm);
        const uint32_t generation_before = translated.memory.page_generation(DATA + PAGE);
        const uint32_t interpreted_generation_before = interpreted.memory.page_generation(DATA + PAGE);
        const uint64_t native_before = translated.cpu.translated_blocks, interpreted_before = translated.cpu.interpreted_blocks;
        const PairRun run = run_pair(translated, interpreted, code, regs, uint32_t(2u | (rng() & FLAG_MASK)), 0);
        if (run.translated_faulted || run.interpreted_faulted) throw std::runtime_error("sweep 9: access to accessible memory faulted");
        if (translated.cpu.translated_blocks == native_before || translated.cpu.interpreted_blocks != interpreted_before ||
            !translated.cpu.dbt_fallbacks.empty())
            throw std::runtime_error("sweep 9: CALL, MOVQ or MOVDQU fell back to the interpreter instead of translating (form " + std::to_string(form) + ")");
        if (pair_state_differs(translated, interpreted, prot) || translated.cpu.eip != interpreted.cpu.eip ||
            std::memcmp(translated.cpu.xmm.r, interpreted.cpu.xmm.r, sizeof xmm))
            throw std::runtime_error("sweep 9: CALL, MOVQ or MOVDQU differed from the interpreter (form " + std::to_string(form) + ")");
        if (executable) {
            const bool translated_moved = translated.memory.page_generation(DATA + PAGE) != generation_before;
            const bool interpreted_moved = interpreted.memory.page_generation(DATA + PAGE) != interpreted_generation_before;
            if (!translated_moved || !interpreted_moved)
                throw std::runtime_error(std::string("store into a PROT_X page did not advance the page generation (form ") +
                                         std::to_string(form) + (translated_moved ? "" : ", translated") + (interpreted_moved ? "" : ", interpreter") + ")");
            ++code_stores;
        }
        ++cases;
    }
    std::printf("X86-DBT PASS: CALL r/m32, MOVQ m64 and MOVDQU m128 translated and matched the interpreter, including %llu stores into PROT_X pages (%llu cases)\n",
                (unsigned long long)code_stores, (unsigned long long)cases);
}

// Prefixed, segment-overridden, LOCKed, far and register-only forms of the Sweep #9 opcodes must fall back to the interpreter.
static void sweep9_fallback_contract() {
    const std::vector<std::vector<uint8_t>> forms = {
        {0x66, 0xFF, 0xE0}, {0x66, 0xFF, 0xD0}, {0x66, 0xFF, 0x20}, {0x66, 0xFF, 0x10}, {0xF2, 0xFF, 0xE0}, {0xF3, 0xFF, 0xD0},  // 66/F2/F3 JMP, CALL
        {0x64, 0xFF, 0x20}, {0x64, 0xFF, 0x10}, {0x65, 0xFF, 0x20}, {0x65, 0xFF, 0x10}, {0xF0, 0xFF, 0x20},                   // FS:, GS:, LOCK
        {0xFF, 0x18}, {0xFF, 0x28}, {0xFF, 0xD8}, {0xFF, 0xF8},                                                              // FF /3, /5, /7: far transfers and a reserved group
        {0xF3, 0x90}, {0xF2, 0x90}, {0x64, 0x90}, {0x65, 0x90}, {0xF0, 0x90},                                                // PAUSE and other prefixed NOPs
        {0xF3, 0x0F, 0x1F, 0x00}, {0xF2, 0x0F, 0x1F, 0x00}, {0x64, 0x0F, 0x1F, 0x00}, {0x0F, 0x1F, 0x08}, {0x0F, 0x1F, 0xF8},  // 0F 1F (66 0F 1F /0 is a NOP chain now)
        {0x66, 0x99}, {0xF3, 0x99}, {0xF2, 0x99}, {0x64, 0x99}, {0x65, 0x99},                                                // CWD and prefixed CDQ
        {0x66, 0xA8, 0x01}, {0xF3, 0xA8, 0x01}, {0x64, 0xA8, 0x01},                                                          // prefixed TEST AL
        {0x66, 0x0A, 0xC1}, {0x66, 0x02, 0xC1}, {0xF3, 0x0A, 0xC1}, {0xF2, 0x02, 0xC1}, {0x64, 0x0A, 0x00}, {0xF0, 0x0A, 0x00}, {0xF0, 0x02, 0x00},  // prefixed OR/ADD r8
        {0x66, 0xF7, 0xE0}, {0xF3, 0xF7, 0xE0}, {0xF2, 0xF7, 0x20}, {0x64, 0xF7, 0x20}, {0xF0, 0xF7, 0x20},  // prefixed MUL
        {0x66, 0x0F, 0xD6, 0xC1}, {0xF2, 0x0F, 0xD6, 0x00}, {0xF3, 0x0F, 0xD6, 0x00}, {0x0F, 0xD6, 0x00},  // MOVQ register form, wrong prefix
        {0x66, 0x64, 0x0F, 0xD6, 0x00}, {0xF0, 0x66, 0x0F, 0xD6, 0x00},                                                     // stacked prefixes on MOVQ
        {0xF2, 0x0F, 0x7F, 0x00}, {0x64, 0xF3, 0x0F, 0x7F, 0x00}, {0xF3, 0x66, 0x0F, 0x7F, 0x00}, {0xF3, 0x64, 0x0F, 0x7F, 0x00}, {0xF0, 0xF3, 0x0F, 0x7F, 0x00},  // MOVDQU prefixes
    };
    for (size_t i = 0; i != forms.size(); ++i) {
        bool fell_back = false;
        try { (void)dbt::runtime_translate(forms[i], CODE); } catch (const std::runtime_error&) { fell_back = true; }
        if (!fell_back) throw std::runtime_error("sweep 9: prefixed, segment, LOCK, far or register-only form " + std::to_string(i) + " was translated");
    }
    // End to end: CWD (66 99) is interpreted and still correct.
    static RuntimeMachine m;
    m.cpu.dbt_enabled = true; m.cpu.clear_dbt_cache(); m.cpu.dbt_fallbacks.clear();
    m.load({0x66, 0x99, 0xF4}); m.cpu.reg[EAX] = 0x00008000u; m.cpu.reg[EDX] = 0x12340000u;
    m.cpu.run(CODE + 2);
    if (m.cpu.reg[EDX] != 0x1234ffffu || m.cpu.dbt_fallbacks.empty())
        throw std::runtime_error("66 99 was not interpreted as CWD");
    std::printf("X86-DBT PASS: prefixed, segment, LOCK, far and register-only forms of the Sweep #9 opcodes fell back (%zu forms)\n", forms.size());
}

// ---- Sweep #10: AH..BH, ALU AL imm8, one-operand MUL/IMUL, SHLD/SHRD r/m32 r32 CL and F3 0F 7E ----

// Registers whose bytes sit on byte edges, so carries, overflows and signs show in the low and the high byte alike.
static uint32_t byte_edge_reg(std::mt19937& rng) {
    static const uint8_t edges[] = {0x00, 0x01, 0x7f, 0x80, 0xff, 0x0f, 0x10, 0xf0};
    uint32_t v = 0;
    for (unsigned k = 0; k != 4; ++k) v |= uint32_t((rng() % 3) ? edges[rng() % 8] : uint8_t(rng())) << (8 * k);
    return v;
}
// Guest byte register 0..7 = AL CL DL BL AH CH DH BH of a register file.
static uint8_t guest_byte(const uint32_t regs[8], unsigned field) { return field < 4 ? uint8_t(regs[field]) : uint8_t(regs[field - 4] >> 8); }
static void set_guest_byte(uint32_t regs[8], unsigned field, uint8_t v) {
    if (field < 4) regs[field] = (regs[field] & ~0xffu) | v;
    else regs[field - 4] = (regs[field - 4] & ~0xff00u) | (uint32_t(v) << 8);
}

// Every AL..BH x AL..BH pair of every two-operand byte form with a register operand, EBX included (guest BH has no host
// register), against the interpreter: all 32 bits of all registers and every flag, with AF in the incoming flags.
static void high_byte_pair_differential() {
    std::mt19937 rng(0x48493130u); uint8_t data[3 * PAGE] = {}; uint64_t cases = 0;
    static const uint8_t ops[] = {0x88, 0x8A, 0x86, 0x84, 0x38, 0x3A, 0x32, 0x1A, 0x2A, 0x0A, 0x02};
    for (uint8_t op : ops)
        for (unsigned rf = 0; rf != 8; ++rf)
            for (unsigned mf = 0; mf != 8; ++mf)
                for (unsigned n = 0; n != 16; ++n) {
                    uint32_t regs[8];
                    for (uint32_t& r : regs) r = byte_edge_reg(rng);
                    runtime_compare({op, uint8_t(0xC0 | (rf << 3) | mf)}, 1, rng, regs, 2u | (rng() & FLAG_MASK), data, cases);
                }
    std::printf("X86-DBT PASS: MOV, XCHG, TEST, CMP, XOR, SBB, SUB, OR and ADD on every AL..BH x AL..BH pair matched the interpreter (%llu cases)\n",
                (unsigned long long)cases);
}

// Immediate and single-operand byte forms on every byte register, plus ADD..CMP AL imm8: MOV r8 imm8 (B0..B7, C6 /0), the eight
// 80 /r groups, FE /0 /1, F6 /0 /2 /3 /4 /5 and all sixteen SETcc, with 32-bit registers and flags compared in full.
static void high_byte_immediate_differential() {
    std::mt19937 rng(0x48494D4Du); uint8_t data[3 * PAGE] = {}; uint64_t cases = 0, al_cases = 0;
    for (unsigned rm = 0; rm != 8; ++rm) {
        for (unsigned n = 0; n != 24; ++n) {
            uint32_t regs[8];
            auto run = [&](const std::vector<uint8_t>& code) {
                for (uint32_t& r : regs) r = byte_edge_reg(rng);
                runtime_compare(code, 1, rng, regs, 2u | (rng() & FLAG_MASK), data, cases);
            };
            const uint8_t imm = uint8_t((rng() & 1) ? uint8_t(rng()) : uint8_t(0x7f + (rng() & 3)));
            run({uint8_t(0xB0 + rm), imm});
            run({0xC6, uint8_t(0xC0 | rm), imm});
            for (unsigned g = 0; g != 8; ++g) run({0x80, uint8_t(0xC0 | (g << 3) | rm), imm});
            for (unsigned g = 0; g != 2; ++g) run({0xFE, uint8_t(0xC0 | (g << 3) | rm)});
            run({0xF6, uint8_t(0xC0 | rm), imm});
            for (unsigned g : {2u, 3u, 4u, 5u}) run({0xF6, uint8_t(0xC0 | (g << 3) | rm)});
            for (unsigned cc = 0; cc != 16; ++cc) run({0x0F, uint8_t(0x90 | cc), uint8_t(0xC0 | rm)});
        }
    }
    for (unsigned op = 0x04; op <= 0x3C; op += 8) {  // ADD OR ADC SBB AND SUB XOR CMP AL, imm8
        for (unsigned n = 0; n != 600; ++n) {
            uint32_t regs[8];
            for (uint32_t& r : regs) r = byte_edge_reg(rng);
            runtime_compare({uint8_t(op), uint8_t((rng() & 1) ? uint8_t(rng()) : uint8_t(0x7f + (rng() & 3)))}, 1, rng, regs,
                            2u | (rng() & FLAG_MASK), data, al_cases);
        }
    }
    std::printf("X86-DBT PASS: MOV r8 imm8, 80 /0../7, FE /0 /1, F6 /0 /2../5 and SETcc on AL..BH and ADD..CMP AL imm8 matched the interpreter (%llu + %llu cases)\n",
                (unsigned long long)cases, (unsigned long long)al_cases);
}

// Byte and one-operand multiply forms with a memory operand (any alignment, page straddles included), and the register and
// memory forms of IMUL r/m32 against MUL r/m32, whose flags (only CF and OF change) are the point of the exercise.
static void sweep10_memory_differential() {
    std::mt19937 rng(0x53313042u); uint8_t data[3 * PAGE]; uint64_t cases = 0;
    static const uint8_t ops[] = {0x88, 0x8A, 0x86, 0x84, 0x38, 0x3A, 0x32, 0x1A, 0x2A, 0x0A, 0x02};
    auto fresh = [&](uint32_t regs[8]) {
        for (unsigned i = 0; i != 8; ++i) regs[i] = byte_edge_reg(rng);
        for (uint8_t& b : data) b = uint8_t((rng() & 1) ? uint8_t(rng()) : uint8_t(0x80));
    };
    for (uint8_t op : ops)
        for (unsigned rf = 0; rf != 8; ++rf)
            for (unsigned n = 0; n != 40; ++n) {
                uint32_t regs[8]; fresh(regs);
                std::vector<uint8_t> code = {op};
                const auto tail = address_bytes(rng, uint8_t(rf), regs); code.insert(code.end(), tail.begin(), tail.end());
                runtime_compare(code, 1, rng, regs, 2u | (rng() & FLAG_MASK), data, cases);
            }
    for (unsigned n = 0; n != 6000; ++n) {
        uint32_t regs[8]; fresh(regs);
        regs[EAX] = (rng() & 1) ? edge_value(rng) : byte_edge_reg(rng); regs[EDX] = edge_value(rng);
        const uint8_t opcode = (n & 1) ? 0xF7 : 0xF6, group = (n & 2) ? 5 : 4;
        std::vector<uint8_t> code = {opcode};
        if (opcode == 0xF7 && (n & 4)) code.push_back(uint8_t(0xC0 | (group << 3) | (rng() & 7)));
        else { const auto tail = address_bytes(rng, group, regs); code.insert(code.end(), tail.begin(), tail.end()); }
        runtime_compare(code, 1, rng, regs, 2u | (rng() & FLAG_MASK), data, cases);
    }
    for (unsigned n = 0; n != 4000; ++n) {  // F7 /4 and F7 /5 on registers, with products around the 32-bit overflow edge
        uint32_t regs[8]; fresh(regs);
        regs[EAX] = edge_value(rng); for (unsigned i = 1; i != 8; ++i) if (rng() & 1) regs[i] = edge_value(rng);
        runtime_compare({0xF7, uint8_t(0xC0 | ((4 + (n & 1)) << 3) | (rng() & 7))}, 1, rng, regs, 2u | (rng() & FLAG_MASK), data, cases);
    }
    std::printf("X86-DBT PASS: byte forms with a memory operand and AH..BH, MUL/IMUL r/m8 and MUL/IMUL r/m32 matched the interpreter (%llu cases)\n",
                (unsigned long long)cases);
}

// SHLD/SHRD r/m32, r32, CL: counts 0, 1, 2, 16, 31 and random with the upper bits of ECX set, register and memory destinations,
// every source register, with random incoming flags (a zero count must leave them all alone, AF and OF included).
static void shld_shrd_differential() {
    std::mt19937 rng(0x53484C44u); uint8_t data[3 * PAGE]; uint64_t cases = 0, zero_counts = 0;
    static const uint32_t counts[] = {0, 1, 2, 3, 8, 15, 16, 17, 30, 31};
    for (unsigned n = 0; n != 16000; ++n) {
        uint32_t regs[8];
        for (uint32_t& r : regs) r = edge_value(rng);
        for (uint8_t& b : data) b = uint8_t(rng());
        const uint32_t count = (rng() & 3) ? counts[rng() % 10] : uint32_t(rng() % 32);
        const uint8_t op2 = (n & 1) ? 0xAD : 0xA5, field = uint8_t(rng() & 7);
        std::vector<uint8_t> code = {0x0F, op2};
        if (rng() & 1) {
            uint8_t rm = uint8_t(rng() & 7); if (rm == ECX) rm = EDX;  // an ECX destination stays with the interpreter
            code.push_back(uint8_t(0xC0 | (field << 3) | rm));
        } else {
            const auto tail = plain_operand(rng, field, regs, DATA + uint32_t(rng() % (3 * PAGE - 8))); code.insert(code.end(), tail.begin(), tail.end());
        }
        regs[ECX] = (regs[ECX] & ~31u) | count;  // the source may be ECX itself, which is then the count register too
        if ((regs[ECX] & 31u) == 0) ++zero_counts;
        runtime_compare(code, 1, rng, regs, 2u | (rng() & FLAG_MASK), data, cases);
    }
    if (!zero_counts) throw std::runtime_error("SHLD/SHRD test never drew a zero count");
    std::printf("X86-DBT PASS: SHLD/SHRD r/m32, r32, CL matched the interpreter in every flag, zero counts included (%llu cases, %llu with a zero count)\n",
                (unsigned long long)cases, (unsigned long long)zero_counts);
}

// F3 0F 7E: MOVQ xmm, xmm/m64 from a register or any memory alignment; the upper 64 bits of the destination must be cleared.
static void movq_load_differential() {
    std::mt19937 rng(0x4D515137u); uint8_t data[3 * PAGE]; uint64_t cases = 0;
    for (unsigned n = 0; n != 8000; ++n) {
        uint32_t regs[8], xmm[8][4];
        for (uint32_t& r : regs) r = uint32_t(rng());
        for (auto& row : xmm) for (uint32_t& r : row) r = uint32_t(rng());
        for (uint8_t& b : data) b = uint8_t(rng());
        const uint8_t dst = uint8_t(rng() & 7);
        std::vector<uint8_t> code = {0xF3, 0x0F, 0x7E};
        if (rng() & 1) code.push_back(uint8_t(0xC0 | (dst << 3) | (rng() & 7)));
        else { const auto tail = address_bytes(rng, dst, regs); code.insert(code.end(), tail.begin(), tail.end()); }
        runtime_compare(code, 1, rng, regs, 2u | (rng() & FLAG_MASK), data, cases, FLAG_MASK, xmm);
    }
    std::printf("X86-DBT PASS: F3 0F 7E MOVQ xmm, xmm/m64 matched the interpreter, register and memory forms (%llu cases)\n", (unsigned long long)cases);
}

// Random blocks of two to eight instructions drawn from the new families, so staged AH..BH accesses meet each other, the flags
// they must not touch and absolute memory operands inside one translated block.
static void randomized_sweep10_blocks() {
    std::mt19937 rng(0x53313042u + 1); uint8_t data[3 * PAGE]; uint64_t cases = 0;
    for (unsigned n = 0; n != 9000; ++n) {
        uint32_t regs[8];
        for (uint32_t& r : regs) r = byte_edge_reg(rng);
        for (uint8_t& b : data) b = uint8_t(rng());
        const unsigned count = 2 + rng() % 7;
        std::vector<uint8_t> code;
        for (unsigned i = 0; i != count; ++i) {
            const unsigned rf = rng() & 7, mf = rng() & 7;
            const uint8_t modrm = uint8_t(0xC0 | (rf << 3) | mf);
            switch (rng() % 14) {
            case 0: code.push_back(uint8_t(0x88 + 2 * (rng() & 1))); code.push_back(modrm); break;
            case 1: code.push_back(0x86); code.push_back(modrm); break;
            case 2: { static const uint8_t alu[] = {0x84, 0x38, 0x3A, 0x32, 0x1A, 0x2A, 0x0A, 0x02}; code.push_back(alu[rng() % 8]); code.push_back(modrm); break; }
            case 3: code.push_back(uint8_t(0xB0 + (rng() & 7))); code.push_back(uint8_t(rng())); break;
            case 4: code.push_back(0xC6); code.push_back(uint8_t(0xC0 | mf)); code.push_back(uint8_t(rng())); break;
            case 5: code.push_back(0x80); code.push_back(uint8_t(0xC0 | ((rng() & 7) << 3) | mf)); code.push_back(uint8_t(rng())); break;
            case 6: code.push_back(0xFE); code.push_back(uint8_t(0xC0 | ((rng() & 1) << 3) | mf)); break;
            case 7: { const unsigned g = (rng() & 1) ? 0u : 2u + (rng() & 1); code.push_back(0xF6); code.push_back(uint8_t(0xC0 | (g << 3) | mf)); if (!g) code.push_back(uint8_t(rng())); break; }
            case 8: code.push_back(0xF6); code.push_back(uint8_t(0xC0 | ((4 + (rng() & 1)) << 3) | mf)); break;
            case 9: code.push_back(0x0F); code.push_back(uint8_t(0x90 + (rng() & 15))); code.push_back(uint8_t(0xC0 | mf)); break;
            case 10: code.push_back(uint8_t(0x04 + 8 * (rng() & 7))); code.push_back(uint8_t(rng())); break;
            case 11: code.push_back(0xF7); code.push_back(uint8_t(0xE8 | mf)); break;
            case 12: { unsigned dm = rng() & 7; if (dm == ECX) dm = EDX; code.push_back(0x0F); code.push_back((rng() & 1) ? 0xAD : 0xA5); code.push_back(uint8_t(0xC0 | (rf << 3) | dm)); break; }
            default: {  // MOV/XCHG with an absolute dword-aligned-or-not operand
                static const uint8_t mem_ops[] = {0x88, 0x8A, 0x86};
                code.push_back(mem_ops[rng() % 3]); code.push_back(uint8_t((rf << 3) | 5)); append32(code, DATA + uint32_t(rng() % (3 * PAGE - 8)));
                break;
            }
            }
        }
        runtime_compare(code, count, rng, regs, 2u | (rng() & FLAG_MASK), data, cases);
    }
    std::printf("X86-DBT PASS: random blocks mixing AH..BH, AL imm8 ALU, MUL/IMUL, SHLD/SHRD and absolute byte moves matched the interpreter (%llu blocks)\n",
                (unsigned long long)cases);
}

// MOV, XCHG and SETcc leave EFLAGS alone, and every AH..BH write changes exactly its own byte. Checked against a byte-level
// model rather than the interpreter, with all 32 bits of every register and every incoming flag combination.
static void high_byte_moves_keep_flags_and_upper_bits() {
    static RuntimeMachine machine;
    std::mt19937 rng(0x48464C47u); uint64_t cases = 0;
    auto run = [&](const std::vector<uint8_t>& code, const uint32_t regs[8], uint32_t flags, uint32_t out[8]) {
        dbt::RuntimeState state;
        std::memcpy(state.reg, regs, sizeof state.reg);
        state.eip = CODE; state.eflags = flags; state.memory = machine.memory.base();
        dbt::Executable executable(dbt::runtime_translate(code, CODE));
        executable(state);
        if ((state.eflags ^ flags) & FLAG_MASK) throw std::runtime_error("a byte MOV, XCHG or SETcc changed EFLAGS");
        std::memcpy(out, state.reg, sizeof state.reg);
    };
    auto expect = [&](const uint32_t out[8], const uint32_t want[8], const char* what) {
        if (std::memcmp(out, want, 8 * sizeof(uint32_t))) throw std::runtime_error(std::string(what) + " changed more than its byte or the wrong byte");
        ++cases;
    };
    for (unsigned rf = 0; rf != 8; ++rf) {
        for (unsigned mf = 0; mf != 8; ++mf) {
            for (unsigned n = 0; n != 6; ++n) {
                uint32_t regs[8], out[8], want[8];
                for (uint32_t& r : regs) r = uint32_t(rng());
                const uint32_t flags = 2u | (rng() & FLAG_MASK);
                const uint8_t modrm = uint8_t(0xC0 | (rf << 3) | mf);
                std::memcpy(want, regs, sizeof want); set_guest_byte(want, mf, guest_byte(regs, rf));   // MOV r/m8, r8
                run({0x88, modrm}, regs, flags, out); expect(out, want, "MOV r/m8, r8");
                std::memcpy(want, regs, sizeof want); set_guest_byte(want, rf, guest_byte(regs, mf));   // MOV r8, r/m8
                run({0x8A, modrm}, regs, flags, out); expect(out, want, "MOV r8, r/m8");
                std::memcpy(want, regs, sizeof want);                                                    // XCHG r/m8, r8
                { const uint8_t a = guest_byte(regs, mf), b = guest_byte(regs, rf); set_guest_byte(want, mf, b); set_guest_byte(want, rf, a); }
                run({0x86, modrm}, regs, flags, out); expect(out, want, "XCHG r/m8, r8");
            }
        }
        for (unsigned n = 0; n != 24; ++n) {
            uint32_t regs[8], out[8], want[8];
            for (uint32_t& r : regs) r = uint32_t(rng());
            const uint32_t flags = 2u | (rng() & FLAG_MASK); const uint8_t imm = uint8_t(rng());
            std::memcpy(want, regs, sizeof want); set_guest_byte(want, rf, imm);
            run({uint8_t(0xB0 + rf), imm}, regs, flags, out); expect(out, want, "MOV r8, imm8");
            run({0xC6, uint8_t(0xC0 | rf), imm}, regs, flags, out); expect(out, want, "MOV r/m8, imm8");
            const unsigned cc = rng() & 15; std::memcpy(want, regs, sizeof want); set_guest_byte(want, rf, jcc_taken(cc, flags) ? 1 : 0);
            run({0x0F, uint8_t(0x90 | cc), uint8_t(0xC0 | rf)}, regs, flags, out); expect(out, want, "SETcc");
        }
    }
    std::printf("X86-DBT PASS: AH..BH MOV, XCHG and SETcc kept EFLAGS and changed only their own byte (%llu cases)\n", (unsigned long long)cases);
}

// Faults on the new forms must match the interpreter: address, registers (the AH..BH being written included), flags, XMM and
// memory. Unreadable, write-only, read-only, straddling and unmapped operands; SHLD/SHRD use a nonzero count because a zero count
// touches no memory at all.
static void sweep10_fault_differential() {
    static RuntimeMachine translated, interpreted;
    std::mt19937 rng(0x53313046u); uint8_t data[3 * PAGE]; uint64_t cases = 0;
    translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
    static const uint8_t reads[] = {0x8A, 0x3A, 0x38, 0x84, 0x32, 0x1A, 0x2A, 0x0A, 0x02};
    for (unsigned n = 0; n != 16000; ++n) {
        const unsigned form = n % 16;
        uint8_t prot[3] = {PROT_R | PROT_W, PROT_R | PROT_W, PROT_R | PROT_W};
        uint32_t regs[8], xmm[8][4];
        for (uint32_t& r : regs) r = byte_edge_reg(rng);
        for (auto& row : xmm) for (uint32_t& r : row) r = uint32_t(rng());
        regs[ESP] = DATA + 2 * PAGE + 0x100;
        const uint32_t count = 1 + uint32_t(rng() % 31);
        const uint32_t target = DATA + PAGE + uint32_t(rng() % (PAGE - 16));  // page 1 is the faulting page
        const uint8_t high = uint8_t(4 + rng() % 4), any = uint8_t(rng() & 7), xmm_field = uint8_t(rng() & 7);
        uint32_t expected = 0;
        std::vector<uint8_t> code;
        auto operand = [&](std::vector<uint8_t> head, uint8_t field, uint32_t address) {
            code = std::move(head); const auto tail = plain_operand(rng, field, regs, address); code.insert(code.end(), tail.begin(), tail.end());
            regs[ECX] = (regs[ECX] & ~31u) | count;
        };
        switch (form) {
        case 0: prot[1] = 0; operand({reads[rng() % 9]}, high, target); expected = target; break;                         // AH..BH, unreadable m8
        case 1: prot[1] = 0; operand({0xF6}, uint8_t(4 + (rng() & 1)), target); expected = target; break;                 // MUL/IMUL m8
        case 2: prot[1] = 0; operand({0xF7}, 5, target); expected = target; break;                                        // IMUL m32
        case 3: prot[1] = 0; operand({0xF3, 0x0F, 0x7E}, xmm_field, target); expected = target; break;                    // MOVQ load
        case 4: prot[1] = 0; operand({0x0F, (rng() & 1) ? uint8_t(0xAD) : uint8_t(0xA5)}, any, target); expected = target; break;  // SHLD/SHRD unreadable
        case 5: prot[1] = PROT_R; operand({0x88}, high, target); expected = target; break;                                // MOV m8, AH..BH to read-only
        case 6: prot[1] = PROT_R; operand({0x86}, high, target); expected = target; break;                                // XCHG m8, AH..BH to read-only
        case 7: prot[1] = PROT_R; operand({0x0F, (rng() & 1) ? uint8_t(0xAD) : uint8_t(0xA5)}, any, target); expected = target; break;  // SHLD/SHRD read-only
        case 8: prot[1] = PROT_W; operand({0x0F, (rng() & 1) ? uint8_t(0xAD) : uint8_t(0xA5)}, any, target); expected = target; break;  // SHLD/SHRD write-only
        case 9: prot[1] = 0; operand({0xF3, 0x0F, 0x7E}, xmm_field, DATA + PAGE - 4); break;                              // MOVQ straddling into it
        case 10: { const uint32_t address = DATA + 3 * PAGE + uint32_t(rng() % (PAGE - 16)); operand({0x8A}, high, address); expected = address; break; }  // unmapped
        case 11: prot[1] = PROT_R; operand({0x86}, 7, target); expected = target; break;                                  // XCHG m8, BH
        case 12: prot[1] = PROT_R; operand({0x88}, 7, target); expected = target; break;                                  // MOV m8, BH
        case 13: prot[1] = 0; operand({0x8A}, 7, target); expected = target; break;                                       // MOV BH, m8
        case 14: prot[1] = 0; operand({0x38}, 7, target); expected = target; break;                                       // CMP m8, BH
        default: prot[1] = 0; operand({0xF3, 0x0F, 0x7E}, uint8_t(6 + (rng() & 1)), target); expected = target; break;    // MOVQ into XMM6/7
        }
        code.push_back(0xF4);
        for (uint8_t& b : data) b = uint8_t(rng());
        prepare_pages(translated, data, prot); prepare_pages(interpreted, data, prot);
        for (RuntimeMachine* m : {&translated, &interpreted}) std::memcpy(m->cpu.xmm.r, xmm, sizeof xmm);
        const uint32_t flags = 2u | (rng() & FLAG_MASK);
        const PairRun run = run_pair(translated, interpreted, code, regs, flags, 0);
        if (!run.translated_faulted || !run.interpreted_faulted || run.translated_addr != run.interpreted_addr ||
            (expected && run.translated_addr != expected))
            throw std::runtime_error("sweep 10: access to an inaccessible page did not fault like the interpreter (form " + std::to_string(form) + ")");
        if (pair_state_differs(translated, interpreted, prot) || std::memcmp(translated.cpu.xmm.r, interpreted.cpu.xmm.r, sizeof xmm))
            throw std::runtime_error("sweep 10: fault left registers, flags, XMM or memory different from the interpreter (form " + std::to_string(form) + ")");
        // The faulting instruction is atomic: no register (the AH..BH being written included), flag or readable byte moved. The one
        // exception is SHLD/SHRD to a read-only page (form 7): the interpreter updates the flags before its store faults, and the
        // block hands the instruction to it, so the state is the interpreter's (compared above) rather than the original flags.
        if (std::memcmp(translated.cpu.reg, regs, sizeof regs) || (form != 7 && ((translated.cpu.eflags ^ flags) & FLAG_MASK)) ||
            std::memcmp(translated.cpu.xmm.r, xmm, sizeof xmm))
            throw std::runtime_error("sweep 10: a faulting instruction changed a register, a flag or XMM (form " + std::to_string(form) + ")");
        for (unsigned i = 0; i != 3; ++i)
            if ((prot[i] & PROT_R) && std::memcmp(translated.memory.base() + DATA + i * PAGE, data + i * PAGE, PAGE))
                throw std::runtime_error("sweep 10: a faulting instruction modified memory (form " + std::to_string(form) + ")");
        ++cases;
    }
    std::printf("X86-DBT PASS: unreadable, write-only, read-only, straddling and unmapped operands of AH..BH byte forms, MUL/IMUL, SHLD/SHRD and MOVQ faulted like the interpreter and changed nothing (%llu cases)\n",
                (unsigned long long)cases);
}

// A zero SHLD/SHRD count touches neither memory nor flags in the interpreter, so an unreadable or read-only destination does not
// fault there; the translated block must reach the same state (it hands the instruction to the interpreter when the check fails).
static void shld_zero_count_touches_nothing() {
    static RuntimeMachine translated, interpreted;
    std::mt19937 rng(0x5A455243u); uint8_t data[3 * PAGE]; uint64_t cases = 0;
    translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
    for (unsigned n = 0; n != 2000; ++n) {
        const uint8_t prot_choice[] = {0, PROT_R, PROT_W, PROT_R | PROT_W};
        uint8_t prot[3] = {PROT_R | PROT_W, prot_choice[n % 4], PROT_R | PROT_W};
        uint32_t regs[8];
        for (uint32_t& r : regs) r = uint32_t(rng());
        std::vector<uint8_t> code = {0x0F, (n & 1) ? uint8_t(0xAD) : uint8_t(0xA5)};
        const auto tail = plain_operand(rng, uint8_t(rng() & 7), regs, DATA + PAGE + uint32_t(rng() % (PAGE - 8))); code.insert(code.end(), tail.begin(), tail.end());
        regs[ECX] = uint32_t(rng()) & ~31u;
        code.push_back(0xF4);
        for (uint8_t& b : data) b = uint8_t(rng());
        prepare_pages(translated, data, prot); prepare_pages(interpreted, data, prot);
        const uint32_t flags = 2u | (rng() & FLAG_MASK);
        const PairRun run = run_pair(translated, interpreted, code, regs, flags, 0);
        if (run.translated_faulted || run.interpreted_faulted || pair_state_differs(translated, interpreted, prot) ||
            std::memcmp(translated.cpu.reg, regs, sizeof regs) || ((translated.cpu.eflags ^ flags) & FLAG_MASK))
            throw std::runtime_error("a zero SHLD/SHRD count faulted or changed state");
        ++cases;
    }
    std::printf("X86-DBT PASS: a zero SHLD/SHRD count left registers, flags and memory alone on every page protection (%llu cases)\n", (unsigned long long)cases);
}

// The new families through the dispatcher: no interpreter fallback, the interpreter's registers, flags, XMM, memory and EIP, and a
// store into a PROT_X page advances that page's generation exactly as the interpreter's write does (and a load never does).
static void sweep10_dispatch_differential() {
    static RuntimeMachine translated, interpreted;
    std::mt19937 rng(0x53313044u); uint8_t data[3 * PAGE]; uint64_t cases = 0, code_stores = 0;
    translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
    for (unsigned n = 0; n != 16000; ++n) {
        const unsigned form = n % 8;  // 0 MOV m8,AH..BH, 1 XCHG m8,AH..BH, 2 SHLD m32, 3 SHRD m32, 4 MOV AH..BH,m8, 5 MOVQ load, 6 MUL/IMUL m8, 7 IMUL m32
        const bool executable = ((n / 8) & 1) != 0;
        uint8_t prot[3] = {PROT_R | PROT_W, uint8_t(PROT_R | PROT_W | (executable ? PROT_X : 0)), PROT_R | PROT_W};
        uint32_t regs[8], xmm[8][4];
        for (uint32_t& r : regs) r = byte_edge_reg(rng);
        for (auto& row : xmm) for (uint32_t& r : row) r = uint32_t(rng());
        for (uint8_t& b : data) b = uint8_t(rng());
        const uint32_t target = DATA + PAGE + uint32_t(rng() % (PAGE - 16));  // any alignment, in the PROT_X candidate page
        const uint8_t high = uint8_t(4 + rng() % 4), any = uint8_t(rng() & 7), xmm_field = uint8_t(rng() & 7);
        std::vector<uint8_t> code;
        auto operand = [&](std::vector<uint8_t> head, uint8_t field) {
            code = std::move(head); const auto tail = plain_operand(rng, field, regs, target); code.insert(code.end(), tail.begin(), tail.end());
            regs[ECX] = (regs[ECX] & ~31u) | (1 + uint32_t(rng() % 31));
        };
        switch (form) {
        case 0: operand({0x88}, high); break;
        case 1: operand({0x86}, high); break;
        case 2: operand({0x0F, 0xA5}, any); break;
        case 3: operand({0x0F, 0xAD}, any); break;
        case 4: operand({0x8A}, high); break;
        case 5: operand({0xF3, 0x0F, 0x7E}, xmm_field); break;
        case 6: operand({0xF6}, uint8_t(4 + (rng() & 1))); break;
        default: operand({0xF7}, 5); break;
        }
        code.push_back(0xF4);
        prepare_pages(translated, data, prot); prepare_pages(interpreted, data, prot);
        for (RuntimeMachine* m : {&translated, &interpreted}) std::memcpy(m->cpu.xmm.r, xmm, sizeof xmm);
        const uint32_t generation_before = translated.memory.page_generation(DATA + PAGE);
        const uint32_t interpreted_generation_before = interpreted.memory.page_generation(DATA + PAGE);
        const uint64_t native_before = translated.cpu.translated_blocks, interpreted_before = translated.cpu.interpreted_blocks;
        const PairRun run = run_pair(translated, interpreted, code, regs, uint32_t(2u | (rng() & FLAG_MASK)), 0);
        if (run.translated_faulted || run.interpreted_faulted) throw std::runtime_error("sweep 10: access to accessible memory faulted");
        if (translated.cpu.translated_blocks == native_before || translated.cpu.interpreted_blocks != interpreted_before ||
            !translated.cpu.dbt_fallbacks.empty())
            throw std::runtime_error("sweep 10: a new family fell back to the interpreter instead of translating (form " + std::to_string(form) + ")");
        if (pair_state_differs(translated, interpreted, prot) || translated.cpu.eip != interpreted.cpu.eip ||
            std::memcmp(translated.cpu.xmm.r, interpreted.cpu.xmm.r, sizeof xmm))
            throw std::runtime_error("sweep 10: a new family differed from the interpreter (form " + std::to_string(form) + ")");
        const bool stores = form < 4;
        const bool translated_moved = translated.memory.page_generation(DATA + PAGE) != generation_before;
        const bool interpreted_moved = interpreted.memory.page_generation(DATA + PAGE) != interpreted_generation_before;
        // The interpreter's write moves the generation of every page it stores to; a translated store must move it for a PROT_X page,
        // where a stale block has to be retired (an absolute operand moves it on any page, as before). Neither moves it for a load.
        if ((stores && executable && !translated_moved) || (!stores && translated_moved) || interpreted_moved != stores) {
            std::string bytes; char hex[4];
            for (uint8_t b : code) { std::snprintf(hex, sizeof hex, " %02x", b); bytes += hex; }
            throw std::runtime_error(std::string("page generation moved wrongly (form ") + std::to_string(form) + (executable ? ", executable" : ", plain") +
                                     (translated_moved ? ", translated moved" : ", translated still") + (interpreted_moved ? ", interpreter moved" : ", interpreter still") + "), code:" + bytes);
        }
        if (stores && executable) ++code_stores;
        ++cases;
    }
    std::printf("X86-DBT PASS: AH..BH stores and loads, SHLD/SHRD, MOVQ, MUL/IMUL translated and matched the interpreter, including %llu stores into PROT_X pages (%llu cases)\n",
                (unsigned long long)code_stores, (unsigned long long)cases);
}

// Prefixed, segment-overridden, LOCKed and reserved forms of the Sweep #10 opcodes fall back; the forms that moved to the
// translator (AH..BH, ALU AL imm8, one-operand MUL/IMUL, SHLD/SHRD CL, F3 0F 7E) now translate, the ECX-destination SHLD excepted.
static void sweep10_fallback_contract() {
    const std::vector<std::vector<uint8_t>> falls = {
        {0x66, 0x04, 0x01}, {0x66, 0x0C, 0x01}, {0xF3, 0x14, 0x01}, {0xF2, 0x1C, 0x01}, {0x64, 0x24, 0x01}, {0xF0, 0x34, 0x01}, {0x65, 0x3C, 0x01},  // prefixed ALU AL imm8
        {0x66, 0x88, 0xE0}, {0xF2, 0x8A, 0xC4}, {0xF3, 0x86, 0xFF}, {0xF0, 0x84, 0xE4}, {0x64, 0x8A, 0xE0}, {0x65, 0x88, 0x27},  // prefixed MOV/XCHG/TEST with AH..BH
        {0x66, 0x38, 0xE0}, {0xF2, 0x3A, 0xC4}, {0x66, 0x32, 0xE0}, {0xF3, 0x0A, 0xC7}, {0xF0, 0x02, 0xE0},                    // prefixed CMP/XOR/OR/ADD with AH..BH
        {0x66, 0xB4, 0x01}, {0xF3, 0xB7, 0x01}, {0x64, 0xB5, 0x01}, {0x66, 0xC6, 0xC4, 0x01}, {0xF2, 0xC6, 0xC7, 0x01},        // prefixed MOV AH..BH, imm8
        {0x66, 0x80, 0xC4, 0x01}, {0xF3, 0xFE, 0xC7}, {0x66, 0xF6, 0xE4}, {0xF2, 0xF6, 0xEF}, {0x64, 0xF6, 0x25, 0, 0, 0, 0}, // prefixed 80/FE/F6
        {0x66, 0x0F, 0x94, 0xC4}, {0xF2, 0x0F, 0x9F, 0xC7},                                                                    // prefixed SETcc AH..BH
        {0x66, 0xF7, 0xE8}, {0xF3, 0xF7, 0xE8}, {0xF2, 0xF7, 0x28}, {0x64, 0xF7, 0x28}, {0xF0, 0xF7, 0x28},                   // prefixed IMUL r/m32
        {0xF6, 0xF0}, {0xF6, 0xF8}, {0xF6, 0x30}, {0xF6, 0x38},                                                                // DIV/IDIV r/m8 stay interpreted (IDIV r/m32 translates now)
        {0x66, 0x0F, 0xA5, 0xC2}, {0xF3, 0x0F, 0xAD, 0xC2}, {0xF2, 0x0F, 0xA5, 0x00}, {0x64, 0x0F, 0xAD, 0x00}, {0xF0, 0x0F, 0xA5, 0x00},  // prefixed SHLD/SHRD
        {0x66, 0x0F, 0xA4, 0xC2, 0x01}, {0x66, 0x0F, 0xAC, 0x00, 0x01}, {0xF3, 0x0F, 0xA4, 0xC2, 0x01},                         // prefixed SHLD/SHRD imm8
        {0x0F, 0xA5, 0xD1}, {0x0F, 0xAD, 0xC9}, {0x0F, 0xA5, 0xC1}, {0x0F, 0xAD, 0xF9},                                       // SHLD/SHRD with an ECX destination
        {0xF2, 0x0F, 0x7E, 0xC1}, {0xF2, 0x0F, 0x7E, 0x00}, {0x66, 0xF3, 0x0F, 0x7E, 0xC1}, {0xF3, 0x66, 0x0F, 0x7E, 0xC1},   // MOVQ prefixes
        {0x64, 0xF3, 0x0F, 0x7E, 0x00}, {0xF3, 0x64, 0x0F, 0x7E, 0x00}, {0xF0, 0xF3, 0x0F, 0x7E, 0x00}, {0xF3, 0xF3, 0x0F, 0x7E, 0xC1},
        {0xF3, 0x0F, 0x7E},                                                                                                    // truncated
    };
    for (size_t i = 0; i != falls.size(); ++i) {
        bool fell_back = false;
        try { (void)dbt::runtime_translate(falls[i], CODE); } catch (const std::runtime_error&) { fell_back = true; }
        if (!fell_back) throw std::runtime_error("sweep 10: prefixed, reserved, imm8 or ECX-destination form " + std::to_string(i) + " was translated");
    }
    const std::vector<std::vector<uint8_t>> translates = {
        {0x04, 0x01}, {0x0C, 0x01}, {0x14, 0x01}, {0x1C, 0x01}, {0x24, 0x01}, {0x34, 0x01},
        {0x88, 0xE0}, {0x8A, 0xC4}, {0x86, 0xFF}, {0x84, 0xE4}, {0x38, 0xC4}, {0x3A, 0xE0}, {0x32, 0xE0}, {0x1A, 0xC4}, {0x2A, 0xE4}, {0x0A, 0xFF}, {0x02, 0x20},
        {0xB4, 0x01}, {0xB7, 0x01}, {0xC6, 0xC4, 0x01}, {0xC6, 0xC7, 0x01}, {0x80, 0xC4, 0x01}, {0x80, 0xFF, 0x01}, {0xFE, 0xC7}, {0xFE, 0xCC},
        {0xF6, 0xE4}, {0xF6, 0xEF}, {0xF6, 0xE3}, {0xF6, 0x2B}, {0xF7, 0xE8}, {0xF7, 0x2B}, {0xF6, 0xDC}, {0xF6, 0xD7}, {0xF6, 0xC7, 0x01},
        {0x0F, 0x94, 0xC4}, {0x0F, 0x9F, 0xC7}, {0x0F, 0xA5, 0xC2}, {0x0F, 0xAD, 0xC2}, {0x0F, 0xA5, 0x03}, {0x0F, 0xAD, 0x05, 0, 0, 0, 0},
        {0xF3, 0x0F, 0x7E, 0xC1}, {0xF3, 0x0F, 0x7E, 0x00}, {0x66, 0x0F, 0x7E, 0xC1},
    };
    for (size_t i = 0; i != translates.size(); ++i)
        try { (void)dbt::runtime_translate(translates[i], CODE); }
        catch (const std::runtime_error& e) { throw std::runtime_error("sweep 10: supported form " + std::to_string(i) + " did not translate: " + e.what()); }
    // End to end: the ECX-destination SHLD and a prefixed AH move are interpreted and still correct.
    static RuntimeMachine m;
    m.cpu.dbt_enabled = true; m.cpu.clear_dbt_cache(); m.cpu.dbt_fallbacks.clear();
    m.load({0x0F, 0xA5, 0xC1, 0x66, 0x88, 0xE0, 0xF4}); m.cpu.reg[EAX] = 0xA5000000u; m.cpu.reg[ECX] = 0x00000104u;
    m.cpu.run(CODE + 6);
    if (m.cpu.reg[ECX] != 0x0000104Au || m.cpu.reg[EAX] != 0xA5000000u || m.cpu.dbt_fallbacks.empty())
        throw std::runtime_error("shld ecx, eax, cl was not interpreted correctly");
    std::printf("X86-DBT PASS: prefixed, segment, LOCK, imm8, ECX-destination and DIV/IDIV r/m8 forms of the Sweep #10 opcodes fell back (%zu forms) and %zu new forms translated\n",
                falls.size(), translates.size());
}

// ---- Sweep #11 (issue #561): three fixes to forms the translator already accepted, and the hot fallback opcodes ----

static void append16(std::vector<uint8_t>& code, uint32_t v) { code.push_back(uint8_t(v)); code.push_back(uint8_t(v >> 8)); }
static uint32_t flags_with_af(std::mt19937& rng, bool af) {
    const uint32_t f = 2u | (uint32_t(rng()) & FLAG_MASK);
    return af ? (f | AF) : (f & ~uint32_t(AF));
}
static uint8_t byte_edge(std::mt19937& rng) {
    static const uint8_t edges[] = {0x00, 0x01, 0x7f, 0x80, 0xff, 0x0f, 0x10, 0xf0};
    return (rng() & 1) ? edges[rng() % 8] : uint8_t(rng());
}
static void fresh_data(std::mt19937& rng, uint8_t data[3 * PAGE]) { for (unsigned i = 0; i != 3 * PAGE; ++i) data[i] = uint8_t(rng()); }
static std::vector<uint8_t> with_address(std::mt19937& rng, std::vector<uint8_t> head, uint8_t field, uint32_t regs[8]) {
    const auto tail = address_bytes(rng, field, regs); head.insert(head.end(), tail.begin(), tail.end()); return head;
}
constexpr unsigned WATCHED_PAGES = 48;  // pages 0..47: page 0, the CODE page (16, which AF's value 0x10 names) and the DATA pages (32..34)
struct Generations { uint32_t page[WATCHED_PAGES]; };
static Generations generations_of(RuntimeMachine& m) {
    Generations g; for (unsigned p = 0; p != WATCHED_PAGES; ++p) g.page[p] = m.memory.page_generation(p << 12); return g;
}

// Fix 1. SHL/SHR/SAR dword [eax], 1 at a computed address used R13 for the old AF and left it there, but the store tail takes R13 as the
// page index of the stored address: a store into a PROT_X page advanced the generation of page 0 (or of page 16 with AF set) instead
// of its own. Only the stored page may move, by as much as the interpreter moves it, with AF clear and set.
static void d1_memory_store_advances_its_own_generation() {
    static RuntimeMachine translated, interpreted;
    std::mt19937 rng(0x44314D31u); uint8_t data[3 * PAGE]; uint64_t cases = 0, code_stores = 0;
    translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
    constexpr unsigned stored_page = (DATA + PAGE) >> 12;
    for (unsigned n = 0; n != 1200; ++n) {
        const bool executable = (n & 1) != 0, af = (n & 2) != 0;
        static const uint8_t groups[] = {4, 5, 7};
        const uint8_t group = groups[(n / 4) % 3];
        uint8_t prot[3] = {PROT_R | PROT_W, uint8_t(PROT_R | PROT_W | (executable ? PROT_X : 0)), PROT_R | PROT_W};
        uint32_t regs[8]; for (uint32_t& r : regs) r = uint32_t(rng());
        regs[EAX] = DATA + PAGE + uint32_t(rng() % (PAGE - 4));
        fresh_data(rng, data);
        const std::vector<uint8_t> code = {0xD1, uint8_t(group << 3), 0xF4};  // shl/shr/sar dword [eax], 1
        prepare_pages(translated, data, prot); prepare_pages(interpreted, data, prot);
        const Generations before_t = generations_of(translated), before_i = generations_of(interpreted);
        const uint64_t native_before = translated.cpu.translated_blocks, interpreted_before = translated.cpu.interpreted_blocks;
        const PairRun run = run_pair(translated, interpreted, code, regs, flags_with_af(rng, af), 0);
        const std::string tag = std::string(" (group ") + std::to_string(group) + (af ? ", AF set" : ", AF clear") + (executable ? ", executable)" : ", plain)");
        if (run.translated_faulted || run.interpreted_faulted) throw std::runtime_error("D1 memory shift faulted" + tag);
        if (translated.cpu.translated_blocks == native_before || translated.cpu.interpreted_blocks != interpreted_before || !translated.cpu.dbt_fallbacks.empty())
            throw std::runtime_error("D1 memory shift fell back to the interpreter" + tag);
        if (pair_state_differs(translated, interpreted, prot) || translated.cpu.eip != interpreted.cpu.eip)
            throw std::runtime_error("D1 memory shift differed from the interpreter" + tag);
        const Generations after_t = generations_of(translated), after_i = generations_of(interpreted);
        for (unsigned p = 0; p != WATCHED_PAGES; ++p) {
            const uint32_t moved_t = after_t.page[p] - before_t.page[p], moved_i = after_i.page[p] - before_i.page[p];
            if (p == stored_page ? (executable && (moved_t == 0 || moved_t != moved_i)) : moved_t != moved_i)
                throw std::runtime_error("D1 memory shift moved the generation of page " + std::to_string(p) + " by " + std::to_string(moved_t) +
                                         " where the interpreter moved it by " + std::to_string(moved_i) + tag);
        }
        if (executable) ++code_stores;
        ++cases;
    }
    std::printf("X86-DBT PASS: D1 /4 /5 /7 dword [eax] stores advanced only the stored page's generation, with AF clear and set (%llu cases, %llu into PROT_X pages)\n",
                (unsigned long long)cases, (unsigned long long)code_stores);
}

// Fix 2. F6 /1 and F7 /1 are TEST with an immediate like /0, but the translator took no immediate for /1 (the next bytes were
// decoded as an instruction), and TEST must leave AF clear as the interpreter's alu(4) does. Register (AH..BH included) and memory
// forms, with AF set and clear in the incoming flags.
static void f6_f7_test_groups_differential() {
    std::mt19937 rng(0x46374631u); uint8_t data[3 * PAGE] = {}; uint64_t cases = 0;
    for (uint8_t op : {uint8_t(0xF6), uint8_t(0xF7)})
        for (uint8_t group = 0; group != 2; ++group)
            for (unsigned form = 0; form != 16; ++form)  // 0..7 register, 8..15 memory
                for (unsigned n = 0; n != 48; ++n) {
                    uint32_t regs[8]; for (uint32_t& r : regs) r = op == 0xF6 ? byte_edge_reg(rng) : edge_value(rng);
                    fresh_data(rng, data);
                    std::vector<uint8_t> code = {op};
                    if (form < 8) code.push_back(uint8_t(0xC0 | (group << 3) | form));
                    else code = with_address(rng, code, group, regs);
                    if (op == 0xF6) code.push_back(byte_edge(rng)); else append32(code, edge_value(rng));
                    runtime_compare(code, 1, rng, regs, flags_with_af(rng, (n & 1) != 0), data, cases);
                }
    std::printf("X86-DBT PASS: F6 /0 /1 and F7 /0 /1 TEST r/m, imm took their immediate, cleared AF and matched the interpreter, AH..BH and memory included (%llu cases)\n",
                (unsigned long long)cases);
}

// Fix 3. ADD, OR, ADC, SBB, AND, SUB and XOR r/m8, r8 were accepted by the decoder but not emitted. Every AL..BH x AL..BH register
// pair and memory destinations (absolute and computed), with AF set and clear: OR, AND and XOR must leave AF clear.
static void byte_alu_rm_r8_differential() {
    std::mt19937 rng(0x42413038u); uint8_t data[3 * PAGE] = {}; uint64_t cases = 0;
    static const uint8_t ops[] = {0x00, 0x08, 0x10, 0x18, 0x20, 0x28, 0x30};
    for (uint8_t op : ops) {
        for (unsigned rf = 0; rf != 8; ++rf)
            for (unsigned mf = 0; mf != 8; ++mf)
                for (unsigned n = 0; n != 8; ++n) {
                    uint32_t regs[8]; for (uint32_t& r : regs) r = byte_edge_reg(rng);
                    runtime_compare({op, uint8_t(0xC0 | (rf << 3) | mf)}, 1, rng, regs, flags_with_af(rng, (n & 1) != 0), data, cases);
                }
        for (unsigned rf = 0; rf != 8; ++rf)
            for (unsigned n = 0; n != 40; ++n) {
                uint32_t regs[8]; for (uint32_t& r : regs) r = byte_edge_reg(rng);
                fresh_data(rng, data);
                runtime_compare(with_address(rng, {op}, uint8_t(rf), regs), 1, rng, regs, flags_with_af(rng, (n & 1) != 0), data, cases);
            }
    }
    std::printf("X86-DBT PASS: ADD, OR, ADC, SBB, AND, SUB and XOR r/m8, r8 matched the interpreter on every AL..BH pair and on memory, AF included (%llu cases)\n",
                (unsigned long long)cases);
}

// ADD..XOR [disp32], r8 at a fixed address is a read-modify-write like any other: the dispatcher must not treat it as an absolute store
// (which only asks for PROT_W), so a write-only, read-only, unreadable or unmapped page faults exactly as in the interpreter and changes
// nothing, and a store into a PROT_X page advances that page's generation as the interpreter's write does and no other page's.
static void byte_alu_fixed_address_rmw() {
    static RuntimeMachine translated, interpreted;
    std::mt19937 rng(0x42463131u); uint8_t data[3 * PAGE]; uint64_t cases = 0, faults = 0, code_stores = 0;
    translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
    static const uint8_t ops[] = {0x00, 0x08, 0x10, 0x18, 0x20, 0x28, 0x30};
    constexpr unsigned stored_page = (DATA + PAGE) >> 12;
    for (unsigned n = 0; n != 7 * 6 * 80; ++n) {
        const uint8_t op = ops[n % 7];
        const unsigned mode = (n / 7) % 6;  // 0 write-only, 1 read-only, 2 unreadable, 3 unmapped, 4 and 5 plain and PROT_X read-write
        uint8_t prot[3] = {PROT_R | PROT_W, PROT_R | PROT_W, PROT_R | PROT_W};
        uint32_t target = DATA + PAGE + uint32_t(rng() % PAGE);
        switch (mode) {
        case 0: prot[1] = PROT_W; break;
        case 1: prot[1] = PROT_R; break;
        case 2: prot[1] = 0; break;
        case 3: target = DATA + 3 * PAGE + uint32_t(rng() % PAGE); break;
        case 4: break;
        default: prot[1] = PROT_R | PROT_W | PROT_X; break;
        }
        uint32_t regs[8]; for (uint32_t& r : regs) r = byte_edge_reg(rng);
        fresh_data(rng, data);
        std::vector<uint8_t> code = {op, uint8_t((rng() & 7) << 3 | 5)};  // [disp32], any AL..BH source
        append32(code, target); code.push_back(0xF4);
        const std::string tag = " (op " + std::to_string(op) + ", mode " + std::to_string(mode) + ")";
        prepare_pages(translated, data, prot); prepare_pages(interpreted, data, prot);
        const Generations before_t = generations_of(translated), before_i = generations_of(interpreted);
        const PairRun run = run_pair(translated, interpreted, code, regs, flags_with_af(rng, (n & 1) != 0), 0);
        if (run.translated_faulted != run.interpreted_faulted || (run.interpreted_faulted && run.translated_addr != run.interpreted_addr))
            throw std::runtime_error("fixed-address byte RMW did not fault like the interpreter" + tag);
        if (pair_state_differs(translated, interpreted, prot) || translated.cpu.eip != interpreted.cpu.eip)
            throw std::runtime_error("fixed-address byte RMW differed from the interpreter" + tag);
        if (mode < 4) {
            if (!run.interpreted_faulted) throw std::runtime_error("fixed-address byte RMW on an inaccessible page did not fault" + tag);
            ++faults;
            if (std::memcmp(translated.cpu.reg, regs, sizeof regs)) throw std::runtime_error("a faulting byte RMW changed a register" + tag);
            for (unsigned i = 0; i != 3; ++i)
                if ((prot[i] & PROT_R) && std::memcmp(translated.memory.base() + DATA + i * PAGE, data + i * PAGE, PAGE))
                    throw std::runtime_error("a faulting byte RMW modified memory" + tag);
        } else {
            if (run.translated_faulted) throw std::runtime_error("fixed-address byte RMW on a read-write page faulted" + tag);
            const Generations after_t = generations_of(translated), after_i = generations_of(interpreted);
            for (unsigned p = 0; p != WATCHED_PAGES; ++p) {
                const uint32_t moved_t = after_t.page[p] - before_t.page[p], moved_i = after_i.page[p] - before_i.page[p];
                if (p == stored_page ? (mode == 5 && (moved_t == 0 || moved_t != moved_i)) : moved_t != moved_i)
                    throw std::runtime_error("fixed-address byte RMW moved the generation of page " + std::to_string(p) + " wrongly" + tag);
            }
            if (mode == 5) ++code_stores;
        }
        ++cases;
    }
    std::printf("X86-DBT PASS: ADD..XOR [disp32], r8 faulted like the interpreter on write-only, read-only, unreadable and unmapped pages (%llu faults) and advanced the generation of PROT_X pages (%llu stores, %llu cases)\n",
                (unsigned long long)faults, (unsigned long long)code_stores, (unsigned long long)cases);
}

// TEST EAX, imm32 (AF cleared like every TEST), MOV AL, [moffs32] and MOV [moffs32], AL at any address inside DATA.
static void eax_test_and_al_moffs_differential() {
    std::mt19937 rng(0x41394130u); uint8_t data[3 * PAGE]; uint64_t cases = 0;
    for (unsigned n = 0; n != 6000; ++n) {
        uint32_t regs[8]; for (uint32_t& r : regs) r = edge_value(rng);
        fresh_data(rng, data);
        std::vector<uint8_t> code;
        switch (n % 3) {
        case 0: code = {0xA9}; append32(code, (rng() & 1) ? edge_value(rng) : regs[EAX]); break;
        case 1: code = {0xA0}; append32(code, DATA + uint32_t(rng() % (3 * PAGE))); break;
        default: code = {0xA2}; append32(code, DATA + uint32_t(rng() % (3 * PAGE))); break;
        }
        runtime_compare(code, 1, rng, regs, flags_with_af(rng, (n & 4) != 0), data, cases);
    }
    std::printf("X86-DBT PASS: TEST EAX imm32, MOV AL moffs32 and MOV moffs32 AL matched the interpreter, AF included (%llu cases)\n", (unsigned long long)cases);
}

// 66 ADD..CMP AX, imm16, 66 TEST AX, imm16, 66 81 /0../7 and 66 F7 /0 /1 on registers and memory with 16-bit edge values: the upper
// halves of the registers, the memory beyond the word and every flag (AF cleared by OR, AND, XOR and TEST) match the interpreter.
static void word_immediate_differential() {
    std::mt19937 rng(0x57493131u); uint8_t data[3 * PAGE] = {}; uint64_t cases = 0;
    static const uint8_t alu_ax[] = {0x05, 0x0D, 0x15, 0x1D, 0x25, 0x2D, 0x35, 0x3D, 0xA9};
    for (uint8_t op : alu_ax)
        for (unsigned n = 0; n != 600; ++n) {
            uint32_t regs[8]; for (uint32_t& r : regs) r = word_edge_value(rng);
            std::vector<uint8_t> code = {0x66, op}; append16(code, word_edge_value(rng));
            runtime_compare(code, 1, rng, regs, flags_with_af(rng, (n & 1) != 0), data, cases);
        }
    for (uint8_t op : {uint8_t(0x81), uint8_t(0xF7)})
        for (uint8_t group = 0; group != (op == 0x81 ? 8 : 2); ++group)
            for (unsigned form = 0; form != 16; ++form)  // 0..7 register, 8..15 memory
                for (unsigned n = 0; n != 24; ++n) {
                    uint32_t regs[8]; for (uint32_t& r : regs) r = word_edge_value(rng);
                    fresh_data(rng, data);
                    std::vector<uint8_t> code = {0x66, op};
                    if (form < 8) code.push_back(uint8_t(0xC0 | (group << 3) | form));
                    else code = with_address(rng, code, group, regs);
                    append16(code, word_edge_value(rng));
                    runtime_compare(code, 1, rng, regs, flags_with_af(rng, (n & 1) != 0), data, cases);
                }
    std::printf("X86-DBT PASS: 66 ALU AX imm16, TEST AX imm16, 81 /0../7 and F7 /0 /1 r/m16 imm16 matched the interpreter (%llu cases)\n", (unsigned long long)cases);
}

// 0F 18 /0../7 (PREFETCH) never reads memory and changes nothing, so even a wild address is harmless; F3 0F 6F (MOVDQU load) reads any
// alignment, page straddles included, from a register or memory.
static void prefetch_and_movdqu_differential() {
    std::mt19937 rng(0x50464D44u); uint8_t data[3 * PAGE]; uint64_t prefetch_cases = 0, movdqu_cases = 0;
    for (unsigned n = 0; n != 4000; ++n) {
        uint32_t regs[8]; for (uint32_t& r : regs) r = uint32_t(rng());
        fresh_data(rng, data);
        const uint8_t group = uint8_t(n & 7);
        std::vector<uint8_t> code = {0x0F, 0x18};
        switch (n % 4) {
        case 0: code.push_back(uint8_t(0xC0 | (group << 3) | (rng() & 7))); break;                              // register form
        case 1: code.push_back(uint8_t((group << 3) | 3)); break;                                               // [ebx], any EBX
        case 2: code.push_back(uint8_t(0x80 | (group << 3) | 3)); append32(code, uint32_t(rng())); break;     // [ebx + disp32]
        default: code = with_address(rng, code, group, regs); break;
        }
        runtime_compare(code, 1, rng, regs, flags_with_af(rng, (n & 8) != 0), data, prefetch_cases);
    }
    for (unsigned n = 0; n != 8000; ++n) {
        uint32_t regs[8], xmm[8][4];
        for (uint32_t& r : regs) r = uint32_t(rng());
        for (auto& row : xmm) for (uint32_t& r : row) r = uint32_t(rng());
        fresh_data(rng, data);
        const uint8_t dst = uint8_t(rng() & 7);
        std::vector<uint8_t> code = {0xF3, 0x0F, 0x6F};
        switch (n % 3) {
        case 0: code.push_back(uint8_t(0xC0 | (dst << 3) | (rng() & 7))); break;
        case 1: { const auto tail = plain_operand(rng, dst, regs, DATA + uint32_t(rng() % (3 * PAGE - 16))); code.insert(code.end(), tail.begin(), tail.end()); break; }
        default: code = with_address(rng, code, dst, regs); break;
        }
        runtime_compare(code, 1, rng, regs, flags_with_af(rng, (n & 8) != 0), data, movdqu_cases, FLAG_MASK, xmm);
    }
    std::printf("X86-DBT PASS: PREFETCH /0../7 changed nothing and read nothing, and MOVDQU xmm, xmm/m128 matched the interpreter at any alignment (%llu + %llu cases)\n",
                (unsigned long long)prefetch_cases, (unsigned long long)movdqu_cases);
}

// BT/BTS/BTR/BTC r/m32, imm8 (bit index modulo 32, only CF changes) and SHLD/SHRD r/m32, r32, imm8 (count masked to five bits, a
// zero count changes nothing, AF cleared, OF the sign change at any count), on registers (ECX included) and memory.
static void bt_and_shld_imm_differential() {
    std::mt19937 rng(0x42545348u); uint8_t data[3 * PAGE]; uint64_t bt_cases = 0, shld_cases = 0, zero_counts = 0;
    static const uint8_t bits[] = {0, 1, 7, 8, 15, 16, 30, 31, 32, 33, 63, 255};
    for (uint8_t group = 4; group != 8; ++group)
        for (unsigned form = 0; form != 16; ++form)  // 0..7 register, 8..15 memory
            for (unsigned n = 0; n != 48; ++n) {
                uint32_t regs[8]; for (uint32_t& r : regs) r = edge_value(rng);
                fresh_data(rng, data);
                std::vector<uint8_t> code = {0x0F, 0xBA};
                if (form < 8) code.push_back(uint8_t(0xC0 | (group << 3) | form));
                else code = with_address(rng, code, group, regs);
                code.push_back(n < 12 ? bits[n] : uint8_t(rng()));
                runtime_compare(code, 1, rng, regs, flags_with_af(rng, (n & 1) != 0), data, bt_cases);
            }
    for (uint8_t op2 : {uint8_t(0xA4), uint8_t(0xAC)})
        for (unsigned count = 0; count != 40; ++count)  // 0..31, then counts above 31 that wrap to five bits (32 and 64 wrap to zero)
            for (unsigned form = 0; form != 12; ++form)  // 0..7 register destination, 8..11 memory
                for (unsigned n = 0; n != 4; ++n) {
                    uint32_t regs[8]; for (uint32_t& r : regs) r = edge_value(rng);
                    fresh_data(rng, data);
                    const uint8_t src = uint8_t(rng() & 7), imm = count < 32 ? uint8_t(count) : uint8_t((count & 7) ? 32 + rng() % 224 : 32 * (1 + (rng() & 1)));
                    std::vector<uint8_t> code = {0x0F, op2};
                    if (form < 8) code.push_back(uint8_t(0xC0 | (src << 3) | form));
                    else code = with_address(rng, code, src, regs);
                    code.push_back(imm);
                    if (!(imm & 31)) ++zero_counts;
                    runtime_compare(code, 1, rng, regs, flags_with_af(rng, (n & 1) != 0), data, shld_cases);
                }
    if (!zero_counts) throw std::runtime_error("SHLD/SHRD imm8 test never drew a zero count");
    std::printf("X86-DBT PASS: BT/BTS/BTR/BTC r/m32 imm8 and SHLD/SHRD r/m32 r32 imm8 matched the interpreter in every flag (%llu + %llu cases, %llu zero counts)\n",
                (unsigned long long)bt_cases, (unsigned long long)shld_cases, (unsigned long long)zero_counts);
}

// LOOP rel8: ECX - 1 with no flag change, taken when the result is not zero. Every ECX edge and rel8 against the interpreter,
// then counted loops through the dispatcher whose body hands a carry to the next trip.
static void loop_differential() {
    std::mt19937 rng(0x4C4F4F50u); uint8_t data[3 * PAGE] = {}; uint64_t cases = 0, taken = 0, loops = 0;
    static const uint32_t counts[] = {0, 1, 2, 3, 0x100, 0x7FFFFFFFu, 0x80000000u, 0xFFFFFFFFu};
    for (unsigned n = 0; n != 4000; ++n) {
        uint32_t regs[8]; for (uint32_t& r : regs) r = uint32_t(rng());
        regs[ECX] = (n & 1) ? counts[rng() % 8] : uint32_t(rng());
        if (regs[ECX] != 1) ++taken;
        runtime_compare({0xE2, byte_edge(rng)}, 1, rng, regs, flags_with_af(rng, (n & 2) != 0), data, cases);
    }
    if (!taken || taken == cases) throw std::runtime_error("LOOP test took or skipped every branch");
    static RuntimeMachine translated, interpreted;
    translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
    const uint8_t prot[3] = {PROT_R | PROT_W, PROT_R | PROT_W, PROT_R | PROT_W};
    for (unsigned count = 1; count != 40; ++count) {
        std::vector<uint8_t> code = {0xB9}; append32(code, count);  // mov ecx, count
        code.insert(code.end(), {0x40, 0x11, 0xC2, 0xE2, 0xFB, 0xF4});  // inc eax; adc edx, eax; loop back to the inc; hlt
        uint32_t regs[8]; for (uint32_t& r : regs) r = uint32_t(rng());
        const uint64_t native_before = translated.cpu.translated_blocks, interpreted_before = translated.cpu.interpreted_blocks;
        const PairRun run = run_pair(translated, interpreted, code, regs, flags_with_af(rng, (count & 1) != 0), 0);
        if (run.translated_faulted || run.interpreted_faulted) throw std::runtime_error("LOOP block faulted");
        if (translated.cpu.translated_blocks == native_before || translated.cpu.interpreted_blocks != interpreted_before || !translated.cpu.dbt_fallbacks.empty())
            throw std::runtime_error("LOOP block fell back to the interpreter");
        if (pair_state_differs(translated, interpreted, prot) || translated.cpu.eip != interpreted.cpu.eip || translated.cpu.reg[ECX] != 0 ||
            translated.cpu.reg[EAX] != regs[EAX] + count)
            throw std::runtime_error("LOOP block differed from the interpreter at count " + std::to_string(count));
        ++loops;
    }
    std::printf("X86-DBT PASS: LOOP rel8 matched the interpreter on %llu states (%llu taken) and ran %llu counted loops in translated blocks\n",
                (unsigned long long)cases, (unsigned long long)taken, (unsigned long long)loops);
}

// ROL/ROR r/m8, CL for every CL value 0..255 (the count is masked to five bits and a masked zero changes no flag), on AL..BH and
// memory, with random incoming flags: CF always, OF for a masked count of one only, every other flag and AF as they were.
static void rotate_by_cl_every_count() {
    std::mt19937 rng(0x524F5443u); uint8_t data[3 * PAGE]; uint64_t cases = 0;
    for (unsigned group = 0; group != 2; ++group)
        for (unsigned cl = 0; cl != 256; ++cl)
            for (unsigned form = 0; form != 10; ++form)  // 0..7 AL..BH, 8..9 memory
                for (unsigned n = 0; n != 2; ++n) {
                    uint32_t regs[8]; for (uint32_t& r : regs) r = byte_edge_reg(rng);
                    fresh_data(rng, data);
                    std::vector<uint8_t> code = {0xD2};
                    if (form < 8) code.push_back(uint8_t(0xC0 | (group << 3) | form));
                    else { const auto tail = plain_operand(rng, uint8_t(group), regs, DATA + uint32_t(rng() % (3 * PAGE - 8))); code.insert(code.end(), tail.begin(), tail.end()); }
                    regs[ECX] = (regs[ECX] & ~0xffu) | cl;  // after the operand, which never uses ECX
                    runtime_compare(code, 1, rng, regs, 2u | (uint32_t(rng()) & FLAG_MASK), data, cases);
                }
    std::printf("X86-DBT PASS: ROL/ROR r/m8, CL matched the interpreter for every CL 0..255 on AL..BH and memory (%llu cases)\n", (unsigned long long)cases);
}

// Shifts and rotates by an imm8 or by one against the interpreter, all eight groups (/6 is the SHL alias, /2 /3 carry through CF):
// C0 r/m8 (counts below 8), 66 C1 r/m16 (below 16), C1 r/m32 (any count), D0 r/m8 by one; AL..BH and memory, random incoming
// flags. The count byte carries junk in its upper three bits, which the hardware and the interpreter both mask away.
static void shift_by_immediate_differential() {
    std::mt19937 rng(0x53484946u); uint8_t data[3 * PAGE]; uint64_t cases = 0;
    struct Kind { std::vector<uint8_t> head; unsigned limit; bool imm; unsigned size; };
    const Kind kinds[] = {{{0xC0}, 8, true, 1}, {{0x66, 0xC1}, 16, true, 2}, {{0xC1}, 32, true, 4}, {{0xD0}, 1, false, 1}};
    for (const Kind& kind : kinds)
        for (unsigned group = 0; group != 8; ++group)
            for (unsigned count = 0; count != kind.limit; ++count)
                for (unsigned form = 0; form != 12; ++form)  // 0..7 register, 8..11 memory
                    for (unsigned n = 0; n != (kind.imm ? 2u : 12u); ++n) {
                        if (kind.imm && !count && form >= 8) continue;  // a zero count on memory stays with the interpreter
                        uint32_t regs[8];
                        for (uint32_t& r : regs) r = kind.size == 1 ? byte_edge_reg(rng) : kind.size == 2 ? word_edge_value(rng) : edge_value(rng);
                        fresh_data(rng, data);
                        std::vector<uint8_t> code = kind.head;
                        if (form < 8) code.push_back(uint8_t(0xC0 | (group << 3) | form));
                        else code = with_address(rng, code, uint8_t(group), regs);
                        if (kind.imm) code.push_back(uint8_t(count | (rng() & 0xE0)));
                        runtime_compare(code, 1, rng, regs, 2u | (uint32_t(rng()) & FLAG_MASK), data, cases);
                    }
    std::printf("X86-DBT PASS: C0, 66 C1, C1 and D0 shifts and rotates, all groups, matched the interpreter in every flag, OF and AF included (%llu cases)\n",
                (unsigned long long)cases);
}

// One instruction per form, each seen through the dispatcher below: a memory operand (or moffs) at `target` where one is used.
// `stores` says whether the form writes memory. Forms 0..17: ADD..XOR r/m8 r8, D1 shifts, D0, D2, C0, 66 C1, C1, 66 81, 66 F7
// /0 /1, A2, A0, BTS/BTR/BTC, BT, SHLD/SHRD imm8, MOVDQU load, PREFETCH, F6 /0 /1 and F7 /0 /1.
// `computed` makes every memory operand [ebx] instead of [disp32] or [ebx]: a fixed address of a read-modify-write form is only checked
// for PROT_W by the dispatcher (the policy of the older 0x80, 0x01 and D1 forms), so a write-only page needs the run-time checks.
constexpr unsigned SWEEP11_FORMS = 18;
static std::vector<uint8_t> sweep11_form(unsigned form, std::mt19937& rng, uint32_t regs[8], uint32_t target, bool& stores, bool computed = false) {
    std::vector<uint8_t> code;
    auto operand = [&](std::vector<uint8_t> head, uint8_t field) {
        code = std::move(head);
        if (computed) { regs[EBX] = target; code.push_back(uint8_t((field << 3) | 3)); return; }
        const auto tail = plain_operand(rng, field, regs, target); code.insert(code.end(), tail.begin(), tail.end());
    };
    auto count_byte = [&](unsigned limit) { code.push_back(uint8_t((1 + rng() % limit) | (rng() & 0xE0))); };
    const uint8_t any = uint8_t(rng() & 7), high = uint8_t(4 + rng() % 4);
    stores = true;
    switch (form) {
    case 0: { static const uint8_t ops[] = {0x00, 0x08, 0x10, 0x18, 0x20, 0x28, 0x30}; operand({ops[rng() % 7]}, (rng() & 1) ? high : any); break; }
    case 1: { static const uint8_t groups[] = {4, 5, 7}; operand({0xD1}, groups[rng() % 3]); break; }
    case 2: operand({0xD0}, any); break;
    case 3: operand({0xD2}, uint8_t(rng() & 1)); regs[ECX] = uint32_t(rng()); break;
    case 4: operand({0xC0}, any); count_byte(7); break;
    case 5: operand({0x66, 0xC1}, any); count_byte(15); break;
    case 6: operand({0xC1}, any); count_byte(31); break;
    case 7: { const uint8_t group = uint8_t(rng() & 7); operand({0x66, 0x81}, group); append16(code, uint32_t(rng())); stores = group != 7; break; }
    case 8: operand({0x66, 0xF7}, uint8_t(rng() & 1)); append16(code, uint32_t(rng())); stores = false; break;
    case 9: code = {0xA2}; append32(code, target); break;
    case 10: code = {0xA0}; append32(code, target); stores = false; break;
    case 11: operand({0x0F, 0xBA}, uint8_t(5 + rng() % 3)); code.push_back(uint8_t(rng())); break;
    case 12: operand({0x0F, 0xBA}, 4); code.push_back(uint8_t(rng())); stores = false; break;
    case 13: operand({0x0F, (rng() & 1) ? uint8_t(0xA4) : uint8_t(0xAC)}, any); count_byte(31); break;
    case 14: operand({0xF3, 0x0F, 0x6F}, any); stores = false; break;
    case 15: operand({0x0F, 0x18}, any); stores = false; break;
    case 16: operand({0xF6}, uint8_t(rng() & 1)); code.push_back(uint8_t(rng())); stores = false; break;
    default: operand({0xF7}, uint8_t(rng() & 1)); append32(code, uint32_t(rng())); stores = false; break;
    }
    return code;
}

// The new forms through the dispatcher: translated with no interpreter fallback, the interpreter's registers, flags, XMM, memory and
// EIP, every page generation other than the stored one moved exactly as the interpreter moved it, and a store into a PROT_X page
// advanced that page's generation as much as the interpreter's write does (a load or a prefetch never moves it).
static void sweep11_dispatch_differential() {
    static RuntimeMachine translated, interpreted;
    std::mt19937 rng(0x53313144u); uint8_t data[3 * PAGE]; uint64_t cases = 0, code_stores = 0;
    translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
    constexpr unsigned stored_page = (DATA + PAGE) >> 12;
    for (unsigned n = 0; n != SWEEP11_FORMS * 2 * 300; ++n) {
        const unsigned form = n % SWEEP11_FORMS;
        const bool executable = ((n / SWEEP11_FORMS) & 1) != 0;
        uint8_t prot[3] = {PROT_R | PROT_W, uint8_t(PROT_R | PROT_W | (executable ? PROT_X : 0)), PROT_R | PROT_W};
        uint32_t regs[8], xmm[8][4];
        for (uint32_t& r : regs) r = byte_edge_reg(rng);
        for (auto& row : xmm) for (uint32_t& r : row) r = uint32_t(rng());
        fresh_data(rng, data);
        bool stores = true;
        std::vector<uint8_t> code = sweep11_form(form, rng, regs, DATA + PAGE + uint32_t(rng() % (PAGE - 16)), stores);
        code.push_back(0xF4);
        const std::string tag = " (form " + std::to_string(form) + (executable ? ", executable)" : ", plain)");
        prepare_pages(translated, data, prot); prepare_pages(interpreted, data, prot);
        for (RuntimeMachine* m : {&translated, &interpreted}) std::memcpy(m->cpu.xmm.r, xmm, sizeof xmm);
        const Generations before_t = generations_of(translated), before_i = generations_of(interpreted);
        const uint64_t native_before = translated.cpu.translated_blocks, interpreted_before = translated.cpu.interpreted_blocks;
        const PairRun run = run_pair(translated, interpreted, code, regs, flags_with_af(rng, (rng() & 1) != 0), 0);
        if (run.translated_faulted || run.interpreted_faulted) throw std::runtime_error("sweep 11: access to accessible memory faulted" + tag);
        if (translated.cpu.translated_blocks == native_before || translated.cpu.interpreted_blocks != interpreted_before || !translated.cpu.dbt_fallbacks.empty())
            throw std::runtime_error("sweep 11: a new form fell back to the interpreter instead of translating" + tag);
        if (pair_state_differs(translated, interpreted, prot) || translated.cpu.eip != interpreted.cpu.eip ||
            std::memcmp(translated.cpu.xmm.r, interpreted.cpu.xmm.r, sizeof xmm))
            throw std::runtime_error("sweep 11: a new form differed from the interpreter" + tag);
        const Generations after_t = generations_of(translated), after_i = generations_of(interpreted);
        for (unsigned p = 0; p != WATCHED_PAGES; ++p) {
            const uint32_t moved_t = after_t.page[p] - before_t.page[p], moved_i = after_i.page[p] - before_i.page[p];
            const bool wrong = p == stored_page ? (stores ? (executable && (moved_t == 0 || moved_t != moved_i)) : (moved_t != 0 || moved_i != 0)) : moved_t != moved_i;
            if (wrong) throw std::runtime_error("sweep 11: page " + std::to_string(p) + " generation moved by " + std::to_string(moved_t) +
                                                " where the interpreter moved it by " + std::to_string(moved_i) + tag);
        }
        if (stores && executable) ++code_stores;
        ++cases;
    }
    std::printf("X86-DBT PASS: ADD..XOR r/m8 r8, D0/D1/D2/C0/C1/66 C1 shifts, 66 81, A0/A2, BT*, SHLD/SHRD imm8, MOVDQU, PREFETCH and TEST r/m imm translated and matched the interpreter, including %llu stores into PROT_X pages (%llu cases)\n",
                (unsigned long long)code_stores, (unsigned long long)cases);
}

// Faults of the new forms on unreadable, read-only, write-only, unmapped and straddling operands must be the interpreter's: the same
// address, registers, XMM and memory, and a faulting instruction leaves every register, XMM register and readable byte as it was
// (flags are the interpreter's: a shift sets them before its store faults, and the block hands such a store to it). PREFETCH never faults.
static void sweep11_fault_differential() {
    static RuntimeMachine translated, interpreted;
    std::mt19937 rng(0x53313146u); uint8_t data[3 * PAGE]; uint64_t cases = 0, faults[SWEEP11_FORMS] = {};
    translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
    for (unsigned n = 0; n != SWEEP11_FORMS * 5 * 120; ++n) {
        const unsigned form = n % SWEEP11_FORMS, mode = (n / SWEEP11_FORMS) % 5;
        uint8_t prot[3] = {PROT_R | PROT_W, PROT_R | PROT_W, PROT_R | PROT_W};
        uint32_t target = DATA + PAGE + uint32_t(rng() % (PAGE - 16));
        switch (mode) {
        case 0: prot[1] = 0; break;
        case 1: prot[1] = PROT_R; break;
        case 2: prot[1] = PROT_W; break;
        case 3: target = DATA + 3 * PAGE + uint32_t(rng() % (PAGE - 16)); break;                       // unmapped
        default: prot[1] = 0; target = DATA + PAGE - 1 - uint32_t(rng() % 3); break;                  // straddles into the unreadable page
        }
        uint32_t regs[8], xmm[8][4];
        for (uint32_t& r : regs) r = byte_edge_reg(rng);
        for (auto& row : xmm) for (uint32_t& r : row) r = uint32_t(rng());
        regs[ESP] = DATA + 2 * PAGE + 0x100;
        fresh_data(rng, data);
        bool stores = true;
        std::vector<uint8_t> code = sweep11_form(form, rng, regs, target, stores, mode == 2 && form == 1);  // form 1: D1, whose fixed address is checked for PROT_W only
        code.push_back(0xF4);
        const std::string tag = " (form " + std::to_string(form) + ", mode " + std::to_string(mode) + ")";
        prepare_pages(translated, data, prot); prepare_pages(interpreted, data, prot);
        for (RuntimeMachine* m : {&translated, &interpreted}) std::memcpy(m->cpu.xmm.r, xmm, sizeof xmm);
        const PairRun run = run_pair(translated, interpreted, code, regs, flags_with_af(rng, (rng() & 1) != 0), 0);
        if (run.translated_faulted != run.interpreted_faulted || (run.interpreted_faulted && run.translated_addr != run.interpreted_addr))
            throw std::runtime_error("sweep 11: the translated run did not fault like the interpreter" + tag);
        if (pair_state_differs(translated, interpreted, prot) || std::memcmp(translated.cpu.xmm.r, interpreted.cpu.xmm.r, sizeof xmm))
            throw std::runtime_error("sweep 11: the state after the access differed from the interpreter" + tag);
        if (run.translated_faulted) {
            ++faults[form];
            if (std::memcmp(translated.cpu.reg, regs, sizeof regs) || std::memcmp(translated.cpu.xmm.r, xmm, sizeof xmm))
                throw std::runtime_error("sweep 11: a faulting instruction changed a register or XMM" + tag);
            for (unsigned i = 0; i != 3; ++i)
                if ((prot[i] & PROT_R) && std::memcmp(translated.memory.base() + DATA + i * PAGE, data + i * PAGE, PAGE))
                    throw std::runtime_error("sweep 11: a faulting instruction modified memory" + tag);
        }
        ++cases;
    }
    for (unsigned form = 0; form != SWEEP11_FORMS; ++form)
        if ((form == 15) != (faults[form] == 0)) throw std::runtime_error("sweep 11: form " + std::to_string(form) + (form == 15 ? " (PREFETCH) faulted" : " never faulted"));
    std::printf("X86-DBT PASS: unreadable, read-only, write-only, unmapped and straddling operands of the new forms faulted like the interpreter and changed nothing, and PREFETCH never faulted (%llu cases)\n",
                (unsigned long long)cases);
}

// What stays with the interpreter (prefixed forms, ROL..SAR by CL beyond ROL/ROR, counts the host flags cannot reproduce, memory by
// a zero count, BT /0../3, 66 forms with no word translation) and what now translates; the fallbacks still execute correctly.
static void sweep11_fallback_contract() {
    const std::vector<std::vector<uint8_t>> falls = {
        {0xD2, 0xD0}, {0xD2, 0xD8}, {0xD2, 0xD1}, {0xD2, 0x10}, {0xD2, 0x18},                                              // D2 /2 and /3 (RCL, RCR by CL)
        {0xC0, 0xC0, 0x08}, {0xC0, 0xE8, 0x10}, {0xC0, 0xFF, 0x1F}, {0xC0, 0xC4, 0x08}, {0xC0, 0x00, 0x08},              // C0 count of 8 or more
        {0x66, 0xC1, 0xC0, 0x10}, {0x66, 0xC1, 0xE8, 0x1F}, {0x66, 0xC1, 0xFF, 0x11}, {0x66, 0xC1, 0x00, 0x10},          // 66 C1 count of 16 or more
        {0xC0, 0x00, 0x00}, {0xC0, 0x20, 0x20}, {0x66, 0xC1, 0x00, 0x00}, {0xC1, 0x20, 0x40}, {0xC1, 0x00, 0x20},        // memory by a zero count
        {0xF2, 0xC0, 0xC0, 0x01}, {0xF3, 0xD0, 0xC0}, {0x66, 0xC0, 0xC0, 0x01}, {0x66, 0xD0, 0xC0}, {0x66, 0xD2, 0xC0},   // prefixed shifts
        {0xF2, 0xC1, 0xC0, 0x01}, {0x64, 0xC1, 0x00, 0x01}, {0xF3, 0x66, 0xC1, 0xC0, 0x01}, {0x66, 0xF3, 0xC1, 0xC0, 0x01},
        {0x0F, 0xBA, 0xC0, 0x01}, {0x0F, 0xBA, 0xD8, 0x01}, {0x0F, 0xBA, 0x00, 0x01}, {0x0F, 0xBA, 0x1C, 0x24, 0x01},    // BT /0../3 are undefined
        {0x66, 0x0F, 0xBA, 0xE0, 0x01}, {0xF3, 0x0F, 0xBA, 0xE0, 0x01}, {0x64, 0x0F, 0xBA, 0x20, 0x01},                    // prefixed BT
        {0x66, 0xF7, 0xD0}, {0x66, 0xF7, 0xD8}, {0x66, 0xF7, 0xF0}, {0x66, 0xF7, 0xF8}, {0x66, 0xF7, 0x10},              // 66 NOT/NEG/DIV/IDIV
        {0x66, 0xA0, 0, 0, 0, 0}, {0x66, 0xA2, 0, 0, 0, 0}, {0xF3, 0xA9, 1, 0, 0, 0}, {0xF2, 0xA0, 0, 0, 0, 0}, {0x64, 0xA2, 0, 0, 0, 0},  // prefixed moffs/TEST
        {0xF3, 0x05, 1, 0, 0, 0}, {0xF2, 0x2D, 1, 0, 0, 0}, {0x66, 0xF3, 0x05, 1, 0},                                     // prefixed ALU eAX imm
        {0x66, 0xE2, 0x01}, {0xF3, 0xE2, 0x01}, {0xF2, 0xE2, 0x01}, {0x64, 0xE2, 0x01},                                    // prefixed LOOP
        {0x66, 0x0F, 0x18, 0x00}, {0xF3, 0x0F, 0x18, 0x00}, {0xF2, 0x0F, 0x18, 0xC0},                                      // prefixed PREFETCH
        {0xF2, 0x0F, 0x6F, 0xC1}, {0xF2, 0x0F, 0x6F, 0x00}, {0xF3, 0x66, 0x0F, 0x6F, 0xC1}, {0x66, 0xF3, 0x0F, 0x6F, 0xC1},  // F2 and stacked-prefix MOVDQU
        {0x66, 0x05, 0x01}, {0x66, 0xA9, 0x01}, {0x66, 0x81, 0xC0, 0x01}, {0x66, 0xF7, 0xC0, 0x01}, {0x0F, 0xBA},         // truncated
        {0xA9, 1, 0, 0}, {0xA0, 0, 0, 0}, {0xE2}, {0x0F, 0x18}, {0xF3, 0x0F, 0x6F},
    };
    for (size_t i = 0; i != falls.size(); ++i) {
        bool fell_back = false;
        try { (void)dbt::runtime_translate(falls[i], CODE); } catch (const std::runtime_error&) { fell_back = true; }
        if (!fell_back) throw std::runtime_error("sweep 11: form " + std::to_string(i) + " was translated instead of falling back");
    }
    const std::vector<std::vector<uint8_t>> translates = {
        {0xD2, 0xC0}, {0xD2, 0xC8}, {0xD2, 0xC4}, {0xD2, 0xCF}, {0xD2, 0xC3}, {0xD2, 0x00}, {0xD2, 0x0B}, {0xD2, 0x05, 0, 0, 0, 0},  // ROL/ROR r/m8, CL
        {0xD0, 0xD0}, {0xD0, 0xD8}, {0xD0, 0xF3}, {0xD0, 0xFF}, {0xD0, 0xE4}, {0xD0, 0x20}, {0xD0, 0x10},                          // D0 /2 /3 /4 /6 /7, AH..BH, memory
        {0xC0, 0xC0, 0x01}, {0xC0, 0xE7, 0x07}, {0xC0, 0xF3, 0x03}, {0xC0, 0x00, 0x01}, {0xC0, 0xC0, 0x20}, {0xC0, 0xC0, 0xE0},   // C0 (a zero count on a register emits nothing)
        {0x66, 0xC1, 0xC0, 0x01}, {0x66, 0xC1, 0xE8, 0x0F}, {0x66, 0xC1, 0xF3, 0x05}, {0x66, 0xC1, 0x00, 0x03},                  // 66 C1
        {0xC1, 0xC0, 0x01}, {0xC1, 0xE0, 0x1F}, {0xC1, 0x00, 0x01}, {0xC1, 0x20, 0x1F}, {0xC1, 0x30, 0x03}, {0xC1, 0xF0, 0x05},  // C1, memory and /6
        {0x0F, 0xBA, 0xE0, 0x05}, {0x0F, 0xBA, 0xE8, 0x1F}, {0x0F, 0xBA, 0xF3, 0x20}, {0x0F, 0xBA, 0x30, 0x01}, {0x0F, 0xBA, 0x3C, 0x24, 0x01},  // BT*
        {0x0F, 0xA4, 0xC2, 0x01}, {0x0F, 0xAC, 0xC2, 0x01}, {0x0F, 0xA4, 0xC9, 0x04}, {0x0F, 0xA4, 0x00, 0x01}, {0x0F, 0xAC, 0x03, 0x00}, // SHLD/SHRD imm8, ECX included
        {0x0F, 0x18, 0x00}, {0x0F, 0x18, 0xC0}, {0x0F, 0x18, 0x08}, {0x0F, 0x18, 0x25, 0, 0, 0, 0}, {0x0F, 0x18, 0xFF}, {0x0F, 0x18, 0x24, 0x24},  // PREFETCH
        {0xF3, 0x0F, 0x6F, 0xC1}, {0xF3, 0x0F, 0x6F, 0x00}, {0xF3, 0x0F, 0x6F, 0x05, 0, 0, 0, 0},                                // MOVDQU load
        {0xE2, 0x00}, {0xE2, 0xFE}, {0xA9, 1, 0, 0, 0}, {0xA0, 0, 0, 2, 0}, {0xA2, 0, 0, 2, 0},
        {0x66, 0x05, 1, 0}, {0x66, 0x3D, 1, 0}, {0x66, 0xA9, 1, 0}, {0x66, 0x81, 0xC0, 1, 0}, {0x66, 0x81, 0x00, 1, 0}, {0x66, 0x81, 0xF8, 1, 0},
        {0x66, 0xF7, 0xC0, 1, 0}, {0x66, 0xF7, 0xC8, 1, 0}, {0x66, 0xF7, 0x08, 1, 0},
        {0xF6, 0xC8, 1}, {0xF7, 0xC8, 1, 0, 0, 0}, {0xF6, 0x08, 1}, {0xF7, 0x08, 1, 0, 0, 0}, {0xF6, 0xCF, 1},
        {0x00, 0xC1}, {0x08, 0xE0}, {0x10, 0xFF}, {0x18, 0x3B}, {0x20, 0x08}, {0x28, 0x00}, {0x30, 0xE7}, {0x30, 0x05, 0, 0, 0, 0},
    };
    for (size_t i = 0; i != translates.size(); ++i)
        try { (void)dbt::runtime_translate(translates[i], CODE); }
        catch (const std::runtime_error& e) { throw std::runtime_error("sweep 11: supported form " + std::to_string(i) + " did not translate: " + e.what()); }
    // End to end: the forms that fall back still run, and the interpreter's result is the one a translated run ends with.
    static RuntimeMachine translated, interpreted;
    std::mt19937 rng(0x53313147u); uint8_t data[3 * PAGE]; const uint8_t prot[3] = {PROT_R | PROT_W, PROT_R | PROT_W, PROT_R | PROT_W};
    translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
    const std::vector<std::vector<uint8_t>> interpreted_forms = {
        {0xC0, 0xC0, 0x09, 0xF4}, {0xC0, 0xEB, 0x1F, 0xF4}, {0x66, 0xC1, 0xC8, 0x11, 0xF4}, {0xD2, 0xD0, 0xF4}, {0xD2, 0xD8, 0xF4},
        {0xC0, 0x00, 0x00, 0xF4}, {0xC1, 0x20, 0x20, 0xF4}, {0x66, 0xC1, 0x00, 0x00, 0xF4}, {0x66, 0xF7, 0xD0, 0xF4},
    };
    for (size_t i = 0; i != interpreted_forms.size(); ++i)
        for (unsigned n = 0; n != 20; ++n) {
            uint32_t regs[8]; for (uint32_t& r : regs) r = byte_edge_reg(rng);
            regs[EAX] = DATA + 0x40; fresh_data(rng, data);
            prepare_pages(translated, data, prot); prepare_pages(interpreted, data, prot);
            const PairRun run = run_pair(translated, interpreted, interpreted_forms[i], regs, flags_with_af(rng, (n & 1) != 0), 0);
            if (run.translated_faulted || run.interpreted_faulted || pair_state_differs(translated, interpreted, prot) || translated.cpu.eip != interpreted.cpu.eip ||
                translated.cpu.dbt_fallbacks.empty())
                throw std::runtime_error("sweep 11: fallback form " + std::to_string(i) + " was not interpreted correctly");
        }
    std::printf("X86-DBT PASS: prefixed, D2 /2../7, wide-count, zero-count memory, BT /0../3 and unsupported 66 forms of the Sweep #11 opcodes fell back (%zu forms) and still ran, and %zu forms translated\n",
                falls.size(), translates.size());
}

// ---- Sweep #12 (issue #567): MOVLPS/MOVLPD m64 stores, SUBSS/SUBSD/DIVSS/DIVSD, COMISS/COMISD, RSQRTSS, CVTDQ2PD, CVTPD2PS, FWAIT, IDIV r/m32,
// XCHG eAX r32, REPZ RET, prefixed multi-byte NOPs, SHL/SHR/SAR r/m8 by CL, ADC and AND r8 r/m8, BSF, BT r/m32 r32 and the x87 DF forms ----

// Float lanes on the edges: zeros of both signs, one, pi, a half, infinities, quiet and signalling NaNs, denormals, the extremes of the
// normal range, and values on which float and double arithmetic or rounding differ.
static uint32_t float_edge(std::mt19937& rng) {
    static const uint32_t edges[] = {0x00000000u, 0x80000000u, 0x3f800000u, 0xbf800000u, 0x40490fdbu, 0x3f000000u, 0x7f800000u, 0xff800000u,
                                     0x7fc00000u, 0xffc00000u, 0x7fa00000u, 0x00000001u, 0x007fffffu, 0x00800000u, 0x7f7fffffu, 0xff7fffffu,
                                     0x42c80000u, 0x3dcccccdu, 0x34000000u, 0x4b000001u, 0xc0000000u, 0x40400000u};
    return edges[rng() % (sizeof edges / sizeof edges[0])];
}
static uint64_t double_edge(std::mt19937& rng) {
    static const uint64_t edges[] = {0ull, 0x8000000000000000ull, 0x3ff0000000000000ull, 0xbff0000000000000ull, 0x400921fb54442d18ull, 0x3fe0000000000000ull,
                                     0x7ff0000000000000ull, 0xfff0000000000000ull, 0x7ff8000000000000ull, 0xfff8000000000000ull, 0x7ff4000000000000ull,
                                     0x0000000000000001ull, 0x000fffffffffffffull, 0x0010000000000000ull, 0x7fefffffffffffffull, 0xffefffffffffffffull,
                                     0x4059000000000000ull, 0x3fb999999999999aull, 0x47efffffe0000000ull, 0x3810000000000000ull, 0x3ff0000010000000ull,
                                     0x4008000000000000ull, 0xc000000000000000ull};
    return edges[rng() % (sizeof edges / sizeof edges[0])];
}
// 128 bits made of four float edges, two double edges or random bits.
static void sse_edge_lanes(std::mt19937& rng, uint32_t out[4]) {
    switch (rng() % 3) {
    case 0: for (unsigned k = 0; k != 4; ++k) out[k] = float_edge(rng); break;
    case 1: for (unsigned k = 0; k != 2; ++k) { const uint64_t d = double_edge(rng); out[2 * k] = uint32_t(d); out[2 * k + 1] = uint32_t(d >> 32); } break;
    default: for (unsigned k = 0; k != 4; ++k) out[k] = uint32_t(rng()); break;
    }
}

// One instruction per form for the dispatcher tests. Forms: 0 66 0F 13 and 1 0F 13 (MOVLPD/MOVLPS m64, xmm), 2 F3 0F 5C, 3 F2 0F 5C, 4 F3 0F 5E, 5 F2 0F 5E,
// 6 0F 2F, 7 66 0F 2F, 8 F3 0F 52, 9 F3 0F E6, 10 66 0F 5A, 11 9B, 12 F7 /7 (IDIV r/m32), 13 91..97 (XCHG eAX, r32), 14 a prefixed multi-byte NOP,
// 15 D2 /4../7 (count below 8 in CL), 16 12 (ADC r8, r/m8), 17 22 (AND r8, r/m8), 18 0F BC (BSF), 19 0F A3 (BT r/m32, r32), 20 DF /2, 21 DF /3,
// 22 DF /5, 23 DF /7 and 24 DF E0. `target` is the address a memory operand reaches; BT lands on it after its index has moved the operand.
constexpr unsigned SWEEP12_FORMS = 25;
struct Sweep12Form { std::vector<uint8_t> code; bool stores = false, memory = false, fpu = false; int divisor_reg = -1; };
static Sweep12Form sweep12_form(unsigned form, std::mt19937& rng, uint32_t regs[8], uint32_t target, bool force_memory, bool computed) {
    Sweep12Form f;
    if (form == 10) target &= ~15u;  // CVTPD2PS m128 is aligned for the host: a misaligned operand goes to the interpreter (own test)
    const bool memory = force_memory || (rng() & 1);
    auto operand = [&](std::vector<uint8_t> head, uint8_t field, bool mem, uint32_t address) {
        f.code = std::move(head); f.memory = mem;
        if (!mem) { f.code.push_back(uint8_t(0xC0 | (field << 3) | (rng() & 7))); return; }
        if (computed) { regs[EBX] = address; f.code.push_back(uint8_t((field << 3) | 3)); return; }
        const auto tail = plain_operand(rng, field, regs, address); f.code.insert(f.code.end(), tail.begin(), tail.end());
    };
    const uint8_t xmm = uint8_t(rng() & 7);
    switch (form) {
    case 0: operand({0x66, 0x0F, 0x13}, xmm, true, target); f.stores = true; break;
    case 1: operand({0x0F, 0x13}, xmm, true, target); f.stores = true; break;
    case 2: operand({0xF3, 0x0F, 0x5C}, xmm, memory, target); break;
    case 3: operand({0xF2, 0x0F, 0x5C}, xmm, memory, target); break;
    case 4: operand({0xF3, 0x0F, 0x5E}, xmm, memory, target); break;
    case 5: operand({0xF2, 0x0F, 0x5E}, xmm, memory, target); break;
    case 6: operand({0x0F, 0x2F}, xmm, memory, target); break;
    case 7: operand({0x66, 0x0F, 0x2F}, xmm, memory, target); break;
    case 8: operand({0xF3, 0x0F, 0x52}, xmm, memory, target); break;
    case 9: operand({0xF3, 0x0F, 0xE6}, xmm, memory, target); break;
    case 10: operand({0x66, 0x0F, 0x5A}, xmm, memory, target); break;
    case 11: f.code = {0x9B}; break;
    case 12:  // a register divisor is never EAX or EDX, which hold the dividend
        if (memory) operand({0xF7}, 7, true, target);
        else { static const uint8_t rms[] = {ECX, EBX, EBP, ESI, EDI}; f.divisor_reg = rms[rng() % 5]; f.code = {0xF7, uint8_t(0xF8 | f.divisor_reg)}; }
        break;
    case 13: f.code = {uint8_t(0x91 + rng() % 7)}; break;
    case 14: {
        static const std::vector<std::vector<uint8_t>> tails = {{0x00}, {0x40, 0x12}, {0x44, 0x00, 0x34}, {0x80, 1, 2, 3, 4}, {0x84, 0x00, 5, 6, 7, 8}, {0x05, 9, 10, 11, 12}, {0xC0}, {0x04, 0x25, 1, 2, 3, 4}};
        static const uint8_t prefixes[] = {0x66, 0x2E, 0x36, 0x3E, 0x26};
        const auto& tail = tails[rng() % tails.size()];
        const unsigned count = 1 + unsigned(rng() % (15 - 2 - tail.size()));  // the whole instruction stays within 15 bytes
        for (unsigned k = 0; k != count; ++k) f.code.push_back((rng() & 1) ? uint8_t(0x66) : prefixes[rng() % 5]);
        f.code.push_back(0x0F); f.code.push_back(0x1F); f.code.insert(f.code.end(), tail.begin(), tail.end());
        f.code.push_back(0x40);  // INC EAX: shows the block went on after the NOP
        break; }
    case 15: {
        const uint8_t group = uint8_t(4 + rng() % 4);
        operand({0xD2}, group, memory, target); f.stores = memory;
        regs[ECX] = (regs[ECX] & ~0xFFu) | uint32_t(rng() % 8) | (uint32_t(rng()) & 0xE0u);  // a masked count below 8, junk in the top three bits
        break; }
    case 16: operand({0x12}, uint8_t(rng() & 7), memory, target); break;
    case 17: operand({0x22}, uint8_t(rng() & 7), memory, target); break;
    case 18: operand({0x0F, 0xBC}, uint8_t(rng() & 7), memory, target); break;
    case 19: {
        static const uint8_t index_regs[] = {EAX, ECX, EDX, EBP, ESI, EDI};
        static const int32_t edges[] = {0, 1, 31, 32, 33, -1, -31, -32, -33, 0x7fffffff, int32_t(0x80000000u), 0x1000, -0x1000, 63, 64, -64, -65};
        const uint8_t index_reg = index_regs[rng() % 6];
        const int32_t index = (rng() & 1) ? edges[rng() % 17] : int32_t(rng() % 0x4001) - 0x2000;
        regs[index_reg] = uint32_t(index);
        // The interpreter reads the dword floor(index / 32) * 4 bytes from the operand: name an operand that lands on target.
        operand({0x0F, 0xA3}, index_reg, memory, memory ? target - 4u * uint32_t(index >> 5) : target);
        break; }
    case 20: operand({0xDF}, 2, true, target); f.stores = true; f.fpu = true; break;
    case 21: operand({0xDF}, 3, true, target); f.stores = true; f.fpu = true; break;
    case 22: operand({0xDF}, 5, true, target); f.fpu = true; break;
    case 23: operand({0xDF}, 7, true, target); f.stores = true; f.fpu = true; break;
    default: f.code = {0xDF, 0xE0}; f.fpu = true; break;
    }
    return f;
}
// An x87 stack for the DF forms: a control word with any rounding mode, stale condition codes, and values that round, tie and wrap the integer.
static Fpu sweep12_fpu(unsigned form, std::mt19937& rng) {
    Fpu fpu; fpu.cw = uint16_t(0x037f | ((rng() & 3u) << 10)); fpu.sw = uint16_t(rng() & 0x4700u);
    for (unsigned i = 0, depth = 1 + unsigned(rng() % 4); i != depth; ++i) {
        Wide v;
        if (form == 20 || form == 21) v = Wide(int(rng() % 80001) - 40000) + Wide(int(rng() % 8)) / 8;           // past the int16 range, with ties
        else if (form == 23) v = Wide(int64_t(uint64_t(rng()) << (rng() % 31))) * ((rng() & 1) ? 1 : -1) + Wide(int(rng() % 4)) / 2;  // up to 2^62
        else v = Wide(int(rng() % 199) - 99) + Wide(int(rng() % 4)) / 4;
        fpu.push(v);
    }
    return fpu;
}
// IDIV operands whose quotient fits: q * d plus a remainder of the dividend's sign. Returns the dividend.
static int64_t fitting_dividend(std::mt19937& rng, int32_t d) {
    const int64_t s = int64_t(int32_t(edge_value(rng))) * d, magnitude = d < 0 ? -int64_t(d) : int64_t(d);
    const int64_t r = magnitude > 1 ? int64_t(rng() % uint64_t(magnitude)) : 0;
    return s < 0 ? s - r : s + r;
}
// What the form reads from memory or from registers besides the random bytes: float edges, a zero BSF source, a fitting IDIV, the divisor.
static void sweep12_prepare(unsigned form, const Sweep12Form& f, std::mt19937& rng, uint32_t regs[8], uint8_t data[3 * PAGE], uint32_t target) {
    const uint32_t off = (form == 10 ? (target & ~15u) : target) - DATA;
    const bool inside = off <= 3 * PAGE - 16;  // an unmapped target lies past the three DATA pages
    if (form >= 2 && form <= 10 && f.memory && inside) {
        uint32_t lanes[4]; sse_edge_lanes(rng, lanes);
        for (unsigned k = 0; k != 16; ++k) data[off + k] = uint8_t(lanes[k / 4] >> (8 * (k % 4)));
    }
    if (form == 18 && rng() % 3 == 0) { if (!f.memory) regs[f.code[2] & 7] = 0; else if (inside) std::memset(data + off, 0, 4); }
    if (form == 12) {
        static const int32_t divisors[] = {1, -1, 2, -2, 3, -7, 0x10001, 0x7fffffff, int32_t(0x80000000u), 0x80, -0x80, 255};
        const int32_t d = (rng() & 1) ? divisors[rng() % 12] : int32_t(rng() | 1u);
        const int64_t n = fitting_dividend(rng, d);
        regs[EAX] = uint32_t(uint64_t(n)); regs[EDX] = uint32_t(uint64_t(n) >> 32);
        if (!f.memory) regs[f.divisor_reg] = uint32_t(d);
        else if (inside) for (unsigned k = 0; k != 4; ++k) data[off + k] = uint8_t(uint32_t(d) >> (8 * k));
    }
}

// Every new form through the dispatcher on plain and executable pages: translated with no interpreter fallback, the interpreter's registers, flags,
// XMM, x87 stack, memory and EIP, and every page generation moved as the interpreter moved it (a store into a PROT_X page advances that page's).
static void sweep12_dispatch_differential() {
    static RuntimeMachine translated, interpreted;
    std::mt19937 rng(0x53313244u); uint8_t data[3 * PAGE]; uint64_t cases = 0, code_stores = 0, unordered = 0, zero_sources = 0;
    translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
    constexpr unsigned stored_page = (DATA + PAGE) >> 12;
    for (unsigned n = 0; n != SWEEP12_FORMS * 2 * 400; ++n) {
        const unsigned form = n % SWEEP12_FORMS;
        const bool executable = ((n / SWEEP12_FORMS) & 1) != 0;
        uint8_t prot[3] = {PROT_R | PROT_W, uint8_t(PROT_R | PROT_W | (executable ? PROT_X : 0)), PROT_R | PROT_W};
        uint32_t regs[8], xmm[8][4];
        for (uint32_t& r : regs) r = byte_edge_reg(rng);
        for (auto& row : xmm) sse_edge_lanes(rng, row);
        fresh_data(rng, data);
        const uint32_t target = DATA + PAGE + uint32_t(rng() % (PAGE - 16));
        const Sweep12Form f = sweep12_form(form, rng, regs, target, false, false);
        sweep12_prepare(form, f, rng, regs, data, target);
        std::vector<uint8_t> code = f.code; code.push_back(0xF4);
        const std::string tag = " (form " + std::to_string(form) + (executable ? ", executable)" : ", plain)");
        const Fpu fpu = sweep12_fpu(form, rng);
        prepare_pages(translated, data, prot); prepare_pages(interpreted, data, prot);
        for (RuntimeMachine* m : {&translated, &interpreted}) { std::memcpy(m->cpu.xmm.r, xmm, sizeof xmm); m->cpu.fpu = fpu; }
        const Generations before_t = generations_of(translated), before_i = generations_of(interpreted);
        const uint64_t native_before = translated.cpu.translated_blocks, interpreted_before = translated.cpu.interpreted_blocks;
        const PairRun run = run_pair(translated, interpreted, code, regs, flags_with_af(rng, (rng() & 1) != 0), 0);
        if (run.translated_faulted || run.interpreted_faulted) throw std::runtime_error("sweep 12: access to accessible memory faulted" + tag);
        if (translated.cpu.translated_blocks == native_before || translated.cpu.interpreted_blocks != interpreted_before || !translated.cpu.dbt_fallbacks.empty())
            throw std::runtime_error("sweep 12: a new form fell back to the interpreter instead of translating" + tag);
        if (pair_state_differs(translated, interpreted, prot) || translated.cpu.eip != interpreted.cpu.eip ||
            std::memcmp(translated.cpu.xmm.r, interpreted.cpu.xmm.r, sizeof xmm) || (f.fpu && !same_fpu(translated.cpu.fpu, interpreted.cpu.fpu)))
            throw std::runtime_error("sweep 12: a new form differed from the interpreter" + tag);
        const Generations after_t = generations_of(translated), after_i = generations_of(interpreted);
        // The interpreter writes 64 bits a byte at a time (Memory::w64), one generation step each, where a block steps the page once, like every
        // other translated store: either way the page's cached code is retired, so a 64-bit store is only required to move it.
        const bool wide_store = form == 0 || form == 1 || form == 23;
        for (unsigned p = 0; p != WATCHED_PAGES; ++p) {
            const uint32_t moved_t = after_t.page[p] - before_t.page[p], moved_i = after_i.page[p] - before_i.page[p];
            const bool wrong = p == stored_page ? (f.stores ? (executable && (moved_t == 0 || (!wide_store && moved_t != moved_i))) : (moved_t != 0 || moved_i != 0)) : moved_t != moved_i;
            if (wrong) throw std::runtime_error("sweep 12: page " + std::to_string(p) + " generation moved by " + std::to_string(moved_t) +
                                                " where the interpreter moved it by " + std::to_string(moved_i) + tag);
        }
        if (f.stores && executable) ++code_stores;
        if ((form == 6 || form == 7) && (translated.cpu.eflags & (ZF | PF | CF)) == (ZF | PF | CF)) ++unordered;
        if (form == 18 && (translated.cpu.eflags & ZF)) ++zero_sources;  // ZF after BSF means the source was zero
        ++cases;
    }
    if (!unordered || !code_stores || !zero_sources) throw std::runtime_error("sweep 12: the dispatch test never reached an unordered compare, a store into code or a BSF");
    std::printf("X86-DBT PASS: MOVLPS/MOVLPD stores, SUBSS/SUBSD/DIVSS/DIVSD, COMISS/COMISD (%llu unordered), RSQRTSS, CVTDQ2PD, CVTPD2PS, FWAIT, IDIV, XCHG, prefixed NOPs, D2 shifts, ADC/AND r8, BSF, BT and DF forms translated and matched the interpreter, including %llu stores into PROT_X pages (%llu cases)\n",
                (unsigned long long)unordered, (unsigned long long)code_stores, (unsigned long long)cases);
}

// Faults of the new memory forms on unreadable, read-only, write-only, unmapped, straddling and short-of-the-end operands must be the interpreter's: the same address,
// registers, flags, XMM, x87 stack and memory, and a faulting instruction leaves every register, XMM register and readable byte as it was. SUBSS..DIVSD read 128 bits
// in the interpreter, so a scalar operand within 16 bytes of an unreadable page faults there and in the translated block alike. D2 on a PROT_W-only or PROT_R-only page
// must fault before it changes anything (it checks both).
static void sweep12_fault_differential() {
    static RuntimeMachine translated, interpreted;
    std::mt19937 rng(0x53313246u); uint8_t data[3 * PAGE]; uint64_t cases = 0, faults[SWEEP12_FORMS] = {};
    translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
    static const unsigned memory_forms[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 12, 15, 16, 17, 18, 19, 20, 21, 22, 23};
    const unsigned count = sizeof memory_forms / sizeof memory_forms[0];
    for (unsigned n = 0; n != count * 6 * 160; ++n) {
        const unsigned form = memory_forms[n % count], mode = (n / count) % 6;
        uint8_t prot[3] = {PROT_R | PROT_W, PROT_R | PROT_W, PROT_R | PROT_W};
        uint32_t target = DATA + PAGE + uint32_t(rng() % (PAGE - 16));
        switch (mode) {
        case 0: prot[1] = 0; break;
        case 1: prot[1] = PROT_R; break;
        case 2: prot[1] = PROT_W; break;
        case 3: target = DATA + 3 * PAGE + uint32_t(rng() % (PAGE - 16)); break;                          // unmapped
        case 4: prot[1] = 0; target = DATA + PAGE - 1 - uint32_t(rng() % 3); break;                      // straddles into the unreadable page
        default: prot[1] = 0; target = DATA + PAGE - 4 * (1 + uint32_t(rng() % 3)); break;               // a scalar operand ends where the page does
        }
        uint32_t regs[8], xmm[8][4];
        for (uint32_t& r : regs) r = byte_edge_reg(rng);
        for (auto& row : xmm) sse_edge_lanes(rng, row);
        regs[ESP] = DATA + 2 * PAGE + 0x100;
        fresh_data(rng, data);
        const Sweep12Form f = sweep12_form(form, rng, regs, target, true, (rng() & 1) != 0);
        sweep12_prepare(form, f, rng, regs, data, target);
        std::vector<uint8_t> code = f.code; code.push_back(0xF4);
        const std::string tag = " (form " + std::to_string(form) + ", mode " + std::to_string(mode) + ")";
        const Fpu fpu = sweep12_fpu(form, rng);
        prepare_pages(translated, data, prot); prepare_pages(interpreted, data, prot);
        for (RuntimeMachine* m : {&translated, &interpreted}) { std::memcpy(m->cpu.xmm.r, xmm, sizeof xmm); m->cpu.fpu = fpu; }
        const PairRun run = run_pair(translated, interpreted, code, regs, flags_with_af(rng, (rng() & 1) != 0), 0);
        if (run.translated_faulted != run.interpreted_faulted || (run.interpreted_faulted && run.translated_addr != run.interpreted_addr))
            throw std::runtime_error("sweep 12: the translated run did not fault like the interpreter" + tag);
        if (pair_state_differs(translated, interpreted, prot) || std::memcmp(translated.cpu.xmm.r, interpreted.cpu.xmm.r, sizeof xmm) ||
            (f.fpu && !same_fpu(translated.cpu.fpu, interpreted.cpu.fpu)))
            throw std::runtime_error("sweep 12: the state after the access differed from the interpreter" + tag);
        if (run.translated_faulted) {
            ++faults[form];
            if (std::memcmp(translated.cpu.reg, regs, sizeof regs) || std::memcmp(translated.cpu.xmm.r, xmm, sizeof xmm))
                throw std::runtime_error("sweep 12: a faulting instruction changed a register or XMM" + tag);
            for (unsigned i = 0; i != 3; ++i)
                if ((prot[i] & PROT_R) && std::memcmp(translated.memory.base() + DATA + i * PAGE, data + i * PAGE, PAGE))
                    throw std::runtime_error("sweep 12: a faulting instruction modified memory" + tag);
        }
        ++cases;
    }
    for (unsigned k = 0; k != count; ++k)
        if (!faults[memory_forms[k]]) throw std::runtime_error("sweep 12: form " + std::to_string(memory_forms[k]) + " never faulted");
    std::printf("X86-DBT PASS: unreadable, read-only, write-only, unmapped, straddling and page-end operands of the new memory forms faulted like the interpreter and changed nothing (%llu cases)\n",
                (unsigned long long)cases);
}

// IDIV r/m32 with a quotient that fits: both signs of dividend and divisor, 64-bit dividends, the extremes (a quotient of INT32_MIN, a divisor of -1 or INT32_MIN), in
// register and memory forms. IDIV changes no flag.
static void randomized_idiv32_differential() {
    std::mt19937 rng(0x49445633u); uint8_t data[3 * PAGE]; uint64_t cases = 0;
    static const int32_t divisors[] = {1, -1, 2, -2, 3, -3, 7, 0x10001, 0x7fffffff, int32_t(0x80000000u), 0x7fff, -0x8000};
    for (unsigned n = 0; n != 9000; ++n) {
        uint32_t regs[8]; for (uint32_t& r : regs) r = uint32_t(rng());
        for (uint8_t& b : data) b = uint8_t(rng());
        int32_t d = (n & 1) ? divisors[rng() % 12] : int32_t(rng());
        if (!d) d = 1;
        std::vector<uint8_t> code = {0xF7};
        if (n % 3 == 0) {
            static const uint8_t rms[] = {ECX, EBX, EBP, ESI, EDI};
            const uint8_t rm = rms[rng() % 5]; code.push_back(uint8_t(0xF8 | rm)); regs[rm] = uint32_t(d);
        } else if (n % 3 == 1) {
            const uint32_t address = DATA + 0x800 + 4 * uint32_t(rng() % 64);
            code.push_back(uint8_t((7 << 3) | 5)); append32(code, address);
            for (unsigned k = 0; k != 4; ++k) data[address - DATA + k] = uint8_t(uint32_t(d) >> (8 * k));
        } else {
            static const uint8_t bases[] = {1, 3, 5, 6, 7};
            const uint8_t base = bases[rng() % 5], disp = uint8_t(4 * (rng() % 16));
            regs[base] = DATA + 0x400; code.push_back(uint8_t(0x40 | (7 << 3) | base)); code.push_back(disp);
            for (unsigned k = 0; k != 4; ++k) data[0x400 + disp + k] = uint8_t(uint32_t(d) >> (8 * k));
        }
        const int64_t dividend = fitting_dividend(rng, d);
        regs[EAX] = uint32_t(uint64_t(dividend)); regs[EDX] = uint32_t(uint64_t(dividend) >> 32);
        runtime_compare(code, 1, rng, regs, 2u | (rng() & FLAG_MASK), data, cases);
    }
    std::printf("X86-DBT PASS: IDIV r/m32 with a fitting quotient, 64-bit dividends included, matched the interpreter (%llu cases)\n", (unsigned long long)cases);
}

// IDIV by zero, INT32_MIN / -1, a 64-bit dividend whose quotient needs more than 32 bits and INT64_MIN / -1 raise #DE through the interpreter, never a host SIGFPE, and
// leave EAX, EDX and every flag as they were (the INC ECX ahead of the IDIV in the same block is done, as in the interpreter).
static void idiv32_fault_differential() {
    static RuntimeMachine translated, interpreted;
    std::mt19937 rng(0x49444656u); uint64_t cases = 0;
    translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
    for (unsigned n = 0; n != 6400; ++n) {
        const unsigned kind = n % 4; const bool memory = (n & 4) != 0;
        int32_t d = 0; int64_t dividend = 0;
        switch (kind) {
        case 0: d = 0; dividend = int64_t(uint64_t(rng()) << (rng() % 32)) * ((rng() & 1) ? 1 : -1); break;
        case 1: d = -1; dividend = (rng() & 1) ? int64_t(INT32_MIN) : -int64_t(0x80000001ll + int64_t(rng() % 0x1000)); break;
        case 2: {
            do d = int32_t(edge_value(rng)); while (d == 0 || d == -1);
            const int64_t magnitude = d < 0 ? -int64_t(d) : int64_t(d);
            const int64_t q = 0x80000000ll + int64_t(rng() % 0x80000000ull) / (magnitude > 0x10000 ? 4 : 1);  // 2^31 and above
            dividend = ((rng() & 1) ? q : -q - 1) * d;
            if (magnitude > 0x40000000ll) dividend = (rng() & 1) ? int64_t(0x7fffffffffffffffll) : INT64_MIN + 1;
            break; }
        default: d = -1; dividend = (rng() & 1) ? INT64_MIN : int64_t(0x80000001ll + int64_t(rng() % 0x100000)); break;
        }
        // The case must really be a divide error: a zero divisor, or a quotient outside int32.
        if (d != 0) {
            const bool special = dividend == INT64_MIN && d == -1;
            if (!special) { const int64_t q = dividend / d; if (q >= INT32_MIN && q <= INT32_MAX) throw std::runtime_error("idiv fault test generated a fitting quotient"); }
        }
        uint32_t regs[8]; for (uint32_t& r : regs) r = uint32_t(rng());
        regs[EAX] = uint32_t(uint64_t(dividend)); regs[EDX] = uint32_t(uint64_t(dividend) >> 32);
        std::vector<uint8_t> code = {0x41};  // inc ecx
        uint8_t divisor_bytes[4]; for (unsigned k = 0; k != 4; ++k) divisor_bytes[k] = uint8_t(uint32_t(d) >> (8 * k));
        if (memory) { code.push_back(0xF7); code.push_back(uint8_t((7 << 3) | 5)); append32(code, DATA + 0x800); }
        else { static const uint8_t rms[] = {EBX, EBP, ESI, EDI}; const uint8_t rm = rms[rng() % 4]; code.push_back(0xF7); code.push_back(uint8_t(0xF8 | rm)); regs[rm] = uint32_t(d); }
        code.push_back(0xF4);
        const uint32_t flags = 2u | (rng() & FLAG_MASK);
        for (RuntimeMachine* m : {&translated, &interpreted}) {
            m->load(code); m->memory.write_bytes(DATA + 0x800, divisor_bytes, 4);
            m->cpu.clear_dbt_cache(); std::memcpy(m->cpu.reg, regs, sizeof regs); m->cpu.eflags = flags;
        }
        bool translated_faulted = false, interpreted_faulted = false;
        FaultKind translated_kind = FaultKind::AccessViolation, interpreted_kind = FaultKind::AccessViolation;
        const uint32_t stop = CODE + uint32_t(code.size() - 1);
        try { translated.cpu.run(stop); } catch (const Fault& fault) { translated_faulted = true; translated_kind = fault.kind; }
        try { interpreted.cpu.run(stop); } catch (const Fault& fault) { interpreted_faulted = true; interpreted_kind = fault.kind; }
        if (!translated_faulted || !interpreted_faulted || translated_kind != FaultKind::DivideError || interpreted_kind != FaultKind::DivideError)
            throw std::runtime_error("IDIV that overflows or divides by zero did not raise #DE through the interpreter");
        if (translated.cpu.reg[EAX] != regs[EAX] || translated.cpu.reg[EDX] != regs[EDX] || std::memcmp(translated.cpu.reg, interpreted.cpu.reg, sizeof regs) ||
            ((translated.cpu.eflags ^ interpreted.cpu.eflags) & FLAG_MASK) || translated.cpu.eip != interpreted.cpu.eip)
            throw std::runtime_error("IDIV fault changed EAX, EDX or a flag, or left the translated run in another state than the interpreter");
        ++cases;
    }
    std::printf("X86-DBT PASS: IDIV by zero, INT32_MIN / -1, quotient overflow and INT64_MIN / -1 raised #DE through the interpreter with EAX and EDX intact (%llu cases)\n",
                (unsigned long long)cases);
}

// SHL/SHR/SAR (and the /6 SAL alias) r/m8, CL for every CL 0..255 on AL..BH and memory with random incoming flags: a masked count below 8 is translated (CF, SF, ZF,
// PF from the host, OF for a count of one only, AF and the rest as they were; a masked zero changes no flag, CL = 0, 32, 64 and so on), and a masked count of 8 or
// more goes to the interpreter before anything changes. Memory is read and written either way.
static void shift_by_cl_every_count() {
    static RuntimeMachine translated, interpreted;
    std::mt19937 rng(0x5348434Cu); uint8_t data[3 * PAGE]; uint64_t native = 0, handed_over = 0;
    translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
    const uint8_t prot[3] = {PROT_R | PROT_W, PROT_R | PROT_W, PROT_R | PROT_W};
    for (unsigned group = 4; group != 8; ++group)
        for (unsigned cl = 0; cl != 256; ++cl)
            for (unsigned form = 0; form != 10; ++form)  // 0..7 AL..BH, 8..9 memory
                for (unsigned n = 0; n != 2; ++n) {
                    uint32_t regs[8]; for (uint32_t& r : regs) r = byte_edge_reg(rng);
                    fresh_data(rng, data);
                    std::vector<uint8_t> code = {0xD2};
                    if (form < 8) code.push_back(uint8_t(0xC0 | (group << 3) | form));
                    else { const auto tail = plain_operand(rng, uint8_t(group), regs, DATA + PAGE + uint32_t(rng() % (PAGE - 8))); code.insert(code.end(), tail.begin(), tail.end()); }
                    code.push_back(0xF4);
                    regs[ECX] = (regs[ECX] & ~0xffu) | cl;  // after the operand, which never uses ECX
                    prepare_pages(translated, data, prot); prepare_pages(interpreted, data, prot);
                    const uint64_t native_before = translated.cpu.translated_blocks, interpreted_before = translated.cpu.interpreted_blocks;
                    const PairRun run = run_pair(translated, interpreted, code, regs, flags_with_af(rng, (n & 1) != 0), 0);
                    const bool handed = translated.cpu.interpreted_blocks != interpreted_before;
                    if (run.translated_faulted || run.interpreted_faulted || pair_state_differs(translated, interpreted, prot) || translated.cpu.eip != interpreted.cpu.eip)
                        throw std::runtime_error("shift by CL: group " + std::to_string(group) + ", CL " + std::to_string(cl) + ", form " + std::to_string(form) + " differed from the interpreter");
                    if (handed != ((cl & 31) >= 8) || (!handed && translated.cpu.translated_blocks == native_before))
                        throw std::runtime_error("shift by CL: CL " + std::to_string(cl) + " was " + (handed ? "handed to the interpreter" : "translated") + " against the rule (a masked count of 8 or more goes to it)");
                    ++(handed ? handed_over : native);
                }
    std::printf("X86-DBT PASS: SHL/SHR/SAR/SAL r/m8, CL matched the interpreter for every CL 0..255 on AL..BH and memory (%llu translated, %llu handed over for a masked count of 8 or more)\n",
                (unsigned long long)native, (unsigned long long)handed_over);
}

// BSF and BT r/m32, r32 at the edges, through the straight translation: BSF of every single bit, of two bits and of zero (ZF alone changes, the destination of a zero
// source stays), in register and memory forms; BT with every register pair and with memory operands moved by indexes on the 32-bit boundaries, negative and large (CF
// alone changes; a register operand takes the index modulo 32).
static void bt_and_bsf_edge_differential() {
    std::mt19937 rng(0x42534654u); uint8_t data[3 * PAGE]; uint64_t cases = 0;
    for (unsigned n = 0; n != 3000; ++n) {
        uint32_t regs[8]; for (uint32_t& r : regs) r = uint32_t(rng());
        fresh_data(rng, data);
        const unsigned kind = n % 4, bit = n % 32;
        uint32_t source = kind == 0 ? 0u : kind == 1 ? 1u << bit : kind == 2 ? ((1u << bit) | (1u << (rng() % 32))) : uint32_t(rng());
        const uint8_t dst = uint8_t(rng() & 7);
        std::vector<uint8_t> code = {0x0F, 0xBC};
        if (n & 4) {
            const uint8_t rm = uint8_t(rng() & 7); code.push_back(uint8_t(0xC0 | (dst << 3) | rm)); regs[rm] = source;
        } else {
            const uint32_t address = DATA + PAGE + uint32_t(rng() % (PAGE - 8));
            const auto tail = plain_operand(rng, dst, regs, address); code.insert(code.end(), tail.begin(), tail.end());
            for (unsigned k = 0; k != 4; ++k) data[address - DATA + k] = uint8_t(source >> (8 * k));
        }
        runtime_compare(code, 1, rng, regs, flags_with_af(rng, (n & 1) != 0), data, cases);
    }
    static const int32_t indexes[] = {0, 1, 7, 8, 31, 32, 33, 63, 64, 65, -1, -2, -31, -32, -33, -63, -64, -65, 0x7fffffff, int32_t(0x80000000u), 0x7ffffff0, 0x1000, -0x1000, 0x20000, -0x20000};
    for (unsigned n = 0; n != 6000; ++n) {
        uint32_t regs[8]; for (uint32_t& r : regs) r = uint32_t(rng());
        fresh_data(rng, data);
        const int32_t index = (n % 5) ? indexes[rng() % 25] : int32_t(rng());
        const uint8_t index_reg = uint8_t(rng() & 7);
        std::vector<uint8_t> code = {0x0F, 0xA3};
        if (n & 1) {
            regs[index_reg] = uint32_t(index);
            code.push_back(uint8_t(0xC0 | (index_reg << 3) | (rng() & 7)));
        } else {
            static const uint8_t index_regs[] = {EAX, ECX, EDX, EBP, ESI, EDI};
            const uint8_t reg = index_regs[rng() % 6];
            const uint32_t landing = DATA + PAGE + 4 * uint32_t(rng() % (PAGE / 4 - 1));  // the dword the interpreter reads
            regs[reg] = uint32_t(index);
            const auto tail = plain_operand(rng, reg, regs, landing - 4u * uint32_t(index >> 5)); code.insert(code.end(), tail.begin(), tail.end());
        }
        runtime_compare(code, 1, rng, regs, flags_with_af(rng, (n & 2) != 0), data, cases);
    }
    std::printf("X86-DBT PASS: BSF (zero and every bit) and BT r/m32, r32 (register modulo 32, memory by the signed dword index) matched the interpreter in every flag (%llu cases)\n",
                (unsigned long long)cases);
}

// REPZ RET is RET, and XCHG EAX, ESP / EBP swap the guest stack and frame pointers. Through the dispatcher: the return lands where the interpreter's does, bytes after a
// REPZ RET are not run, an unreadable return slot faults at the interpreter's address (the block must carry the protection table for that), and a stack that was just
// swapped in takes the pushes that follow.
static void repz_ret_and_xchg_stack_differential() {
    static RuntimeMachine translated, interpreted;
    std::mt19937 rng(0x52455A52u); uint8_t data[3 * PAGE]; uint64_t cases = 0, faults = 0;
    translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
    for (unsigned n = 0; n != 900; ++n) {
        const bool plain = (n % 3) == 0, bad_stack = (n % 5) == 4;
        uint8_t prot[3] = {PROT_R | PROT_W, PROT_R | PROT_W, uint8_t(bad_stack ? 0 : PROT_R | PROT_W)};
        std::vector<uint8_t> code;
        if (n & 1) code.push_back(0x40);                    // INC EAX ahead of the RET in the same block
        if (!plain) code.push_back(0xF3);
        code.push_back(0xC3);
        if (n & 2) { code.push_back(0x40); code.push_back(0x40); }  // never run: the RET leaves first
        const uint32_t land = CODE + uint32_t(code.size());
        code.push_back(0xF4);
        uint32_t regs[8]; for (uint32_t& r : regs) r = uint32_t(rng());
        regs[ESP] = DATA + 2 * PAGE + 0x100 + 4 * uint32_t(rng() % 0x40);
        fresh_data(rng, data);
        for (unsigned k = 0; k != 4; ++k) data[regs[ESP] - DATA + k] = uint8_t(land >> (8 * k));
        prepare_pages(translated, data, prot); prepare_pages(interpreted, data, prot);
        const PairRun run = run_pair(translated, interpreted, code, regs, flags_with_af(rng, (n & 1) != 0), 0);
        if (run.translated_faulted != run.interpreted_faulted || (run.interpreted_faulted && run.translated_addr != run.interpreted_addr))
            throw std::runtime_error("REPZ RET: the translated run did not fault like the interpreter");
        if (pair_state_differs(translated, interpreted, prot) || translated.cpu.eip != interpreted.cpu.eip)
            throw std::runtime_error("REPZ RET: the state differed from the interpreter");
        if (run.interpreted_faulted) { ++faults; if (!bad_stack) throw std::runtime_error("REPZ RET faulted on a readable stack"); }
        else if (bad_stack || translated.cpu.eip != land || translated.cpu.reg[ESP] != regs[ESP] + 4 || !translated.cpu.dbt_fallbacks.empty())
            throw std::runtime_error("REPZ RET did not return to the stacked address, or was not translated");
        ++cases;
    }
    // XCHG EAX, ESP and EAX, EBP, then stack operations on what was swapped in.
    const std::vector<std::vector<uint8_t>> chains = {{0x94, 0x53, 0x59, 0xF4}, {0x94, 0x50, 0x5B, 0xF4}, {0x95, 0xC9, 0xF4}, {0x95, 0x8B, 0x45, 0x00, 0xF4}, {0x95, 0x94, 0xF4}, {0x97, 0x96, 0x92, 0xF4}};
    const uint8_t prot[3] = {PROT_R | PROT_W, PROT_R | PROT_W, PROT_R | PROT_W};
    for (size_t i = 0; i != chains.size(); ++i)
        for (unsigned n = 0; n != 40; ++n) {
            uint32_t regs[8]; for (uint32_t& r : regs) r = uint32_t(rng());
            regs[EAX] = DATA + 2 * PAGE + 0x200 + 4 * uint32_t(rng() % 0x40);  // the stack it becomes
            if (i == 2 || i == 3) regs[EAX] = DATA + 2 * PAGE + 0x400;
            fresh_data(rng, data);
            prepare_pages(translated, data, prot); prepare_pages(interpreted, data, prot);
            const uint64_t native_before = translated.cpu.translated_blocks;
            const PairRun run = run_pair(translated, interpreted, chains[i], regs, flags_with_af(rng, (n & 1) != 0), 0);
            if (run.translated_faulted || run.interpreted_faulted || pair_state_differs(translated, interpreted, prot) || translated.cpu.eip != interpreted.cpu.eip ||
                translated.cpu.translated_blocks == native_before || !translated.cpu.dbt_fallbacks.empty())
                throw std::runtime_error("XCHG chain " + std::to_string(i) + " differed from the interpreter or fell back");
            ++cases;
        }
    std::printf("X86-DBT PASS: REPZ RET matched RET (%llu faults on an unreadable return slot) and XCHG EAX, ESP / EBP fed the stack operations that followed (%llu cases)\n",
                (unsigned long long)faults, (unsigned long long)cases);
}

// A chain of 66 and segment prefixes in front of 0F 1F /0 from 1 to 13 prefixes, in every ModRM shape that fits in 15 bytes, is translated and runs as the NOP it is;
// one more byte (16) is left to the interpreter, which also runs it as a NOP.
static void nop_chain_differential() {
    static RuntimeMachine translated, interpreted;
    std::mt19937 rng(0x4E4F5043u); uint8_t data[3 * PAGE] = {}; uint64_t cases = 0, longest = 0;
    translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
    const uint8_t prot[3] = {PROT_R | PROT_W, PROT_R | PROT_W, PROT_R | PROT_W};
    static const std::vector<std::vector<uint8_t>> tails = {{0x00}, {0x40, 0x12}, {0x44, 0x00, 0x34}, {0x80, 1, 2, 3, 4}, {0x84, 0x00, 5, 6, 7, 8}, {0x05, 9, 10, 11, 12}, {0xC0}, {0x04, 0x25, 1, 2, 3, 4}};
    static const uint8_t prefixes[] = {0x66, 0x2E, 0x36, 0x3E, 0x26};
    for (const auto& tail : tails)
        for (unsigned count = 1; count + 2 + tail.size() <= 16; ++count)
            for (unsigned n = 0; n != 6; ++n) {
                std::vector<uint8_t> code;
                for (unsigned k = 0; k != count; ++k) code.push_back(n == 0 ? uint8_t(0x66) : prefixes[rng() % 5]);
                code.push_back(0x0F); code.push_back(0x1F); code.insert(code.end(), tail.begin(), tail.end());
                const size_t length = code.size();
                code.push_back(0x40); code.push_back(0xF4);
                uint32_t regs[8]; for (uint32_t& r : regs) r = uint32_t(rng());
                prepare_pages(translated, data, prot); prepare_pages(interpreted, data, prot);
                const uint64_t native_before = translated.cpu.translated_blocks;
                const PairRun run = run_pair(translated, interpreted, code, regs, flags_with_af(rng, (n & 1) != 0), 0);
                const bool fits = length <= 15;
                if (run.translated_faulted || run.interpreted_faulted || pair_state_differs(translated, interpreted, prot) || translated.cpu.eip != interpreted.cpu.eip ||
                    translated.cpu.reg[EAX] != regs[EAX] + 1)
                    throw std::runtime_error("prefixed NOP of " + std::to_string(length) + " bytes differed from the interpreter");
                if (fits != (translated.cpu.translated_blocks != native_before && translated.cpu.dbt_fallbacks.empty()))
                    throw std::runtime_error("prefixed NOP of " + std::to_string(length) + " bytes was " + (fits ? "not translated" : "translated past 15 bytes"));
                if (fits) longest = std::max<uint64_t>(longest, length);
                ++cases;
            }
    if (longest != 15) throw std::runtime_error("no prefixed NOP of exactly 15 bytes was translated");
    std::printf("X86-DBT PASS: 66 and segment prefix chains before 0F 1F /0 translated up to 15 bytes and ran as NOPs, a 16-byte chain fell back and still ran (%llu cases)\n",
                (unsigned long long)cases);
}

// Encodings of the new forms that stay with the interpreter (the register forms it has no behaviour for, prefixes that change the instruction, groups and widths that were
// not translated) and the ones that translate now; the fallbacks still execute as the interpreter does, faults included.
static void sweep12_fallback_contract() {
    std::vector<uint8_t> long_nop(13, 0x66); long_nop.insert(long_nop.end(), {0x0F, 0x1F, 0x00});    // 16 bytes
    std::vector<uint8_t> max_nop(12, 0x66); max_nop.insert(max_nop.end(), {0x0F, 0x1F, 0x00});       // 15 bytes
    const std::vector<std::vector<uint8_t>> falls = {
        {0x66, 0x0F, 0x13, 0xC1}, {0x0F, 0x13, 0xC1}, {0xF3, 0x0F, 0x13, 0x00}, {0xF2, 0x0F, 0x13, 0x00},                         // MOVLPD/MOVLPS register forms, F3/F2 0F 13
        {0x66, 0x0F, 0x5C, 0xC1}, {0x66, 0x0F, 0x5E, 0xC1}, {0x0F, 0x5E, 0xC1},                                                    // SUBPD/DIVPD/DIVPS
        {0xF3, 0x0F, 0x2F, 0xC1}, {0xF2, 0x0F, 0x2F, 0xC1}, {0xF2, 0x0F, 0x52, 0xC1}, {0x66, 0x0F, 0x52, 0xC1}, {0x0F, 0x52, 0xC1},    // F3/F2 COMIS, RSQRTPS family
        {0x66, 0x0F, 0xE6, 0xC1}, {0xF2, 0x0F, 0xE6, 0xC1}, {0x0F, 0xE6, 0xC1},                                                    // CVTTPD2DQ, CVTPD2DQ, an invalid form
        {0xF2, 0x0F, 0x5A, 0xC1},                                                                                                   // CVTSD2SS
        {0x66, 0x9B}, {0xF3, 0x9B}, {0x64, 0x9B}, {0x66, 0x91}, {0xF3, 0x91}, {0x64, 0x93}, {0xF2, 0x97}, {0xF0, 0x94},          // prefixed FWAIT and XCHG
        {0x66, 0xC3}, {0x64, 0xC3}, {0xF3, 0xC2, 0x04, 0x00},                                                                      // RETW, FS: RET, REPZ RET imm16 (REPNE RET translates)
        {0x66, 0xD2, 0xE0}, {0xF3, 0xD2, 0xE8}, {0x64, 0xD2, 0x20}, {0xF2, 0xD2, 0xF8},                                            // prefixed D2 shifts
        {0x66, 0x12, 0xC1}, {0xF3, 0x12, 0xC1}, {0x66, 0x22, 0xC1}, {0xF2, 0x22, 0x00}, {0x64, 0x22, 0x00}, {0xF0, 0x12, 0x00},   // prefixed ADC/AND r8
        {0xF3, 0x0F, 0xBC, 0xC1}, {0x66, 0x0F, 0xBC, 0xC1}, {0xF2, 0x0F, 0xBC, 0xC1}, {0x66, 0x0F, 0xA3, 0xC1}, {0xF3, 0x0F, 0xA3, 0xC1},  // TZCNT, 16-bit BSF/BT
        {0xDF, 0x08}, {0xDF, 0x20}, {0xDF, 0x30}, {0xDF, 0xE1}, {0xDF, 0xE7}, {0xDF, 0xC1}, {0xDF, 0xD0},                           // FISTTP, FBLD, FBSTP, DF /4 but E0, DF /0 /2 /3 register
        {0x66, 0x66, 0x0F, 0x1F, 0x08}, {0xF3, 0x66, 0x0F, 0x1F, 0x00}, {0x66, 0x64, 0x0F, 0x1F, 0x00}, {0x66, 0xF2, 0x2E, 0x0F, 0x1F, 0x00},  // chain with /1, F3, FS:, F2
        {0x66, 0x66, 0x0F, 0x1F}, {0x66, 0x2E, 0x0F, 0x1F, 0x84, 0x00}, {0x66, 0x66, 0x90}, {0x2E, 0x90}, {0x66, 0x2E, 0x0F, 0x18, 0x00},  // truncated, chain of another opcode
        long_nop,                                                                                                                    // 16 bytes
    };
    for (size_t i = 0; i != falls.size(); ++i) {
        bool fell_back = false;
        try { (void)dbt::runtime_translate(falls[i], CODE); } catch (const std::runtime_error&) { fell_back = true; }
        if (!fell_back) throw std::runtime_error("sweep 12: form " + std::to_string(i) + " was translated instead of falling back");
    }
    const std::vector<std::vector<uint8_t>> translates = {
        {0x66, 0x0F, 0x13, 0x00}, {0x0F, 0x13, 0x00}, {0x66, 0x0F, 0x13, 0x05, 0, 0, 0, 0}, {0x0F, 0x13, 0x44, 0x24, 0x08},     // MOVLPD/MOVLPS m64, xmm
        {0xF3, 0x0F, 0x5C, 0xC1}, {0xF2, 0x0F, 0x5C, 0x00}, {0xF3, 0x0F, 0x5E, 0xC1}, {0xF2, 0x0F, 0x5E, 0x00},                  // SUBSS SUBSD DIVSS DIVSD
        {0x0F, 0x2F, 0xC1}, {0x0F, 0x2F, 0x00}, {0x66, 0x0F, 0x2F, 0xC1}, {0x66, 0x0F, 0x2F, 0x05, 0, 0, 0, 0},                  // COMISS COMISD
        {0xF3, 0x0F, 0x52, 0xC1}, {0xF3, 0x0F, 0x52, 0x00}, {0xF3, 0x0F, 0xE6, 0xC1}, {0xF3, 0x0F, 0xE6, 0x00},                  // RSQRTSS CVTDQ2PD
        {0x66, 0x0F, 0x5A, 0xC1}, {0x66, 0x0F, 0x5A, 0x00},                                                                       // CVTPD2PS
        {0x9B}, {0xF7, 0xF8}, {0xF7, 0xF9}, {0xF7, 0x38}, {0xF7, 0x3D, 0, 0, 0, 0}, {0xF7, 0x7C, 0x24, 0x04},                   // FWAIT, IDIV
        {0x91}, {0x92}, {0x93}, {0x94}, {0x95}, {0x96}, {0x97},                                                                   // XCHG eAX, r32
        {0xF3, 0xC3}, {0xF3, 0xC3, 0x90}, {0xC3},                                                                                  // REPZ RET
        {0x66, 0x66, 0x66, 0x2E, 0x0F, 0x1F, 0x84, 0, 0, 0, 0, 0}, {0x66, 0x0F, 0x1F, 0x44, 0, 0}, {0x2E, 0x0F, 0x1F, 0x00}, {0x66, 0x66, 0x0F, 0x1F, 0xC0}, max_nop,  // NOP chains
        {0xD2, 0xE0}, {0xD2, 0xE1}, {0xD2, 0xE8}, {0xD2, 0xF0}, {0xD2, 0xF8}, {0xD2, 0xE4}, {0xD2, 0xFF}, {0xD2, 0x20}, {0xD2, 0x38}, {0xD2, 0x25, 0, 0, 0, 0},  // D2 /4../7
        {0x12, 0xC1}, {0x12, 0xE0}, {0x22, 0xFF}, {0x12, 0x00}, {0x22, 0x05, 0, 0, 0, 0}, {0x22, 0xE7},                         // ADC/AND r8, r/m8
        {0x0F, 0xBC, 0xC1}, {0x0F, 0xBC, 0x00}, {0x0F, 0xA3, 0xC1}, {0x0F, 0xA3, 0x00}, {0x0F, 0xA3, 0x04, 0x24},               // BSF, BT
        {0xDF, 0xE0}, {0xDF, 0x10}, {0xDF, 0x18}, {0xDF, 0x28}, {0xDF, 0x38}, {0xDF, 0x00},                                      // DF forms
    };
    for (size_t i = 0; i != translates.size(); ++i)
        try { (void)dbt::runtime_translate(translates[i], CODE); }
        catch (const std::runtime_error& e) { throw std::runtime_error("sweep 12: supported form " + std::to_string(i) + " did not translate: " + e.what()); }
    // End to end: the register forms of MOVLPS/MOVLPD fault in the interpreter (translated or not), and operands that stay with it at run time still give its result.
    static RuntimeMachine translated, interpreted;
    translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
    std::mt19937 rng(0x53313247u); uint8_t data[3 * PAGE]; const uint8_t prot[3] = {PROT_R | PROT_W, PROT_R | PROT_W, PROT_R | PROT_W};
    for (const auto& form : std::vector<std::vector<uint8_t>>{{0x0F, 0x13, 0xC1, 0xF4}, {0x66, 0x0F, 0x13, 0xC2, 0xF4}}) {
        uint32_t regs[8]; for (uint32_t& r : regs) r = uint32_t(rng());
        fresh_data(rng, data); prepare_pages(translated, data, prot); prepare_pages(interpreted, data, prot);
        translated.load(form); interpreted.load(form);
        for (RuntimeMachine* m : {&translated, &interpreted}) { m->cpu.clear_dbt_cache(); std::memcpy(m->cpu.reg, regs, sizeof regs); }
        FaultKind a = FaultKind::AccessViolation, b = FaultKind::AccessViolation; bool fa = false, fb = false;
        try { translated.cpu.run(CODE + uint32_t(form.size() - 1)); } catch (const Fault& fault) { fa = true; a = fault.kind; }
        try { interpreted.cpu.run(CODE + uint32_t(form.size() - 1)); } catch (const Fault& fault) { fb = true; b = fault.kind; }
        if (!fa || !fb || a != b || a != FaultKind::Unsupported) throw std::runtime_error("MOVLPS/MOVLPD register form did not fault as the interpreter does");
    }
    // CVTPD2PS from a misaligned address is translated but hands the instruction over at run time (the host form needs 16-byte alignment, the interpreter does not).
    for (unsigned n = 0; n != 200; ++n) {
        uint32_t regs[8], xmm[8][4]; for (uint32_t& r : regs) r = byte_edge_reg(rng);
        for (auto& row : xmm) sse_edge_lanes(rng, row);
        fresh_data(rng, data);
        const uint32_t address = DATA + PAGE + 1 + uint32_t(rng() % 14);  // never 16-byte aligned
        uint32_t lanes[4]; sse_edge_lanes(rng, lanes);
        for (unsigned k = 0; k != 16; ++k) data[address - DATA + k] = uint8_t(lanes[k / 4] >> (8 * (k % 4)));
        std::vector<uint8_t> code = {0x66, 0x0F, 0x5A, uint8_t(((rng() & 7) << 3) | 5)}; append32(code, address); code.push_back(0xF4);
        prepare_pages(translated, data, prot); prepare_pages(interpreted, data, prot);
        for (RuntimeMachine* m : {&translated, &interpreted}) std::memcpy(m->cpu.xmm.r, xmm, sizeof xmm);
        const uint64_t interpreted_before = translated.cpu.interpreted_blocks;
        const PairRun run = run_pair(translated, interpreted, code, regs, 2u | (rng() & FLAG_MASK), 0);
        if (run.translated_faulted || run.interpreted_faulted || pair_state_differs(translated, interpreted, prot) || std::memcmp(translated.cpu.xmm.r, interpreted.cpu.xmm.r, sizeof xmm) ||
            translated.cpu.interpreted_blocks == interpreted_before)
            throw std::runtime_error("sweep 12: a misaligned CVTPD2PS was not handed to the interpreter correctly");
    }
    std::printf("X86-DBT PASS: register forms, wrong prefixes, packed look-alikes, undefined x87 groups and over-long NOP chains of the Sweep #12 opcodes fell back (%zu forms) and %zu forms translated\n",
                falls.size(), translates.size());
}

// ---- Sweep #13 (issue #573): hot 16-bit forms, the remaining x87 D9 register forms, hot SSE and scalar conversions, XLATB, CWDE and LOCK memory atomics ----

// Forms: 0 66 0F B6 (MOVZX r16, r/m8), 1 66 0F BE (MOVSX r16, r/m8), 2 66 0F AF (IMUL r16, r/m16), 3 66 B8+r (MOV r16, imm16), 4 66 01..31 (ADD..XOR r/m16, r16),
// 5 66 03..33 (ADD..XOR r16, r/m16), 6 98 (CWDE), 7 D7 (XLATB), 8 66 0F 15 (UNPCKHPD), 9 66 0F EF (PXOR), 10 F3 0F 5A (CVTSS2SD), 11 F3 0F 2A (CVTSI2SS),
// 12 F3 0F 51 (SQRTSS), 13 F2 0F 51 (SQRTSD), 14 F2 0F 2C (CVTTSD2SI), 15 0F 5A (CVTPS2PD), 16 0F 5B (CVTDQ2PS), 17 F0 0F B1 (LOCK CMPXCHG), 18 F0 FF /0 (LOCK INC),
// 19 F0 FF /1 (LOCK DEC) and 20 F0 0F C1 (LOCK XADD). Every one is followed by XCHG EAX, ECX, which moves no flag and loses no value, so a store into code that
// leaves the block is seen to resume with the next instruction.
constexpr unsigned SWEEP13_FORMS = 21;
struct Sweep13Form { std::vector<uint8_t> code; bool stores = false, memory = false; };
static bool sweep13_aligned(unsigned form) { return form == 8 || form == 9 || form == 16; }  // the host forms take a 16-byte aligned operand only
static Sweep13Form sweep13_form(unsigned form, std::mt19937& rng, uint32_t regs[8], uint32_t target, bool force_memory, bool computed) {
    Sweep13Form f;
    if (sweep13_aligned(form)) target &= ~15u;  // a misaligned operand goes to the interpreter at run time (own test)
    const bool memory = force_memory || (rng() & 1) != 0;
    auto operand = [&](std::vector<uint8_t> head, uint8_t field, bool mem, uint32_t address) {
        f.code = std::move(head); f.memory = mem;
        if (!mem) { f.code.push_back(uint8_t(0xC0 | (field << 3) | (rng() & 7))); return; }
        if (computed) { regs[EBX] = address; f.code.push_back(uint8_t((field << 3) | 3)); return; }
        const auto tail = plain_operand(rng, field, regs, address); f.code.insert(f.code.end(), tail.begin(), tail.end());
    };
    const uint8_t reg = uint8_t(rng() & 7);
    switch (form) {
    case 0: operand({0x66, 0x0F, 0xB6}, reg, memory, target); break;
    case 1: operand({0x66, 0x0F, 0xBE}, reg, memory, target); break;
    case 2: operand({0x66, 0x0F, 0xAF}, reg, memory, target); break;
    case 3: f.code = {0x66, uint8_t(0xB8 + (rng() & 7)), uint8_t(rng()), uint8_t(rng())}; break;
    case 4: { static const uint8_t ops[] = {0x01, 0x09, 0x11, 0x19, 0x21, 0x29, 0x31}; operand({0x66, ops[rng() % 7]}, reg, memory, target); f.stores = f.memory; break; }
    case 5: { static const uint8_t ops[] = {0x03, 0x0B, 0x13, 0x1B, 0x23, 0x2B, 0x33}; operand({0x66, ops[rng() % 7]}, reg, memory, target); break; }
    case 6: f.code = {0x98}; break;
    case 7: f.code = {0xD7}; f.memory = true; break;
    case 8: operand({0x66, 0x0F, 0x15}, reg, memory, target); break;
    case 9: operand({0x66, 0x0F, 0xEF}, reg, memory, target); break;
    case 10: operand({0xF3, 0x0F, 0x5A}, reg, memory, target); break;
    case 11: operand({0xF3, 0x0F, 0x2A}, reg, memory, target); break;
    case 12: operand({0xF3, 0x0F, 0x51}, reg, memory, target); break;
    case 13: operand({0xF2, 0x0F, 0x51}, reg, memory, target); break;
    case 14: operand({0xF2, 0x0F, 0x2C}, reg, memory, target); break;
    case 15: operand({0x0F, 0x5A}, reg, memory, target); break;
    case 16: operand({0x0F, 0x5B}, reg, memory, target); break;
    case 17: operand({0xF0, 0x0F, 0xB1}, reg, true, target); f.stores = true; break;
    case 18: operand({0xF0, 0xFF}, 0, true, target); f.stores = true; break;
    case 19: operand({0xF0, 0xFF}, 1, true, target); f.stores = true; break;
    default: operand({0xF0, 0x0F, 0xC1}, reg, true, target); f.stores = true; break;
    }
    f.code.push_back(0x91);
    return f;
}
// What the form reads: float, double and integer lanes for the SSE operands, the XLATB table address, and a CMPXCHG operand that equals EAX half the time.
static void sweep13_prepare(unsigned form, Sweep13Form& f, std::mt19937& rng, uint32_t regs[8], uint8_t data[3 * PAGE], uint32_t target) {
    if (sweep13_aligned(form)) target &= ~15u;
    const uint32_t off = target - DATA;
    const bool inside = target >= DATA && off <= 3 * PAGE - 16;  // an unmapped target lies past the three DATA pages
    if (form == 7) regs[EBX] = target - (regs[EAX] & 0xffu);
    if (form >= 8 && form <= 16 && f.memory && inside) {
        uint32_t lanes[4]; sse_edge_lanes(rng, lanes);
        for (unsigned k = 0; k != 16; ++k) data[off + k] = uint8_t(lanes[k / 4] >> (8 * (k % 4)));
    }
    if (form == 17 && inside) {
        f.stores = (rng() & 1) != 0;
        if (f.stores) for (unsigned k = 0; k != 4; ++k) data[off + k] = uint8_t(regs[EAX] >> (8 * k));
    }
}

// Every new form through the dispatcher on plain and executable pages: translated with no interpreter fallback, the interpreter's registers, flags (AF included),
// XMM, memory and EIP, and every page generation moved as the interpreter moved it (a store into a PROT_X page advances that page's and leaves the block).
static void sweep13_dispatch_differential() {
    static RuntimeMachine translated, interpreted;
    std::mt19937 rng(0x53313344u); uint8_t data[3 * PAGE]; uint64_t cases = 0, code_stores = 0, hits = 0, misses = 0;
    translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
    constexpr unsigned stored_page = (DATA + PAGE) >> 12;
    for (unsigned n = 0; n != SWEEP13_FORMS * 2 * 500; ++n) {
        const unsigned form = n % SWEEP13_FORMS;
        const bool executable = ((n / SWEEP13_FORMS) & 1) != 0;
        uint8_t prot[3] = {PROT_R | PROT_W, uint8_t(PROT_R | PROT_W | (executable ? PROT_X : 0)), PROT_R | PROT_W};
        uint32_t regs[8], xmm[8][4];
        for (uint32_t& r : regs) r = form <= 5 ? word_edge_value(rng) : edge_value(rng);
        for (auto& row : xmm) sse_edge_lanes(rng, row);
        fresh_data(rng, data);
        const uint32_t target = DATA + PAGE + uint32_t(rng() % (PAGE - 16));
        Sweep13Form f = sweep13_form(form, rng, regs, target, false, false);
        sweep13_prepare(form, f, rng, regs, data, target);
        std::vector<uint8_t> code = f.code; code.push_back(0xF4);
        const std::string tag = " (form " + std::to_string(form) + (executable ? ", executable)" : ", plain)");
        prepare_pages(translated, data, prot); prepare_pages(interpreted, data, prot);
        for (RuntimeMachine* m : {&translated, &interpreted}) std::memcpy(m->cpu.xmm.r, xmm, sizeof xmm);
        const Generations before_t = generations_of(translated), before_i = generations_of(interpreted);
        const uint64_t native_before = translated.cpu.translated_blocks, interpreted_before = translated.cpu.interpreted_blocks;
        const PairRun run = run_pair(translated, interpreted, code, regs, flags_with_af(rng, (rng() & 1) != 0), 0);
        if (run.translated_faulted || run.interpreted_faulted) throw std::runtime_error("sweep 13: access to accessible memory faulted" + tag);
        if (translated.cpu.translated_blocks == native_before || translated.cpu.interpreted_blocks != interpreted_before || !translated.cpu.dbt_fallbacks.empty())
            throw std::runtime_error("sweep 13: a new form fell back to the interpreter instead of translating" + tag);
        if (pair_state_differs(translated, interpreted, prot) || translated.cpu.eip != interpreted.cpu.eip ||
            std::memcmp(translated.cpu.xmm.r, interpreted.cpu.xmm.r, sizeof xmm))
            throw std::runtime_error("sweep 13: a new form differed from the interpreter" + tag);
        const Generations after_t = generations_of(translated), after_i = generations_of(interpreted);
        for (unsigned p = 0; p != WATCHED_PAGES; ++p) {
            const uint32_t moved_t = after_t.page[p] - before_t.page[p], moved_i = after_i.page[p] - before_i.page[p];
            const bool wrong = p == stored_page ? (f.stores ? (executable && (moved_t == 0 || moved_t != moved_i)) : (moved_t != 0 || moved_i != 0)) : moved_t != moved_i;
            if (wrong) throw std::runtime_error("sweep 13: page " + std::to_string(p) + " generation moved by " + std::to_string(moved_t) +
                                                " where the interpreter moved it by " + std::to_string(moved_i) + tag);
        }
        if (f.stores && executable) ++code_stores;
        if (form == 17) { if (f.stores) ++hits; else ++misses; }
        ++cases;
    }
    if (!code_stores || !hits || !misses) throw std::runtime_error("sweep 13: the dispatch test never stored into code, hit a CMPXCHG or missed one");
    std::printf("X86-DBT PASS: 66 MOVZX/MOVSX/IMUL/MOV/ALU r16, CWDE, XLATB, UNPCKHPD, PXOR, CVTSS2SD, CVTSI2SS, SQRTSS/SQRTSD, CVTTSD2SI, CVTPS2PD, CVTDQ2PS and LOCK CMPXCHG (%llu hits, %llu misses)/INC/DEC/XADD translated and matched the interpreter, including %llu stores into PROT_X pages (%llu cases)\n",
                (unsigned long long)hits, (unsigned long long)misses, (unsigned long long)code_stores, (unsigned long long)cases);
}

// Faults of the new memory forms on unreadable, read-only, write-only, unmapped, straddling and page-end operands must be the interpreter's: the same address,
// registers, flags, XMM and memory. A faulting instruction leaves every register, XMM register and readable byte as it was, and the LOCK forms and 66 ALU
// read-modify-writes check PROT_R and PROT_W before they change anything. CMPXCHG on a read-only page faults only when the operand equals EAX.
static void sweep13_fault_differential() {
    static RuntimeMachine translated, interpreted;
    std::mt19937 rng(0x53313346u); uint8_t data[3 * PAGE]; uint64_t cases = 0, faults[SWEEP13_FORMS] = {};
    translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
    static const unsigned memory_forms[] = {0, 1, 2, 4, 5, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20};
    const unsigned count = sizeof memory_forms / sizeof memory_forms[0];
    for (unsigned n = 0; n != count * 6 * 160; ++n) {
        const unsigned form = memory_forms[n % count], mode = (n / count) % 6;
        uint8_t prot[3] = {PROT_R | PROT_W, PROT_R | PROT_W, PROT_R | PROT_W};
        uint32_t target = DATA + PAGE + uint32_t(rng() % (PAGE - 16));
        switch (mode) {
        case 0: prot[1] = 0; break;
        case 1: prot[1] = PROT_R; break;
        case 2: prot[1] = PROT_W; break;
        case 3: target = DATA + 3 * PAGE + uint32_t(rng() % (PAGE - 16)); break;                          // unmapped
        case 4: prot[1] = 0; target = DATA + PAGE - 1 - uint32_t(rng() % 3); break;                      // straddles into the unreadable page
        default: prot[1] = 0; target = DATA + PAGE - 4 * (1 + uint32_t(rng() % 3)); break;               // a dword operand ends where the page does
        }
        uint32_t regs[8], xmm[8][4];
        for (uint32_t& r : regs) r = form <= 5 ? word_edge_value(rng) : edge_value(rng);
        for (auto& row : xmm) sse_edge_lanes(rng, row);
        fresh_data(rng, data);
        Sweep13Form f = sweep13_form(form, rng, regs, target, true, (rng() & 1) != 0);
        sweep13_prepare(form, f, rng, regs, data, target);
        std::vector<uint8_t> code = f.code; code.push_back(0xF4);
        const std::string tag = " (form " + std::to_string(form) + ", mode " + std::to_string(mode) + ")";
        prepare_pages(translated, data, prot); prepare_pages(interpreted, data, prot);
        for (RuntimeMachine* m : {&translated, &interpreted}) std::memcpy(m->cpu.xmm.r, xmm, sizeof xmm);
        const PairRun run = run_pair(translated, interpreted, code, regs, flags_with_af(rng, (rng() & 1) != 0), 0);
        if (run.translated_faulted != run.interpreted_faulted || (run.interpreted_faulted && run.translated_addr != run.interpreted_addr))
            throw std::runtime_error("sweep 13: the translated run did not fault like the interpreter" + tag);
        if (pair_state_differs(translated, interpreted, prot) || std::memcmp(translated.cpu.xmm.r, interpreted.cpu.xmm.r, sizeof xmm))
            throw std::runtime_error("sweep 13: the state after the access differed from the interpreter" + tag);
        if (run.translated_faulted) {
            ++faults[form];
            if (std::memcmp(translated.cpu.reg, regs, sizeof regs) || std::memcmp(translated.cpu.xmm.r, xmm, sizeof xmm))
                throw std::runtime_error("sweep 13: a faulting instruction changed a register or XMM" + tag);
            for (unsigned i = 0; i != 3; ++i)
                if ((prot[i] & PROT_R) && std::memcmp(translated.memory.base() + DATA + i * PAGE, data + i * PAGE, PAGE))
                    throw std::runtime_error("sweep 13: a faulting instruction modified memory" + tag);
        }
        ++cases;
    }
    for (unsigned k = 0; k != count; ++k)
        if (!faults[memory_forms[k]]) throw std::runtime_error("sweep 13: form " + std::to_string(memory_forms[k]) + " never faulted");
    std::printf("X86-DBT PASS: unreadable, read-only, write-only, unmapped, straddling and page-end operands of the Sweep #13 memory forms faulted like the interpreter and changed nothing (%llu cases)\n",
                (unsigned long long)cases);
}

// LOCK CMPXCHG on a read-only page: a miss does not store, so it must not fault, must load EAX and set the CMP flags, and must be translated; a hit stores, so it
// must fault where the interpreter does with registers and memory untouched. The interpreter has set the flags by then, and the block hands the instruction to it.
static void lock_cmpxchg_readonly_hit_and_miss() {
    static RuntimeMachine translated, interpreted;
    std::mt19937 rng(0x4C434D58u); uint8_t data[3 * PAGE]; uint64_t hits = 0, misses = 0;
    translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
    const uint8_t prot[3] = {PROT_R | PROT_W, PROT_R, PROT_R | PROT_W};
    for (unsigned n = 0; n != 600; ++n) {
        const bool hit = (n & 1) != 0;
        uint32_t regs[8]; for (uint32_t& r : regs) r = edge_value(rng);
        const uint32_t target = DATA + PAGE + 4 * uint32_t(rng() % 0x3f0);
        fresh_data(rng, data);
        const uint32_t dword = hit ? regs[EAX] : (regs[EAX] ^ (1u << (rng() % 32)));
        for (unsigned k = 0; k != 4; ++k) data[target - DATA + k] = uint8_t(dword >> (8 * k));
        std::vector<uint8_t> code = {0xF0, 0x0F, 0xB1};
        const auto tail = plain_operand(rng, uint8_t(rng() & 7), regs, target); code.insert(code.end(), tail.begin(), tail.end());
        code.push_back(0xF4);
        prepare_pages(translated, data, prot); prepare_pages(interpreted, data, prot);
        const uint64_t interpreted_before = translated.cpu.interpreted_blocks;
        const PairRun run = run_pair(translated, interpreted, code, regs, flags_with_af(rng, (n & 2) != 0), 0);
        if (run.translated_faulted != run.interpreted_faulted || (run.interpreted_faulted && run.translated_addr != run.interpreted_addr) || run.interpreted_faulted != hit)
            throw std::runtime_error("LOCK CMPXCHG on a read-only page: only a hit may fault, and it must fault like the interpreter");
        if (pair_state_differs(translated, interpreted, prot)) throw std::runtime_error("LOCK CMPXCHG on a read-only page: the state differed from the interpreter");
        if (hit) {
            if (std::memcmp(translated.cpu.reg, regs, sizeof regs) || std::memcmp(translated.memory.base() + DATA, data, 3 * PAGE))
                throw std::runtime_error("LOCK CMPXCHG hit on a read-only page changed a register or memory");
            ++hits;
        } else {
            if (translated.cpu.reg[EAX] != dword || translated.cpu.interpreted_blocks != interpreted_before || !translated.cpu.dbt_fallbacks.empty())
                throw std::runtime_error("LOCK CMPXCHG miss on a read-only page did not load EAX natively");
            ++misses;
        }
    }
    std::printf("X86-DBT PASS: LOCK CMPXCHG on a read-only page faulted only on a hit, with the registers and memory untouched, and a miss loaded EAX in the translated block (%llu hits, %llu misses)\n",
                (unsigned long long)hits, (unsigned long long)misses);
}

// MOVZX/MOVSX r16, r/m8 for every destination and every source byte register (AH..BH included): the upper 16 bits of the destination stay, and every flag stays.
static void word_movzx_movsx_every_register() {
    std::mt19937 rng(0x57505a58u); uint8_t data[3 * PAGE] = {}; uint64_t cases = 0;
    for (uint8_t op2 : {uint8_t(0xB6), uint8_t(0xBE)})
        for (unsigned dst = 0; dst != 8; ++dst)
            for (unsigned src = 0; src != 8; ++src)
                for (unsigned n = 0; n != 24; ++n) {
                    uint32_t regs[8]; for (uint32_t& r : regs) r = byte_edge_reg(rng);
                    runtime_compare({0x66, 0x0F, op2, uint8_t(0xC0 | (dst << 3) | src)}, 1, rng, regs, flags_with_af(rng, (n & 1) != 0), data, cases);
                }
    std::printf("X86-DBT PASS: 66 0F B6 and 66 0F BE matched the interpreter for every destination and source byte register, upper halves and flags included (%llu cases)\n",
                (unsigned long long)cases);
}

// XLATB adds AL to EBX modulo 2^32 before it reads, and a sum that wraps into the unmapped first page faults where the interpreter does; AL alone is replaced.
static void xlatb_wraps_like_the_interpreter() {
    static RuntimeMachine translated, interpreted;
    std::mt19937 rng(0x584c4154u); uint8_t data[3 * PAGE]; uint64_t wrapped = 0, cases = 0;
    translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
    const uint8_t prot[3] = {PROT_R | PROT_W, PROT_R | PROT_W, PROT_R | PROT_W};
    for (unsigned n = 0; n != 400; ++n) {
        uint32_t regs[8]; for (uint32_t& r : regs) r = edge_value(rng);
        const bool wraps = (n & 1) != 0;
        regs[EAX] = (regs[EAX] & ~0xffu) | (wraps ? 0x40u + uint32_t(rng() % 0xc0) : uint32_t(rng() & 0xff));
        regs[EBX] = wraps ? 0xffffffffu - uint32_t(rng() % 0x20) : DATA + PAGE + uint32_t(rng() % 0x400);
        fresh_data(rng, data);
        prepare_pages(translated, data, prot); prepare_pages(interpreted, data, prot);
        const PairRun run = run_pair(translated, interpreted, {0xD7, 0xF4}, regs, flags_with_af(rng, (n & 2) != 0), 0);
        if (run.translated_faulted != run.interpreted_faulted || (run.interpreted_faulted && run.translated_addr != run.interpreted_addr))
            throw std::runtime_error("XLATB did not fault like the interpreter");
        if (pair_state_differs(translated, interpreted, prot)) throw std::runtime_error("XLATB differed from the interpreter");
        if (run.interpreted_faulted) { if (!wraps || std::memcmp(translated.cpu.reg, regs, sizeof regs)) throw std::runtime_error("XLATB faulted where it should not, or changed a register"); ++wrapped; }
        else if ((translated.cpu.reg[EAX] & ~0xffu) != (regs[EAX] & ~0xffu)) throw std::runtime_error("XLATB changed the upper 24 bits of EAX");
        ++cases;
    }
    if (!wrapped) throw std::runtime_error("XLATB never wrapped");
    std::printf("X86-DBT PASS: XLATB matched the interpreter, kept the upper 24 bits of EAX and faulted on a sum that wraps past 2^32 (%llu wrapped, %llu cases)\n",
                (unsigned long long)wrapped, (unsigned long long)cases);
}

// The aligned SSE forms (UNPCKHPD, PXOR, CVTDQ2PS) take a misaligned operand the interpreter accepts: the translated block hands the instruction over and the result
// is the interpreter's. CVTPS2PD reads 8 bytes with no alignment rule, so it stays in the translated block at every address.
static void sweep13_alignment_contract() {
    static RuntimeMachine translated, interpreted;
    std::mt19937 rng(0x414c4e31u); uint8_t data[3 * PAGE]; uint64_t cases = 0;
    translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
    const uint8_t prot[3] = {PROT_R | PROT_W, PROT_R | PROT_W, PROT_R | PROT_W};
    for (unsigned n = 0; n != 800; ++n) {
        const unsigned form = n % 4;  // 8, 9, 16 and 15
        const unsigned kind = form == 3 ? 15u : form == 2 ? 16u : form == 1 ? 9u : 8u;
        uint32_t regs[8], xmm[8][4];
        for (uint32_t& r : regs) r = edge_value(rng);
        for (auto& row : xmm) sse_edge_lanes(rng, row);
        fresh_data(rng, data);
        const uint32_t address = DATA + PAGE + 1 + uint32_t(rng() % 14);  // never 16-byte aligned
        uint32_t lanes[4]; sse_edge_lanes(rng, lanes);
        for (unsigned k = 0; k != 16; ++k) data[address - DATA + k] = uint8_t(lanes[k / 4] >> (8 * (k % 4)));
        std::vector<uint8_t> code = kind == 8 ? std::vector<uint8_t>{0x66, 0x0F, 0x15, uint8_t(((rng() & 7) << 3) | 5)} :
                                    kind == 9 ? std::vector<uint8_t>{0x66, 0x0F, 0xEF, uint8_t(((rng() & 7) << 3) | 5)} :
                                    kind == 16 ? std::vector<uint8_t>{0x0F, 0x5B, uint8_t(((rng() & 7) << 3) | 5)} :
                                                 std::vector<uint8_t>{0x0F, 0x5A, uint8_t(((rng() & 7) << 3) | 5)};
        append32(code, address); code.push_back(0xF4);
        prepare_pages(translated, data, prot); prepare_pages(interpreted, data, prot);
        for (RuntimeMachine* m : {&translated, &interpreted}) std::memcpy(m->cpu.xmm.r, xmm, sizeof xmm);
        const uint64_t native_before = translated.cpu.translated_blocks, interpreted_before = translated.cpu.interpreted_blocks;
        const PairRun run = run_pair(translated, interpreted, code, regs, flags_with_af(rng, (n & 4) != 0), 0);
        if (run.translated_faulted || run.interpreted_faulted || pair_state_differs(translated, interpreted, prot) || std::memcmp(translated.cpu.xmm.r, interpreted.cpu.xmm.r, sizeof xmm))
            throw std::runtime_error("sweep 13: a misaligned operand gave a different result from the interpreter");
        const bool handed_over = translated.cpu.interpreted_blocks != interpreted_before;
        if (translated.cpu.translated_blocks == native_before || handed_over != (kind != 15))
            throw std::runtime_error("sweep 13: a misaligned operand was handed to the interpreter when it should not be, or the reverse (form " + std::to_string(kind) + ")");
        ++cases;
    }
    std::printf("X86-DBT PASS: misaligned UNPCKHPD, PXOR and CVTDQ2PS operands were handed to the interpreter with its result, and CVTPS2PD stayed translated (%llu cases)\n",
                (unsigned long long)cases);
}

// An x87 value from the edge cases that matter to the D9 forms: signs and zeros, infinities and NaNs, denormals of the extended and double formats, halves and ties.
static Wide x87_edge(std::mt19937& rng) {
    static const Wide edges[] = {Wide(0), -Wide(0), Wide(1), Wide(-1), Wide(0.5), Wide(-0.5), Wide(2), Wide(-2.5), Wide(3), Wide(7.75), Wide(100), Wide(-1000.125),
                                 Wide(1e-300), Wide(1e300), Wide(HUGE_VAL), -Wide(HUGE_VAL), Wide(std::nan("")), -Wide(std::nan("")), std::ldexp(Wide(1), -16400),
                                 -std::ldexp(Wide(1), -16400), std::ldexp(Wide(1), -1040), Wide(3.14159265358979323846L), Wide(0.1), Wide(1.5), Wide(2.5), Wide(-0.75)};
    if (rng() % 3 == 0) return Wide(int(rng() % 2001) - 1000) / Wide(1 + rng() % 16);
    return edges[rng() % (sizeof edges / sizeof edges[0])];
}
// FNOP, FTST, FXAM, FLDL2T, FLDL2E, FLDPI, FLDLG2, FLDLN2, F2XM1, FYL2X, FPTAN, FPATAN, FXTRACT, FPREM1, FDECSTP, FINCSTP, FPREM, FYL2XP1, FSINCOS, FRNDINT, FSCALE,
// FSIN and FCOS against the interpreter: every x87 register bit, TOP, tags, control word, status word, general registers and flags, on stacks of every depth (empty
// and full included), any rounding control and stale condition codes.
static const uint8_t D9_FORMS[] = {0x10, 0x24, 0x25, 0x29, 0x2A, 0x2B, 0x2C, 0x2D, 0x30, 0x31, 0x32, 0x33, 0x34, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3B, 0x3C, 0x3D, 0x3E, 0x3F};
constexpr unsigned D9_COUNT = sizeof D9_FORMS / sizeof D9_FORMS[0];
static Fpu d9_stack(std::mt19937& rng, uint8_t form) {
    Fpu fpu; fpu.cw = uint16_t(0x037f | ((rng() & 3u) << 10)); fpu.sw = uint16_t(rng() & 0x4700u);
    for (unsigned i = 0, depth = unsigned(rng() % 9); i != depth; ++i) fpu.push(x87_edge(rng));
    if (rng() % 4 == 0) fpu.top = int(rng() & 7);
    if (rng() % 4 == 0) for (bool& e : fpu.empty) e = (rng() % 3) == 0;
    if (form == 0x3D) fpu.set(1, Wide(int(rng() % 4001) - 2000) + ((rng() & 1) ? Wide(0.5) : Wide(0)));  // the scale is a count, bounded here
    return fpu;
}
static void d9_register_forms_differential() {
    static RuntimeMachine translated, interpreted;
    std::mt19937 rng(0x44393130u); uint8_t data[3 * PAGE] = {}; uint64_t cases = 0, dispatched = 0;
    translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
    const uint8_t prot[3] = {PROT_R | PROT_W, PROT_R | PROT_W, PROT_R | PROT_W};
    for (unsigned n = 0; n != D9_COUNT * 700; ++n) {
        const uint8_t form = D9_FORMS[n % D9_COUNT];
        uint32_t regs[8]; for (uint32_t& r : regs) r = uint32_t(rng());
        const Fpu fpu = d9_stack(rng, form);
        const std::vector<uint8_t> code = {0xD9, uint8_t(0xC0 | form)};
        runtime_compare(code, 1, rng, regs, flags_with_af(rng, (n & 1) != 0), data, cases, FLAG_MASK, nullptr, &fpu);
        if ((n & 7) == 0) {  // and through the dispatcher, which must translate the form
            std::vector<uint8_t> block = code; block.push_back(0xF4);
            prepare_pages(translated, data, prot); prepare_pages(interpreted, data, prot);
            for (RuntimeMachine* m : {&translated, &interpreted}) m->cpu.fpu = fpu;
            const uint64_t native_before = translated.cpu.translated_blocks;
            const PairRun run = run_pair(translated, interpreted, block, regs, flags_with_af(rng, (n & 2) != 0), 0);
            if (run.translated_faulted || run.interpreted_faulted || translated.cpu.translated_blocks == native_before || !translated.cpu.dbt_fallbacks.empty() ||
                pair_state_differs(translated, interpreted, prot) || !same_fpu(translated.cpu.fpu, interpreted.cpu.fpu))
                throw std::runtime_error("D9 register form " + std::to_string(form) + " through the dispatcher differed from the interpreter or was not translated");
            ++dispatched;
        }
    }
    std::printf("X86-DBT PASS: FNOP, FTST, FXAM, the constant loads, F2XM1, FYL2X, FPTAN, FPATAN, FXTRACT, FPREM1, FDECSTP, FINCSTP, FPREM, FYL2XP1, FSINCOS, FRNDINT, FSCALE, FSIN and FCOS matched the interpreter bit for bit (%llu cases, %llu through the dispatcher)\n",
                (unsigned long long)cases, (unsigned long long)dispatched);
}

// Known answers, not only agreement between the two: FINCSTP raises TOP by one and FDECSTP lowers it (push lowers it), both wrapping between 7 and 0, and FPREM1
// is the IEEE remainder (quotient rounded to nearest) where FPREM truncates it: 7 against 4 gives -1 and 3. Checked in the interpreter and in the translated block.
static void d9_known_answers() {
    static RuntimeMachine translated, interpreted;
    translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
    const uint8_t prot[3] = {PROT_R | PROT_W, PROT_R | PROT_W, PROT_R | PROT_W};
    const uint32_t regs[8] = {};
    uint8_t data[3 * PAGE] = {};
    uint64_t checks = 0;
    auto run = [&](const Fpu& fpu, const std::vector<uint8_t>& code, int want_top, Wide want_st0) {
        std::vector<uint8_t> block = code; block.push_back(0xF4);
        prepare_pages(translated, data, prot); prepare_pages(interpreted, data, prot);
        for (RuntimeMachine* m : {&translated, &interpreted}) m->cpu.fpu = fpu;
        const uint64_t native_before = translated.cpu.translated_blocks;
        const PairRun r = run_pair(translated, interpreted, block, regs, 2, 0);
        if (r.translated_faulted || r.interpreted_faulted || translated.cpu.translated_blocks == native_before || !translated.cpu.dbt_fallbacks.empty())
            throw std::runtime_error("D9 known answer: the block faulted or was not translated");
        for (RuntimeMachine* m : {&translated, &interpreted})
            if (m->cpu.fpu.top != want_top || m->cpu.fpu.get(0) != want_st0)
                throw std::runtime_error(std::string("D9 known answer: wrong TOP or ST(0) in the ") + (m == &translated ? "translated block" : "interpreter"));
        ++checks;
    };
    Fpu two; two.push(Wide(10)); two.push(Wide(20));                  // ST(0) = 20, ST(1) = 10, TOP = 6
    run(two, {0xD9, 0xF7}, 7, Wide(10));                              // FINCSTP: TOP + 1, ST(0) is the older value
    run(two, {0xD9, 0xF7, 0xD9, 0xF6}, 6, Wide(20));                  // and FDECSTP puts it back
    run(two, {0xD9, 0xF6, 0xD9, 0xF7}, 6, Wide(20));
    Fpu low; low.top = 7; low.set(0, Wide(9)); low.top = 0;           // TOP = 0, with 9 in slot 7
    run(low, {0xD9, 0xF6}, 7, Wide(9));                               // FDECSTP wraps 0 to 7
    Fpu high; high.top = 0; high.set(0, Wide(3)); high.top = 7;       // TOP = 7, with 3 in slot 0
    run(high, {0xD9, 0xF7}, 0, Wide(3));                              // FINCSTP wraps 7 to 0
    Fpu pair; pair.push(Wide(4)); pair.push(Wide(7));                 // ST(0) = 7, ST(1) = 4
    run(pair, {0xD9, 0xF5}, 6, Wide(-1));                             // FPREM1
    run(pair, {0xD9, 0xF8}, 6, Wide(3));                              // FPREM
    std::printf("X86-DBT PASS: FINCSTP, FDECSTP (with TOP wrapping) and FPREM1 against FPREM gave the architectural answers in the interpreter and the translated block (%llu checks)\n",
                (unsigned long long)checks);
}

// runtime_xmm_mask names the XMM registers a block keeps in host registers. The general-register forms must add none: 66 0F B6, BE and AF, MOV r16, CWDE, XLATB and
// LOCK. CVTSI2SS names only its reg field (r/m is a general register or memory) and CVTTSD2SI only its r/m field, when that is a register (reg is the destination).
// The unprefixed 0F 5A and 0F 5B are XMM forms and are named in full.
static void sweep13_xmm_mask_contract() {
    uint64_t checked = 0;
    auto expect = [&](const std::vector<uint8_t>& code, unsigned want) {
        const unsigned got = dbt::runtime_xmm_mask(code);
        if (got != want) throw std::runtime_error("runtime_xmm_mask is " + std::to_string(got) + ", wanted " + std::to_string(want) + ", for the form starting " +
                                                  std::to_string(code[0]) + " " + std::to_string(code[1]) + " " + std::to_string(code.size() > 2 ? code[2] : 0));
        ++checked;
    };
    for (uint8_t op2 : {uint8_t(0xB6), uint8_t(0xBE), uint8_t(0xAF)}) {
        for (unsigned m = 0xC0; m != 0x100; ++m) expect({0x66, 0x0F, op2, uint8_t(m)}, 0);
        expect({0x66, 0x0F, op2, 0x05, 0x00, 0x00, 0x02, 0x00}, 0); expect({0x66, 0x0F, op2, 0x38}, 0); expect({0x66, 0x0F, op2, 0x7C, 0x24, 0x04}, 0);
    }
    for (unsigned r = 0; r != 8; ++r) { expect({0x66, uint8_t(0xB8 + r), 0x34, 0x12}, 0); }
    for (uint8_t op : {uint8_t(0x01), uint8_t(0x03), uint8_t(0x09), uint8_t(0x0B), uint8_t(0x11), uint8_t(0x13), uint8_t(0x19), uint8_t(0x1B), uint8_t(0x21), uint8_t(0x23),
                       uint8_t(0x29), uint8_t(0x2B), uint8_t(0x31), uint8_t(0x33)}) expect({0x66, op, 0xFF}, 0);
    expect({0x98}, 0); expect({0xD7}, 0);
    expect({0xF0, 0x0F, 0xB1, 0x05, 0, 0, 2, 0}, 0); expect({0xF0, 0x0F, 0xB1, 0x1B}, 0); expect({0xF0, 0xFF, 0x00}, 0); expect({0xF0, 0xFF, 0x4B, 0x08}, 0);
    expect({0xF0, 0x0F, 0xC1, 0x3B}, 0); expect({0xF0, 0x0F, 0xC1, 0x05, 0, 0, 2, 0}, 0);
    for (unsigned m = 0xC0; m != 0x100; ++m) {
        const unsigned reg = (m >> 3) & 7, rm = m & 7;
        expect({0xF3, 0x0F, 0x2A, uint8_t(m)}, 1u << reg);                       // CVTSI2SS: the r/m operand is a general register
        expect({0xF2, 0x0F, 0x2C, uint8_t(m)}, 1u << rm);                        // CVTTSD2SI: the reg operand is a general register
        expect({0x0F, 0x5A, uint8_t(m)}, (1u << reg) | (1u << rm));
        expect({0x0F, 0x5B, uint8_t(m)}, (1u << reg) | (1u << rm));
        expect({0x66, 0x0F, 0x15, uint8_t(m)}, (1u << reg) | (1u << rm));
        expect({0x66, 0x0F, 0xEF, uint8_t(m)}, (1u << reg) | (1u << rm));
        expect({0xF3, 0x0F, 0x5A, uint8_t(m)}, (1u << reg) | (1u << rm));
        expect({0xF3, 0x0F, 0x51, uint8_t(m)}, (1u << reg) | (1u << rm));
        expect({0xF2, 0x0F, 0x51, uint8_t(m)}, (1u << reg) | (1u << rm));
    }
    for (unsigned field = 0; field != 8; ++field) {
        const uint8_t memory_m = uint8_t((field << 3) | 5);  // [disp32]
        const std::vector<uint8_t> tail = {0x00, 0x00, 0x02, 0x00};
        auto with = [&](std::vector<uint8_t> head) { head.push_back(memory_m); head.insert(head.end(), tail.begin(), tail.end()); return head; };
        expect(with({0xF3, 0x0F, 0x2A}), 1u << field);   // CVTSI2SS from memory: only the destination
        expect(with({0xF2, 0x0F, 0x2C}), 0);             // CVTTSD2SI from memory: no XMM register at all
        expect(with({0x0F, 0x5A}), 1u << field); expect(with({0x0F, 0x5B}), 1u << field);
        expect(with({0x66, 0x0F, 0x15}), 1u << field); expect(with({0x66, 0x0F, 0xEF}), 1u << field);
        expect(with({0xF3, 0x0F, 0x5A}), 1u << field); expect(with({0xF3, 0x0F, 0x51}), 1u << field); expect(with({0xF2, 0x0F, 0x51}), 1u << field);
    }
    expect({0x66, 0x0F, 0xB6, 0xC1, 0x0F, 0x5A, 0xCA}, 0x06u);         // a general-register form in front of an XMM form changes nothing
    expect({0x0F, 0x5A, 0xCA, 0x66, 0x0F, 0xBE, 0xFF, 0x98, 0xD7}, 0x06u);
    expect({0xF3, 0x0F, 0x2A, 0xD5, 0xF2, 0x0F, 0x2C, 0xDE}, 0x04u | 0x40u);
    std::printf("X86-DBT PASS: runtime_xmm_mask kept 66 0F B6/BE/AF, MOV r16, ALU r16, CWDE, XLATB and LOCK forms out of the XMM mask, named only the XMM side of CVTSI2SS and CVTTSD2SI, and named 0F 5A and 0F 5B in full (%llu checks)\n",
                (unsigned long long)checked);
}

// What the new forms leave to the interpreter and what they translate now. The register forms of LDMXCSR and STMXCSR, and the other 0F AE groups, stay with the interpreter.
static void sweep13_fallback_contract() {
    const std::vector<std::vector<uint8_t>> falls = {
        {0x66, 0x98}, {0xF3, 0x98}, {0xF2, 0x98}, {0x64, 0x98}, {0xF0, 0x98}, {0x66, 0xD7}, {0xF3, 0xD7}, {0xF2, 0xD7}, {0x64, 0xD7}, {0xF0, 0xD7},          // prefixed CBW, CWDE, XLATB
        {0xF3, 0x0F, 0x2C, 0xC1}, {0xF3, 0x0F, 0x2D, 0xC1}, {0xF2, 0x0F, 0x2D, 0xC1}, {0x66, 0x0F, 0x2A, 0xC1}, {0x66, 0x0F, 0x2C, 0xC1},
        {0x0F, 0x2A, 0xC1}, {0x0F, 0x2C, 0xC1}, {0xF3, 0x0F, 0x2A},                                                                                       // other conversions, truncated
        {0xF2, 0x0F, 0x5A, 0xC1}, {0xF2, 0x0F, 0x5A, 0x00}, {0xF3, 0x0F, 0x5B, 0xC1}, {0xF2, 0x0F, 0x5B, 0xC1},                                           // CVTSD2SS, CVTTPS2DQ
        {0xF3, 0x0F, 0x15, 0xC1}, {0xF2, 0x0F, 0x15, 0xC1}, {0x0F, 0x15, 0xC1}, {0xF3, 0x0F, 0xEF, 0xC1}, {0xF2, 0x0F, 0xEF, 0xC1}, {0x0F, 0xEF, 0xC1},   // wrong prefixes on UNPCKHPD, PXOR
        {0x66, 0x0F, 0x51, 0xC1}, {0x0F, 0x51, 0xC1}, {0x66, 0x0F, 0x5B},                                                                                 // SQRTPD, SQRTPS
        {0x0F, 0xAE, 0xD8}, {0x0F, 0xAE, 0xD0}, {0x0F, 0xAE, 0xD1}, {0x0F, 0xAE, 0xDF},                                                                  // STMXCSR and LDMXCSR on a register
        {0xF0, 0x0F, 0xB1, 0xC1}, {0xF0, 0xFF, 0xC0}, {0xF0, 0xFF, 0xC8}, {0xF0, 0x0F, 0xC1, 0xC1}, {0xF0, 0x0F, 0xC1, 0xC8},                              // LOCK on registers
        {0xF0, 0xFF, 0x30}, {0xF0, 0xFF, 0x20}, {0xF0, 0xFF, 0x10}, {0xF0, 0xFF, 0x18}, {0xF0, 0xFF, 0x28}, {0xF0, 0xFF, 0x38},                            // LOCK FF /2../7
        {0xF0, 0x0F, 0xB0, 0x00}, {0xF0, 0x0F, 0xC0, 0x00}, {0xF0, 0xFE, 0x00}, {0xF0, 0xFE, 0x08}, {0xF0, 0x01, 0x08}, {0xF0, 0x0F, 0xC7, 0x08},       // byte forms, ADD, CMPXCHG8B
        {0xF0, 0x0F, 0xAB, 0x00}, {0xF0, 0x0F, 0xBA, 0x28, 0x01}, {0xF0, 0x0F, 0xB3, 0x00}, {0xF0, 0x87, 0x00}, {0xF0, 0xF7, 0x10},                         // BTS, BTR, XCHG, NOT
        {0x66, 0xF0, 0xFF, 0x00}, {0xF0, 0x66, 0xFF, 0x00}, {0xF0, 0xF0, 0xFF, 0x00}, {0xF2, 0xF0, 0xFF, 0x00}, {0xF3, 0xF0, 0x0F, 0xC1, 0x00},          // LOCK with another prefix
        {0x64, 0xF0, 0xFF, 0x00}, {0xF0, 0x64, 0xFF, 0x00}, {0xF0}, {0xF0, 0x0F}, {0xF0, 0x0F, 0xB1}, {0xF0, 0xFF}, {0xF0, 0xFF, 0x05, 0, 0},              // FS:, truncated
        {0x66, 0x0F, 0xB7, 0xC1}, {0x66, 0x0F, 0xBF, 0xC1}, {0xF3, 0x0F, 0xB6, 0xC1}, {0xF2, 0x0F, 0xBE, 0xC1}, {0xF3, 0x0F, 0xAF, 0xC1}, {0xF2, 0x0F, 0xAF, 0xC1},  // 16-bit look-alikes
        {0x66, 0xB8, 0x01}, {0x66, 0xBF}, {0x66, 0x0F, 0xAF}, {0x66, 0x0F, 0xB6}, {0x66, 0x01}, {0x66, 0x33, 0x05, 0, 0},                                 // truncated
        {0xF3, 0x66, 0xB8, 0x01, 0x00}, {0x66, 0xF3, 0x0F, 0xB6, 0xC1}, {0x66, 0x66, 0x0F, 0xAF, 0xC1}, {0xF2, 0x66, 0x01, 0xC1}, {0x64, 0x66, 0x01, 0x00},    // stacked prefixes
        {0xD9, 0xD1}, {0xD9, 0xDF}, {0xD9, 0xE2}, {0xD9, 0xE3}, {0xD9, 0xE6}, {0xD9, 0xE7}, {0xD9, 0xEF}, {0xD9, 0xD8},                                    // undefined D9 forms
    };
    for (size_t i = 0; i != falls.size(); ++i) {
        bool fell_back = false;
        try { (void)dbt::runtime_translate(falls[i], CODE); } catch (const std::runtime_error&) { fell_back = true; }
        if (!fell_back) throw std::runtime_error("sweep 13: form " + std::to_string(i) + " was translated instead of falling back");
    }
    const std::vector<std::vector<uint8_t>> translates = {
        {0x66, 0x0F, 0xB6, 0xC1}, {0x66, 0x0F, 0xB6, 0xFF}, {0x66, 0x0F, 0xB6, 0x05, 0, 0, 2, 0}, {0x66, 0x0F, 0xBE, 0xC4}, {0x66, 0x0F, 0xBE, 0x00}, {0x66, 0x0F, 0xBE, 0x3C, 0x24},
        {0x66, 0x0F, 0xAF, 0xC1}, {0x66, 0x0F, 0xAF, 0x05, 0, 0, 2, 0}, {0x66, 0x0F, 0xAF, 0x44, 0x24, 0x04}, {0x66, 0xB8, 0x34, 0x12}, {0x66, 0xBF, 0xFF, 0xFF}, {0x66, 0xBD, 0, 0},
        {0x66, 0x01, 0xC1}, {0x66, 0x01, 0x08}, {0x66, 0x03, 0x08}, {0x66, 0x09, 0xD8}, {0x66, 0x0B, 0x05, 0, 0, 2, 0}, {0x66, 0x11, 0x00}, {0x66, 0x13, 0xC1}, {0x66, 0x19, 0x07},
        {0x66, 0x1B, 0x07}, {0x66, 0x21, 0x04, 0x24}, {0x66, 0x23, 0xC1}, {0x66, 0x29, 0x05, 0, 0, 2, 0}, {0x66, 0x2B, 0xC1}, {0x66, 0x31, 0xC0}, {0x66, 0x33, 0x00}, {0x66, 0x39, 0x05, 0, 0, 2, 0},
        {0x98}, {0xD7}, {0xD9, 0xD0}, {0xD9, 0xE4}, {0xD9, 0xE5}, {0xD9, 0xE9}, {0xD9, 0xEA}, {0xD9, 0xEB}, {0xD9, 0xEC}, {0xD9, 0xED}, {0xD9, 0xF0}, {0xD9, 0xF1}, {0xD9, 0xF2}, {0xD9, 0xF3},
        {0xD9, 0xF4}, {0xD9, 0xF5}, {0xD9, 0xF6}, {0xD9, 0xF7}, {0xD9, 0xF8}, {0xD9, 0xF9}, {0xD9, 0xFB}, {0xD9, 0xFC}, {0xD9, 0xFD}, {0xD9, 0xFE}, {0xD9, 0xFF},
        {0x66, 0x0F, 0x15, 0xC1}, {0x66, 0x0F, 0x15, 0x00}, {0x66, 0x0F, 0xEF, 0xC1}, {0x66, 0x0F, 0xEF, 0x05, 0, 0, 2, 0},
        {0xF3, 0x0F, 0x5A, 0xC1}, {0xF3, 0x0F, 0x5A, 0x00}, {0xF3, 0x0F, 0x2A, 0xC1}, {0xF3, 0x0F, 0x2A, 0xC7}, {0xF3, 0x0F, 0x2A, 0x00}, {0xF3, 0x0F, 0x51, 0xC1}, {0xF3, 0x0F, 0x51, 0x00},
        {0xF2, 0x0F, 0x51, 0xC1}, {0xF2, 0x0F, 0x51, 0x00}, {0xF2, 0x0F, 0x2C, 0xC1}, {0xF2, 0x0F, 0x2C, 0xFE}, {0xF2, 0x0F, 0x2C, 0x00}, {0x0F, 0x5A, 0xC1}, {0x0F, 0x5A, 0x00},
        {0x0F, 0x5B, 0xC1}, {0x0F, 0x5B, 0x00}, {0x66, 0x0F, 0x5B, 0xC1}, {0x66, 0x0F, 0x5B, 0x00},
        {0x0F, 0xAE, 0x18}, {0x0F, 0xAE, 0x1D, 0, 0, 0, 0}, {0x0F, 0xAE, 0x10}, {0x0F, 0xAE, 0x5C, 0x24, 0x04},                                            // STMXCSR, LDMXCSR
        {0xF0, 0x0F, 0xB1, 0x00}, {0xF0, 0x0F, 0xB1, 0x0B}, {0xF0, 0x0F, 0xB1, 0x05, 0, 0, 2, 0}, {0xF0, 0x0F, 0xB1, 0x4C, 0x24, 0x04}, {0xF0, 0xFF, 0x00}, {0xF0, 0xFF, 0x08},
        {0xF0, 0xFF, 0x05, 0, 0, 2, 0}, {0xF0, 0xFF, 0x0D, 0, 0, 2, 0}, {0xF0, 0xFF, 0x43, 0x04}, {0xF0, 0x0F, 0xC1, 0x00}, {0xF0, 0x0F, 0xC1, 0x3B}, {0xF0, 0x0F, 0xC1, 0x05, 0, 0, 2, 0},
    };
    for (size_t i = 0; i != translates.size(); ++i)
        try { (void)dbt::runtime_translate(translates[i], CODE); }
        catch (const std::runtime_error& e) { throw std::runtime_error("sweep 13: supported form " + std::to_string(i) + " did not translate: " + e.what()); }
    // End to end: the LOCK forms on a register and CBW still run as the interpreter runs them.
    static RuntimeMachine translated, interpreted;
    translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
    std::mt19937 rng(0x53313347u); uint8_t data[3 * PAGE]; const uint8_t prot[3] = {PROT_R | PROT_W, PROT_R | PROT_W, PROT_R | PROT_W};
    for (const auto& form : std::vector<std::vector<uint8_t>>{{0xF0, 0x0F, 0xB1, 0xCA, 0xF4}, {0xF0, 0xFF, 0xC1, 0xF4}, {0xF0, 0x0F, 0xC1, 0xD3, 0xF4}, {0x66, 0x98, 0xF4}}) {
        for (unsigned n = 0; n != 50; ++n) {
            uint32_t regs[8]; for (uint32_t& r : regs) r = edge_value(rng);
            fresh_data(rng, data); prepare_pages(translated, data, prot); prepare_pages(interpreted, data, prot);
            const PairRun run = run_pair(translated, interpreted, form, regs, flags_with_af(rng, (n & 1) != 0), 0);
            if (run.translated_faulted != run.interpreted_faulted || pair_state_differs(translated, interpreted, prot) || translated.cpu.dbt_fallbacks.empty())
                throw std::runtime_error("sweep 13: a form left to the interpreter did not run as the interpreter runs it");
        }
    }
    std::printf("X86-DBT PASS: LDMXCSR and STMXCSR on registers, LOCK on registers and other opcodes, prefixed or truncated look-alikes and undefined D9 forms fell back (%zu forms) and %zu forms translated\n",
                falls.size(), translates.size());
}

// ---- UCOMISS, UNPCKLPD, MOVHPD, CVTSI2SD, PCMPEQB/W, PUNPCKLBW/WD, PMOVMSKB, XORPD, SHL/SHR/SAR r/m16 and r/m32 by CL, BSR, INC/DEC r/m16 and r16, JECXZ,
// REPNE RET and branch hints, MOVS and STOS (single and with REP) and PUSHFD ----

// One run of both machines on the same code, registers and flags: the same fault (or none), registers, flags, memory and EIP, and the XMM registers when asked.
// `want`: 1 the block ran natively with nothing handed to the interpreter, 2 the instruction was handed to the interpreter, 0 either.
struct DbtRun { PairRun run; bool native = false, handed = false; };
static DbtRun dbt_run(const std::string& tag, RuntimeMachine& translated, RuntimeMachine& interpreted, const std::vector<uint8_t>& code, const uint32_t regs[8],
                            uint32_t flags, const uint8_t prot[3], int want, bool compare_xmm, bool may_fault = false) {
    DbtRun r; const uint64_t native_before = translated.cpu.translated_blocks, interpreted_before = translated.cpu.interpreted_blocks;
    r.run = run_pair(translated, interpreted, code, regs, flags, 0);
    r.native = translated.cpu.translated_blocks != native_before; r.handed = translated.cpu.interpreted_blocks != interpreted_before;
    if (!may_fault && (r.run.translated_faulted || r.run.interpreted_faulted)) throw std::runtime_error("access to accessible memory faulted (" + tag + ")");
    if (r.run.translated_faulted != r.run.interpreted_faulted || (r.run.interpreted_faulted && r.run.translated_addr != r.run.interpreted_addr))
        throw std::runtime_error("the translated run did not fault like the interpreter (" + tag + ")");
    if (pair_state_differs(translated, interpreted, prot) || (!r.run.interpreted_faulted && translated.cpu.eip != interpreted.cpu.eip) ||
        (compare_xmm && std::memcmp(translated.cpu.xmm.r, interpreted.cpu.xmm.r, sizeof translated.cpu.xmm.r)))
        throw std::runtime_error("the state differed from the interpreter (" + tag + ")");
    if (want == 1 && (!r.native || r.handed || !translated.cpu.dbt_fallbacks.empty())) throw std::runtime_error("the form fell back to the interpreter instead of translating (" + tag + ")");
    if (want == 2 && !r.handed) throw std::runtime_error("the form was translated where the interpreter should have run it (" + tag + ")");
    return r;
}
static void dbt_set_xmm(RuntimeMachine& translated, RuntimeMachine& interpreted, const uint32_t xmm[8][4]) {
    for (RuntimeMachine* m : {&translated, &interpreted}) std::memcpy(m->cpu.xmm.r, xmm, sizeof m->cpu.xmm.r);
}

// Forms: 0 0F 2E, 1 66 0F 2E, 2 66 0F 14, 3 66 0F 16 (memory only), 4 F2 0F 2A, 5 66 0F 74, 6 66 0F 75, 7 66 0F 60, 8 66 0F 61, 9 66 0F D7 (register only), 10 66 0F 57.
constexpr unsigned WAVE14_SSE_FORMS = 11;
struct Wave14Sse { std::vector<uint8_t> code; bool memory = false; uint32_t target = 0; };
static Wave14Sse wave14_sse_form(unsigned form, std::mt19937& rng, uint32_t regs[8], uint32_t target, bool force_memory, bool computed) {
    static const std::vector<uint8_t> heads[WAVE14_SSE_FORMS] = {{0x0F, 0x2E}, {0x66, 0x0F, 0x2E}, {0x66, 0x0F, 0x14}, {0x66, 0x0F, 0x16}, {0xF2, 0x0F, 0x2A}, {0x66, 0x0F, 0x74},
                                                                  {0x66, 0x0F, 0x75}, {0x66, 0x0F, 0x60}, {0x66, 0x0F, 0x61}, {0x66, 0x0F, 0xD7}, {0x66, 0x0F, 0x57}};
    Wave14Sse f;
    if (form == 2 || (form >= 5 && form <= 8) || form == 10) target &= ~15u;  // the packed 128-bit memory forms take an aligned operand (a misaligned one has its own test)
    f.target = target;
    f.memory = form == 3 ? true : form == 9 ? false : (force_memory || (rng() & 1) != 0);
    const uint8_t field = uint8_t(rng() & 7);
    f.code = heads[form];
    if (!f.memory) f.code.push_back(uint8_t(0xC0 | (field << 3) | (rng() & 7)));
    else if (computed) { regs[EBX] = target; f.code.push_back(uint8_t((field << 3) | 3)); }
    else { const auto tail = plain_operand(rng, field, regs, target); f.code.insert(f.code.end(), tail.begin(), tail.end()); }
    f.code.push_back(0x91);
    return f;
}

// Every new SSE form against the interpreter: registers, flags (UCOMISS and UCOMISD set ZF, PF and CF and clear the rest), XMM registers and memory.
static void wave14_sse_dispatch_differential() {
    static RuntimeMachine translated, interpreted;
    std::mt19937 rng(0x57313453u); uint8_t data[3 * PAGE]; uint64_t cases = 0;
    translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
    const uint8_t prot[3] = {PROT_R | PROT_W, PROT_R | PROT_W, PROT_R | PROT_W};
    for (unsigned n = 0; n != WAVE14_SSE_FORMS * 800; ++n) {
        const unsigned form = n % WAVE14_SSE_FORMS;
        uint32_t regs[8], xmm[8][4];
        for (uint32_t& r : regs) r = edge_value(rng);
        for (auto& row : xmm) sse_edge_lanes(rng, row);
        fresh_data(rng, data);
        const Wave14Sse f = wave14_sse_form(form, rng, regs, DATA + PAGE + uint32_t(rng() % (PAGE - 16)), false, (rng() & 1) != 0);
        if (f.memory) { uint32_t lanes[4]; sse_edge_lanes(rng, lanes); std::memcpy(data + (f.target - DATA), lanes, 16); }
        std::vector<uint8_t> code = f.code; code.push_back(0xF4);
        dbt_set_xmm(translated, interpreted, xmm);
        prepare_pages(translated, data, prot); prepare_pages(interpreted, data, prot);
        dbt_run("SSE form " + std::to_string(form), translated, interpreted, code, regs, flags_with_af(rng, (rng() & 1) != 0), prot, 1, true);
        ++cases;
    }
    std::printf("X86-DBT PASS: UCOMISS/UCOMISD, UNPCKLPD, MOVHPD m64, CVTSI2SD, PCMPEQB/PCMPEQW, PUNPCKLBW/PUNPCKLWD, PMOVMSKB and XORPD translated and matched the interpreter (%llu cases)\n",
                (unsigned long long)cases);
}

// The same memory forms on unreadable, read-only, write-only, unmapped, straddling and page-end operands: the interpreter's fault, registers and XMM.
static void wave14_sse_fault_differential() {
    static RuntimeMachine translated, interpreted;
    std::mt19937 rng(0x57313454u); uint8_t data[3 * PAGE]; uint64_t cases = 0, faults = 0;
    translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
    static const unsigned memory_forms[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 10};
    const unsigned count = sizeof memory_forms / sizeof memory_forms[0];
    for (unsigned n = 0; n != count * 6 * 120; ++n) {
        const unsigned form = memory_forms[n % count], mode = (n / count) % 6;
        uint8_t prot[3] = {PROT_R | PROT_W, PROT_R | PROT_W, PROT_R | PROT_W};
        uint32_t target = DATA + PAGE + uint32_t(rng() % (PAGE - 16));
        switch (mode) {
        case 0: prot[1] = 0; break;
        case 1: prot[1] = PROT_W; break;
        case 2: target = DATA + 3 * PAGE + uint32_t(rng() % (PAGE - 16)); break;                    // unmapped
        case 3: prot[1] = 0; target = DATA + PAGE - 1 - uint32_t(rng() % 3); break;                // straddles into the unreadable page
        case 4: prot[1] = 0; target = DATA + PAGE - 4 * (1 + uint32_t(rng() % 3)); break;          // a dword operand ends where the page does
        default: break;                                                                              // readable: the same access must succeed
        }
        uint32_t regs[8], xmm[8][4];
        for (uint32_t& r : regs) r = edge_value(rng);
        for (auto& row : xmm) sse_edge_lanes(rng, row);
        fresh_data(rng, data);
        const Wave14Sse f = wave14_sse_form(form, rng, regs, target, true, (rng() & 1) != 0);
        std::vector<uint8_t> code = f.code; code.push_back(0xF4);
        uint32_t before[8]; std::memcpy(before, regs, sizeof before);
        dbt_set_xmm(translated, interpreted, xmm);
        prepare_pages(translated, data, prot); prepare_pages(interpreted, data, prot);
        const std::string tag = "SSE form " + std::to_string(form) + ", mode " + std::to_string(mode);
        const DbtRun r = dbt_run(tag, translated, interpreted, code, regs, flags_with_af(rng, (rng() & 1) != 0), prot, 0, true, true);
        if (r.run.translated_faulted) {
            ++faults;
            if (std::memcmp(translated.cpu.reg, before, sizeof before) || std::memcmp(translated.cpu.xmm.r, xmm, sizeof xmm))
                throw std::runtime_error("a faulting SSE form changed a register (" + tag + ")");
        }
        ++cases;
    }
    if (!faults) throw std::runtime_error("no SSE form ever faulted");
    std::printf("X86-DBT PASS: the SSE memory forms faulted like the interpreter on unreadable, write-only, unmapped, straddling and page-end operands and changed nothing (%llu cases, %llu faults)\n",
                (unsigned long long)cases, (unsigned long long)faults);
}

// A misaligned 128-bit operand of the packed forms goes to the interpreter, which takes any address.
static void wave14_sse_alignment_contract() {
    static RuntimeMachine translated, interpreted;
    std::mt19937 rng(0x57313455u); uint8_t data[3 * PAGE]; uint64_t handed_over = 0;
    translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
    const uint8_t prot[3] = {PROT_R | PROT_W, PROT_R | PROT_W, PROT_R | PROT_W};
    for (uint8_t op2 : {uint8_t(0x14), uint8_t(0x57), uint8_t(0x60), uint8_t(0x61), uint8_t(0x74), uint8_t(0x75)})
        for (unsigned n = 0; n != 60; ++n) {
            uint32_t regs[8], xmm[8][4];
            for (uint32_t& r : regs) r = edge_value(rng);
            for (auto& row : xmm) sse_edge_lanes(rng, row);
            fresh_data(rng, data);
            regs[EBX] = (DATA + PAGE + uint32_t(rng() % (PAGE - 32))) | (1u + uint32_t(rng() % 15));  // never 16-byte aligned
            const std::vector<uint8_t> code = {0x66, 0x0F, op2, uint8_t(((rng() & 7) << 3) | 3), 0xF4};  // op xmm, [ebx]
            dbt_set_xmm(translated, interpreted, xmm);
            prepare_pages(translated, data, prot); prepare_pages(interpreted, data, prot);
            const DbtRun r = dbt_run("misaligned 66 0F " + std::to_string(op2), translated, interpreted, code, regs, flags_with_af(rng, false), prot, 2, true);
            handed_over += r.handed;
        }
    std::printf("X86-DBT PASS: misaligned operands of UNPCKLPD, PCMPEQB/W, PUNPCKLBW/WD and XORPD went to the interpreter and matched it (%llu cases)\n", (unsigned long long)handed_over);
}

// runtime_xmm_mask names exactly the XMM registers a form uses: the general register of CVTSI2SD and PMOVMSKB is not one, a branch behind a hint prefix has no ModRM,
// and the new integer forms touch no XMM register at all.
static void wave14_xmm_mask_contract() {
    uint64_t checked = 0;
    auto expect = [&](const std::vector<uint8_t>& code, unsigned want) {
        const unsigned got = dbt::runtime_xmm_mask(code);
        if (got != want) throw std::runtime_error("runtime_xmm_mask is " + std::to_string(got) + ", wanted " + std::to_string(want) + ", for the form starting " +
                                                  std::to_string(code[0]) + " " + std::to_string(code.size() > 1 ? code[1] : 0) + " " + std::to_string(code.size() > 2 ? code[2] : 0));
        ++checked;
    };
    for (unsigned m = 0xC0; m != 0x100; ++m) {
        const unsigned reg = (m >> 3) & 7, rm = m & 7, both = (1u << reg) | (1u << rm);
        const uint8_t mm = uint8_t(m);
        expect({0x0F, 0x2E, mm}, both); expect({0x66, 0x0F, 0x2E, mm}, both);
        for (uint8_t op2 : {uint8_t(0x14), uint8_t(0x57), uint8_t(0x60), uint8_t(0x61), uint8_t(0x74), uint8_t(0x75)}) expect({0x66, 0x0F, op2, mm}, both);
        expect({0xF2, 0x0F, 0x2A, mm}, 1u << reg);   // CVTSI2SD: the r/m operand is a general register
        expect({0x66, 0x0F, 0xD7, mm}, 1u << rm);    // PMOVMSKB: the reg operand is a general register
    }
    for (unsigned field = 0; field != 8; ++field) {
        const uint8_t memory_m = uint8_t((field << 3) | 5);  // [disp32]
        auto with = [&](std::vector<uint8_t> head) { head.push_back(memory_m); head.insert(head.end(), {0x00, 0x00, 0x02, 0x00}); return head; };
        expect(with({0x0F, 0x2E}), 1u << field); expect(with({0x66, 0x0F, 0x2E}), 1u << field);
        for (uint8_t op2 : {uint8_t(0x14), uint8_t(0x16), uint8_t(0x57), uint8_t(0x60), uint8_t(0x61), uint8_t(0x74), uint8_t(0x75)}) expect(with({0x66, 0x0F, op2}), 1u << field);
        expect(with({0xF2, 0x0F, 0x2A}), 1u << field);
    }
    const std::vector<std::vector<uint8_t>> none = {
        {0xD3, 0xF8}, {0xD3, 0xE0}, {0xD3, 0xE9}, {0xD3, 0x38}, {0x66, 0xD1, 0xE0}, {0x66, 0xD1, 0x2D, 0, 0, 2, 0}, {0x66, 0xD3, 0xF8}, {0x66, 0xD3, 0x3B},
        {0x0F, 0xBD, 0xC1}, {0x0F, 0xBD, 0x05, 0, 0, 2, 0}, {0x0F, 0xBC, 0xD1}, {0x66, 0xFF, 0xC0}, {0x66, 0xFF, 0x0B}, {0x66, 0x40}, {0x66, 0x4F},
        {0xE3, 0x05}, {0xF2, 0xC3}, {0xF3, 0xC3}, {0xF3, 0x74, 0x05}, {0xF2, 0x7F, 0xFB},
        {0xF2, 0x0F, 0x84, 0x10, 0, 0, 0}, {0xF3, 0x0F, 0x85, 0x1A, 0, 0, 0}, {0xF2, 0x0F, 0x8F, 0xC9, 0xFF, 0xFF, 0xFF},    // the rel32 byte would be a ModRM naming XMM registers
        {0xA4}, {0xA5}, {0xAA}, {0xAB}, {0x66, 0xA5}, {0x66, 0xAB}, {0xF3, 0xA4}, {0xF3, 0xA5}, {0xF3, 0xAA}, {0xF3, 0xAB}, {0x9C},
    };
    for (const auto& code : none) expect(code, 0);
    expect({0x66, 0x0F, 0xD7, 0xC1, 0xF2, 0x0F, 0x2A, 0xD0}, 0x02u | 0x04u);  // PMOVMSKB eax, xmm1; CVTSI2SD xmm2, eax
    expect({0xD3, 0xF8, 0x0F, 0x2E, 0xCA, 0xE3, 0x05}, 0x06u);                 // an integer shift and a branch around UCOMISS xmm1, xmm2
    std::printf("X86-DBT PASS: runtime_xmm_mask named only the XMM side of CVTSI2SD and PMOVMSKB, both operands of UCOMISS and the packed forms, and no register for the shifts, bit scans, INC/DEC r16, branches, string forms and PUSHFD (%llu checks)\n",
                (unsigned long long)checked);
}

// SHL/SHR/SAR r/m32 by CL (D3), r/m16 by one (66 D1) and r/m16 by CL (66 D3) in register and memory forms, for every CL: the interpreter's flags (CF, SF, ZF and PF
// from the result, OF for a count of one only, AF and the rest kept, nothing at all for a masked count of zero, 32 and 64 included). A word shift by a masked count of 16
// or more is the one case left to the interpreter.
static void wave14_shift_differential() {
    static RuntimeMachine translated, interpreted;
    std::mt19937 rng(0x57313456u); uint8_t data[3 * PAGE]; uint64_t native = 0, handed_over = 0;
    translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
    const uint8_t prot[3] = {PROT_R | PROT_W, PROT_R | PROT_W, PROT_R | PROT_W};
    static const char* names[] = {"D3", "66 D1", "66 D3"};
    for (unsigned kind = 0; kind != 3; ++kind)
        for (unsigned group : {4u, 5u, 7u})
            for (unsigned cl = 0; cl < 256; cl += (kind == 1 ? 85 : 1))
                for (unsigned form = 0; form != 10; ++form)  // 0..7 registers, 8..9 memory
                    for (unsigned n = 0; n != 2; ++n) {
                        uint32_t regs[8]; for (uint32_t& r : regs) r = word_edge_value(rng);
                        fresh_data(rng, data);
                        std::vector<uint8_t> code;
                        if (kind) code.push_back(0x66);
                        code.push_back(kind == 1 ? 0xD1 : 0xD3);
                        if (form < 8) code.push_back(uint8_t(0xC0 | (group << 3) | form));
                        else { const auto tail = plain_operand(rng, uint8_t(group), regs, DATA + PAGE + uint32_t(rng() % (PAGE - 8))); code.insert(code.end(), tail.begin(), tail.end()); }
                        code.push_back(0xF4);
                        regs[ECX] = (regs[ECX] & ~0xffu) | cl;  // after the operand, which never uses ECX
                        prepare_pages(translated, data, prot); prepare_pages(interpreted, data, prot);
                        const bool word_by_cl = kind == 2, expect_handed = word_by_cl && (cl & 31) >= 16;
                        const std::string tag = std::string(names[kind]) + " /" + std::to_string(group) + ", CL " + std::to_string(cl) + ", form " + std::to_string(form);
                        const DbtRun r = dbt_run(tag, translated, interpreted, code, regs, flags_with_af(rng, (n & 1) != 0), prot, expect_handed ? 2 : 1, false);
                        if (expect_handed != r.handed) throw std::runtime_error("" + tag + (r.handed ? " was handed to the interpreter" : " was translated") + " against the rule (a masked word count of 16 or more goes to it)");
                        ++(r.handed ? handed_over : native);
                    }
    std::printf("X86-DBT PASS: SHL/SHR/SAR r/m32 by CL and r/m16 by one or CL matched the interpreter for every CL on registers and memory (%llu translated, %llu handed over for a masked word count of 16 or more)\n",
                (unsigned long long)native, (unsigned long long)handed_over);
}

// A shift of memory stores whatever it computes (a masked count of zero too), so a store into a PROT_X page moves that page's generation like the interpreter's and leaves the block.
static void wave14_shift_store_generation() {
    static RuntimeMachine translated, interpreted;
    std::mt19937 rng(0x57313457u); uint8_t data[3 * PAGE]; uint64_t cases = 0, code_stores = 0;
    translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
    constexpr unsigned stored_page = (DATA + PAGE) >> 12;
    for (unsigned n = 0; n != 1800; ++n) {
        const bool executable = (n & 1) != 0;
        const unsigned kind = (n / 2) % 3, group = std::vector<unsigned>{4, 5, 7}[(n / 6) % 3];
        uint8_t prot[3] = {PROT_R | PROT_W, uint8_t(PROT_R | PROT_W | (executable ? PROT_X : 0)), PROT_R | PROT_W};
        uint32_t regs[8]; for (uint32_t& r : regs) r = word_edge_value(rng);
        regs[EAX] = DATA + PAGE + uint32_t(rng() % (PAGE - 4)); regs[ECX] = (regs[ECX] & ~0xffu) | uint32_t(rng() % 40);
        fresh_data(rng, data);
        std::vector<uint8_t> code; if (kind) code.push_back(0x66);
        code.push_back(kind == 1 ? 0xD1 : 0xD3); code.push_back(uint8_t(group << 3)); code.push_back(0xF4);  // shl/shr/sar [eax], 1 or CL
        prepare_pages(translated, data, prot); prepare_pages(interpreted, data, prot);
        const Generations before_t = generations_of(translated), before_i = generations_of(interpreted);
        dbt_run("store form " + std::to_string(kind) + "/" + std::to_string(group), translated, interpreted, code, regs, flags_with_af(rng, (n & 4) != 0), prot, 0, false);
        const Generations after_t = generations_of(translated), after_i = generations_of(interpreted);
        for (unsigned p = 0; p != WATCHED_PAGES; ++p) {
            const uint32_t moved_t = after_t.page[p] - before_t.page[p], moved_i = after_i.page[p] - before_i.page[p];
            if (p == stored_page ? (executable && (moved_t == 0 || moved_t != moved_i)) : moved_t != moved_i)
                throw std::runtime_error("a shift store moved the generation of page " + std::to_string(p) + " by " + std::to_string(moved_t) + " where the interpreter moved it by " + std::to_string(moved_i));
        }
        code_stores += executable; ++cases;
    }
    std::printf("X86-DBT PASS: SHL/SHR/SAR [mem] by CL or one moved only the stored page's generation like the interpreter (%llu cases, %llu into PROT_X pages)\n", (unsigned long long)cases, (unsigned long long)code_stores);
}

// BSF and BSR of zero, single bits, two bits and noise, in register and memory forms: ZF alone changes and a zero source leaves the destination.
static void wave14_bit_scan_differential() {
    static RuntimeMachine translated, interpreted;
    std::mt19937 rng(0x57313458u); uint8_t data[3 * PAGE]; uint64_t cases = 0, zero_sources = 0;
    translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
    const uint8_t prot[3] = {PROT_R | PROT_W, PROT_R | PROT_W, PROT_R | PROT_W};
    for (unsigned n = 0; n != 6000; ++n) {
        const uint8_t op2 = (n & 1) ? 0xBD : 0xBC;
        uint32_t regs[8]; for (uint32_t& r : regs) r = uint32_t(rng());
        uint32_t value;
        switch ((n / 2) % 5) { case 0: value = 0; break; case 1: value = 1u << (rng() % 32); break; case 2: value = (1u << (rng() % 32)) | (1u << (rng() % 32)); break; case 3: value = uint32_t(rng()) >> (rng() % 32); break; default: value = uint32_t(rng()); }
        fresh_data(rng, data);
        std::vector<uint8_t> code = {0x0F, op2};
        const uint8_t dst = uint8_t(rng() & 7);
        if (rng() & 1) { const uint8_t src = uint8_t(rng() & 7); code.push_back(uint8_t(0xC0 | (dst << 3) | src)); regs[src] = value; }
        else {
            const uint32_t target = DATA + PAGE + uint32_t(rng() % (PAGE - 4));
            const auto tail = plain_operand(rng, dst, regs, target); code.insert(code.end(), tail.begin(), tail.end());
            for (unsigned k = 0; k != 4; ++k) data[target - DATA + k] = uint8_t(value >> (8 * k));
        }
        code.push_back(0xF4);
        prepare_pages(translated, data, prot); prepare_pages(interpreted, data, prot);
        dbt_run(std::string(op2 == 0xBC ? "BSF" : "BSR") + " of " + std::to_string(value), translated, interpreted, code, regs, flags_with_af(rng, (n & 4) != 0), prot, 1, false);
        zero_sources += value == 0; ++cases;
    }
    std::printf("X86-DBT PASS: BSF and BSR matched the interpreter, ZF alone changing and a zero source leaving the destination (%llu cases, %llu of zero)\n", (unsigned long long)cases, (unsigned long long)zero_sources);
}

// INC and DEC of r16 (66 40..4F) and r/m16 (66 FF /0, /1): CF kept, the upper half of a register kept, the flags of the 16-bit result; memory read and written.
static void wave14_incdec16_differential() {
    static RuntimeMachine translated, interpreted;
    std::mt19937 rng(0x57313459u); uint8_t data[3 * PAGE]; uint64_t cases = 0, code_stores = 0;
    translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
    constexpr unsigned stored_page = (DATA + PAGE) >> 12;
    for (unsigned n = 0; n != 9000; ++n) {
        const unsigned form = n % 6;  // 0 66 40..4F, 1 and 2 66 FF /0 and /1 on a register, 3 and 4 the same on memory, 5 a word that ends a page
        const bool executable = form >= 3 && ((n / 6) & 1) != 0;
        uint8_t prot[3] = {PROT_R | PROT_W, uint8_t(PROT_R | PROT_W | (executable ? PROT_X : 0)), PROT_R | PROT_W};
        uint32_t regs[8]; for (uint32_t& r : regs) r = word_edge_value(rng);
        fresh_data(rng, data);
        std::vector<uint8_t> code = {0x66};
        bool crosses = false;
        if (form == 0) code.push_back(uint8_t(0x40 + rng() % 16));
        else if (form <= 2) { code.push_back(0xFF); code.push_back(uint8_t(0xC0 | ((form - 1) << 3) | (rng() & 7))); }
        else {
            uint32_t target = DATA + PAGE + uint32_t(rng() % (PAGE - 2));
            if (form == 5) { target = DATA + 2 * PAGE - 1; crosses = true; }
            const uint8_t field = uint8_t(form == 4 ? 1 : (n & 1));
            code.push_back(0xFF); const auto tail = plain_operand(rng, field, regs, target); code.insert(code.end(), tail.begin(), tail.end());
        }
        code.push_back(0xF4);
        prepare_pages(translated, data, prot); prepare_pages(interpreted, data, prot);
        const Generations before_t = generations_of(translated), before_i = generations_of(interpreted);
        dbt_run("INC/DEC16 form " + std::to_string(form), translated, interpreted, code, regs, flags_with_af(rng, (n & 2) != 0) | ((n & 4) ? uint32_t(CF) : 0u), prot, crosses ? 2 : 1, false);
        const Generations after_t = generations_of(translated), after_i = generations_of(interpreted);
        for (unsigned p = 0; p != WATCHED_PAGES; ++p) {
            const uint32_t moved_t = after_t.page[p] - before_t.page[p], moved_i = after_i.page[p] - before_i.page[p];
            if (p == stored_page ? (executable && (moved_t == 0 || moved_t != moved_i)) : moved_t != moved_i)
                throw std::runtime_error("INC/DEC r/m16 moved the generation of page " + std::to_string(p) + " by " + std::to_string(moved_t) + " where the interpreter moved it by " + std::to_string(moved_i));
        }
        code_stores += executable; ++cases;
    }
    std::printf("X86-DBT PASS: INC/DEC r16 and r/m16 matched the interpreter with CF set and clear (%llu cases, %llu stores into PROT_X pages)\n", (unsigned long long)cases, (unsigned long long)code_stores);
}

// INC/DEC r/m16 on unreadable, read-only, unmapped and page-end words: the interpreter's fault, with every register and byte as it was.
static void wave14_incdec16_fault_differential() {
    static RuntimeMachine translated, interpreted;
    std::mt19937 rng(0x5731345Au); uint8_t data[3 * PAGE]; uint64_t faults = 0;
    translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
    for (unsigned n = 0; n != 2400; ++n) {
        uint8_t prot[3] = {PROT_R | PROT_W, PROT_R | PROT_W, PROT_R | PROT_W};
        uint32_t target = DATA + PAGE + uint32_t(rng() % (PAGE - 2));
        switch (n % 5) {
        case 0: prot[1] = 0; break;
        case 1: prot[1] = PROT_R; break;
        case 2: prot[1] = PROT_W; break;
        case 3: target = DATA + 3 * PAGE + uint32_t(rng() % (PAGE - 2)); break;
        default: prot[1] = 0; target = DATA + PAGE - 1; break;  // a word that starts on the readable page and ends on the unreadable one
        }
        uint32_t regs[8]; for (uint32_t& r : regs) r = word_edge_value(rng);
        fresh_data(rng, data);
        std::vector<uint8_t> code = {0x66, 0xFF}; const auto tail = plain_operand(rng, uint8_t(n & 1), regs, target); code.insert(code.end(), tail.begin(), tail.end()); code.push_back(0xF4);
        uint32_t before[8]; std::memcpy(before, regs, sizeof before);
        prepare_pages(translated, data, prot); prepare_pages(interpreted, data, prot);
        const DbtRun r = dbt_run("INC/DEC16 fault mode " + std::to_string(n % 5), translated, interpreted, code, regs, flags_with_af(rng, false), prot, 0, false, true);
        if (r.run.translated_faulted) {
            ++faults;
            if (std::memcmp(translated.cpu.reg, before, sizeof before)) throw std::runtime_error("a faulting INC/DEC r/m16 changed a register");
            for (unsigned i = 0; i != 3; ++i)
                if ((prot[i] & PROT_R) && std::memcmp(translated.memory.base() + DATA + i * PAGE, data + i * PAGE, PAGE)) throw std::runtime_error("a faulting INC/DEC r/m16 changed memory");
        }
    }
    if (!faults) throw std::runtime_error("INC/DEC r/m16 never faulted");
    std::printf("X86-DBT PASS: INC/DEC r/m16 faulted like the interpreter on unreadable, read-only, write-only, unmapped and page-straddling words and changed nothing (%llu faults)\n", (unsigned long long)faults);
}

// JECXZ tests ECX alone (ECX = 0x10000 has CX = 0 and is not zero), moves no flag, ends its block, and loops; branch hints on every Jcc are ignored and end the block too.
static void wave14_branch_forms_differential() {
    static RuntimeMachine translated, interpreted;
    std::mt19937 rng(0x5731345Bu); uint8_t data[3 * PAGE] = {};
    translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
    const uint8_t prot[3] = {PROT_R | PROT_W, PROT_R | PROT_W, PROT_R | PROT_W};
    uint64_t cases = 0, taken = 0;
    const std::vector<uint8_t> mov1 = {0xB8, 1, 0, 0, 0}, mov2 = {0xB8, 2, 0, 0, 0};
    auto block_length = [&](uint32_t want) {
        const auto it = translated.cpu.dbt_cache.find(CODE);
        if (it == translated.cpu.dbt_cache.end() || it->second.guest_length != want)
            throw std::runtime_error("the block at the branch is " + std::to_string(it == translated.cpu.dbt_cache.end() ? 0u : it->second.guest_length) + " bytes, wanted " + std::to_string(want));
    };
    for (unsigned n = 0; n != 1600; ++n) {  // JECXZ forward over a mov, taken and not taken
        static const uint32_t ecx_values[] = {0u, 1u, 0x10000u, 0x80000000u, 0xFFFFFFFFu, 0x100u};
        uint32_t regs[8]; for (uint32_t& r : regs) r = uint32_t(rng());
        regs[ECX] = ecx_values[n % 6];
        std::vector<uint8_t> code = {0xE3, 0x07}; code.insert(code.end(), mov1.begin(), mov1.end()); code.insert(code.end(), {0xEB, 0x05}); code.insert(code.end(), mov2.begin(), mov2.end()); code.push_back(0xF4);
        prepare_pages(translated, data, prot); prepare_pages(interpreted, data, prot);
        const DbtRun r = dbt_run("JECXZ", translated, interpreted, code, regs, flags_with_af(rng, (n & 1) != 0), prot, 1, false);
        if (r.run.translated_faulted || translated.cpu.reg[EAX] != (regs[ECX] == 0 ? 2u : 1u)) throw std::runtime_error("JECXZ took the wrong path for ECX " + std::to_string(regs[ECX]));
        block_length(2); taken += regs[ECX] == 0; ++cases;
    }
    for (unsigned n = 0; n != 400; ++n) {  // a counting loop closed by JECXZ at the top: backward JMP, forward JECXZ
        uint32_t regs[8]; for (uint32_t& r : regs) r = uint32_t(rng());
        regs[ECX] = uint32_t(rng() % 20); regs[EAX] = 0;
        const std::vector<uint8_t> code = {0xE3, 0x04, 0x40, 0x49, 0xEB, 0xFA, 0xF4};  // top: jecxz done; inc eax; dec ecx; jmp top; done:
        prepare_pages(translated, data, prot); prepare_pages(interpreted, data, prot);
        dbt_run("JECXZ loop", translated, interpreted, code, regs, flags_with_af(rng, (n & 1) != 0), prot, 0, false);
        if (translated.cpu.reg[EAX] != regs[ECX]) throw std::runtime_error("the JECXZ loop counted " + std::to_string(translated.cpu.reg[EAX]));
        ++cases;
    }
    for (uint8_t hint : {uint8_t(0xF2), uint8_t(0xF3)})  // F2 and F3 in front of every Jcc, rel8 and rel32, with the flags that take and skip it
        for (unsigned cc = 0; cc != 16; ++cc)
            for (unsigned n = 0; n != 24; ++n) {
                uint32_t regs[8]; for (uint32_t& r : regs) r = uint32_t(rng());
                for (unsigned wide = 0; wide != 2; ++wide) {
                    std::vector<uint8_t> code = {hint};
                    if (!wide) { code.push_back(uint8_t(0x70 + cc)); code.push_back(0x07); } else { code.push_back(0x0F); code.push_back(uint8_t(0x80 + cc)); code.insert(code.end(), {0x07, 0, 0, 0}); }
                    const uint32_t first = uint32_t(code.size());
                    code.insert(code.end(), mov1.begin(), mov1.end()); code.insert(code.end(), {0xEB, 0x05}); code.insert(code.end(), mov2.begin(), mov2.end()); code.push_back(0xF4);
                    prepare_pages(translated, data, prot); prepare_pages(interpreted, data, prot);
                    dbt_run(std::string(hint == 0xF2 ? "F2" : "F3") + " Jcc " + std::to_string(cc) + (wide ? " rel32" : " rel8"), translated, interpreted, code, regs, flags_with_af(rng, true), prot, 1, false);
                    block_length(first); taken += translated.cpu.reg[EAX] == 2; ++cases;
                }
            }
    std::printf("X86-DBT PASS: JECXZ (ECX alone, taken, not taken, looping) and F2/F3-hinted Jcc rel8 and rel32 translated, ended their blocks and matched the interpreter (%llu cases, %llu taken)\n",
                (unsigned long long)cases, (unsigned long long)taken);
}

// REPNE RET (F2 C3) and REPZ RET (F3 C3) are RET: the same return, ESP and fault on an unreadable slot as the interpreter, ending their block.
static void wave14_repne_ret_differential() {
    static RuntimeMachine translated, interpreted;
    std::mt19937 rng(0x5731345Cu); uint8_t data[3 * PAGE]; uint64_t cases = 0, faults = 0;
    translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
    for (unsigned n = 0; n != 1200; ++n) {
        const bool bad_stack = (n % 5) == 4;
        uint8_t prot[3] = {PROT_R | PROT_W, PROT_R | PROT_W, uint8_t(bad_stack ? 0 : PROT_R | PROT_W)};
        std::vector<uint8_t> code;
        if (n & 1) code.push_back(0x40);
        const uint8_t prefix = (n % 3) == 0 ? uint8_t(0xF2) : (n % 3) == 1 ? uint8_t(0xF3) : uint8_t(0);
        if (prefix) code.push_back(prefix);
        code.push_back(0xC3);
        const uint32_t ret_length = uint32_t(code.size());
        if (n & 2) { code.push_back(0x40); code.push_back(0x40); }  // never run: the RET leaves first
        const uint32_t land = CODE + uint32_t(code.size());
        code.push_back(0xF4);
        uint32_t regs[8]; for (uint32_t& r : regs) r = uint32_t(rng());
        regs[ESP] = DATA + 2 * PAGE + 0x100 + 4 * uint32_t(rng() % 0x40);
        fresh_data(rng, data);
        for (unsigned k = 0; k != 4; ++k) data[regs[ESP] - DATA + k] = uint8_t(land >> (8 * k));
        prepare_pages(translated, data, prot); prepare_pages(interpreted, data, prot);
        const DbtRun r = dbt_run("RET with prefix " + std::to_string(prefix), translated, interpreted, code, regs, flags_with_af(rng, (n & 1) != 0), prot, 0, false, true);
        if (r.run.interpreted_faulted) { ++faults; if (!bad_stack) throw std::runtime_error("REPNE RET faulted on a readable stack"); }
        else if (bad_stack || translated.cpu.eip != land || translated.cpu.reg[ESP] != regs[ESP] + 4 || !translated.cpu.dbt_fallbacks.empty())
            throw std::runtime_error("REPNE RET did not return to the stacked address, or was not translated");
        else {
            const auto it = translated.cpu.dbt_cache.find(CODE);
            if (it == translated.cpu.dbt_cache.end() || it->second.guest_length != ret_length) throw std::runtime_error("a prefixed RET did not end its block");
        }
        ++cases;
    }
    std::printf("X86-DBT PASS: F2 C3 and F3 C3 returned like RET, ended their block and faulted like the interpreter on an unreadable stack (%llu cases, %llu faults)\n", (unsigned long long)cases, (unsigned long long)faults);
}

// Does any element of a run of `count` elements of `size` bytes starting at `start` (descending when `down`) cross a 4 KiB page end?
static bool dbt_crosses(uint32_t start, unsigned size, uint32_t count, bool down) {
    for (uint32_t k = 0; k != count; ++k) {
        const uint32_t at = down ? start - k * size : start + k * size;
        if ((at & (PAGE - 1)) + size > PAGE) return true;
    }
    return false;
}

// MOVS and STOS of a byte, word and dword, once and with F3, forward and backward, over disjoint and overlapping ranges and counts around the loop limit: the interpreter's
// registers (ESI, EDI and ECX included), flags (DF kept) and memory. A count above the limit and an element across a page end go to the interpreter.
static void wave14_string_differential() {
    static RuntimeMachine translated, interpreted;
    std::mt19937 rng(0x5731345Du); uint8_t data[3 * PAGE]; uint64_t native = 0, handed_over = 0, backward = 0;
    translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
    const uint8_t prot[3] = {PROT_R | PROT_W, PROT_R | PROT_W, PROT_R | PROT_W};
    struct Form { std::vector<uint8_t> bytes; unsigned size; bool movs; };
    static const Form forms[] = {{{0xA4}, 1, true}, {{0xA5}, 4, true}, {{0x66, 0xA5}, 2, true}, {{0xAA}, 1, false}, {{0xAB}, 4, false}, {{0x66, 0xAB}, 2, false},
                                 {{0x66, 0xA4}, 1, true}, {{0x66, 0xAA}, 1, false}};
    static const uint32_t counts[] = {0, 1, 2, 3, 7, 8, 31, 63, 64, 65, 100, 300};
    for (unsigned n = 0; n != 8 * 2 * 12 * 2 * 12; ++n) {
        const Form& form = forms[n % 8];
        const bool rep = (n / 8) % 2 != 0, down = (n / 16) % 2 != 0;
        const uint32_t count = counts[(n / 32) % 12], effective = rep ? count : 1;
        const unsigned overlap = (n / 384) % 12;  // 0 disjoint, 1 the destination one element above the source, 2 two above, 3 one below, 4 the same range, 5.. disjoint again
        const uint32_t extent = effective * form.size;
        uint32_t esi = DATA + 0x80 + uint32_t(rng() % 0x400), edi = DATA + PAGE + 0x80 + uint32_t(rng() % 0x400);
        if (overlap == 1) edi = esi + form.size; else if (overlap == 2) edi = esi + 2 * form.size; else if (overlap == 3) edi = esi - form.size; else if (overlap == 4) edi = esi;
        if (!down && n % 7 == 0) esi = DATA + PAGE - 4 - uint32_t(rng() % 12);  // the source runs across the end of page 0 into page 1, both writable
        if (down) { esi += extent; edi += extent; }  // the first element is the highest
        uint32_t regs[8]; for (uint32_t& r : regs) r = uint32_t(rng());
        regs[ESI] = esi; regs[EDI] = edi; regs[ECX] = count;
        fresh_data(rng, data);
        std::vector<uint8_t> code = form.bytes;
        if (rep) code.insert(code.begin(), 0xF3);  // F3 66 A5 stacks two prefixes, which the translator leaves to the interpreter
        code.push_back(0xF4);
        const bool two_prefixes = rep && form.bytes[0] == 0x66;
        const uint32_t flags = (flags_with_af(rng, (n & 1) != 0) & ~uint32_t(DF)) | (down ? uint32_t(DF) : 0u);
        prepare_pages(translated, data, prot); prepare_pages(interpreted, data, prot);
        const bool crosses = dbt_crosses(edi, form.size, effective, down) || (form.movs && dbt_crosses(esi, form.size, effective, down));
        const bool expect_handed = two_prefixes || (rep && count > dbt::runtime_string_limit) || crosses;
        const std::string tag = std::string(rep ? "REP " : "") + (form.movs ? "MOVS" : "STOS") + std::to_string(form.size) + (down ? " DF" : "") + " count " + std::to_string(count) + " overlap " + std::to_string(overlap);
        const DbtRun r = dbt_run(tag, translated, interpreted, code, regs, flags, prot, expect_handed ? 2 : 1, false);
        if (r.run.translated_faulted || (translated.cpu.eflags & DF) != (flags & DF)) throw std::runtime_error("" + tag + " changed DF");
        ++(r.handed ? handed_over : native); backward += down;
    }
    std::printf("X86-DBT PASS: MOVSB/W/D and STOSB/W/D, single and REP, both directions and overlapping ranges matched the interpreter (%llu translated, %llu handed over for a long count, a page-end element or stacked prefixes, %llu backward)\n",
                (unsigned long long)native, (unsigned long long)handed_over, (unsigned long long)backward);
}

// A fault in the middle of a REP MOVS or STOS leaves ESI, EDI and ECX as of the last whole element and every byte before it stored, like the interpreter's element loop:
// a source or destination that crosses into an unreadable, read-only or write-only page, forward and backward, an element that straddles the page end, and a store into a
// page that is not writable.
static void wave14_string_fault_differential() {
    static RuntimeMachine translated, interpreted;
    std::mt19937 rng(0x5731345Eu); uint8_t data[3 * PAGE]; uint64_t cases = 0, faults = 0, partial = 0;
    translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
    struct Form { std::vector<uint8_t> bytes; unsigned size; bool movs, rep; };
    static const Form forms[] = {{{0xF3, 0xA4}, 1, true, true}, {{0xF3, 0xA5}, 4, true, true}, {{0x66, 0xA5}, 2, true, false}, {{0xF3, 0xAA}, 1, false, true},
                                 {{0xF3, 0xAB}, 4, false, true}, {{0xA4}, 1, true, false}, {{0xA5}, 4, true, false}, {{0xAB}, 4, false, false}};
    for (unsigned n = 0; n != 8 * 2 * 3 * 2 * 240; ++n) {
        const Form& form = forms[n % 8];
        const bool down = (n / 8) % 2 != 0, on_source = form.movs && (n / 16) % 3 == 0;  // which operand runs into the bad page
        const bool second_kind = (n / 48) % 2 != 0;                                      // which way the page denies the access
        const uint32_t count = form.rep ? 1 + uint32_t(rng() % 40) : 1;
        // Page 1 is the bad page. Ascending, the bad operand starts `before` elements (and `skew` bytes) short of the end of page 0 and runs up into it; descending, it starts
        // that far above the start of page 2 and runs down into it. The good operand sits in the middle of page 2 (ascending) or page 0 (descending).
        const uint32_t before = uint32_t(rng() % (count + 2)), skew = form.size == 1 ? 0u : uint32_t(rng() % form.size);
        const uint32_t bad_start = down ? DATA + 2 * PAGE + before * form.size + skew : DATA + PAGE - before * form.size - skew;
        const uint32_t good_start = down ? DATA + 0x800 : DATA + 2 * PAGE + 0x800;
        uint8_t prot[3] = {PROT_R | PROT_W, PROT_R | PROT_W, PROT_R | PROT_W};
        // A source may not be read (no access, or write only); a destination may not be written (no access, or read only).
        prot[1] = on_source ? (second_kind ? uint8_t(PROT_W) : uint8_t(0)) : (second_kind ? uint8_t(PROT_R) : uint8_t(0));
        uint32_t regs[8]; for (uint32_t& r : regs) r = uint32_t(rng());
        regs[ESI] = on_source ? bad_start : good_start; regs[EDI] = on_source ? good_start : bad_start; regs[ECX] = count;
        fresh_data(rng, data);
        std::vector<uint8_t> code = form.bytes; code.push_back(0xF4);
        const uint32_t flags = (flags_with_af(rng, false) & ~uint32_t(DF)) | (down ? uint32_t(DF) : 0u);
        prepare_pages(translated, data, prot); prepare_pages(interpreted, data, prot);
        const DbtRun r = dbt_run("string fault " + std::to_string(n), translated, interpreted, code, regs, flags, prot, 0, false, true);
        if (r.run.translated_faulted) {
            ++faults; partial += form.rep && translated.cpu.reg[ECX] != regs[ECX];
            if (translated.cpu.reg[ESI] != interpreted.cpu.reg[ESI] || translated.cpu.reg[EDI] != interpreted.cpu.reg[EDI] || translated.cpu.reg[ECX] != interpreted.cpu.reg[ECX])
                throw std::runtime_error("a string fault left ESI, EDI or ECX differently from the interpreter");
        }
        ++cases;
    }
    if (!faults || !partial) throw std::runtime_error("the string fault test never faulted, or never after a whole element");
    std::printf("X86-DBT PASS: MOVS and STOS faulted like the interpreter's element loop, partial ESI, EDI, ECX and stores included (%llu cases, %llu faults, %llu after whole elements)\n",
                (unsigned long long)cases, (unsigned long long)faults, (unsigned long long)partial);
}

// A store into a PROT_X page through MOVS or STOS retires the translated code on it: the instruction after a REP STOSB that rewrites it must run as rewritten, and the page's
// generation moves as the interpreter moves it.
static void wave14_string_store_into_code() {
    static RuntimeMachine translated, interpreted;
    translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
    std::mt19937 rng(0x5731345Fu); uint64_t cases = 0;
    struct Variant { const char* name; std::vector<uint8_t> op; unsigned size; bool movs; };
    static const Variant variants[] = {{"STOSB", {0xAA}, 1, false}, {"REP STOSB", {0xF3, 0xAA}, 1, false}, {"REP STOSD", {0xF3, 0xAB}, 4, false}, {"STOSD", {0xAB}, 4, false},
                                       {"REP MOVSB", {0xF3, 0xA4}, 1, true}, {"MOVSB", {0xA4}, 1, true}, {"REP MOVSD", {0xF3, 0xA5}, 4, true},
                                       {"REP STOSW", {0x66, 0xF3, 0xAB}, 2, false}, {"REP MOVSW", {0x66, 0xF3, 0xA5}, 2, true}};
    for (unsigned n = 0; n != 9 * 3 * 40; ++n) {
        const Variant& v = variants[n % 9];
        const bool rep = std::find(v.op.begin(), v.op.end(), uint8_t(0xF3)) != v.op.end();
        const uint32_t elements = rep ? 1 + (n / 9) % 2 : 1, written = elements * v.size;  // at most the eight INC EAX bytes below
        // mov edi, TARGET; [mov esi, SOURCE]; mov ecx, N; mov eax, 0x48484848; <string op>; TARGET: eight INC EAX; stop. The stores turn INC EAX (40) into DEC EAX (48).
        std::vector<uint8_t> code = {0xBF, 0, 0, 0, 0};
        if (v.movs) code.insert(code.end(), {0xBE, 0, 0, 0, 0});
        code.insert(code.end(), {0xB9, uint8_t(elements), 0, 0, 0, 0xB8, 0x48, 0x48, 0x48, 0x48});
        code.insert(code.end(), v.op.begin(), v.op.end());
        const uint32_t target = CODE + uint32_t(code.size());
        for (unsigned k = 0; k != 8; ++k) code.push_back(0x40);
        code.push_back(0xF4);
        for (unsigned k = 0; k != 4; ++k) code[1 + k] = uint8_t(target >> (8 * k));
        if (v.movs) { const uint32_t source = DATA + 0x100; for (unsigned k = 0; k != 4; ++k) code[6 + k] = uint8_t(source >> (8 * k)); }
        uint8_t data[3 * PAGE]; std::memset(data, 0x48, sizeof data);  // what MOVS copies, as STOS stores AL = 0x48
        const uint8_t prot[3] = {PROT_R | PROT_W, PROT_R | PROT_W, PROT_R | PROT_W};
        uint32_t regs[8]; for (uint32_t& r : regs) r = uint32_t(rng());
        const uint32_t flags = flags_with_af(rng, (n & 1) != 0) & ~uint32_t(DF);
        std::array<uint32_t, 2> generation_moves = {};
        for (unsigned which = 0; which != 2; ++which) {
            RuntimeMachine& m = which ? interpreted : translated;
            m.load(code); m.memory.protect(CODE, PAGE, PROT_R | PROT_W | PROT_X);  // the program is writable and executable, so it can rewrite itself
            m.cpu.clear_dbt_cache(); m.cpu.dbt_fallbacks.clear();
            std::memcpy(m.cpu.reg, regs, sizeof m.cpu.reg); m.cpu.eflags = flags; m.cpu.fs_base = 0;
            prepare_pages(m, data, prot);
            const uint32_t before = m.memory.page_generation(CODE);
            m.cpu.run(CODE + uint32_t(code.size() - 1));
            generation_moves[which] = m.memory.page_generation(CODE) - before;
        }
        if (std::memcmp(translated.cpu.reg, interpreted.cpu.reg, sizeof translated.cpu.reg) || translated.cpu.eip != interpreted.cpu.eip ||
            std::memcmp(translated.memory.base() + CODE, interpreted.memory.base() + CODE, PAGE) || ((translated.cpu.eflags ^ interpreted.cpu.eflags) & FLAG_MASK))
            throw std::runtime_error(std::string(v.name) + " into code differed from the interpreter");
        // Stale translated code would still add eight; the rewritten bytes subtract one each, so EAX ends at 0x48484848 + (8 - written) - written.
        if (translated.cpu.reg[EAX] != 0x48484848u + 8u - 2u * written)
            throw std::runtime_error(std::string(v.name) + " left EAX at " + std::to_string(translated.cpu.reg[EAX]) + ": the code after the store was not retired");
        if (generation_moves[0] == 0 || generation_moves[0] != generation_moves[1])
            throw std::runtime_error(std::string(v.name) + " into code moved the code page's generation by " + std::to_string(generation_moves[0]) + " where the interpreter moved it by " + std::to_string(generation_moves[1]));
        ++cases;
    }
    std::printf("X86-DBT PASS: MOVS and STOS into a writable PROT_X page rewrote the code after them, retired it like the interpreter and moved the page's generation as it does (%llu cases)\n", (unsigned long long)cases);
}

// PUSHFD pushes EFLAGS & 0xCD7 | 2 as the interpreter does, with every flag kept, and faults on an unwritable slot with ESP unchanged.
static void wave14_pushfd_differential() {
    static RuntimeMachine translated, interpreted;
    std::mt19937 rng(0x57313460u); uint8_t data[3 * PAGE]; uint64_t cases = 0, faults = 0;
    translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
    for (unsigned n = 0; n != 4000; ++n) {
        const bool bad = (n % 8) == 7;
        uint8_t prot[3] = {PROT_R | PROT_W, PROT_R | PROT_W, PROT_R | PROT_W};
        if (bad) prot[1] = (n & 8) ? uint8_t(PROT_R) : uint8_t(0);
        uint32_t regs[8]; for (uint32_t& r : regs) r = uint32_t(rng());
        regs[ESP] = bad ? DATA + 2 * PAGE - uint32_t(rng() % 3) * 2 : DATA + 2 * PAGE + 0x100 + 4 * uint32_t(rng() % 0x40);
        fresh_data(rng, data);
        std::vector<uint8_t> code = {0x9C};
        if (n % 3 == 1) code.push_back(0x58);                       // pop eax: the flags as a register
        else if (n % 3 == 2) { code.push_back(0x9C); code.push_back(0x5B); }  // a second pushfd and a pop ebx
        code.push_back(0xF4);
        prepare_pages(translated, data, prot); prepare_pages(interpreted, data, prot);
        const uint32_t flags = 2u | (uint32_t(rng()) & (FLAG_MASK | ID)) | ((n & 2) ? 0x200u : 0u);  // IF is not a modeled flag: neither side may push it; ID is
        const DbtRun r = dbt_run("PUSHFD", translated, interpreted, code, regs, flags, prot, bad ? 0 : 1, false, true);
        if (r.run.translated_faulted) { ++faults; if (translated.cpu.reg[ESP] != regs[ESP]) throw std::runtime_error("a faulting PUSHFD moved ESP"); }
        else if (!bad) {
            uint32_t pushed = translated.memory.r32(regs[ESP] - 4);
            if (pushed != ((flags & 0x00200CD7u) | 2u)) throw std::runtime_error("PUSHFD pushed " + std::to_string(pushed) + " for flags " + std::to_string(flags));
        }
        ++cases;
    }
    if (!faults) throw std::runtime_error("PUSHFD never faulted");
    std::printf("X86-DBT PASS: PUSHFD pushed the interpreter's EFLAGS word, kept every flag, and faulted on an unwritable slot with ESP unchanged (%llu cases, %llu faults)\n", (unsigned long long)cases, (unsigned long long)faults);
}

// What translates and what stays with the interpreter among these encodings.
static void wave14_decode_contract() {
    const std::vector<std::vector<uint8_t>> falls = {
        {0x66, 0x0F, 0x16, 0xC1}, {0xF2, 0x0F, 0x16, 0x00}, {0x0F, 0x16, 0x00}, {0x66, 0x0F, 0xD7, 0x00}, {0xF3, 0x0F, 0xD7, 0xC1}, {0x0F, 0xD7, 0xC1}, {0xF2, 0x0F, 0xD7, 0xC1},   // MOVLHPS, PMOVMSKB from memory
        {0xF3, 0x0F, 0x14, 0xC1}, {0xF2, 0x0F, 0x14, 0xC1}, {0xF3, 0x0F, 0x74, 0xC1}, {0xF2, 0x0F, 0x75, 0xC1}, {0xF3, 0x0F, 0x60, 0xC1}, {0xF2, 0x0F, 0x61, 0xC1}, {0xF3, 0x0F, 0x57, 0xC1},
        {0xF3, 0x0F, 0x2E, 0xC1}, {0xF2, 0x0F, 0x2E, 0xC1}, {0xF3, 0x0F, 0xBD, 0xC1}, {0x66, 0x0F, 0xBD, 0xC1}, {0xF2, 0x0F, 0xBD, 0xC1},                          // wrong prefixes, LZCNT
        {0x66, 0xD3, 0xC0}, {0x66, 0xD3, 0xC8}, {0x66, 0xD3, 0xD0}, {0x66, 0xD3, 0xF0}, {0x66, 0xD1, 0xC0}, {0x66, 0xD1, 0xF0}, {0x66, 0xD1, 0xD0},                  // rotates and SAL alias on words
        {0xF3, 0xD3, 0xF8}, {0xF2, 0xD3, 0xE0}, {0xF3, 0xD1, 0xF8}, {0x64, 0xD3, 0xF8}, {0xF0, 0xD3, 0x38}, {0x64, 0x66, 0xD3, 0xF8},
        {0x66, 0xFF, 0xF0}, {0x66, 0xFF, 0x30}, {0x66, 0xFF, 0xD0}, {0x66, 0xFF, 0xE0}, {0x66, 0xFF, 0x18}, {0xF3, 0x66, 0xFF, 0xC0}, {0x64, 0x66, 0x40}, {0x66, 0xFE, 0xC0},  // other 66 FF groups
        {0xF3, 0xFF, 0xC0}, {0xF3, 0x40}, {0xF2, 0x4F},
        {0x66, 0xE3, 0x00}, {0xF3, 0xE3, 0x00}, {0xF2, 0xE3, 0x00}, {0x67, 0xE3, 0x00}, {0xF2, 0xEB, 0x00}, {0xF3, 0xE9, 0, 0, 0, 0}, {0xF3, 0xE8, 0, 0, 0, 0}, {0xF3, 0x0F, 0x90, 0xC0},  // not branches with hints
        {0xF3, 0x0F, 0x80, 0, 0, 0}, {0xF3, 0x74}, {0xF2, 0xC2, 0x04, 0x00}, {0x66, 0xF2, 0xC3},                                                              // truncated, RET imm16, stacked prefixes
        {0xF2, 0xA4}, {0xF2, 0xA5}, {0xF2, 0xAA}, {0xF2, 0xAB}, {0x64, 0xA4}, {0x64, 0xA5}, {0x65, 0xAA}, {0x64, 0xAB}, {0xF0, 0xA4}, {0xF0, 0xAA},                 // REPNE and FS: string forms
        {0xA6}, {0xA7}, {0xF3, 0xA7}, {0xF2, 0xA7}, {0xF3, 0xAC}, {0xAE}, {0xAF}, {0xF2, 0xAF}, {0xF3, 0xAF},                                                        // single CMPS and SCAS, the dword forms, REP LODS
        {0x64, 0xF3, 0xA6}, {0x64, 0xF2, 0xAE}, {0xF0, 0xF3, 0xA6}, {0x66, 0xF3, 0xA6}, {0x66, 0xF2, 0xAE}, {0xF3, 0x66, 0xAE}, {0xF3, 0xF3, 0xA6}, {0xF3, 0x67, 0xAE},  // CMPSB, SCASB behind FS:, LOCK, 66 and stacked prefixes
        {0xF3, 0x66, 0xA5}, {0xF3, 0xF3, 0xA4}, {0x67, 0xA4}, {0xF3, 0x67, 0xAA}, {0x66, 0x66, 0xA5},                                                               // stacked prefixes
        {0x66, 0xF3, 0xA4}, {0x66, 0xF3, 0xAA}, {0x66, 0xF2, 0xA5}, {0x66, 0xF2, 0xAB}, {0x66, 0xF3}, {0xF3, 0x66}, {0x64, 0x66, 0xF3, 0xA5},                       // 66 F3 only in front of A5 and AB
        {0x66, 0x9C}, {0xF3, 0x9C}, {0xF2, 0x9C}, {0x64, 0x9C}, {0xF0, 0x9C},                                                                                          // PUSHFW and prefixed PUSHFD
    };
    for (size_t i = 0; i != falls.size(); ++i) {
        bool fell_back = false;
        try { (void)dbt::runtime_translate(falls[i], CODE); } catch (const std::runtime_error&) { fell_back = true; }
        if (!fell_back) throw std::runtime_error("form " + std::to_string(i) + " was translated instead of falling back");
    }
    const std::vector<std::vector<uint8_t>> translates = {
        {0x0F, 0x2E, 0xC1}, {0x0F, 0x2E, 0x00}, {0x66, 0x0F, 0x2E, 0xC1}, {0x66, 0x0F, 0x2E, 0x05, 0, 0, 2, 0}, {0x66, 0x0F, 0x14, 0xC1}, {0x66, 0x0F, 0x14, 0x00},
        {0x66, 0x0F, 0x16, 0x00}, {0x66, 0x0F, 0x16, 0x05, 0, 0, 2, 0}, {0x66, 0x0F, 0x16, 0x43, 0x08}, {0xF2, 0x0F, 0x2A, 0xC1}, {0xF2, 0x0F, 0x2A, 0xC7}, {0xF2, 0x0F, 0x2A, 0x00},
        {0x66, 0x0F, 0x74, 0xC1}, {0x66, 0x0F, 0x74, 0x00}, {0x66, 0x0F, 0x75, 0xC1}, {0x66, 0x0F, 0x60, 0xC1}, {0x66, 0x0F, 0x61, 0xC1}, {0x66, 0x0F, 0x61, 0x00},
        {0x66, 0x0F, 0xD7, 0xC1}, {0x66, 0x0F, 0xD7, 0xFF}, {0x66, 0x0F, 0xD7, 0xE8}, {0x66, 0x0F, 0x57, 0xC1}, {0x66, 0x0F, 0x57, 0x00},
        {0xD3, 0xF8}, {0xD3, 0xFF}, {0xD3, 0x38}, {0xD3, 0x3C, 0x24}, {0xD3, 0xE1}, {0xD3, 0xE8}, {0xD3, 0x2D, 0, 0, 2, 0}, {0x66, 0xD1, 0xE0}, {0x66, 0xD1, 0xEF}, {0x66, 0xD1, 0xFD},
        {0x66, 0xD1, 0x20}, {0x66, 0xD1, 0x3D, 0, 0, 2, 0}, {0x66, 0xD3, 0xE0}, {0x66, 0xD3, 0xE9}, {0x66, 0xD3, 0xFE}, {0x66, 0xD3, 0x2B}, {0x66, 0xD3, 0x7C, 0x24, 0x04},
        {0x0F, 0xBD, 0xC1}, {0x0F, 0xBD, 0xFF}, {0x0F, 0xBD, 0x00}, {0x0F, 0xBD, 0x05, 0, 0, 2, 0}, {0x0F, 0xBD, 0x44, 0x24, 0x04},
        {0x66, 0xFF, 0xC0}, {0x66, 0xFF, 0xCF}, {0x66, 0xFF, 0x00}, {0x66, 0xFF, 0x08}, {0x66, 0xFF, 0x05, 0, 0, 2, 0}, {0x66, 0xFF, 0x4C, 0x24, 0x04}, {0x66, 0x40}, {0x66, 0x45}, {0x66, 0x4F},
        {0xE3, 0x05}, {0xE3, 0xFB}, {0xF2, 0xC3}, {0xF3, 0xC3}, {0xF2, 0x70, 0x05}, {0xF3, 0x7F, 0xFB}, {0xF2, 0x0F, 0x84, 0, 0, 0, 0}, {0xF3, 0x0F, 0x8F, 0xF0, 0xFF, 0xFF, 0xFF},
        {0xA4}, {0xA5}, {0x66, 0xA5}, {0xAA}, {0xAB}, {0x66, 0xAB}, {0x66, 0xA4}, {0x66, 0xAA}, {0xF3, 0xA4}, {0xF3, 0xA5}, {0xF3, 0xAA}, {0xF3, 0xAB}, {0x9C}, {0xAC}, {0xAD},
        {0xF3, 0xA6}, {0xF2, 0xA6}, {0xF3, 0xAE}, {0xF2, 0xAE}, {0x66, 0xF3, 0xA5}, {0x66, 0xF3, 0xAB},                                                              // REPE and REPNE CMPSB and SCASB, REP MOVSW and STOSW
    };
    for (size_t i = 0; i != translates.size(); ++i)
        try { (void)dbt::runtime_translate(translates[i], CODE); }
        catch (const std::runtime_error& e) { throw std::runtime_error("supported form " + std::to_string(i) + " did not translate: " + e.what()); }
    // 0x67 is refused everywhere: a block must start on the interpreter for any form with it.
    for (const auto& form : std::vector<std::vector<uint8_t>>{{0x67, 0x8B, 0x07}, {0x64, 0x67, 0x8F, 0x06, 0, 0}, {0x67, 0xD3, 0xF8}, {0x67, 0xA4}, {0x67, 0x9C}, {0x67, 0xE3, 0x00}, {0x66, 0x67, 0xFF, 0x00},
                                                               {0x67, 0xF3, 0xA6}, {0x67, 0xF2, 0xAE}, {0x67, 0x66, 0xF3, 0xA5}, {0xF3, 0x67, 0xA6}}) {
        bool fell_back = false;
        try { (void)dbt::runtime_translate(form, CODE); } catch (const std::runtime_error&) { fell_back = true; }
        if (!fell_back) throw std::runtime_error("a 0x67 form was translated");
    }
    std::printf("X86-DBT PASS: wrong prefixes, rotates and SAL on words, other 66 FF groups, REPNE, FS: and stacked-prefix string forms, CMPS/LODS/SCAS, PUSHFW, hints on non-Jcc opcodes and 0x67 forms fell back (%zu forms) and %zu of these forms translated\n",
                falls.size() + 7, translates.size());
}

// ---- LODSB and LODSD, CLD, SAHF and LAHF, XCHG r/m32, ROL r/m32 by CL, BTS r/m32, ANDPS, SUBPS, MOVMSKPS and FIADD..FIDIVR m32int ----

static uint32_t below(std::mt19937& rng, uint32_t n) { return uint32_t(rng() % n); }

// LODSB and LODSD, once, in both directions: AL or EAX = [ESI] and ESI moving by one or four, against the interpreter's registers (the upper 24 bits of EAX after LODSB
// included), flags (DF kept) and memory. The bottom and top pages of the address space are mapped so that ESI wraps around 2^32 in both directions; an element across
// a page end goes to the interpreter.
static void lods_differential() {
    static RuntimeMachine translated, interpreted;
    std::mt19937 rng(0x4C4F4453u); uint8_t data[3 * PAGE], edge_data[PAGE]; uint64_t native = 0, handed_over = 0, wrapped = 0, backward = 0;
    translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
    const uint8_t prot[3] = {PROT_R | PROT_W, PROT_R | PROT_W, PROT_R | PROT_W};
    constexpr uint32_t top = 0u - PAGE;
    for (RuntimeMachine* m : {&translated, &interpreted}) { m->memory.map(0, 2 * PAGE, PROT_R | PROT_W); m->memory.map(top, PAGE, PROT_R | PROT_W); }
    static const uint32_t edges[] = {0u, 1u, 3u, 4u, PAGE - 4, PAGE - 1, top, top + 1, top + PAGE - 4, top + PAGE - 3, top + PAGE - 2, top + PAGE - 1};
    for (unsigned n = 0; n != 6000; ++n) {
        const bool dword = (n & 1) != 0, down = (n & 2) != 0;
        const uint32_t size = dword ? 4u : 1u, esi = (n % 3 == 0) ? edges[below(rng, 12)] : DATA + below(rng, 3 * PAGE - 4);
        uint32_t regs[8]; for (uint32_t& r : regs) r = edge_value(rng);
        regs[ESI] = esi;
        fresh_data(rng, data);
        for (uint8_t& b : edge_data) b = uint8_t(rng());
        for (RuntimeMachine* m : {&translated, &interpreted}) { m->memory.write_bytes(0, edge_data, PAGE); m->memory.write_bytes(top, edge_data, PAGE); }
        prepare_pages(translated, data, prot); prepare_pages(interpreted, data, prot);
        const std::vector<uint8_t> code = {uint8_t(dword ? 0xAD : 0xAC), 0xF4};
        const uint32_t flags = (flags_with_af(rng, (n & 4) != 0) & ~uint32_t(DF)) | (down ? uint32_t(DF) : 0u);
        const bool crosses = (esi & (PAGE - 1)) + size > PAGE;
        const std::string tag = std::string(dword ? "LODSD" : "LODSB") + (down ? " DF" : "") + " ESI " + std::to_string(esi);
        const DbtRun r = dbt_run(tag, translated, interpreted, code, regs, flags, prot, crosses ? 2 : 1, false);
        if (translated.cpu.reg[ESI] != esi + (down ? 0u - size : size) || (!dword && ((translated.cpu.reg[EAX] ^ regs[EAX]) & ~0xffu)) ||
            ((translated.cpu.eflags ^ flags) & FLAG_MASK))
            throw std::runtime_error(tag + " moved ESI wrongly, changed the upper bits of EAX after LODSB or changed a flag");
        wrapped += down ? esi < size : uint32_t(esi + size) < esi; backward += down;
        ++(r.handed ? handed_over : native);
    }
    std::printf("X86-DBT PASS: LODSB and LODSD matched the interpreter in both directions, with ESI wrapping at 2^32 (%llu translated, %llu handed over for a page-end element, %llu backward, %llu wrapped)\n",
                (unsigned long long)native, (unsigned long long)handed_over, (unsigned long long)backward, (unsigned long long)wrapped);
}

// LODSB and LODSD on unreadable, write-only, unmapped and straddling elements, and at the unmapped ends of the address space: the interpreter's fault, and neither EAX nor ESI moved.
static void lods_fault_differential() {
    static RuntimeMachine translated, interpreted;
    std::mt19937 rng(0x4C4F4446u); uint8_t data[3 * PAGE]; uint64_t cases = 0, faults = 0;
    translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
    for (unsigned n = 0; n != 7 * 4 * 120; ++n) {
        const unsigned mode = n % 7; const bool dword = ((n / 7) & 1) != 0, down = ((n / 14) & 1) != 0;
        uint8_t prot[3] = {PROT_R | PROT_W, PROT_R | PROT_W, PROT_R | PROT_W};
        uint32_t esi = DATA + PAGE + below(rng, PAGE - 4);
        switch (mode) {
        case 0: prot[1] = 0; break;
        case 1: prot[1] = PROT_W; break;
        case 2: esi = DATA + 3 * PAGE + below(rng, PAGE - 4); break;   // unmapped
        case 3: prot[1] = 0; esi = DATA + PAGE - 1 - below(rng, 3); break;  // a dword straddles into the unreadable page
        case 4: esi = 0xFFFFFFFFu - below(rng, 3); break;              // the top of the address space is unmapped
        case 5: esi = below(rng, 4); break;                            // so is the bottom
        default: break;                                                 // readable: the same access must succeed
        }
        uint32_t regs[8]; for (uint32_t& r : regs) r = edge_value(rng);
        regs[ESI] = esi;
        fresh_data(rng, data);
        prepare_pages(translated, data, prot); prepare_pages(interpreted, data, prot);
        const std::vector<uint8_t> code = {uint8_t(dword ? 0xAD : 0xAC), 0xF4};
        const uint32_t flags = (flags_with_af(rng, (n & 1) != 0) & ~uint32_t(DF)) | (down ? uint32_t(DF) : 0u);
        const std::string tag = std::string(dword ? "LODSD" : "LODSB") + (down ? " DF" : "") + ", mode " + std::to_string(mode);
        const DbtRun r = dbt_run(tag, translated, interpreted, code, regs, flags, prot, 0, false, true);
        if (r.run.translated_faulted) {
            ++faults;
            if (std::memcmp(translated.cpu.reg, regs, sizeof regs) || ((translated.cpu.eflags ^ flags) & FLAG_MASK)) throw std::runtime_error("a faulting " + tag + " changed a register or a flag");
        }
        ++cases;
    }
    if (!faults) throw std::runtime_error("LODS never faulted");
    std::printf("X86-DBT PASS: LODSB and LODSD faulted like the interpreter on unreadable, write-only, unmapped, straddling and out of range elements and moved neither EAX nor ESI (%llu cases, %llu faults)\n",
                (unsigned long long)cases, (unsigned long long)faults);
}

// CLD, SAHF and LAHF on every mix of the modeled flags and any AH: CLD clears DF alone, SAHF takes SF, ZF, AF, PF and CF from AH (bits 1, 3 and 5 of AH are ignored) and
// keeps OF and DF, and LAHF writes those five flags into AH with bit 1 clear, as the interpreter does (the host sets it).
static void flag_forms_differential() {
    static RuntimeMachine translated, interpreted;
    std::mt19937 rng(0x464C4147u); uint8_t data[3 * PAGE] = {}; uint64_t cases = 0, dispatched = 0;
    translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
    const uint8_t prot[3] = {PROT_R | PROT_W, PROT_R | PROT_W, PROT_R | PROT_W};
    static const uint8_t ops[] = {0xFC, 0x9E, 0x9F};
    for (unsigned n = 0; n != 9000; ++n) {
        const uint8_t op = ops[n % 3];
        uint32_t regs[8]; for (uint32_t& r : regs) r = edge_value(rng);
        if (n & 8) regs[EAX] = (regs[EAX] & 0xffff00ffu) | ((uint32_t(rng()) & 0xffu) << 8);
        const uint32_t flags = 2u | (uint32_t(rng()) & FLAG_MASK);
        runtime_compare({op}, 1, rng, regs, flags, data, cases);
        if ((n & 1) == 0) {  // and through the dispatcher
            prepare_pages(translated, data, prot); prepare_pages(interpreted, data, prot);
            dbt_run("flag form " + std::to_string(op), translated, interpreted, {op, 0xF4}, regs, flags, prot, 1, false);
            const uint32_t want = op == 0xFC ? (flags & ~uint32_t(DF)) : op == 0x9E ? ((flags & ~0xd5u) | ((regs[EAX] >> 8) & 0xd5u) | 2u) : flags;
            if (((translated.cpu.eflags ^ want) & FLAG_MASK) || (op == 0x9F && ((translated.cpu.reg[EAX] >> 8) & 0xffu) != (flags & 0xd5u)) ||
                (op == 0x9F && ((translated.cpu.reg[EAX] ^ regs[EAX]) & 0xffff00ffu)))
                throw std::runtime_error("flag form " + std::to_string(op) + " gave a wrong flag or AH");
            ++dispatched;
        }
    }
    std::printf("X86-DBT PASS: CLD, SAHF and LAHF matched the interpreter and its AH and flag words on every flag mix (%llu cases, %llu through the dispatcher)\n",
                (unsigned long long)cases, (unsigned long long)dispatched);
}

// XCHG r/m32, r32: every register pair (ESP and EBP, the same register twice) and memory operands in every addressing form, flags kept, directly and through the dispatcher.
static void xchg_dword_differential() {
    static RuntimeMachine translated, interpreted;
    std::mt19937 rng(0x58434732u); uint8_t data[3 * PAGE]; uint64_t cases = 0, dispatched = 0;
    translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
    const uint8_t prot[3] = {PROT_R | PROT_W, PROT_R | PROT_W, PROT_R | PROT_W};
    for (unsigned m = 0xC0; m != 0x100; ++m)
        for (unsigned n = 0; n != 20; ++n) {
            uint32_t regs[8]; for (uint32_t& r : regs) r = edge_value(rng);
            fresh_data(rng, data);
            runtime_compare({0x87, uint8_t(m)}, 1, rng, regs, flags_with_af(rng, (n & 1) != 0), data, cases);
        }
    for (unsigned n = 0; n != 4000; ++n) {
        uint32_t regs[8]; for (uint32_t& r : regs) r = edge_value(rng);
        fresh_data(rng, data);
        const uint8_t field = uint8_t(rng() & 7);
        std::vector<uint8_t> code = {0x87};
        const auto tail = (n & 1) ? address_bytes(rng, field, regs) : plain_operand(rng, field, regs, DATA + PAGE + below(rng, PAGE - 4));
        code.insert(code.end(), tail.begin(), tail.end());
        const uint32_t flags = flags_with_af(rng, (n & 2) != 0);
        runtime_compare(code, 1, rng, regs, flags, data, cases);
        if ((n & 3) == 0) {
            code.push_back(0xF4);
            prepare_pages(translated, data, prot); prepare_pages(interpreted, data, prot);
            dbt_run("XCHG memory form", translated, interpreted, code, regs, flags, prot, 1, false);
            if ((translated.cpu.eflags ^ flags) & FLAG_MASK) throw std::runtime_error("XCHG changed a flag");
            ++dispatched;
        }
    }
    std::printf("X86-DBT PASS: XCHG r/m32, r32 matched the interpreter on every register pair and memory form and kept the flags (%llu cases, %llu through the dispatcher)\n",
                (unsigned long long)cases, (unsigned long long)dispatched);
}

// ROL r/m32 by CL for every CL 0..255 on all eight registers (ECX, which holds the count, included) and on memory, with every flag mix: CF is the low bit of the result, OF
// changes for a masked count of one only, and a masked count of zero (0, 32, 64 ...) leaves every flag, register and byte alone.
static void rol_by_cl_dword_differential() {
    static RuntimeMachine translated, interpreted;
    std::mt19937 rng(0x524F4C43u); uint8_t data[3 * PAGE]; uint64_t cases = 0, zero_counts = 0, one_counts = 0;
    translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
    const uint8_t prot[3] = {PROT_R | PROT_W, PROT_R | PROT_W, PROT_R | PROT_W};
    for (unsigned cl = 0; cl != 256; ++cl)
        for (unsigned form = 0; form != 10; ++form)  // 0..7 registers, 8..9 memory
            for (unsigned n = 0; n != 3; ++n) {
                uint32_t regs[8]; for (uint32_t& r : regs) r = edge_value(rng);
                fresh_data(rng, data);
                std::vector<uint8_t> code = {0xD3};
                if (form < 8) code.push_back(uint8_t(0xC0 | form));
                else { const auto tail = plain_operand(rng, 0, regs, DATA + PAGE + below(rng, PAGE - 4)); code.insert(code.end(), tail.begin(), tail.end()); }
                code.push_back(0xF4);
                regs[ECX] = (regs[ECX] & ~0xffu) | cl;  // after the operand, which never uses ECX
                const uint32_t flags = flags_with_af(rng, (n & 1) != 0);
                prepare_pages(translated, data, prot); prepare_pages(interpreted, data, prot);
                const std::string tag = "ROL CL " + std::to_string(cl) + ", form " + std::to_string(form);
                dbt_run(tag, translated, interpreted, code, regs, flags, prot, 1, false);
                const unsigned count = cl & 31;
                if (count == 0) {
                    ++zero_counts;
                    if (((translated.cpu.eflags ^ flags) & FLAG_MASK) || std::memcmp(translated.cpu.reg, regs, sizeof regs) || std::memcmp(translated.memory.base() + DATA, data, 3 * PAGE))
                        throw std::runtime_error(tag + " changed something for a masked count of zero");
                } else if (count == 1 && form < 8) {
                    ++one_counts;
                    const uint32_t result = (regs[form] << 1) | (regs[form] >> 31), cf = result & 1u, of = (result >> 31) ^ cf;
                    const uint32_t want = (flags & ~uint32_t(CF | OF)) | (cf ? uint32_t(CF) : 0u) | (of ? uint32_t(OF) : 0u);
                    if (((translated.cpu.eflags ^ want) & FLAG_MASK) || translated.cpu.reg[form] != result) throw std::runtime_error(tag + " gave a wrong CF, OF or result");
                }
                ++cases;
            }
    std::printf("X86-DBT PASS: ROL r/m32, CL matched the interpreter for every CL 0..255 on registers and memory (%llu cases, %llu with a masked count of zero, %llu register cases of one)\n",
                (unsigned long long)cases, (unsigned long long)zero_counts, (unsigned long long)one_counts);
}

// BTS r/m32, r32: every register pair (the same register as destination and index included) and memory operands moved by signed indexes on the dword boundaries, negative and large:
// CF is the old bit, the bit is set, and OF, SF, ZF, AF and PF stay. Directly and through the dispatcher.
static void bts_differential() {
    static RuntimeMachine translated, interpreted;
    std::mt19937 rng(0x42545331u); uint8_t data[3 * PAGE]; uint64_t cases = 0, dispatched = 0;
    translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
    const uint8_t prot[3] = {PROT_R | PROT_W, PROT_R | PROT_W, PROT_R | PROT_W};
    for (unsigned m = 0xC0; m != 0x100; ++m)
        for (unsigned n = 0; n != 24; ++n) {
            uint32_t regs[8]; for (uint32_t& r : regs) r = edge_value(rng);
            fresh_data(rng, data);
            runtime_compare({0x0F, 0xAB, uint8_t(m)}, 1, rng, regs, flags_with_af(rng, (n & 1) != 0), data, cases);
        }
    static const int32_t indexes[] = {0, 1, 7, 8, 31, 32, 33, 63, 64, 65, -1, -2, -31, -32, -33, -63, -64, -65, 0x7fffffff, int32_t(0x80000000u), 0x7ffffff0, 0x1000, -0x1000, 0x20000, -0x20000};
    static const uint8_t index_regs[] = {EAX, ECX, EDX, EBP, ESI, EDI};
    for (unsigned n = 0; n != 6000; ++n) {
        uint32_t regs[8]; for (uint32_t& r : regs) r = uint32_t(rng());
        fresh_data(rng, data);
        const int32_t index = (n % 5) ? indexes[below(rng, 25)] : int32_t(rng());
        const uint8_t reg = index_regs[below(rng, 6)];
        const uint32_t landing = DATA + PAGE + 4 * below(rng, PAGE / 4 - 1);  // the dword the interpreter reads and writes
        regs[reg] = uint32_t(index);
        std::vector<uint8_t> code = {0x0F, 0xAB};
        const auto tail = plain_operand(rng, reg, regs, landing - 4u * uint32_t(index >> 5)); code.insert(code.end(), tail.begin(), tail.end());
        const uint32_t flags = flags_with_af(rng, (n & 2) != 0);
        runtime_compare(code, 1, rng, regs, flags, data, cases);
        if ((n & 3) == 0) {
            code.push_back(0xF4);
            prepare_pages(translated, data, prot); prepare_pages(interpreted, data, prot);
            dbt_run("BTS memory form", translated, interpreted, code, regs, flags, prot, 1, false);
            const uint32_t before = uint32_t(data[landing - DATA]) | uint32_t(data[landing - DATA + 1]) << 8 | uint32_t(data[landing - DATA + 2]) << 16 | uint32_t(data[landing - DATA + 3]) << 24;
            const uint32_t bit = uint32_t(index) & 31u, after = translated.memory.r32(landing);
            if (after != (before | (1u << bit)) || ((translated.cpu.eflags ^ ((flags & ~uint32_t(CF)) | ((before >> bit) & 1u))) & FLAG_MASK))
                throw std::runtime_error("BTS did not set the bit or gave a wrong CF");
            ++dispatched;
        }
    }
    std::printf("X86-DBT PASS: BTS r/m32, r32 matched the interpreter on every register pair and on memory moved by signed bit indexes, and set the bit and CF as it should (%llu cases, %llu through the dispatcher)\n",
                (unsigned long long)cases, (unsigned long long)dispatched);
}

// Forms: 0 XCHG [mem], r32, 1 ROL dword [mem], CL, 2 BTS [mem], r32. regs are set so that the operand ends at `target` (BTS lands on it after its signed bit index has moved the operand).
static std::vector<uint8_t> rmw_form(unsigned form, std::mt19937& rng, uint32_t regs[8], uint32_t target) {
    static const uint8_t index_regs[] = {EAX, ECX, EDX, EBP, ESI, EDI};
    const uint8_t reg = index_regs[below(rng, 6)];
    uint32_t operand = target;
    std::vector<uint8_t> code;
    if (form == 2) {
        const int32_t index = (rng() & 1) ? int32_t(rng()) : int32_t(below(rng, 160)) - 80;
        regs[reg] = uint32_t(index); operand = target - 4u * uint32_t(index >> 5);
        code = {0x0F, 0xAB};
    } else code = {uint8_t(form == 1 ? 0xD3 : 0x87)};
    const auto tail = plain_operand(rng, form == 1 ? uint8_t(0) : reg, regs, operand); code.insert(code.end(), tail.begin(), tail.end());
    if (form == 1) regs[ECX] = (regs[ECX] & ~0xffu) | below(rng, 256);
    return code;
}

// The three read-modify-write memory forms on unreadable, read-only, write-only, unmapped and straddling operands: the interpreter's fault, with the registers where they were
// and the memory untouched (a read-only operand is read before the store faults, and the interpreter's flags are the interpreter's to say).
static void rmw_fault_differential() {
    static RuntimeMachine translated, interpreted;
    std::mt19937 rng(0x524D5746u); uint8_t data[3 * PAGE]; uint64_t cases = 0, faults[3] = {};
    translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
    static const char* const names[3] = {"XCHG", "ROL by CL", "BTS"};
    for (unsigned n = 0; n != 3 * 7 * 160; ++n) {
        const unsigned form = n % 3, mode = (n / 3) % 7;
        uint8_t prot[3] = {PROT_R | PROT_W, PROT_R | PROT_W, PROT_R | PROT_W};
        uint32_t target = DATA + PAGE + below(rng, PAGE - 4);
        switch (mode) {
        case 0: prot[1] = 0; break;
        case 1: prot[1] = PROT_R; break;
        case 2: prot[1] = PROT_W; break;
        case 3: target = DATA + 3 * PAGE + below(rng, PAGE - 4); break;                         // unmapped
        case 4: prot[1] = 0; target = DATA + PAGE - 1 - below(rng, 3); break;                     // straddles into the unreadable page
        case 5: prot[1] = PROT_R; target = DATA + PAGE - 1 - below(rng, 3); break;                // straddles into the read-only page
        default: break;                                                                            // writable: the same access must succeed
        }
        uint32_t regs[8]; for (uint32_t& r : regs) r = edge_value(rng);
        fresh_data(rng, data);
        std::vector<uint8_t> code = rmw_form(form, rng, regs, target); code.push_back(0xF4);
        prepare_pages(translated, data, prot); prepare_pages(interpreted, data, prot);
        const std::string tag = std::string(names[form]) + ", mode " + std::to_string(mode);
        const DbtRun r = dbt_run(tag, translated, interpreted, code, regs, flags_with_af(rng, (n & 1) != 0), prot, 0, false, true);
        if (r.run.translated_faulted) {
            ++faults[form];
            if (std::memcmp(translated.cpu.reg, regs, sizeof regs)) throw std::runtime_error("a faulting " + tag + " changed a register");
        }
        ++cases;
    }
    if (!faults[0] || !faults[1] || !faults[2]) throw std::runtime_error("a read-modify-write form never faulted");
    std::printf("X86-DBT PASS: XCHG, ROL by CL and BTS on memory faulted like the interpreter on unreadable, read-only, write-only, unmapped and straddling operands and changed no register (%llu cases, %llu/%llu/%llu faults)\n",
                (unsigned long long)cases, (unsigned long long)faults[0], (unsigned long long)faults[1], (unsigned long long)faults[2]);
}

// A store into a PROT_X page (XCHG, ROL by CL of any count, masked zero included, and BTS) moves that page's generation like the interpreter's store and leaves the block.
static void rmw_store_generation() {
    static RuntimeMachine translated, interpreted;
    std::mt19937 rng(0x524D5747u); uint8_t data[3 * PAGE]; uint64_t cases = 0, code_stores = 0;
    translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
    constexpr unsigned stored_page = (DATA + PAGE) >> 12;
    for (unsigned n = 0; n != 3 * 2 * 400; ++n) {
        const unsigned form = n % 3; const bool executable = ((n / 3) & 1) != 0;
        const uint8_t prot[3] = {PROT_R | PROT_W, uint8_t(PROT_R | PROT_W | (executable ? PROT_X : 0)), PROT_R | PROT_W};
        uint32_t regs[8]; for (uint32_t& r : regs) r = edge_value(rng);
        fresh_data(rng, data);
        std::vector<uint8_t> code = rmw_form(form, rng, regs, DATA + PAGE + below(rng, PAGE - 4)); code.push_back(0xF4);
        prepare_pages(translated, data, prot); prepare_pages(interpreted, data, prot);
        const Generations before_t = generations_of(translated), before_i = generations_of(interpreted);
        dbt_run("store form " + std::to_string(form), translated, interpreted, code, regs, flags_with_af(rng, (n & 1) != 0), prot, 1, false);
        const Generations after_t = generations_of(translated), after_i = generations_of(interpreted);
        for (unsigned p = 0; p != WATCHED_PAGES; ++p) {
            const uint32_t moved_t = after_t.page[p] - before_t.page[p], moved_i = after_i.page[p] - before_i.page[p];
            if (p == stored_page ? (executable && (moved_t == 0 || moved_t != moved_i)) : moved_t != moved_i)
                throw std::runtime_error("a store moved the generation of page " + std::to_string(p) + " by " + std::to_string(moved_t) + " where the interpreter moved it by " + std::to_string(moved_i));
        }
        code_stores += executable; ++cases;
    }
    std::printf("X86-DBT PASS: XCHG, ROL by CL and BTS stores moved only the stored page's generation like the interpreter (%llu cases, %llu into PROT_X pages)\n", (unsigned long long)cases, (unsigned long long)code_stores);
}

// Forms: 0 ANDPS xmm, xmm/m128 (0F 54), 1 SUBPS xmm, xmm/m128 (0F 5C), 2 MOVMSKPS r32, xmm (0F 50, a register source only). The lanes are float edges (NaNs of both kinds, infinities,
// zeros of both signs, denormals), double edges and noise; MOVMSKPS also sees every pattern of sign bits. Every XMM register, the memory operand and the general registers are compared.
static void andps_subps_movmskps_differential() {
    static RuntimeMachine translated, interpreted;
    std::mt19937 rng(0x41534D50u); uint8_t data[3 * PAGE]; uint64_t cases = 0, memory_forms = 0, patterns = 0;
    translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
    const uint8_t prot[3] = {PROT_R | PROT_W, PROT_R | PROT_W, PROT_R | PROT_W};
    for (unsigned n = 0; n != 3 * 2500; ++n) {
        const unsigned form = n % 3;
        uint32_t regs[8], xmm[8][4];
        for (uint32_t& r : regs) r = edge_value(rng);
        for (auto& row : xmm) sse_edge_lanes(rng, row);
        fresh_data(rng, data);
        const uint8_t field = uint8_t(rng() & 7), rm = uint8_t(rng() & 7);
        std::vector<uint8_t> code = {0x0F, uint8_t(form == 0 ? 0x54 : form == 1 ? 0x5C : 0x50)};
        const bool memory = form != 2 && (rng() & 1) != 0;
        if (form == 2) {
            const unsigned pattern = (n / 3) & 15;
            for (unsigned lane = 0; lane != 4; ++lane) xmm[rm][lane] = (xmm[rm][lane] & 0x7fffffffu) | (((pattern >> lane) & 1u) << 31);
            code.push_back(uint8_t(0xC0 | (field << 3) | rm));
        } else if (!memory) code.push_back(uint8_t(0xC0 | (field << 3) | rm));
        else {
            const uint32_t target = DATA + PAGE + (below(rng, PAGE - 16) & ~15u);
            uint32_t lanes[4]; sse_edge_lanes(rng, lanes); std::memcpy(data + (target - DATA), lanes, 16);
            const auto tail = plain_operand(rng, field, regs, target); code.insert(code.end(), tail.begin(), tail.end());
            ++memory_forms;
        }
        code.push_back(0xF4);
        dbt_set_xmm(translated, interpreted, xmm);
        prepare_pages(translated, data, prot); prepare_pages(interpreted, data, prot);
        dbt_run("packed form " + std::to_string(form), translated, interpreted, code, regs, flags_with_af(rng, (n & 1) != 0), prot, 1, true);
        if (form == 2) {
            uint32_t mask = 0; for (unsigned lane = 0; lane != 4; ++lane) mask |= (xmm[rm][lane] >> 31) << lane;
            if (translated.cpu.reg[field] != mask) throw std::runtime_error("MOVMSKPS gave " + std::to_string(translated.cpu.reg[field]) + " for sign bits " + std::to_string(mask));
            ++patterns;
        }
        ++cases;
    }
    std::printf("X86-DBT PASS: ANDPS, SUBPS and MOVMSKPS matched the interpreter bit for bit on registers, memory and every sign pattern (%llu cases, %llu memory operands, %llu MOVMSKPS)\n",
                (unsigned long long)cases, (unsigned long long)memory_forms, (unsigned long long)patterns);
}

// ANDPS and SUBPS memory operands: unreadable, write-only, unmapped and straddling operands fault as the interpreter does with every XMM register in place, a misaligned readable operand goes
// to the interpreter (the host form takes an aligned one only), and MOVMSKPS with a memory operand is the interpreter's unsupported-instruction fault.
static void andps_subps_fault_and_alignment() {
    static RuntimeMachine translated, interpreted;
    std::mt19937 rng(0x41534D51u); uint8_t data[3 * PAGE]; uint64_t cases = 0, faults = 0, handed_over = 0;
    translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
    for (unsigned n = 0; n != 2 * 6 * 150; ++n) {
        const uint8_t op2 = (n & 1) ? uint8_t(0x5C) : uint8_t(0x54); const unsigned mode = (n / 2) % 6;
        uint8_t prot[3] = {PROT_R | PROT_W, PROT_R | PROT_W, PROT_R | PROT_W};
        uint32_t target = DATA + PAGE + (below(rng, PAGE - 16) & ~15u);
        switch (mode) {
        case 0: prot[1] = 0; break;
        case 1: prot[1] = PROT_W; break;
        case 2: target = DATA + 3 * PAGE + (below(rng, PAGE - 16) & ~15u); break;       // unmapped
        case 3: prot[1] = 0; target = DATA + PAGE - 1 - below(rng, 15); break;            // misaligned, straddles into the unreadable page
        case 4: target = DATA + PAGE + (below(rng, PAGE - 32) | 1u); break;               // misaligned and readable: the interpreter takes any address
        default: break;                                                                    // aligned and readable: the same access must succeed
        }
        uint32_t regs[8], xmm[8][4]; for (uint32_t& r : regs) r = edge_value(rng);
        for (auto& row : xmm) sse_edge_lanes(rng, row);
        fresh_data(rng, data);
        std::vector<uint8_t> code = {0x0F, op2}; const auto tail = plain_operand(rng, uint8_t(rng() & 7), regs, target); code.insert(code.end(), tail.begin(), tail.end()); code.push_back(0xF4);
        uint32_t before[8]; std::memcpy(before, regs, sizeof before);
        dbt_set_xmm(translated, interpreted, xmm);
        prepare_pages(translated, data, prot); prepare_pages(interpreted, data, prot);
        const std::string tag = std::string(op2 == 0x54 ? "ANDPS" : "SUBPS") + ", mode " + std::to_string(mode);
        const DbtRun r = dbt_run(tag, translated, interpreted, code, regs, flags_with_af(rng, (n & 4) != 0), prot, 0, true, true);
        if (r.run.translated_faulted) {
            ++faults;
            if (std::memcmp(translated.cpu.reg, before, sizeof before) || std::memcmp(translated.cpu.xmm.r, xmm, sizeof xmm)) throw std::runtime_error("a faulting " + tag + " changed a register");
        }
        if (mode == 4 && !r.handed) throw std::runtime_error(tag + " was translated for a misaligned operand");
        handed_over += r.handed; ++cases;
    }
    if (!faults) throw std::runtime_error("ANDPS and SUBPS never faulted");
    uint64_t unsupported = 0;
    for (unsigned n = 0; n != 40; ++n) {  // MOVMSKPS xmm, [mem] is the interpreter's own fault
        const uint8_t prot[3] = {PROT_R | PROT_W, PROT_R | PROT_W, PROT_R | PROT_W};
        uint32_t regs[8]; for (uint32_t& r : regs) r = edge_value(rng);
        fresh_data(rng, data);
        std::vector<uint8_t> code = {0x0F, 0x50}; const auto tail = plain_operand(rng, uint8_t(rng() & 7), regs, DATA + PAGE + (below(rng, PAGE - 16) & ~15u)); code.insert(code.end(), tail.begin(), tail.end()); code.push_back(0xF4);
        prepare_pages(translated, data, prot); prepare_pages(interpreted, data, prot);
        const DbtRun r = dbt_run("MOVMSKPS with a memory operand", translated, interpreted, code, regs, flags_with_af(rng, false), prot, 2, false, true);
        if (!r.run.translated_faulted || !r.run.interpreted_faulted) throw std::runtime_error("MOVMSKPS with a memory operand did not fault in both runs");
        ++unsupported;
    }
    std::printf("X86-DBT PASS: ANDPS and SUBPS faulted like the interpreter on unreadable, write-only, unmapped and straddling operands, misaligned ones went to it (%llu cases, %llu faults, %llu handed over), as did MOVMSKPS from memory (%llu)\n",
                (unsigned long long)cases, (unsigned long long)faults, (unsigned long long)handed_over, (unsigned long long)unsupported);
}

// FIADD, FIMUL, FICOM, FICOMP, FISUB, FISUBR, FIDIV and FIDIVR m32int: the whole x87 state (stack, tags, TOP, control and status words), the registers and the flags, on stacks of every depth, any
// rounding control and int32 operands from zero and the extremes to noise. Directly, and through the dispatcher.
static void fiarith_m32_differential() {
    static RuntimeMachine translated, interpreted;
    std::mt19937 rng(0x46494D33u); uint8_t data[3 * PAGE]; uint64_t cases = 0, dispatched = 0;
    translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
    const uint8_t prot[3] = {PROT_R | PROT_W, PROT_R | PROT_W, PROT_R | PROT_W};
    static const int32_t ints[] = {0, 1, -1, 2, -2, 3, 7, 10, 100, -1000, 65535, 65536, 0x7fffffff, int32_t(0x80000000u), int32_t(0x80000001u), 0x12345678};
    for (unsigned n = 0; n != 8 * 700; ++n) {
        const uint8_t group = uint8_t(n % 8);
        uint32_t regs[8]; for (uint32_t& r : regs) r = uint32_t(rng());
        fresh_data(rng, data);
        const uint32_t target = DATA + PAGE + below(rng, PAGE - 4);
        const int32_t value = (n & 8) ? int32_t(rng()) : ints[below(rng, 16)];
        for (unsigned k = 0; k != 4; ++k) data[target - DATA + k] = uint8_t(uint32_t(value) >> (8 * k));
        const Fpu fpu = d9_stack(rng, 0);
        std::vector<uint8_t> code = {0xDA}; const auto tail = plain_operand(rng, group, regs, target); code.insert(code.end(), tail.begin(), tail.end());
        const uint32_t flags = flags_with_af(rng, (n & 1) != 0);
        runtime_compare(code, 1, rng, regs, flags, data, cases, FLAG_MASK, nullptr, &fpu);
        if ((n & 3) == 0) {
            code.push_back(0xF4);
            prepare_pages(translated, data, prot); prepare_pages(interpreted, data, prot);
            for (RuntimeMachine* m : {&translated, &interpreted}) m->cpu.fpu = fpu;
            dbt_run("DA /" + std::to_string(group), translated, interpreted, code, regs, flags, prot, 1, false);
            if (!same_fpu(translated.cpu.fpu, interpreted.cpu.fpu)) throw std::runtime_error("DA /" + std::to_string(group) + " left a different x87 state through the dispatcher");
            ++dispatched;
        }
    }
    std::printf("X86-DBT PASS: FIADD, FIMUL, FICOM, FICOMP, FISUB, FISUBR, FIDIV and FIDIVR m32int matched the interpreter's x87 state, registers and flags (%llu cases, %llu through the dispatcher)\n",
                (unsigned long long)cases, (unsigned long long)dispatched);
}

// The same eight forms on an unreadable, write-only, unmapped or straddling operand: the interpreter's fault, with the x87 state exactly as it was (the operand is read before anything moves).
static void fiarith_m32_fault_differential() {
    static RuntimeMachine translated, interpreted;
    std::mt19937 rng(0x46494D34u); uint8_t data[3 * PAGE]; uint64_t cases = 0, faults = 0;
    translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
    for (unsigned n = 0; n != 8 * 5 * 60; ++n) {
        const uint8_t group = uint8_t(n % 8); const unsigned mode = (n / 8) % 5;
        uint8_t prot[3] = {PROT_R | PROT_W, PROT_R | PROT_W, PROT_R | PROT_W};
        uint32_t target = DATA + PAGE + below(rng, PAGE - 4);
        switch (mode) {
        case 0: prot[1] = 0; break;
        case 1: prot[1] = PROT_W; break;
        case 2: target = DATA + 3 * PAGE + below(rng, PAGE - 4); break;
        case 3: prot[1] = 0; target = DATA + PAGE - 1 - below(rng, 3); break;
        default: break;
        }
        uint32_t regs[8]; for (uint32_t& r : regs) r = uint32_t(rng());
        fresh_data(rng, data);
        const Fpu fpu = d9_stack(rng, 0);
        std::vector<uint8_t> code = {0xDA}; const auto tail = plain_operand(rng, group, regs, target); code.insert(code.end(), tail.begin(), tail.end()); code.push_back(0xF4);
        prepare_pages(translated, data, prot); prepare_pages(interpreted, data, prot);
        for (RuntimeMachine* m : {&translated, &interpreted}) m->cpu.fpu = fpu;
        const std::string tag = "DA /" + std::to_string(group) + ", mode " + std::to_string(mode);
        const DbtRun r = dbt_run(tag, translated, interpreted, code, regs, flags_with_af(rng, (n & 1) != 0), prot, 0, false, true);
        if (!same_fpu(translated.cpu.fpu, interpreted.cpu.fpu)) throw std::runtime_error(tag + " left a different x87 state");
        if (r.run.translated_faulted) {
            ++faults;
            if (!same_fpu(translated.cpu.fpu, fpu) || std::memcmp(translated.cpu.reg, regs, sizeof regs)) throw std::runtime_error("a faulting " + tag + " changed the x87 state or a register");
        }
        ++cases;
    }
    if (!faults) throw std::runtime_error("the DA forms never faulted");
    std::printf("X86-DBT PASS: FIADD..FIDIVR m32int faulted like the interpreter on unreadable, write-only, unmapped and straddling operands and left the x87 state and registers alone (%llu cases, %llu faults)\n",
                (unsigned long long)cases, (unsigned long long)faults);
}

// LDMXCSR (0F AE /2) and STMXCSR (0F AE /3) move the dword between the operand and the state's MXCSR as it is, reserved bits included, as the interpreter keeps Cpu::mxcsr, and the
// host's own MXCSR is never loaded. Through every rounding mode and any FTZ, DAZ, mask and reserved bits, the loaded value is the guest MXCSR and STMXCSR reads it back raw; STMXCSR on its own
// stores the MXCSR the machine held; an unreadable source faults and leaves the MXCSR as it was, an unwritable destination faults after the load has taken effect; an operand across
// a page end goes to the interpreter.
static void ldmxcsr_stmxcsr_differential() {
    static RuntimeMachine translated, interpreted;
    std::mt19937 rng(0x4C444D58u); uint8_t data[3 * PAGE]; uint64_t cases = 0, faults = 0, native = 0, handed_over = 0, reserved = 0;
    translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
    const uint32_t host = _mm_getcsr();
    static const uint32_t edges[] = {0u, 0x1f80u, 0xffffffffu, 0x0000ffbfu, 0xffffffc0u, 0x00010000u, 0x8000u, 0x6000u, 0x0040u, 0xe0c0u};
    for (unsigned n = 0; n != 6 * 4 * 300; ++n) {
        // 0 and 1 readable and writable, 2 an unreadable source, 3 an unwritable destination, 4 a source across a page end, 5 a destination across one
        const unsigned mode = n % 6;
        const bool store_only = (n / 6) % 4 == 3;
        uint8_t prot[3] = {PROT_R | PROT_W, PROT_R | PROT_W, PROT_R | PROT_W};
        uint32_t source = DATA + below(rng, PAGE - 8), destination = DATA + 2 * PAGE + below(rng, PAGE - 8);
        if (mode == 2) { source = DATA + PAGE + below(rng, PAGE - 8); prot[1] = (n & 8) ? uint8_t(PROT_W) : uint8_t(0); }
        if (mode == 3) prot[2] = (n & 8) ? uint8_t(PROT_R) : uint8_t(0);
        if (mode == 4) source = DATA + PAGE - 1 - below(rng, 3);
        if (mode == 5) destination = DATA + 2 * PAGE - 1 - below(rng, 3);
        uint32_t loaded;
        switch (rng() % 3) {
        case 0: loaded = edges[rng() % 10]; break;
        case 1: loaded = 0x1f80u | ((uint32_t(rng()) & 3) << 13) | (uint32_t(rng()) & 0x8040u); break;  // every rounding mode, FTZ and DAZ at random
        default: loaded = uint32_t(rng()); break;                                                          // reserved bits and all
        }
        const uint32_t before = uint32_t(rng());
        reserved += (loaded & ~translated.cpu.mxcsr_mask) != 0;
        uint32_t regs[8]; for (uint32_t& r : regs) r = edge_value(rng);
        // A fixed address is checked once, when the block is translated, and read or written in place; only an operand reached through a register is checked at run time.
        bool source_fixed = false, destination_fixed = false;
        auto operand = [&](uint8_t field, unsigned reg, uint32_t target, bool& fixed) {
            std::vector<uint8_t> tail;
            fixed = (rng() & 1) != 0;
            if (fixed) { tail.push_back(uint8_t((field << 3) | 5)); append32(tail, target); }
            else { regs[reg] = target; tail.push_back(uint8_t((field << 3) | reg)); }
            return tail;
        };
        std::vector<uint8_t> code;
        if (!store_only) { code = {0x0F, 0xAE}; const auto tail = operand(2, EAX, source, source_fixed); code.insert(code.end(), tail.begin(), tail.end()); }  // ldmxcsr [source]
        code.insert(code.end(), {0x0F, 0xAE}); { const auto tail = operand(3, EDX, destination, destination_fixed); code.insert(code.end(), tail.begin(), tail.end()); }  // stmxcsr [destination]
        code.push_back(0xF4);
        fresh_data(rng, data);
        for (unsigned k = 0; k != 4; ++k) data[source - DATA + k] = uint8_t(loaded >> (8 * k));
        prepare_pages(translated, data, prot); prepare_pages(interpreted, data, prot);
        translated.cpu.mxcsr = interpreted.cpu.mxcsr = before;
        const bool clean = mode < 2;
        const std::string tag = "LDMXCSR/STMXCSR mode " + std::to_string(mode) + (store_only ? " store only" : "");
        const DbtRun r = dbt_run(tag, translated, interpreted, code, regs, flags_with_af(rng, (n & 1) != 0), prot, clean ? 1 : 0, false, mode == 2 || mode == 3);
        const bool source_fails = mode == 2 && !store_only, destination_fails = mode == 3;
        const uint32_t want = store_only || source_fails ? before : loaded;
        if (translated.cpu.mxcsr != interpreted.cpu.mxcsr || translated.cpu.mxcsr != want || _mm_getcsr() != host)
            throw std::runtime_error(tag + " left the guest MXCSR or the host MXCSR different from the interpreter's");
        if (r.run.translated_faulted != (source_fails || destination_fails)) throw std::runtime_error(tag + " did not fault exactly where the operand was unusable");
        if (!r.run.translated_faulted && translated.memory.r32(destination) != want) throw std::runtime_error(tag + " stored something other than the guest MXCSR");
        if (((mode == 4 && !store_only && !source_fixed) || (mode == 5 && !destination_fixed)) && !r.handed) throw std::runtime_error(tag + " did not hand an operand across a page end to the interpreter");
        faults += r.run.translated_faulted; ++(r.handed ? handed_over : native); ++cases;
    }
    if (!faults || !native || !handed_over || !reserved) throw std::runtime_error("LDMXCSR and STMXCSR never faulted, never ran natively, were never handed over or never loaded reserved bits");
    std::printf("X86-DBT PASS: LDMXCSR and STMXCSR set and read back the guest MXCSR raw for every rounding mode and reserved bits, faulted like the interpreter and left the host MXCSR alone (%llu cases, %llu faults, %llu translated, %llu handed over, %llu with reserved bits)\n",
                (unsigned long long)cases, (unsigned long long)faults, (unsigned long long)native, (unsigned long long)handed_over, (unsigned long long)reserved);
}

// What translates and what stays with the interpreter among these encodings, and the XMM registers a block must keep live for MOVMSKPS, ANDPS and SUBPS.
static void new_forms_decode_contract() {
    const std::vector<std::vector<uint8_t>> falls = {
        {0xF3, 0xAC}, {0xF3, 0xAD}, {0xF2, 0xAC}, {0xF2, 0xAD}, {0x66, 0xAC}, {0x66, 0xAD}, {0x64, 0xAC}, {0x64, 0xAD}, {0xF0, 0xAC}, {0xF0, 0xAD}, {0x2E, 0xAC}, {0x36, 0xAD},   // REP, 66, FS: and other overrides on LODS
        {0x66, 0xFC}, {0xF3, 0xFC}, {0xF2, 0x9E}, {0x66, 0x9F}, {0x64, 0xFC}, {0xF0, 0x9E}, {0xFD}, {0xF5}, {0xF8}, {0xF9},                                               // prefixed CLD, SAHF and LAHF, and the flag opcodes next to them
        {0x66, 0x87, 0xC1}, {0x66, 0x87, 0x00}, {0xF0, 0x87, 0x00}, {0x64, 0x87, 0x00}, {0xF3, 0x87, 0x00}, {0x87}, {0x87, 0x05, 0, 0},                                   // XCHG r/m16, LOCK, FS:, truncated
        {0xD3, 0x08}, {0xD3, 0x10}, {0xD3, 0x18}, {0x66, 0xD3, 0x00}, {0x66, 0xD3, 0xC0}, {0xF3, 0xD3, 0xC0}, {0x64, 0xD3, 0xC0}, {0xD3},                                // other rotates on memory, 16-bit and prefixed ROL
        {0x66, 0x0F, 0xAB, 0xC1}, {0xF3, 0x0F, 0xAB, 0xC1}, {0xF0, 0x0F, 0xAB, 0x00}, {0x0F, 0xAB}, {0x0F, 0xB3, 0x00}, {0x0F, 0xBB, 0xC1}, {0x64, 0x0F, 0xAB, 0x00},      // BTS r/m16, LOCK, truncated, BTR, BTC
        {0x66, 0x0F, 0x54, 0xC1}, {0xF3, 0x0F, 0x54, 0xC1}, {0xF2, 0x0F, 0x54, 0xC1}, {0x66, 0x0F, 0x5C, 0xC1}, {0x0F, 0x55, 0xC1}, {0x0F, 0x56, 0xC1}, {0x0F, 0x54}, {0x0F, 0x5C},
        {0x0F, 0x50}, {0x0F, 0x50, 0x00}, {0x0F, 0x50, 0x05, 0, 0, 2, 0}, {0x66, 0x0F, 0x50, 0xC1}, {0xF3, 0x0F, 0x50, 0xC1}, {0xF2, 0x0F, 0x50, 0xC1},                      // MOVMSKPS from memory, MOVMSKPD
        {0xDA, 0xC1}, {0xDA, 0xC9}, {0xDA, 0xD1}, {0xDA, 0xD9}, {0xDA, 0xE9}, {0xDA, 0xE1}, {0xDA, 0xF8}, {0x66, 0xDA, 0x00}, {0xF3, 0xDA, 0x00}, {0xDA}, {0xDA, 0x05, 0, 0},   // DA register forms, prefixed, truncated
    };
    for (size_t i = 0; i != falls.size(); ++i) {
        bool fell_back = false;
        try { (void)dbt::runtime_translate(falls[i], CODE); } catch (const std::runtime_error&) { fell_back = true; }
        if (!fell_back) throw std::runtime_error("form " + std::to_string(i) + " was translated instead of falling back");
    }
    const std::vector<std::vector<uint8_t>> translates = {
        {0xAC}, {0xAD}, {0xAC, 0xAD}, {0xFC}, {0x9E}, {0x9F}, {0x9F, 0x9E, 0xFC},
        {0x87, 0xC1}, {0x87, 0xFF}, {0x87, 0xE5}, {0x87, 0x00}, {0x87, 0x1B}, {0x87, 0x05, 0, 0, 2, 0}, {0x87, 0x44, 0x24, 0x04},
        {0xD3, 0xC0}, {0xD3, 0xC1}, {0xD3, 0xC5}, {0xD3, 0x00}, {0xD3, 0x05, 0, 0, 2, 0}, {0xD3, 0x44, 0x24, 0x04},
        {0x0F, 0xAB, 0xC1}, {0x0F, 0xAB, 0xFF}, {0x0F, 0xAB, 0x00}, {0x0F, 0xAB, 0x05, 0, 0, 2, 0}, {0x0F, 0xAB, 0x44, 0x24, 0x04},
        {0x0F, 0x54, 0xC1}, {0x0F, 0x54, 0xFF}, {0x0F, 0x54, 0x00}, {0x0F, 0x54, 0x05, 0, 0, 2, 0}, {0x0F, 0x5C, 0xC1}, {0x0F, 0x5C, 0xFF}, {0x0F, 0x5C, 0x00}, {0x0F, 0x5C, 0x05, 0, 0, 2, 0},
        {0x0F, 0x50, 0xC1}, {0x0F, 0x50, 0xFF}, {0x0F, 0x50, 0xE8}, {0x0F, 0x50, 0xC7},
        {0xDA, 0x00}, {0xDA, 0x08}, {0xDA, 0x10}, {0xDA, 0x18}, {0xDA, 0x20}, {0xDA, 0x28}, {0xDA, 0x30}, {0xDA, 0x38}, {0xDA, 0x05, 0, 0, 2, 0}, {0xDA, 0x44, 0x24, 0x04},
        {0x0F, 0xAE, 0x10}, {0x0F, 0xAE, 0x15, 0, 0, 2, 0}, {0x0F, 0xAE, 0x50, 0x04},                                                                                       // LDMXCSR
    };
    for (size_t i = 0; i != translates.size(); ++i)
        try { (void)dbt::runtime_translate(translates[i], CODE); }
        catch (const std::runtime_error& e) { throw std::runtime_error("supported form " + std::to_string(i) + " did not translate: " + e.what()); }
    // 0x67 is refused in front of every one of them.
    uint64_t refused = 0;
    for (const auto& form : translates) {
        std::vector<uint8_t> prefixed = {0x67}; prefixed.insert(prefixed.end(), form.begin(), form.end());
        bool fell_back = false;
        try { (void)dbt::runtime_translate(prefixed, CODE); } catch (const std::runtime_error&) { fell_back = true; }
        if (!fell_back) throw std::runtime_error("a 0x67 form was translated");
        ++refused;
    }
    uint64_t checked = 0;
    auto expect = [&](const std::vector<uint8_t>& code, unsigned want) {
        const unsigned got = dbt::runtime_xmm_mask(code);
        if (got != want) throw std::runtime_error("runtime_xmm_mask is " + std::to_string(got) + ", wanted " + std::to_string(want) + ", for the form starting " +
                                                  std::to_string(code[0]) + " " + std::to_string(code.size() > 1 ? code[1] : 0) + " " + std::to_string(code.size() > 2 ? code[2] : 0));
        ++checked;
    };
    for (unsigned m = 0xC0; m != 0x100; ++m) {
        const unsigned reg = (m >> 3) & 7, rm = m & 7, both = (1u << reg) | (1u << rm);
        const uint8_t mm = uint8_t(m);
        expect({0x0F, 0x50, mm}, 1u << rm);                         // MOVMSKPS: the reg operand is a general register, only r/m is XMM
        expect({0x0F, 0x54, mm}, both); expect({0x0F, 0x5C, mm}, both);
        expect({0x0F, 0x50, mm, 0x0F, 0x5C, 0xC3}, (1u << rm) | 0x09u);  // MOVMSKPS, then SUBPS xmm0, xmm3
    }
    for (unsigned field = 0; field != 8; ++field) {
        const uint8_t memory_m = uint8_t((field << 3) | 5);  // [disp32]
        expect({0x0F, 0x54, memory_m, 0x00, 0x00, 0x02, 0x00}, 1u << field); expect({0x0F, 0x5C, memory_m, 0x00, 0x00, 0x02, 0x00}, 1u << field);
    }
    const std::vector<std::vector<uint8_t>> none = {{0xAC}, {0xAD}, {0xFC}, {0x9E}, {0x9F}, {0x87, 0xC1}, {0x87, 0x05, 0, 0, 2, 0}, {0xD3, 0xC0}, {0xD3, 0x05, 0, 0, 2, 0}, {0x0F, 0xAB, 0xC1},
                                                    {0x0F, 0xAB, 0x00}, {0xDA, 0x00}, {0xDA, 0x05, 0, 0, 2, 0}, {0x0F, 0xAE, 0x10}, {0x0F, 0xAE, 0x1D, 0, 0, 2, 0}};
    for (const auto& code : none) expect(code, 0);
    expect({0x0F, 0xAB, 0xC1, 0x0F, 0x50, 0xCA, 0x87, 0xC8}, 0x04u);  // BTS, MOVMSKPS ecx, xmm2 and XCHG name one XMM register between them
    std::printf("X86-DBT PASS: prefixed, truncated and look-alike LODS, flag, XCHG, rotate, BTS, SSE and DA forms fell back (%zu forms), %zu forms translated and %llu of them were refused behind a 0x67 prefix, "
                "and runtime_xmm_mask named only the XMM side of MOVMSKPS and both sides of ANDPS and SUBPS (%llu checks)\n",
                falls.size(), translates.size(), (unsigned long long)refused, (unsigned long long)checked);
}

static_assert(offsetof(dbt::RuntimeState, mxcsr) == offsetof(dbt::RuntimeState, fs_base) + 4,
              "the MXCSR field follows fs_base, so the offsets in front of it stay fixed");

// ---- LDMXCSR and STMXCSR across the block boundary, a host fault and a store into code ----

// LDMXCSR and then FXSAVE, which only the interpreter runs: the block's load must reach the interpreter through Cpu::mxcsr, and FXSAVE must store it (and the CPU's MXCSR_MASK) as it
// stores a value the interpreter loaded itself. Then LDMXCSR in one block and STMXCSR in the block chained after it, run again on the same cache so that the second run chains.
static void ldmxcsr_reaches_the_interpreter_and_the_next_block() {
    static RuntimeMachine translated, interpreted;
    std::mt19937 rng(0x4D585343u); uint8_t data[3 * PAGE]; uint64_t cases = 0;
    translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
    const uint8_t prot[3] = {PROT_R | PROT_W, PROT_R | PROT_W, PROT_R | PROT_W};
    const uint32_t source = DATA + 0x40, image = DATA + PAGE + 0x100, copy = DATA + 2 * PAGE + 0x20;
    auto pick = [&](unsigned n) { return (n & 1) ? uint32_t(rng()) : (0x1f80u | ((uint32_t(rng()) & 3) << 13) | (uint32_t(rng()) & 0x8040u)); };
    for (unsigned n = 0; n != 400; ++n) {
        const uint32_t loaded = pick(n);
        uint32_t regs[8]; for (uint32_t& r : regs) r = uint32_t(rng());
        fresh_data(rng, data); for (unsigned k = 0; k != 4; ++k) data[source - DATA + k] = uint8_t(loaded >> (8 * k));
        std::vector<uint8_t> code = {0x0F, 0xAE, 0x15}; append32(code, source);                              // ldmxcsr [source]
        code.insert(code.end(), {0x0F, 0xAE, 0x05}); append32(code, image); code.push_back(0xF4);          // fxsave [image]
        prepare_pages(translated, data, prot); prepare_pages(interpreted, data, prot);
        translated.cpu.mxcsr = interpreted.cpu.mxcsr = uint32_t(rng());
        dbt_run("LDMXCSR then FXSAVE", translated, interpreted, code, regs, flags_with_af(rng, (n & 1) != 0), prot, 0, true);
        if (translated.cpu.mxcsr != loaded || interpreted.cpu.mxcsr != loaded || translated.memory.r32(image + 24) != loaded || translated.memory.r32(image + 28) != translated.cpu.mxcsr_mask)
            throw std::runtime_error("FXSAVE after a translated LDMXCSR did not store the loaded MXCSR and the CPU's MXCSR_MASK");
        ++cases;
    }
    std::vector<uint8_t> chain = {0x0F, 0xAE, 0x15}; append32(chain, source);                                 // block one: ldmxcsr [source]; jmp next
    chain.insert(chain.end(), {0xE9, 0, 0, 0, 0, 0x0F, 0xAE, 0x1D}); append32(chain, copy); chain.push_back(0xF4);  // block two: stmxcsr [copy]
    const uint32_t stop = CODE + uint32_t(chain.size() - 1);
    translated.load(chain); interpreted.load(chain); translated.cpu.clear_dbt_cache();
    for (unsigned run = 0; run != 6; ++run) {
        const uint32_t loaded = pick(run), before = uint32_t(rng());
        uint32_t regs[8]; for (uint32_t& r : regs) r = uint32_t(rng());
        fresh_data(rng, data); for (unsigned k = 0; k != 4; ++k) data[source - DATA + k] = uint8_t(loaded >> (8 * k));
        for (RuntimeMachine* m : {&translated, &interpreted}) {
            prepare_pages(*m, data, prot); m->cpu.eip = CODE; m->cpu.executed = 0; m->cpu.eflags = 2; m->cpu.mxcsr = before;
            std::memcpy(m->cpu.reg, regs, sizeof regs);
        }
        translated.cpu.run(stop); interpreted.cpu.run(stop);
        if (translated.cpu.mxcsr != loaded || interpreted.cpu.mxcsr != loaded || translated.memory.r32(copy) != loaded || interpreted.memory.r32(copy) != loaded ||
            std::memcmp(translated.cpu.reg, interpreted.cpu.reg, sizeof regs))
            throw std::runtime_error("LDMXCSR in one block did not reach STMXCSR in the next");
        ++cases;
    }
    std::printf("X86-DBT PASS: a translated LDMXCSR reached the interpreter's FXSAVE and the STMXCSR of the block chained after it, MXCSR_MASK included (%llu cases)\n", (unsigned long long)cases);
}

// A host fault inside a block: LDMXCSR before the faulting load has taken effect and the interpreter sees it; a faulting LDMXCSR or STMXCSR changes nothing; the host's MXCSR is the same
// as before in every case. The fault page is made inaccessible behind the translator's back (mprotect, not Memory::protect) after the block has been translated and run once.
static void ldmxcsr_host_fault_keeps_state() {
    const uint32_t source = DATA + PAGE + 0x40, fault_ea = DATA + 0x200;
    std::vector<uint8_t> load_then_fault = {0x0F, 0xAE, 0x15}; append32(load_then_fault, source); load_then_fault.push_back(0xA1); append32(load_then_fault, fault_ea); load_then_fault.push_back(0xF4);  // ldmxcsr [source]; mov eax, [fault_ea]
    std::vector<uint8_t> faulting_load = {0x0F, 0xAE, 0x15}; append32(faulting_load, fault_ea); faulting_load.push_back(0xF4);                                                                         // ldmxcsr [fault_ea]
    std::vector<uint8_t> faulting_store = {0x0F, 0xAE, 0x1D}; append32(faulting_store, fault_ea); faulting_store.push_back(0xF4);                                                                      // stmxcsr [fault_ea]
    struct Form { const char* name; std::vector<uint8_t> code; bool load_takes_effect; };
    const Form forms[] = {{"LDMXCSR then a faulting load", load_then_fault, true}, {"a faulting LDMXCSR", faulting_load, false}, {"a faulting STMXCSR", faulting_store, false}};
    std::mt19937 rng(0x4D584641u); uint64_t cases = 0;
    const uint32_t host = _mm_getcsr();
    for (const Form& f : forms) {
        for (unsigned n = 0; n != 12; ++n) {
            RuntimeMachine translated, interpreted;
            translated.load(f.code); interpreted.load(f.code);
            translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
            const uint32_t loaded = (n & 1) ? uint32_t(rng()) : (0x1f80u | ((uint32_t(rng()) & 3) << 13) | (uint32_t(rng()) & 0x8040u)), before = uint32_t(rng());
            uint8_t data[3 * PAGE]; fresh_data(rng, data);
            for (unsigned k = 0; k != 4; ++k) { data[source - DATA + k] = uint8_t(loaded >> (8 * k)); data[fault_ea - DATA + k] = uint8_t(loaded >> (8 * k)); }
            const uint8_t prot[3] = {PROT_R | PROT_W, PROT_R | PROT_W, PROT_R | PROT_W};
            prepare_pages(translated, data, prot); prepare_pages(interpreted, data, prot);
            const uint32_t stop = CODE + uint32_t(f.code.size() - 1);
            translated.cpu.mxcsr = interpreted.cpu.mxcsr = before;
            translated.cpu.run(stop);  // translates the block and runs it with every page readable
            if (::mprotect(translated.memory.base() + DATA, PAGE, PROT_NONE) != 0) throw std::runtime_error("could not make the cached fault page inaccessible");
            interpreted.memory.protect(DATA, PAGE, 0);
            uint32_t regs[8]; for (uint32_t& r : regs) r = uint32_t(rng());
            for (RuntimeMachine* m : {&translated, &interpreted}) {
                m->cpu.eip = CODE; m->cpu.executed = 0; m->cpu.eflags = 2; m->cpu.mxcsr = before; std::memcpy(m->cpu.reg, regs, sizeof regs);
            }
            bool translated_fault = false, interpreted_fault = false, host_path = false;
            try { translated.cpu.run(stop); } catch (const Fault& fault) { translated_fault = fault.kind == FaultKind::AccessViolation; host_path = std::strstr(fault.what(), "translated") != nullptr; }
            try { interpreted.cpu.run(stop); } catch (const Fault& fault) { interpreted_fault = fault.kind == FaultKind::AccessViolation; }
            const uint32_t want = f.load_takes_effect ? loaded : before;
            if (!translated_fault || !interpreted_fault || !host_path || translated.cpu.mxcsr != interpreted.cpu.mxcsr || translated.cpu.mxcsr != want ||
                std::memcmp(translated.cpu.reg, interpreted.cpu.reg, sizeof regs) || _mm_getcsr() != host)
                throw std::runtime_error(std::string(f.name) + " left the guest MXCSR, a register or the host MXCSR different from the interpreter's after a host fault");
            ++cases;
        }
    }
    std::printf("X86-DBT PASS: a host fault kept an earlier LDMXCSR, left the MXCSR alone for a faulting LDMXCSR or STMXCSR and never changed the host MXCSR (%llu cases)\n", (unsigned long long)cases);
}

// STMXCSR into a writable PROT_X page rewrites the code after it, at a fixed address and through a register: the block ends, the stale translation is retired and the page's generation moves
// as the interpreter moves it. MXCSR is 0x48484848, so the four stored bytes turn four of the eight INC EAX (40) into DEC EAX (48).
static void stmxcsr_store_into_code() {
    static RuntimeMachine translated, interpreted;
    translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
    std::mt19937 rng(0x53544D58u); uint64_t cases = 0;
    for (unsigned n = 0; n != 2 * 60; ++n) {
        const bool absolute = (n & 1) != 0;
        std::vector<uint8_t> code;
        if (!absolute) code = {0xBF, 0, 0, 0, 0};                                                          // mov edi, TARGET
        const size_t operand_at = code.size();
        if (absolute) code.insert(code.end(), {0x0F, 0xAE, 0x1D, 0, 0, 0, 0}); else code.insert(code.end(), {0x0F, 0xAE, 0x1F});  // stmxcsr [TARGET] or [edi]
        const uint32_t target = CODE + uint32_t(code.size());
        for (unsigned k = 0; k != 8; ++k) code.push_back(0x40);
        code.push_back(0xF4);
        for (unsigned k = 0; k != 4; ++k) code[(absolute ? operand_at + 3 : 1) + k] = uint8_t(target >> (8 * k));
        uint8_t data[3 * PAGE]; std::memset(data, 0, sizeof data);
        const uint8_t prot[3] = {PROT_R | PROT_W, PROT_R | PROT_W, PROT_R | PROT_W};
        uint32_t regs[8]; for (uint32_t& r : regs) r = uint32_t(rng());
        const uint32_t flags = flags_with_af(rng, (n & 2) != 0) & ~uint32_t(DF);
        std::array<uint32_t, 2> generation_moves = {};
        for (unsigned which = 0; which != 2; ++which) {
            RuntimeMachine& m = which ? interpreted : translated;
            m.load(code); m.memory.protect(CODE, PAGE, PROT_R | PROT_W | PROT_X);  // the program is writable and executable, so it can rewrite itself
            m.cpu.clear_dbt_cache(); m.cpu.dbt_fallbacks.clear();
            std::memcpy(m.cpu.reg, regs, sizeof m.cpu.reg); m.cpu.eflags = flags; m.cpu.fs_base = 0; m.cpu.mxcsr = 0x48484848u;
            prepare_pages(m, data, prot);
            const uint32_t before = m.memory.page_generation(CODE);
            m.cpu.run(CODE + uint32_t(code.size() - 1));
            generation_moves[which] = m.memory.page_generation(CODE) - before;
        }
        if (std::memcmp(translated.cpu.reg, interpreted.cpu.reg, sizeof translated.cpu.reg) || translated.cpu.eip != interpreted.cpu.eip ||
            std::memcmp(translated.memory.base() + CODE, interpreted.memory.base() + CODE, PAGE) || ((translated.cpu.eflags ^ interpreted.cpu.eflags) & FLAG_MASK) ||
            translated.cpu.mxcsr != 0x48484848u)
            throw std::runtime_error("STMXCSR into code differed from the interpreter");
        // Stale translated code would still add eight; the four rewritten bytes subtract one each, so EAX ends where it began.
        if (translated.cpu.reg[EAX] != regs[EAX]) throw std::runtime_error("STMXCSR left EAX at " + std::to_string(translated.cpu.reg[EAX]) + ": the code after the store was not retired");
        if (generation_moves[0] == 0 || generation_moves[0] != generation_moves[1])
            throw std::runtime_error("STMXCSR into code moved the code page's generation by " + std::to_string(generation_moves[0]) + " where the interpreter moved it by " + std::to_string(generation_moves[1]));
        ++cases;
    }
    std::printf("X86-DBT PASS: STMXCSR into a writable PROT_X page, at a fixed address and through a register, retired the code after it and moved the page's generation like the interpreter (%llu cases)\n", (unsigned long long)cases);
}

// CVTPS2DQ (66 0F 5B) and CVTDQ2PS (0F 5B) round by the guest's MXCSR in the interpreter. After an LDMXCSR in the same block, CVTPS2DQ runs natively while RC, FTZ and DAZ are at their
// defaults and goes to the interpreter, which runs it under the loaded MXCSR, when any of them is set; CVTDQ2PS does the same for RC alone (an integer has no denormal to flush). Either way
// the results match, as do the MXCSR control and mask bits; a block's own conversions do not record the sticky exception flags (bits 0 to 5), so those are not compared.
static void ldmxcsr_makes_conversions_use_the_guest_mxcsr() {
    static RuntimeMachine translated, interpreted;
    std::mt19937 rng(0x4D584346u); uint8_t data[3 * PAGE]; uint64_t cases = 0, native = 0, handed_over = 0, memory_forms = 0;
    translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
    const uint8_t prot[3] = {PROT_R | PROT_W, PROT_R | PROT_W, PROT_R | PROT_W};
    static const uint32_t fractions[] = {0x3fc00000u, 0x40200000u, 0xbfc00000u, 0xc0200000u, 0x3f000000u, 0xbf000000u, 0x3f99999au, 0xbf99999au, 0x4b000001u, 0x4effffffu, 0xcf000000u, 0x7fc00000u, 0x00000001u};
    static const uint32_t wide_ints[] = {0x01000001u, 0x01000003u, 0x7fffffffu, 0x80000001u, 0xfeffffffu, 0x12345679u, 5u, 0xfffffffbu};
    const uint32_t source = DATA + 0x40;
    for (unsigned n = 0; n != 2 * 3 * 600; ++n) {
        const bool double_prefix = (n & 1) == 0, memory = (n / 2) % 3 == 2;   // 66 0F 5B is CVTPS2DQ, 0F 5B is CVTDQ2PS
        const uint32_t controls = (n % 4 == 0) ? 0u : ((uint32_t(rng()) & 3) << 13) | (uint32_t(rng()) & 0x8040u);
        const uint32_t loaded = 0x1f80u | controls | (uint32_t(rng()) & 0x3fu);  // the sticky flags at random too
        uint32_t regs[8]; for (uint32_t& r : regs) r = edge_value(rng);
        uint32_t xmm[8][4];
        for (auto& row : xmm) for (uint32_t& lane : row)
            lane = (rng() & 1) ? (double_prefix ? fractions[rng() % 13] : wide_ints[rng() % 8]) : (double_prefix ? float_edge(rng) : uint32_t(rng()));
        fresh_data(rng, data);
        for (unsigned k = 0; k != 4; ++k) data[source - DATA + k] = uint8_t(loaded >> (8 * k));
        const uint32_t target = DATA + PAGE + (below(rng, PAGE - 32) & ~15u);
        if (memory) for (unsigned k = 0; k != 4; ++k) {  // the operand's four lanes
            const uint32_t lane = (rng() & 1) ? (double_prefix ? fractions[rng() % 13] : wide_ints[rng() % 8]) : uint32_t(rng());
            for (unsigned b = 0; b != 4; ++b) data[target - DATA + 4 * k + b] = uint8_t(lane >> (8 * b));
        }
        std::vector<uint8_t> code = {0x0F, 0xAE, 0x15}; append32(code, source);                       // ldmxcsr [source]
        if (double_prefix) code.push_back(0x66);
        code.insert(code.end(), {0x0F, 0x5B});
        const uint8_t field = uint8_t(rng() & 7);
        if (memory) { const auto tail = plain_operand(rng, field, regs, target); code.insert(code.end(), tail.begin(), tail.end()); }
        else code.push_back(uint8_t(0xC0 | (field << 3) | (rng() & 7)));
        code.push_back(0xF4);
        dbt_set_xmm(translated, interpreted, xmm);
        prepare_pages(translated, data, prot); prepare_pages(interpreted, data, prot);
        translated.cpu.mxcsr = interpreted.cpu.mxcsr = 0x1f80u;
        const bool defaults = (loaded & (double_prefix ? 0xE040u : 0x6000u)) == 0;  // CVTDQ2PS depends on RC alone, CVTPS2DQ on RC, FTZ and DAZ
        const DbtRun r = dbt_run(std::string(double_prefix ? "CVTPS2DQ" : "CVTDQ2PS") + (memory ? " memory" : " register") + " under MXCSR " + std::to_string(loaded),
                                       translated, interpreted, code, regs, flags_with_af(rng, (n & 4) != 0), prot, defaults ? 1 : 0, true);
        if (!defaults && !r.handed) throw std::runtime_error("a conversion ran natively under a guest MXCSR with a control bit it depends on set");
        if ((translated.cpu.mxcsr ^ interpreted.cpu.mxcsr) & ~0x3fu) throw std::runtime_error("a conversion left the guest MXCSR controls different from the interpreter's");
        if ((translated.cpu.mxcsr ^ loaded) & ~0x3fu) throw std::runtime_error("a conversion changed the controls or the mask bits of the loaded MXCSR");
        ++(defaults ? native : handed_over); memory_forms += memory; ++cases;
    }
    if (!native || !handed_over || !memory_forms) throw std::runtime_error("the MXCSR conversion test never ran natively, never handed over or never used memory");
    std::printf("X86-DBT PASS: CVTPS2DQ and CVTDQ2PS under a loaded MXCSR matched the interpreter (control bits; sticky exception flags unchanged in native blocks), natively at the default controls and through it with RC (CVTDQ2PS) or RC, FTZ or DAZ (CVTPS2DQ) set (%llu cases, %llu translated, %llu handed over, %llu from memory)\n",
                (unsigned long long)cases, (unsigned long long)native, (unsigned long long)handed_over, (unsigned long long)memory_forms);
}

// ---- PUNPCKHBW, PADDB, PCMPGTD, CVTPS2DQ and PUNPCKLQDQ (66 0F 68, FC, 66, 5B and 6C) ----

// Register and memory forms, with XMM lanes on the edges: the interpreter's XMM registers, registers, flags and memory. An aligned memory operand translates; a misaligned one is the
// interpreter's (the host would fault, the interpreter takes any address), and an unreadable one faults the same way.
static void hot_sse2_vector_differential() {
    static RuntimeMachine translated, interpreted;
    std::mt19937 rng(0x53533256u); uint8_t data[3 * PAGE]; uint64_t native = 0, handed_over = 0, faults = 0, memory_forms = 0;
    translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
    static const uint8_t ops[5] = {0x68, 0xFC, 0x66, 0x5B, 0x6C};
    for (unsigned n = 0; n != 5 * 8 * 160; ++n) {
        const uint8_t op = ops[n % 5]; const unsigned mode = (n / 5) % 8;  // 0..3 register, 4 and 5 aligned memory, 6 misaligned memory, 7 an unreadable operand
        uint8_t prot[3] = {PROT_R | PROT_W, PROT_R | PROT_W, PROT_R | PROT_W};
        uint32_t regs[8]; for (uint32_t& r : regs) r = edge_value(rng);
        uint32_t xmm[8][4]; for (auto& row : xmm) sse_edge_lanes(rng, row);
        fresh_data(rng, data);
        uint32_t target = DATA + PAGE + (below(rng, PAGE - 48) & ~15u);
        if (mode == 6) target += 1 + below(rng, 15);
        if (mode == 7) prot[1] = (n & 8) ? uint8_t(PROT_W) : uint8_t(0);
        std::vector<uint8_t> code = {0x66, 0x0F, op};
        const uint8_t field = uint8_t(rng() & 7);
        if (mode < 4) code.push_back(uint8_t(0xC0 | (field << 3) | (rng() & 7)));
        else { const auto tail = plain_operand(rng, field, regs, target); code.insert(code.end(), tail.begin(), tail.end()); }
        code.push_back(0xF4);
        dbt_set_xmm(translated, interpreted, xmm);
        translated.cpu.mxcsr = interpreted.cpu.mxcsr = 0x1f80u;
        prepare_pages(translated, data, prot); prepare_pages(interpreted, data, prot);
        char hex[8]; std::snprintf(hex, sizeof hex, "%02X", op);
        const DbtRun r = dbt_run(std::string("66 0F ") + hex + " mode " + std::to_string(mode), translated, interpreted, code, regs, flags_with_af(rng, (n & 1) != 0), prot,
                                       mode == 7 ? 0 : mode == 6 ? 2 : 1, true, mode == 7);
        faults += r.run.translated_faulted; ++(r.handed ? handed_over : native); memory_forms += mode >= 4;
    }
    if (!faults || !native || !handed_over || !memory_forms) throw std::runtime_error("the SSE2 vector test never faulted, ran natively, handed over or used memory");
    std::printf("X86-DBT PASS: PUNPCKHBW, PADDB, PCMPGTD, CVTPS2DQ and PUNPCKLQDQ matched the interpreter in register and memory forms (%llu translated, %llu handed over, %llu faults, %llu from memory)\n",
                (unsigned long long)native, (unsigned long long)handed_over, (unsigned long long)faults, (unsigned long long)memory_forms);
}

// What translates and what stays with the interpreter among the new SSE2, MXCSR and string encodings, and the XMM registers a block must keep live for them.
static void hot_sse2_mxcsr_and_string_decode_contract() {
    const std::vector<std::vector<uint8_t>> falls = {
        {0x0F, 0x68, 0xC1}, {0x0F, 0xFC, 0xC1}, {0x0F, 0x66, 0xC1}, {0x0F, 0x6C, 0xC1},                                                                    // the MMX forms
        {0xF3, 0x0F, 0x68, 0xC1}, {0xF2, 0x0F, 0x68, 0xC1}, {0xF3, 0x0F, 0xFC, 0xC1}, {0xF2, 0x0F, 0xFC, 0xC1}, {0xF3, 0x0F, 0x66, 0xC1}, {0xF2, 0x0F, 0x66, 0xC1},
        {0xF3, 0x0F, 0x6C, 0xC1}, {0xF2, 0x0F, 0x6C, 0xC1}, {0xF3, 0x0F, 0x5B, 0xC1}, {0xF2, 0x0F, 0x5B, 0xC1},                                                // wrong prefixes
        {0x66, 0x0F, 0x68}, {0x66, 0x0F, 0xFC}, {0x66, 0x0F, 0x66}, {0x66, 0x0F, 0x5B}, {0x66, 0x0F, 0x6C}, {0x66, 0x0F, 0x6C, 0x05, 0, 0},                     // truncated
        {0x64, 0x66, 0x0F, 0x68, 0xC1}, {0x66, 0x66, 0x0F, 0xFC, 0xC1}, {0xF3, 0x66, 0x0F, 0x66, 0xC1}, {0x66, 0xF3, 0x0F, 0x6C, 0xC1}, {0xF0, 0x66, 0x0F, 0x5B, 0xC1},  // stacked
        {0x0F, 0xAE, 0xD0}, {0x0F, 0xAE, 0xD8}, {0x0F, 0xAE, 0x00}, {0x0F, 0xAE, 0x08}, {0x0F, 0xAE, 0x20}, {0x0F, 0xAE, 0x28}, {0x0F, 0xAE, 0x30}, {0x0F, 0xAE, 0x38},  // registers and other groups
        {0x0F, 0xAE, 0xE8}, {0x0F, 0xAE, 0xF0}, {0x0F, 0xAE, 0xF8}, {0x0F, 0xAE}, {0x0F, 0xAE, 0x15, 0, 0},                                                     // fences, truncated
        {0x66, 0x0F, 0xAE, 0x10}, {0xF3, 0x0F, 0xAE, 0x10}, {0xF2, 0x0F, 0xAE, 0x18}, {0xF0, 0x0F, 0xAE, 0x10}, {0x64, 0x0F, 0xAE, 0x10},                       // prefixed
    };
    for (size_t i = 0; i != falls.size(); ++i) {
        bool fell_back = false;
        try { (void)dbt::runtime_translate(falls[i], CODE); } catch (const std::runtime_error&) { fell_back = true; }
        if (!fell_back) throw std::runtime_error("form " + std::to_string(i) + " was translated instead of falling back");
    }
    std::vector<std::vector<uint8_t>> translates = {
        {0x0F, 0xAE, 0x10}, {0x0F, 0xAE, 0x18}, {0x0F, 0xAE, 0x15, 0, 0, 2, 0}, {0x0F, 0xAE, 0x1D, 0, 0, 2, 0}, {0x0F, 0xAE, 0x50, 0x04}, {0x0F, 0xAE, 0x5C, 0x24, 0x04},
        {0x0F, 0xAE, 0x93, 0, 1, 0, 0}, {0x0F, 0xAE, 0x14, 0x8B}, {0x0F, 0xAE, 0x1C, 0x8B},
        {0xF3, 0xA6}, {0xF2, 0xA6}, {0xF3, 0xAE}, {0xF2, 0xAE}, {0x66, 0xF3, 0xA5}, {0x66, 0xF3, 0xAB},
    };
    for (uint8_t op : {uint8_t(0x68), uint8_t(0xFC), uint8_t(0x66), uint8_t(0x5B), uint8_t(0x6C)}) {
        translates.push_back({0x66, 0x0F, op, 0xC1}); translates.push_back({0x66, 0x0F, op, 0xFF}); translates.push_back({0x66, 0x0F, op, 0x00});
        translates.push_back({0x66, 0x0F, op, 0x05, 0, 0, 2, 0}); translates.push_back({0x66, 0x0F, op, 0x44, 0x24, 0x04});
    }
    for (size_t i = 0; i != translates.size(); ++i)
        try { (void)dbt::runtime_translate(translates[i], CODE); }
        catch (const std::runtime_error& e) { throw std::runtime_error("supported form " + std::to_string(i) + " did not translate: " + e.what()); }
    uint64_t refused = 0;  // 0x67 is refused in front of every one of them
    for (const auto& form : translates) {
        std::vector<uint8_t> prefixed = {0x67}; prefixed.insert(prefixed.end(), form.begin(), form.end());
        bool fell_back = false;
        try { (void)dbt::runtime_translate(prefixed, CODE); } catch (const std::runtime_error&) { fell_back = true; }
        if (!fell_back) throw std::runtime_error("a 0x67 form was translated");
        ++refused;
    }
    uint64_t checked = 0;
    auto expect = [&](const std::vector<uint8_t>& code, unsigned want) {
        const unsigned got = dbt::runtime_xmm_mask(code);
        if (got != want) throw std::runtime_error("runtime_xmm_mask is " + std::to_string(got) + ", wanted " + std::to_string(want) + ", for the form starting " +
                                                  std::to_string(code[0]) + " " + std::to_string(code.size() > 1 ? code[1] : 0) + " " + std::to_string(code.size() > 2 ? code[2] : 0));
        ++checked;
    };
    for (uint8_t op : {uint8_t(0x68), uint8_t(0xFC), uint8_t(0x66), uint8_t(0x5B), uint8_t(0x6C)}) {
        for (unsigned m = 0xC0; m != 0x100; ++m) expect({0x66, 0x0F, op, uint8_t(m)}, (1u << ((m >> 3) & 7)) | (1u << (m & 7)));
        for (unsigned field = 0; field != 8; ++field) expect({0x66, 0x0F, op, uint8_t((field << 3) | 5), 0x00, 0x00, 0x02, 0x00}, 1u << field);
    }
    for (const auto& code : std::vector<std::vector<uint8_t>>{{0x0F, 0xAE, 0x10}, {0x0F, 0xAE, 0x18}, {0x0F, 0xAE, 0x15, 0, 0, 2, 0}, {0x0F, 0xAE, 0x5C, 0x24, 0x04},
                                                              {0xF3, 0xA6}, {0xF2, 0xA6}, {0xF3, 0xAE}, {0xF2, 0xAE}, {0x66, 0xF3, 0xA5}, {0x66, 0xF3, 0xAB}}) expect(code, 0);
    expect({0x0F, 0xAE, 0x10, 0x66, 0x0F, 0x5B, 0xCA, 0x0F, 0xAE, 0x18}, 0x06u);  // LDMXCSR, CVTPS2DQ xmm1, xmm2 and STMXCSR name only the two XMM registers of the conversion
    std::printf("X86-DBT PASS: look-alike, wrong-prefix, truncated and register forms of the SSE2 integer opcodes, LDMXCSR and STMXCSR fell back (%zu forms), %zu forms translated and %llu of them were refused behind a 0x67 prefix, "
                "and runtime_xmm_mask named both XMM operands of the new opcodes and none for LDMXCSR, STMXCSR and the string forms (%llu checks)\n",
                falls.size(), translates.size(), (unsigned long long)refused, (unsigned long long)checked);
}

// ---- REPE and REPNE CMPSB and SCASB, REP MOVSW and REP STOSW (66 F3 A5, 66 F3 AB) ----

static const std::vector<uint8_t> CMPS_SCAS_FORMS[4] = {{0xF3, 0xA6}, {0xF2, 0xA6}, {0xF3, 0xAE}, {0xF2, 0xAE}};  // REPE CMPSB, REPNE CMPSB, REPE SCASB, REPNE SCASB

// REPE and REPNE CMPSB and SCASB, forward and backward, for counts from zero to past the loop limit, with the element that ends the loop at every position (or none): the interpreter's
// registers (ESI, EDI and ECX included), flags after the last compared element (CF, PF, AF, ZF, SF and OF, with DF kept) and memory. ECX = 0 compares nothing and keeps the flags. A
// count above the limit goes to the interpreter. The operands run across page ends, and a range may be compared with itself.
static void rep_cmps_scas_differential() {
    static RuntimeMachine translated, interpreted;
    std::mt19937 rng(0x434D5053u); uint8_t data[3 * PAGE];
    uint64_t native = 0, handed_over = 0, backward = 0, ended_early = 0, ran_out = 0, empty = 0;
    translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
    const uint8_t prot[3] = {PROT_R | PROT_W, PROT_R | PROT_W, PROT_R | PROT_W};
    static const uint32_t counts[] = {0, 1, 2, 3, 7, 8, 31, 63, 64, 65, 100, 300};
    for (unsigned n = 0; n != 4 * 2 * 12 * 50; ++n) {
        const unsigned form = n % 4; const bool repne = (form & 1) != 0, scas = form >= 2, down = (n / 4) % 2 != 0;
        const uint32_t count = counts[(n / 8) % 12], extent = count ? count : 1;
        const uint32_t stop_at = count ? uint32_t(rng() % (count + 1)) : 0;  // the element after which the loop ends; count: none does
        const bool same_range = !scas && n % 7 == 0;
        // The lowest address of each range: 0 page 0 and page 1, 1 the source across the end of page 0, 2 the destination across the end of page 1.
        const unsigned layout = rng() % 3;
        uint32_t low_source = DATA + 0x40 + below(rng, 0x300), low_destination = DATA + PAGE + 0x40 + below(rng, 0x300);
        if (layout == 1) { low_source = DATA + PAGE - below(rng, 40); low_destination = DATA + 2 * PAGE + 0x40 + below(rng, 0x300); }
        if (layout == 2) low_destination = DATA + 2 * PAGE - below(rng, 40);
        if (same_range) low_destination = low_source;
        const uint32_t esi = down ? low_source + extent - 1 : low_source, edi = down ? low_destination + extent - 1 : low_destination;
        auto at = [&](uint32_t start, uint32_t i) { return down ? start - i : start + i; };
        fresh_data(rng, data);
        const uint8_t al = byte_edge(rng);
        for (uint32_t i = 0; i <= stop_at && i < count && !same_range; ++i) {
            const bool equal = (i < stop_at) != repne;  // REPE goes on while equal and REPNE while different
            uint8_t& right = data[at(edi, i) - DATA];
            const uint8_t left = scas ? al : data[at(esi, i) - DATA];
            if (equal) right = left;
            else { do right = byte_edge(rng); while (right == left); }
        }
        uint32_t regs[8]; for (uint32_t& r : regs) r = edge_value(rng);
        regs[ESI] = esi; regs[EDI] = edi; regs[ECX] = count; regs[EAX] = (regs[EAX] & ~0xffu) | al;
        std::vector<uint8_t> code = CMPS_SCAS_FORMS[form]; code.push_back(0xF4);
        const uint32_t flags = (flags_with_af(rng, (n & 1) != 0) & ~uint32_t(DF)) | (down ? uint32_t(DF) : 0u);
        prepare_pages(translated, data, prot); prepare_pages(interpreted, data, prot);
        const std::string tag = std::string(repne ? "REPNE " : "REPE ") + (scas ? "SCASB" : "CMPSB") + (down ? " DF" : "") + " count " + std::to_string(count) + " stop " + std::to_string(stop_at);
        const DbtRun r = dbt_run(tag, translated, interpreted, code, regs, flags, prot, count > dbt::runtime_string_limit ? 2 : 1, false);
        if ((translated.cpu.eflags ^ flags) & DF) throw std::runtime_error(tag + " changed DF");
        if (!count && (std::memcmp(translated.cpu.reg, regs, sizeof regs) || ((translated.cpu.eflags ^ flags) & FLAG_MASK))) throw std::runtime_error(tag + " with ECX = 0 changed a register or a flag");
        ++(r.handed ? handed_over : native); backward += down; empty += !count;
        ended_early += count && translated.cpu.reg[ECX] != 0; ran_out += count && translated.cpu.reg[ECX] == 0;
    }
    if (!native || !handed_over || !backward || !ended_early || !ran_out || !empty) throw std::runtime_error("the CMPSB and SCASB test never covered a direction, an early end, a full run, an empty count or a hand-over");
    std::printf("X86-DBT PASS: REPE/REPNE CMPSB and SCASB matched the interpreter in both directions, flags after the last element included (%llu translated, %llu handed over for a long count, %llu backward, %llu ended early, %llu ran to ECX = 0, %llu with ECX = 0)\n",
                (unsigned long long)native, (unsigned long long)handed_over, (unsigned long long)backward, (unsigned long long)ended_early, (unsigned long long)ran_out, (unsigned long long)empty);
}

// A fault in the middle of REPE or REPNE CMPSB or SCASB leaves ESI, EDI, ECX and the flags as of the last whole element, as the interpreter's element loop does: an operand that runs
// up into (or down into) a page that is unreadable or write-only, after any number of elements.
static void rep_cmps_scas_fault_differential() {
    static RuntimeMachine translated, interpreted;
    std::mt19937 rng(0x434D4654u); uint8_t data[3 * PAGE]; uint64_t cases = 0, faults = 0, partial = 0;
    translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
    for (unsigned n = 0; n != 4 * 2 * 3 * 2 * 120; ++n) {
        const unsigned form = n % 4; const bool repne = (form & 1) != 0, scas = form >= 2, down = (n / 4) % 2 != 0;
        const bool on_source = !scas && (n / 8) % 3 == 0, second_kind = (n / 24) % 2 != 0;  // which operand runs into the bad page, and how the page denies the read
        const uint32_t count = 1 + uint32_t(rng() % 40), before = uint32_t(rng() % (count + 2));
        // Page 1 is the bad page. Ascending, the bad operand starts `before` elements short of the end of page 0; descending, `before` elements above the start of page 2.
        const uint32_t bad_start = down ? DATA + 2 * PAGE + before - 1 : DATA + PAGE - before;
        const uint32_t good_start = down ? DATA + 0x800 : DATA + 2 * PAGE + 0x800;
        uint8_t prot[3] = {PROT_R | PROT_W, PROT_R | PROT_W, PROT_R | PROT_W};
        prot[1] = second_kind ? uint8_t(PROT_W) : uint8_t(0);
        // Page 0 holds 0x55; page 2 holds what keeps the loop going next to it (the same byte for REPE, another for REPNE), and AL does for SCASB.
        std::memset(data, 0x55, sizeof data); std::memset(data + 2 * PAGE, repne ? 0x66 : 0x55, PAGE);
        uint32_t regs[8]; for (uint32_t& r : regs) r = uint32_t(rng());
        regs[ESI] = on_source ? bad_start : good_start; regs[EDI] = on_source ? good_start : bad_start; regs[ECX] = count;  // SCASB reads [EDI] alone, so it is the bad operand
        regs[EAX] = (regs[EAX] & ~0xffu) | (repne ? 0x77u : 0x55u);
        std::vector<uint8_t> code = CMPS_SCAS_FORMS[form]; code.push_back(0xF4);
        const uint32_t flags = (flags_with_af(rng, false) & ~uint32_t(DF)) | (down ? uint32_t(DF) : 0u);
        prepare_pages(translated, data, prot); prepare_pages(interpreted, data, prot);
        const DbtRun r = dbt_run("CMPSB/SCASB fault " + std::to_string(n), translated, interpreted, code, regs, flags, prot, 0, false, true);
        if (r.run.translated_faulted) {
            ++faults; partial += translated.cpu.reg[ECX] != regs[ECX];
            if (translated.cpu.reg[ESI] != interpreted.cpu.reg[ESI] || translated.cpu.reg[EDI] != interpreted.cpu.reg[EDI] || translated.cpu.reg[ECX] != interpreted.cpu.reg[ECX])
                throw std::runtime_error("a CMPSB or SCASB fault left ESI, EDI or ECX differently from the interpreter");
        }
        ++cases;
    }
    if (!faults || !partial) throw std::runtime_error("the CMPSB and SCASB fault test never faulted, or never after a whole element");
    std::printf("X86-DBT PASS: REPE/REPNE CMPSB and SCASB faulted like the interpreter's element loop, partial ESI, EDI, ECX and flags included (%llu cases, %llu faults, %llu after whole elements)\n",
                (unsigned long long)cases, (unsigned long long)faults, (unsigned long long)partial);
}

// REP MOVSW and REP STOSW with the 66 in front of the F3 (66 F3 A5 and 66 F3 AB; F3 66 A5 stays with the interpreter), forward and backward, over disjoint, overlapping and identical ranges
// at odd and even addresses and for counts around the loop limit: the interpreter's registers, flags (DF kept) and memory. ECX = 0 changes nothing. A count above the limit and a word across
// a page end go to the interpreter.
static void rep_word_string_differential() {
    static RuntimeMachine translated, interpreted;
    std::mt19937 rng(0x5257534Du); uint8_t data[3 * PAGE]; uint64_t native = 0, handed_over = 0, backward = 0, empty = 0;
    translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
    const uint8_t prot[3] = {PROT_R | PROT_W, PROT_R | PROT_W, PROT_R | PROT_W};
    static const uint32_t counts[] = {0, 1, 2, 3, 7, 8, 31, 63, 64, 65, 100, 300};
    for (unsigned n = 0; n != 2 * 2 * 12 * 6 * 8; ++n) {
        const bool movs = n % 2 == 0, down = (n / 2) % 2 != 0;
        const uint32_t count = counts[(n / 4) % 12], extent = count * 2;
        const unsigned overlap = (n / 48) % 6;  // 0 disjoint, 1 the destination one word above the source, 2 one word below, 3 the same range, 4 and 5 disjoint
        uint32_t esi = DATA + 0x80 + below(rng, 0x400), edi = DATA + PAGE + 0x80 + below(rng, 0x400);
        if (overlap == 1) edi = esi + 2; else if (overlap == 2) edi = esi - 2; else if (overlap == 3) edi = esi;
        if (!down && n % 7 == 0) esi = DATA + PAGE - 2 - below(rng, 12);       // the source runs across the end of page 0 into page 1
        if (!down && n % 5 == 0) edi = DATA + 2 * PAGE - 2 - below(rng, 12);   // the destination across the end of page 1, from an odd or an even address
        if (down) { esi += extent; edi += extent; }                            // the first element is the highest
        uint32_t regs[8]; for (uint32_t& r : regs) r = uint32_t(rng());
        regs[ESI] = esi; regs[EDI] = edi; regs[ECX] = count;
        fresh_data(rng, data);
        std::vector<uint8_t> code = {0x66, 0xF3, uint8_t(movs ? 0xA5 : 0xAB), 0xF4};
        const uint32_t flags = (flags_with_af(rng, (n & 1) != 0) & ~uint32_t(DF)) | (down ? uint32_t(DF) : 0u);
        prepare_pages(translated, data, prot); prepare_pages(interpreted, data, prot);
        const bool crosses = dbt_crosses(edi, 2, count, down) || (movs && dbt_crosses(esi, 2, count, down));
        const std::string tag = std::string("REP ") + (movs ? "MOVSW" : "STOSW") + (down ? " DF" : "") + " count " + std::to_string(count) + " overlap " + std::to_string(overlap);
        const DbtRun r = dbt_run(tag, translated, interpreted, code, regs, flags, prot, count > dbt::runtime_string_limit || crosses ? 2 : 1, false);
        if ((translated.cpu.eflags ^ flags) & DF) throw std::runtime_error(tag + " changed DF");
        if (!count && (std::memcmp(translated.cpu.reg, regs, sizeof regs) || ((translated.cpu.eflags ^ flags) & FLAG_MASK))) throw std::runtime_error(tag + " with ECX = 0 changed a register or a flag");
        ++(r.handed ? handed_over : native); backward += down; empty += !count;
    }
    if (!native || !handed_over || !backward || !empty) throw std::runtime_error("the REP word string test never covered a direction, an empty count, a translated run or a hand-over");
    std::printf("X86-DBT PASS: REP MOVSW and REP STOSW (66 F3 A5 and 66 F3 AB) matched the interpreter in both directions over overlapping ranges (%llu translated, %llu handed over for a long count or a page-end word, %llu backward, %llu with ECX = 0)\n",
                (unsigned long long)native, (unsigned long long)handed_over, (unsigned long long)backward, (unsigned long long)empty);
}

// A fault in the middle of REP MOVSW or REP STOSW leaves ESI, EDI and ECX as of the last whole word and every word before it stored, as the interpreter's element loop does: a source or a
// destination that runs into an unreadable, read-only or write-only page, forward and backward, a word that straddles the page end, and a store into a page that is not writable.
static void rep_word_string_fault_differential() {
    static RuntimeMachine translated, interpreted;
    std::mt19937 rng(0x5257464Cu); uint8_t data[3 * PAGE]; uint64_t cases = 0, faults = 0, partial = 0;
    translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
    for (unsigned n = 0; n != 2 * 2 * 3 * 2 * 240; ++n) {
        const bool movs = n % 2 == 0, down = (n / 2) % 2 != 0, on_source = movs && (n / 4) % 3 == 0, second_kind = (n / 12) % 2 != 0;
        const uint32_t count = 1 + uint32_t(rng() % 40), before = uint32_t(rng() % (count + 2)), skew = uint32_t(rng() % 2);
        const uint32_t bad_start = down ? DATA + 2 * PAGE + before * 2 + skew : DATA + PAGE - before * 2 - skew;
        const uint32_t good_start = down ? DATA + 0x800 : DATA + 2 * PAGE + 0x800;
        uint8_t prot[3] = {PROT_R | PROT_W, PROT_R | PROT_W, PROT_R | PROT_W};
        prot[1] = on_source ? (second_kind ? uint8_t(PROT_W) : uint8_t(0)) : (second_kind ? uint8_t(PROT_R) : uint8_t(0));
        uint32_t regs[8]; for (uint32_t& r : regs) r = uint32_t(rng());
        regs[ESI] = on_source ? bad_start : good_start; regs[EDI] = on_source ? good_start : bad_start; regs[ECX] = count;
        fresh_data(rng, data);
        std::vector<uint8_t> code = {0x66, 0xF3, uint8_t(movs ? 0xA5 : 0xAB), 0xF4};
        const uint32_t flags = (flags_with_af(rng, false) & ~uint32_t(DF)) | (down ? uint32_t(DF) : 0u);
        prepare_pages(translated, data, prot); prepare_pages(interpreted, data, prot);
        const DbtRun r = dbt_run("word string fault " + std::to_string(n), translated, interpreted, code, regs, flags, prot, 0, false, true);
        if (r.run.translated_faulted) {
            ++faults; partial += translated.cpu.reg[ECX] != regs[ECX];
            if (translated.cpu.reg[ESI] != interpreted.cpu.reg[ESI] || translated.cpu.reg[EDI] != interpreted.cpu.reg[EDI] || translated.cpu.reg[ECX] != interpreted.cpu.reg[ECX])
                throw std::runtime_error("a word string fault left ESI, EDI or ECX differently from the interpreter");
        }
        ++cases;
    }
    if (!faults || !partial) throw std::runtime_error("the word string fault test never faulted, or never after a whole word");
    std::printf("X86-DBT PASS: REP MOVSW and REP STOSW faulted like the interpreter's element loop, partial ESI, EDI, ECX and stores included (%llu cases, %llu faults, %llu after whole words)\n",
                (unsigned long long)cases, (unsigned long long)faults, (unsigned long long)partial);
}

// REPE and REPNE CMPSB and SCASB and REP MOVSW and REP STOSW with ESI and EDI at the ends of the address space: the bottom pages and the top page are mapped, so a run goes
// round 2^32 in either direction, and the pages beside them are not, so a run also falls off the mapped edge. Registers (ESI, EDI and ECX included), flags, the faults and the
// memory of the edge pages match the interpreter; a word across the wrap goes to the interpreter.
static void rep_string_wraps_at_the_ends_of_the_address_space() {
    static RuntimeMachine translated, interpreted;
    std::mt19937 rng(0x57524150u); uint8_t data[3 * PAGE], edge_data[2 * PAGE];
    uint64_t cases = 0, faults = 0, wrapped = 0;
    constexpr uint32_t top = 0u - PAGE;
    translated.cpu.dbt_enabled = true; interpreted.cpu.dbt_enabled = false;
    for (RuntimeMachine* m : {&translated, &interpreted}) { m->memory.map(0, 2 * PAGE, PROT_R | PROT_W); m->memory.map(top, PAGE, PROT_R | PROT_W); }
    const uint8_t prot[3] = {PROT_R | PROT_W, PROT_R | PROT_W, PROT_R | PROT_W};
    static const std::vector<uint8_t> forms[6] = {{0xF3, 0xA6}, {0xF2, 0xA6}, {0xF3, 0xAE}, {0xF2, 0xAE}, {0x66, 0xF3, 0xA5}, {0x66, 0xF3, 0xAB}};
    auto start = [&]() -> uint32_t {
        switch (rng() % 4) {
        case 0: return 0u - 1 - below(rng, 6);          // the last bytes of the top page: going up wraps to 0
        case 1: return below(rng, 6);                   // the first bytes of the bottom page: going down wraps to the top
        case 2: return top + below(rng, 6);             // the start of the top page: going down leaves the mapping
        default: return 2 * PAGE - 1 - below(rng, 6);   // the end of the bottom pages: going up leaves the mapping
        }
    };
    for (unsigned n = 0; n != 6 * 2 * 400; ++n) {
        const unsigned form = n % 6; const bool down = (n / 6) % 2 != 0;
        const uint32_t count = 1 + below(rng, 9);
        // Every byte alike keeps REPE going and REPNE stopping at once; random bytes end either one early.
        if ((n / 12) % 2 == 0) std::memset(edge_data, 0x55, sizeof edge_data); else for (uint8_t& b : edge_data) b = uint8_t(rng());
        for (RuntimeMachine* m : {&translated, &interpreted}) { m->memory.write_bytes(0, edge_data, 2 * PAGE); m->memory.write_bytes(top, edge_data, PAGE); }
        fresh_data(rng, data);
        prepare_pages(translated, data, prot); prepare_pages(interpreted, data, prot);
        uint32_t regs[8]; for (uint32_t& r : regs) r = edge_value(rng);
        regs[ESI] = start(); regs[EDI] = start(); regs[ECX] = count; regs[EAX] = (regs[EAX] & ~0xffu) | ((n & 1) ? 0x55u : 0x77u);
        std::vector<uint8_t> code = forms[form]; code.push_back(0xF4);
        const uint32_t flags = (flags_with_af(rng, (n & 2) != 0) & ~uint32_t(DF)) | (down ? uint32_t(DF) : 0u);
        const std::string tag = "string form " + std::to_string(form) + (down ? " DF" : "") + " ESI " + std::to_string(regs[ESI]) + " EDI " + std::to_string(regs[EDI]) + " count " + std::to_string(count);
        const DbtRun r = dbt_run(tag, translated, interpreted, code, regs, flags, prot, 0, false, true);
        if (std::memcmp(translated.memory.base(), interpreted.memory.base(), 2 * PAGE) || std::memcmp(translated.memory.base() + top, interpreted.memory.base() + top, PAGE))
            throw std::runtime_error(tag + " left the edge pages different from the interpreter's");
        const uint32_t after = translated.cpu.reg[EDI];
        faults += r.run.translated_faulted; wrapped += !r.run.translated_faulted && (down ? after > regs[EDI] : after < regs[EDI]); ++cases;
    }
    if (!faults || !wrapped) throw std::runtime_error("the address-space-end string test never faulted, or never wrapped round 2^32");
    std::printf("X86-DBT PASS: REPE/REPNE CMPSB and SCASB and REP MOVSW and STOSW wrapped round 2^32 and ran off the mapped edge like the interpreter (%llu cases, %llu faults, %llu wrapped)\n",
                (unsigned long long)cases, (unsigned long long)faults, (unsigned long long)wrapped);
}

// The fault ring, oldest first.
static std::vector<uint32_t> recent_pcs(const Cpu& cpu) {
    std::vector<uint32_t> pcs;
    for (unsigned i = 0; i < cpu.recent_count; ++i)
        pcs.push_back(cpu.recent_eip[(cpu.recent_next + cpu.recent_eip.size() - cpu.recent_count + i) % cpu.recent_eip.size()]);
    return pcs;
}

// With trace_fault_context, each translated block is recorded at its guest PC in order, and a fault from a block that
// jumped to 0 reports that block in its fault context.
static void recent_eip_tracks_translated_blocks() {
    static RuntimeMachine chain, jump;
    std::vector<uint8_t> code(0x30, 0xCC);
    const uint8_t blocks[] = {0xB8, 1, 0, 0, 0, 0xE9, 6, 0, 0, 0};  // mov eax, 1; jmp CODE+0x10
    const uint8_t next[] = {0xBB, 2, 0, 0, 0, 0xE9, 6, 0, 0, 0};    // mov ebx, 2; jmp CODE+0x20
    std::copy(blocks, blocks + sizeof blocks, code.begin());
    std::copy(next, next + sizeof next, code.begin() + 0x10);
    chain.cpu.dbt_enabled = true; chain.cpu.trace_fault_context = true; chain.cpu.clear_dbt_cache();
    chain.load(code); chain.cpu.recent_count = chain.cpu.recent_next = 0;
    chain.cpu.run(CODE + 0x20);
    if (chain.cpu.reg[EAX] != 1 || chain.cpu.reg[EBX] != 2 || chain.cpu.eip != CODE + 0x20)
        throw std::runtime_error("translated block chain did not run to its stop address");
    if (recent_pcs(chain.cpu) != std::vector<uint32_t>{CODE, CODE + 0x10})
        throw std::runtime_error("translated block chain did not record each block's guest PC in order");

    jump.cpu.dbt_enabled = true; jump.cpu.trace_fault_context = true; jump.cpu.clear_dbt_cache();
    jump.load({0xB8, 0, 0, 0, 0, 0xFF, 0xE0});  // mov eax, 0; jmp eax
    jump.cpu.recent_count = jump.cpu.recent_next = 0;
    FaultKind kind = FaultKind::Breakpoint; std::string context;
    try { jump.cpu.run(CODE + 0x40); }
    catch (const Fault& f) { kind = f.kind; context = jump.cpu.fault_context(); }
    if (kind != FaultKind::ExecuteViolation)
        throw std::runtime_error("a translated jump to 0 did not raise an execute violation");
    if (context.compare(0, 22, "recent x86: 0x00010000") != 0)
        throw std::runtime_error("the fault context does not start with the translated block's guest PC: '" + context + "'");
    std::printf("X86-DBT PASS: translated blocks record their guest PCs in order and show in the fault context of a jump to 0\n");
}

// A REP MOVSB past the string limit falls back to step() at the block's own start PC. That PC is recorded once.
static void recent_eip_skips_fallback_start_duplicate() {
    static RuntimeMachine m;
    m.cpu.dbt_enabled = true; m.cpu.trace_fault_context = true; m.cpu.clear_dbt_cache(); m.cpu.dbt_fallbacks.clear();
    m.load({0xF3, 0xA4, 0xF4});  // rep movsb; hlt
    m.cpu.reg[ECX] = 100; m.cpu.reg[ESI] = DATA; m.cpu.reg[EDI] = DATA + 0x800;
    m.cpu.recent_count = m.cpu.recent_next = 0; m.cpu.translated_blocks = m.cpu.interpreted_blocks = 0;
    m.cpu.run(CODE + 2);
    if (m.cpu.reg[ECX] != 0 || m.cpu.reg[EDI] != DATA + 0x800 + 100 || m.cpu.interpreted_blocks != 1)
        throw std::runtime_error("the REP MOVSB past the string limit did not fall back to the interpreter");
    if (recent_pcs(m.cpu) != std::vector<uint32_t>{CODE})
        throw std::runtime_error("a block that fell back at its start PC recorded that PC more than once");
    std::printf("X86-DBT PASS: a block that falls back to step() at its start PC records that PC once\n");
}

// A low-address execute fault appends the bytes at the last two distinct non-thunk PCs, newest first.
static void low_fault_dumps_recent_code_bytes() {
    static RuntimeMachine m;
    m.cpu.dbt_enabled = true; m.cpu.trace_fault_context = true; m.cpu.clear_dbt_cache();
    std::vector<uint8_t> code(0x30, 0xCC);
    const uint8_t first[] = {0xB8, 0, 0, 0, 0, 0xE9, 6, 0, 0, 0};  // mov eax, 0; jmp CODE+0x10
    const uint8_t second[] = {0xFF, 0xE0};                          // jmp eax, to address 0
    std::copy(first, first + sizeof first, code.begin());
    std::copy(second, second + sizeof second, code.begin() + 0x10);
    m.load(code); m.cpu.recent_count = m.cpu.recent_next = 0;
    m.cpu.reg[ESP] = DATA + 0x800;  // mapped and zero, so the stack dump has dwords
    FaultKind kind = FaultKind::Breakpoint; std::string text;
    try { m.cpu.run(CODE + 0x40); }
    catch (const Fault& f) { kind = f.kind; text = m.cpu.fault_text(f); }
    std::string newest = "; code@0x00010010: ff e0", oldest = "; code@0x00010000: b8 00 00 00 00 e9 06 00 00 00";
    for (int i = 0; i < 14; ++i) newest += " cc";
    for (int i = 0; i < 6; ++i) oldest += " cc";
    const size_t at_newest = text.find(newest), at_oldest = text.find(oldest);
    if (kind != FaultKind::ExecuteViolation || at_newest == std::string::npos || at_oldest == std::string::npos || at_newest > at_oldest)
        throw std::runtime_error("a low-address execute fault did not dump the newest-first code bytes: '" + text + "'");
    // Sixteen bytes before the newest PC are dumped, then the walk stops at the unmapped page below CODE.
    if (text.find("; pre@0x00010000: b8 00 00 00 00 e9 06 00 00 00 cc cc cc cc cc cc") == std::string::npos)
        throw std::runtime_error("a low-address execute fault did not dump the bytes before the newest PC: '" + text + "'");
    if (text.find("; stack: 0x00000000") == std::string::npos)
        throw std::runtime_error("a low-address execute fault did not dump the stack dwords: '" + text + "'");
    std::printf("X86-DBT PASS: a low-address execute fault dumps the bytes of the last two translated PCs, newest first\n");
}

// Thunk PCs are skipped, a PC already shown is not repeated, and a read stops at the first unmapped byte.
static void low_fault_code_dump_skips_thunks_and_stops_at_unmapped() {
    static RuntimeMachine m;
    m.load(std::vector<uint8_t>(0x30, 0xCC));
    Cpu& cpu = m.cpu;
    cpu.trace_fault_context = true;
    const uint32_t thunk = cpu.thunks.base;
    const uint32_t edge = CODE + PAGE - 4;  // last four readable bytes of the CODE page
    cpu.recent_eip[0] = edge; cpu.recent_eip[1] = CODE + 0x10; cpu.recent_eip[2] = thunk; cpu.recent_eip[3] = CODE + 0x10;
    cpu.recent_next = 4; cpu.recent_count = 4;
    const std::string text = cpu.fault_text(Fault(FaultKind::ExecuteViolation, 0, 0, "execute violation"));
    std::string dumps = "; code@0x00010010: ";
    for (int i = 0; i < 16; ++i) dumps += i ? " cc" : "cc";
    dumps += "; code@0x00010ffc: 00 00 00 00";
    if (text.find(dumps) == std::string::npos)
        throw std::runtime_error("the low-address code dump skipped a thunk, repeated a PC or read past the mapping: '" + text + "'");
    if (cpu.fault_text(Fault(FaultKind::AccessViolation, 0, 0, "access violation")).find("; code@") != std::string::npos)
        throw std::runtime_error("a non-execute fault carried a code dump");
    std::printf("X86-DBT PASS: the low-address code dump skips thunk PCs, shows each PC once and stops at unmapped memory\n");
}

// The DBT entry validates a cached block by fetching its bytes. A fault there reports the block's own PC,
// not the stale PC an earlier thunk call left in mem.fault_eip.
static void dbt_fault_eip_is_block_pc() {
    static RuntimeMachine m;
    m.cpu.dbt_enabled = true; m.cpu.clear_dbt_cache(); m.cpu.dbt_fallbacks.clear();
    m.load({0xB8, 1, 0, 0, 0, 0xE9, 0, 0, 0, 0});  // mov eax, 1; jmp CODE+10
    m.cpu.run(CODE + 10);
    if (m.cpu.reg[EAX] != 1 || m.cpu.eip != CODE + 10) throw std::runtime_error("the cached DBT block did not run");
    m.cpu.eip = CODE;
    m.memory.prot[CODE >> 12] = PROT_R | PROT_W;  // revoke execute without moving the page generation, so the block still validates
    m.cpu.mem.fault_eip = m.cpu.thunks.base;      // stale PC left by an earlier thunk call
    FaultKind kind = FaultKind::Breakpoint; uint32_t fault_eip = 0xffffffffu;
    try { m.cpu.run(CODE + 10); }
    catch (const Fault& f) { kind = f.kind; fault_eip = f.eip; }
    if (kind != FaultKind::ExecuteViolation || fault_eip != CODE || m.cpu.mem.fault_eip != CODE)
        throw std::runtime_error("a fault while validating a cached DBT block did not report the block's PC");
    std::printf("X86-DBT PASS: a DBT block fault reports the block's PC, not a stale thunk address\n");
}

int main(int argc, char** argv) {
    try {
        if (argc == 2 && std::strcmp(argv[1], "--bench") == 0) return benchmark();
        if (argc != 1) { std::fprintf(stderr, "usage: x86-dbt [--bench]\n"); return 2; }
        auto program = compare_program();
        Executable executable(translate(program, CODE, DATA));
        int rc = differential_test(executable);
        if (rc) return rc;
        direct_jump_differential();
        randomized_sse_differential();
        extended_sse_differential();
        x87_differential();
        partial_block_differential();
        scalar_load_preserves_live_scratch();
        chained_state_differential();
        chained_fault_preserves_xmm();
        mid_block_fault_recovers_xmm();
        aligned_sse_memory_alignment();
        randomized_runtime_differential();
        randomized_hot_opcode_differential();
        long_form_block_is_translated();
        standalone_jcc_and_high_byte_fallback();
        readonly_store_faults_like_interpreter();
        byte_register_unary_differential();
        faulted_sse_convert_restores_host_mxcsr();
        fault_reports_write_access();
        unsupported_entry_retires_on_code_overwrite();
        unsupported_entry_tracks_straddled_page();
        unsupported_loop_keeps_cache_hit();
        transient_store_refusal_is_retried();
        randomized_incdec_differential();
        randomized_jcc_differential();
        randomized_byte_alu_differential();
        byte_alu_readonly_differential();
        byte_alu_high_address_differential();
        jcc_rel32_ends_block();
        randomized_hot_byte_and_imul_differential();
        hot_byte_high_address_differential();
        logic_store_exit_clears_af();
        hot_byte_fallback_contract();
        moffs_fault_differential();
        randomized_byte_xor_sbb_xchg_differential();
        byte_xchg_readonly_differential();
        randomized_div32_differential();
        div32_fault_differential();
        randomized_xorps_differential();
        unmapped_read_fault_differential();
        randomized_hot_families_differential();
        new_family_fault_differential();
        new_family_store_exit_differential();
        new_family_fallback_contract();
        randomized_word_differential();
        randomized_fs_and_push_differential();
        word_and_fs_fault_differential();
        word_and_fs_dispatch_differential();
        word_and_fs_fallback_contract();
        randomized_sweep9_differential();
        indirect_branch_dispatch_contract();
        sweep9_fault_differential();
        sweep9_dispatch_differential();
        sweep9_fallback_contract();
        high_byte_pair_differential();
        high_byte_immediate_differential();
        sweep10_memory_differential();
        shld_shrd_differential();
        movq_load_differential();
        randomized_sweep10_blocks();
        high_byte_moves_keep_flags_and_upper_bits();
        sweep10_fault_differential();
        shld_zero_count_touches_nothing();
        sweep10_dispatch_differential();
        sweep10_fallback_contract();
        d1_memory_store_advances_its_own_generation();
        f6_f7_test_groups_differential();
        byte_alu_rm_r8_differential();
        byte_alu_fixed_address_rmw();
        eax_test_and_al_moffs_differential();
        word_immediate_differential();
        prefetch_and_movdqu_differential();
        bt_and_shld_imm_differential();
        loop_differential();
        rotate_by_cl_every_count();
        shift_by_immediate_differential();
        sweep11_dispatch_differential();
        sweep11_fault_differential();
        sweep11_fallback_contract();
        sweep12_dispatch_differential();
        sweep12_fault_differential();
        randomized_idiv32_differential();
        idiv32_fault_differential();
        shift_by_cl_every_count();
        bt_and_bsf_edge_differential();
        repz_ret_and_xchg_stack_differential();
        nop_chain_differential();
        sweep12_fallback_contract();
        sweep13_dispatch_differential();
        sweep13_fault_differential();
        lock_cmpxchg_readonly_hit_and_miss();
        word_movzx_movsx_every_register();
        xlatb_wraps_like_the_interpreter();
        sweep13_alignment_contract();
        d9_register_forms_differential();
        d9_known_answers();
        sweep13_xmm_mask_contract();
        sweep13_fallback_contract();
        wave14_sse_dispatch_differential();
        wave14_sse_fault_differential();
        wave14_sse_alignment_contract();
        wave14_xmm_mask_contract();
        wave14_shift_differential();
        wave14_shift_store_generation();
        wave14_bit_scan_differential();
        wave14_incdec16_differential();
        wave14_incdec16_fault_differential();
        wave14_branch_forms_differential();
        wave14_repne_ret_differential();
        wave14_string_differential();
        wave14_string_fault_differential();
        wave14_string_store_into_code();
        wave14_pushfd_differential();
        wave14_decode_contract();
        lods_differential();
        lods_fault_differential();
        flag_forms_differential();
        xchg_dword_differential();
        rol_by_cl_dword_differential();
        bts_differential();
        rmw_fault_differential();
        rmw_store_generation();
        andps_subps_movmskps_differential();
        andps_subps_fault_and_alignment();
        fiarith_m32_differential();
        fiarith_m32_fault_differential();
        ldmxcsr_stmxcsr_differential();
        new_forms_decode_contract();
        ldmxcsr_reaches_the_interpreter_and_the_next_block();
        ldmxcsr_host_fault_keeps_state();
        stmxcsr_store_into_code();
        ldmxcsr_makes_conversions_use_the_guest_mxcsr();
        hot_sse2_vector_differential();
        hot_sse2_mxcsr_and_string_decode_contract();
        rep_cmps_scas_differential();
        rep_cmps_scas_fault_differential();
        rep_word_string_differential();
        rep_word_string_fault_differential();
        rep_string_wraps_at_the_ends_of_the_address_space();
        recent_eip_tracks_translated_blocks();
        recent_eip_skips_fallback_start_duplicate();
        low_fault_dumps_recent_code_bytes();
        low_fault_code_dump_skips_thunks_and_stops_at_unmapped();
        dbt_fault_eip_is_block_pc();
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "X86-DBT FAIL: %s\n", e.what()); return 1;
    }
}
