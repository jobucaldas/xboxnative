// SPDX-License-Identifier: GPL-3.0-or-later
// PEB.Ldr: host-side proof of the module lists (x86_ldr.h) and the end-to-end run
// of the guest fixture that walks them (x86-ldr/fixture-ldr.c).
// Usage: x86-ldr <fixture-ldr.exe> <dir with dll-a/dll-b/dll-self/dll-self2.dll>
#include <cstdio>
#include <fstream>
#include <iterator>
#include "../host/x86/x86_guest.h"
#include "../host/x86/x86_play.h"
using namespace x86;
static int checks, failures;
#define CHECK(x) do { ++checks; if (!(x)) { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #x); } } while (0)

// Walks one list through memory the way a guest does: every node is a pointer to
// the LIST_ENTRY inside an entry, and the ring closes on the head. `ok` is false
// when a Flink/Blink pair disagrees or the ring does not close.
struct Ring { std::vector<uint32_t> entries; bool ok = true; };
static Ring walk(Memory& mem, uint32_t head, uint32_t link_offset) {
    Ring ring; uint32_t prev = head, node = mem.r32(head);
    while (node != head) {
        if (ring.entries.size() > LDR_MAX_MODULES || mem.r32(node + 4) != prev) { ring.ok = false; return ring; }
        ring.entries.push_back(node - link_offset);
        prev = node; node = mem.r32(node);
    }
    ring.ok = mem.r32(head + 4) == prev;
    return ring;
}
static std::u16string unicode(Memory& mem, uint32_t field) {
    uint16_t length = uint16_t(mem.r(field, 2)); uint32_t buffer = mem.r32(field + 4);
    std::u16string text;
    for (uint32_t i = 0; i < length / 2; ++i) text.push_back(char16_t(mem.r(buffer + i * 2, 2)));
    return text;
}
static LdrModule module(const char16_t* name, uint32_t base, int rank) {
    LdrModule m; m.base_name = name; m.full_name = std::u16string(u"C:\\game\\") + name;
    m.base = base; m.size = 0x4000; m.entry = rank >= 0 ? base + 0x1000 : 0x1234; m.flags = LDRP_IMAGE_DLL; m.init_rank = rank;
    return m;
}

static void test_empty_and_header() {
    Memory mem; Ldr ldr;
    CHECK(Ldr::map(mem) == LDR_ADDR);
    CHECK(mem.r32(LDR_ADDR) == 0x30 && mem.r8(LDR_ADDR + 4) == 1);
    for (uint32_t head : {LDR_LOAD_ORDER_HEAD, LDR_MEMORY_ORDER_HEAD, LDR_INIT_ORDER_HEAD})
        CHECK(mem.r32(head) == head && mem.r32(head + 4) == head);  // an empty list points at itself
    bool threw = false;
    try { Ldr::map(mem); } catch (const std::runtime_error&) { threw = true; }
    CHECK(threw);  // the region is claimed once
    ldr.sync(mem, {});
    CHECK(mem.r32(LDR_LOAD_ORDER_HEAD) == LDR_LOAD_ORDER_HEAD);
}
static void test_three_lists() {
    Memory mem; Ldr ldr; Ldr::map(mem);
    // Load order exe, a, b; initialization order b, a (b is a's dependency); the exe is not initialized.
    ldr.sync(mem, {module(u"game.exe", 0x400000, -1), module(u"a.dll", 0x10000000, 1), module(u"b.dll", 0x20000000, 0)});
    Ring load = walk(mem, LDR_LOAD_ORDER_HEAD, 0x00), memo = walk(mem, LDR_MEMORY_ORDER_HEAD, 0x08), init = walk(mem, LDR_INIT_ORDER_HEAD, 0x10);
    CHECK(load.ok && memo.ok && init.ok);
    CHECK(load.entries.size() == 3 && memo.entries == load.entries && init.entries.size() == 2);
    CHECK(mem.r32(load.entries[0] + 0x18) == 0x400000 && mem.r32(load.entries[1] + 0x18) == 0x10000000 && mem.r32(load.entries[2] + 0x18) == 0x20000000);
    CHECK(mem.r32(init.entries[0] + 0x18) == 0x20000000 && mem.r32(init.entries[1] + 0x18) == 0x10000000);
    CHECK(unicode(mem, load.entries[1] + 0x2C) == u"a.dll" && unicode(mem, load.entries[1] + 0x24) == u"C:\\game\\a.dll");
    CHECK(mem.r32(load.entries[1] + 0x1C) == 0x10001000 && mem.r32(load.entries[0] + 0x1C) == 0x1234 && mem.r32(load.entries[1] + 0x20) == 0x4000);
    CHECK(mem.r32(load.entries[1] + 0x34) == LDRP_IMAGE_DLL && mem.r(load.entries[1] + 0x38, 2) == 1);
    // MaximumLength covers the terminator; the buffer lives inside the entry's slot.
    CHECK(mem.r(load.entries[1] + 0x2C, 2) == 10 && mem.r(load.entries[1] + 0x2E, 2) == 12);
    CHECK(mem.r32(load.entries[1] + 0x2C + 4) == load.entries[1] + LDR_BASE_NAME_OFFSET);
    CHECK(mem.r32(load.entries[1] + 0x3C) == load.entries[1] + 0x3C);  // HashLinks: empty ring
    CHECK(ldr.entry_of(0x20000000) == load.entries[2] && ldr.entry_of(0x30000000) == 0);
}
static void test_slots() {
    Memory mem; Ldr ldr; Ldr::map(mem);
    LdrModule exe = module(u"game.exe", 0x400000, -1), a = module(u"a.dll", 0x10000000, 0), b = module(u"b.dll", 0x20000000, 1);
    ldr.sync(mem, {exe, a, b});
    uint32_t exe_entry = ldr.entry_of(0x400000), a_entry = ldr.entry_of(0x10000000), b_entry = ldr.entry_of(0x20000000);
    CHECK(exe_entry && a_entry && b_entry && exe_entry != a_entry && a_entry != b_entry);
    ldr.sync(mem, {exe, b});  // a is freed: the others keep their entries
    CHECK(ldr.entry_of(0x400000) == exe_entry && ldr.entry_of(0x20000000) == b_entry && ldr.entry_of(0x10000000) == 0);
    Ring load = walk(mem, LDR_LOAD_ORDER_HEAD, 0);
    CHECK(load.ok && load.entries == std::vector<uint32_t>({exe_entry, b_entry}));
    LdrModule c = module(u"c.dll", 0x30000000, 2);
    ldr.sync(mem, {exe, b, c});  // a new module takes the freed slot
    CHECK(ldr.entry_of(0x30000000) == a_entry);
    Ring init = walk(mem, LDR_INIT_ORDER_HEAD, 0x10);
    CHECK(init.ok && init.entries == std::vector<uint32_t>({b_entry, a_entry}));
    // Removing every module empties all three lists again.
    ldr.sync(mem, {});
    CHECK(mem.r32(LDR_LOAD_ORDER_HEAD) == LDR_LOAD_ORDER_HEAD && mem.r32(LDR_INIT_ORDER_HEAD + 4) == LDR_INIT_ORDER_HEAD);
}
static void test_names_and_capacity() {
    Memory mem; Ldr ldr; Ldr::map(mem);
    LdrModule m = module(u"x.dll", 0x10000000, 0);
    m.base_name = std::u16string(300, u'b'); m.full_name = std::u16string(900, u'f');
    ldr.sync(mem, {m});
    uint32_t entry = ldr.entry_of(0x10000000);
    // Truncated to the buffer, still NUL-terminated and inside the slot.
    CHECK(mem.r(entry + 0x2C, 2) == LDR_BASE_NAME_BYTES - 2 && mem.r(entry + LDR_BASE_NAME_OFFSET + LDR_BASE_NAME_BYTES - 2, 2) == 0);
    CHECK(mem.r(entry + 0x24, 2) == LDR_FULL_NAME_BYTES - 2 && mem.r(entry + LDR_FULL_NAME_OFFSET + LDR_FULL_NAME_BYTES - 2, 2) == 0);
    CHECK(LDR_FULL_NAME_OFFSET + LDR_FULL_NAME_BYTES <= LDR_ENTRY_STRIDE);
    m = module(u"caf\u00e9.dll", 0x10000000, 0);
    ldr.sync(mem, {m});
    CHECK(unicode(mem, entry + 0x2C) == u"caf\u00e9.dll");
    // The table is full at LDR_MAX_MODULES: that many fit, one more is refused by name.
    std::vector<LdrModule> many;
    for (uint32_t i = 0; i < LDR_MAX_MODULES; ++i) many.push_back(module(u"m.dll", 0x10000000 + i * 0x10000, 0));
    ldr.sync(mem, many);
    Ring ring = walk(mem, LDR_LOAD_ORDER_HEAD, 0);
    CHECK(ring.ok && ring.entries.size() == LDR_MAX_MODULES);
    CHECK(mem.mapped(ring.entries.back() + LDR_FULL_NAME_OFFSET + LDR_FULL_NAME_BYTES - 1));
    many.push_back(module(u"m.dll", 0x7F000000, 0));
    bool threw = false;
    try { ldr.sync(mem, many); } catch (const std::runtime_error& e) { threw = std::string(e.what()).find("full") != std::string::npos; }
    CHECK(threw);
}
static void test_guest_wiring() {
    // init_process publishes the region through PEB+0x0C; sync_ldr lists the executable.
    Memory mem; ThunkTable table; Host host; Registry reg; Guest guest(mem, host, reg);
    guest.exe_path = "C:\\games\\Proteus.exe"; guest.image_base = 0x400000; guest.image_size = 0x80000; guest.image_entry = 0x401000;
    guest.sync_ldr();  // before init_process there is no region: nothing is written, nothing throws
    Image img; img.base = 0x400000; img.entry = 0x401000; img.size = 0x80000;
    map_thunk_page(mem, table); Cpu cpu(mem, table);
    init_process(mem, cpu, img);
    CHECK(mem.r32(PEB_ADDR + 0x0C) == LDR_ADDR);
    guest.sync_ldr();
    Ring load = walk(mem, LDR_LOAD_ORDER_HEAD, 0);
    CHECK(load.ok && load.entries.size() == 1);
    CHECK(unicode(mem, load.entries[0] + 0x2C) == u"Proteus.exe" && unicode(mem, load.entries[0] + 0x24) == u"C:\\games\\Proteus.exe");
    CHECK(mem.r32(load.entries[0] + 0x18) == 0x400000 && mem.r32(load.entries[0] + 0x1C) == 0x401000 && mem.r32(load.entries[0] + 0x20) == 0x80000);
    CHECK(walk(mem, LDR_INIT_ORDER_HEAD, 0x10).entries.empty());  // the executable is not in the initialization list
}
static std::vector<uint8_t> slurp(const std::string& path) {
    std::ifstream f(path, std::ios::binary); if (!f) { std::printf("FAIL cannot open %s\n", path.c_str()); std::exit(2); }
    return std::vector<uint8_t>{std::istreambuf_iterator<char>(f), {}};
}
int main(int argc, char** argv) {
    if (argc < 3) { std::printf("usage: x86-ldr <fixture-ldr.exe> <dll dir>\n"); return 2; }
    test_empty_and_header(); test_three_lists(); test_slots(); test_names_and_capacity(); test_guest_wiring();
    std::printf("x86-ldr: host Ldr checks=%d failed=%d\n", checks, failures);
    if (failures) return 1;
    auto file = slurp(argv[1]);
    std::string dir = argv[2];
    DllSource source = [dir](const std::string& name) {
        std::ifstream f(dir + "/" + name, std::ios::binary);
        if (!f) return std::vector<uint8_t>{};
        return std::vector<uint8_t>{std::istreambuf_iterator<char>(f), {}};
    };
    auto r = run_image(file, "Fixture-Ldr.EXE", "\"Fixture-Ldr.EXE\"", nullptr, nullptr, 500ull * 1000 * 1000, source);
    std::printf("play: loaded=%d finished=%d exit=%u base=0x%08x imports=%u bound=%u\n", r.loaded ? 1 : 0, r.finished ? 1 : 0, r.exit_code, r.base, r.imports, r.bound);
    for (const auto& u : r.unresolved) std::printf("play: unresolved %s\n", u.c_str());
    if (!r.fault.empty()) std::printf("play: fault kind=%s eip=0x%08x %s\n", r.fault_kind.c_str(), r.fault_eip, r.fault.c_str());
    if (!r.finished || r.exit_code != 42 || !r.fault.empty() || !r.unresolved.empty()) {
        if (r.finished && (r.exit_code & 0xC0000000u) == 0x40000000u)
            std::printf("x86-ldr: FIRST FAIL id=%u line=%u\n", r.exit_code & 0xFFFFu, (r.exit_code >> 16) & 0x3FFFu);
        else std::printf("x86-ldr: FIRST FAIL id=unavailable (fixture did not return an encoded check failure)\n");
        return 1;
    }
    std::printf("play: ldr fixture ran to exit 42\n");
    return 0;
}
