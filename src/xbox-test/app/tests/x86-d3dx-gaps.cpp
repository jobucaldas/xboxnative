// SPDX-License-Identifier: GPL-3.0-or-later
// Off-device tests for PE32 x86 d3dx9 donor routes (issue #505):
// ole32 HGLOBAL-backed IStream and gdi32 text/font queries.
#include <cstdio>
#include <cstring>
#include <vector>
#include "../host/x86/x86_guest.h"

using namespace x86;

static int g_checks = 0;
static int g_failures = 0;
#define CHECK(c, ...) do { ++g_checks; if (!(c)) { ++g_failures; std::printf("FAIL %s:%d: ", __FILE__, __LINE__); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)

static uint32_t call_api(Guest& g, Cpu& cpu, ThunkTable& thunks, const char* dll, const char* name, std::initializer_list<uint32_t> args) {
    uint32_t addr = g.os_export_addr(thunks, dll, name);
    CHECK(addr != 0, "missing export %s!%s", dll, name);
    if (!addr) return 0;
    const Thunk* t = thunks.at(addr);
    CHECK(t != nullptr, "missing thunk for %s!%s", dll, name);
    if (!t) return 0;
    std::vector<uint32_t> a(args);
    uint32_t esp0 = cpu.reg[ESP];
    uint32_t sp = esp0;
    for (auto it = a.rbegin(); it != a.rend(); ++it) { sp -= 4; g.mem.w32(sp, *it); }
    sp -= 4; g.mem.w32(sp, thunks.sentinel());
    cpu.reg[ESP] = sp;
    cpu.eip = addr;
    cpu.exited = false;
    uint32_t ret = t->fn(cpu);
    cpu.reg[ESP] = esp0;
    return ret;
}

static uint32_t call_vtable(Guest& g, Cpu& cpu, ThunkTable& thunks, uint32_t obj, uint32_t slot, std::initializer_list<uint32_t> args) {
    uint32_t vtable = g.mem.r32(obj);
    uint32_t addr = g.mem.r32(vtable + slot * 4);
    const Thunk* t = thunks.at(addr);
    CHECK(t != nullptr, "missing vtable thunk slot %u", slot);
    if (!t) return 0;
    uint32_t esp0 = cpu.reg[ESP];
    uint32_t sp = esp0;
    std::vector<uint32_t> a;
    a.push_back(obj);
    for (uint32_t v : args) a.push_back(v);
    for (auto it = a.rbegin(); it != a.rend(); ++it) { sp -= 4; g.mem.w32(sp, *it); }
    sp -= 4; g.mem.w32(sp, thunks.sentinel());
    cpu.reg[ESP] = sp;
    cpu.eip = addr;
    uint32_t ret = t->fn(cpu);
    cpu.reg[ESP] = esp0;
    return ret;
}

static void test_istream(Guest& g, Cpu& cpu, ThunkTable& thunks) {
    const uint32_t out_ptr = g.heap.alloc(16);
    const uint32_t buf_ptr = g.heap.alloc(64);
    const uint32_t stat_ptr = g.heap.alloc(80);
    const uint32_t n_ptr = g.heap.alloc(16);
    const uint32_t iid_ptr = g.heap.alloc(16);

    // Null output rejected
    CHECK(call_api(g, cpu, thunks, "ole32.dll", "CreateStreamOnHGlobal", {0, 1, 0}) == 0x80070057u, "null ppstm");

    // Create owned stream backed by auto-allocated HGLOBAL
    g.mem.w32(out_ptr, 0);
    CHECK(call_api(g, cpu, thunks, "ole32.dll", "CreateStreamOnHGlobal", {0, 1, out_ptr}) == 0u, "CreateStreamOnHGlobal");
    uint32_t stm = g.mem.r32(out_ptr);
    CHECK(stm != 0, "stream object non-null");

    // GetHGlobalFromStream
    CHECK(call_api(g, cpu, thunks, "ole32.dll", "GetHGlobalFromStream", {stm, n_ptr}) == 0u, "GetHGlobalFromStream");
    uint32_t hg0 = g.mem.r32(n_ptr);
    CHECK(hg0 != 0, "initial hglobal non-null");
    CHECK(call_api(g, cpu, thunks, "ole32.dll", "GetHGlobalFromStream", {0x1234, n_ptr}) == 0x80070057u, "bad stream");
    CHECK(g.mem.r32(n_ptr) == 0u, "bad stream clears out");

    // QueryInterface IID_IStream and IID_ISequentialStream
    const uint8_t kIStream[16] = {0x0C,0,0,0,0,0,0,0,0xC0,0,0,0,0,0,0,0x46};
    g.mem.write_bytes(iid_ptr, kIStream, 16);
    CHECK(call_vtable(g, cpu, thunks, stm, 0, {iid_ptr, out_ptr}) == 0u && g.mem.r32(out_ptr) == stm, "QI IStream");
    CHECK(call_vtable(g, cpu, thunks, stm, 2, {}) == 1u, "Release after QI leaves 1 ref");
    const uint8_t kISeqStream[16] = {0x30,0x3A,0x73,0x0C,0x1C,0x2A,0xCE,0x11,0xAD,0xE5,0x00,0xAA,0x00,0x44,0x77,0x3D};
    g.mem.write_bytes(iid_ptr, kISeqStream, 16);
    CHECK(call_vtable(g, cpu, thunks, stm, 0, {iid_ptr, out_ptr}) == 0u && g.mem.r32(out_ptr) == stm, "QI ISequentialStream");
    CHECK(call_vtable(g, cpu, thunks, stm, 2, {}) == 1u, "Release after seq QI leaves 1 ref");

    // Write > 16 bytes so HGLOBAL grows and syncs
    const char* msg = "Hello, PE32 IStream world!";
    const uint32_t msg_len = uint32_t(std::strlen(msg));
    g.mem.write_bytes(buf_ptr, msg, msg_len);
    CHECK(call_vtable(g, cpu, thunks, stm, 4, {buf_ptr, msg_len, n_ptr}) == 0u && g.mem.r32(n_ptr) == msg_len, "Write");

    CHECK(call_api(g, cpu, thunks, "ole32.dll", "GetHGlobalFromStream", {stm, n_ptr}) == 0u, "GetHGlobal after grow");
    uint32_t hg1 = g.mem.r32(n_ptr);
    CHECK(hg1 != 0 && g.heap.size_of(hg1) >= msg_len, "grown hglobal size");
    auto hg_bytes = g.mem.read_bytes(hg1, msg_len);
    CHECK(!std::memcmp(hg_bytes.data(), msg, msg_len), "hglobal contents synced");

    // Stat
    CHECK(call_vtable(g, cpu, thunks, stm, 12, {stat_ptr, 1}) == 0u, "Stat");
    CHECK(g.mem.r32(stat_ptr + 4) == 2u && g.mem.r64(stat_ptr + 8) == msg_len, "Stat type/size");

    // Seek back to start and Clone
    CHECK(call_vtable(g, cpu, thunks, stm, 5, {0, 0, 0, n_ptr}) == 0u && g.mem.r64(n_ptr) == 0, "Seek SET 0");
    CHECK(call_vtable(g, cpu, thunks, stm, 13, {out_ptr}) == 0u, "Clone");
    uint32_t clone = g.mem.r32(out_ptr);
    CHECK(clone != 0 && clone != stm, "clone distinct object");

    // Release original first: backing HGLOBAL must stay alive while clone lives!
    CHECK(call_vtable(g, cpu, thunks, stm, 2, {}) == 0u, "Release original");
    CHECK(call_api(g, cpu, thunks, "ole32.dll", "GetHGlobalFromStream", {clone, n_ptr}) == 0u && g.mem.r32(n_ptr) == hg1, "clone shares hglobal");
    CHECK(g.heap.size_of(hg1) >= msg_len, "hglobal stays alive while clone lives");

    // Read from clone (partial EOF returns S_FALSE = 1)
    std::vector<uint8_t> zeros(64, 0);
    g.mem.write_bytes(buf_ptr, zeros.data(), 64);
    CHECK(call_vtable(g, cpu, thunks, clone, 3, {buf_ptr, 64, n_ptr}) == 1u && g.mem.r32(n_ptr) == msg_len, "Clone Read EOF");
    auto rb = g.mem.read_bytes(buf_ptr, msg_len);
    CHECK(!std::memcmp(rb.data(), msg, msg_len), "Clone Read data");

    // CopyTo into a second stream
    CHECK(call_vtable(g, cpu, thunks, clone, 5, {0, 0, 0, 0}) == 0u, "Clone Seek 0");
    CHECK(call_api(g, cpu, thunks, "ole32.dll", "CreateStreamOnHGlobal", {0, 1, out_ptr}) == 0u, "dst stream");
    uint32_t dst = g.mem.r32(out_ptr);
    CHECK(call_vtable(g, cpu, thunks, clone, 7, {dst, 5, 0, n_ptr, n_ptr + 8}) == 0u, "CopyTo");
    CHECK(g.mem.r64(n_ptr) == 5 && g.mem.r64(n_ptr + 8) == 5, "CopyTo counts");
    CHECK(call_vtable(g, cpu, thunks, dst, 6, {10, 0}) == 0u, "SetSize");
    CHECK(call_vtable(g, cpu, thunks, dst, 12, {stat_ptr, 1}) == 0u && g.mem.r64(stat_ptr + 8) == 10, "Stat after SetSize");

    // Release clone (now last owner -> frees hg1) and dst
    CHECK(call_vtable(g, cpu, thunks, clone, 2, {}) == 0u, "Release clone");
    CHECK(g.heap.size_of(hg1) == 0u, "hglobal freed when last clone released");
    CHECK(call_vtable(g, cpu, thunks, dst, 2, {}) == 0u, "Release dst");
}

static void test_gdi(Guest& g, Cpu& cpu, ThunkTable& thunks) {
    const uint32_t hdc = 0x71000001u;
    const uint32_t text_ptr = g.heap.alloc(32);
    const char16_t txt[] = u"hi ok"; // 5 chars
    g.mem.write_bytes(text_ptr, txt, 10);

    const uint32_t fit_ptr = g.heap.alloc(4);
    const uint32_t dx_ptr = g.heap.alloc(32);
    const uint32_t sz_ptr = g.heap.alloc(8);
    CHECK(call_api(g, cpu, thunks, "gdi32.dll", "GetTextExtentExPointW", {hdc, text_ptr, 5, 25, fit_ptr, dx_ptr, sz_ptr}) == 1u, "GetTextExtentExPointW");
    CHECK(g.mem.r32(fit_ptr) == 3u && g.mem.r32(sz_ptr) == 40u && g.mem.r32(sz_ptr + 4) == 16u, "GetTextExtentExPointW values");
    CHECK(g.mem.r32(dx_ptr + 16) == 40u, "GetTextExtentExPointW dx[4]");

    const uint32_t gi_ptr = g.heap.alloc(16);
    CHECK(call_api(g, cpu, thunks, "gdi32.dll", "GetGlyphIndicesW", {hdc, text_ptr, 5, gi_ptr, 0}) == 5u, "GetGlyphIndicesW");
    CHECK(g.mem.r(gi_ptr + 2, 2) == uint32_t('i'), "GetGlyphIndicesW glyph[1]");
    CHECK(call_api(g, cpu, thunks, "gdi32.dll", "GetGlyphIndicesW", {0, text_ptr, 5, gi_ptr, 0}) == 0xffffffffu, "GetGlyphIndicesW null dc");

    const uint32_t res_ptr = g.heap.alloc(40);
    const uint32_t out_ptr = g.heap.alloc(16);
    g.mem.w32(res_ptr, 36u);
    g.mem.w32(res_ptr + 4, out_ptr);
    g.mem.w32(res_ptr + 12, dx_ptr);
    CHECK(call_api(g, cpu, thunks, "gdi32.dll", "GetCharacterPlacementW", {hdc, text_ptr, 5, 0, res_ptr, 0}) == ((16u << 16) | 40u), "GetCharacterPlacementW");
    CHECK(g.mem.r32(res_ptr + 28) == 5u && g.mem.r32(res_ptr + 32) == 5u && g.mem.r(out_ptr, 2) == 'h', "GetCharacterPlacementW fields");

    // GetOutlineTextMetricsW PE32 layout: size=216, otmEMSquare @ 96, otmAscent @ 100, otmDescent @ 104
    CHECK(call_api(g, cpu, thunks, "gdi32.dll", "GetOutlineTextMetricsW", {hdc, 0, 0}) == 216u, "OTM size query");
    const uint32_t otm_ptr = g.heap.alloc(216);
    CHECK(call_api(g, cpu, thunks, "gdi32.dll", "GetOutlineTextMetricsW", {hdc, 212, otm_ptr}) == 0u, "OTM too small");
    CHECK(call_api(g, cpu, thunks, "gdi32.dll", "GetOutlineTextMetricsW", {hdc, 216, otm_ptr}) == 216u, "OTM fill");
    CHECK(g.mem.r32(otm_ptr) == 216u && g.mem.r32(otm_ptr + 4) == 16u && g.mem.r32(otm_ptr + 32) == 400u, "OTM header/tm");
    CHECK(g.mem.r32(otm_ptr + 96) == 16u && g.mem.r32(otm_ptr + 100) == 12u && g.mem.r32(otm_ptr + 104) == uint32_t(-4), "OTM metrics offsets");

    const uint32_t psa_ptr = g.heap.alloc(8);
    const uint32_t logattr_ptr = g.heap.alloc(8);
    CHECK(call_api(g, cpu, thunks, "gdi32.dll", "ScriptBreak", {text_ptr, 5, psa_ptr, logattr_ptr}) == 0u, "ScriptBreak");
    CHECK((g.mem.r8(logattr_ptr + 2) & 0x02u) != 0, "space marked whitespace");
    CHECK((g.mem.r8(logattr_ptr + 3) & 0x09u) == 0x09u, "word start after space");
}

// Both glyph width routes are stdcall with 5 dwords, and every glyph is 8 pixels wide.
static void check_arity(Guest& g, ThunkTable& thunks, const char* name) {
    const uint32_t addr = g.os_export_addr(thunks, "gdi32.dll", name);
    const Thunk* t = addr ? thunks.at(addr) : nullptr;
    CHECK(t && t->conv == Conv::Stdcall && t->argc == 5u, "%s is not stdcall with 5 dwords", name);
}

static void test_glyph_widths(Guest& g, Cpu& cpu, ThunkTable& thunks) {
    const uint32_t hdc = 0x71000001u;
    const uint32_t gi_ptr = g.heap.alloc(16);
    const uint32_t abc_ptr = g.heap.alloc(48);
    const uint32_t int_ptr = g.heap.alloc(16);
    check_arity(g, thunks, "GetCharABCWidthsI");
    check_arity(g, thunks, "GetCharWidthI");

    // Valid ranges, with and without a glyph index array.
    CHECK(call_api(g, cpu, thunks, "gdi32.dll", "GetCharABCWidthsI", {hdc, 65, 3, 0, abc_ptr}) == 1u, "GetCharABCWidthsI");
    CHECK(g.mem.r32(abc_ptr) == 0u && g.mem.r32(abc_ptr + 4) == 8u && g.mem.r32(abc_ptr + 8) == 0u, "ABC glyph 0");
    CHECK(g.mem.r32(abc_ptr + 24) == 0u && g.mem.r32(abc_ptr + 28) == 8u, "ABC glyph 2");
    CHECK(call_api(g, cpu, thunks, "gdi32.dll", "GetCharABCWidthsI", {hdc, 0, 3, gi_ptr, abc_ptr}) == 1u, "GetCharABCWidthsI with glyphs");
    CHECK(call_api(g, cpu, thunks, "gdi32.dll", "GetCharWidthI", {hdc, 65, 3, 0, int_ptr}) == 1u, "GetCharWidthI");
    CHECK(g.mem.r32(int_ptr) == 8u && g.mem.r32(int_ptr + 8) == 8u, "GetCharWidthI values");
    CHECK(call_api(g, cpu, thunks, "gdi32.dll", "GetCharWidthI", {hdc, 0, 3, gi_ptr, int_ptr}) == 1u, "GetCharWidthI with glyphs");

    // A zero count succeeds with a non-null out pointer and writes nothing.
    g.mem.w32(int_ptr, 0xabcdu);
    CHECK(call_api(g, cpu, thunks, "gdi32.dll", "GetCharWidthI", {hdc, 0, 0, 0, int_ptr}) == 1u && g.mem.r32(int_ptr) == 0xabcdu, "GetCharWidthI zero count");
    CHECK(call_api(g, cpu, thunks, "gdi32.dll", "GetCharABCWidthsI", {hdc, 0, 0, gi_ptr, abc_ptr}) == 1u, "GetCharABCWidthsI zero count");

    // Null hdc and null out fail.
    CHECK(call_api(g, cpu, thunks, "gdi32.dll", "GetCharABCWidthsI", {0, 65, 3, 0, abc_ptr}) == 0u, "ABC null hdc");
    CHECK(call_api(g, cpu, thunks, "gdi32.dll", "GetCharWidthI", {0, 65, 3, 0, int_ptr}) == 0u, "GetCharWidthI null hdc");
    CHECK(call_api(g, cpu, thunks, "gdi32.dll", "GetCharABCWidthsI", {hdc, 65, 3, 0, 0}) == 0u, "ABC null out");
    CHECK(call_api(g, cpu, thunks, "gdi32.dll", "GetCharWidthI", {hdc, 65, 3, 0, 0}) == 0u, "GetCharWidthI null out");

    // An out buffer in a read-only page fails, and nothing is written there.
    const uint32_t ro_ptr = 0x00500000u;
    g.mem.map(ro_ptr, 0x1000u, PROT_R);
    CHECK(call_api(g, cpu, thunks, "gdi32.dll", "GetCharABCWidthsI", {hdc, 65, 3, 0, ro_ptr}) == 0u, "ABC read-only out");
    CHECK(call_api(g, cpu, thunks, "gdi32.dll", "GetCharWidthI", {hdc, 65, 3, 0, ro_ptr}) == 0u, "GetCharWidthI read-only out");

    // An unreadable glyph array fails.
    CHECK(call_api(g, cpu, thunks, "gdi32.dll", "GetCharWidthI", {hdc, 0, 2, 0x00600000u, int_ptr}) == 0u, "GetCharWidthI unreadable pgi");
    CHECK(call_api(g, cpu, thunks, "gdi32.dll", "GetCharABCWidthsI", {hdc, 0, 2, 0x00600000u, abc_ptr}) == 0u, "ABC unreadable pgi");

    // Counts whose byte size passes 4 GiB fail before any write, including counts that wrap 32 bits.
    CHECK(call_api(g, cpu, thunks, "gdi32.dll", "GetCharABCWidthsI", {hdc, 65, 0x20000000u, 0, abc_ptr}) == 0u, "ABC overflowing cgi");
    CHECK(call_api(g, cpu, thunks, "gdi32.dll", "GetCharWidthI", {hdc, 65, 0x40000000u, 0, int_ptr}) == 0u, "GetCharWidthI overflowing cgi");
    CHECK(call_api(g, cpu, thunks, "gdi32.dll", "GetCharABCWidthsI", {hdc, 65, 0xffffffffu, gi_ptr, abc_ptr}) == 0u, "ABC cgi 0xffffffff");
}

int main() {
    Memory mem;
    Host host;
    Registry reg;
    ThunkTable thunks;
    thunks.base = 0x7FFE0000u;
    map_thunk_page(mem, thunks);
    Guest g(mem, host, reg);
    g.register_all();
    const uint32_t stack = 0x00400000u;
    mem.map(stack, 0x4000u, PROT_R | PROT_W);
    Cpu cpu(mem, thunks);
    cpu.dbt_enabled = false;
    cpu.reg[ESP] = stack + 0x3F00u;

    test_istream(g, cpu, thunks);
    test_gdi(g, cpu, thunks);
    test_glyph_widths(g, cpu, thunks);

    if (g_failures) {
        std::printf("X86-D3DX-GAPS FAIL: %d/%d checks failed\n", g_failures, g_checks);
        return 1;
    }
    std::printf("X86-D3DX-GAPS PASS: %d checks, 0 failures\n", g_checks);
    return 0;
}
