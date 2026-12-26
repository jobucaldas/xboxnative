// SPDX-License-Identifier: GPL-3.0-or-later
// PEB.Ldr preseed: ntdll.dll and kernel32.dll are InLoadOrder entries 1 and 2
// right after the executable, before any statically imported guest DLL maps.
// Offline: boots a Guest with synthetic PE32 DLLs (no compiler or console),
// walks PEB->Ldr the way a startup stub does, then reads kernel32's in-memory
// export directory at DllBase and calls LoadLibraryW/FreeLibrary/GetProcAddress
// through the addresses it finds there.
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include "../host/x86/x86_guest.h"

using namespace x86;

static int checks, failures;
#define CHECK(value) do { ++checks; if (!(value)) { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #value); } } while (0)

static void put(std::vector<uint8_t>& b, size_t at, uint32_t v, unsigned n) {
    for (unsigned i = 0; i < n; ++i) b[at + i] = uint8_t(v >> (8 * i));
}
// Minimal relocatable PE32 DLL: one RWX section, DllMain = `mov eax,1; ret 12`,
// one HIGHLOW fixup on the dword at RVA 0x1010 (holds preferred + 0x1010).
static std::vector<uint8_t> make_dll(uint32_t preferred) {
    std::vector<uint8_t> f(0x400, 0);
    put(f, 0, 0x5A4D, 2); put(f, 0x3c, 0x40, 4);
    const size_t nt = 0x40, opt = nt + 24;
    put(f, nt, 0x4550, 4); put(f, nt + 4, 0x14c, 2); put(f, nt + 6, 1, 2);
    put(f, nt + 20, 0xe0, 2); put(f, nt + 22, 0x2102, 2);
    put(f, opt, 0x10b, 2); put(f, opt + 16, 0x1000, 4);
    put(f, opt + 28, preferred, 4); put(f, opt + 32, 0x1000, 4); put(f, opt + 36, 0x200, 4);
    put(f, opt + 56, 0x2000, 4); put(f, opt + 60, 0x200, 4);
    put(f, opt + 92, 16, 4);
    put(f, opt + 96 + 5 * 8, 0x1100, 4); put(f, opt + 96 + 5 * 8 + 4, 12, 4);  // base relocations
    const size_t sec = opt + 0xe0;
    std::memcpy(&f[sec], ".text", 5);
    put(f, sec + 8, 0x200, 4); put(f, sec + 12, 0x1000, 4); put(f, sec + 16, 0x200, 4); put(f, sec + 20, 0x200, 4);
    put(f, sec + 36, 0xE0000020, 4);
    const uint8_t code[] = {0xB8, 1, 0, 0, 0, 0xC2, 12, 0};
    std::memcpy(&f[0x200], code, sizeof code);
    put(f, 0x210, preferred + 0x1010, 4);
    put(f, 0x300, 0x1000, 4); put(f, 0x304, 12, 4); put(f, 0x308, 0x3000 | 0x010, 2);  // page 0x1000, HIGHLOW at +0x10
    return f;
}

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
static std::string base_name(Memory& mem, uint32_t entry) {
    uint32_t length = uint32_t(mem.r(entry + 0x2C, 2)), buffer = mem.r32(entry + 0x2C + 4);
    std::string name;
    for (uint32_t i = 0; i < length / 2; ++i) name.push_back(char(mem.r(buffer + i * 2, 2)));
    return name;
}
// A startup stub's export walk: PE header at `base`, export directory from the
// optional header's data directory 0, then a name-table scan. 0 when absent.
static uint32_t find_export(Memory& mem, uint32_t base, const char* want) {
    if (mem.r(base, 2) != 0x5A4D) return 0;
    uint32_t nt = base + mem.r32(base + 0x3c);
    if (mem.r32(nt) != 0x4550 || mem.r(nt + 24, 2) != 0x10b) return 0;
    uint32_t dir_rva = mem.r32(nt + 24 + 96), dir_size = mem.r32(nt + 24 + 100);
    if (!dir_rva || !dir_size) return 0;
    uint32_t dir = base + dir_rva, count = mem.r32(dir + 24);
    uint32_t funcs = base + mem.r32(dir + 28), names = base + mem.r32(dir + 32), ords = base + mem.r32(dir + 36);
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t p = base + mem.r32(names + i * 4);
        std::string name;
        for (char c; (c = char(mem.r8(p++))) != 0;) name.push_back(c);
        if (name != want) continue;
        uint32_t rva = mem.r32(funcs + uint32_t(mem.r(ords + i * 2, 2)) * 4);
        if (rva >= dir_rva && rva - dir_rva < dir_size) return 0;  // a forwarder string, not code
        return base + rva;
    }
    return 0;
}
static void put_wide(Memory& mem, uint32_t at, const char* s) {
    uint32_t i = 0;
    for (; s[i]; ++i) mem.w(at + i * 2, uint8_t(s[i]), 2);
    mem.w(at + i * 2, 0, 2);
}

int main() {
    Memory mem; ThunkTable table; Host host; Registry reg; Guest guest(mem, host, reg);
    guest.exe_path = "C:\\app\\Probe.exe"; guest.cmdline = guest.exe_path;
    guest.image_base = 0x400000; guest.image_size = 0x80000; guest.image_entry = 0x401000;
    // Both guest DLLs prefer the bases the pseudo-modules take.
    std::map<std::string, std::vector<uint8_t>> files = {
        {"pref-a.dll", make_dll(0x68000000)}, {"pref-b.dll", make_dll(0x68010000)}};
    guest.dll_source = [&files](const std::string& name) {
        auto it = files.find(name);
        return it == files.end() ? std::vector<uint8_t>{} : it->second;
    };
    guest.register_all();
    guest.preseed_os_modules(table);
    const uint32_t ntdll = guest.os_modules.at("ntdll.dll"), kernel32 = guest.os_modules.at("kernel32.dll");
    CHECK(ntdll == 0x68000000u && kernel32 == 0x68010000u);

    for (const char* name : {"pref-a.dll", "pref-b.dll"}) {
        uint32_t base = guest.load_guest_dll(nullptr, name, table);
        CHECK(base != 0);
        // Relocated clear of both pseudo-images, with the fixup applied.
        CHECK(base >= 0x68020000u || base + 0x2000 <= 0x68000000u);
        CHECK(mem.r32(base + 0x1010) == base + 0x1010);
        CHECK(guest.dlls.at(name).image.relocations == 1);
    }
    CHECK(guest.dlls.at("pref-a.dll").image.base != guest.dlls.at("pref-b.dll").image.base);

    Image img; img.base = guest.image_base; img.entry = guest.image_entry; img.size = guest.image_size;
    map_thunk_page(mem, table); Cpu cpu(mem, table);
    init_process(mem, cpu, img);
    guest.sync_ldr();

    uint32_t ldr = mem.r32(PEB_ADDR + 0x0C);
    Ring load = walk(mem, ldr + 0x0C, 0x00), memo = walk(mem, ldr + 0x14, 0x08), init = walk(mem, ldr + 0x1C, 0x10);
    CHECK(load.ok && memo.ok && init.ok);
    CHECK(load.entries.size() == 5 && memo.entries == load.entries && init.entries.size() == 4);
    if (load.entries.size() < 5) { std::printf("x86-ldr-preseed: checks=%d failed=%d\n", checks, failures); return 1; }
    CHECK(base_name(mem, load.entries[0]) == "Probe.exe" && mem.r32(load.entries[0] + 0x18) == 0x400000);
    CHECK(base_name(mem, load.entries[1]) == "ntdll.dll" && mem.r32(load.entries[1] + 0x18) == ntdll);
    CHECK(base_name(mem, load.entries[2]) == "kernel32.dll" && mem.r32(load.entries[2] + 0x18) == kernel32);
    CHECK(base_name(mem, load.entries[3]) == "pref-a.dll" && base_name(mem, load.entries[4]) == "pref-b.dll");
    CHECK(mem.r32(init.entries[0] + 0x18) == ntdll && mem.r32(init.entries[1] + 0x18) == kernel32);

    // Index 2 is what a stub takes for kernel32: its export directory resolves
    // the loader entry points to the registered guest thunks.
    const uint32_t k32 = mem.r32(load.entries[2] + 0x18);
    uint32_t addr[8];
    const char* names[8] = {"LoadLibraryA", "LoadLibraryW", "LoadLibraryExA", "LoadLibraryExW",
                            "FreeLibrary", "GetProcAddress", "GetModuleHandleA", "GetModuleHandleW"};
    for (int i = 0; i < 8; ++i) {
        addr[i] = find_export(mem, k32, names[i]);
        CHECK(addr[i] != 0);
        CHECK(addr[i] == guest.os_export_addr(table, "kernel32.dll", Registry::key_sym(names[i])));
    }
    CHECK(find_export(mem, k32, "NotAKernel32Export") == 0);
    CHECK(find_export(mem, ntdll, "LoadLibraryW") == 0);

    // Call them as the stub would. Scratch memory holds the argument strings.
    const uint32_t scratch = 0x01000000;
    mem.map(scratch, 0x1000, PROT_R | PROT_W);
    put_wide(mem, scratch, "pref-a.dll");
    put_wide(mem, scratch + 0x100, "kernel32.dll");
    mem.write_bytes(scratch + 0x200, "LoadLibraryW", 13);
    const uint32_t a = guest.dlls.at("pref-a.dll").image.base;
    CHECK(cpu.call(addr[1], {scratch}) == a);                          // LoadLibraryW: refcount 2
    CHECK(cpu.call(addr[7], {scratch + 0x100}) == kernel32);           // GetModuleHandleW
    CHECK(cpu.call(addr[5], {kernel32, scratch + 0x200}) == addr[1]);  // GetProcAddress == export table entry
    CHECK(cpu.call(addr[4], {a}) == 1 && guest.dlls.count("pref-a.dll") == 1);  // FreeLibrary: refcount 1
    CHECK(cpu.call(addr[4], {a}) == 1 && guest.dlls.count("pref-a.dll") == 0);  // FreeLibrary: unmapped
    guest.sync_ldr();
    CHECK(walk(mem, ldr + 0x0C, 0x00).entries.size() == 4);
    CHECK(find_export(mem, mem.r32(walk(mem, ldr + 0x0C, 0x00).entries[2] + 0x18), "FreeLibrary") == addr[4]);

    std::printf("x86-ldr-preseed: checks=%d failed=%d\n", checks, failures);
    return failures ? 1 : 0;
}
