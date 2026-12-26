// SPDX-License-Identifier: GPL-3.0-or-later
// Wave 12B loader checks: 32-bit Windows OptIn DEP in Memory (lazy PROT_X promotion),
// the DllCharacteristics field load_pe32 parses, and nested importer-directory DLL
// dependency resolution in load_dll.
#include <cstdio>
#include <cstring>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>
#include "../host/x86/x86_guest.h"
using namespace x86;

static int failures = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #cond); ++failures; } } while (0)

// A PE32 DLL with one readable, writable data section (RVA 0x1000, nothing executes).
// exports: name -> RVA, all outside the export directory so none is a forwarder.
// imports: one descriptor per (dll, symbol); import i's IAT slot is at RVA iat_rva(i).
struct Export { std::string name; uint32_t rva; };
struct Import { std::string dll, sym; };
static uint32_t iat_rva(unsigned i) { return 0x1580 + 0x10 * i; }
static std::vector<uint8_t> make_dll(uint32_t base, const std::string& self, const std::vector<Export>& exports,
                                     const std::vector<Import>& imports, uint16_t dll_chars = 0) {
    std::vector<uint8_t> f(0x1200, 0);
    auto put = [&f](size_t at, uint32_t v, int n) { for (int i = 0; i < n; ++i) f[at + i] = uint8_t(v >> (8 * i)); };
    auto str = [&f](size_t at, const std::string& v) { std::memcpy(&f[at], v.c_str(), v.size() + 1); };
    auto at = [](uint32_t rva) { return size_t(rva - 0x1000 + 0x200); };  // section RVA 0x1000 is file 0x200
    put(0, 0x5a4d, 2); put(0x3c, 0x80, 4);
    put(0x80, 0x4550, 4); put(0x84, 0x14c, 2); put(0x86, 1, 2); put(0x94, 224, 2); put(0x96, 0x2102, 2);
    const size_t opt = 0x98;
    put(opt, 0x10b, 2); put(opt + 28, base, 4); put(opt + 32, 0x1000, 4); put(opt + 36, 0x200, 4);
    put(opt + 56, 0x2000, 4); put(opt + 60, 0x200, 4); put(opt + 70, dll_chars, 2); put(opt + 92, 16, 4);
    if (!exports.empty()) { put(opt + 96, 0x1200, 4); put(opt + 100, 40, 4); }
    if (!imports.empty()) { put(opt + 104, 0x1400, 4); put(opt + 108, uint32_t(20 * (imports.size() + 1)), 4); }
    const size_t sec = opt + 224;
    std::memcpy(&f[sec], ".data", 5); put(sec + 8, 0x1000, 4); put(sec + 12, 0x1000, 4);
    put(sec + 16, 0x1000, 4); put(sec + 20, 0x200, 4); put(sec + 36, 0xc0000040u, 4);
    if (!exports.empty()) {
        const size_t n = exports.size(), dir = at(0x1200);
        put(dir + 12, 0x1380, 4); put(dir + 16, 1, 4); put(dir + 20, uint32_t(n), 4); put(dir + 24, uint32_t(n), 4);
        put(dir + 28, 0x1240, 4); put(dir + 32, 0x1260, 4); put(dir + 36, 0x1280, 4);
        for (size_t i = 0; i < n; ++i) {
            put(at(0x1240 + uint32_t(4 * i)), exports[i].rva, 4);
            put(at(0x1260 + uint32_t(4 * i)), 0x12a0 + uint32_t(0x10 * i), 4);
            put(at(0x1280 + uint32_t(2 * i)), uint32_t(i), 2);
            str(at(0x12a0 + uint32_t(0x10 * i)), exports[i].name);
        }
        str(at(0x1380), self);
    }
    for (size_t i = 0; i < imports.size(); ++i) {
        const uint32_t desc = 0x1400 + uint32_t(20 * i), ilt = 0x1500 + uint32_t(0x10 * i), iat = iat_rva(unsigned(i));
        const uint32_t hint = 0x1600 + uint32_t(0x40 * i), dll = hint + 0x20;
        put(at(desc), ilt, 4); put(at(desc) + 12, dll, 4); put(at(desc) + 16, iat, 4);
        put(at(ilt), hint, 4); put(at(iat), hint, 4);
        put(at(hint), 0, 2); str(at(hint + 2), imports[i].sym); str(at(dll), imports[i].dll);
    }
    return f;
}

static bool fetch_faults(Memory& mem, uint32_t addr) {
    try { mem.fetch8(addr); } catch (const Fault& fault) { return fault.kind == FaultKind::ExecuteViolation; }
    return false;
}

// OptIn DEP: strict W^X by default; with dep_optin_off a fetch from a readable page promotes only that page.
static void dep_checks() {
    Memory mem;
    mem.map(0x10000, 0x2000, PROT_R | PROT_W);  // pages A (0x10000) and B (0x11000): readable data
    mem.map(0x12000, 0x1000, PROT_W);           // page C: not readable
    CHECK(!mem.dep_optin_off);                  // strict unless a loader opts out
    CHECK(fetch_faults(mem, 0x10000));
    CHECK(!mem.range_accessible(0x10000, 16, PROT_X));
    CHECK(!(mem.protect_of(0x10000) & PROT_X));

    mem.dep_optin_off = true;
    CHECK(mem.range_accessible(0x10000, 0x2000, PROT_X));   // readable pages accept an execute-range check
    CHECK(!mem.range_accessible(0x12000, 16, PROT_X));      // unreadable page: no
    CHECK(!mem.range_accessible(0x20000, 16, PROT_X));      // unmapped page: no
    CHECK(!mem.range_accessible(0x10ff0, 0x2000, PROT_X));  // runs from B into unreadable C: no
    CHECK(!(mem.protect_of(0x11000) & PROT_X));             // the range check never promotes
    mem.w8(0x10000, 0x90);
    CHECK(mem.fetch8(0x10000) == 0x90);                     // lazy promotion on the first fetch
    CHECK(mem.protect_of(0x10000) & PROT_X);
    CHECK(!(mem.protect_of(0x11000) & PROT_X));             // the unexecuted neighbour keeps its data protection
    CHECK(!(mem.protect_of(0x12000) & PROT_X));
    CHECK(fetch_faults(mem, 0x12000));                      // not readable: still a violation
    CHECK(fetch_faults(mem, 0x20000));                      // unmapped: still a violation
    CHECK(!(mem.protect_of(0x12000) & PROT_X));
}

// Lazy promotion must invalidate translated blocks that store to the promoted page: a translated writer
// block compiled while the page was plain data has to be retranslated once the page holds executed code,
// or its next store would leave the executed code stale.
static void dbt_checks() {
    Memory mem; ThunkTable table; table.base = 0x7FFE0000; map_thunk_page(mem, table);
    if (!mem.base()) { std::printf("SKIP DBT promotion coherence: no reserved-base memory\n"); return; }
    Cpu cpu(mem, table); cpu.dbt_enabled = true;
    constexpr uint32_t CODE = 0x10000, P = 0x20000, STACK = 0x30000;
    mem.map(CODE, Memory::PAGE, PROT_R | PROT_W); mem.map(P, Memory::PAGE, PROT_R | PROT_W); mem.map(STACK, Memory::PAGE, PROT_R | PROT_W);
    const uint8_t writer[] = {0x89, 0x05, 0x01, 0x00, 0x02, 0x00, 0xF4};  // mov [P+1], eax; hlt
    mem.write_bytes(CODE, writer, sizeof writer); mem.protect(CODE, Memory::PAGE, PROT_R | PROT_X);
    const uint8_t stub[] = {0xB8, 0, 0, 0, 0, 0xC3};                      // mov eax, imm32 (the writer sets it); ret
    mem.write_bytes(P, stub, sizeof stub);
    mem.dep_optin_off = true;
    // Runs from `eip`; a `ret` from P lands on the hlt at CODE+6, as the writer's own fall-through does.
    auto run = [&](uint32_t eip) {
        cpu.eip = eip; cpu.exited = false; cpu.depth = 0; cpu.reg[ESP] = STACK + Memory::PAGE - 16;
        mem.w32(cpu.reg[ESP], CODE + 6);
        try { cpu.run(0); } catch (const Fault& f) { return f.kind == FaultKind::Unsupported && f.eip == CODE + 6; }
        return false;
    };
    cpu.reg[EAX] = 11;
    CHECK(run(CODE) && mem.r8(P + 1) == 11 && cpu.translated_blocks > 0);  // the writer block is translated while P is data
    CHECK(!(mem.protect_of(P) & PROT_X));
    const uint32_t generation = mem.page_generation(P);
    CHECK(run(P) && cpu.reg[EAX] == 11);                                    // executing P promotes it
    CHECK((mem.protect_of(P) & PROT_X) && mem.page_generation(P) != generation);
    cpu.reg[EAX] = 22;
    CHECK(run(CODE) && mem.r8(P + 1) == 22);                                // the same writer block rewrites P
    CHECK(run(P) && cpu.reg[EAX] == 22);                                    // not the stale 11
}

// load_pe32 records the optional header's DllCharacteristics.
static void characteristics_checks() {
    Memory mem; mem.map(0x1000, 0x30000, PROT_R | PROT_W);
    ThunkTable table; map_thunk_page(mem, table);
    Registry reg;
    Image plain = load_pe32(mem, table, reg, make_dll(0x300A0000u, "plain.dll", {}, {}, 0x0000));
    CHECK(plain.base == 0x300A0000u && plain.dll_characteristics == 0x0000);
    Image nx = load_pe32(mem, table, reg, make_dll(0x300B0000u, "nx.dll", {}, {}, 0x0100));
    CHECK(nx.base == 0x300B0000u && nx.dll_characteristics == 0x0100);
    CHECK((nx.dll_characteristics & 0x0100u) != 0 && (plain.dll_characteristics & 0x0100u) == 0);
}

static uint32_t slot(Memory& mem, const std::map<std::string, Dll>& loaded, const std::string& key, unsigned i) {
    return mem.r32(loaded.at(key).image.base + iat_rva(i));
}
static bool contains(const std::vector<std::string>& v, const std::string& s) {
    for (const auto& e : v) if (e == s) return true;
    return false;
}

// Nested importer directory: "bin/a.dll" finds "b.dll" as "bin/b.dll" first, then falls back to the bare name.
static void nested_checks() {
    Memory mem; mem.map(0x1000, 0x30000, PROT_R | PROT_W);
    ThunkTable table; map_thunk_page(mem, table);
    Registry reg;
    std::map<std::string, std::vector<uint8_t>> files = {
        {"bin/a.dll", make_dll(0x30000000u, "a.dll", {{"afn", 0x1100}}, {{"b.dll", "bdata"}, {"c.dll", "cfn"}})},
        {"bin/b.dll", make_dll(0x30010000u, "b.dll", {{"bdata", 0x1100}}, {})},   // the importer's neighbour
        {"b.dll", make_dll(0x30020000u, "b.dll", {{"bdata", 0x1110}}, {})},       // the bare-name copy: must lose
        {"c.dll", make_dll(0x30030000u, "c.dll", {{"cfn", 0x1120}}, {})},         // no bin/c.dll: the fallback
        {"bin/x.dll", make_dll(0x30040000u, "x.dll", {}, {{"b.dll", "bdata"}})},
        {"root.dll", make_dll(0x30050000u, "root.dll", {}, {{"b.dll", "bdata"}})},
        {"c:/ext/ext.dll", make_dll(0x30060000u, "ext.dll", {}, {{"b.dll", "bdata"}})},
        {"bin/p.dll", make_dll(0x30070000u, "p.dll", {{"pfn", 0x1100}}, {{"q.dll", "qfn"}})},
        {"bin/q.dll", make_dll(0x30080000u, "q.dll", {{"qfn", 0x1100}}, {{"p.dll", "pfn"}})},
        {"bin/y.dll", make_dll(0x30090000u, "y.dll", {}, {{"b2.dll", "fn"}})},
        {"bin/b2.dll", std::vector<uint8_t>(0x40, 0)},                            // not a PE: the nested dependency fails
    };
    std::vector<std::string> asked;
    DllSource source = [&](const std::string& name) {
        asked.push_back(name);
        auto f = files.find(name);
        return f == files.end() ? std::vector<uint8_t>{} : f->second;
    };
    auto count = [&](const std::string& s) { size_t n = 0; for (const auto& e : asked) n += e == s; return n; };
    std::map<std::string, Dll> loaded;
    std::vector<std::string> order;

    // 1. bin/a.dll -> bin/b.dll (before any root b.dll), and c.dll from the root when bin/c.dll is absent.
    load_dll(mem, table, reg, files["bin/a.dll"], source, loaded, 0, &order, nullptr, "bin/a.dll");
    CHECK(asked == (std::vector<std::string>{"bin/b.dll", "bin/c.dll", "c.dll"}));
    CHECK(loaded.size() == 3 && loaded.count("bin/a.dll") && loaded.count("bin/b.dll") && loaded.count("c.dll"));
    CHECK(!loaded.count("b.dll") && count("b.dll") == 0);
    CHECK(order == (std::vector<std::string>{"bin/b.dll", "c.dll"}));
    CHECK(loaded.at("bin/b.dll").host_name == "bin/b.dll" && loaded.at("c.dll").host_name == "c.dll");
    const uint32_t bdata = loaded.at("bin/b.dll").image.base + 0x1100;
    CHECK(slot(mem, loaded, "bin/a.dll", 0) == bdata && slot(mem, loaded, "bin/a.dll", 0) != 0xCCCCCCCCu);  // the data export, not a fault stub
    CHECK(slot(mem, loaded, "bin/a.dll", 1) == loaded.at("c.dll").image.base + 0x1120);
    CHECK(loaded.at("bin/a.dll").image.unresolved.empty() && loaded.at("bin/a.dll").image.bound == 2);
    CHECK(loaded.at("bin/b.dll").refs == 1 && loaded.at("c.dll").refs == 1);

    // 2. A second importer in bin/ reuses the loaded neighbour: one more reference, no second read, same address.
    load_dll(mem, table, reg, files["bin/x.dll"], source, loaded, 0, &order, nullptr, "bin/x.dll");
    CHECK(count("bin/b.dll") == 1 && !loaded.count("b.dll"));
    CHECK(loaded.at("bin/b.dll").refs == 2);
    CHECK(slot(mem, loaded, "bin/x.dll", 0) == bdata);
    CHECK(order == (std::vector<std::string>{"bin/b.dll", "c.dll"}));  // a reuse is not a new load

    // 3. An external importer (a ':' in its key) never searches a sibling directory: it takes the bare name.
    CHECK(!loaded.count("b.dll"));
    load_dll(mem, table, reg, files["c:/ext/ext.dll"], source, loaded, 0, &order, nullptr, "c:/ext/ext.dll");
    CHECK(!contains(asked, "c:/ext/b.dll") && count("b.dll") == 1 && loaded.count("b.dll"));
    CHECK(slot(mem, loaded, "c:/ext/ext.dll", 0) == loaded.at("b.dll").image.base + 0x1110);
    CHECK(order == (std::vector<std::string>{"bin/b.dll", "c.dll", "b.dll"}));

    // 4. A root importer (no directory) takes the bare name, which is loaded already: a reference, no read.
    load_dll(mem, table, reg, files["root.dll"], source, loaded, 0, &order, nullptr, "root.dll");
    CHECK(count("b.dll") == 1 && loaded.at("b.dll").refs == 2);
    CHECK(slot(mem, loaded, "root.dll", 0) == loaded.at("b.dll").image.base + 0x1110);
    CHECK(slot(mem, loaded, "root.dll", 0) != bdata);

    // 5. A nested cycle: bin/p.dll <-> bin/q.dll resolves the back edge against the in-progress bin/p.dll mapping.
    const size_t before = loaded.size();
    load_dll(mem, table, reg, files["bin/p.dll"], source, loaded, 0, &order, nullptr, "bin/p.dll");
    CHECK(loaded.size() == before + 2 && loaded.count("bin/p.dll") && loaded.count("bin/q.dll"));
    CHECK(!loaded.count("p.dll") && !loaded.count("q.dll"));
    CHECK(count("bin/q.dll") == 1 && count("bin/p.dll") == 0);  // p came from the caller, never from the source
    CHECK(loaded.at("bin/p.dll").image.base == 0x30070000u && loaded.at("bin/q.dll").image.base == 0x30080000u);
    CHECK(slot(mem, loaded, "bin/p.dll", 0) == 0x30080000u + 0x1100);
    CHECK(slot(mem, loaded, "bin/q.dll", 0) == 0x30070000u + 0x1100);
    CHECK(loaded.at("bin/p.dll").refs == 2);  // q's back edge took a reference

    // 6. A failing nested dependency rolls the whole load back: nothing stays mapped or in the tables.
    const size_t kept = loaded.size(), order_kept = order.size();
    bool threw = false;
    try { load_dll(mem, table, reg, files["bin/y.dll"], source, loaded, 0, &order, nullptr, "bin/y.dll"); }
    catch (const std::exception&) { threw = true; }
    CHECK(threw && loaded.size() == kept && order.size() == order_kept);
    CHECK(!loaded.count("bin/y.dll") && !loaded.count("bin/b2.dll") && count("bin/b2.dll") == 1);
    CHECK(!mem.mapped(0x30090000u));
}

int main() {
    dep_checks();
    dbt_checks();
    characteristics_checks();
    nested_checks();
    if (failures == 0) std::printf("X86-WAVE12B-LOADER-DEP PASS\n");
    return failures ? 1 : 0;
}
