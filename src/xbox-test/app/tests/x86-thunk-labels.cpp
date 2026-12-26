// SPDX-License-Identifier: GPL-3.0-or-later
// Off-device checks that PE32 thunk stubs in the thunk arena render as dll!name in the
// fault text, the recent-EIP ring and the stack dump, while other addresses keep the
// format_eip label or plain hex. Runs an in-memory i686 image, so it needs no cross
// compiler. Built with ASan and UBSan by x86-thunk-labels.sh.
#include <cstdio>
#include <string>
#include <vector>
#include "../host/x86/x86_play.h"

using namespace x86;

static int failures = 0;
#define EXPECT(c, ...) do { if (!(c)) { ++failures; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

constexpr uint32_t CODE = 0x10000, STACK = 0x30000;

static std::string fixture_label(uint32_t eip) {
    if (eip >= CODE && eip < CODE + 16) { char b[64]; snprintf(b, sizeof b, "fixture+0x%08x", eip - CODE); return b; }
    if (eip == 0x10010u) return "fixture+0x00000010";
    return std::string();
}

// Two stubs at the arena base: a named import and an ordinal import.
struct Rig {
    Memory mem; ThunkTable thunks; Cpu cpu{mem, thunks};
    uint32_t named = 0, ordinal = 0;
    Rig() {
        cpu.dbt_enabled = false; map_thunk_page(mem, thunks);
        mem.map(CODE, 4096, PROT_R | PROT_W); mem.map(STACK, 4096, PROT_R | PROT_W);
        named = thunks.add(Thunk{"user32.dll", "GetTickCount", Conv::Stdcall, 0, [](Cpu&) -> uint32_t { return 7u; }});
        ordinal = thunks.add(Thunk{"ws2_32.dll", "#23", Conv::Stdcall, 0, [](Cpu&) -> uint32_t { return 0u; }});
    }
};

// call named; call ordinal; int3. The ring then holds CODE, both stubs and the return sites.
static void test_fault_and_ring_labels() {
    Rig rig;
    rig.cpu.format_eip = fixture_label;
    const uint32_t rel1 = rig.named - (CODE + 5), rel2 = rig.ordinal - (CODE + 10);
    const std::vector<uint8_t> code = {0xE8, uint8_t(rel1), uint8_t(rel1 >> 8), uint8_t(rel1 >> 16), uint8_t(rel1 >> 24),
                                       0xE8, uint8_t(rel2), uint8_t(rel2 >> 8), uint8_t(rel2 >> 16), uint8_t(rel2 >> 24),
                                       0xCC};
    rig.mem.write_bytes(CODE, code.data(), uint32_t(code.size()));
    rig.mem.protect(CODE, 4096, PROT_R | PROT_X);
    rig.cpu.trace_fault_context = true;
    rig.cpu.eip = CODE; rig.cpu.reg[ESP] = STACK + 4096 - 16;
    std::string text;
    try { rig.cpu.run(0); EXPECT(false, "int3 did not fault"); }
    catch (const Fault& f) { text = rig.cpu.fault_text(f); EXPECT(f.kind == FaultKind::Breakpoint, "fault kind %d, want Breakpoint", int(f.kind)); }
    const std::string want = "recent x86: fixture+0x00000000 user32.dll!GetTickCount fixture+0x00000005 "
                             "ws2_32.dll!#23 fixture+0x0000000a";
    EXPECT(text.find(want) != std::string::npos, "fault ring labels: '%s'", text.c_str());
    EXPECT(rig.cpu.fault_context() == want, "fault_context: '%s'", rig.cpu.fault_context().c_str());
}

// Stub addresses are labelled; a stub-page address off a stub boundary or past the last
// live stub, and an unlabelled value, keep the hex form. Without format_eip, stubs still label.
static void test_stack_labels() {
    Rig rig;
    rig.cpu.format_eip = fixture_label;
    rig.mem.w32(STACK + 0, rig.named);
    rig.mem.w32(STACK + 4, 0x10010u);
    rig.mem.w32(STACK + 8, rig.named + 8);            // inside the arena, not on a stub boundary
    rig.mem.w32(STACK + 12, rig.named + 16 * 5);      // on a boundary, past the last live stub
    rig.mem.w32(STACK + 16, 0xdeadbeefu);
    rig.cpu.reg[ESP] = STACK;
    std::string want = "user32.dll!GetTickCount fixture+0x00000010 0x7ffe0008 0x7ffe0050 0xdeadbeef 0x00000000 0x00000000 0x00000000";
    EXPECT(rig.cpu.stack_context() == want, "stack labels: '%s'", rig.cpu.stack_context().c_str());

    rig.cpu.format_eip = nullptr;
    rig.mem.w32(STACK + 4, rig.ordinal);
    rig.mem.w32(STACK + 8, 0x10010u);
    std::string bare = "user32.dll!GetTickCount ws2_32.dll!#23 0x00010010 0x7ffe0050 0xdeadbeef 0x00000000 0x00000000 0x00000000";
    EXPECT(rig.cpu.stack_context() == bare, "stack labels without format_eip: '%s'", rig.cpu.stack_context().c_str());
}

// No thunk table entries and no format_eip: every address is plain hex, as before.
static void test_unlabelled_stays_hex() {
    Memory mem; ThunkTable thunks; Cpu cpu{mem, thunks};
    mem.map(STACK, 4096, PROT_R | PROT_W);
    mem.w32(STACK, 0x7ffe0000u);
    cpu.reg[ESP] = STACK;
    EXPECT(cpu.stack_context() == "0x7ffe0000 0x00000000 0x00000000 0x00000000 0x00000000 0x00000000 0x00000000 0x00000000",
           "empty thunk table stack: '%s'", cpu.stack_context().c_str());
}

int main() {
    test_fault_and_ring_labels();
    test_stack_labels();
    test_unlabelled_stays_hex();
    if (failures) { printf("X86-THUNK-LABELS FAIL: %d check(s)\n", failures); return 1; }
    printf("X86-THUNK-LABELS PASS: thunk stubs render as dll!name in fault text, the recent ring and the stack dump; other addresses keep their labels or hex\n");
    return 0;
}
