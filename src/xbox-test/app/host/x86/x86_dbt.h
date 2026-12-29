// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <vector>
#if !defined(_WIN32)
#include <csignal>
#include <csetjmp>
#include <mutex>
#include <ucontext.h>
#endif
#include "x86_fpu.h"

#if defined(_WIN32)
#include <windows.h>
#else
#include <sys/mman.h>
#endif

namespace x86::dbt {
constexpr uint32_t runtime_page = 4096;
constexpr uint8_t runtime_prot_r = 1, runtime_prot_w = 2, runtime_prot_x = 4, runtime_prot_cow = 8;
struct Emitter {
    std::vector<uint8_t> bytes;
    void b(uint8_t v) { bytes.push_back(v); }
    void d(uint32_t v) { for (unsigned i = 0; i != 4; ++i) b(uint8_t(v >> (i * 8))); }
    void q(uint64_t v) { for (unsigned i = 0; i != 8; ++i) b(uint8_t(v >> (i * 8))); }
    void patch32(size_t at, int32_t v) {
        uint32_t bits; std::memcpy(&bits, &v, sizeof bits);
        for (unsigned i = 0; i != 4; ++i) bytes.at(at + i) = uint8_t(bits >> (i * 8));
    }
    void rex(uint8_t r = 0, uint8_t x = 0, uint8_t base = 0, bool w = false) {
        uint8_t value = uint8_t(0x40 | (w ? 8 : 0) | ((r >> 3) << 2) | ((x >> 3) << 1) | (base >> 3));
        if (value != 0x40) b(value);
    }
    void modrm(uint8_t mod, uint8_t reg, uint8_t rm) { b(uint8_t((mod << 6) | ((reg & 7) << 3) | (rm & 7))); }
};

struct Executable {
#if defined(_WIN32)
    void* address = nullptr;
    PRUNTIME_FUNCTION unwind_table = nullptr;
#else
    void* address = MAP_FAILED;
#endif
    size_t size = 4096;
    // Largest translated block one page holds (Windows keeps room for the unwind data).
    static constexpr size_t max_code_size() {
#if defined(_WIN32)
        return 4096u - 64u;
#else
        return 4096u;
#endif
    }
    explicit Executable(const std::vector<uint8_t>& code) {
        if (code.size() > max_code_size()) throw std::runtime_error("translated block exceeds one page");
#if defined(_WIN32)
        using AllocFromApp = LPVOID(WINAPI*)(LPVOID, SIZE_T, DWORD, DWORD);
        using ProtectFromApp = BOOL(WINAPI*)(LPVOID, SIZE_T, DWORD, PDWORD);
        auto find_api = [](const char* name) -> FARPROC {
            for (const wchar_t* mod : {L"kernel32.dll", L"kernelbase.dll"}) {
                HMODULE h = GetModuleHandleW(mod);
                if (h) if (FARPROC p = GetProcAddress(h, name)) return p;
            }
            return nullptr;
        };
        auto alloc = reinterpret_cast<AllocFromApp>(find_api("VirtualAllocFromApp"));
        auto protect = reinterpret_cast<ProtectFromApp>(find_api("VirtualProtectFromApp"));
        if (!alloc || !protect) {
            alloc = reinterpret_cast<AllocFromApp>(find_api("VirtualAlloc"));
            protect = reinterpret_cast<ProtectFromApp>(find_api("VirtualProtect"));
        }
        if (!alloc || !protect) throw std::runtime_error("DBT executable-memory APIs unavailable");
        address = alloc(nullptr, size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        if (!address) throw std::runtime_error("DBT RW allocation failed");
        std::memcpy(address, code.data(), code.size());
        // Reserve the trailing 64 bytes for Win64 SEH metadata matching the fixed 14-byte prologue.
        auto* bytes = static_cast<uint8_t*>(address);
        const uint32_t unwind_rva = uint32_t(size - 48);
        const uint8_t unwind_info[20] = {
            0x01, 14, 7, 0x00,          // Version=1, Flags=0, SizeOfProlog=14, CountOfCodes=7, FrameReg=0
            14, 0x62,                   // sub rsp, 56 (UWOP_ALLOC_SMALL, (56-8)/8 = 6)
            10, 0xF0,                   // push r15
            8,  0xE0,                   // push r14
            6,  0xD0,                   // push r13
            4,  0xC0,                   // push r12
            2,  0x70,                   // push rdi
            1,  0x60,                   // push rsi
            0,  0x00                    // padding for even slot count
        };
        std::memcpy(bytes + unwind_rva, unwind_info, sizeof unwind_info);
        auto* rf = reinterpret_cast<PRUNTIME_FUNCTION>(bytes + (size - 64));
        rf->BeginAddress = 0;
        rf->EndAddress = uint32_t(code.size());
        rf->UnwindData = unwind_rva;
        DWORD old_protection = 0;
        if (!protect(address, size, PAGE_EXECUTE_READ, &old_protection)) {
            VirtualFree(address, 0, MEM_RELEASE); address = nullptr;
            throw std::runtime_error("DBT RX protection failed");
        }
        FlushInstructionCache(GetCurrentProcess(), address, code.size());
        if (RtlAddFunctionTable(rf, 1, reinterpret_cast<DWORD64>(address))) unwind_table = rf;
#else
        address = mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (address == MAP_FAILED) throw std::runtime_error("mmap RW failed");
        std::memcpy(address, code.data(), code.size());
        if (mprotect(address, size, PROT_READ | PROT_EXEC) != 0) {
            munmap(address, size); address = MAP_FAILED;
            throw std::runtime_error("mprotect RX failed");
        }
        __builtin___clear_cache(static_cast<char*>(address), static_cast<char*>(address) + code.size());
#endif
    }
    ~Executable() {
#if defined(_WIN32)
        if (unwind_table) { RtlDeleteFunctionTable(unwind_table); unwind_table = nullptr; }
        if (address) VirtualFree(address, 0, MEM_RELEASE);
#else
        if (address != MAP_FAILED) munmap(address, size);
#endif
    }
    Executable(const Executable&) = delete;
    Executable& operator=(const Executable&) = delete;
    template<class State> uint32_t operator()(State& state) const {
        return reinterpret_cast<uint32_t (*)(State*)>(address)(&state);
    }
};
// Runtime blocks share this fixed ABI with the generated-code dispatcher.
struct RuntimeState {
    uint32_t reg[8] = {};
    uint32_t eip = 0;
    uint32_t eflags = 2;
    uint8_t* memory = nullptr;
    uint32_t xmm[8][4] = {};
    Fpu fpu;
    uint32_t fallback_eip = 0xffffffffu;
    uint32_t exit_eip = 0xffffffffu;
    uint32_t fs_base = 0; // added to FS:-prefixed effective addresses; the field after it was added later so the offsets above stay fixed
    uint32_t mxcsr = 0x1f80; // the guest MXCSR as LDMXCSR and STMXCSR move it: every bit kept, as Cpu::mxcsr keeps it
};
static_assert(offsetof(RuntimeState, eip) == 32, "DBT state layout");
static_assert(offsetof(RuntimeState, eflags) == 36, "DBT state layout");
static_assert(offsetof(RuntimeState, memory) == 40, "DBT state layout");
static_assert(offsetof(RuntimeState, xmm) == 48, "DBT state layout");

inline uint16_t runtime_x87_u16(const uint8_t* p) {
    return uint16_t(p[0]) | uint16_t(p[1]) << 8;
}
inline uint32_t runtime_x87_u32(const uint8_t* p) {
    return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24;
}
inline uint64_t runtime_x87_u64(const uint8_t* p) {
    uint64_t v = 0; for (unsigned i = 0; i != 8; ++i) v |= uint64_t(p[i]) << (i * 8); return v;
}
inline uint8_t runtime_x87_byte(uint64_t encoded, unsigned i) { return uint8_t(encoded >> (i * 8)); }

constexpr uint32_t runtime_CF = 1u, runtime_PF = 4u, runtime_ZF = 0x40u;
constexpr uint32_t runtime_SF = 0x80u, runtime_OF = 0x800u;
// x87 operations stay in the interpreter's architectural representation. The
// generated block calls this leaf for each x87 instruction, so TOP, physical
// tags, control/status words and the console's double-precision model all match
// the Cpu interpreter rather than leaking the host x87 register stack.
inline void runtime_x87(RuntimeState* state, uint64_t encoded, uint32_t length) {
    uint8_t bytes[8] = {};
    for (unsigned i = 0; i < length && i != sizeof bytes; ++i) bytes[i] = runtime_x87_byte(encoded, i);
    const uint8_t op = bytes[0], modrm = bytes[1];
    const unsigned mod = modrm >> 6, regno = (modrm >> 3) & 7, rm = modrm & 7;
    size_t p = 2;
    uint32_t ea = 0;
    if (mod != 3) {
        if (rm == 4) {
            const uint8_t sib = bytes[p++];
            const unsigned scale = sib >> 6, index = (sib >> 3) & 7, base = sib & 7;
            if (index != 4) ea += state->reg[index] << scale;
            if (base == 5 && mod == 0) ea += runtime_x87_u32(bytes + p), p += 4;
            else ea += state->reg[base];
        } else if (rm == 5 && mod == 0) ea = runtime_x87_u32(bytes + p), p += 4;
        else ea = state->reg[rm];
        if (mod == 1) ea += uint32_t(int32_t(int8_t(bytes[p++])));
        else if (mod == 2) ea += runtime_x87_u32(bytes + p);
    }
    Fpu& fpu = state->fpu;
    auto st = [&](int i) { return fpu.get(i); };
    auto setst = [&](int i, Wide v) { fpu.set(i, v); };
    auto mem = state->memory + ea;
    auto m16 = [&]() { return runtime_x87_u16(mem); };
    auto m32 = [&]() { uint32_t bits = runtime_x87_u32(mem); float v; std::memcpy(&v, &bits, 4); return Wide(v); };
    auto m64 = [&]() { uint64_t bits = runtime_x87_u64(mem); double v; std::memcpy(&v, &bits, 8); return Wide(v); };
    auto st32 = [&](Wide v) { float f = float(v); uint32_t bits; std::memcpy(&bits, &f, 4); for (unsigned i = 0; i != 4; ++i) mem[i] = uint8_t(bits >> (i * 8)); };
    auto st64 = [&](Wide v) { double d = double(v); uint64_t bits; std::memcpy(&bits, &d, 8); for (unsigned i = 0; i != 8; ++i) mem[i] = uint8_t(bits >> (i * 8)); };
    auto to_int = [&](Wide v) { return int64_t(fpu.round_int(v)); };
    auto compare = [&](Wide a, Wide b) { fpu.compare(a, b); };
    auto x87_flags = [&]() {
        state->eflags = (state->eflags & ~uint32_t(runtime_CF | runtime_PF | runtime_ZF)) | 2u;
        if (fpu.sw & 0x4000) state->eflags |= runtime_ZF;
        if (fpu.sw & 0x0100) state->eflags |= runtime_CF;
        if (fpu.sw & 0x0400) state->eflags |= runtime_PF;
    };
    if (mod != 3) {
        switch (op) {
        case 0xD8: { Wide v = m32(); switch (regno) {
            case 0: setst(0, st(0) + v); return; case 1: setst(0, st(0) * v); return;
            case 2: compare(st(0), v); return; case 3: compare(st(0), v); fpu.pop(); return;
            case 4: setst(0, st(0) - v); return; case 5: setst(0, v - st(0)); return;
            case 6: setst(0, st(0) / v); return; default: setst(0, v / st(0)); return; } }
        case 0xDC: { Wide v = m64(); switch (regno) {
            case 0: setst(0, st(0) + v); return; case 1: setst(0, st(0) * v); return;
            case 2: compare(st(0), v); return; case 3: compare(st(0), v); fpu.pop(); return;
            case 4: setst(0, st(0) - v); return; case 5: setst(0, v - st(0)); return;
            case 6: setst(0, st(0) / v); return; default: setst(0, v / st(0)); return; } }
        case 0xDA: case 0xDE: { Wide v = op == 0xDA ? Wide(int32_t(runtime_x87_u32(mem))) : Wide(int16_t(m16())); switch (regno) {
            case 0: setst(0, st(0) + v); return; case 1: setst(0, st(0) * v); return;
            case 2: compare(st(0), v); return; case 3: compare(st(0), v); fpu.pop(); return;
            case 4: setst(0, st(0) - v); return; case 5: setst(0, v - st(0)); return;
            case 6: setst(0, st(0) / v); return; default: setst(0, v / st(0)); return; } }
        case 0xD9: switch (regno) {
            case 0: fpu.push(m32()); return; case 2: st32(st(0)); return; case 3: st32(st(0)); fpu.pop(); return;
            case 5: fpu.cw = m16(); return; case 7: for (unsigned i = 0; i != 2; ++i) mem[i] = uint8_t(fpu.cw >> (i * 8)); return;
            default: return; }
        case 0xDD: switch (regno) {
            case 0: fpu.push(m64()); return; case 2: st64(st(0)); return; case 3: st64(st(0)); fpu.pop(); return;
            case 7: for (unsigned i = 0; i != 2; ++i) mem[i] = uint8_t((fpu.status() & ~uint16_t(0x7f)) >> (i * 8)); return;
            default: return; }
        case 0xDB: switch (regno) {
            case 0: fpu.push(Wide(int32_t(runtime_x87_u32(mem)))); return;
            case 3: { int32_t v = int32_t(to_int(st(0))); for (unsigned i = 0; i != 4; ++i) mem[i] = uint8_t(uint32_t(v) >> (i * 8)); fpu.pop(); return; }
            default: return; }
        case 0xDF: switch (regno) {
            case 0: fpu.push(Wide(int16_t(m16()))); return;
            case 2: { int16_t v = int16_t(to_int(st(0))); mem[0] = uint8_t(v); mem[1] = uint8_t(uint16_t(v) >> 8); return; }
            case 3: { int16_t v = int16_t(to_int(st(0))); mem[0] = uint8_t(v); mem[1] = uint8_t(uint16_t(v) >> 8); fpu.pop(); return; }
            case 5: fpu.push(Wide(int64_t(runtime_x87_u64(mem)))); return;
            case 7: { uint64_t v = uint64_t(to_int(st(0))); for (unsigned i = 0; i != 8; ++i) mem[i] = uint8_t(v >> (i * 8)); fpu.pop(); return; }
            default: return; }
        default: return;
        }
    }
    switch (op) {
    case 0xD8: switch (regno) {
        case 0: setst(0, st(0) + st(rm)); return; case 1: setst(0, st(0) * st(rm)); return;
        case 2: compare(st(0), st(rm)); return; case 3: compare(st(0), st(rm)); fpu.pop(); return;
        case 4: setst(0, st(0) - st(rm)); return; case 5: setst(0, st(rm) - st(0)); return;
        case 6: setst(0, st(0) / st(rm)); return; default: setst(0, st(rm) / st(0)); return; }
    case 0xDC: switch (regno) {
        case 0: setst(rm, st(rm) + st(0)); return; case 1: setst(rm, st(rm) * st(0)); return;
        case 2: compare(st(rm), st(0)); return; case 3: compare(st(rm), st(0)); fpu.pop(); return;
        case 4: setst(rm, st(0) - st(rm)); return; case 5: setst(rm, st(rm) - st(0)); return;
        case 6: setst(rm, st(0) / st(rm)); return; default: setst(rm, st(rm) / st(0)); return; }
    case 0xDE: switch (regno) {
        case 0: setst(rm, st(rm) + st(0)); fpu.pop(); return; case 1: setst(rm, st(rm) * st(0)); fpu.pop(); return;
        case 3: if (rm == 1) { compare(st(0), st(1)); fpu.pop(); fpu.pop(); } return;
        case 4: setst(rm, st(0) - st(rm)); fpu.pop(); return; case 5: setst(rm, st(rm) - st(0)); fpu.pop(); return;
        case 6: setst(rm, st(0) / st(rm)); fpu.pop(); return; case 7: setst(rm, st(rm) / st(0)); fpu.pop(); return;
        default: return; }
    case 0xDB: switch (regno) {
        case 5: compare(st(0), st(rm)); x87_flags(); return; case 6: compare(st(0), st(rm)); x87_flags(); return;
        case 4: if (rm == 2) fpu.sw &= ~uint16_t(0x7f); else if (rm == 3) fpu.init(); return;
        default: return; }
    case 0xDF: switch (regno) {
        case 4: if (rm == 0) { state->reg[0] = (state->reg[0] & 0xffff0000u) | fpu.status(); } return;
        case 5: compare(st(0), st(rm)); x87_flags(); fpu.pop(); return;
        case 6: compare(st(0), st(rm)); x87_flags(); fpu.pop(); return;
        default: return; }
    case 0xDD: switch (regno) {
        case 1: fpu.swap(0, rm); return; case 2: setst(rm, st(0)); return; case 3: setst(rm, st(0)); fpu.pop(); return;
        case 4: compare(st(0), st(rm)); return; case 5: compare(st(0), st(rm)); fpu.pop(); return;
        default: return; }
    case 0xD9:
        if ((modrm & 0x38) == 0) { fpu.push(st(rm)); return; }
        if ((modrm & 0x38) == 8) { fpu.swap(0, rm); return; }
        // The rest of the D9 register forms, as x87() in x86_cpu.h evaluates them.
        switch (modrm & 0x3f) {
        case 0x10: return;
        case 0x20: setst(0, -st(0)); return; case 0x21: setst(0, std::fabs(st(0))); return;
        case 0x24: compare(st(0), 0.0L); return;
        case 0x25: {  // FXAM: C1 = sign, C0/C2/C3 = class
            Wide v = st(0);
            fpu.sw &= ~uint16_t(0x4700);
            if (std::signbit(v)) fpu.sw |= 0x0200;
            if (fpu.is_empty(0)) fpu.sw |= 0x4100;
            else if (std::isnan(v)) fpu.sw |= 0x0100;
            else if (std::isinf(v)) fpu.sw |= 0x0500;
            else if (v == 0) fpu.sw |= 0x4000;
            else if (std::fpclassify(v) == FP_SUBNORMAL) fpu.sw |= 0x4400;
            else fpu.sw |= 0x0400;
            return; }
        case 0x28: fpu.push(Wide(1)); return;
        case 0x29: fpu.push(3.32192809488736234787L); return; case 0x2a: fpu.push(1.44269504088896340736L); return;
        case 0x2b: fpu.push(3.14159265358979323846L); return; case 0x2c: fpu.push(0.30102999566398119521L); return;
        case 0x2d: fpu.push(0.69314718055994530942L); return; case 0x2e: fpu.push(Wide(0)); return;
        case 0x30: setst(0, std::exp2(st(0)) - 1.0L); return;
        case 0x31: setst(1, st(1) * std::log2(st(0))); fpu.pop(); return;
        case 0x32: setst(0, std::tan(st(0))); fpu.push(1.0L); return;
        case 0x33: setst(1, std::atan2(st(1), st(0))); fpu.pop(); return;
        case 0x34: { Wide v = st(0); int e; Wide m = std::frexp(v, &e); fpu.push(Wide(m * 2)); setst(1, Wide(e - 1)); return; }
        case 0x35: setst(0, std::remainder(st(0), st(1))); return;
        case 0x38: setst(0, std::fmod(st(0), st(1))); return;
        case 0x36: fpu.top = (fpu.top + 7) & 7; return;
        case 0x37: fpu.top = (fpu.top + 1) & 7; return;
        case 0x39: setst(1, st(1) * std::log2(st(0) + 1.0L)); fpu.pop(); return;
        case 0x3a: setst(0, std::sqrt(st(0))); return;
        case 0x3b: { Wide s = std::sin(st(0)); fpu.push(std::cos(st(0))); setst(1, s); return; }
        case 0x3c: setst(0, fpu.round_int(st(0))); return;
        case 0x3d: setst(0, std::ldexp(st(0), int(st(1)))); return;
        case 0x3e: setst(0, std::sin(st(0))); return; case 0x3f: setst(0, std::cos(st(0))); return;
        default: return;
        }
    default: return;
    }
}

struct InstructionMap {
    size_t host_offset = 0;
    uint32_t guest_eip = 0;
    bool memory_write = false;
    uint8_t memory_size = 0;
};

struct RuntimeBlock {
    std::unique_ptr<Executable> code;
    std::vector<uint8_t> guest_bytes;
    std::vector<std::pair<uint32_t, uint32_t>> page_generations;
    std::vector<std::pair<uint32_t, uint32_t>> memory_generations;
    std::vector<uint32_t> store_pages;
    std::vector<InstructionMap> instruction_map;
    uint32_t guest_length = 0;
    uint32_t guest_pc = 0;
    uint8_t exit_opcode = 0;
    bool may_fault = false;
    bool interpreter_boundary = false;
    bool uses_xmm = false;
    uint8_t xmm_mask = 0; // guest XMMn the block keeps in host XMMn
    RuntimeBlock* linked_target = nullptr;
};

#if !defined(_WIN32)
struct HostFaultContext {
    sigjmp_buf jump;
    RuntimeState* state = nullptr;
    const RuntimeBlock* block = nullptr;
    uintptr_t code_address = 0;
    uintptr_t host_pc = 0;
    uintptr_t fault_address = 0;
    uintptr_t host_registers[8] = {};
    uintptr_t host_flags = 0;
    uint32_t host_xmm[8][4] = {};
    bool host_xmm_valid = false;
};
inline thread_local HostFaultContext* active_host_fault = nullptr;
inline std::once_flag host_fault_signal_once;
inline void host_fault_signal(int signal_number, siginfo_t* info, void* raw_context) {
    auto* context = active_host_fault;
    auto* ucontext = static_cast<ucontext_t*>(raw_context);
    uintptr_t pc = uintptr_t(ucontext->uc_mcontext.gregs[REG_RIP]);
    if (context && pc >= context->code_address && pc < context->code_address + 4096) {
        context->host_pc = pc;
        context->fault_address = uintptr_t(info->si_addr);
        context->host_registers[0] = uintptr_t(ucontext->uc_mcontext.gregs[REG_RAX]);
        context->host_registers[1] = uintptr_t(ucontext->uc_mcontext.gregs[REG_RCX]);
        context->host_registers[2] = uintptr_t(ucontext->uc_mcontext.gregs[REG_RDX]);
        context->host_registers[3] = uintptr_t(ucontext->uc_mcontext.gregs[REG_RSI]);
        context->host_registers[4] = uintptr_t(ucontext->uc_mcontext.gregs[REG_RDI]);
        context->host_registers[5] = uintptr_t(ucontext->uc_mcontext.gregs[REG_R8]);
        context->host_registers[6] = uintptr_t(ucontext->uc_mcontext.gregs[REG_R9]);
        context->host_registers[7] = uintptr_t(ucontext->uc_mcontext.gregs[REG_R10]);
        context->host_flags = uintptr_t(ucontext->uc_mcontext.gregs[REG_EFL]);
        // Translated blocks keep guest XMM in host XMM0-7 and spill only on the epilogue.
        context->host_xmm_valid = ucontext->uc_mcontext.fpregs != nullptr;
        if (context->host_xmm_valid)
            for (unsigned i = 0; i != 8; ++i)
                std::memcpy(context->host_xmm[i], &ucontext->uc_mcontext.fpregs->_xmm[i], sizeof context->host_xmm[i]);
        siglongjmp(context->jump, 1);
    }
    std::signal(signal_number, SIG_DFL);
    std::raise(signal_number);
}
inline void install_host_fault_signal() {
    std::call_once(host_fault_signal_once, [] {
        struct sigaction action = {};
        action.sa_sigaction = host_fault_signal;
        sigemptyset(&action.sa_mask);
        action.sa_flags = SA_SIGINFO;
        sigaction(SIGSEGV, &action, nullptr);
    });
}
inline uint32_t recover_host_fault(HostFaultContext& context) {
    context.state->reg[0] = uint32_t(context.host_registers[0]);
    context.state->reg[1] = uint32_t(context.host_registers[1]);
    context.state->reg[2] = uint32_t(context.host_registers[2]);
    context.state->reg[3] = uint32_t(context.host_registers[3]);
    context.state->reg[4] = uint32_t(context.host_registers[4]);
    context.state->reg[5] = uint32_t(context.host_registers[5]);
    context.state->reg[6] = uint32_t(context.host_registers[6]);
    context.state->reg[7] = uint32_t(context.host_registers[7]);
    context.state->eflags = uint32_t(context.host_flags);
    if (context.host_xmm_valid)
        for (unsigned i = 0; i != 8; ++i)
            if (context.block->xmm_mask & (1u << i))
                std::memcpy(context.state->xmm[i], context.host_xmm[i], sizeof context.state->xmm[i]);
    size_t offset = context.host_pc - context.code_address;
    const InstructionMap* mapping = nullptr;
    for (const auto& candidate : context.block->instruction_map) {
        if (candidate.host_offset > offset) break;
        mapping = &candidate;
    }
    context.state->eip = mapping ? mapping->guest_eip : context.block->guest_pc;
    return context.state->eip;
}
#endif

#if defined(_WIN32)
struct HostFaultContext {
    RuntimeState* state = nullptr;
    const RuntimeBlock* block = nullptr;
    uintptr_t code_address = 0;
    uintptr_t host_pc = 0;
    uintptr_t fault_address = 0;
    uintptr_t host_registers[8] = {};
    uintptr_t host_flags = 0;
    uint32_t host_xmm[8][4] = {};
    bool host_xmm_valid = false;
};
inline int host_fault_filter(EXCEPTION_POINTERS* exception, HostFaultContext& context) {
    if (!exception || exception->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION ||
        !context.state || !context.block) return EXCEPTION_CONTINUE_SEARCH;
    uintptr_t pc = uintptr_t(exception->ContextRecord->Rip);
    if (pc < context.code_address || pc >= context.code_address + 4096 ||
        exception->ExceptionRecord->NumberParameters < 2) return EXCEPTION_CONTINUE_SEARCH;
    context.host_pc = pc;
    context.fault_address = uintptr_t(exception->ExceptionRecord->ExceptionInformation[1]);
    context.host_registers[0] = uintptr_t(exception->ContextRecord->Rax);
    context.host_registers[1] = uintptr_t(exception->ContextRecord->Rcx);
    context.host_registers[2] = uintptr_t(exception->ContextRecord->Rdx);
    context.host_registers[3] = uintptr_t(exception->ContextRecord->Rsi);
    context.host_registers[4] = uintptr_t(exception->ContextRecord->Rdi);
    context.host_registers[5] = uintptr_t(exception->ContextRecord->R8);
    context.host_registers[6] = uintptr_t(exception->ContextRecord->R9);
    context.host_registers[7] = uintptr_t(exception->ContextRecord->R10);
    context.host_flags = uintptr_t(exception->ContextRecord->EFlags);
    // Translated blocks keep guest XMM in host XMM0-7 and spill only on the epilogue.
    context.host_xmm_valid = (exception->ContextRecord->ContextFlags & CONTEXT_FLOATING_POINT) == CONTEXT_FLOATING_POINT;
    if (context.host_xmm_valid)
        for (unsigned i = 0; i != 8; ++i)
            std::memcpy(context.host_xmm[i], &exception->ContextRecord->FltSave.XmmRegisters[i], sizeof context.host_xmm[i]);
    return EXCEPTION_EXECUTE_HANDLER;
}
inline uint32_t recover_host_fault(HostFaultContext& context) {
    context.state->reg[0] = uint32_t(context.host_registers[0]);
    context.state->reg[1] = uint32_t(context.host_registers[1]);
    context.state->reg[2] = uint32_t(context.host_registers[2]);
    context.state->reg[3] = uint32_t(context.host_registers[3]);
    context.state->reg[4] = uint32_t(context.host_registers[4]);
    context.state->reg[5] = uint32_t(context.host_registers[5]);
    context.state->reg[6] = uint32_t(context.host_registers[6]);
    context.state->reg[7] = uint32_t(context.host_registers[7]);
    context.state->eflags = uint32_t(context.host_flags);
    if (context.host_xmm_valid)
        for (unsigned i = 0; i != 8; ++i)
            if (context.block->xmm_mask & (1u << i))
                std::memcpy(context.state->xmm[i], context.host_xmm[i], sizeof context.state->xmm[i]);
    size_t offset = context.host_pc - context.code_address;
    const InstructionMap* mapping = nullptr;
    for (const auto& candidate : context.block->instruction_map) {
        if (candidate.host_offset > offset) break;
        mapping = &candidate;
    }
    context.state->eip = mapping ? mapping->guest_eip : context.block->guest_pc;
    return context.state->eip;
}
#endif

inline uint8_t runtime_reg(unsigned guest) {
    static constexpr uint8_t map[8] = {0, 1, 2, 6, 7, 8, 9, 10};
    return map[guest];
}
inline bool runtime_is_shift1(unsigned group) { return group == 4 || group == 5 || group == 7; }  // SHL, SHR, SAR by one
// SHL, SHR and SAR of r/m16 by one or by CL (66 D1, 66 D3) and of r/m32 by CL (D3), and ROL of r/m32 by CL (D3 /0), register or memory: they
// take the shift branch of runtime_translate with the interpreter's flags. m is the ModRM byte.
inline bool runtime_wide_shift(uint8_t prefix, uint8_t op, uint8_t m) {
    const unsigned group = (m >> 3) & 7;
    return ((prefix == 0 || prefix == 0x66) && (op == 0xD3 || (op == 0xD1 && prefix == 0x66)) && runtime_is_shift1(group)) ||
           (prefix == 0 && op == 0xD3 && group == 0);
}
// MOVS and STOS with F3 loop in the block for up to this many elements; a longer count is left to the interpreter's bulk copy and fill.
constexpr uint32_t runtime_string_limit = 64;
inline void runtime_mov_reg_mem(Emitter& out, uint8_t dst, uint8_t base, uint8_t disp) {
    out.rex(dst, 0, base); out.b(0x8B); out.modrm(1, dst, base);
    if ((base & 7) == 4) out.b(0x24);
    out.b(disp);
}
inline void runtime_mov_reg_mem64(Emitter& out, uint8_t dst, uint8_t base, uint8_t disp) { out.rex(dst, 0, base, true); out.b(0x8B); out.modrm(1, dst, base); if ((base & 7) == 4) out.b(0x24); out.b(disp); }
inline void runtime_store_reg_mem(Emitter& out, uint8_t base, uint32_t disp, uint8_t src) {
    out.rex(src, 0, base); out.b(0x89); out.modrm(2, src, base);
    if ((base & 7) == 4) out.b(0x24);
    out.d(disp);
}
inline void runtime_load_xmm_mem(Emitter& out, uint8_t dst, uint8_t base, uint32_t disp) {
    out.b(0xF3); out.rex(0, 0, base); out.b(0x0F); out.b(0x6F); out.modrm(2, dst, base);
    if ((base & 7) == 4) out.b(0x24);
    out.d(disp);
}
inline void runtime_store_xmm_mem(Emitter& out, uint8_t base, uint32_t disp, uint8_t src) {
    out.b(0xF3); out.rex(0, 0, base); out.b(0x0F); out.b(0x7F); out.modrm(2, src, base);
    if ((base & 7) == 4) out.b(0x24);
    out.d(disp);
}
inline void runtime_sse(Emitter& out, uint8_t prefix, uint8_t op, uint8_t dst, uint8_t src, bool memory) {
    if (prefix) out.b(prefix);
    out.rex(0, 0, memory ? 11 : src);
    out.b(0x0F); out.b(op); out.modrm(memory ? 0 : 3, dst, memory ? 3 : src);
}
inline void runtime_mov_imm(Emitter& out, uint8_t dst, uint32_t value) {
    out.rex(0, 0, dst); out.b(uint8_t(0xB8 + (dst & 7))); out.d(value);
}
inline void runtime_mov_imm64(Emitter& out, uint8_t dst, uint64_t value) {
    out.rex(0, 0, dst, true); out.b(uint8_t(0xB8 + (dst & 7))); out.q(value);
}
inline void runtime_regop(Emitter& out, uint8_t op, uint8_t dst, uint8_t src) {
    out.rex(src, 0, dst); out.b(op); out.modrm(3, src, dst);
}
inline uint32_t runtime_u32(const std::vector<uint8_t>& b, size_t& p) {
    if (p + 4 > b.size()) throw std::runtime_error("truncated DBT instruction");
    uint32_t v = uint32_t(b[p]) | uint32_t(b[p + 1]) << 8 | uint32_t(b[p + 2]) << 16 | uint32_t(b[p + 3]) << 24;
    p += 4; return v;
}
inline uint8_t runtime_u8(const std::vector<uint8_t>& b, size_t& p) {
    if (p >= b.size()) throw std::runtime_error("truncated DBT instruction");
    return b[p++];
}
inline void runtime_emit_memory(Emitter& out, uint8_t op, uint8_t guest_reg, uint32_t ea) {
    uint8_t r = runtime_reg(guest_reg);
    runtime_mov_imm(out, 11, ea); // zero-extend the guest effective address
    out.rex(11, 11, 12, true); out.b(0x8D); out.modrm(0, 11, 4); out.b(0x1C); // r11 = r12 + r11, without changing flags
    out.rex(r, 0, 11); out.b(op); out.modrm(0, r, 3);
}
struct RuntimeAddress {
    uint8_t modrm = 0;
    uint8_t sib = 0;
    bool has_sib = false;
    bool absolute = false;
    uint32_t displacement = 0;
};
inline RuntimeAddress runtime_address(const std::vector<uint8_t>& b, size_t& p, uint8_t modrm) {
    RuntimeAddress a; a.modrm = modrm;
    unsigned mod = modrm >> 6, rm = modrm & 7;
    if (mod == 3) throw std::runtime_error("register operand has no address");
    if (rm == 4) {
        a.has_sib = true; a.sib = runtime_u8(b, p);
        if (mod == 0 && (a.sib & 7) == 5) a.absolute = true;
    } else if (mod == 0 && rm == 5) a.absolute = true;
    if (a.absolute) a.displacement = runtime_u32(b, p);
    else if (mod == 1) a.displacement = uint32_t(int32_t(int8_t(runtime_u8(b, p))));
    else if (mod == 2) a.displacement = runtime_u32(b, p);
    return a;
}
inline bool runtime_fixed_absolute(const RuntimeAddress& a) {
    return a.absolute && (!a.has_sib || ((a.sib >> 3) & 7) == 4);
}
inline void runtime_emit_ea(Emitter& out, const RuntimeAddress& a, bool host_address = true) {
    unsigned mod = a.modrm >> 6, rm = a.modrm & 7;
    uint8_t base = a.has_sib ? uint8_t(a.sib & 7) : uint8_t(rm);
    uint8_t index = a.has_sib ? uint8_t((a.sib >> 3) & 7) : 4;
    bool indexed_absolute = a.absolute && a.has_sib && index != 4;
    if (a.absolute && !indexed_absolute) runtime_mov_imm(out, 11, a.displacement);
    else {
        uint8_t host_base = a.absolute ? 5 : runtime_reg(base);
        uint8_t host_index = index == 4 ? 4 : runtime_reg(index);
        uint8_t scale = a.has_sib ? uint8_t(a.sib >> 6) : 0;
        out.rex(11, host_index, host_base); out.b(0x8D);
        if (a.has_sib) {
            out.modrm(uint8_t(a.absolute ? 0 : mod), 11, 4);
            out.b(uint8_t((scale << 6) | ((host_index & 7) << 3) | (host_base & 7)));
        } else out.modrm(uint8_t(mod), 11, host_base);
        if (a.absolute) out.d(a.displacement);
        else if (mod == 1) out.b(uint8_t(a.displacement));
        else if (mod == 2) out.d(a.displacement);
    }
    // 32-bit LEA above gives the guest's modulo-2^32 effective address.
    if (host_address) {
        out.rex(11, 11, 12, true); out.b(0x8D); out.modrm(0, 11, 4); out.b(0x1C);
    }
}
inline void runtime_emit_memory_ea(Emitter& out, uint8_t op, uint8_t guest_reg, const RuntimeAddress& a) {
    runtime_emit_ea(out, a);
    uint8_t r = runtime_reg(guest_reg);
    out.rex(r, 0, 11); out.b(op); out.modrm(0, r, 3);
}
inline size_t runtime_jcc(Emitter& out, uint8_t condition) { out.b(0x0f); out.b(condition); size_t at = out.bytes.size(); out.d(0); return at; }
inline size_t runtime_jmp(Emitter& out) { out.b(0xe9); size_t at = out.bytes.size(); out.d(0); return at; }
inline void runtime_mov_reg_reg(Emitter& out, uint8_t dst, uint8_t src) { out.rex(src, 0, dst, true); out.b(0x89); out.modrm(3, src, dst); }
inline void runtime_and_imm32(Emitter& out, uint8_t reg, uint32_t value) { out.rex(0, 0, reg); out.b(0x81); out.modrm(3, 4, reg); out.d(value); }
inline void runtime_cmp_imm32(Emitter& out, uint8_t reg, uint32_t value) { out.rex(0, 0, reg); out.b(0x81); out.modrm(3, 7, reg); out.d(value); }
inline void runtime_movzx_indexed(Emitter& out, uint8_t dst, uint8_t base, uint8_t index, uint8_t scale) { out.rex(dst, index, base); out.b(0x0f); out.b(0xb6); out.modrm(0, dst, 4); out.b(uint8_t((scale << 6) | ((index & 7) << 3) | (base & 7))); }
inline void runtime_test_imm8(Emitter& out, uint8_t reg, uint8_t value) { out.rex(0, 0, reg); out.b(0xf6); out.modrm(3, 0, reg); out.b(value); }
inline void runtime_or_indexed_imm8(Emitter& out, uint8_t base, uint8_t index, uint8_t value) { out.rex(0, index, base); out.b(0x80); out.modrm(0, 1, 4); out.b(uint8_t(((index & 7) << 3) | (base & 7))); out.b(value); }
inline void runtime_store_reg_mem32(Emitter& out, uint8_t base, uint32_t disp, uint8_t src) { out.rex(src, 0, base); out.b(0x89); out.modrm(2, src, base); if ((base & 7) == 4) out.b(0x24); out.d(disp); }
inline void runtime_inc_generation(Emitter& out, uint32_t* generation) {
    if (!generation) return;
    out.b(0x9c); runtime_mov_imm64(out, 14, reinterpret_cast<uintptr_t>(generation));
    out.rex(0, 13, 14); out.b(0xff); out.modrm(0, 0, 4); out.b(uint8_t((2u << 6) | ((13u & 7u) << 3) | (14u & 7u)));
    size_t nonzero = runtime_jcc(out, 0x85); out.rex(0, 13, 14); out.b(0xc7); out.modrm(0, 0, 4); out.b(uint8_t((2u << 6) | ((13u & 7u) << 3) | (14u & 7u))); out.d(1);
    out.patch32(nonzero, int32_t(out.bytes.size() - (nonzero + 4))); out.b(0x9d);
}
inline void runtime_inc_generation_raw(Emitter& out, uint32_t* generation) {
    runtime_mov_imm64(out, 14, reinterpret_cast<uintptr_t>(generation)); out.rex(0, 13, 14); out.b(0xff); out.modrm(0, 0, 4); out.b(uint8_t((2u << 6) | ((13u & 7u) << 3) | (14u & 7u)));
    size_t nonzero = runtime_jcc(out, 0x85); out.rex(0, 13, 14); out.b(0xc7); out.modrm(0, 0, 4); out.b(uint8_t((2u << 6) | ((13u & 7u) << 3) | (14u & 7u))); out.d(1);
    out.patch32(nonzero, int32_t(out.bytes.size() - (nonzero + 4)));
}
inline void runtime_emit_dynamic_store_tail(Emitter& out, const uint8_t* prot, uint32_t* generation,
                                            uint32_t guest_eip, uint8_t state_slot, std::vector<size_t>& exit_jumps) {
    if (!prot) return;
    out.b(0x9c); runtime_test_imm8(out, 14, runtime_prot_x); size_t not_code = runtime_jcc(out, 0x84);
    if (generation) runtime_inc_generation_raw(out, generation);
    out.b(0x9d); runtime_mov_imm(out, 11, guest_eip);
    runtime_mov_reg_mem64(out, 13, 4, state_slot); runtime_store_reg_mem32(out, 13, offsetof(RuntimeState, exit_eip), 11); exit_jumps.push_back(runtime_jmp(out));
    size_t continue_label = out.bytes.size(); out.b(0x9d); out.patch32(not_code, int32_t(continue_label - (not_code + 4)));
}
inline void runtime_emit_generation_touch_page(Emitter& out, const uint8_t* prot, uint32_t* generation, uint32_t page) {
    if (!generation || (prot && !(prot[page] & runtime_prot_x))) return;
    runtime_mov_imm(out, 13, page); runtime_inc_generation(out, generation);
}
inline void runtime_emit_memory_check(Emitter& out, const uint8_t* prot, uint8_t need, uint8_t size,
                                      uint32_t guest_eip, uint8_t state_slot, std::vector<size_t>& fallback_jumps) {
    if (!prot) return;
    out.b(0x9c); runtime_mov_reg_reg(out, 13, 11); runtime_regop(out, 0x29, 13, 12); runtime_mov_reg_reg(out, 14, 13);
    runtime_and_imm32(out, 14, runtime_page - 1); runtime_cmp_imm32(out, 14, runtime_page - size); size_t cross_page = runtime_jcc(out, 0x87);
    out.rex(0, 0, 13); out.b(0xc1); out.modrm(3, 5, 13); out.b(12); runtime_movzx_indexed(out, 14, 15, 13, 0);
    size_t permission_fail = 0, cow_valid = 0, cow_fail = 0;
    if (need == runtime_prot_w) {
        runtime_test_imm8(out, 14, runtime_prot_w); cow_valid = runtime_jcc(out, 0x85); runtime_test_imm8(out, 14, runtime_prot_cow); cow_fail = runtime_jcc(out, 0x84); runtime_or_indexed_imm8(out, 15, 13, runtime_prot_w);
    } else { runtime_test_imm8(out, 14, need); permission_fail = runtime_jcc(out, 0x84); }
    size_t skip_fallback = runtime_jmp(out), invalid = out.bytes.size(); out.b(0x9d); runtime_mov_imm(out, 11, guest_eip);
    runtime_mov_reg_mem64(out, 13, 4, state_slot); runtime_store_reg_mem32(out, 13, offsetof(RuntimeState, fallback_eip), 11);
    size_t to_epilogue = runtime_jmp(out); fallback_jumps.push_back(to_epilogue); size_t valid = out.bytes.size(); out.b(0x9d);
    out.patch32(cross_page, int32_t(invalid - (cross_page + 4))); if (permission_fail) out.patch32(permission_fail, int32_t(invalid - (permission_fail + 4)));
    if (cow_fail) out.patch32(cow_fail, int32_t(invalid - (cow_fail + 4)));
    out.patch32(skip_fallback, int32_t(valid - (skip_fallback + 4)));
    if (cow_valid) out.patch32(cow_valid, int32_t(valid - (cow_valid + 4)));
}
// FS: operand: R11 = r12 + ((effective address + state->fs_base) mod 2^32). Uses R13 as scratch and leaves the flags alone.
inline void runtime_emit_fs_ea(Emitter& out, const RuntimeAddress& a, uint8_t state_slot) {
    runtime_emit_ea(out, a, false);
    runtime_mov_reg_mem64(out, 13, 4, state_slot);                                                        // r13 = State*
    out.rex(13, 0, 13); out.b(0x8B); out.modrm(2, 13, 13); out.d(uint32_t(offsetof(RuntimeState, fs_base))); // r13d = fs_base
    out.rex(11, 13, 11); out.b(0x8D); out.modrm(0, 11, 4); out.b(uint8_t(((13 & 7) << 3) | (11 & 7)));    // lea r11d, [r11 + r13] wraps at 2^32
    out.rex(11, 11, 12, true); out.b(0x8D); out.modrm(0, 11, 4); out.b(0x1C);                              // r11 = r12 + r11
}
// R14 = protection byte of the page holding the host address in R11, as a memory check leaves it for the store-into-code
// tail. Needed when a later check has replaced R14. Flags are preserved.
inline void runtime_emit_page_protection(Emitter& out, const uint8_t* prot) {
    if (!prot) return;
    out.b(0x9c); runtime_mov_reg_reg(out, 13, 11); runtime_regop(out, 0x29, 13, 12);
    out.rex(0, 0, 13); out.b(0xc1); out.modrm(3, 5, 13); out.b(12); runtime_movzx_indexed(out, 14, 15, 13, 0); out.b(0x9d);
}
// Legacy aligned SSE memory forms #GP on a misaligned address (R11, host = guest mod 16);
// the interpreter accepts any address, so hand that instruction to it.
inline void runtime_emit_align16_check(Emitter& out, uint32_t guest_eip, uint8_t state_slot, std::vector<size_t>& fallback_jumps) {
    out.b(0x9c); runtime_test_imm8(out, 11, 15); size_t aligned = runtime_jcc(out, 0x84);
    out.b(0x9d); runtime_mov_imm(out, 11, guest_eip);
    runtime_mov_reg_mem64(out, 13, 4, state_slot); runtime_store_reg_mem32(out, 13, offsetof(RuntimeState, fallback_eip), 11);
    fallback_jumps.push_back(runtime_jmp(out));
    out.patch32(aligned, int32_t(out.bytes.size() - (aligned + 4))); out.b(0x9d);
}
// A block's SSE runs on the host's own MXCSR, which the guest never sets, while the interpreter runs a conversion under the guest's. A conversion whose result
// depends on some of the rounding mode (RC, bits 13 and 14), flush-to-zero (FTZ, bit 15) and denormals-are-zero (DAZ, bit 6) takes those bits as `controls`:
// it is handed to the interpreter when any of them is set in the state's MXCSR, so it runs under that MXCSR, and the block carries on natively otherwise.
// R13 is scratch and every flag is kept; R11 is only overwritten on the way out.
inline void runtime_emit_mxcsr_controls_guard(Emitter& out, uint32_t guest_eip, uint8_t state_slot, std::vector<size_t>& fallback_jumps, uint32_t controls) {
    runtime_mov_reg_mem64(out, 13, 4, state_slot);                                                  // r13 = State*
    out.b(0x9C);                                                                                    // pushfq
    out.rex(0, 0, 13); out.b(0xF7); out.modrm(2, 0, 13); out.d(uint32_t(offsetof(RuntimeState, mxcsr))); out.d(controls);  // test dword [r13 + mxcsr], controls
    const size_t default_controls = runtime_jcc(out, 0x84);                                         // jz
    out.b(0x9D); runtime_mov_imm(out, 11, guest_eip);
    runtime_store_reg_mem32(out, 13, uint32_t(offsetof(RuntimeState, fallback_eip)), 11);
    fallback_jumps.push_back(runtime_jmp(out));
    out.patch32(default_controls, int32_t(out.bytes.size() - (default_controls + 4)));
    out.b(0x9D);                                                                                    // popfq
}
// DIV r/m32 raises #DE for a zero divisor or a quotient above 0xFFFFFFFF. EDX >= divisor (unsigned) is exactly
// that set, so it is checked before the native div and sent to the interpreter, which raises the same fault.
// DIV leaves the guest flags alone, so they are saved around the check and restored on both paths.
// rm is the host register holding the divisor, or R11 when the operand is memory already resolved into R11.
inline void runtime_emit_div32(Emitter& out, uint8_t rm, bool memory, uint32_t guest_eip, uint8_t state_slot,
                               std::vector<size_t>& fallback_jumps) {
    out.b(0x9c);
    out.rex(2, 0, rm); out.b(0x3b); out.modrm(memory ? 0 : 3, 2, rm);  // cmp edx, divisor
    size_t fits = runtime_jcc(out, 0x82);                              // jb: edx < divisor, quotient fits
    out.b(0x9d); runtime_mov_imm(out, 11, guest_eip);
    runtime_mov_reg_mem64(out, 13, 4, state_slot); runtime_store_reg_mem32(out, 13, offsetof(RuntimeState, fallback_eip), 11);
    fallback_jumps.push_back(runtime_jmp(out));
    out.patch32(fits, int32_t(out.bytes.size() - (fits + 4)));
    out.rex(0, 0, rm); out.b(0xf7); out.modrm(memory ? 0 : 3, 6, rm);  // div r/m32
    out.b(0x9d);
}
// IDIV r/m32 raises #DE for a zero divisor and for a quotient outside [-2^31, 2^31 - 1], which no cheap test on the 32-bit halves
// separates from a fitting one. So the quotient is formed first, as a 64-bit division that cannot trap (the divisor is neither zero
// nor -1 there, and -1 is a negation), and it is kept only when it is the sign extension of its low half. EAX and EDX are saved on
// the stack and given back untouched on the way out to the interpreter, which raises the same fault. IDIV leaves the guest flags
// alone, so they are saved around everything and restored on both paths.
// rm is the host register holding the divisor, or R11 when the operand is memory already resolved into R11. R11 and R13 are scratch.
inline void runtime_emit_idiv32(Emitter& out, uint8_t rm, bool memory, uint32_t guest_eip, uint8_t state_slot,
                                std::vector<size_t>& fallback_jumps) {
    out.b(0x9c);                                                                 // pushfq
    out.rex(11, 0, rm, true); out.b(0x63); out.modrm(memory ? 0 : 3, 11, rm);    // movsxd r11, divisor: a memory operand is read here, before anything moves
    out.b(0x50); out.b(0x52);                                                    // push rax; push rdx
    out.rex(11, 0, 11, true); out.b(0x85); out.modrm(3, 11, 11);                 // test r11, r11
    const size_t zero = runtime_jcc(out, 0x84);                                  // jz: divide error
    out.b(0x48); out.b(0xC1); out.b(0xE2); out.b(32);                            // shl rdx, 32
    out.b(0x89); out.b(0xC0);                                                    // mov eax, eax
    out.b(0x48); out.b(0x09); out.b(0xD0);                                       // or rax, rdx: the signed 64-bit dividend
    out.b(0x49); out.b(0x83); out.b(0xFB); out.b(0xFF);                          // cmp r11, -1
    const size_t divide = runtime_jcc(out, 0x85);                                // jne
    out.b(0x48); out.b(0xF7); out.b(0xD8);                                       // neg rax: the quotient by -1 (INT64_MIN stays too wide to fit)
    out.b(0x31); out.b(0xD2);                                                    // xor edx, edx: the remainder
    const size_t negated = runtime_jmp(out);
    out.patch32(divide, int32_t(out.bytes.size() - (divide + 4)));
    out.b(0x48); out.b(0x99);                                                    // cqo
    out.b(0x49); out.b(0xF7); out.b(0xFB);                                       // idiv r11
    out.patch32(negated, int32_t(out.bytes.size() - (negated + 4)));
    out.b(0x4C); out.b(0x63); out.b(0xE8);                                       // movsxd r13, eax
    out.b(0x49); out.b(0x39); out.b(0xC5);                                       // cmp r13, rax: the quotient fits when it is its own low half, sign extended
    const size_t overflow = runtime_jcc(out, 0x85);                              // jne
    out.b(0x48); out.b(0x83); out.b(0xC4); out.b(16);                            // add rsp, 16: drop the saved rax and rdx
    out.b(0x89); out.b(0xC0); out.b(0x89); out.b(0xD2);                          // mov eax, eax; mov edx, edx
    out.b(0x9d);                                                                 // popfq
    const size_t done = runtime_jmp(out);
    const size_t bail = out.bytes.size();
    out.patch32(zero, int32_t(bail - (zero + 4))); out.patch32(overflow, int32_t(bail - (overflow + 4)));
    out.b(0x5A); out.b(0x58); out.b(0x9d);                                       // pop rdx; pop rax; popfq
    runtime_mov_imm(out, 11, guest_eip);
    runtime_mov_reg_mem64(out, 13, 4, state_slot); runtime_store_reg_mem32(out, 13, offsetof(RuntimeState, fallback_eip), 11);
    fallback_jumps.push_back(runtime_jmp(out));
    out.patch32(done, int32_t(out.bytes.size() - (done + 4)));
}
// A shift by CL of a byte operand takes the host's flags only for a masked count below the operand width: from there on the host's CF is
// undefined, which the interpreter defines. Such a count is sent to the interpreter before anything changes. The count is read into R14
// (a memory operand's page protection is lost with it, and runtime_emit_page_protection brings it back), and the flags are saved
// around the compare and restored on both paths.
// The same holds for a word operand and a count of 16 or more, so the width is a parameter.
inline void runtime_emit_shift_count_check(Emitter& out, uint32_t guest_eip, uint8_t state_slot, std::vector<size_t>& fallback_jumps, uint32_t width = 8) {
    out.b(0x9c);
    runtime_regop(out, 0x89, 14, 1); runtime_and_imm32(out, 14, 31); runtime_cmp_imm32(out, 14, width);   // r14d = ecx & 31; cmp r14d, width
    const size_t fits = runtime_jcc(out, 0x82);                                  // jb
    out.b(0x9d); runtime_mov_imm(out, 11, guest_eip);
    runtime_mov_reg_mem64(out, 13, 4, state_slot); runtime_store_reg_mem32(out, 13, offsetof(RuntimeState, fallback_eip), 11);
    fallback_jumps.push_back(runtime_jmp(out));
    out.patch32(fits, int32_t(out.bytes.size() - (fits + 4)));
    out.b(0x9d);
}
// MUL/IMUL r/m (the one-operand forms: F7 /4 /5 on EDX:EAX, F6 /4 /5 on AX) set only CF and OF in the interpreter, which
// leaves SF, ZF, AF and PF alone, while the host leaves those four undefined. The incoming flags are kept in R13 minus
// CF/OF and the host CF/OF are merged in after the multiply. rm is the host register holding the source, or R11 when the
// operand is memory already resolved into R11; it must not be R13. legacy encodes rm as the host's own AH, CH or DH, which
// cannot take a REX prefix. R11 and R13 are scratch, and R11 is only overwritten once the multiply has consumed it.
inline void runtime_emit_mul(Emitter& out, uint8_t op, uint8_t group, uint8_t rm, bool memory, bool legacy = false) {
    out.b(0x9C); out.b(0x41); out.b(0x5D);                                                      // pushfq; pop r13
    out.b(0x41); out.b(0x81); out.b(0xE5); out.d(~uint32_t(0x801u));                           // and r13d, ~(CF|OF)
    if (!legacy) { if (op == 0xF6 && !memory && rm == 6) out.b(0x40); out.rex(0, 0, rm); }      // guest BL is host SIL, not DH
    out.b(op); out.modrm(memory ? 0 : 3, group, rm);                                           // mul/imul r/m
    out.b(0x9C); out.b(0x41); out.b(0x5B); out.b(0x41); out.b(0x81); out.b(0xE3); out.d(0x801u); // pushfq; pop r11; and r11d, CF|OF
    out.b(0x45); out.b(0x09); out.b(0xDD);                                                      // or r13d, r11d
    out.b(0x41); out.b(0x55); out.b(0x9D);                                                      // push r13; popfq
}
// Guest byte registers: AL..BL (0..3) are the low byte of host RAX, RCX, RDX and RSI, AH..BH (4..7) bits 8..15 of the same
// four. The host AH, CH and DH are exactly guest AH, CH and DH but cannot be named in an instruction that has a REX prefix,
// and RSI has no high byte at all. An instruction whose operands are all AL, CL, DL, AH, CH, DH (and immediates) is encoded
// as is with no REX; any other one moves each high byte through R13 or R14 with the flag-free helpers below.
inline uint8_t runtime_byte_parent(unsigned field) { return runtime_reg(field & 3); }
inline bool runtime_byte_native(unsigned field) { return field != 3 && field != 7; }
// Low byte of dst (R13 or R14) = guest high byte of the host register parent. push, movzx and lea leave every flag alone.
inline void runtime_extract_high(Emitter& out, uint8_t parent, uint8_t dst) {
    out.rex(0, 0, parent); out.b(uint8_t(0x50 + (parent & 7)));                                  // push parent
    out.rex(dst, 0, 0); out.b(0x0F); out.b(0xB6); out.modrm(1, dst, 4); out.b(0x24); out.b(1);  // movzx dst32, byte [rsp+1]
    out.b(0x48); out.b(0x8D); out.b(0x64); out.b(0x24); out.b(8);                                // lea rsp, [rsp+8]
}
// Guest high byte of the host register parent = low byte of src, which needs a REX-encodable low byte (AL, CL, DL, SIL,
// R13B, R14B). The rest of parent and every flag stay as they are.
inline void runtime_insert_high(Emitter& out, uint8_t parent, uint8_t src) {
    out.rex(0, 0, parent); out.b(uint8_t(0x50 + (parent & 7)));                                  // push parent
    out.b(uint8_t(0x40 | ((src >> 3) << 2))); out.b(0x88); out.modrm(1, src, 4); out.b(0x24); out.b(1);  // mov [rsp+1], src8
    out.rex(0, 0, parent); out.b(uint8_t(0x58 + (parent & 7)));                                  // pop parent
}
// Guest high byte of the host register parent: the opcode (C6 /0 or 0F 9x) with an imm8 operand, or none, applied to
// [rsp+1] while parent sits on the stack, so BH needs no host high-byte register. Flags are read by SETcc and untouched by C6.
inline void runtime_high_in_memory(Emitter& out, uint8_t parent, const uint8_t* opcode, size_t length, bool imm, uint8_t value) {
    out.rex(0, 0, parent); out.b(uint8_t(0x50 + (parent & 7)));                                  // push parent
    for (size_t i = 0; i != length; ++i) out.b(opcode[i]);
    out.modrm(1, 0, 4); out.b(0x24); out.b(1); if (imm) out.b(value);                           // [rsp+1]
    out.rex(0, 0, parent); out.b(uint8_t(0x58 + (parent & 7)));                                  // pop parent
}
// SHLD/SHRD r/m32, r32, CL. The interpreter masks the count to five bits and changes neither the destination nor a flag for
// a zero count. Otherwise CF, SF, ZF and PF are the host's, AF is cleared, and OF is the sign change of the destination for
// every count, where the host defines it for a count of one only. rm is the host register of the destination, or R11 when it
// is memory already resolved into R11, and it is never ECX (the fix-up reads CL back). R13 is scratch.
// A nonzero count (1..31) makes it the imm8 form: the count is encoded, nothing reads CL, and ECX is fine as the destination.
inline void runtime_emit_shld32(Emitter& out, bool right, uint8_t rm, bool memory, uint8_t src, uint8_t count = 0) {
    out.rex(13, 0, rm); out.b(0x8B); out.modrm(memory ? 0 : 3, 13, rm);                         // mov r13d, dst (old value)
    out.rex(src, 0, rm); out.b(0x0F); out.b(count ? (right ? 0xAC : 0xA4) : (right ? 0xAD : 0xA5)); out.modrm(memory ? 0 : 3, src, rm);  // shrd/shld dst, src, cl or imm8
    if (count) out.b(count);
    out.b(0x9C);                                                                                // pushfq
    size_t zero_count = 0;
    if (!count) {
        out.b(0xF6); out.b(0xC1); out.b(0x1F);                                                  // test cl, 31
        zero_count = runtime_jcc(out, 0x84);                                                    // jz: the host left the flags alone
    }
    out.rex(13, 0, rm); out.b(0x33); out.modrm(memory ? 0 : 3, 13, rm);                         // xor r13d, dst (old ^ new)
    out.b(0x41); out.b(0xC1); out.b(0xED); out.b(31);                                           // shr r13d, 31
    out.b(0x41); out.b(0xC1); out.b(0xE5); out.b(11);                                           // shl r13d, 11: OF
    out.b(0x81); out.b(0x24); out.b(0x24); out.d(~uint32_t(0x810u));                            // and dword [rsp], ~(OF|AF)
    out.b(0x44); out.b(0x09); out.b(0x2C); out.b(0x24);                                         // or dword [rsp], r13d
    if (!count) out.patch32(zero_count, int32_t(out.bytes.size() - (zero_count + 4)));
    out.b(0x9D);                                                                                // popfq
}
// CALL r/m32 has stored its return address at the host address in R11 and holds the branch target in R13. A store into a
// PROT_X page advances that page's generation like the interpreter's write, so translated code there is retired. The
// block ends with the call, so no later instruction needs to be left early; R13 is saved around the page lookup.
inline void runtime_emit_call_store_generation(Emitter& out, const uint8_t* prot, uint32_t* generation) {
    if (!prot || !generation) return;
    out.b(0x41); out.b(0x55);                                  // push r13
    runtime_emit_page_protection(out, prot);                   // R13 = page, R14 = protection byte; flags kept
    out.b(0x9c); runtime_test_imm8(out, 14, runtime_prot_x); size_t not_code = runtime_jcc(out, 0x84);
    runtime_inc_generation_raw(out, generation);
    out.patch32(not_code, int32_t(out.bytes.size() - (not_code + 4)));
    out.b(0x9d); out.b(0x41); out.b(0x5D);                     // popfq; pop r13
}
// SHL/SHR/SAR r/m32, 1 with the interpreter's flags. CF and OF come from the host shift. The interpreter leaves AF
// alone and host shifts leave it undefined, so the old AF is saved in R13 and merged back after the shift.
// R13 is scratch: R14 (page protection from the last memory check) and R11 (memory address) must survive.
inline void runtime_emit_shift1(Emitter& out, uint8_t group, uint8_t rm, bool memory) {
    out.b(0x9C); out.b(0x41); out.b(0x5D); // pushfq; pop r13
    out.b(0x41); out.b(0x81); out.b(0xE5); out.d(0x10u); // and r13d, AF
    out.rex(0, 0, rm); out.b(0xD1); out.modrm(memory ? 0 : 3, group, memory ? 3 : rm);
    out.b(0x9C); out.b(0x81); out.b(0x64); out.b(0x24); out.b(0x00); out.d(~uint32_t(0x10)); // pushfq; and dword [rsp], ~AF
    out.b(0x44); out.b(0x09); out.b(0x2C); out.b(0x24); // or dword [rsp], r13d
    out.b(0x9D); // popfq
}
// OR, AND, XOR and TEST clear AF in the interpreter and leave it undefined on the host. R11 is scratch, so a memory
// operand's address (R11) is gone afterwards; R13 and R14 are not touched.
inline void runtime_emit_clear_af(Emitter& out) {
    out.b(0x9C); out.b(0x41); out.b(0x5B); out.b(0x41); out.b(0x81); out.b(0xE3); out.d(~uint32_t(0x10)); out.b(0x41); out.b(0x53); out.b(0x9D);
}
// Shifts, rotates and BT change only some flags in the interpreter, while the host leaves AF, and OF outside a count of one,
// undefined. The caller pushes the flags (pushfq) before the host instruction; this takes the bits in from_new from the
// host's result, keeps every other bit as it was, and pops the merged flags. R13 is scratch.
inline void runtime_emit_flags_merge(Emitter& out, uint32_t from_new) {
    out.b(0x9C); out.b(0x41); out.b(0x5D);                                   // pushfq; pop r13: the host's flags
    out.b(0x41); out.b(0x81); out.b(0xE5); out.d(from_new);                  // and r13d, from_new
    out.b(0x81); out.b(0x24); out.b(0x24); out.d(~from_new);                 // and dword [rsp], ~from_new
    out.b(0x44); out.b(0x09); out.b(0x2C); out.b(0x24);                      // or dword [rsp], r13d
    out.b(0x9D);                                                             // popfq
}
// The same for ROL/ROR by CL, where the count is known only at run time: CF is always the host's, and OF only when the
// masked count is one (the interpreter leaves it alone for any other count, a count of zero included). SHL/SHR/SAR by CL also
// take SF, ZF and PF from the host (always), and leave them alone for a zero count, where the host changes no flag either.
// The caller has copied ECX into R14 before the shift, which may itself change CL. R13 and R14 are scratch.
inline void runtime_emit_rotate_cl_flags(Emitter& out, uint32_t always = runtime_CF) {
    out.b(0x9C); out.b(0x41); out.b(0x5D);                                   // pushfq; pop r13: the host's flags
    runtime_and_imm32(out, 14, 31); runtime_cmp_imm32(out, 14, 1);           // r14d = the count & 31; cmp r14d, 1
    runtime_mov_imm(out, 14, always | runtime_OF);                           // mov leaves the flags alone
    const size_t one = runtime_jcc(out, 0x84);                               // je: a count of one keeps OF too
    runtime_mov_imm(out, 14, always);
    out.patch32(one, int32_t(out.bytes.size() - (one + 4)));
    runtime_regop(out, 0x21, 13, 14);                                        // and r13d, r14d
    out.b(0x41); out.b(0xF7); out.b(0xD6);                                   // not r14d
    out.b(0x44); out.b(0x21); out.b(0x34); out.b(0x24);                      // and dword [rsp], r14d
    out.b(0x44); out.b(0x09); out.b(0x2C); out.b(0x24);                      // or dword [rsp], r13d
    out.b(0x9D);                                                             // popfq
}
// IMUL flags as imul2 leaves them: the host keeps CF/OF, SF/ZF/PF come from the result (TEST), and AF is cleared.
// Uses R11 and R13 as scratch, so it runs after the multiply has consumed any memory address in R11.
// word tests the 16-bit result of IMUL r16, r/m16.
inline void runtime_emit_imul_flags(Emitter& out, uint8_t dst, bool word = false) {
    out.b(0x9C); out.b(0x41); out.b(0x5B); out.b(0x41); out.b(0x81); out.b(0xE3); out.d(0x801u); // pushfq; pop r11; and r11d, CF|OF
    if (word) out.b(0x66);
    out.rex(dst, 0, dst); out.b(0x85); out.modrm(3, dst, dst); // test dst, dst: SF, ZF, PF from the result
    out.b(0x9C); out.b(0x41); out.b(0x5D); out.b(0x41); out.b(0x81); out.b(0xE5); out.d(~uint32_t(0x10)); // pushfq; pop r13; and r13d, ~AF
    out.b(0x45); out.b(0x09); out.b(0xDD); // or r13d, r11d
    out.b(0x41); out.b(0x55); out.b(0x9D); // push r13; popfq
}
inline void runtime_emit_guest_stack_address(Emitter& out) {
    out.rex(11, runtime_reg(4), 12, true); out.b(0x8D); out.modrm(0, 11, 4); out.b(uint8_t(((runtime_reg(4) & 7) << 3) | (12 & 7)));
}
inline void runtime_emit_guest_stack_check(Emitter& out, const uint8_t* prot, bool write, int32_t delta,
                                           uint32_t guest_eip, uint8_t state_slot, std::vector<size_t>& fallback_jumps,
                                           unsigned base_guest_reg = 4) {
    if (!prot) return;
    // Compute uint32_t(guest_reg + delta) + r12 into r11 without touching flags or guest ESP.
    uint8_t base = runtime_reg(base_guest_reg);
    out.rex(11, 0, base); out.b(0x8D); out.modrm(2, 11, base); out.d(uint32_t(delta));
    out.b(0x4F); out.b(0x8D); out.b(0x1C); out.b(0x1C); // lea r11, [r12 + r11]
    runtime_emit_memory_check(out, prot, write ? runtime_prot_w : runtime_prot_r, 4, guest_eip, state_slot, fallback_jumps);
}
inline void runtime_emit_guest_stack_adjust(Emitter& out, bool push, uint32_t amount = 4) {
    uint8_t sp = runtime_reg(4); out.rex(sp, 0, sp); out.b(0x8D); out.modrm(2, sp, sp); out.d(push ? uint32_t(0u - amount) : amount);
}
inline void runtime_emit_guest_push_reg(Emitter& out, uint8_t guest_reg) {
    uint8_t r = runtime_reg(guest_reg); out.rex(13, 0, r); out.b(0x8B); out.modrm(3, 13, r);
    runtime_emit_guest_stack_adjust(out, true); runtime_emit_guest_stack_address(out);
    out.rex(13, 0, 11); out.b(0x89); out.modrm(0, 13, 3);
}
inline void runtime_emit_guest_pop_reg(Emitter& out, uint8_t guest_reg) {
    runtime_emit_guest_stack_address(out); uint8_t r = runtime_reg(guest_reg);
    if (guest_reg == 4) {
        out.rex(13, 0, 11); out.b(0x8B); out.modrm(0, 13, 3);
        runtime_emit_guest_stack_adjust(out, false);
        out.rex(r, 0, 13); out.b(0x8B); out.modrm(3, r, 13);
    } else {
        out.rex(r, 0, 11); out.b(0x8B); out.modrm(0, r, 3);
        runtime_emit_guest_stack_adjust(out, false);
    }
}
// MOVS and STOS keep the host address of [ESI] or [EDI] in R11: R11 = R12 + the guest register (host numbering). No flag moves.
inline void runtime_emit_register_address(Emitter& out, uint8_t host_reg) {
    out.rex(11, host_reg, 12, true); out.b(0x8D); out.modrm(0, 11, 4); out.b(uint8_t(((host_reg & 7) << 3) | (12 & 7)));
}
// R13D = +1 or -1 by DF, with every flag kept: the flags are pushed, DF is read from the stack copy, and they are popped again.
inline void runtime_emit_direction(Emitter& out) {
    out.b(0x9C);                                          // pushfq
    out.b(0x44); out.b(0x8B); out.b(0x2C); out.b(0x24);   // mov r13d, [rsp]
    out.b(0x41); out.b(0xC1); out.b(0xED); out.b(10);     // shr r13d, 10: DF
    out.b(0x41); out.b(0x83); out.b(0xE5); out.b(1);      // and r13d, 1
    out.b(0x41); out.b(0xF7); out.b(0xDD);                // neg r13d: 0 or -1
    out.b(0x9D);                                          // popfq
    out.b(0x46); out.b(0x8D); out.b(0x2C); out.b(0x6D); out.d(1);  // lea r13d, [r13*2 + 1]: +1 or -1
}
// host_reg (a 32-bit guest register, zero extended in the host) += size * R13D, wrapping at 2^32. LEA moves no flag; size is 1, 2 or 4.
inline void runtime_emit_advance(Emitter& out, uint8_t host_reg, unsigned size) {
    const uint8_t scale = size == 4 ? uint8_t(2) : size == 2 ? uint8_t(1) : uint8_t(0);
    out.rex(host_reg, 13, host_reg); out.b(0x8D); out.modrm(0, host_reg, 4); out.b(uint8_t((scale << 6) | ((13 & 7) << 3) | (host_reg & 7)));
}

// A multi-byte NOP behind a chain of 66 and segment-override prefixes: (66 | 2E | 36 | 3E | 26)+ 0F 1F /0 [sib] [disp]. None of
// the prefixes changes what the NOP does, and the interpreter takes any number of them in front of an opcode. Hardware limits an
// instruction to 15 bytes, so a longer chain is left to the interpreter. Returns the length of the whole instruction, or 0 when the
// bytes at start are not such a chain (a lone 0F 1F is decoded with the other 0F opcodes).
inline size_t runtime_nop_chain(const std::vector<uint8_t>& b, size_t start) {
    size_t p = start;
    while (p < b.size() && (b[p] == 0x66 || b[p] == 0x2E || b[p] == 0x36 || b[p] == 0x3E || b[p] == 0x26)) ++p;
    if (p == start || p + 2 > b.size() || b[p] != 0x0F || b[p + 1] != 0x1F) return 0;
    p += 2;
    const uint8_t m = runtime_u8(b, p);
    if (((m >> 3) & 7) != 0) throw std::runtime_error("unsupported multi-byte nop group");
    if ((m >> 6) != 3) runtime_address(b, p, m);
    if (p - start > 15) throw std::runtime_error("multi-byte nop longer than 15 bytes needs the interpreter");
    return p - start;
}
// The SSE forms translated with the 66/F2/F3 (or no) prefix that is part of their encoding: MOVLPS/MOVLPD m64, xmm (0F 13), COMISS/COMISD
// (0F 2F), CVTPD2PS and CVTSS2SD (66 and F3 0F 5A), SUBSS/SUBSD/DIVSS/DIVSD (F3/F2 0F 5C/5E), RSQRTSS (F3 0F 52), CVTDQ2PD (F3 0F E6),
// UNPCKHPD and PXOR (66 0F 15 and EF), SQRTSS/SQRTSD (F3/F2 0F 51), CVTSI2SS (F3 0F 2A) and CVTTSD2SI (F2 0F 2C). Any other prefix
// on these opcodes means something else to the hardware and stays with the interpreter.
// Also covered: UCOMISS and UCOMISD (0F 2E, 66 0F 2E), CVTSI2SD (F2 0F 2A), UNPCKLPD (66 0F 14), MOVHPD xmm, m64 (66 0F 16), XORPD (66 0F 57),
// PUNPCKLBW and PUNPCKLWD (66 0F 60 and 61), PCMPEQB and PCMPEQW (66 0F 74 and 75) and PMOVMSKB r32, xmm (66 0F D7), and PCMPGTD (66 0F 66),
// PUNPCKHBW (66 0F 68), PUNPCKLQDQ (66 0F 6C), CVTPS2DQ (66 0F 5B) and PADDB (66 0F FC).
inline bool runtime_sse12(uint8_t prefix, uint8_t op2) {
    switch (op2) {
    case 0x13: case 0x2E: case 0x2F: return prefix == 0 || prefix == 0x66;
    case 0x5A: return prefix == 0x66 || prefix == 0xF3;
    case 0x5C: case 0x5E: case 0x51: return prefix == 0xF2 || prefix == 0xF3;
    case 0x52: case 0xE6: return prefix == 0xF3;
    case 0x2A: return prefix == 0xF2 || prefix == 0xF3;
    case 0x14: case 0x15: case 0x16: case 0x57: case 0x60: case 0x61: case 0x74: case 0x75: case 0xD7: case 0xEF: return prefix == 0x66;
    case 0x5B: case 0x66: case 0x68: case 0x6C: case 0xFC: return prefix == 0x66;
    case 0x2C: return prefix == 0xF2;
    default: return false;
    }
}
// Bytes of the memory operand of a prefixed (or, for 0F 13 and 0F 2F, unprefixed) SSE opcode, as x86_cpu.h reads or writes them: SUBSS..DIVSD
// read a whole 128-bit operand there, CVTPD2PS two 64-bit halves, CVTDQ2PD and MOVLPS/MOVLPD 64 bits, COMISS and RSQRTSS 32 bits and
// COMISD 64 bits. A wider check than the hardware's only sends an operand at the end of a page to the interpreter.
inline uint8_t runtime_sse_size(uint8_t prefix, uint8_t op2) {
    return op2 == 0x13 || op2 == 0x16 || op2 == 0xe6 ? 8 : op2 == 0x2e || op2 == 0x2f ? (prefix == 0x66 ? 8 : 4) : op2 == 0x2a || op2 == 0x52 ? 4 :
           op2 == 0x5a ? (prefix == 0xf3 ? 4 : 16) : op2 == 0x5c || op2 == 0x5e ? 16 :
           op2 == 0x7e ? (prefix == 0xf3 ? 8 : 4) : op2 == 0xd6 ? 8 : (op2 == 0x7f || op2 == 0x6f) ? 16 :
           prefix == 0xf2 ? 8 : prefix == 0xf3 ? 4 : 16;
}

// ADD/OR/ADC/SBB/AND/SUB/XOR/CMP r/m, r and r, r/m (the 01 and 03 columns of the ALU block); with the 66 prefix, the 16-bit forms.
inline bool runtime_word_alu(uint8_t op) { return op <= 0x3B && ((op & 7) == 1 || (op & 7) == 3); }
// The 16-bit forms with a memory destination that read it, change it and store it back (everything but CMP).
inline bool runtime_word_alu_rmw(uint8_t op) { return runtime_word_alu(op) && (op & 7) == 1 && op != 0x39; }

// Decode one encoding from the emitter's explicit subset. Memory accesses are
// intentionally restricted to absolute dwords; the dispatcher validates both
// R and W before allowing them into native code.
inline size_t runtime_instruction(const std::vector<uint8_t>& b, size_t start,
                                  uint32_t& memory_ea, bool& memory_operand, bool& absolute_memory,
                                  bool& memory_write, uint8_t& memory_size) {
    size_t p = start; uint8_t prefix = 0; bool fs = false, lock = false;
    memory_operand = false; absolute_memory = false; memory_write = false; memory_size = 0;
    if (const size_t nop = runtime_nop_chain(b, start)) return nop;  // prefixed multi-byte NOP: nothing to emit and no memory touched
    if (p < b.size() && b[p] == 0x64) { fs = true; ++p; }
    else if (p < b.size() && b[p] == 0xf0) { lock = true; ++p; }
    else if (p < b.size() && (b[p] == 0x66 || b[p] == 0xf2 || b[p] == 0xf3)) prefix = runtime_u8(b, p);
    // 66 F3 A5 and 66 F3 AB are REP MOVSW and REP STOSW: the 66 sets the width and the F3 is the repeat. Any other stack of prefixes stays with the interpreter.
    const bool word_rep = prefix == 0x66 && p + 1 < b.size() && b[p] == 0xf3 && (b[p + 1] == 0xA5 || b[p + 1] == 0xAB);
    if (word_rep) prefix = runtime_u8(b, p);
    uint8_t op = runtime_u8(b, p);
    if (lock) {
        // LOCK on the memory forms of CMPXCHG (0F B1), XADD (0F C1) and INC/DEC m32 (FF /0, /1). The operand is read and, unless a
        // CMPXCHG misses, written, so it is never a fixed absolute: PROT_R and PROT_W are checked at run time. A register operand,
        // another opcode or a LOCK with any further prefix stays with the interpreter.
        uint8_t second = 0;
        if (op == 0x0F) { second = runtime_u8(b, p); if (second != 0xB1 && second != 0xC1) throw std::runtime_error("unsupported DBT opcode"); }
        else if (op != 0xFF) throw std::runtime_error("unsupported DBT opcode");
        uint8_t m = runtime_u8(b, p);
        if ((m >> 6) == 3) throw std::runtime_error("LOCK with a register operand needs the interpreter");
        if (op == 0xFF && ((m >> 3) & 7) > 1) throw std::runtime_error("unsupported DBT LOCK FF group");
        runtime_address(b, p, m); memory_operand = true; memory_write = true; memory_size = 4;
        return p - start;
    }
    if ((prefix == 0xf3 || prefix == 0xf2) && op == 0xC3) {
        // REPZ RET and REPNE RET are RET. The dispatcher (x86_cpu.h) gives a bare C3 the block's protection table (the stack slot is checked
        // at run time), so the instruction is reported as a read through a register, which asks for the table the same way.
        memory_operand = true; memory_size = 4; return p - start;
    }
    if ((prefix == 0xf2 || prefix == 0xf3) && ((op >= 0x70 && op <= 0x7F) || (op == 0x0F && p < b.size() && (b[p] & 0xF0) == 0x80))) {
        // An F2 or F3 in front of a conditional branch is a branch hint: the hardware and the interpreter ignore it. rel8 or 0F 8x rel32 follows.
        if (op == 0x0F) { ++p; runtime_u32(b, p); } else runtime_u8(b, p);
        return p - start;
    }
    if (!fs && (!prefix || prefix == 0x66 || prefix == 0xf3) && (op == 0xA4 || op == 0xA5 || op == 0xAA || op == 0xAB)) {  // an FS: override is not translated
        // MOVS and STOS of a byte, a word (66) or a dword, once or with F3 (REP). The source is read and the destination written through ESI and
        // EDI, which are only known at run time: never a fixed absolute, so PROT_R and PROT_W are checked per element when the block runs.
        memory_operand = true; memory_write = true; memory_size = (op & 1) ? (prefix == 0x66 || word_rep ? uint8_t(2) : uint8_t(4)) : uint8_t(1);
        return p - start;
    }
    if (!fs && (prefix == 0xf2 || prefix == 0xf3) && (op == 0xA6 || op == 0xAE)) {
        // REPE and REPNE CMPSB and SCASB: [ESI] and [EDI], or AL and [EDI], are read through registers only known at run time, so PROT_R is checked per element
        // when the block runs. Nothing is written. The single forms and the dword forms stay with the interpreter.
        memory_operand = true; memory_size = 1;
        return p - start;
    }
    if (!fs && !prefix && (op == 0xAC || op == 0xAD)) {  // LODSB and LODSD, once: [ESI] is only known at run time, so PROT_R is checked when the block runs
        memory_operand = true; memory_size = (op & 1) ? uint8_t(4) : uint8_t(1);
        return p - start;
    }
    if (prefix == 0x66 && op >= 0x40 && op <= 0x4F) return p - start;  // INC and DEC r16
    if (prefix == 0x66 && op == 0xFF) {  // INC and DEC r/m16; PUSH, CALL and JMP of a word stay with the interpreter
        uint8_t m = runtime_u8(b, p);
        if (((m >> 3) & 7) > 1) throw std::runtime_error("unsupported 66 FF group");
        // A read-modify-write: never a fixed absolute, so PROT_R and PROT_W are checked at run time.
        if ((m >> 6) != 3) { runtime_address(b, p, m); memory_operand = true; memory_write = true; memory_size = 2; }
        return p - start;
    }
    if (fs) {
        // FS: only on MOV eAX/r32 <-> m32, PUSH m32 and POP m32. The operand is fs_base + address, known only at run time,
        // so it is never a fixed absolute and is always checked by the generated code.
        if (op == 0xA1 || op == 0xA3) runtime_u32(b, p);
        else if (op == 0x89 || op == 0x8B || op == 0xFF || op == 0x8F) {
            uint8_t m = runtime_u8(b, p); unsigned group = (m >> 3) & 7;
            if ((m >> 6) == 3 || (op == 0xFF && group != 6) || (op == 0x8F && group != 0))
                throw std::runtime_error("unsupported DBT FS: override form");
            runtime_address(b, p, m);
        } else throw std::runtime_error("unsupported DBT FS: override opcode");
        memory_operand = true; memory_size = 4;
        memory_write = op != 0x8B && op != 0xA1; // PUSH m32 stores to the stack, which is why it counts as a write here
        return p - start;
    }
    if (((!prefix || (prefix == 0x66 && op == 0xC1)) && (op == 0xC0 || op == 0xC1 || op == 0xD0 || op == 0xD2)) ||
        (p < b.size() && runtime_wide_shift(prefix, op, b[p]))) {
        // Shifts and rotates of r/m8 (C0 imm8, D0 by one, D2 by CL: D2 takes ROL, ROR, SHL, SHR and SAR, the rest take every group), r/m16 (66 C1) and r/m32 (C1) with the
        // interpreter's flags (see x86_cpu.h shift()). A memory operand is read and written at run time, never a fixed absolute.
        // What the translated flags cannot reproduce stays with the interpreter: a count of the operand width or more (for D2, a
        // count in CL that is only known at run time, which the generated code sends there), and a zero count on memory (the
        // interpreter still reads and writes it back, which can fault or retire code; D2 checks and stores whatever CL holds).
        const unsigned size = !(op & 1) ? 1u : prefix == 0x66 ? 2u : 4u;
        uint8_t m = runtime_u8(b, p); unsigned group = (m >> 3) & 7;
        const bool by_cl = op == 0xD2 || op == 0xD3;  // the count is CL, known only at run time
        if (op == 0xD2 && (group == 2 || group == 3)) throw std::runtime_error("RCL/RCR by CL needs the interpreter");
        if ((m >> 6) != 3) runtime_address(b, p, m);
        const unsigned count = (op == 0xC0 || op == 0xC1) ? runtime_u8(b, p) & 31u : 1u;
        if (!by_cl && count >= 8 * size) throw std::runtime_error("shift count of the operand width needs the interpreter");
        if ((m >> 6) != 3) {
            if (!count) throw std::runtime_error("shift of memory by zero needs the interpreter");
            memory_operand = true; memory_write = true; memory_size = uint8_t(size);
        }
        return p - start;
    }
    if (prefix == 0x66 && (op == 0x89 || op == 0x8B || runtime_word_alu(op) || op == 0x85 || op == 0x83 || op == 0xC7 ||
                           op == 0x81 || op == 0xF7)) {
        // 16-bit MOV, ALU r/m16, r16 and r16, r/m16, TEST, ALU r/m16, imm8 or imm16, TEST r/m16, imm16 and MOV r/m16, imm16.
        uint8_t m = runtime_u8(b, p); unsigned group = (m >> 3) & 7;
        if (op == 0xC7 && group != 0) throw std::runtime_error("unsupported mov immediate group");
        if (op == 0xF7 && group > 1) throw std::runtime_error("unsupported 66 F7 group");
        if ((m >> 6) != 3) {
            RuntimeAddress a = runtime_address(b, p, m); memory_operand = true; memory_size = 2;
            memory_write = op == 0x89 || op == 0xC7 || ((op == 0x83 || op == 0x81) && group != 7) || runtime_word_alu_rmw(op);
            // A read-modify-write is checked for PROT_R and PROT_W at run time even at a fixed address.
            if (runtime_fixed_absolute(a) && !((op == 0x83 || op == 0x81 || runtime_word_alu_rmw(op)) && memory_write)) { memory_ea = a.displacement; absolute_memory = true; }
        }
        if (op == 0x83) runtime_u8(b, p);
        else if (op == 0xC7 || op == 0x81 || op == 0xF7) { runtime_u8(b, p); runtime_u8(b, p); }
        return p - start;
    }
    if (prefix == 0x66 && ((op <= 0x3D && (op & 7) == 5) || op == 0xA9)) { runtime_u8(b, p); runtime_u8(b, p); return p - start; }  // ALU AX, imm16 and TEST AX, imm16
    if (prefix == 0x66 && op == 0x90) return p - start;  // 2-byte NOP; PAUSE (F3 90) stays with the interpreter
    if (prefix == 0x66 && op >= 0xB8 && op <= 0xBF) { runtime_u8(b, p); runtime_u8(b, p); return p - start; }  // MOV r16, imm16
    if (prefix == 0x66 && op == 0x0F && p < b.size() && (b[p] == 0xB6 || b[p] == 0xBE || b[p] == 0xAF)) {
        // MOVZX/MOVSX r16, r/m8 and IMUL r16, r/m16: general registers only, no XMM involved. A memory source is only read.
        const uint8_t op2 = runtime_u8(b, p), m = runtime_u8(b, p);
        if ((m >> 6) != 3) {
            RuntimeAddress a = runtime_address(b, p, m); memory_operand = true;
            if (runtime_fixed_absolute(a)) { memory_ea = a.displacement; absolute_memory = true; }
            memory_size = op2 == 0xAF ? 2 : 1;
        }
        return p - start;
    }
    if (prefix) {
        if ((prefix != 0x66 && prefix != 0xf2 && prefix != 0xf3) || op != 0x0F)
            throw std::runtime_error("unsupported DBT prefix");
        uint8_t op2 = runtime_u8(b, p);
        const bool scalar = prefix == 0xf2 || prefix == 0xf3, wave12 = runtime_sse12(prefix, op2);
        const bool valid = op2 == 0x6e || op2 == 0x6f || op2 == 0x70 || op2 == 0x72 || op2 == 0x73 ||
            op2 == 0x76 || op2 == 0x7f || op2 == 0xdb || op2 == 0xeb || op2 == 0xf4 ||
            op2 == 0xfa || op2 == 0xfe || op2 == 0x62 || op2 == 0x58 || op2 == 0x59 ||
            op2 == 0x10 || op2 == 0x11 || op2 == 0x28 || op2 == 0x29 || op2 == 0xc6 ||
            (op2 == 0x7e && (prefix == 0x66 || prefix == 0xf3)) || (op2 == 0xd6 && prefix == 0x66) || wave12;
        // F3 0F 6F and 7F are MOVDQU xmm, xmm/m128 and m128, xmm and F3 0F 7E is MOVQ xmm, xmm/m64; the other scalar prefixes keep to their arithmetic and move forms.
        if (!valid || (scalar && !wave12 && op2 != 0x10 && op2 != 0x11 && op2 != 0x58 && op2 != 0x59 && !(prefix == 0xf3 && (op2 == 0x7f || op2 == 0x7e || op2 == 0x6f))))
            throw std::runtime_error("unsupported DBT SSE opcode");
        uint8_t m = runtime_u8(b, p);
        // 66 0F D6 is MOVQ m64, xmm and 66 0F 13 is MOVLPD m64, xmm: the interpreter has no register form of either, so that one stays with it.
        if ((op2 == 0xd6 || op2 == 0x13) && (m >> 6) == 3) throw std::runtime_error("unsupported DBT movq register form");
        // 66 0F D7 is PMOVMSKB r32, xmm (a register source only); 66 0F 16 is MOVHPD xmm, m64, and its register form is MOVLHPS, which the 66 prefix does not name.
        if (op2 == 0xd7 && (m >> 6) != 3) throw std::runtime_error("unsupported DBT pmovmskb memory form");
        if (op2 == 0x16 && (m >> 6) == 3) throw std::runtime_error("unsupported DBT movhpd register form");
        if ((m >> 6) != 3) {
            RuntimeAddress a = runtime_address(b, p, m); memory_operand = true;
            if (runtime_fixed_absolute(a)) { memory_ea = a.displacement; absolute_memory = true; }
            memory_write = op2 == 0x7f || op2 == 0x11 || op2 == 0x13 || op2 == 0xd6 || (op2 == 0x7e && prefix == 0x66);
            memory_size = runtime_sse_size(prefix, op2);
        }
        if ((op2 == 0x70 || op2 == 0x72 || op2 == 0x73) && (m >> 6) != 3)
            throw std::runtime_error("unsupported DBT SSE memory form");
        if (op2 == 0x70 || op2 == 0x72 || op2 == 0x73 || op2 == 0xc6) runtime_u8(b, p);
        return p - start;
    }
    if (op >= 0x40 && op <= 0x4F) return p - start;
    if (op >= 0x50 && op <= 0x5F) return p - start;
    if (op == 0x90 || op == 0x98 || op == 0x99) return p - start;  // NOP, CWDE, CDQ (the 66-prefixed CBW and CWD never get here)
    if (op == 0xFC || op == 0x9E || op == 0x9F) return p - start;  // CLD, SAHF and LAHF (a prefix in front of any of them never gets here)
    if (op == 0x9C) return p - start;  // PUSHFD (the 66-prefixed PUSHFW never gets here); the stack slot is checked at run time
    if (op == 0xD7) { memory_operand = true; memory_size = 1; return p - start; }  // XLATB reads [EBX + AL], computed at run time
    if ((op >= 0x91 && op <= 0x97) || op == 0x9B) return p - start;  // XCHG eAX, r32 (the 66-prefixed XCHG AX never gets here) and FWAIT
    if ((op <= 0x3D && (op & 7) == 5) || op == 0xA9) { runtime_u32(b, p); return p - start; } // ADD..CMP eAX, imm32 and TEST eAX, imm32
    if ((op <= 0x3C && (op & 7) == 4) || op == 0xA8) { runtime_u8(b, p); return p - start; } // ADD..CMP/TEST AL, imm8
    if (op >= 0xA0 && op <= 0xA3) { // MOV AL/eAX, moffs and MOV moffs, AL/eAX
        memory_ea = runtime_u32(b, p); memory_operand = true; absolute_memory = true; memory_size = (op & 1) ? 4 : 1;
        memory_write = op >= 0xA2; return p - start;
    }
    if (op == 0x68) { runtime_u32(b, p); return p - start; }
    if (op == 0x6A) { runtime_u8(b, p); return p - start; }
    if (op == 0xC2) { runtime_u8(b, p); runtime_u8(b, p); return p - start; }
    if (op == 0xC3 || op == 0xC9) return p - start;
    if (op >= 0xD8 && op <= 0xDF) {
        uint8_t m = runtime_u8(b, p); unsigned group = (m >> 3) & 7;
        bool valid = op == 0xD8 || op == 0xDA || op == 0xDC || op == 0xDE ||  // DA is FIADD..FIDIVR m32int here, every group; its register forms are not translated
            (op == 0xD9 && (group == 0 || group == 2 || group == 3 || group == 5 || group == 7)) ||
            (op == 0xDB && (group == 0 || group == 3)) ||
            (op == 0xDD && (group == 0 || group == 2 || group == 3 || group == 7)) ||
            (op == 0xDF && (group == 0 || group == 2 || group == 3 || group == 5 || group == 7));  // FILD m16, FIST/FISTP m16, FILD m64, FISTP m64
        if ((m >> 6) != 3) {
            if (!valid) throw std::runtime_error("unsupported DBT x87 memory form");
            RuntimeAddress a = runtime_address(b, p, m); memory_operand = true;
            if (runtime_fixed_absolute(a)) { memory_ea = a.displacement; absolute_memory = true; }
            memory_write = (op == 0xd9 && (group == 2 || group == 3 || group == 7)) ||
                (op == 0xdb && group == 3) || (op == 0xdd && (group == 2 || group == 3 || group == 7)) ||
                (op == 0xdf && (group == 2 || group == 3 || group == 7));
            memory_size = op == 0xd8 || op == 0xd9 || op == 0xda || op == 0xdb ? 4 : op == 0xdc || op == 0xdd || (op == 0xdf && (group == 5 || group == 7)) ? 8 : 2;
        } else {
            unsigned form = m & 0x3f;
            valid = op == 0xD8 || op == 0xDC || op == 0xDE ||
                (op == 0xD9 && (form <= 0x10 || form == 0x20 || form == 0x21 || form == 0x24 || form == 0x25 ||
                                (form >= 0x28 && form <= 0x2e) || form >= 0x30)) ||
                (op == 0xDB && (group == 4 || group == 5 || group == 6)) ||
                (op == 0xDD && group >= 1 && group <= 5) ||
                (op == 0xDF && (m == 0xE0 || group == 5 || group == 6));  // FNSTSW AX is DF E0; the rest of DF /4 is undefined and faults in the interpreter
            if (!valid) throw std::runtime_error("unsupported DBT x87 form");
        }
        return p - start;
    }
    if (op == 0xE8 || op == 0xE9) { runtime_u32(b, p); return p - start; }
    if (op == 0xEB || op == 0xE2 || op == 0xE3) { runtime_u8(b, p); return p - start; }  // JMP rel8, LOOP rel8, JECXZ rel8
    if (op == 0x8F) {
        uint8_t m = runtime_u8(b, p);
        if (((m >> 3) & 7) != 0) throw std::runtime_error("unsupported pop group");
        if ((m >> 6) != 3) { runtime_address(b, p, m); memory_operand = true; memory_write = true; memory_size = 4; }
        return p - start;
    }
    if (op >= 0xB8 && op <= 0xBF) { runtime_u32(b, p); return p - start; }
    if (op >= 0xB0 && op <= 0xB7) { runtime_u8(b, p); return p - start; }  // MOV r8, imm8, AH..BH included
    if (op == 0x0F) {
        uint8_t op2 = runtime_u8(b, p);
        if (op2 == 0x10 || op2 == 0x11 || op2 == 0x28 || op2 == 0x29 || op2 == 0x54 ||
            op2 == 0x57 || op2 == 0x58 || op2 == 0x59 || op2 == 0x5A || op2 == 0x5B || op2 == 0x5C || op2 == 0xc6) {
            uint8_t m = runtime_u8(b, p);
            if ((m >> 6) != 3) {
                RuntimeAddress a = runtime_address(b, p, m); memory_operand = true;
                if (runtime_fixed_absolute(a)) { memory_ea = a.displacement; absolute_memory = true; }
                memory_write = op2 == 0x11 || op2 == 0x29;
                memory_size = op2 == 0x5A ? 8 : 16;  // CVTPS2PD reads the low two floats only
            }
            if (op2 == 0xc6) runtime_u8(b, p);
            return p - start;
        }
        if (op2 == 0x50) {  // MOVMSKPS r32, xmm: a register source only, the interpreter has no memory form
            if ((runtime_u8(b, p) >> 6) != 3) throw std::runtime_error("unsupported DBT movmskps memory form");
            return p - start;
        }
        if (op2 == 0xB6 || op2 == 0xB7 || op2 == 0xBE || op2 == 0xBF) {
            uint8_t m = runtime_u8(b, p);
            if ((m >> 6) != 3) {
                RuntimeAddress a = runtime_address(b, p, m); memory_operand = true;
                if (runtime_fixed_absolute(a)) { memory_ea = a.displacement; absolute_memory = true; }
                memory_size = (op2 == 0xb6 || op2 == 0xbe) ? 1 : 2;
            }
            return p - start;
        }
        if (op2 == 0xAF) { // IMUL r32, r/m32
            uint8_t m = runtime_u8(b, p);
            if ((m >> 6) != 3) {
                RuntimeAddress a = runtime_address(b, p, m); memory_operand = true;
                if (runtime_fixed_absolute(a)) { memory_ea = a.displacement; absolute_memory = true; }
                memory_size = 4;
            }
            return p - start;
        }
        if (op2 >= 0x80 && op2 <= 0x8F) { runtime_u32(b, p); return p - start; }
        if (op2 >= 0x40 && op2 <= 0x4F) {  // CMOVcc r32, r/m32
            uint8_t m = runtime_u8(b, p);
            if ((m >> 6) != 3) {
                RuntimeAddress a = runtime_address(b, p, m); memory_operand = true;
                if (runtime_fixed_absolute(a)) { memory_ea = a.displacement; absolute_memory = true; }
                memory_size = 4;
            }
            return p - start;
        }
        if (op2 >= 0x90 && op2 <= 0x9F) {  // SETcc r/m8: /0 only
            uint8_t m = runtime_u8(b, p);
            if (((m >> 3) & 7) != 0) throw std::runtime_error("unsupported setcc form");
            if ((m >> 6) != 3) {
                RuntimeAddress a = runtime_address(b, p, m); memory_operand = true;
                if (runtime_fixed_absolute(a)) { memory_ea = a.displacement; absolute_memory = true; }
                memory_write = true; memory_size = 1;
            }
            return p - start;
        }
        if (op2 == 0x1F || op2 == 0x18) {  // multi-byte NOP /0 and PREFETCH /0../7 (all hints): the operand is parsed for its length and never accessed
            uint8_t m = runtime_u8(b, p);
            if (op2 == 0x1F && ((m >> 3) & 7) != 0) throw std::runtime_error("unsupported multi-byte nop group");
            if ((m >> 6) != 3) runtime_address(b, p, m);
            return p - start;
        }
        if (op2 == 0xA4 || op2 == 0xA5 || op2 == 0xAC || op2 == 0xAD) {  // SHLD/SHRD r/m32, r32, imm8 or CL
            uint8_t m = runtime_u8(b, p);
            // A register destination of ECX would change the count the CL flag fix-up reads back, so that form stays with the interpreter.
            if ((op2 & 1) && (m >> 6) == 3 && (m & 7) == 1) throw std::runtime_error("shld/shrd with an ECX destination needs the interpreter");
            // Read and written: never a fixed absolute, so PROT_R and PROT_W are checked at run time.
            if ((m >> 6) != 3) { runtime_address(b, p, m); memory_operand = true; memory_write = true; memory_size = 4; }
            if (!(op2 & 1)) runtime_u8(b, p);
            return p - start;
        }
        if (op2 == 0xBA) {  // BT/BTS/BTR/BTC r/m32, imm8 (/4../7; /0../3 are undefined and fault in the interpreter)
            uint8_t m = runtime_u8(b, p); unsigned group = (m >> 3) & 7;
            if (group < 4) throw std::runtime_error("0f ba /0-3 needs the interpreter");
            // BTS, BTR and BTC read and write: never a fixed absolute, so PROT_R and PROT_W are checked at run time. BT only reads.
            if ((m >> 6) != 3) { runtime_address(b, p, m); memory_operand = true; memory_write = group != 4; memory_size = 4; }
            runtime_u8(b, p);
            return p - start;
        }
        if (op2 == 0x13 || op2 == 0x2E || op2 == 0x2F) {  // MOVLPS m64, xmm, UCOMISS xmm, xmm/m32 and COMISS xmm, xmm/m32
            uint8_t m = runtime_u8(b, p);
            if (op2 == 0x13 && (m >> 6) == 3) throw std::runtime_error("unsupported DBT movlps register form");  // the interpreter has none
            if ((m >> 6) != 3) {
                RuntimeAddress a = runtime_address(b, p, m); memory_operand = true;
                if (runtime_fixed_absolute(a)) { memory_ea = a.displacement; absolute_memory = true; }
                memory_write = op2 == 0x13; memory_size = runtime_sse_size(0, op2);
            }
            return p - start;
        }
        if (op2 == 0xBC || op2 == 0xBD) {  // BSF r32, r/m32 and BSR r32, r/m32
            uint8_t m = runtime_u8(b, p);
            if ((m >> 6) != 3) {
                RuntimeAddress a = runtime_address(b, p, m); memory_operand = true;
                if (runtime_fixed_absolute(a)) { memory_ea = a.displacement; absolute_memory = true; }
                memory_size = 4;
            }
            return p - start;
        }
        if (op2 == 0xA3 || op2 == 0xAB) {  // BT and BTS r/m32, r32
            uint8_t m = runtime_u8(b, p);
            // A memory operand is displaced by the bit index, a register known only at run time: never a fixed absolute, so PROT_R (and PROT_W for BTS) is checked at run time.
            if ((m >> 6) != 3) { runtime_address(b, p, m); memory_operand = true; memory_write = op2 == 0xAB; memory_size = 4; }
            return p - start;
        }
        if (op2 >= 0xC8 && op2 <= 0xCF) return p - start;  // BSWAP r32
        if (op2 == 0xAE) {  // LDMXCSR m32 (/2) and STMXCSR m32 (/3)
            uint8_t m = runtime_u8(b, p); const unsigned group = (m >> 3) & 7;
            // x86_cpu.h reads or writes a register operand as a general register, which is not what the hardware does, so the register forms and the
            // other groups (the fences, FXSAVE and FXRSTOR) stay with the interpreter.
            if ((m >> 6) == 3 || (group != 2 && group != 3)) throw std::runtime_error("unsupported DBT 0F AE form");
            RuntimeAddress a = runtime_address(b, p, m); memory_operand = true;
            if (runtime_fixed_absolute(a)) { memory_ea = a.displacement; absolute_memory = true; }
            memory_write = group == 3; memory_size = 4;
            return p - start;
        }
        throw std::runtime_error("unsupported DBT 0F opcode");
    }
    if (op >= 0x70 && op <= 0x7F) { runtime_u8(b, p); return p - start; }
    bool modrm_op = op == 0x8B || op == 0x89 || op == 0x8D ||
        op == 0x00 || op == 0x01 || op == 0x08 || op == 0x09 || op == 0x10 || op == 0x11 ||
        op == 0x18 || op == 0x19 || op == 0x20 || op == 0x21 || op == 0x28 || op == 0x29 ||
        op == 0x30 || op == 0x31 || op == 0x38 || op == 0x39 || op == 0x03 || op == 0x0B ||
        op == 0x13 || op == 0x1B || op == 0x23 || op == 0x2B || op == 0x33 || op == 0x3B ||
        op == 0x84 || op == 0x85 || op == 0x80 || op == 0x81 || op == 0x83 || op == 0xF6 || op == 0xF7 ||
        op == 0x88 || op == 0x8A || op == 0xC7 || op == 0xC6 || op == 0x3A ||
        op == 0x32 || op == 0x1A || op == 0x86 || op == 0x87 || op == 0x2A || op == 0x0A || op == 0x02 || op == 0x12 || op == 0x22 ||
        op == 0xFE || op == 0xFF;
    if (modrm_op) {
        uint8_t m = runtime_u8(b, p); unsigned group = (m >> 3) & 7;
        if ((op == 0xC7 || op == 0xC6) && group != 0) throw std::runtime_error("unsupported mov immediate group");
        bool unary = op == 0xF6 || op == 0xF7 || op == 0xFE || op == 0xFF;
        if ((m >> 6) != 3) {
            RuntimeAddress a = runtime_address(b, p, m); memory_operand = op != 0x8d;
            // PUSH m32 is checked at run time even at a fixed address, so the stack store can see translated code.
            // ADD..XOR r/m8, r8 and XCHG r/m32, r32 read and write: never a fixed absolute either, so PROT_R and PROT_W are checked at run time.
            if (runtime_fixed_absolute(a) && !(op == 0xFF && group == 6) && !(op <= 0x30 && !(op & 7)) && op != 0x87) { memory_ea = a.displacement; absolute_memory = true; }
            memory_size = ((op <= 0x3b && !(op & 1)) || op == 0x84 || op == 0x86 || op == 0x88 || op == 0x8A || op == 0x80 || op == 0xf6 || op == 0xfe || op == 0xC6) ? 1 : 4;
            memory_write = op == 0x86 || op == 0x87 || op == 0x88 || op == 0x89 || op == 0xC7 || op == 0xC6 ||
                ((op <= 0x3b) && ((op & 7) == 1) && op != 0x39) ||
                (op <= 0x30 && !(op & 7)) ||  // ADD..XOR r/m8, r8 (CMP r/m8, r8 is 38)
                ((op == 0x80 || op == 0x81 || op == 0x83) && group != 7) ||
                ((op == 0xf6 || op == 0xf7) && (group == 2 || group == 3)) ||
                ((op == 0xfe || op == 0xff) && group < 2) ||
                (op == 0xff && group == 6);  // PUSH m32 stores to the stack
        }
        if (op == 0x81 || (op == 0xF7 && group <= 1) || (op == 0xC7 && group == 0)) runtime_u32(b, p);  // F7 /0 and /1 are both TEST r/m32, imm32
        else if (op == 0x80 || op == 0x83 || op == 0xC6 || (op == 0xF6 && group <= 1)) runtime_u8(b, p);
        if (unary && group > 3 && !(op == 0xFF && (group == 4 || group == 6)) && !(op == 0xF7 && group >= 4) &&
            !(op == 0xF6 && (group == 4 || group == 5))) throw std::runtime_error("unsupported unary DBT group");
        if (op == 0xFF && group == 3) throw std::runtime_error("far call needs the interpreter");
        if (op == 0xFE && group > 1) throw std::runtime_error("unsupported byte unary DBT group");
        return p - start;
    }
    if (op == 0x69 || op == 0x6B) {  // IMUL r32, r/m32, imm32 or imm8
        uint8_t m = runtime_u8(b, p);
        if ((m >> 6) != 3) {
            RuntimeAddress a = runtime_address(b, p, m); memory_operand = true;
            if (runtime_fixed_absolute(a)) { memory_ea = a.displacement; absolute_memory = true; }
            memory_size = 4;
        }
        if (op == 0x69) runtime_u32(b, p); else runtime_u8(b, p);
        return p - start;
    }
    if (op == 0xD1 || op == 0xD3) {  // C1 has its own decoder above
        uint8_t m = runtime_u8(b, p);
        if (op == 0xD1 && ((m >> 3) & 7) == 6) throw std::runtime_error("D1 /6 (SAL alias) needs the interpreter");  // both forms
        if ((m >> 6) != 3) {  // only SHL/SHR/SAR r/m32, 1 have a translated memory form
            if (op != 0xD1 || !runtime_is_shift1((m >> 3) & 7)) throw std::runtime_error("unsupported shift form");
            RuntimeAddress a = runtime_address(b, p, m); memory_operand = true;
            if (runtime_fixed_absolute(a)) { memory_ea = a.displacement; absolute_memory = true; }
            memory_write = true; memory_size = 4;
        }
        return p - start;
    }
    throw std::runtime_error("unsupported DBT opcode");
}

inline uint8_t runtime_xmm_mask(const std::vector<uint8_t>& guest) {
    uint8_t mask = 0;
    size_t p = 0;
    while (p < guest.size()) {
        if (const size_t nop = runtime_nop_chain(guest, p)) { p += nop; continue; }  // a NOP's ModRM names no XMM register
        size_t start = p, modrm_at = guest.size();
        bool prefixed = guest[p] == 0x66 || guest[p] == 0xf2 || guest[p] == 0xf3;
        const uint8_t prefix = prefixed ? guest[p] : uint8_t(0);
        uint8_t op2 = 0;
        if (prefixed) ++p;
        if (p < guest.size() && guest[p] == 0x0F && p + 2 < guest.size()) {
            op2 = guest[p + 1];
            // 66 0F B6, BE and AF are general-register forms: their ModRM names no XMM register. Neither does a conditional branch behind a hint prefix.
            const bool general = (prefix == 0x66 && (op2 == 0xB6 || op2 == 0xBE || op2 == 0xAF)) || (op2 >= 0x80 && op2 <= 0x8F);
            if (!general && (prefixed || op2 == 0x10 || op2 == 0x11 || op2 == 0x13 || op2 == 0x28 || op2 == 0x29 || op2 == 0x2E || op2 == 0x2F || op2 == 0x50 || op2 == 0x54 ||
                             op2 == 0x57 || op2 == 0x58 || op2 == 0x59 || op2 == 0x5A || op2 == 0x5B || op2 == 0x5C || op2 == 0xc6))
                modrm_at = p + 2;
        }
        uint32_t memory_ea = 0; bool memory_operand = false, absolute_memory = false, memory_write = false; uint8_t memory_size = 0;
        p = start + runtime_instruction(guest, start, memory_ea, memory_operand, absolute_memory, memory_write, memory_size);
        if (modrm_at < guest.size()) {
            uint8_t modrm = guest[modrm_at];
            if ((prefix == 0xf3 || prefix == 0xf2) && op2 == 0x2A) mask |= uint8_t(1u << ((modrm >> 3) & 7));  // CVTSI2SS and CVTSI2SD: the r/m operand is a GPR or memory
            else if (prefix == 0xf2 && op2 == 0x2C) { if ((modrm >> 6) == 3) mask |= uint8_t(1u << (modrm & 7)); }  // CVTTSD2SI: reg is the GPR
            else if (prefix == 0x66 && op2 == 0xD7) mask |= uint8_t(1u << (modrm & 7));  // PMOVMSKB: reg is the GPR, r/m the XMM register
            else if (!prefixed && op2 == 0x50) mask |= uint8_t(1u << (modrm & 7));  // MOVMSKPS: reg is the GPR, r/m the XMM register
            else {
                mask |= uint8_t(1u << ((modrm >> 3) & 7));
                if ((modrm >> 6) == 3) mask |= uint8_t(1u << (modrm & 7));
            }
        }
    }
    return mask;
}
inline bool runtime_uses_xmm(const std::vector<uint8_t>& guest) { return runtime_xmm_mask(guest) != 0; }

inline std::vector<uint8_t> runtime_translate(const std::vector<uint8_t>& guest, uint32_t guest_pc,
                                               std::vector<InstructionMap>* instruction_map = nullptr,
                                               const uint8_t* prot = nullptr, uint32_t* generation = nullptr) {
    Emitter out;
    const uint8_t xmm_mask = runtime_xmm_mask(guest);
#if !defined(_WIN32)
    bool uses_xmm = xmm_mask != 0;
#endif
#if defined(_WIN32)
    // Fixed 14-byte Win64 prologue saving every callee-saved GPR before using RDI/RSI.
    out.b(0x56); out.b(0x57); out.b(0x41); out.b(0x54); out.b(0x41); out.b(0x55); out.b(0x41); out.b(0x56); out.b(0x41); out.b(0x57);
    out.b(0x48); out.b(0x83); out.b(0xEC); out.b(0x38); // sub rsp, 56 (16-byte aligned RSP)
    out.b(0x48); out.b(0x89); out.b(0xCF);             // mov rdi, rcx (State*)
    out.b(0x48); out.b(0x89); out.b(0x4C); out.b(0x24); out.b(0x28); // [rsp+40] = State*
#else
    out.b(0x57); out.b(0x41); out.b(0x54); out.b(0x41); out.b(0x55); out.b(0x41); out.b(0x56);
    if (prot) out.b(0x41), out.b(0x57); // save state*, preserve R12-R15 when metadata checks are enabled
    out.b(0x48); out.b(0x83); out.b(0xEC); out.b(uses_xmm ? 56 : 8);
#endif
    if (prot) runtime_mov_imm64(out, 15, reinterpret_cast<uintptr_t>(prot));
    if (xmm_mask & 0x40) runtime_store_xmm_mem(out, 4, 0, 6);
    if (xmm_mask & 0x80) runtime_store_xmm_mem(out, 4, 16, 7);
    runtime_mov_reg_mem(out, 11, 7, 36);
    out.b(0x41); out.b(0x53); out.b(0x9D);
    out.rex(12, 0, 7, true); out.b(0x8B); out.modrm(1, 12, 7); out.b(40);
    for (unsigned i = 0; i != 8; ++i)
        if (xmm_mask & (1u << i)) runtime_load_xmm_mem(out, uint8_t(i), 7, 48 + i * 16);
    for (unsigned i : {0u, 1u, 2u, 3u, 5u, 6u, 7u, 4u}) runtime_mov_reg_mem(out, runtime_reg(i), 7, uint8_t(i * 4));
    size_t p = 0;
#if defined(_WIN32)
    const uint8_t state_slot = 40;
#else
    const uint8_t state_slot = uint8_t((uses_xmm ? 80 : 32) + (prot ? 8 : 0));
#endif
    std::vector<size_t> fallback_jumps, exit_jumps;
    bool branch_terminated = false;
    while (p < guest.size()) {
        size_t begin = p; uint8_t prefix = 0;
        const size_t map_index = instruction_map ? instruction_map->size() : 0;
        if (instruction_map) instruction_map->push_back({out.bytes.size(), guest_pc + uint32_t(begin), false, 0});
        if (const size_t nop = runtime_nop_chain(guest, p)) { p += nop; continue; }  // prefixed multi-byte NOP: nothing to emit
        const bool fs = guest[p] == 0x64, lock = guest[p] == 0xf0;
        if (fs || lock) ++p;
        else if (guest[p] == 0x66 || guest[p] == 0xf2 || guest[p] == 0xf3) prefix = runtime_u8(guest, p);
        // REP MOVSW and REP STOSW (66 F3 A5 and 66 F3 AB), as runtime_instruction reads them: the repeat is the prefix and the 66 only sets the width.
        const bool word_rep = prefix == 0x66 && p + 1 < guest.size() && guest[p] == 0xf3 && (guest[p + 1] == 0xA5 || guest[p + 1] == 0xAB);
        if (word_rep) prefix = runtime_u8(guest, p);
        uint8_t op = runtime_u8(guest, p);
        // REPZ RET and REPNE RET are RET, and an F2 or F3 in front of a conditional branch is a hint the interpreter ignores.
        if ((prefix == 0xf3 || prefix == 0xf2) && (op == 0xC3 || (op >= 0x70 && op <= 0x7F) || (op == 0x0F && p < guest.size() && (guest[p] & 0xF0) == 0x80))) prefix = 0;
        auto mark_memory = [&](bool write, uint8_t size) {
            if (instruction_map) {
                (*instruction_map)[map_index].memory_write = write;
                (*instruction_map)[map_index].memory_size = size;
            }
        };
        auto check_memory = [&](bool dynamic, bool write, uint8_t size) {
            if (dynamic) runtime_emit_memory_check(out, prot, write ? runtime_prot_w : runtime_prot_r, size,
                                                    guest_pc + uint32_t(begin), state_slot, fallback_jumps);
        };
        auto check_align16 = [&](const RuntimeAddress& a) {
            if (!runtime_fixed_absolute(a) || (a.displacement & 15))
                runtime_emit_align16_check(out, guest_pc + uint32_t(begin), state_slot, fallback_jumps);
        };
        auto touch_static = [&](const RuntimeAddress& a, uint8_t size) {
            if (!generation || !runtime_fixed_absolute(a)) return;
            uint32_t first = a.displacement >> 12;
            uint32_t last = (a.displacement + size - 1) >> 12;
            for (uint32_t page = first;; ++page) {
                runtime_emit_generation_touch_page(out, prot, generation, page);
                if (page == last) break;
            }
        };
        auto exit_dynamic_store = [&](bool dynamic, bool write) {
            if (dynamic && write) runtime_emit_dynamic_store_tail(out, prot, generation,
                                                                   guest_pc + uint32_t(p), state_slot, exit_jumps);
        };
        // R11 = host address of the operand; FS: adds fs_base to the guest address first.
        auto emit_address = [&](const RuntimeAddress& a, bool segment) {
            if (segment) runtime_emit_fs_ea(out, a, state_slot); else runtime_emit_ea(out, a);
        };
        // A byte instruction with a ModRM reg and r/m operand (88, 8A, 86, 84, 38, 3A, 32, 1A, 2A, 0A, 02). Guest AL..BL are
        // used in place, and AH..BH are staged through R13 (reg field) and R14 (r/m field, only when both are high bytes, so
        // never next to a memory operand whose check left R14 holding the page protection). A memory operand has been
        // resolved into R11 and checked. Staging moves no flag and no register until the instruction itself runs, so a fault or
        // fallback leaves the guest state untouched; the *_in flags say an operand is read, the *_out flags that it is written.
        auto emit_byte_modrm = [&](uint8_t byte_op, uint8_t m, bool memory, bool reg_in, bool reg_out, bool rm_in, bool rm_out) {
            const unsigned rf = (m >> 3) & 7, mf = m & 7;
            if (!memory && runtime_byte_native(rf) && runtime_byte_native(mf) && (rf >= 4 || mf >= 4)) {
                out.b(byte_op); out.modrm(3, uint8_t(rf), uint8_t(mf)); return;  // only AL, CL, DL, AH, CH, DH: the host encodes it as is
            }
            const uint8_t reg = rf < 4 ? runtime_reg(rf) : uint8_t(13);
            const uint8_t rm = memory ? uint8_t(11) : mf < 4 ? runtime_reg(mf) : uint8_t(rf >= 4 ? 14 : 13);
            if (rf >= 4 && reg_in) runtime_extract_high(out, runtime_byte_parent(rf), reg);
            if (!memory && mf >= 4 && rm_in) runtime_extract_high(out, runtime_byte_parent(mf), rm);
            out.b(uint8_t(0x40 | ((reg >> 3) << 2) | (rm >> 3))); out.b(byte_op); out.modrm(memory ? 0 : 3, reg, rm);  // REX always: host SIL, not DH
            if (rf >= 4 && reg_out) runtime_insert_high(out, runtime_byte_parent(rf), reg);
            if (!memory && mf >= 4 && rm_out) runtime_insert_high(out, runtime_byte_parent(mf), rm);
        };
        // PUSH m32 at a computed or FS: address. The source is read and the stack slot checked before ESP moves, so a
        // fault or fallback leaves ESP alone; the store to the stack leaves the block when it lands on translated code.
        auto emit_push_memory = [&](const RuntimeAddress& a, bool segment) {
            runtime_emit_guest_stack_check(out, prot, true, -4, guest_pc + uint32_t(begin), state_slot, fallback_jumps);
            emit_address(a, segment); check_memory(true, false, 4); mark_memory(false, 4);
            out.rex(13, 0, 11); out.b(0x8B); out.modrm(0, 13, 3); // r13d = source dword
            runtime_emit_guest_stack_adjust(out, true); runtime_emit_guest_stack_address(out);
            out.rex(13, 0, 11); out.b(0x89); out.modrm(0, 13, 3); // [esp] = r13d
            runtime_emit_page_protection(out, prot);
            exit_dynamic_store(true, true);
        };
        // POP m32 at a computed or FS: address. The address is formed from the registers before ESP moves, as the interpreter does.
        auto emit_pop_memory = [&](const RuntimeAddress& a, bool segment) {
            runtime_emit_guest_stack_check(out, prot, false, 0, guest_pc + uint32_t(begin), state_slot, fallback_jumps);
            emit_address(a, segment); check_memory(true, true, 4); mark_memory(true, 4);
            out.rex(13, runtime_reg(4), 12, true); out.b(0x8D); out.modrm(0, 13, 4); out.b(uint8_t(((runtime_reg(4) & 7) << 3) | (12 & 7))); // r13 = r12 + esp
            runtime_mov_reg_mem(out, 13, 13, 0);                  // r13d = [esp]; R11 still holds the destination
            out.rex(13, 0, 11); out.b(0x89); out.modrm(0, 13, 3); // [destination] = r13d
            runtime_emit_guest_stack_adjust(out, false);
            runtime_emit_page_protection(out, prot);              // R13 and R14 were reused for the value
            exit_dynamic_store(true, true);
        };
        if (fs) {
            // FS: MOV eAX, [moffs32] / MOV [moffs32], eAX / MOV r32, r/m32 / MOV r/m32, r32 / PUSH m32 / POP m32.
            // runtime_xmm_mask has already decoded the block, and runtime_instruction rejects every other opcode and register form.
            RuntimeAddress a; uint8_t m = 0;
            if (op == 0xA1 || op == 0xA3) { a.modrm = 0x05; a.absolute = true; a.displacement = runtime_u32(guest, p); }
            else { m = runtime_u8(guest, p); a = runtime_address(guest, p, m); }
            if (op == 0xFF) emit_push_memory(a, true);
            else if (op == 0x8F) emit_pop_memory(a, true);
            else {
                const bool store = op == 0xA3 || op == 0x89;
                const uint8_t reg = runtime_reg(op == 0xA1 || op == 0xA3 ? 0u : unsigned((m >> 3) & 7));
                emit_address(a, true); check_memory(true, store, 4); mark_memory(store, 4);
                out.rex(reg, 0, 11); out.b(op == 0xA1 || op == 0x8B ? 0x8B : 0x89); out.modrm(0, reg, 3);
                if (store) exit_dynamic_store(true, true);
            }
        } else if (lock) {
            // LOCK CMPXCHG m32, r32, LOCK XADD m32, r32 and LOCK INC/DEC m32 (runtime_instruction has rejected every other LOCK form). The
            // operand is checked for PROT_R, and for PROT_W before a register or memory changes, so a fault or fallback leaves both as they
            // were, and the interpreter then raises or performs the instruction. A store into code leaves the block.
            // The guest runs its threads one at a time, so no host LOCK prefix is needed.
            const uint8_t second = op == 0x0F ? runtime_u8(guest, p) : uint8_t(0);
            const uint8_t m = runtime_u8(guest, p), field = uint8_t((m >> 3) & 7);
            const RuntimeAddress a = runtime_address(guest, p, m);
            runtime_emit_ea(out, a);
            check_memory(true, false, 4); mark_memory(true, 4);
            if (second == 0xB1) {
                // CMPXCHG writes only when EAX equals the operand, where the host instruction stores either way. So the compare comes first
                // (CMP EAX, [mem] leaves the flags CMPXCHG does), a miss loads the operand into EAX and stores nothing, and only a hit needs
                // PROT_W. The interpreter sets the flags before a faulting store and re-sets them when it takes the instruction over.
                const uint8_t src = runtime_reg(field);
                out.rex(0, 0, 11); out.b(0x3B); out.modrm(0, 0, 3);                  // cmp eax, [r11]
                const size_t miss = runtime_jcc(out, 0x85);                          // jne
                check_memory(true, true, 4);
                out.rex(src, 0, 11); out.b(0x89); out.modrm(0, src, 3);              // mov [r11], src
                exit_dynamic_store(true, true);
                const size_t done = runtime_jmp(out);
                out.patch32(miss, int32_t(out.bytes.size() - (miss + 4)));
                out.rex(0, 0, 11); out.b(0x8B); out.modrm(0, 0, 3);                  // mov eax, [r11]
                out.patch32(done, int32_t(out.bytes.size() - (done + 4)));
            } else {
                check_memory(true, true, 4);
                if (second == 0xC1) { const uint8_t src = runtime_reg(field); out.rex(src, 0, 11); out.b(0x0F); out.b(0xC1); out.modrm(0, src, 3); }  // xadd [r11], src
                else { out.rex(0, 0, 11); out.b(0xFF); out.modrm(0, field, 3); }                                                                    // inc/dec dword [r11]
                exit_dynamic_store(true, true);
            }
        } else if ((!prefix || prefix == 0x66 || prefix == 0xf3) && (op == 0xA4 || op == 0xA5 || op == 0xAA || op == 0xAB)) {
            // MOVS and STOS of a byte, a word (66) or a dword, once or with F3 (REP) for a count of up to runtime_string_limit: a longer one is the
            // interpreter's bulk copy or fill. Each element checks PROT_R on the source and PROT_W on the destination before anything moves, and
            // ESI, EDI and ECX change only after the element is stored, so whatever hands the rest to the interpreter (a failed check, an
            // element across a page end, a store into a PROT_X page, which the interpreter retires code for) leaves them as the interpreter's own
            // element loop has them, and its fault is the one the hardware raises. EFLAGS is untouched; DF is read for each element.
            const uint8_t size = (op & 1) ? (prefix == 0x66 || word_rep ? uint8_t(2) : uint8_t(4)) : uint8_t(1);
            const bool movs = op <= 0xA5, counted = prefix == 0xf3;
            const uint8_t esi = runtime_reg(6), edi = runtime_reg(7);
            auto to_interpreter = [&] {
                runtime_mov_imm(out, 11, guest_pc + uint32_t(begin)); runtime_mov_reg_mem64(out, 13, 4, state_slot);
                runtime_store_reg_mem32(out, 13, offsetof(RuntimeState, fallback_eip), 11); fallback_jumps.push_back(runtime_jmp(out));
            };
            size_t loop = 0, nothing_left = 0;
            if (counted) {
                out.b(0x9C); runtime_cmp_imm32(out, 1, runtime_string_limit); const size_t short_count = runtime_jcc(out, 0x86);  // pushfq; cmp ecx, limit; jbe
                out.b(0x9D); to_interpreter();
                out.patch32(short_count, int32_t(out.bytes.size() - (short_count + 4))); out.b(0x9D);
                loop = out.bytes.size();
                out.b(0x67); out.b(0xE3); out.b(2); out.b(0xEB); out.b(5); nothing_left = runtime_jmp(out);  // jecxz over a jmp, then jmp to the end
            }
            if (movs) { runtime_emit_register_address(out, esi); check_memory(true, false, size); }
            runtime_emit_register_address(out, edi); check_memory(true, true, size); mark_memory(true, size);
            if (prot) {  // R14 holds the destination page's protection
                out.b(0x9C); runtime_test_imm8(out, 14, runtime_prot_x); const size_t data_page = runtime_jcc(out, 0x84);
                out.b(0x9D); to_interpreter();
                out.patch32(data_page, int32_t(out.bytes.size() - (data_page + 4))); out.b(0x9D);
            }
            if (movs) {  // r13d = the source element, zero extended
                out.rex(13, esi, 12); if (size == 4) out.b(0x8B); else { out.b(0x0F); out.b(size == 2 ? 0xB7 : 0xB6); }
                out.modrm(0, 13, 4); out.b(uint8_t(((esi & 7) << 3) | (12 & 7)));
            }
            if (size == 2) out.b(0x66);
            out.rex(movs ? 13 : 0, 0, 11); out.b(size == 1 ? 0x88 : 0x89); out.modrm(0, movs ? 13 : 0, 3);  // [r11] = r13 or eax
            runtime_emit_direction(out);
            if (movs) runtime_emit_advance(out, esi, size);
            runtime_emit_advance(out, edi, size);
            if (counted) {
                out.b(0x8D); out.modrm(1, 1, 1); out.b(0xFF);  // lea ecx, [rcx - 1]
                const size_t back = runtime_jmp(out); out.patch32(back, int32_t(int64_t(loop) - int64_t(back + 4)));
                out.patch32(nothing_left, int32_t(out.bytes.size() - (nothing_left + 4)));
            }
        } else if ((prefix == 0xf2 || prefix == 0xf3) && (op == 0xA6 || op == 0xAE)) {
            // REPE (F3) and REPNE (F2) CMPSB and SCASB for a count of up to runtime_string_limit: a longer one goes to the interpreter, as for MOVS and STOS.
            // CMPSB compares [ESI] with [EDI] and SCASB AL with [EDI], with the host's CMP, whose CF, PF, AF, ZF, SF and OF are the interpreter's alu(7) flags.
            // PROT_R is checked on every operand before anything moves, so a failed check, or an element across a page end, hands the rest to the interpreter
            // with ESI, EDI, ECX and the flags as of the last whole element, and its fault is the one the hardware raises. An ECX of zero is left alone, flags
            // included. The loop ends when ECX reaches zero or ZF says so (clear for REPE, set for REPNE); the direction is read for each element.
            const bool scas = op == 0xAE, repne = prefix == 0xf2;
            const uint8_t esi = runtime_reg(6), edi = runtime_reg(7);
            out.b(0x9C); runtime_cmp_imm32(out, 1, runtime_string_limit); const size_t short_count = runtime_jcc(out, 0x86);  // pushfq; cmp ecx, limit; jbe
            out.b(0x9D); runtime_mov_imm(out, 11, guest_pc + uint32_t(begin)); runtime_mov_reg_mem64(out, 13, 4, state_slot);
            runtime_store_reg_mem32(out, 13, offsetof(RuntimeState, fallback_eip), 11); fallback_jumps.push_back(runtime_jmp(out));
            out.patch32(short_count, int32_t(out.bytes.size() - (short_count + 4))); out.b(0x9D);
            out.b(0x67); out.b(0xE3); out.b(2); out.b(0xEB); out.b(5); const size_t nothing_left = runtime_jmp(out);  // jecxz over a jmp, then jmp to the end
            const size_t loop = out.bytes.size();
            if (!scas) { runtime_emit_register_address(out, esi); check_memory(true, false, 1); }
            runtime_emit_register_address(out, edi); check_memory(true, false, 1); mark_memory(false, 1);
            if (!scas) { out.rex(13, esi, 12); out.b(0x0F); out.b(0xB6); out.modrm(0, 13, 4); out.b(uint8_t(((esi & 7) << 3) | (12 & 7))); }  // movzx r13d, byte [r12 + esi]
            const uint8_t left = scas ? uint8_t(0) : uint8_t(13);
            out.rex(left, edi, 12); out.b(0x3A); out.modrm(0, left, 4); out.b(uint8_t(((edi & 7) << 3) | (12 & 7)));  // cmp r13b or al, byte [r12 + edi]
            runtime_emit_direction(out);
            if (!scas) runtime_emit_advance(out, esi, 1);
            runtime_emit_advance(out, edi, 1);
            out.b(0x8D); out.modrm(1, 1, 1); out.b(0xFF);  // lea ecx, [rcx - 1]
            out.b(0x67); out.b(0xE3); out.b(2); out.b(0xEB); out.b(5); const size_t drained = runtime_jmp(out);  // ECX is zero: done
            const size_t back = runtime_jcc(out, repne ? 0x85 : 0x84);  // jnz for REPNE, jz for REPE: the next element
            out.patch32(back, int32_t(int64_t(loop) - int64_t(back + 4)));
            out.patch32(nothing_left, int32_t(out.bytes.size() - (nothing_left + 4)));
            out.patch32(drained, int32_t(out.bytes.size() - (drained + 4)));
        } else if (!prefix && (op == 0xAC || op == 0xAD)) {
            // LODSB and LODSD, once: AL or EAX = [ESI], then ESI moves by one or four, down when DF is set, wrapping at 2^32. PROT_R is checked on
            // [ESI] before AL, EAX or ESI change, so a failed check, or an element across a page end (the top of the address space included),
            // leaves them as they were for the interpreter. LODSB writes AL alone, so the upper 24 bits of EAX stay. EFLAGS is untouched; DF is read.
            const uint8_t size = (op & 1) ? uint8_t(4) : uint8_t(1), esi = runtime_reg(6);
            runtime_emit_register_address(out, esi); check_memory(true, false, size); mark_memory(false, size);
            out.rex(0, 0, 11); out.b(size == 4 ? 0x8B : 0x8A); out.modrm(0, 0, 3);  // mov eax, [r11] or mov al, [r11]
            runtime_emit_direction(out); runtime_emit_advance(out, esi, size);
        } else if (prefix == 0x66 && ((op >= 0x40 && op <= 0x4F) || op == 0xFF)) {
            // INC and DEC r16 (66 40..4F) and r/m16 (66 FF /0, /1) on the host's 16-bit forms: the upper half of a register stays and the flags are the
            // interpreter's (CF kept, the rest from the result). A memory operand is read and written, so PROT_R and PROT_W are both checked before
            // anything moves, and a store into code leaves the block.
            const bool short_form = op != 0xFF;
            const uint8_t m = short_form ? uint8_t(0xC0 | (op & 7)) : runtime_u8(guest, p);
            const uint8_t group = short_form ? uint8_t((op & 8) ? 1 : 0) : uint8_t((m >> 3) & 7);
            const bool memory = (m >> 6) != 3;
            RuntimeAddress a; if (memory) a = runtime_address(guest, p, m);
            const uint8_t rm = memory ? uint8_t(11) : runtime_reg(m & 7);
            if (memory) { runtime_emit_ea(out, a); check_memory(true, false, 2); check_memory(true, true, 2); mark_memory(true, 2); }
            out.b(0x66); out.rex(0, 0, rm); out.b(0xFF); out.modrm(memory ? 0 : 3, group, rm);
            if (memory) exit_dynamic_store(true, true);
        } else if (((!prefix || (prefix == 0x66 && op == 0xC1)) && (op == 0xC0 || op == 0xC1 || op == 0xD0 || op == 0xD2)) ||
                   (p < guest.size() && runtime_wide_shift(prefix, op, guest[p]))) {
            // Shifts and rotates of r/m8 (C0 imm8, D0 by one, D2 by CL), r/m16 (66 C1, and SHL, SHR and SAR by one or CL in 66 D1 and 66 D3)
            // and r/m32 (C1, and SHL, SHR, SAR and ROL by CL in D3) with the interpreter's flags.
            // The host instruction runs between a pushfq and runtime_emit_flags_merge, so AF and, outside a count of one, OF stay
            // as they were. A memory operand is read and written, so PROT_R and PROT_W are both checked before anything moves,
            // and a store into code leaves the block. runtime_instruction has already sent to the interpreter the groups and
            // counts the host cannot match.
            const unsigned size = !(op & 1) ? 1u : prefix == 0x66 ? 2u : 4u;
            uint8_t m = runtime_u8(guest, p), group = uint8_t((m >> 3) & 7); bool memory = (m >> 6) != 3;
            RuntimeAddress a; if (memory) a = runtime_address(guest, p, m);
            const bool by_cl = op == 0xD2 || op == 0xD3;
            const unsigned count = (op == 0xC0 || op == 0xC1) ? runtime_u8(guest, p) & 31u : (op == 0xD0 || op == 0xD1) ? 1u : 0u;  // D2 and D3 read CL
            if (memory || by_cl || count) {  // a zero count on a register changes nothing
                const uint8_t host_group = group == 6 ? uint8_t(4) : group;  // SAL is SHL
                uint8_t rm = memory ? 11 : runtime_reg(m & 7);
                if (memory) {
                    runtime_emit_ea(out, a);
                    check_memory(true, false, uint8_t(size)); check_memory(true, true, uint8_t(size)); mark_memory(true, uint8_t(size));
                }
                // SHL/SHR/SAR by CL: a masked count of 8 or more goes to the interpreter, before anything is read back or stored. A zero
                // count still checks both PROT_R and PROT_W above and still stores (and leaves on a PROT_X page), as the interpreter's wr() does.
                // A dword shift takes any masked count (0..31) with the host's CF; a byte or word operand only one below its width.
                if (by_cl && host_group >= 4 && size < 4) runtime_emit_shift_count_check(out, guest_pc + uint32_t(begin), state_slot, fallback_jumps, 8 * size);
                out.b(0x9C);  // the flags as they were, merged back below
                if (by_cl) runtime_regop(out, 0x89, 14, 1);  // mov r14d, ecx: the count, as a rotate of CL itself changes it (no flag moves)
                const bool high = size == 1 && !memory && (m & 7) >= 4;
                if (high && (m & 7) == 7) { rm = 13; runtime_extract_high(out, runtime_byte_parent(7), rm); }  // BH is staged through R13
                if (size == 1 && !memory && rm == 6) out.b(0x40);  // guest BL is host SIL, not DH
                if (size == 2) out.b(0x66);
                if (high && rm != 13) { out.b(op); out.modrm(3, host_group, uint8_t(m & 7)); }  // AH, CH and DH take no REX
                else { out.rex(0, 0, rm); out.b(op); out.modrm(memory ? 0 : 3, host_group, rm); }
                if (op == 0xC0 || op == 0xC1) out.b(uint8_t(count));
                if (high && rm == 13) runtime_insert_high(out, runtime_byte_parent(7), rm);
                if (by_cl) runtime_emit_rotate_cl_flags(out, host_group < 4 ? runtime_CF : runtime_CF | runtime_SF | runtime_ZF | runtime_PF);
                else runtime_emit_flags_merge(out, (host_group < 4 ? runtime_CF : runtime_CF | runtime_SF | runtime_ZF | runtime_PF) | (count == 1 ? runtime_OF : 0u));
                if (memory) { runtime_emit_page_protection(out, prot); exit_dynamic_store(true, true); }  // the merge reused R13 (and R14 for a shift or rotate by CL)
            }
        } else if (prefix == 0x66 && (op == 0x89 || op == 0x8B || runtime_word_alu(op) || op == 0x85 || op == 0x83 || op == 0xC7 ||
                                      op == 0x81 || op == 0xF7)) {
            // 16-bit MOV, ALU r/m16, r16 and r16, r/m16, TEST, ALU r/m16, imm8 or imm16, TEST r/m16, imm16 and MOV r/m16, imm16 as native
            // 66-prefixed forms: the host leaves the upper half of the register alone and sets the flags the way the interpreter's 16-bit
            // alu() does. ADD..XOR r/m16, r16 read and write a memory destination: PROT_R and PROT_W are checked at run time, even at a fixed address.
            uint8_t m = runtime_u8(guest, p), group = uint8_t((m >> 3) & 7); bool memory = (m >> 6) != 3;
            RuntimeAddress a; if (memory) a = runtime_address(guest, p, m);
            const bool rmw = runtime_word_alu_rmw(op);
            const bool store = op == 0x89 || op == 0xC7 || ((op == 0x83 || op == 0x81) && group != 7) || rmw;
            const bool load = op != 0x89 && op != 0xC7;
            const bool dynamic = memory && (!runtime_fixed_absolute(a) || ((op == 0x83 || op == 0x81 || rmw) && store));
            uint8_t rm = memory ? 11 : runtime_reg(m & 7);
            if (memory) {
                runtime_emit_ea(out, a);
                if (load) check_memory(dynamic, false, 2);
                if (store) check_memory(dynamic, true, 2);
                mark_memory(store, 2);
            }
            const bool group_field = op == 0x83 || op == 0xC7 || op == 0x81 || op == 0xF7;
            const uint8_t reg = group_field ? uint8_t(op == 0xC7 || op == 0xF7 ? 0 : group) : runtime_reg(group);  // F7 /1 is the same TEST as /0
            out.b(0x66); out.rex(group_field ? 0 : reg, 0, rm); out.b(op); out.modrm(memory ? 0 : 3, reg, rm);
            if (op == 0x83) out.b(runtime_u8(guest, p));
            else if (op == 0xC7 || op == 0x81 || op == 0xF7) { out.b(runtime_u8(guest, p)); out.b(runtime_u8(guest, p)); }
            if (op == 0x85 || op == 0xF7 || ((op == 0x83 || op == 0x81) && (group == 1 || group == 4 || group == 6)) ||
                (runtime_word_alu(op) && ((op >> 3) == 1 || (op >> 3) == 4 || (op >> 3) == 6))) {  // TEST/OR/AND/XOR clear AF in the interpreter
                out.b(0x9C); out.b(0x41); out.b(0x5B); out.b(0x41); out.b(0x81); out.b(0xE3); out.d(~uint32_t(0x10)); out.b(0x41); out.b(0x53); out.b(0x9D);
            }
            if (memory && store) {
                if (!dynamic) touch_static(a, 2);
                exit_dynamic_store(dynamic, true);
            }
        } else if (prefix == 0x66 && ((op <= 0x3D && (op & 7) == 5) || op == 0xA9)) {
            // ADD/OR/ADC/SBB/AND/SUB/XOR/CMP AX, imm16 and TEST AX, imm16 on host AX, which leaves the upper half of EAX alone.
            out.b(0x66); out.b(op); out.b(runtime_u8(guest, p)); out.b(runtime_u8(guest, p));
            if (op == 0x0D || op == 0x25 || op == 0x35 || op == 0xA9) runtime_emit_clear_af(out);  // OR/AND/XOR/TEST clear AF in the interpreter
        } else if (prefix == 0x66 && op == 0x90) {
            // 2-byte NOP: nothing to emit.
        } else if (prefix == 0x66 && op >= 0xB8 && op <= 0xBF) {
            // MOV r16, imm16: the host writes only the low half of the register and leaves every flag alone.
            const uint8_t reg = runtime_reg(op & 7);
            out.b(0x66); out.rex(0, 0, reg); out.b(uint8_t(0xB8 + (reg & 7))); out.b(runtime_u8(guest, p)); out.b(runtime_u8(guest, p));
        } else if (prefix == 0x66 && op == 0x0F && p < guest.size() && (guest[p] == 0xB6 || guest[p] == 0xBE || guest[p] == 0xAF)) {
            // MOVZX/MOVSX r16, r/m8 and IMUL r16, r/m16. The host keeps the upper half of the destination, as the interpreter's 16-bit
            // setreg does. These are general-register forms: runtime_xmm_mask leaves XMM alone. AH..BH sources are moved through R11 as
            // in the 32-bit MOVZX/MOVSX; IMUL takes SF/ZF/PF from the 16-bit result and clears AF (runtime_emit_imul_flags).
            const uint8_t op2 = runtime_u8(guest, p), m = runtime_u8(guest, p); bool memory = (m >> 6) != 3;
            RuntimeAddress a; const bool imul = op2 == 0xAF; const uint8_t size = imul ? 2 : 1;
            uint8_t dst = runtime_reg((m >> 3) & 7), src = memory ? 11 : runtime_reg(m & 7);
            const bool high_byte = !memory && !imul && (m & 7) >= 4;
            if (memory) {
                a = runtime_address(guest, p, m); runtime_emit_ea(out, a);
                check_memory(!runtime_fixed_absolute(a), false, size); mark_memory(false, size);
            }
            if (high_byte) {
                const uint8_t source = runtime_reg((m & 7) - 4);
                out.b(0x9C); out.rex(11, 0, source); out.b(0x8B); out.modrm(3, 11, source);
                out.b(0x41); out.b(0xC1); out.b(0xEB); out.b(8); out.b(0x9D);
                src = 11;
            }
            out.b(0x66);
            if (!memory && !high_byte && !imul && src == 6 && dst < 8) out.b(0x40);  // guest BL is host SIL, not DH
            out.rex(dst, 0, src); out.b(0x0F); out.b(op2); out.modrm(memory ? 0 : 3, dst, memory || high_byte ? 3 : src);
            if (imul) runtime_emit_imul_flags(out, dst, true);
        } else if (prefix) {
            if ((prefix != 0x66 && prefix != 0xf2 && prefix != 0xf3) || op != 0x0F)
                throw std::runtime_error("unsupported DBT prefix");
            uint8_t op2 = runtime_u8(guest, p), m = runtime_u8(guest, p);
            bool memory = (m >> 6) != 3; RuntimeAddress a;
            const uint8_t memory_size = runtime_sse_size(prefix, op2);
            const bool memory_write = op2 == 0x7f || op2 == 0x11 || op2 == 0x13 || (op2 == 0x7e && prefix == 0x66) || op2 == 0xd6;
            uint8_t dst = uint8_t((m >> 3) & 7), src = uint8_t(m & 7);
            if (op2 == 0x2A || op2 == 0x2C) {
                // CVTSI2SS xmm, r/m32 (F3 0F 2A) reads a general register or 4 bytes, and CVTTSD2SI r32, xmm/m64 (F2 0F 2C) reads an XMM
                // register or 8 bytes into a general register: only one side of each is an XMM operand (runtime_xmm_mask). The conversions
                // touch no flag, the interpreter does not check alignment for them, and a memory operand is only read.
                if (memory) {
                    a = runtime_address(guest, p, m); runtime_emit_ea(out, a);
                    check_memory(!runtime_fixed_absolute(a), false, memory_size); mark_memory(false, memory_size);
                }
                const uint8_t gpr = op2 == 0x2A ? (memory ? uint8_t(11) : runtime_reg(src)) : runtime_reg(dst);
                const uint8_t other = op2 == 0x2A ? dst : (memory ? uint8_t(11) : src);  // the XMM register, or R11 for memory
                if (op2 == 0x2A) { out.b(prefix); out.rex(0, 0, gpr); out.b(0x0F); out.b(0x2A); out.modrm(memory ? 0 : 3, other, memory ? 3 : gpr); }  // F3: CVTSI2SS, F2: CVTSI2SD
                else { out.b(0xF2); out.rex(gpr, 0, other); out.b(0x0F); out.b(0x2C); out.modrm(memory ? 0 : 3, gpr, memory ? 3 : other); }
            } else if (op2 == 0xD7) {
                // PMOVMSKB r32, xmm: the register source only (runtime_instruction rejects memory). The ModRM reg field is the general
                // register, the r/m field the XMM register, and the host writes the whole 32-bit register with the mask zero extended.
                const uint8_t gpr = runtime_reg(dst);
                out.b(0x66); out.rex(gpr, 0, 0); out.b(0x0F); out.b(0xD7); out.modrm(3, gpr, src);
            } else if (op2 == 0x7e && prefix == 0x66) {  // MOVD r/m32, xmm; F3 0F 7E (MOVQ xmm, xmm/m64) is a plain load below
                if (memory) {
                    a = runtime_address(guest, p, m); runtime_emit_ea(out, a);
                    check_memory(!runtime_fixed_absolute(a), true, memory_size); mark_memory(true, memory_size);
                }
                out.b(0x66); out.rex(0, 0, memory ? 11 : runtime_reg(src)); out.b(0x0f); out.b(0x7e);
                out.modrm(memory ? 0 : 3, dst, memory ? 3 : runtime_reg(src));
                if (memory) {
                    if (runtime_fixed_absolute(a)) touch_static(a, memory_size);
                    exit_dynamic_store(!runtime_fixed_absolute(a), true);
                }
            } else {
                if (memory) {
                    a = runtime_address(guest, p, m); runtime_emit_ea(out, a);
                    // F3 0F 7F is the unaligned MOVDQU, and the F2/F3 scalar forms read 4 or 8 bytes however wide the interpreter's check is
                    if (memory_size == 16 && op2 != 0x10 && op2 != 0x11 && op2 != 0x6e && prefix != 0xf3 && prefix != 0xf2) check_align16(a);
                    check_memory(!runtime_fixed_absolute(a), memory_write, memory_size); mark_memory(memory_write, memory_size);
                }
                if ((op2 == 0x70 || op2 == 0x72 || op2 == 0x73) && memory)
                    throw std::runtime_error("unsupported DBT SSE memory form");
                // CVTPS2DQ rounds by the guest's MXCSR in the interpreter, and flush-to-zero and denormals-are-zero change its input and result; a block's own
                // conversion would use the host's.
                if (prefix == 0x66 && op2 == 0x5B) runtime_emit_mxcsr_controls_guard(out, guest_pc + uint32_t(begin), state_slot, fallback_jumps, 0xE040u);
                if (op2 == 0x52) {
                    // RSQRTSS: the interpreter computes 1.0f / sqrtf(x) (x86_cpu.h sse_arith), not the host's 12-bit approximation, and leaves
                    // lanes 1-3. So: the root into the low lane (sqrtss keeps lanes 1-3), parked in the frame's free dword at [rsp + 36], 1.0f
                    // written over the low lane with two PINSRWs (they keep every other bit; a MOVSS or MOVD load would zero lanes 1-3), and
                    // the divide by the parked root. No flag moves, and no host XMM beyond the guest's own is used.
                    runtime_sse(out, 0xF3, 0x51, dst, src, memory);                                   // sqrtss dst, src
                    out.b(0xF3); out.b(0x0F); out.b(0x11); out.modrm(1, dst, 4); out.b(0x24); out.b(36);  // movss [rsp + 36], dst
                    runtime_mov_imm(out, 13, 0);
                    out.b(0x66); out.rex(0, 0, 13); out.b(0x0F); out.b(0xC4); out.modrm(3, dst, 13); out.b(0);  // pinsrw dst, r13d, 0
                    runtime_mov_imm(out, 13, 0x3F80);
                    out.b(0x66); out.rex(0, 0, 13); out.b(0x0F); out.b(0xC4); out.modrm(3, dst, 13); out.b(1);  // pinsrw dst, r13d, 1: dst = 1.0f
                    out.b(0xF3); out.b(0x0F); out.b(0x5E); out.modrm(1, dst, 4); out.b(0x24); out.b(36);  // divss dst, [rsp + 36]
                }
                else runtime_sse(out, prefix, op2, dst, op2 == 0x6e ? runtime_reg(src) : src, memory);
                if (op2 == 0x70 || op2 == 0x72 || op2 == 0x73 || op2 == 0xc6) out.b(runtime_u8(guest, p));
                if (memory && memory_write) {
                    if (runtime_fixed_absolute(a)) touch_static(a, memory_size);
                    exit_dynamic_store(!runtime_fixed_absolute(a), true);
                }
            }
        } else if (op >= 0xD8 && op <= 0xDF) {
            uint32_t memory_ea = 0; bool memory_operand = false, absolute_memory = false, memory_write = false; uint8_t memory_size = 0;
            const size_t len = runtime_instruction(guest, begin, memory_ea, memory_operand, absolute_memory, memory_write, memory_size);
            p = begin + len;
            RuntimeAddress a;
            if (memory_operand) {
                size_t address_p = begin + 2; a = runtime_address(guest, address_p, guest[begin + 1]);
                runtime_emit_ea(out, a); check_memory(!absolute_memory, memory_write, memory_size); mark_memory(memory_write, memory_size);
            }
            out.rex(11, 0, 4, true); out.b(0x8B);
            if (state_slot < 128) { out.modrm(1, 11, 4); out.b(0x24); out.b(state_slot); }
            else { out.modrm(2, 11, 4); out.b(0x24); out.d(state_slot); }
            for (unsigned i = 0; i != 8; ++i) runtime_store_reg_mem(out, 11, i * 4, runtime_reg(i));
            out.b(0x9C); out.b(0x58); out.b(0x25); out.d(0x00200CD7); runtime_store_reg_mem(out, 11, 36, 0);
            out.b(0xFC);  // cld: C++ runtime_x87 expects DF clear; guest flags reload right after call RAX
            out.rex(11, 0, 7, true); out.b(0x89); out.modrm(3, 11, 7);
            uint64_t encoded = 0; for (size_t i = 0; i != len; ++i) encoded |= uint64_t(guest[begin + i]) << (i * 8);
            runtime_mov_imm64(out, 0, reinterpret_cast<uintptr_t>(&runtime_x87));
#if defined(_WIN32)
            out.b(0x48); out.b(0x89); out.b(0xF9); // RCX = State*
            runtime_mov_imm64(out, 2, encoded); runtime_mov_imm(out, 8, uint32_t(len));
#else
            runtime_mov_imm64(out, 6, encoded); runtime_mov_imm(out, 2, uint32_t(len));
#endif
            // The helper may clobber every caller-saved XMM: keep live guest XMM in RuntimeState across it.
            for (unsigned i = 0; i != 8; ++i)
                if (xmm_mask & (1u << i)) runtime_store_xmm_mem(out, 11, 48 + i * 16, uint8_t(i));
            out.b(0x48); out.b(0x83); out.b(0xEC); out.b(32); // Windows shadow space, so the helper cannot overwrite spilled XMM6/7
            out.b(0xFF); out.b(0xD0); // call RAX
            out.b(0x48); out.b(0x83); out.b(0xC4); out.b(32);
            out.rex(11, 0, 4, true); out.b(0x8B);
            if (state_slot < 128) { out.modrm(1, 11, 4); out.b(0x24); out.b(state_slot); }
            else { out.modrm(2, 11, 4); out.b(0x24); out.d(state_slot); }
            for (unsigned i = 0; i != 8; ++i)
                if (xmm_mask & (1u << i)) runtime_load_xmm_mem(out, uint8_t(i), 11, 48 + i * 16);
            for (unsigned i : {0u, 1u, 2u, 3u, 5u, 6u, 7u, 4u}) runtime_mov_reg_mem(out, runtime_reg(i), 11, uint8_t(i * 4));
            runtime_mov_reg_mem(out, 11, 11, 36); out.b(0x41); out.b(0x53); out.b(0x9D);
            // Exit only after the guest GPRs are reloaded: the epilogue stores the host registers back to RuntimeState.
            if (memory_operand && memory_write) {
                if (absolute_memory) touch_static(a, memory_size);
                exit_dynamic_store(!absolute_memory, true);
            }
        } else if (op >= 0x40 && op <= 0x4F) {
            // Native INC/DEC keeps CF like the interpreter's incdec
            const uint8_t rm = runtime_reg(op & 7);
            out.rex(0, 0, rm); out.b(0xFF); out.modrm(3, (op & 8) ? 1 : 0, rm);
        } else if (op >= 0x50 && op <= 0x57) {
            runtime_emit_guest_stack_check(out, prot, true, -4, guest_pc + uint32_t(begin), state_slot, fallback_jumps);
            runtime_emit_guest_push_reg(out, op & 7);
        } else if (op >= 0x58 && op <= 0x5F) {
            runtime_emit_guest_stack_check(out, prot, false, 0, guest_pc + uint32_t(begin), state_slot, fallback_jumps);
            runtime_emit_guest_pop_reg(out, op & 7);
        } else if (op == 0x68 || op == 0x6A) {
            uint32_t value = op == 0x68 ? runtime_u32(guest, p) : uint32_t(int32_t(int8_t(runtime_u8(guest, p))));
            runtime_emit_guest_stack_check(out, prot, true, -4, guest_pc + uint32_t(begin), state_slot, fallback_jumps);
            runtime_mov_imm(out, 13, value); runtime_emit_guest_stack_adjust(out, true); runtime_emit_guest_stack_address(out);
            out.rex(13, 0, 11); out.b(0x89); out.modrm(0, 13, 3);
        } else if (op == 0x8F) {
            uint8_t m = runtime_u8(guest, p); RuntimeAddress a;
            if ((m >> 3) & 7) throw std::runtime_error("unsupported pop group");
            if ((m >> 6) != 3) { a = runtime_address(guest, p, m); emit_pop_memory(a, false); }  // checks PROT_W and leaves the block on a store into code
            else {
                runtime_emit_guest_stack_check(out, prot, false, 0, guest_pc + uint32_t(begin), state_slot, fallback_jumps);
                runtime_emit_guest_pop_reg(out, m & 7);
            }
        } else if (op == 0xC2 || op == 0xC3) {
            uint32_t cleanup = op == 0xC2 ? runtime_u8(guest, p) | (uint32_t(runtime_u8(guest, p)) << 8) : 0;
            runtime_emit_guest_stack_check(out, prot, false, 0, guest_pc + uint32_t(begin), state_slot, fallback_jumps);
            runtime_emit_guest_stack_address(out); out.rex(11, 0, 11); out.b(0x8B); out.modrm(0, 11, 3); runtime_emit_guest_stack_adjust(out, false, 4 + cleanup);
            branch_terminated = true; break;
        } else if (op == 0xC9) {
            runtime_emit_guest_stack_check(out, prot, false, 0, guest_pc + uint32_t(begin), state_slot, fallback_jumps, 5);
            out.rex(runtime_reg(5), 0, runtime_reg(4)); out.b(0x89); out.modrm(3, runtime_reg(5), runtime_reg(4));
            runtime_emit_guest_pop_reg(out, 5);
        } else if (op == 0xE8) {
            uint32_t return_eip = guest_pc + uint32_t(p + 4); int32_t rel = int32_t(runtime_u32(guest, p));
            runtime_emit_guest_stack_check(out, prot, true, -4, guest_pc + uint32_t(begin), state_slot, fallback_jumps);
            runtime_mov_imm(out, 13, return_eip); runtime_emit_guest_stack_adjust(out, true); runtime_emit_guest_stack_address(out);
            out.rex(13, 0, 11); out.b(0x89); out.modrm(0, 13, 3); runtime_mov_imm(out, 11, return_eip + uint32_t(rel));
            branch_terminated = true; break;
        } else if (op >= 0xB0 && op <= 0xB7) {
            // MOV r8, imm8. AL..BL: REX always, so host RSI is SIL rather than DH. AH, CH, DH are the host's own; BH is stored
            // into RSI's second byte on the stack. No flag changes.
            if ((op & 7) == 7) { static const uint8_t mov_imm8[] = {0xC6}; runtime_high_in_memory(out, runtime_byte_parent(7), mov_imm8, 1, true, runtime_u8(guest, p)); }
            else if ((op & 7) >= 4) { out.b(op); out.b(runtime_u8(guest, p)); }
            else {
                const uint8_t reg = runtime_reg(op & 7);
                out.b(uint8_t(0x40 | (reg >> 3))); out.b(uint8_t(0xB0 + (reg & 7))); out.b(runtime_u8(guest, p));
            }
        } else if (op >= 0xB8 && op <= 0xBF) runtime_mov_imm(out, runtime_reg(op - 0xB8), runtime_u32(guest, p));
        else if (op == 0x0F && p < guest.size() && (guest[p] & 0xF0) == 0x80) {
            uint8_t cc = runtime_u8(guest, p);
            int32_t rel = int32_t(runtime_u32(guest, p));
            uint32_t target = guest_pc + uint32_t(p) + uint32_t(rel);
            uint32_t fallthrough = guest_pc + uint32_t(p);
            out.b(0x0F); out.b(cc); size_t branch = out.bytes.size(); out.d(0);
            runtime_mov_imm(out, 11, fallthrough); out.b(0xE9); size_t skip = out.bytes.size(); out.d(0);
            size_t taken = out.bytes.size(); runtime_mov_imm(out, 11, target); size_t end = out.bytes.size();
            out.patch32(branch, int32_t(taken - (branch + 4))); out.patch32(skip, int32_t(end - (skip + 4)));
            branch_terminated = true;
            break;
        }
        else if (op == 0x0F && p < guest.size() && (guest[p] & 0xF0) == 0x40) {
            // CMOVcc r32, r/m32 leaves the flags alone. A memory source is read, so PROT_R is checked even when the condition is false.
            uint8_t op2 = runtime_u8(guest, p), m = runtime_u8(guest, p); bool memory = (m >> 6) != 3;
            RuntimeAddress a; if (memory) a = runtime_address(guest, p, m);
            uint8_t dst = runtime_reg((m >> 3) & 7), src = memory ? 11 : runtime_reg(m & 7);
            if (memory) {
                runtime_emit_ea(out, a); check_memory(!runtime_fixed_absolute(a), false, 4); mark_memory(false, 4);
            }
            out.rex(dst, 0, src); out.b(0x0F); out.b(uint8_t(0x40 | (op2 & 0x0F))); out.modrm(memory ? 0 : 3, dst, memory ? 3 : src);
        } else if (op == 0x0F && p < guest.size() && (guest[p] & 0xF0) == 0x90) {
            // SETcc r/m8 (/0) leaves the flags alone. Guest BL is host RSI, so a register BL gets REX (SIL, not DH). AH, CH and
            // DH are the host's own, and BH is set in RSI's second byte on the stack.
            uint8_t op2 = runtime_u8(guest, p), m = runtime_u8(guest, p); bool memory = (m >> 6) != 3;
            RuntimeAddress a; if (memory) a = runtime_address(guest, p, m);
            uint8_t rm = memory ? 11 : runtime_reg(m & 7);
            if (memory) {
                runtime_emit_ea(out, a); check_memory(!runtime_fixed_absolute(a), true, 1); mark_memory(true, 1);
            }
            if (!memory && (m & 7) == 7) { const uint8_t setcc[] = {0x0F, uint8_t(0x90 | (op2 & 0x0F))}; runtime_high_in_memory(out, runtime_byte_parent(7), setcc, 2, false, 0); }
            else if (!memory && (m & 7) >= 4) { out.b(0x0F); out.b(uint8_t(0x90 | (op2 & 0x0F))); out.modrm(3, 0, uint8_t(m & 7)); }
            else {
            if (!memory && rm == 6) out.b(0x40);
            out.rex(0, 0, rm); out.b(0x0F); out.b(uint8_t(0x90 | (op2 & 0x0F))); out.modrm(memory ? 0 : 3, 0, memory ? 3 : rm);
            }
            if (memory) {
                if (runtime_fixed_absolute(a)) touch_static(a, 1);
                exit_dynamic_store(!runtime_fixed_absolute(a), true);
            }
        } else if (op == 0x0F && p < guest.size() && guest[p] >= 0xC8 && guest[p] <= 0xCF) {
            // BSWAP r32 leaves the flags alone. REX.B reaches host R8..R10 for guest EBP, ESI and EDI.
            const uint8_t reg = runtime_reg(runtime_u8(guest, p) & 7);
            out.rex(0, 0, reg); out.b(0x0F); out.b(uint8_t(0xC8 + (reg & 7)));
        }
        else if (op == 0x0F) {
            uint8_t op2 = runtime_u8(guest, p), m = runtime_u8(guest, p);
            if (op2 == 0x10 || op2 == 0x11 || op2 == 0x28 || op2 == 0x29 || op2 == 0x54 ||
                op2 == 0x57 || op2 == 0x58 || op2 == 0x59 || op2 == 0x5A || op2 == 0x5B || op2 == 0x5C || op2 == 0xc6) {
                RuntimeAddress a; bool memory = (m >> 6) != 3;
                const bool memory_write = op2 == 0x11 || op2 == 0x29;
                const uint8_t size = op2 == 0x5A ? 8 : 16;  // CVTPS2PD reads two floats and takes any alignment; CVTDQ2PS needs 16
                if (memory) {
                    a = runtime_address(guest, p, m); runtime_emit_ea(out, a);
                    if (op2 != 0x10 && op2 != 0x11 && op2 != 0x5A) check_align16(a);
                    check_memory(!runtime_fixed_absolute(a), memory_write, size); mark_memory(memory_write, size);
                }
                // CVTDQ2PS rounds by the guest's RC in the interpreter, where a block's own conversion would use the host's. Integers have no denormal input or
                // result, so FTZ and DAZ do not matter here.
                if (op2 == 0x5B) runtime_emit_mxcsr_controls_guard(out, guest_pc + uint32_t(begin), state_slot, fallback_jumps, 0x6000u);
                runtime_sse(out, 0, op2, uint8_t((m >> 3) & 7), uint8_t(m & 7), memory);
                if (op2 == 0xc6) out.b(runtime_u8(guest, p));
                if (memory && memory_write) {
                    if (runtime_fixed_absolute(a)) touch_static(a, 16);
                    exit_dynamic_store(!runtime_fixed_absolute(a), true);
                }
            } else if (op2 == 0x50) {
                // MOVMSKPS r32, xmm (a register source only, which runtime_instruction enforces): the sign bits of the four lanes in bits 0..3 of the general
                // register named by the ModRM reg field, the rest zero, and no flag moves. The r/m field is the only XMM operand (runtime_xmm_mask).
                const uint8_t gpr = runtime_reg((m >> 3) & 7);
                out.rex(gpr, 0, 0); out.b(0x0F); out.b(0x50); out.modrm(3, gpr, uint8_t(m & 7));
            } else if (op2 == 0xAF) {
                // IMUL r32, r/m32. Host IMUL sets CF/OF like the interpreter but leaves SF/ZF/PF/AF undefined:
                // keep its CF/OF, take SF/ZF/PF from the result (TEST), and clear AF as imul2 does.
                RuntimeAddress a; bool memory = (m >> 6) != 3;
                uint8_t dst = runtime_reg((m >> 3) & 7), src = memory ? 11 : runtime_reg(m & 7);
                if (memory) {
                    a = runtime_address(guest, p, m); runtime_emit_ea(out, a);
                    check_memory(!runtime_fixed_absolute(a), false, 4); mark_memory(false, 4);
                }
                out.rex(dst, 0, src); out.b(0x0F); out.b(0xAF); out.modrm(memory ? 0 : 3, dst, memory ? 3 : src);
                runtime_emit_imul_flags(out, dst);
            } else if (op2 == 0x1F || op2 == 0x18) {
                // Multi-byte NOP /0 and PREFETCH /0../7: only the operand length matters, so nothing is emitted and no memory is touched.
                if ((m >> 6) != 3) runtime_address(guest, p, m);
            } else if (op2 == 0xA4 || op2 == 0xA5 || op2 == 0xAC || op2 == 0xAD) {
                // SHLD/SHRD r/m32, r32, imm8 or CL with the interpreter's flags (runtime_emit_shld32). A memory destination is read
                // and written, so PROT_R and PROT_W are both checked before the shift, and a store into code leaves the block.
                // An imm8 count of zero (after the mask to five bits) changes nothing and touches no memory, so it emits nothing.
                bool memory = (m >> 6) != 3; RuntimeAddress a;
                if (memory) a = runtime_address(guest, p, m);
                const uint8_t count = (op2 & 1) ? uint8_t(0) : uint8_t(runtime_u8(guest, p) & 31u);
                if ((op2 & 1) || count) {
                    if (memory) {
                        runtime_emit_ea(out, a);
                        check_memory(true, false, 4); check_memory(true, true, 4); mark_memory(true, 4);
                    }
                    runtime_emit_shld32(out, op2 >= 0xAC, memory ? uint8_t(11) : runtime_reg(m & 7), memory, runtime_reg((m >> 3) & 7), count);
                    if (memory) { runtime_emit_page_protection(out, prot); exit_dynamic_store(true, true); }  // the shift reused R13, the page the store tail needs
                }
            } else if (op2 == 0xAE) {
                // LDMXCSR m32 (/2) and STMXCSR m32 (/3) (runtime_instruction has sent the register forms and the other groups to the interpreter). The dword moves
                // between the operand and RuntimeState::mxcsr as it is, reserved bits included, as x86_cpu.h keeps it in Cpu::mxcsr, and the host's own MXCSR is never
                // loaded, so no value can fault the host or leak out of the block; run_raw hands the state's copy back to Cpu::mxcsr. The operand is read (LDMXCSR)
                // or written (STMXCSR) only after PROT_R or PROT_W is checked, and a store into code leaves the block.
                const bool store = ((m >> 3) & 7) == 3;
                const RuntimeAddress a = runtime_address(guest, p, m);
                runtime_emit_ea(out, a); check_memory(!runtime_fixed_absolute(a), store, 4); mark_memory(store, 4);
                if (store) {
                    runtime_mov_reg_mem64(out, 13, 4, state_slot);                                             // r13 = State*
                    out.rex(13, 0, 13); out.b(0x8B); out.modrm(2, 13, 13); out.d(uint32_t(offsetof(RuntimeState, mxcsr)));  // r13d = state->mxcsr
                    out.rex(13, 0, 11); out.b(0x89); out.modrm(0, 13, 3);                                      // [operand] = r13d
                    if (runtime_fixed_absolute(a)) touch_static(a, 4);
                    else runtime_emit_page_protection(out, prot);                                             // r13 held the page the store tail needs
                    exit_dynamic_store(!runtime_fixed_absolute(a), true);
                } else {
                    out.rex(13, 0, 11); out.b(0x8B); out.modrm(0, 13, 3);                                      // r13d = [operand]
                    runtime_mov_reg_mem64(out, 11, 4, state_slot);                                             // r11 = State*, once the operand has been read
                    runtime_store_reg_mem32(out, 11, uint32_t(offsetof(RuntimeState, mxcsr)), 13);             // state->mxcsr = r13d
                }
            } else if (op2 == 0xBA) {
                // BT/BTS/BTR/BTC r/m32, imm8: only CF changes, and the host defines it, so it is merged into the old flags. The host
                // takes the bit index modulo 32 for a memory operand too, as the interpreter does. BTS, BTR and BTC write: both
                // PROT_R and PROT_W are checked first and a store into code leaves the block; BT only reads.
                bool memory = (m >> 6) != 3; RuntimeAddress a; const uint8_t group = uint8_t((m >> 3) & 7);
                if (memory) a = runtime_address(guest, p, m);
                const bool store = group != 4;
                const uint8_t rm = memory ? uint8_t(11) : runtime_reg(m & 7);
                if (memory) {
                    runtime_emit_ea(out, a);
                    check_memory(true, false, 4); if (store) check_memory(true, true, 4); mark_memory(store, 4);
                }
                out.b(0x9C);
                out.rex(0, 0, rm); out.b(0x0F); out.b(0xBA); out.modrm(memory ? 0 : 3, group, rm); out.b(runtime_u8(guest, p));
                runtime_emit_flags_merge(out, runtime_CF);
                if (memory && store) { runtime_emit_page_protection(out, prot); exit_dynamic_store(true, true); }  // the merge reused R13, the page the store tail needs
            } else if (op2 == 0x13 || op2 == 0x2E || op2 == 0x2F) {
                // MOVLPS m64, xmm (a store of the low 64 bits, memory only), UCOMISS and COMISS xmm, xmm/m32: the host sets ZF, PF and CF (unordered
                // included) and clears OF, SF and AF exactly as the interpreter does. The store checks PROT_W and leaves the block on a PROT_X page.
                RuntimeAddress a; bool memory = (m >> 6) != 3;
                const bool store = op2 == 0x13; const uint8_t size = runtime_sse_size(0, op2);
                if (memory) {
                    a = runtime_address(guest, p, m); runtime_emit_ea(out, a);
                    check_memory(!runtime_fixed_absolute(a), store, size); mark_memory(store, size);
                }
                runtime_sse(out, 0, op2, uint8_t((m >> 3) & 7), uint8_t(m & 7), memory);
                if (memory && store) {
                    if (runtime_fixed_absolute(a)) touch_static(a, size);
                    exit_dynamic_store(!runtime_fixed_absolute(a), true);
                }
            } else if (op2 == 0xBC || op2 == 0xBD) {
                // BSF and BSR r32, r/m32. The interpreter changes ZF alone (a zero source sets it and leaves the destination), while the host leaves CF, OF,
                // SF, AF and PF undefined and the destination undefined for a zero source. So the old flags are kept and only ZF is taken from the
                // host, and the old destination is put back by CMOVZ (it moves no flag) when the source was zero.
                RuntimeAddress a; bool memory = (m >> 6) != 3;
                const uint8_t dst = runtime_reg((m >> 3) & 7), src = memory ? 11 : runtime_reg(m & 7);
                if (memory) {
                    a = runtime_address(guest, p, m); runtime_emit_ea(out, a);
                    check_memory(!runtime_fixed_absolute(a), false, 4); mark_memory(false, 4);
                }
                out.b(0x9C);                                                                              // pushfq
                out.rex(13, 0, dst); out.b(0x8B); out.modrm(3, 13, dst);                                  // mov r13d, dst
                out.rex(dst, 0, src); out.b(0x0F); out.b(op2); out.modrm(memory ? 0 : 3, dst, memory ? 3 : src);  // bsf or bsr dst, src
                out.rex(dst, 0, 13); out.b(0x0F); out.b(0x44); out.modrm(3, dst, 13);                     // cmovz dst, r13d
                runtime_emit_flags_merge(out, runtime_ZF);
            } else if (op2 == 0xA3 || op2 == 0xAB) {
                // BT and BTS r/m32, r32: CF alone changes. A register operand takes the bit index modulo 32. A memory operand is first moved by the
                // signed index in whole dwords (floor(index / 32) * 4 bytes, as bt() in x86_cpu.h computes it, wrapping at 2^32), and the
                // dword at that address is read (PROT_R checked there) and tested by the register form, because the host's own memory form
                // would move the address by the index a second time. BTS also checks PROT_W before anything changes, sets the bit in a copy of
                // the dword (R14: the flag merge needs R13), stores it back and leaves the block when it lands on a PROT_X page.
                const bool set = op2 == 0xAB;
                bool memory = (m >> 6) != 3; RuntimeAddress a; if (memory) a = runtime_address(guest, p, m);
                const uint8_t index = runtime_reg((m >> 3) & 7), value = set ? uint8_t(14) : uint8_t(13);
                if (memory) {
                    runtime_emit_ea(out, a, false);                                                       // r11 = the guest address
                    out.b(0x9C); out.rex(13, 0, index); out.b(0x8B); out.modrm(3, 13, index);            // pushfq; mov r13d, index
                    out.b(0x41); out.b(0xC1); out.b(0xFD); out.b(5);                                      // sar r13d, 5
                    out.rex(11, 13, 11); out.b(0x8D); out.modrm(0, 11, 4); out.b(0xAB);                   // lea r11d, [r11 + r13*4]
                    out.b(0x9D);                                                                          // popfq
                    out.rex(11, 11, 12, true); out.b(0x8D); out.modrm(0, 11, 4); out.b(0x1C);             // r11 = r12 + r11
                    check_memory(true, false, 4); if (set) check_memory(true, true, 4); mark_memory(set, 4);
                    out.rex(value, 0, 11); out.b(0x8B); out.modrm(0, value, 3);                           // mov r13d (r14d for BTS), [r11]
                }
                const uint8_t target = memory ? value : runtime_reg(m & 7);
                out.b(0x9C);
                out.rex(index, 0, target); out.b(0x0F); out.b(op2); out.modrm(3, index, target);          // bt or bts target, index
                runtime_emit_flags_merge(out, runtime_CF);
                if (memory && set) {
                    out.rex(value, 0, 11); out.b(0x89); out.modrm(0, value, 3);                           // mov [r11], r14d: no flag moves
                    runtime_emit_page_protection(out, prot); exit_dynamic_store(true, true);              // the merge reused R13, the page the store tail needs
                }
            } else {
                RuntimeAddress a; bool memory = (m >> 6) != 3;
                uint8_t dst = runtime_reg((m >> 3) & 7), src = memory ? 11 : runtime_reg(m & 7);
                bool high_byte = !memory && (op2 == 0xB6 || op2 == 0xBE) && (m & 7) >= 4;
                if (memory) {
                    a = runtime_address(guest, p, m); runtime_emit_ea(out, a);
                    check_memory(!runtime_fixed_absolute(a), false, (op2 == 0xb6 || op2 == 0xbe) ? 1 : 2);
                    mark_memory(false, (op2 == 0xb6 || op2 == 0xbe) ? 1 : 2);
                }
                if (high_byte) {
                    uint8_t source = runtime_reg((m & 7) - 4);
                    out.b(0x9C); out.rex(11, 0, source); out.b(0x8B); out.modrm(3, 11, source);
                    out.b(0x41); out.b(0xC1); out.b(0xEB); out.b(8); out.b(0x9D);
                    src = 11;
                }
                if (!memory && !high_byte && (op2 == 0xB6 || op2 == 0xBE) && src >= 4 && src < 8 && dst < 8) out.b(0x40);
                out.rex(dst, 0, src); out.b(0x0F); out.b(op2); out.modrm(memory ? 0 : 3, dst, memory || high_byte ? 3 : src);
            }
        } else if (op <= 0x3C && (op & 7) == 4) {
            // ADD/OR/ADC/SBB/AND/SUB/XOR/CMP AL, imm8 as the group-80 form on host RAX (AL needs no REX).
            const uint8_t group = uint8_t(op >> 3);
            out.b(0x80); out.modrm(3, group, runtime_reg(0)); out.b(runtime_u8(guest, p));
            if (group == 1 || group == 4 || group == 6) {  // OR/AND/XOR clear AF in the interpreter; the host leaves it undefined
                out.b(0x9C); out.b(0x41); out.b(0x5B); out.b(0x41); out.b(0x81); out.b(0xE3); out.d(~uint32_t(0x10)); out.b(0x41); out.b(0x53); out.b(0x9D);
            }
        } else if (op == 0x9C) {
            // PUSHFD pushes (EFLAGS & 0x200CD7) | 2: the modeled guest flags (CF, PF, AF, ZF, SF, DF, OF, ID) and bit 1, the same mask the interpreter
            // applies and the block epilogue stores. The host's IF and system bits are not the guest's. The stack slot is checked first, so a fault leaves ESP alone. The masking changes the flags,
            // so R14 keeps the originals and puts them back before the store.
            runtime_emit_guest_stack_check(out, prot, true, -4, guest_pc + uint32_t(begin), state_slot, fallback_jumps);
            out.b(0x9C); out.b(0x41); out.b(0x5D);                                      // pushfq; pop r13
            runtime_mov_reg_reg(out, 14, 13);                                           // mov r14, r13
            runtime_and_imm32(out, 13, 0x00200CD7u);
            out.rex(0, 0, 13); out.b(0x81); out.modrm(3, 1, 13); out.d(2);              // or r13d, 2
            out.b(0x41); out.b(0x56); out.b(0x9D);                                      // push r14; popfq
            runtime_emit_guest_stack_adjust(out, true); runtime_emit_guest_stack_address(out);
            out.rex(13, 0, 11); out.b(0x89); out.modrm(0, 13, 3);                       // [esp] = r13d
        } else if (op == 0x90 || op == 0x9B) {
            // NOP and FWAIT (the interpreter is synchronous, so x86_cpu.h does nothing for it either): nothing to emit.
        } else if (op >= 0x91 && op <= 0x97) {
            // XCHG eAX, r32 swaps the two registers and leaves the flags alone. XCHG EAX, ESP and XCHG EAX, EBP are the same swap: the guest
            // stack pointer is host RDI and the guest EBP is host R8. A 32-bit operation clears the upper halves of both host registers.
            const uint8_t reg = runtime_reg(op & 7); out.rex(0, 0, reg); out.b(uint8_t(0x90 + (reg & 7)));
        } else if (op == 0x98 || op == 0x99) {
            out.b(op);  // CWDE (sign-extends AX into EAX) and CDQ (EAX into EDX) leave the flags alone, as the interpreter does
        } else if (op == 0xFC || op == 0x9E || op == 0x9F) {
            // CLD clears DF and nothing else. SAHF takes SF, ZF, AF, PF and CF from AH and keeps every other flag, which is the interpreter's (EFLAGS & ~0xD5) | (AH & 0xD5) | 2
            // on the host's own flags. LAHF puts SF, ZF, AF, PF and CF in AH, as the interpreter's (EFLAGS & 0xD5) does, but the host also sets AH bit 1 (the reserved
            // bit that always reads as one), which the interpreter leaves clear: it is cleared again behind a pushfq and popfq, as AND changes flags.
            out.b(op);
            if (op == 0x9F) { out.b(0x9C); out.b(0x80); out.b(0xE4); out.b(0xFD); out.b(0x9D); }  // pushfq; and ah, 0xFD; popfq
        } else if (op == 0xD7) {
            // XLATB: AL = [EBX + AL], with the upper 24 bits of EAX kept. The address wraps at 2^32 (a 32-bit LEA) and is always
            // checked for PROT_R at run time. Guest EBX is host RSI and guest AL host AL; MOVZX and LEA move no flag.
            out.rex(11, 0, 0); out.b(0x0F); out.b(0xB6); out.modrm(3, 11, 0);                                   // movzx r11d, al
            out.rex(11, 11, 6); out.b(0x8D); out.modrm(0, 11, 4); out.b(uint8_t(((11 & 7) << 3) | (6 & 7)));   // lea r11d, [rsi + r11]
            out.rex(11, 11, 12, true); out.b(0x8D); out.modrm(0, 11, 4); out.b(0x1C);                           // r11 = r12 + r11
            check_memory(true, false, 1); mark_memory(false, 1);
            out.rex(0, 0, 11); out.b(0x8A); out.modrm(0, 0, 3);                                                 // mov al, [r11]
        } else if (op == 0xA8 || op == 0xA9) {
            // TEST AL, imm8 and TEST EAX, imm32 on host AL and EAX. The host leaves AF undefined and the interpreter's alu() clears it.
            out.b(op); if (op == 0xA8) out.b(runtime_u8(guest, p)); else out.d(runtime_u32(guest, p));
            out.b(0x9C); out.b(0x41); out.b(0x5B); out.b(0x41); out.b(0x81); out.b(0xE3); out.d(~uint32_t(0x10)); out.b(0x41); out.b(0x53); out.b(0x9D);
        } else if (op <= 0x3D && (op & 7) == 5) {
            // ADD/OR/ADC/SBB/AND/SUB/XOR/CMP eAX, imm32 as the group-81 form on EAX.
            const uint8_t group = uint8_t(op >> 3), eax = runtime_reg(0);
            out.rex(0, 0, eax); out.b(0x81); out.modrm(3, group, eax); out.d(runtime_u32(guest, p));
            if (group == 1 || group == 4 || group == 6) {
                out.b(0x9C); out.b(0x41); out.b(0x5B); out.b(0x41); out.b(0x81); out.b(0xE3); out.d(~uint32_t(0x10)); out.b(0x41); out.b(0x53); out.b(0x9D);
            }
        } else if (op >= 0xA0 && op <= 0xA3) {
            // MOV AL/eAX, [moffs32] / MOV [moffs32], AL/eAX: the ModRM disp32 form, mod 00 rm 101. AL is host AL, and a byte
            // store changes nothing but that byte.
            RuntimeAddress a; a.modrm = 0x05; a.absolute = true; a.displacement = runtime_u32(guest, p);
            const uint8_t eax = runtime_reg(0), size = (op & 1) ? uint8_t(4) : uint8_t(1);
            runtime_emit_ea(out, a); check_memory(!runtime_fixed_absolute(a), op >= 0xA2, size); mark_memory(op >= 0xA2, size);
            out.rex(eax, 0, 11); out.b(op == 0xA1 ? 0x8B : op == 0xA0 ? 0x8A : op == 0xA3 ? 0x89 : 0x88); out.modrm(0, eax, 3);
            if (op >= 0xA2) {
                if (runtime_fixed_absolute(a)) touch_static(a, size);
                exit_dynamic_store(!runtime_fixed_absolute(a), true);
            }
        } else if (op == 0x88 || op == 0x8A) {
            // MOV r/m8, r8 / MOV r8, r/m8; AH..BH go through emit_byte_modrm, which keeps the flags and the upper 24 bits.
            uint8_t m = runtime_u8(guest, p); bool memory = (m >> 6) != 3;
            RuntimeAddress a; if (memory) a = runtime_address(guest, p, m);
            if (memory) {
                runtime_emit_ea(out, a); check_memory(!runtime_fixed_absolute(a), op == 0x88, 1); mark_memory(op == 0x88, 1);
            }
            // REX unless every operand is natively encodable: host regs 4-7 mean SPL..DIL with it, not AH..BH; guest BL lives in host RSI.
            emit_byte_modrm(op, m, memory, op == 0x88, op == 0x8A, op == 0x8A, op == 0x88);
            if (memory && op == 0x88) {
                if (runtime_fixed_absolute(a)) touch_static(a, 1);
                else if (((m >> 3) & 7) >= 4) runtime_emit_page_protection(out, prot);  // staging a high byte reused R13, the page the store tail needs
                exit_dynamic_store(!runtime_fixed_absolute(a), true);
            }
        } else if (op == 0xC6) {
            // MOV r/m8, imm8 (group 0 only; the decoder rejects the other groups). AH, CH and DH are the host's own, BH is
            // stored into RSI's second byte on the stack.
            uint8_t m = runtime_u8(guest, p); bool memory = (m >> 6) != 3;
            RuntimeAddress a; if (memory) a = runtime_address(guest, p, m);
            uint8_t rm = memory ? 11 : runtime_reg(m & 7);
            if (memory) {
                runtime_emit_ea(out, a); check_memory(!runtime_fixed_absolute(a), true, 1); mark_memory(true, 1);
            }
            if (!memory && (m & 7) == 7) { static const uint8_t mov_imm8[] = {0xC6}; runtime_high_in_memory(out, runtime_byte_parent(7), mov_imm8, 1, true, runtime_u8(guest, p)); }
            else if (!memory && (m & 7) >= 4) { out.b(0xC6); out.modrm(3, 0, uint8_t(m & 7)); out.b(runtime_u8(guest, p)); }
            else { out.b(uint8_t(0x40 | (rm >> 3))); out.b(0xC6); out.modrm(memory ? 0 : 3, 0, rm); out.b(runtime_u8(guest, p)); }
            if (memory) {
                if (runtime_fixed_absolute(a)) touch_static(a, 1);
                exit_dynamic_store(!runtime_fixed_absolute(a), true);
            }
        } else if (op == 0xC7) {
            // MOV r/m32, imm32 (group 0 only; the decoder rejects the other groups).
            uint8_t m = runtime_u8(guest, p); bool memory = (m >> 6) != 3;
            RuntimeAddress a; if (memory) a = runtime_address(guest, p, m);
            uint8_t rm = memory ? 11 : runtime_reg(m & 7);
            if (memory) {
                runtime_emit_ea(out, a); check_memory(!runtime_fixed_absolute(a), true, 4); mark_memory(true, 4);
            }
            out.rex(0, 0, rm); out.b(0xC7); out.modrm(memory ? 0 : 3, 0, rm); out.d(runtime_u32(guest, p));
            if (memory) {
                if (runtime_fixed_absolute(a)) touch_static(a, 4);
                exit_dynamic_store(!runtime_fixed_absolute(a), true);
            }
        } else if (op == 0x86) {
            // XCHG r/m8, r8. The memory check is a write check, so a read-only page falls back before either operand
            // changes, and AH..BH are staged by emit_byte_modrm (flags untouched, as XCHG leaves them).
            uint8_t m = runtime_u8(guest, p); bool memory = (m >> 6) != 3;
            RuntimeAddress a; if (memory) a = runtime_address(guest, p, m);
            if (memory) {
                runtime_emit_ea(out, a); check_memory(!runtime_fixed_absolute(a), true, 1); mark_memory(true, 1);
            }
            emit_byte_modrm(0x86, m, memory, true, true, true, true);
            if (memory) {
                if (runtime_fixed_absolute(a)) touch_static(a, 1);
                else if (((m >> 3) & 7) >= 4) runtime_emit_page_protection(out, prot);  // staging a high byte reused R13, the page the store tail needs
                exit_dynamic_store(!runtime_fixed_absolute(a), true);
            }
        } else if (op == 0x87) {
            // XCHG r/m32, r32 leaves every flag alone. A memory operand is read and written, so PROT_R and PROT_W are both checked before either
            // operand changes, even at a fixed address, and a store into a PROT_X page moves its generation and leaves the block.
            uint8_t m = runtime_u8(guest, p); bool memory = (m >> 6) != 3;
            RuntimeAddress a; if (memory) a = runtime_address(guest, p, m);
            const uint8_t reg = runtime_reg((m >> 3) & 7), rm = memory ? uint8_t(11) : runtime_reg(m & 7);
            if (memory) {
                runtime_emit_ea(out, a);
                check_memory(true, false, 4); check_memory(true, true, 4); mark_memory(true, 4);
            }
            out.rex(reg, 0, rm); out.b(0x87); out.modrm(memory ? 0 : 3, reg, rm);
            if (memory) exit_dynamic_store(true, true);
        } else if (op <= 0x30 && !(op & 7)) {
            // ADD/OR/ADC/SBB/AND/SUB/XOR r/m8, r8: a read-modify-write of the destination, so a memory operand is checked for
            // PROT_R and PROT_W at run time, even at a fixed address (nothing has moved if either fails). AH..BH are staged by
            // emit_byte_modrm, and a high-byte source reused R13, the page the store tail needs. The host leaves AF undefined
            // where OR/AND/XOR clear it.
            uint8_t m = runtime_u8(guest, p); bool memory = (m >> 6) != 3;
            RuntimeAddress a; if (memory) a = runtime_address(guest, p, m);
            if (memory) {
                runtime_emit_ea(out, a);
                check_memory(true, false, 1); check_memory(true, true, 1); mark_memory(true, 1);
            }
            emit_byte_modrm(op, m, memory, true, false, true, true);
            if (memory && ((m >> 3) & 7) >= 4) runtime_emit_page_protection(out, prot);  // before AF clearing reuses R11
            if (op == 0x08 || op == 0x20 || op == 0x30) runtime_emit_clear_af(out);
            if (memory) exit_dynamic_store(true, true);
        } else if (op == 0x38 || op == 0x3A || op == 0x32 || op == 0x1A || op == 0x2A || op == 0x0A || op == 0x02 || op == 0x12 || op == 0x22) {
            // CMP r/m8, r8 / CMP r8, r/m8, XOR r8, r/m8, SBB r8, r/m8, SUB r8, r/m8, OR r8, r/m8, ADD r8, r/m8, ADC r8, r/m8 and AND r8, r/m8;
            // AH..BH are staged by emit_byte_modrm, and ADC and SBB take the carry from the host flags, which hold the guest's.
            uint8_t m = runtime_u8(guest, p); bool memory = (m >> 6) != 3;
            RuntimeAddress a; if (memory) a = runtime_address(guest, p, m);
            if (memory) {
                runtime_emit_ea(out, a); check_memory(!runtime_fixed_absolute(a), false, 1); mark_memory(false, 1);
            }
            emit_byte_modrm(op, m, memory, true, op != 0x38 && op != 0x3A, true, false);
            if (op == 0x32 || op == 0x0A || op == 0x22) { // XOR, OR and AND leave AF clear in the interpreter; the host op leaves it undefined
                out.b(0x9C); out.b(0x41); out.b(0x5B); out.b(0x41); out.b(0x81); out.b(0xE3); out.d(~uint32_t(0x10)); out.b(0x41); out.b(0x53); out.b(0x9D);
            }
        } else if (op == 0x8B || op == 0x89 || op == 0x8D ||
                   (op <= 0x3B && (op & 7) == 1) ||
                   (op <= 0x3B && (op & 7) == 3) || op == 0x84 || op == 0x85) {
            uint8_t m = runtime_u8(guest, p); bool memory = (m >> 6) != 3;
            RuntimeAddress a; if (memory) a = runtime_address(guest, p, m);
            uint8_t regfield = uint8_t((m >> 3) & 7), rmfield = uint8_t(m & 7);
            if (op == 0x8D) {
                if (!memory) throw std::runtime_error("lea register operand");
                runtime_emit_ea(out, a, false);
                uint8_t dst = runtime_reg(regfield); out.rex(dst, 0, 11); out.b(0x8B); out.modrm(3, dst, 3);
            } else if (op == 0x8B || op == 0x89) {
                uint8_t reg = runtime_reg(regfield), rm = memory ? 11 : runtime_reg(rmfield);
                if (memory) {
                    runtime_emit_ea(out, a); check_memory(!runtime_fixed_absolute(a), op == 0x89, 4); mark_memory(op == 0x89, 4);
                }
                out.rex(reg, 0, rm);
                out.b(op); out.modrm(memory ? 0 : 3, reg, rm);
                if (memory && op == 0x89) {
                    if (runtime_fixed_absolute(a)) touch_static(a, 4);
                    exit_dynamic_store(!runtime_fixed_absolute(a), true);
                }
            } else if (op == 0x84 || op == 0x85) {
                uint8_t rm = memory ? 11 : runtime_reg(rmfield), reg = runtime_reg(regfield);
                if (memory) {
                    runtime_emit_ea(out, a); check_memory(!runtime_fixed_absolute(a), false, op == 0x84 ? 1 : 4); mark_memory(false, op == 0x84 ? 1 : 4);
                }
                if (op == 0x84) emit_byte_modrm(0x84, m, memory, true, false, true, false);  // byte form: REX so host RSI is SIL, AH..BH staged
                else { out.rex(reg, 0, rm); out.b(op); out.modrm(memory ? 0 : 3, reg, rm); }
                out.b(0x9C); out.b(0x41); out.b(0x5B); out.b(0x41); out.b(0x81); out.b(0xE3); out.d(~uint32_t(0x10)); out.b(0x41); out.b(0x53); out.b(0x9D);
            } else {
                uint8_t base = uint8_t(op & 0xFC);
                uint8_t reg = runtime_reg(regfield), rm = memory ? 11 : runtime_reg(rmfield);
                if (memory) {
                    runtime_emit_ea(out, a); check_memory(!runtime_fixed_absolute(a), (op & 7) == 1 && op != 0x39, 4); mark_memory((op & 7) == 1 && op != 0x39, 4);
                }
                uint8_t native_op = op;
                out.rex(reg, 0, rm);
                out.b(native_op); out.modrm(memory ? 0 : 3, reg, rm);
                if (base == 0x08 || base == 0x20 || base == 0x30) {  // AND/OR/XOR clear AF before a store exit saves flags
                    out.b(0x9C); out.b(0x41); out.b(0x5B); out.b(0x41); out.b(0x81); out.b(0xE3); out.d(~uint32_t(0x10)); out.b(0x41); out.b(0x53); out.b(0x9D);
                }
                if (memory && (op & 7) == 1 && op != 0x39) {
                    if (runtime_fixed_absolute(a)) touch_static(a, 4);
                    exit_dynamic_store(!runtime_fixed_absolute(a), true);
                }
            }
        } else if (op == 0x80 || op == 0x81 || op == 0x83 || op == 0xF6 || op == 0xF7 || op == 0xFE || op == 0xFF) {
            uint8_t m = runtime_u8(guest, p), group = uint8_t((m >> 3) & 7); bool memory = (m >> 6) != 3;
            RuntimeAddress a; if (memory) a = runtime_address(guest, p, m);
            if (op == 0xFF && group == 6 && memory) {
                emit_push_memory(a, false);  // only /2 and /4 are indirect control transfers
            } else if (op == 0xFF && (group == 2 || group == 4 || group == 6)) {
                // CALL/JMP r/m32 read the target before ESP moves (so [esp+disp] uses the old ESP), and the stack slot of a CALL
                // is checked first: an unreadable source or an unwritable stack leaves ESP and every register to the interpreter.
                if (group == 2 || group == 6) runtime_emit_guest_stack_check(out, prot, true, -4, guest_pc + uint32_t(begin), state_slot, fallback_jumps);
                if (memory) {
                    runtime_emit_ea(out, a); check_memory(!runtime_fixed_absolute(a), false, 4); mark_memory(false, 4);
                    out.rex(13, 0, 11); out.b(0x8B); out.modrm(0, 13, 3);
                }
                else { uint8_t src = runtime_reg(m & 7); out.rex(13, 0, src); out.b(0x8B); out.modrm(3, 13, src); }
                if (group == 6) { runtime_emit_guest_stack_adjust(out, true); runtime_emit_guest_stack_address(out); out.rex(13, 0, 11); out.b(0x89); out.modrm(0, 13, 3); }
                else if (group == 4) { out.rex(11, 0, 13); out.b(0x8B); out.modrm(3, 11, 13); branch_terminated = true; break; }
                else {
                    uint32_t return_eip = guest_pc + uint32_t(p);
                    runtime_emit_guest_stack_adjust(out, true); runtime_emit_guest_stack_address(out);
                    out.rex(0, 0, 11); out.b(0xC7); out.modrm(0, 0, 3); out.d(return_eip);
                    runtime_emit_call_store_generation(out, prot, generation);  // a return address stored into a PROT_X page retires its code
                    out.rex(11, 0, 13); out.b(0x8B); out.modrm(3, 11, 13); branch_terminated = true; break;
                }
            } else if ((op == 0xF7 || op == 0xF6) && (group == 4 || group == 5)) {
                // MUL/IMUL r/m32 and r/m8: PROT_R is checked before the multiply, and only CF and OF change (runtime_emit_mul).
                const bool byte = op == 0xF6;
                if (memory) {
                    runtime_emit_ea(out, a); check_memory(!runtime_fixed_absolute(a), false, byte ? 1 : 4); mark_memory(false, byte ? 1 : 4);
                    runtime_emit_mul(out, op, group, 11, true);
                } else if (byte && (m & 7) == 7) {  // BH: copied into R14 first, as R13 and R11 are the merge's scratch
                    runtime_extract_high(out, runtime_byte_parent(7), 14);
                    runtime_emit_mul(out, op, group, 14, false);
                } else if (byte && (m & 7) >= 4) runtime_emit_mul(out, op, group, uint8_t(m & 7), false, true);  // AH, CH, DH
                else runtime_emit_mul(out, op, group, runtime_reg(m & 7), false);
            } else if (op == 0xF7 && (group == 6 || group == 7)) {
                // DIV and IDIV r/m32: the divisor and quotient check runs before the native division (runtime_emit_div32, runtime_emit_idiv32).
                if (memory) {
                    runtime_emit_ea(out, a); check_memory(!runtime_fixed_absolute(a), false, 4); mark_memory(false, 4);
                }
                if (group == 6) runtime_emit_div32(out, memory ? uint8_t(11) : runtime_reg(m & 7), memory, guest_pc + uint32_t(begin), state_slot, fallback_jumps);
                else runtime_emit_idiv32(out, memory ? uint8_t(11) : runtime_reg(m & 7), memory, guest_pc + uint32_t(begin), state_slot, fallback_jumps);
            } else {
            uint8_t rm = memory ? 11 : runtime_reg(m & 7);
            bool memory_write = (op == 0x80 || op == 0x81 || op == 0x83) ? group != 7 :
                (op == 0xf6 || op == 0xf7) ? (group == 2 || group == 3) :
                (op == 0xfe || op == 0xff) && group < 2;
            if (memory) {
                runtime_emit_ea(out, a); check_memory(!runtime_fixed_absolute(a), memory_write, (op == 0x80 || op == 0xf6 || op == 0xfe) ? 1 : 4);
            }
            const bool byte_op = op == 0x80 || op == 0xf6 || op == 0xfe;
            const bool high = !memory && byte_op && (m & 7) >= 4;
            // AH, CH and DH are the host's own and take no REX. BH is copied into R13 first and written back after the
            // operation (before the flags are touched again, neither step changes one).
            if (high && (m & 7) == 7) { rm = 13; runtime_extract_high(out, runtime_byte_parent(7), rm); }
            if (!memory && byte_op && rm == 6) out.b(0x40); // guest BL lives in host RSI: REX selects SIL, not DH
            const uint8_t host_group = (op == 0xF6 || op == 0xF7) && group == 1 ? uint8_t(0) : group;  // F6/F7 /1 is the same TEST as /0
            if (high && (m & 7) < 7) { out.b(op); out.modrm(3, host_group, uint8_t(m & 7)); }
            else { out.rex(0, 0, rm); out.b(op); out.modrm(memory ? 0 : 3, host_group, rm); }
            if (op == 0x81 || (op == 0xF7 && group <= 1)) out.d(runtime_u32(guest, p));
            else if (op == 0x80 || op == 0x83 || (op == 0xF6 && group <= 1)) out.b(runtime_u8(guest, p));
            if (high && (m & 7) == 7 && memory_write) runtime_insert_high(out, runtime_byte_parent(7), rm);
            if (((op == 0x80 || op == 0x81 || op == 0x83) && (group == 1 || group == 4 || group == 6)) ||
                ((op == 0xF6 || op == 0xF7) && group <= 1)) {  // OR/AND/XOR/TEST clear AF before a store exit
                out.b(0x9C); out.b(0x41); out.b(0x5B); out.b(0x41); out.b(0x81); out.b(0xE3); out.d(~uint32_t(0x10)); out.b(0x41); out.b(0x53); out.b(0x9D);
            }
            if (memory && memory_write) {
                if (runtime_fixed_absolute(a)) touch_static(a, (op == 0x80 || op == 0xf6 || op == 0xfe) ? 1 : 4);
                exit_dynamic_store(!runtime_fixed_absolute(a), true);
            }
            }
        } else if (op == 0x69 || op == 0x6B) {
            // IMUL r32, r/m32, imm32 or imm8, emitted as the host imm32 form (the sign-extended imm8 is the same value).
            uint8_t m = runtime_u8(guest, p); bool memory = (m >> 6) != 3;
            RuntimeAddress a; if (memory) a = runtime_address(guest, p, m);
            uint8_t dst = runtime_reg((m >> 3) & 7), src = memory ? 11 : runtime_reg(m & 7);
            if (memory) {
                runtime_emit_ea(out, a); check_memory(!runtime_fixed_absolute(a), false, 4); mark_memory(false, 4);
            }
            const uint32_t imm = op == 0x69 ? runtime_u32(guest, p) : uint32_t(int32_t(int8_t(runtime_u8(guest, p))));
            out.rex(dst, 0, src); out.b(0x69); out.modrm(memory ? 0 : 3, dst, memory ? 3 : src); out.d(imm);
            runtime_emit_imul_flags(out, dst);
        } else if (op == 0xD1 && p < guest.size() && runtime_is_shift1((guest[p] >> 3) & 7)) {
            // SHL/SHR/SAR r/m32, 1 with the interpreter's flags (runtime_emit_shift1). A memory operand is read and
            // written, so PROT_R and PROT_W are both checked before the shift, and a store into code leaves the block.
            uint8_t m = runtime_u8(guest, p), group = (m >> 3) & 7; bool memory = (m >> 6) != 3;
            RuntimeAddress a; if (memory) a = runtime_address(guest, p, m);
            uint8_t rm = memory ? 11 : runtime_reg(m & 7);
            if (memory) {
                runtime_emit_ea(out, a);
                check_memory(!runtime_fixed_absolute(a), false, 4); check_memory(!runtime_fixed_absolute(a), true, 4);
                mark_memory(true, 4);
            }
            runtime_emit_shift1(out, group, rm, memory);
            if (memory) {
                if (runtime_fixed_absolute(a)) touch_static(a, 4);
                else runtime_emit_page_protection(out, prot);  // the shift reused R13, the page the store tail needs
                exit_dynamic_store(!runtime_fixed_absolute(a), true);
            }
        } else if (op == 0xD1 || op == 0xD3) {  // C1 has its own branch above
            uint8_t m = runtime_u8(guest, p), group = (m >> 3) & 7, r = runtime_reg(m & 7);
            out.rex(0, 0, r); out.b(op); out.modrm(3, group, r);
        } else if (op >= 0x70 && op <= 0x7F) {
            int8_t rel = int8_t(runtime_u8(guest, p));
            uint32_t target = guest_pc + uint32_t(p) + uint32_t(int32_t(rel));
            uint32_t fallthrough = guest_pc + uint32_t(p);
            out.b(0x0F); out.b(uint8_t(0x80 | (op & 0x0F))); size_t branch = out.bytes.size(); out.d(0);
            runtime_mov_imm(out, 11, fallthrough); out.b(0xE9); size_t skip = out.bytes.size(); out.d(0);
            size_t taken = out.bytes.size(); runtime_mov_imm(out, 11, target); size_t end = out.bytes.size();
            out.patch32(branch, int32_t(taken - (branch + 4))); out.patch32(skip, int32_t(end - (skip + 4)));
            branch_terminated = true;
            break;
        } else if (op == 0xE3) {
            // JECXZ rel8: taken when ECX is zero. The 67 prefix makes the host test ECX (not RCX) and, like the jump, it leaves every flag alone.
            int32_t rel = int32_t(int8_t(runtime_u8(guest, p)));
            const uint32_t fallthrough = guest_pc + uint32_t(p);
            out.b(0x67); out.b(0xE3); out.b(8);                                         // jecxz: over the fall-through path below (6 + 2 bytes)
            runtime_mov_imm(out, 11, fallthrough); out.b(0xEB); out.b(6);               // fall through, then over the taken mov
            runtime_mov_imm(out, 11, fallthrough + uint32_t(rel));
            branch_terminated = true;
            break;
        } else if (op == 0xE2) {
            // LOOP rel8: ECX - 1 without touching a flag (LEA), then the branch when it is not zero (JRCXZ leaves the flags alone
            // too, and the 32-bit LEA zeroes the upper half of RCX, so RCX is zero exactly when ECX is).
            int32_t rel = int32_t(int8_t(runtime_u8(guest, p)));
            const uint32_t fallthrough = guest_pc + uint32_t(p);
            out.b(0x8D); out.modrm(1, 1, 1); out.b(0xFF);                              // lea ecx, [rcx - 1]
            out.b(0xE3); out.b(8);                                                     // jrcxz: skip the taken path below (6 + 2 bytes)
            runtime_mov_imm(out, 11, fallthrough + uint32_t(rel)); out.b(0xEB); out.b(6);  // taken: target, then over the next mov
            runtime_mov_imm(out, 11, fallthrough);
            branch_terminated = true;
            break;
        } else if (op == 0xEB || op == 0xE9) {
            int32_t rel = op == 0xEB ? int32_t(int8_t(runtime_u8(guest, p))) : int32_t(runtime_u32(guest, p));
            runtime_mov_imm(out, 11, guest_pc + uint32_t(p) + uint32_t(rel));
            branch_terminated = true;
            break;
        } else throw std::runtime_error("unsupported DBT opcode");
        if (p <= begin) throw std::runtime_error("DBT decoder made no progress");
    }
    if (!branch_terminated) runtime_mov_imm(out, 11, guest_pc + uint32_t(p));
    const size_t epilogue = out.bytes.size();
    for (size_t jump : fallback_jumps)
        out.patch32(jump, int32_t(epilogue - (jump + 4)));
    for (size_t jump : exit_jumps)
        out.patch32(jump, int32_t(epilogue - (jump + 4)));
#if defined(_WIN32)
    uint8_t eip_slot = 32;
#else
    uint8_t eip_slot = uses_xmm ? 32 : 0;
#endif
    out.b(0x44); out.b(0x89); out.b(0x5C); out.b(0x24); out.b(eip_slot);
    out.b(0x4C); out.b(0x8B); out.b(0x5C); out.b(0x24); out.b(state_slot);
    for (unsigned i = 0; i != 8; ++i) runtime_store_reg_mem(out, 11, i * 4, runtime_reg(i));
    for (unsigned i = 0; i != 8; ++i)
        if (xmm_mask & (1u << i)) runtime_store_xmm_mem(out, 11, 48 + i * 16, uint8_t(i));
    out.b(0x9C); out.b(0x58); out.b(0x25); out.d(0x00200CD7); runtime_store_reg_mem(out, 11, 36, 0);
    out.b(0xFC); out.b(0x8B); out.b(0x44); out.b(0x24); out.b(eip_slot); runtime_store_reg_mem(out, 11, 32, 0);
    if (xmm_mask & 0x40) runtime_load_xmm_mem(out, 6, 4, 0);
    if (xmm_mask & 0x80) runtime_load_xmm_mem(out, 7, 4, 16);
#if defined(_WIN32)
    out.b(0x41); out.b(0x8B); out.b(0x43); out.b(32); // mov eax, [r11 + 32]
    out.b(0x48); out.b(0x83); out.b(0xC4); out.b(0x38); // add rsp, 56
    out.b(0x41); out.b(0x5F); out.b(0x41); out.b(0x5E); out.b(0x41); out.b(0x5D); out.b(0x41); out.b(0x5C);
    out.b(0x5F); out.b(0x5E); out.b(0xC3); // pop rdi; pop rsi; ret
#else
    out.b(0x48); out.b(0x83); out.b(0xC4); out.b(uses_xmm ? 56 : 8);
    if (prot) { out.b(0x41); out.b(0x5F); }
    out.b(0x41); out.b(0x5E); out.b(0x41); out.b(0x5D); out.b(0x41); out.b(0x5C); out.b(0x5F);
    out.b(0x8B); out.b(0x47); out.b(32); out.b(0xC3);
#endif
    return out.bytes;
}
} // namespace x86::dbt
