// SPDX-License-Identifier: GPL-3.0-or-later
// Offline regression test for three PE32 loader and TLS contracts, on hand-built images (no toolchain):
//  (1) LoadLibraryEx with the data-file / image-resource flags maps a resource view only: no imports bound, no
//      entry point run, base|1 or base|2 handle that the resource APIs, GetModuleFileName and FreeLibrary mask;
//      an image without IMAGE_FILE_DLL never gets a DllMain call; the running executable is never mapped twice;
//  (2) the main executable owns TLS slot 0, loaded DLLs follow in load order;
//  (3) an import descriptor with OriginalFirstThunk == 0 still rebinds to a guest DLL.
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include "../host/x86/x86_play.h"
using namespace x86;

static int checks, failures;
#define CHECK(cond) do { ++checks; if (!(cond)) { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #cond); } } while (0)

constexpr uint32_t kCounter = 0x2e000;  // DllMain / entry-point calls counted by the test images
constexpr uint32_t kStack = 0x2f000;

struct Spec {
    uint32_t base = 0x30000000u;
    bool dll = true;                // IMAGE_FILE_DLL
    bool counter = false;           // entry point bumps kCounter, then returns 1
    std::string self = "x.dll";
    std::string import_dll;         // imports "fn" from it
    bool oft_zero = false;          // OriginalFirstThunk == 0: the names live in FirstThunk
    bool tls = false;
    bool resource = false;          // RCDATA #10 / id #1 / lang 0x409 = "datafile-ok"
    bool exe_probe = false;         // entry: call [IAT]; (exe TLS index << 8) + (DLL TLS index << 4) + result
    uint32_t probe_dll_index = 0;   // absolute address of the DLL's TLS index variable
};
// .text 0x1000 (file 0x200): 0x00 entry, 0x40 export "fn" (returns 5)
// .rdata 0x2000 (file 0x400): 0x00 export dir, 0x30 EAT/names/ordinals, 0x40 names, 0x80 resources, 0x100 import dir,
//                             0x140 INT, 0x148 IAT, 0x190 DLL name, 0x1A0 hint+name
// .data 0x3000 (file 0x600): 0x00 TLS template, 0x10 TLS index, 0x20 TLS callbacks (empty), 0x40 IMAGE_TLS_DIRECTORY32
static std::vector<uint8_t> make_pe(const Spec& s) {
    std::vector<uint8_t> f(0x800, 0);
    auto put = [&f](size_t at, uint32_t v, int n) { for (int i = 0; i < n; ++i) f[at + i] = uint8_t(v >> (8 * i)); };
    auto str = [&f](size_t at, const std::string& v) { std::memcpy(&f[at], v.c_str(), v.size() + 1); };
    put(0, 0x5a4d, 2); put(0x3c, 0x80, 4);
    put(0x80, 0x4550, 4); put(0x84, 0x14c, 2); put(0x86, 3, 2); put(0x94, 224, 2); put(0x96, s.dll ? 0x2102 : 0x0102, 2);
    const size_t opt = 0x98;
    put(opt, 0x10b, 2); put(opt + 16, 0x1000, 4);
    put(opt + 28, s.base, 4); put(opt + 32, 0x1000, 4); put(opt + 36, 0x200, 4);
    put(opt + 56, 0x4000, 4); put(opt + 60, 0x200, 4); put(opt + 92, 16, 4);
    put(opt + 96, 0x2000, 4); put(opt + 100, 0x30, 4);                                         // export
    if (!s.import_dll.empty()) { put(opt + 104, 0x2100, 4); put(opt + 108, 0x28, 4); }           // import
    if (s.resource) { put(opt + 112, 0x2080, 4); put(opt + 116, 0x70, 4); }                      // resource
    if (s.tls) { put(opt + 96 + 9 * 8, 0x3040, 4); put(opt + 100 + 9 * 8, 24, 4); }              // tls
    const size_t sec = opt + 224;
    std::memcpy(&f[sec], ".text", 5); put(sec + 8, 0x100, 4); put(sec + 12, 0x1000, 4);
    put(sec + 16, 0x200, 4); put(sec + 20, 0x200, 4); put(sec + 36, 0x60000020u, 4);
    std::memcpy(&f[sec + 40], ".rdata", 6); put(sec + 48, 0x200, 4); put(sec + 52, 0x2000, 4);
    put(sec + 56, 0x200, 4); put(sec + 60, 0x400, 4); put(sec + 76, 0xC0000040u, 4);
    std::memcpy(&f[sec + 80], ".data", 5); put(sec + 88, 0x100, 4); put(sec + 92, 0x3000, 4);
    put(sec + 96, 0x200, 4); put(sec + 100, 0x600, 4); put(sec + 116, 0xC0000040u, 4);
    const size_t t = 0x200, d = 0x400, g = 0x600;
    if (s.exe_probe) {
        // call [IAT]; mov ecx,[exe idx]; shl ecx,8; add eax,ecx; mov ecx,[dll idx]; shl ecx,4; add eax,ecx; ret
        const uint8_t code[] = {0xFF, 0x15, 0, 0, 0, 0, 0x8B, 0x0D, 0, 0, 0, 0, 0xC1, 0xE1, 8, 0x01, 0xC8,
                                0x8B, 0x0D, 0, 0, 0, 0, 0xC1, 0xE1, 4, 0x01, 0xC8, 0xC3};
        std::memcpy(&f[t], code, sizeof code);
        put(t + 2, s.base + 0x2148, 4); put(t + 8, s.base + 0x3010, 4); put(t + 19, s.probe_dll_index, 4);
    } else if (s.counter) {
        // mov eax,[c]; inc eax; mov [c],eax; mov eax,1; ret 12
        const uint8_t code[] = {0xA1, 0, 0, 0, 0, 0x40, 0xA3, 0, 0, 0, 0, 0xB8, 1, 0, 0, 0, 0xC2, 0x0C, 0};
        std::memcpy(&f[t], code, sizeof code);
        put(t + 1, kCounter, 4); put(t + 7, kCounter, 4);
    } else {
        const uint8_t code[] = {0xB8, 1, 0, 0, 0, 0xC2, 0x0C, 0};
        std::memcpy(&f[t], code, sizeof code);
    }
    const uint8_t fn[] = {0xB8, 5, 0, 0, 0, 0xC3};  // mov eax,5; ret
    std::memcpy(&f[t + 0x40], fn, sizeof fn);
    put(d + 12, 0x2040, 4); put(d + 16, 1, 4); put(d + 20, 1, 4); put(d + 24, 1, 4);
    put(d + 28, 0x2030, 4); put(d + 32, 0x2034, 4); put(d + 36, 0x2038, 4);
    put(d + 0x30, 0x1040, 4); put(d + 0x34, 0x2060, 4); put(d + 0x38, 0, 2);
    str(d + 0x40, s.self); str(d + 0x60, "fn");
    if (s.resource) {
        const size_t r = d + 0x80;
        put(r + 14, 1, 2); put(r + 16, 10, 4); put(r + 20, 0x80000018u, 4);           // root: type 10
        put(r + 0x18 + 14, 1, 2); put(r + 0x18 + 16, 1, 4); put(r + 0x18 + 20, 0x80000030u, 4);  // name 1
        put(r + 0x30 + 14, 1, 2); put(r + 0x30 + 16, 0x409, 4); put(r + 0x30 + 20, 0x48, 4);     // lang 0x409
        put(r + 0x48, 0x20E0, 4); put(r + 0x4C, 12, 4);                                // data entry: RVA, size
        str(r + 0x60, "datafile-ok");
    }
    if (!s.import_dll.empty()) {
        put(d + 0x100, s.oft_zero ? 0 : 0x2140, 4); put(d + 0x100 + 12, 0x2190, 4); put(d + 0x100 + 16, 0x2148, 4);
        put(d + 0x140, 0x21A0, 4); put(d + 0x148, 0x21A0, 4);
        str(d + 0x190, s.import_dll); put(d + 0x1A0, 0, 2); str(d + 0x1A2, "fn");
    }
    if (s.tls) {
        put(g, 0x11223344u, 4);
        put(g + 0x40, s.base + 0x3000, 4); put(g + 0x44, s.base + 0x3004, 4);
        put(g + 0x48, s.base + 0x3010, 4); put(g + 0x4C, s.base + 0x3020, 4);
    }
    return f;
}

int main() {
    // ---- (1) data-file views, the DllMain guard and the running executable ----
    {
        Memory mem; mem.map(0x1000, 0x30000, PROT_R | PROT_W);
        ThunkTable table; map_thunk_page(mem, table);
        Host host; Registry reg;
        Guest guest(mem, host, reg); guest.cur_teb = 0x1000;
        guest.exe_path = "C:\\app\\Probe.exe"; guest.image_base = 0x400000; guest.image_size = 0x80000;
        guest.register_all();
        guest.add_module("probe.exe", guest.image_base);
        Cpu cpu(mem, table); cpu.reg[ESP] = kStack; cpu.fs_base = 0x1000;
        std::vector<std::string> asked;
        guest.dll_source = [&](const std::string& name) {
            asked.push_back(name);
            Spec s;
            if (name == "res.dll") { s.base = 0x30000000u; s.counter = true; s.self = name; s.import_dll = "dep.dll"; s.resource = true; return make_pe(s); }
            if (name == "dep.dll") { s.base = 0x30010000u; s.counter = true; s.self = name; return make_pe(s); }
            if (name == "helper.exe") { s.base = 0x30020000u; s.dll = false; s.counter = true; s.self = name; return make_pe(s); }
            return std::vector<uint8_t>{};
        };
        auto call = [&](const char* dll, const char* name, std::initializer_list<uint32_t> args) {
            auto it = reg.map.find({dll, Registry::key_sym(name)});
            CHECK(it != reg.map.end());
            if (it == reg.map.end()) return 0u;
            uint32_t i = 0; for (uint32_t a : args) mem.w32(cpu.reg[ESP] + 4 + 4 * i++, a);
            return it->second.fn(cpu);
        };
        auto count_asked = [&](const char* name) { return int(std::count(asked.begin(), asked.end(), std::string(name))); };

        const uint32_t h = call("kernel32.dll", "LoadLibraryExA", {guest.put_str("res.dll"), 0, 0x2});  // AS_DATAFILE
        CHECK(h && (h & 3u) == 1u);
        const uint32_t base = h & ~3u;
        CHECK(mem.r32(kCounter) == 0);                              // no DllMain
        CHECK(count_asked("dep.dll") == 0 && guest.dlls.empty());   // no imports bound or loaded
        CHECK(guest.modules.count("res.dll") == 0 && guest.dll_entries.empty() && guest.dll_order.empty());
        CHECK(!mem.range_accessible(base, 4, PROT_W));              // a data view is read-only
        const uint32_t hres = call("kernel32.dll", "FindResourceA", {h, 1, 10});
        CHECK(hres != 0);
        CHECK(call("kernel32.dll", "FindResourceA", {base, 1, 10}) == hres);  // the masked base answers the same
        const uint32_t loaded = call("kernel32.dll", "LoadResource", {h, hres});
        CHECK(call("kernel32.dll", "SizeofResource", {h, hres}) == 12);
        const uint32_t data = call("kernel32.dll", "LockResource", {hres});
        CHECK(data && mem.read_cstr(data) == "datafile-ok");
        CHECK(loaded == data && call("kernel32.dll", "LockResource", {loaded}) == data);  // LoadResource answers the data address, as Windows does
        const uint32_t name_buf = 0x2d000;
        CHECK(call("kernel32.dll", "GetModuleFileNameA", {h, name_buf, 260}) == 14 && mem.read_cstr(name_buf) == "C:\\app\\res.dll");
        CHECK(call("kernel32.dll", "FreeLibrary", {h}) == 1);
        CHECK(guest.data_modules.empty() && !mem.range_accessible(base, 4, PROT_R));
        CHECK(call("kernel32.dll", "FindResourceA", {h, 1, 10}) == 0);        // the view is gone
        CHECK(call("kernel32.dll", "LoadResource", {h, hres}) == 0);          // and so are its resource handles

        const uint32_t image_res = call("kernel32.dll", "LoadLibraryExA", {guest.put_str("res.dll"), 0, 0x20});  // AS_IMAGE_RESOURCE
        CHECK(image_res && (image_res & 3u) == 2u && call("kernel32.dll", "FindResourceA", {image_res, 1, 10}) != 0);
        CHECK(call("kernel32.dll", "FreeLibrary", {image_res}) == 1);
        const uint32_t exclusive = call("kernel32.dll", "LoadLibraryExW", {guest.put_wstr(u"res.dll"), 0, 0x40});  // AS_DATAFILE_EXCLUSIVE
        CHECK(exclusive && (exclusive & 3u) == 1u && call("kernel32.dll", "FindResourceA", {exclusive, 1, 10}) != 0);
        CHECK(call("kernel32.dll", "FreeLibrary", {exclusive}) == 1);
        CHECK(mem.r32(kCounter) == 0 && guest.data_modules.empty() && guest.dlls.empty());

        // Filling the datafile view arena returns ERROR_NOT_ENOUGH_MEMORY (8); freeing recovers a slot.
        std::vector<uint32_t> views;
        for (int i = 0; i < 45; ++i) {
            const uint32_t v = call("kernel32.dll", "LoadLibraryExA", {guest.put_str("res.dll"), 0, 0x2});
            if (!v) break;
            views.push_back(v);
        }
        CHECK(!views.empty() && views.size() < 45);
        CHECK(mem.r32(cpu.fs_base + 0x34) == 8u);
        for (uint32_t v : views) CHECK(call("kernel32.dll", "FreeLibrary", {v}) == 1);
        const uint32_t again = call("kernel32.dll", "LoadLibraryExA", {guest.put_str("res.dll"), 0, 0x2});
        CHECK(again && (again & 3u) == 1u);
        CHECK(call("kernel32.dll", "FreeLibrary", {again}) == 1);
        CHECK(guest.data_modules.empty());

        // A plain LoadLibraryEx still attaches: dependency first, then the module itself, whole-handle resources too.
        const uint32_t plain = call("kernel32.dll", "LoadLibraryExA", {guest.put_str("res.dll"), 0, 0});
        CHECK(plain == 0x30000000u && mem.r32(kCounter) == 2 && guest.dlls.count("dep.dll") == 1);
        CHECK(call("kernel32.dll", "FindResourceA", {plain, 1, 10}) != 0);
        CHECK(call("kernel32.dll", "FreeLibrary", {plain}) == 1);

        // An image lacking IMAGE_FILE_DLL gets no entry-point call, whatever its AddressOfEntryPoint.
        const uint32_t before = mem.r32(kCounter);
        const uint32_t exe = guest.load_guest_dll(&cpu, "helper.exe", table);
        CHECK(exe == 0x30020000u && mem.r32(kCounter) == before && guest.dll_entries.count("helper.exe") == 0);

        // The running executable answers its base: no second mapping, no read from the host.
        const int asked_before = int(asked.size());
        CHECK(guest.load_guest_dll(&cpu, "Probe.exe", table) == 0x400000u);
        CHECK(call("kernel32.dll", "LoadLibraryExA", {guest.put_str("C:\\app\\probe.exe"), 0, 0}) == 0x400000u);
        CHECK(call("kernel32.dll", "LoadLibraryExA", {guest.put_str("probe.exe"), 0, 0x2}) == 0x400000u);
        CHECK(int(asked.size()) == asked_before && guest.dlls.count("probe.exe") == 0);
    }

    // ---- (2) + (3) executable at TLS slot 0 with a TLS DLL, imported through OriginalFirstThunk == 0 ----
    {
        Spec dll; dll.base = 0x30100000u; dll.self = "tlsdll.dll"; dll.tls = true;
        Spec exe; exe.base = 0x400000u; exe.dll = false; exe.self = "probe.exe"; exe.import_dll = "tlsdll.dll"; exe.oft_zero = true;
        exe.tls = true; exe.exe_probe = true; exe.probe_dll_index = dll.base + 0x3010;
        const std::vector<uint8_t> dll_file = make_pe(dll);
        DllSource source = [&](const std::string& name) { return name == "tlsdll.dll" ? dll_file : std::vector<uint8_t>{}; };
        PlayResult r = run_image(make_pe(exe), "probe.exe", "probe.exe", nullptr, nullptr, 50ull * 1000 * 1000, source);
        CHECK(r.fault.empty());
        CHECK(r.loaded && r.finished);
        CHECK(r.unresolved.empty());                    // the OFT == 0 import rebound to the guest DLL's export
        // exit code = fn() (5) + (exe TLS index << 8) + (DLL TLS index << 4): exe slot 0, DLL slot 1
        CHECK(r.exit_code == 5u + (0u << 8) + (1u << 4));
        if (!r.fault.empty()) std::printf("fault: %s\n", r.fault.c_str());
    }

    std::printf("x86-loader-tls: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
