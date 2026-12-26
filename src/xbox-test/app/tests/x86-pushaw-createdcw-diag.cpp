// SPDX-License-Identifier: GPL-3.0-or-later
// Off-device checks for 66-prefixed PUSHAW/POPAW (frame layout, SP slot, upper GPR halves, fault atomicity),
// the display-only CreateDCW route, MSVC 0xE06D7363 ThrowInfo decoding in the first-chance trace, and the
// wall_ms= field on PE32 heartbeat lines. Interpreter only (DBT off), so each register and stack move is the
// instruction's own.
#include <chrono>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <string>
#include <vector>
#include "../host/x86/x86_guest.h"
#include "../host/x86/x86_gdi_advapi_ws2.h"
using namespace x86;

static int checks = 0, failures = 0;
#define EXPECT(c, msg) do { ++checks; if (!(c)) { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, msg); } } while (0)

using Bytes = std::vector<uint8_t>;

struct Machine {
    Memory mem; ThunkTable thunks; Cpu cpu{mem, thunks};
    static constexpr uint32_t CODE = 0x10000, DATA = 0x20000, STACK = 0x30000, TOP = STACK + 4096 - 16;
    Machine() {
        cpu.dbt_enabled = false; thunks.base = 0x7FFE0000; map_thunk_page(mem, thunks);
        mem.map(CODE, 4096, PROT_R | PROT_W); mem.map(DATA, 4096, PROT_R | PROT_W); mem.map(STACK, 4096, PROT_R | PROT_W);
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
    // True when the run stops on the ud2 at CODE+stop.
    bool stopped_at(uint32_t stop) {
        try { cpu.run(0); } catch (const Fault& f) { return f.kind == FaultKind::InvalidOpcode && f.eip == CODE + stop; }
        return false;
    }
    // True when the run ends in a fault of kind k.
    bool faulted(FaultKind k) {
        try { cpu.run(0); } catch (const Fault& f) { return f.kind == k; }
        return false;
    }
};

static void set_gprs(Cpu& c) {
    c.reg[EAX] = 0x12342222u; c.reg[ECX] = 0x43214444u; c.reg[EDX] = 0x55556666u; c.reg[EBX] = 0x66668888u;
    c.reg[EBP] = 0x7777AAAAu; c.reg[ESI] = 0x8888CCCCu; c.reg[EDI] = 0x9999EEEEu;
}
static void fill(Memory& mem, uint32_t base, uint32_t n, uint8_t v) { for (uint32_t i = 0; i < n; ++i) mem.w8(base + i, v); }
static bool all_eq(Memory& mem, uint32_t base, uint32_t n, uint8_t v) {
    for (uint32_t i = 0; i < n; ++i) if (mem.r8(base + i) != v) return false;
    return true;
}

static void test_pushaw_popaw() {
    const uint32_t esp0 = Machine::TOP, frame = esp0 - 16;

    // PUSHAW: DI SI BP SP BX DX CX AX from low to high, ESP down by 16, GPRs untouched.
    {
        Machine m;
        set_gprs(m.cpu);
        m.load({0x66, 0x60}, esp0);
        EXPECT(m.stopped_at(2), "PUSHAW stops at the ud2 after its two bytes");
        EXPECT(m.cpu.reg[ESP] == frame, "PUSHAW moves ESP down by 16");
        EXPECT(m.mem.r(frame + 0, 2) == 0xEEEE && m.mem.r(frame + 2, 2) == 0xCCCC && m.mem.r(frame + 4, 2) == 0xAAAA,
               "PUSHAW stores DI SI BP at the bottom of the frame");
        EXPECT(m.mem.r(frame + 6, 2) == (esp0 & 0xffffu), "PUSHAW stores SP as it was before the push");
        EXPECT(m.mem.r(frame + 8, 2) == 0x8888 && m.mem.r(frame + 10, 2) == 0x6666 &&
               m.mem.r(frame + 12, 2) == 0x4444 && m.mem.r(frame + 14, 2) == 0x2222,
               "PUSHAW stores BX DX CX AX at the top of the frame");
        EXPECT(m.cpu.reg[EAX] == 0x12342222u && m.cpu.reg[EDI] == 0x9999EEEEu, "PUSHAW leaves the GPRs alone");
    }

    // POPAW: DI SI BP, SP slot skipped, BX DX CX AX. Upper halves of the GPRs survive; ESP up by 16.
    {
        Machine m;
        set_gprs(m.cpu);
        m.load({0x66, 0x60}, esp0);
        EXPECT(m.stopped_at(2), "PUSHAW before POPAW stops at its ud2");
        m.mem.w(frame + 6, 0x5A5A, 2);  // SP slot: must reach neither ESP nor a register
        for (unsigned i = 0; i < 8; ++i) if (i != unsigned(ESP)) m.cpu.reg[i] = 0xBEEF0000u;
        m.load({0x66, 0x61}, frame);
        EXPECT(m.stopped_at(2), "POPAW stops at the ud2 after its two bytes");
        EXPECT(m.cpu.reg[EDI] == 0xBEEFEEEEu && m.cpu.reg[ESI] == 0xBEEFCCCCu && m.cpu.reg[EBP] == 0xBEEFAAAAu,
               "POPAW restores DI SI BP and keeps the upper halves");
        EXPECT(m.cpu.reg[EBX] == 0xBEEF8888u && m.cpu.reg[EDX] == 0xBEEF6666u &&
               m.cpu.reg[ECX] == 0xBEEF4444u && m.cpu.reg[EAX] == 0xBEEF2222u,
               "POPAW restores BX DX CX AX and keeps the upper halves");
        EXPECT(m.cpu.reg[ESP] == esp0, "POPAW moves ESP up by 16 and ignores the SP slot");
    }

    // PUSHAW onto a read-only stack faults with nothing written: ESP, GPRs and the stack bytes are unchanged.
    {
        Machine m;
        set_gprs(m.cpu);
        fill(m.mem, Machine::STACK, 4096, 0xA5);
        m.mem.protect(Machine::STACK, 4096, PROT_R);
        m.load({0x66, 0x60}, esp0);
        EXPECT(m.faulted(FaultKind::AccessViolation), "PUSHAW onto a read-only stack faults");
        EXPECT(m.cpu.reg[ESP] == esp0 && m.cpu.reg[EAX] == 0x12342222u && m.cpu.reg[EDI] == 0x9999EEEEu,
               "faulting PUSHAW keeps ESP and the GPRs");
        EXPECT(all_eq(m.mem, frame, 16, 0xA5), "faulting PUSHAW writes no stack byte");
    }

    // POPAW whose 16-byte frame runs into unmapped memory faults before any register or ESP changes.
    {
        Machine m;
        set_gprs(m.cpu);
        const uint32_t esp = Machine::STACK + 4096 - 8;  // 8 mapped bytes, then unmapped
        fill(m.mem, esp, 8, 0x11);
        m.load({0x66, 0x61}, esp);
        EXPECT(m.faulted(FaultKind::AccessViolation), "POPAW across unmapped stack faults");
        EXPECT(m.cpu.reg[ESP] == esp && m.cpu.reg[EAX] == 0x12342222u && m.cpu.reg[EDI] == 0x9999EEEEu,
               "faulting POPAW keeps ESP and the GPRs");
    }

    // A frame that wraps past 4 GiB faults at the wrap, ESP unchanged.
    {
        Machine m;
        set_gprs(m.cpu);
        m.load({0x66, 0x60}, 8);
        EXPECT(m.faulted(FaultKind::AccessViolation) && m.cpu.reg[ESP] == 8, "PUSHAW wrapping below 0 faults with ESP unchanged");
        Machine n;
        set_gprs(n.cpu);
        n.load({0x66, 0x61}, 0xFFFFFFF8u);
        EXPECT(n.faulted(FaultKind::AccessViolation) && n.cpu.reg[ESP] == 0xFFFFFFF8u,
               "POPAW wrapping past 4 GiB faults with ESP unchanged");
    }

    // The 32-bit PUSHAD frame is unchanged by the 16-bit forms.
    {
        Machine m;
        set_gprs(m.cpu);
        m.load({0x60}, esp0);
        EXPECT(m.stopped_at(1) && m.cpu.reg[ESP] == esp0 - 32, "PUSHAD still moves ESP down by 32");
    }
}

// Writes a NUL-terminated UTF-16 string at `at` and returns `at`.
static uint32_t put_w(Memory& mem, uint32_t at, const std::u16string& s) {
    for (size_t i = 0; i <= s.size(); ++i) mem.w(at + 2 * uint32_t(i), i < s.size() ? uint32_t(s[i]) : 0u, 2);
    return at;
}

static void test_createdcw() {
    Memory mem;
    mem.map(0x1000, 0x40000, PROT_R | PROT_W | PROT_X);
    mem.map(TEB_ADDR, 0x1000, PROT_R | PROT_W);
    ThunkTable table;
    Host host;
    Registry reg;
    Guest guest(mem, host, reg);
    guest.cur_teb = 0x1000;
    guest.register_all();
    mem.map(0x50000, 0x1000, PROT_R | PROT_W);

    Cpu cpu(mem, table);
    cpu.reg[ESP] = 0x3f000;
    cpu.fs_base = 0x1000;
    auto call = [&](const char* dll, const char* name, std::initializer_list<uint32_t> args) -> uint32_t {
        auto it = reg.map.find({dll, Registry::key_sym(name)});
        EXPECT(it != reg.map.end() && it->second.argc == args.size(), name);
        if (it == reg.map.end()) return 0xdeadbeefu;
        unsigned idx = 0;
        for (uint32_t v : args) mem.w32(cpu.reg[ESP] + 4u + 4u * idx++, v);
        mem.w32(cpu.fs_base + 0x34, 0);
        return it->second.fn(cpu);
    };
    auto err = [&]() { return mem.r32(cpu.fs_base + 0x34); };

    const uint32_t S = 0x50000;
    const uint32_t disp = put_w(mem, S + 0x000, u"DISPLAY");
    const uint32_t disp1 = put_w(mem, S + 0x040, u"\\\\.\\DISPLAY1");
    const uint32_t lower = put_w(mem, S + 0x080, u"display");
    const uint32_t mixed = put_w(mem, S + 0x0c0, u"DiSpLaY");
    const uint32_t printer = put_w(mem, S + 0x100, u"WINSPOOL");
    const uint32_t lpt1 = put_w(mem, S + 0x140, u"LPT1");
    const uint32_t nonascii = put_w(mem, S + 0x180, u"DISPLA\u00d9");

    const uint32_t ddc = call("gdi32.dll", "CreateDCW", {disp, 0, 0, 0});
    EXPECT(ddc != 0, "CreateDCW(L\"DISPLAY\") returns a DC");
    EXPECT(call("gdi32.dll", "GetDeviceCaps", {ddc, 12}) == 32, "CreateDCW DC reports 32 bits per pixel like CreateDCA");
    EXPECT(call("gdi32.dll", "CreateDCW", {0, disp1, 0, 0}) != 0, "CreateDCW accepts \\\\.\\DISPLAY1 as the device");
    EXPECT(call("gdi32.dll", "CreateDCW", {lower, 0, 0, 0}) != 0, "CreateDCW matches DISPLAY case-insensitively");
    EXPECT(call("gdi32.dll", "CreateDCW", {mixed, 0, 0, 0}) != 0, "CreateDCW matches DiSpLaY case-insensitively");
    EXPECT(call("gdi32.dll", "CreateDCW", {0, 0, 0, 0}) == 0 && err() == 87, "CreateDCW without a driver or device fails with 87");
    EXPECT(call("gdi32.dll", "CreateDCW", {printer, 0, 0, 0}) == 0 && err() == 87, "CreateDCW rejects WINSPOOL with 87");
    EXPECT(call("gdi32.dll", "CreateDCW", {printer, lpt1, 0, 0}) == 0 && err() == 87, "CreateDCW rejects a LPT1 device with 87");
    EXPECT(call("gdi32.dll", "CreateDCW", {nonascii, 0, 0, 0}) == 0 && err() == 87, "CreateDCW never matches a non-ASCII driver");
    EXPECT(call("gdi32.dll", "CreateDCW", {0xdead0000u, 0, 0, 0}) == 0 && err() == 87, "CreateDCW with an unmapped driver fails with 87");
    EXPECT(call("gdi32.dll", "DeleteDC", {ddc}) == 1, "DeleteDC releases the CreateDCW display DC");
    EXPECT(call("gdi32.dll", "DeleteDC", {ddc}) == 0 && err() == 6, "a second DeleteDC on the CreateDCW handle fails with 6");
}

static void write_str(Memory& mem, uint32_t at, const char* s) { mem.write_bytes(at, s, uint32_t(std::strlen(s) + 1)); }

static void test_throw_info() {
    Memory mem;
    ThunkTable thunks;
    Cpu cpu(mem, thunks);
    mem.map(0x10000, 4096, PROT_R | PROT_W);

    // ThrowInfo 0x10100 -> CatchableTypeArray 0x10200 (count 1, first CatchableType 0x10300) -> TypeDescriptor 0x10400
    // whose name sits at +8. Caller frame: return address at ESP, EBP chain at 0x10F80.
    const uint32_t TI = 0x10100, ARR = 0x10200, CT = 0x10300, TD = 0x10400;
    mem.w32(TI + 12, ARR);
    mem.w32(ARR + 0, 1); mem.w32(ARR + 4, CT);
    mem.w32(CT + 4, TD);
    write_str(mem, TD + 8, "?AUfoo@@");
    cpu.reg[ESP] = 0x10F00; cpu.reg[EBP] = 0x10F80;
    mem.w32(0x10F00, 0x10010);
    mem.w32(0x10F80, 0x10F90); mem.w32(0x10F84, 0x10020);
    mem.w32(0x10F90, 0); mem.w32(0x10F94, 0x10030);

    std::vector<std::string> lines;
    cpu.trace_fault_context = true;
    cpu.diag = [&](const std::string& s) { lines.push_back(s); };
    cpu.format_eip = [](uint32_t at) { char b[32]; std::snprintf(b, sizeof b, "game.dll+0x%x", at - 0x10000u); return std::string(b); };
    auto trace = [&](uint32_t code, uint32_t nparams, const uint32_t* params) {
        lines.clear();
        cpu.trace_first_chance(code, 0x40001000u, nparams, params);
        return lines.size() == 1 ? lines[0] : std::string("<none>");
    };

    const uint32_t ok[3] = {0x19930520u, 0x10600u, TI};
    std::string line = trace(0xE06D7363u, 3, ok);
    EXPECT(line.find(" object=0x00010600 throw_info=0x00010100 types=1 type=?AUfoo@@ caller=game.dll+0x10"
                     " frames=game.dll+0x20 game.dll+0x30") != std::string::npos,
           "valid ThrowInfo decodes count, type, caller and EBP frames");

    cpu.trace_fault_context = false;
    lines.clear();
    cpu.trace_first_chance(0xE06D7363u, 0x40001000u, 3, ok);
    EXPECT(lines.empty(), "ThrowInfo trace is silent when trace_fault_context is off");
    cpu.trace_fault_context = true;

    const uint32_t bad[3] = {0x19930520u, 0x10600u, 0xDEAD0000u};
    line = trace(0xE06D7363u, 3, bad);
    EXPECT(line.find("throw_info=0xdead0000 type=<unreadable>") != std::string::npos,
           "unmapped ThrowInfo pointer reads as unreadable without faulting");

    const uint32_t edge[3] = {0x19930520u, 0x10600u, 0x10FFCu};  // +12 lands in unmapped memory
    line = trace(0xE06D7363u, 3, edge);
    EXPECT(line.find("type=<unreadable>") != std::string::npos, "ThrowInfo ending at the page edge reads as unreadable");

    mem.w32(CT + 4, 0x10FE8u);  // TypeDescriptor name 0x10FF0 runs to the end of the page with no NUL
    fill(mem, 0x10FF0, 16, 'B');  // no NUL before the page ends
    line = trace(0xE06D7363u, 3, ok);
    EXPECT(line.find("type=<unreadable>") != std::string::npos, "a type name with no readable NUL reads as unreadable");
    mem.w32(CT + 4, TD);

    std::string longname(120, 'A');
    write_str(mem, TD + 8, longname.c_str());
    line = trace(0xE06D7363u, 3, ok);
    EXPECT(line.find("type=" + std::string(96, 'A') + "...") != std::string::npos, "type names are capped at 96 bytes");
    EXPECT(line.find(std::string(97, 'A')) == std::string::npos, "type names never exceed 96 bytes");

    const uint32_t no_magic[3] = {0u, 0x10600u, TI};  // a RaiseException with the MSVC code but no throw magic
    line = trace(0xE06D7363u, 3, no_magic);
    EXPECT(line.find("first-chance") != std::string::npos && line.find("object=") == std::string::npos &&
           line.find("type=") == std::string::npos, "0xE06D7363 without the throw magic is logged but not decoded");

    const uint32_t two[2] = {0x19930520u, 0x10600u};
    line = trace(0xE06D7363u, 2, two);
    EXPECT(line.find("object=") == std::string::npos, "a throw with fewer than three parameters decodes nothing");

    const uint32_t access[2] = {1u, 0x10600u};
    line = trace(0xC0000005u, 2, access);
    EXPECT(line.find("access=write address=0x00010600") != std::string::npos && line.find("object=") == std::string::npos,
           "non-throw exceptions keep the access trace and skip ThrowInfo");
}

static void test_heartbeat_wall_ms() {
    Memory mem;
    ThunkTable thunks;
    Cpu cpu(mem, thunks);
    std::vector<std::string> lines;
    cpu.trace_fault_context = true;
    cpu.diag = [&](const std::string& s) { lines.push_back(s); };
    cpu.phase = "entry";

    cpu.heartbeat_due();
    EXPECT(lines.size() == 1 && lines[0].rfind("PE32 heartbeat: phase=entry ", 0) == 0, "heartbeat keeps its prefix");
    const size_t at = lines.empty() ? std::string::npos : lines[0].find(" wall_ms=");
    unsigned long long first = 0;
    EXPECT(at != std::string::npos && std::sscanf(lines[0].c_str() + at, " wall_ms=%llu", &first) == 1,
           "heartbeat ends with a parseable wall_ms=");

    cpu.wall_start -= std::chrono::milliseconds(2500);
    cpu.heartbeat_seen = false;  // lift the 5 s rate limit for this tick
    cpu.heartbeat_due();
    unsigned long long later = 0;
    const size_t at2 = lines.size() == 2 ? lines[1].find(" wall_ms=") : std::string::npos;
    EXPECT(at2 != std::string::npos && std::sscanf(lines[1].c_str() + at2, " wall_ms=%llu", &later) == 1 && later >= 2500,
           "wall_ms= counts elapsed wall time since the Cpu started");
}

int main() {
    test_pushaw_popaw();
    test_createdcw();
    test_throw_info();
    test_heartbeat_wall_ms();
    if (failures) {
        std::printf("X86-PUSHAW-CREATEDCW-DIAG FAIL: %d of %d checks failed\n", failures, checks);
        return 1;
    }
    std::printf("X86-PUSHAW-CREATEDCW-DIAG: %d checks passed\n", checks);
    return 0;
}
