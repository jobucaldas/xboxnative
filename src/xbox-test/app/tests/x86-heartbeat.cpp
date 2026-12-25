// SPDX-License-Identifier: GPL-3.0-or-later
// Off-device checks for PE32 lifecycle diagnostics: the dllmains and entry
// milestones from run_image, the periodic heartbeat from the dispatch loop, and
// the heartbeat before blocking waits. Runs an in-memory i686 image, so it needs
// no cross compiler. Built with ASan and UBSan by x86-heartbeat.sh.
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include "../host/x86/x86_play.h"

using namespace x86;

static int failures = 0;
#define EXPECT(c, ...) do { if (!(c)) { ++failures; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static bool is_heartbeat(const std::string& line) { return line.rfind("PE32 heartbeat: ", 0) == 0; }

// A flat program: mov ecx, 2^21; call a thunk once; then dec ecx / jnz until ecx is zero.
// That is about 4M instructions, past the first 1<<20 checkpoint. It ends at the trailing hlt.
struct LoopRig {
    static constexpr uint32_t CODE = 0x10000, STACK = 0x30000;
    static constexpr size_t LEN = 13;
    Memory mem; ThunkTable thunks; Cpu cpu{mem, thunks};
    LoopRig() {
        cpu.dbt_enabled = false; thunks.base = 0x7FFE0000; map_thunk_page(mem, thunks);
        mem.map(CODE, 4096, PROT_R | PROT_W); mem.map(STACK, 4096, PROT_R | PROT_W);
    }
    void load(bool trace) {
        uint32_t thunk = thunks.add(Thunk{"user32.dll", "GetTickCount", Conv::Stdcall, 0, [](Cpu&) -> uint32_t { return 7u; }});
        uint32_t rel = thunk - (CODE + 10);
        std::vector<uint8_t> code = {0xB9, 0x00, 0x00, 0x20, 0x00,                       // mov ecx, 0x200000
                                     0xE8, uint8_t(rel), uint8_t(rel >> 8), uint8_t(rel >> 16), uint8_t(rel >> 24),  // call thunk
                                     0x49, 0x75, 0xFD,                                   // dec ecx; jnz loop
                                     0xF4};                                              // hlt (stop marker)
        mem.write_bytes(CODE, code.data(), uint32_t(code.size()));
        mem.protect(CODE, 4096, PROT_R | PROT_X);
        cpu.trace_fault_context = trace;
        cpu.eip = CODE; cpu.reg[ESP] = STACK + 4096 - 16; cpu.exited = false; cpu.depth = 0;
    }
    bool run() {
        try { cpu.run(0); } catch (const Fault& f) { return f.kind == FaultKind::Unsupported && f.eip == CODE + LEN; }
        return false;
    }
};

static void test_periodic_heartbeat() {
    LoopRig rig; std::vector<std::string> lines;
    rig.cpu.diag = [&](const std::string& s) { lines.push_back(s); };
    rig.load(true);
    EXPECT(rig.run(), "loop program did not reach its trailing hlt");
    EXPECT(!lines.empty(), "no periodic heartbeat after %llu instructions", (unsigned long long)rig.cpu.executed);
    if (lines.empty()) return;
    unsigned long long insns = 0;
    EXPECT(sscanf(lines[0].c_str(), "PE32 heartbeat: phase=%*s insns=%llu", &insns) == 1, "heartbeat line unparsable: %s", lines[0].c_str());
    EXPECT(insns >= (1ull << 20), "first heartbeat at %llu insns, want >= 1<<20", insns);
    EXPECT(lines[0].find(" phase=load ") != std::string::npos, "heartbeat phase missing: %s", lines[0].c_str());
    EXPECT(lines[0].find("last_import=user32.dll!GetTickCount") != std::string::npos,
           "heartbeat last_import missing the thunk call: %s", lines[0].c_str());
    EXPECT(lines[0].find("translated=") != std::string::npos && lines[0].find("interpreted=") != std::string::npos,
           "heartbeat block counters missing: %s", lines[0].c_str());
    if (failures == 0) printf("heartbeat sample: %s\n", lines[0].c_str());
}

static void test_trace_off_is_silent() {
    LoopRig rig; std::vector<std::string> lines;
    rig.cpu.diag = [&](const std::string& s) { lines.push_back(s); };
    rig.load(false);
    EXPECT(rig.run(), "loop program did not reach its trailing hlt with tracing off");
    EXPECT(rig.cpu.executed >= (1ull << 20), "loop ran only %llu instructions", (unsigned long long)rig.cpu.executed);
    EXPECT(lines.empty(), "tracing off still emitted %zu heartbeat line(s)", lines.size());
    EXPECT(rig.cpu.last_import_eip == 0, "tracing off still recorded last_import");
}

static void test_wait_heartbeat() {
    Memory mem; ThunkTable thunks; Cpu cpu{mem, thunks};
    std::vector<std::string> lines;
    cpu.diag = [&](const std::string& s) { lines.push_back(s); };
    cpu.trace_fault_context = true;
    cpu.wait_heartbeat(499);
    EXPECT(lines.empty(), "a 499 ms wait emitted a heartbeat");
    cpu.wait_heartbeat(0xffffffffu);
    EXPECT(lines.size() == 1 && is_heartbeat(lines[0]), "an INFINITE wait did not emit one heartbeat (%zu lines)", lines.size());
    cpu.wait_heartbeat(500);
    EXPECT(lines.size() == 1, "a 500 ms wait inside the 5 s cadence emitted again (%zu lines)", lines.size());
    cpu.wait_heartbeat(2000);
    EXPECT(lines.size() == 1, "second wait inside the 5 s cadence emitted again (%zu lines)", lines.size());

    Cpu silent{mem, thunks};
    std::vector<std::string> quiet;
    silent.diag = [&](const std::string& s) { quiet.push_back(s); };
    silent.wait_heartbeat(5000);
    EXPECT(quiet.empty(), "wait heartbeat fired with trace_fault_context off");
}

// A guest call into a stub records the stub address; truncating the table must not
// leave the heartbeat with a dangling thunk: it reports last_import=none instead.
static void test_truncated_thunk_fallback() {
    Memory mem; ThunkTable thunks; Cpu cpu{mem, thunks};
    constexpr uint32_t CODE = 0x10000, STACK = 0x30000;
    cpu.dbt_enabled = false; thunks.base = 0x7FFE0000; map_thunk_page(mem, thunks);
    mem.map(CODE, 4096, PROT_R | PROT_W); mem.map(STACK, 4096, PROT_R | PROT_W);
    const uint32_t stub = thunks.add(Thunk{"user32.dll", "GetTickCount", Conv::Stdcall, 0, [](Cpu&) -> uint32_t { return 7u; }});
    const uint32_t rel = stub - (CODE + 5);
    const std::vector<uint8_t> code = {0xE8, uint8_t(rel), uint8_t(rel >> 8), uint8_t(rel >> 16), uint8_t(rel >> 24), 0xF4};
    mem.write_bytes(CODE, code.data(), uint32_t(code.size()));
    mem.protect(CODE, 4096, PROT_R | PROT_X);
    cpu.trace_fault_context = true;
    cpu.eip = CODE; cpu.reg[ESP] = STACK + 4096 - 16;
    bool stopped = false;
    try { cpu.run(0); } catch (const Fault& f) { stopped = f.kind == FaultKind::Unsupported && f.eip == CODE + 5; }
    EXPECT(stopped, "stub call program did not reach its trailing hlt");
    EXPECT(cpu.last_import_eip == stub, "host call did not record the stub address");
    thunks.truncate(0);
    std::vector<std::string> lines;
    cpu.diag = [&](const std::string& s) { lines.push_back(s); };
    cpu.wait_heartbeat(500);
    EXPECT(lines.size() == 1 && lines[0].find("last_import=none") != std::string::npos,
           "truncated stub was not reported as none: %s", lines.empty() ? "(no line)" : lines[0].c_str());
}

static std::vector<uint8_t> minimal_pe32() {
    std::vector<uint8_t> b(0x400, 0);
    auto put16 = [&](size_t p, uint16_t v) { b[p] = uint8_t(v); b[p + 1] = uint8_t(v >> 8); };
    auto put32 = [&](size_t p, uint32_t v) { for (unsigned i = 0; i < 4; ++i) b[p + i] = uint8_t(v >> (8 * i)); };
    constexpr size_t nt = 0x80, opt = nt + 24, sec = opt + 224;
    put16(0, 0x5a4d); put32(0x3c, uint32_t(nt)); put32(nt, 0x4550);
    put16(nt + 4, 0x14c); put16(nt + 6, 1); put16(nt + 20, 224); put16(nt + 22, 0x102);
    put16(opt, 0x10b); put32(opt + 16, 0x1000); put32(opt + 28, 0x400000); put32(opt + 32, 0x1000);
    put32(opt + 36, 0x200); put32(opt + 56, 0x2000); put32(opt + 60, 0x200); put16(opt + 68, 3); put32(opt + 92, 16);
    std::memcpy(&b[sec], ".text", 5);
    put32(sec + 8, 0x10); put32(sec + 12, 0x1000); put32(sec + 16, 0x200); put32(sec + 20, 0x200); put32(sec + 36, 0x60000020);
    const uint8_t code[] = {0xB8, 0x2A, 0x00, 0x00, 0x00, 0xC3};  // mov eax, 42; ret
    std::memcpy(&b[0x200], code, sizeof code);
    return b;
}

static void test_milestones(bool trace) {
    const auto file = minimal_pe32();
    std::vector<std::string> lines;
    PlayResult r = run_image(file, "minimal.exe", "", nullptr, nullptr, 1000000, nullptr, trace, nullptr, nullptr,
                             [&](Host& h) { h.diag = [&](const std::string& s) { lines.push_back(s); }; });
    EXPECT(r.loaded && r.fault.empty(), "minimal image did not run cleanly: %s", r.fault.c_str());
    EXPECT(r.exit_code == 42u, "minimal image exit %u, want 42", (unsigned)r.exit_code);
    int dll_at = -1, entry_at = -1;
    for (size_t i = 0; i < lines.size(); ++i) {
        if (lines[i] == "PE32 phase=dllmains count=0") dll_at = int(i);
        if (lines[i] == "PE32 phase=entry base=0x00400000 entry=0x00401000 imports=0 bound=0 relocs=0") entry_at = int(i);
    }
    EXPECT(dll_at >= 0, "missing dllmains milestone (trace=%d, %zu lines)", trace, lines.size());
    EXPECT(entry_at > dll_at && dll_at >= 0, "entry milestone must follow the dllmains milestone (trace=%d)", trace);
    for (const auto& line : lines) EXPECT(!is_heartbeat(line), "a 2-instruction image emitted a heartbeat: %s", line.c_str());
}

int main() {
    test_periodic_heartbeat();
    test_trace_off_is_silent();
    test_wait_heartbeat();
    test_truncated_thunk_fallback();
    test_milestones(false);
    test_milestones(true);
    if (failures) { printf("X86-HEARTBEAT FAIL: %d check(s)\n", failures); return 1; }
    printf("X86-HEARTBEAT PASS: PE32 dllmains and entry milestones fire with tracing on and off; the periodic heartbeat fires past 1<<20 instructions with phase, counters and last_import; trace off stays silent; waits of 500 ms or more emit one rate-limited heartbeat\n");
    return 0;
}
