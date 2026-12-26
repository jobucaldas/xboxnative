// SPDX-License-Identifier: GPL-3.0-or-later
// Offline regression test for two loader/CRT gaps:
//  (a) a dynamic LoadLibrary registers and attaches every dependency it maps, dependency first, and never
//      re-attaches a module that is already attached;
//  (b) msvcrt's legacy locale variables are writable data cells (an Interlocked update on one must work).
// The DLLs are built by hand (a code section, a data section, one import, one export, a DllMain that stamps a
// counter), so no toolchain is needed.
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include "../host/x86/x86_guest.h"
using namespace x86;

static int checks, failures;
#define CHECK(cond) do { ++checks; if (!(cond)) { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #cond); } } while (0)

constexpr uint32_t kCounter = 0x2e000;  // total DllMain attach calls so far
constexpr uint32_t kStack = 0x2f000;

// A PE32 DLL: DllMain bumps kCounter and stores the new value at `slot`. It exports `export_fn` and, when
// `import_dll` is set, imports `import_fn` from it. The IAT lives in its own page, as in a real image: the
// loader leaves it read-only after binding, so it must not share a page with code.
//   .text (RVA 0x1000, file 0x200): 0x00 DllMain, 0x40 export stub
//   .rdata (RVA 0x2000, file 0x400): 0x00 export dir, 0x30 EAT/names/ordinals, 0x60 strings,
//                                    0x100 import dir, 0x140 INT, 0x148 IAT, 0x190 DLL name, 0x1A0 hint+name
static std::vector<uint8_t> make_dll(uint32_t base, uint32_t slot, const std::string& self, const std::string& export_fn,
                                     const std::string& import_dll, const std::string& import_fn,
                                     uint32_t load_name = 0, uint32_t load_fn_ptr = 0) {
    std::vector<uint8_t> f(0x600, 0);
    auto put = [&f](size_t at, uint32_t v, int n) { for (int i = 0; i < n; ++i) f[at + i] = uint8_t(v >> (8 * i)); };
    auto str = [&f](size_t at, const std::string& s) { std::memcpy(&f[at], s.c_str(), s.size() + 1); };
    put(0, 0x5a4d, 2); put(0x3c, 0x80, 4);
    put(0x80, 0x4550, 4); put(0x84, 0x14c, 2); put(0x86, 2, 2); put(0x94, 224, 2); put(0x96, 0x2102, 2);
    const size_t opt = 0x98;
    put(opt, 0x10b, 2); put(opt + 16, 0x1000, 4);  // AddressOfEntryPoint = DllMain
    put(opt + 28, base, 4); put(opt + 32, 0x1000, 4); put(opt + 36, 0x200, 4);
    put(opt + 56, 0x3000, 4); put(opt + 60, 0x200, 4); put(opt + 92, 16, 4);
    put(opt + 96, 0x2000, 4); put(opt + 100, 0x30, 4);                              // export directory
    if (!import_dll.empty()) { put(opt + 104, 0x2100, 4); put(opt + 108, 0x28, 4); }  // import directory
    const size_t sec = opt + 224;
    std::memcpy(&f[sec], ".text", 5); put(sec + 8, 0x100, 4); put(sec + 12, 0x1000, 4);
    put(sec + 16, 0x200, 4); put(sec + 20, 0x200, 4); put(sec + 36, 0x60000020u, 4);
    std::memcpy(&f[sec + 40], ".rdata", 6); put(sec + 40 + 8, 0x200, 4); put(sec + 40 + 12, 0x2000, 4);
    put(sec + 40 + 16, 0x200, 4); put(sec + 40 + 20, 0x400, 4); put(sec + 40 + 36, 0x40000040u, 4);
    const size_t t = 0x200, d = 0x400;
    if (load_name && load_fn_ptr) {
        // push load_name; call [load_fn_ptr]; mov eax,[c]; inc eax; mov [c],eax; mov [slot],eax; mov eax,1; ret 12
        const uint8_t loader[] = {0x68, 0, 0, 0, 0, 0xFF, 0x15, 0, 0, 0, 0,
                                  0xA1, 0, 0, 0, 0, 0x40, 0xA3, 0, 0, 0, 0, 0xA3, 0, 0, 0, 0,
                                  0xB8, 1, 0, 0, 0, 0xC2, 0x0C, 0};
        std::memcpy(&f[t], loader, sizeof loader);
        put(t + 1, load_name, 4); put(t + 7, load_fn_ptr, 4);
        put(t + 12, kCounter, 4); put(t + 18, kCounter, 4); put(t + 23, slot, 4);
    } else {
        const uint8_t code[] = {0xA1, 0, 0, 0, 0, 0x40, 0xA3, 0, 0, 0, 0, 0xA3, 0, 0, 0, 0,
                                0xB8, 1, 0, 0, 0, 0xC2, 0x0C, 0};  // mov eax,[c]; inc eax; mov [c],eax; mov [slot],eax; mov eax,1; ret 12
        std::memcpy(&f[t], code, sizeof code);
        put(t + 1, kCounter, 4); put(t + 7, kCounter, 4); put(t + 12, slot, 4);
    }
    f[t + 0x40] = 0x31; f[t + 0x41] = 0xC0; f[t + 0x42] = 0xC3;  // xor eax,eax; ret
    put(d + 12, 0x2060, 4); put(d + 16, 1, 4);                   // export dir: name, ordinal base
    put(d + 20, 1, 4); put(d + 24, 1, 4);                        // functions, names
    put(d + 28, 0x2030, 4); put(d + 32, 0x2034, 4); put(d + 36, 0x2038, 4);
    put(d + 0x30, 0x1040, 4); put(d + 0x34, 0x2070, 4); put(d + 0x38, 0, 2);
    str(d + 0x60, self); str(d + 0x70, export_fn);
    if (!import_dll.empty()) {
        put(d + 0x100, 0x2140, 4); put(d + 0x100 + 12, 0x2190, 4); put(d + 0x100 + 16, 0x2148, 4);
        put(d + 0x140, 0x21A0, 4); put(d + 0x148, 0x21A0, 4);
        str(d + 0x190, import_dll); put(d + 0x1A0, 0, 2); str(d + 0x1A2, import_fn);
    }
    return f;
}

int main() {
    Memory mem; mem.map(0x1000, 0x30000, PROT_R | PROT_W);
    ThunkTable table; map_thunk_page(mem, table);
    Host host; Registry reg;
    Guest guest(mem, host, reg); guest.cur_teb = 0x1000;
    guest.register_all();
    Cpu cpu(mem, table); cpu.reg[ESP] = kStack; cpu.fs_base = 0x1000;

    // (a) top imports mid imports leaf; other imports leaf. Slots hold each DllMain's attach sequence number.
    constexpr uint32_t kLeaf = 0x2e010, kMid = 0x2e014, kTop = 0x2e018, kOther = 0x2e01c;
    std::vector<std::string> asked;
    guest.dll_source = [&](const std::string& name) {
        asked.push_back(name);
        if (name == "leaf.dll") return make_dll(0x30000000u, kLeaf, "leaf.dll", "leaffn", "", "");
        if (name == "mid.dll") return make_dll(0x30010000u, kMid, "mid.dll", "midfn", "leaf.dll", "leaffn");
        if (name == "top.dll") return make_dll(0x30020000u, kTop, "top.dll", "topfn", "mid.dll", "midfn");
        if (name == "other.dll") return make_dll(0x30030000u, kOther, "other.dll", "otherfn", "leaf.dll", "leaffn");
        return std::vector<uint8_t>{};
    };
    const uint32_t top = guest.load_guest_dll(&cpu, "top.dll", table);
    CHECK(top == 0x30020000u);
    CHECK(mem.r32(kCounter) == 3);                                   // each DllMain ran exactly once
    CHECK(mem.r32(kLeaf) == 1 && mem.r32(kMid) == 2 && mem.r32(kTop) == 3);  // dependencies first
    CHECK((guest.dll_order == std::vector<std::string>{"leaf.dll", "mid.dll", "top.dll"}));
    CHECK(guest.dll_entries.count("leaf.dll") && guest.dll_entries.count("mid.dll") && guest.dll_entries.count("top.dll"));
    CHECK(guest.module_by_name("leaf.dll", table) == 0x30000000u && guest.module_by_name("mid.dll", table) == 0x30010000u);

    // A second importer of an attached module attaches only itself.
    const uint32_t other = guest.load_guest_dll(&cpu, "other.dll", table);
    CHECK(other == 0x30030000u);
    CHECK(mem.r32(kCounter) == 4 && mem.r32(kOther) == 4 && mem.r32(kLeaf) == 1);
    CHECK(guest.dll_order.size() == 4 && guest.dll_order.back() == "other.dll");
    // Loading an already-loaded module again attaches nothing.
    CHECK(guest.load_guest_dll(&cpu, "top.dll", table) == top && mem.r32(kCounter) == 4);
    CHECK(guest.load_guest_dll(&cpu, "mid.dll", table) == 0x30010000u && mem.r32(kCounter) == 4);

    // (a2) Nested LoadLibraryA from DllMain during both run_dll_mains and run_new_dll_mains.
    // Force dll_order reallocation by shrinking before each call; each module must attach once.
    {
        Memory m2; m2.map(0x1000, 0x30000, PROT_R | PROT_W);
        ThunkTable t2; map_thunk_page(m2, t2);
        Host h2; Registry r2;
        Guest g2(m2, h2, r2); g2.cur_teb = 0x1000;
        g2.register_all();
        Cpu c2(m2, t2); c2.reg[ESP] = kStack; c2.fs_base = 0x1000;
        constexpr uint32_t kLoadFn = 0x2e040, kStr1 = 0x2e050, kStr2 = 0x2e060;
        constexpr uint32_t kBoot = 0x2e020, kChild1 = 0x2e024, kDyn = 0x2e028, kChild2 = 0x2e02c;
        const auto ll = r2.map.find({"kernel32.dll", Registry::key_sym("LoadLibraryA")});
        CHECK(ll != r2.map.end());
        const uint32_t ll_thunk = t2.add(Thunk{"kernel32.dll", "LoadLibraryA", ll->second.conv, ll->second.argc, ll->second.fn});
        m2.w32(kLoadFn, ll_thunk);
        m2.write_bytes(kStr1, "child1.dll", 11);
        m2.write_bytes(kStr2, "child2.dll", 11);
        g2.dll_source = [&](const std::string& name) {
            if (name == "boot.dll") return make_dll(0x31000000u, kBoot, "boot.dll", "bootfn", "", "", kStr1, kLoadFn);
            if (name == "child1.dll") return make_dll(0x31010000u, kChild1, "child1.dll", "c1fn", "", "");
            if (name == "dyn.dll") return make_dll(0x31020000u, kDyn, "dyn.dll", "dynfn", "", "", kStr2, kLoadFn);
            if (name == "child2.dll") return make_dll(0x31030000u, kChild2, "child2.dll", "c2fn", "", "");
            return std::vector<uint8_t>{};
        };
        CHECK(g2.load_guest_dll(nullptr, "boot.dll", t2) == 0x31000000u);
        g2.dll_order.shrink_to_fit();
        g2.run_dll_mains(c2, 1);
        CHECK(m2.r32(kCounter) == 2 && m2.r32(kChild1) == 1 && m2.r32(kBoot) == 2);
        CHECK((g2.dll_order == std::vector<std::string>{"boot.dll", "child1.dll"}));
        g2.dll_order.shrink_to_fit();
        CHECK(g2.load_guest_dll(&c2, "dyn.dll", t2) == 0x31020000u);
        CHECK(m2.r32(kCounter) == 4 && m2.r32(kChild2) == 3 && m2.r32(kDyn) == 4);
        CHECK((g2.dll_order == std::vector<std::string>{"boot.dll", "child1.dll", "dyn.dll", "child2.dll"}));
    }

    // (b) legacy msvcrt locale variables are writable data cells, not RX thunks.
    auto cell = [&](const char* name) {
        auto it = reg.data.find({"msvcrt.dll", Registry::key_sym(name)});
        CHECK(it != reg.data.end());
        return it == reg.data.end() ? 0u : it->second;
    };
    CHECK(reg.map.find({"msvcrt.dll", Registry::key_sym("__lc_codepage")}) == reg.map.end());
    const uint32_t codepage = cell("__lc_codepage"), setlc = cell("__setlc_active"), unguarded = cell("__unguarded_readlc_active");
    const uint32_t collate = cell("__lc_collate_cp"), handles = cell("__lc_handle");
    for (uint32_t a : {codepage, setlc, unguarded, collate}) {
        CHECK(a && mem.range_accessible(a, 4, PROT_W) && !(mem.protect_of(a) & PROT_X) && mem.r32(a) == 0);
        mem.w32(a, 0x1252); CHECK(mem.r32(a) == 0x1252); mem.w32(a, 0);
    }
    CHECK(handles && mem.range_accessible(handles, 24, PROT_W) && !(mem.protect_of(handles) & PROT_X));
    for (uint32_t i = 0; i < 6; ++i) { CHECK(mem.r32(handles + i * 4) == 0); mem.w32(handles + i * 4, i + 1); }
    for (uint32_t i = 0; i < 6; ++i) CHECK(mem.r32(handles + i * 4) == i + 1);
    auto interlocked = reg.map.find({"kernel32.dll", Registry::key_sym("InterlockedIncrement")});
    CHECK(interlocked != reg.map.end());
    if (interlocked != reg.map.end()) {
        mem.w32(cpu.reg[ESP] + 4, unguarded);
        CHECK(interlocked->second.fn(cpu) == 1 && mem.r32(unguarded) == 1);
        CHECK(interlocked->second.fn(cpu) == 2 && mem.r32(unguarded) == 2);
    }

    std::printf("x86-dyn-dllmain: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
