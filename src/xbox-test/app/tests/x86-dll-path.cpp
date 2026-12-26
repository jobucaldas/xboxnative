// SPDX-License-Identifier: GPL-3.0-or-later
// Offline check of app-root-relative DLL paths: the path policy (classify_dll_path,
// app_local_dll_path) and one nested module through the guest's LoadLibrary core.
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include "../host/x86/x86_guest.h"
using namespace x86;

static int failures = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #cond); ++failures; } } while (0)

// A resource-only PE32 DLL: one section, no imports, no exports, no entry point.
static std::vector<uint8_t> tiny_dll(uint32_t base) {
    std::vector<uint8_t> f(0x400, 0);
    auto put = [&f](size_t at, uint32_t v, int n) { for (int i = 0; i < n; ++i) f[at + i] = uint8_t(v >> (8 * i)); };
    put(0, 0x5a4d, 2); put(0x3c, 0x80, 4);
    put(0x80, 0x4550, 4); put(0x84, 0x14c, 2); put(0x86, 1, 2); put(0x94, 224, 2); put(0x96, 0x2102, 2);
    const size_t opt = 0x98;
    put(opt, 0x10b, 2); put(opt + 28, base, 4); put(opt + 32, 0x1000, 4); put(opt + 36, 0x200, 4);
    put(opt + 56, 0x2000, 4); put(opt + 60, 0x200, 4); put(opt + 92, 16, 4);
    const size_t sec = opt + 224;
    std::memcpy(&f[sec], ".text", 5); put(sec + 8, 0x100, 4); put(sec + 12, 0x1000, 4);
    put(sec + 16, 0x200, 4); put(sec + 20, 0x200, 4); put(sec + 36, 0x60000020, 4);
    f[0x200] = 0xc3;
    return f;
}

int main() {
    const std::string root = "C:\\Game";
    auto kind = [&](const std::string& n, const std::string& r = "C:\\Game") { return classify_dll_path(n, r).kind; };
    auto key = [&](const std::string& n, const std::string& r = "C:\\Game") { return classify_dll_path(n, r).key; };

    // Valid nested relative paths, either separator, any case.
    CHECK(key("platforms\\qwindows.dll") == "platforms/qwindows.dll");
    CHECK(key("Platforms/QWindows.DLL") == "platforms/qwindows.dll");
    CHECK(key("imageformats\\sub\\qjpeg.dll") == "imageformats/sub/qjpeg.dll");
    CHECK(key(".\\platforms\\\\qwindows") == "platforms/qwindows.dll");     // ".", empty parts, implied extension
    CHECK(kind("qwindows.dll") == DllPath::Bare && kind(".\\qwindows.dll") == DllPath::Bare);
    // Absolute path inside the app root is the same module key; the root match is case-insensitive.
    CHECK(key("C:\\Game\\platforms\\qwindows.dll") == "platforms/qwindows.dll");
    CHECK(key("c:/game/Platforms/qwindows.dll", "C:\\Game\\") == "platforms/qwindows.dll");
    CHECK(kind("C:\\Game\\qwindows.dll") == DllPath::Bare);
    CHECK(kind("C:\\GameX\\platforms\\q.dll") == DllPath::External);       // component boundary
    CHECK(kind("C:\\Windows\\System32\\kernel32.dll") == DllPath::External);
    CHECK(kind("C:\\Game\\platforms\\q.dll", "") == DllPath::External);    // unknown root: never nested
    // Traversal, drive, UNC, streams, unsafe components.
    for (const char* bad : {"..\\foo.dll", "sub\\..\\..\\foo.dll", "sub\\..\\foo.dll", "../foo.dll", "C:\\Game\\..\\foo.dll",
                            "C:foo.dll", "foo.dll:stream", "sub\\foo.dll:stream", "sub\\foo.dll::$DATA", "\\\\srv\\share\\foo.dll",
                            "\\\\?\\C:\\Game\\sub\\foo.dll", "//srv/share/foo.dll", "\\sub\\foo.dll", "sub.\\foo.dll", "sub \\foo.dll",
                            "sub\\foo.dll.", "sub\\foo.dll ", "con\\foo.dll", "sub\\NUL.dll", "sub\\com1.dll", "sub\\a*.dll",
                            "sub\\a?.dll", "sub\\a|b.dll", "sub\\caf\xc3\xa9.dll", "sub\\a\x01.dll", "sub\\", "C:\\Game\\"})
        CHECK(kind(bad) == DllPath::Rejected);
    // Bare names get the same component rules: a trailing dot or space is stripped by Windows, reserved devices stay devices.
    for (const char* bad : {"steam_api.dll ", "kernel32.dll. ", "ucrtbase.dll ", "kernel32.dll.", "con.dll", "nul.dll", "com1.dll",
                            "LPT9.dll", "conin$.dll", "sub\\nul .dll"})
        CHECK(kind(bad) == DllPath::Rejected);
    CHECK(kind("nul") == DllPath::Rejected && kind("con") == DllPath::Rejected);
    CHECK(kind("console.dll") == DllPath::Bare && kind("com10.dll") == DllPath::Bare && kind("nul2.dll") == DllPath::Bare);
    CHECK(kind("") == DllPath::Bare);  // an empty name keeps the old "not found" path

    // Host-side gate: only a nested or bare, allowed file name yields a path to read.
    CHECK(app_local_dll_path("platforms\\qwindows.dll") == "platforms/qwindows.dll");
    CHECK(app_local_dll_path("platforms/qwindows.dll") == "platforms/qwindows.dll");
    CHECK(app_local_dll_path("IMAGEFORMATS\\QJpeg.dll") == "imageformats/qjpeg.dll");
    CHECK(app_local_dll_path("helper.dll") == "helper.dll");
    CHECK(app_local_dll_path("helper") == "helper");
    for (const char* bad : {"", "..\\foo.dll", "sub\\..\\..\\foo.dll", "a..dll", "C:\\Game\\foo.dll", "C:foo.dll", "foo.dll:s",
                            "\\\\srv\\share\\foo.dll", "sub\\foo.dll:s", ".\\foo.dll", "sub\\"})
        CHECK(app_local_dll_path(bad).empty());
    // Trailing dot or space cannot slip past the blocked-name gate, and device names never reach a read.
    for (const char* bad : {"steam_api.dll ", "kernel32.dll. ", "ucrtbase.dll ", "kernel32.dll.", "con.dll", "nul.dll", "com1.dll",
                            "sub\\nul .dll", "platforms\\kernel32.dll "})
        CHECK(app_local_dll_path(bad).empty());
    CHECK(app_local_dll_path("platforms\\qwindows.dll.").empty());
    // Never shadow API sets, Steam, donors or host-served system modules, bare or nested.
    for (const char* leaf : {"api-ms-win-core-file-l1-1-0.dll", "ext-ms-win-ntuser-window-l1-1-0.dll", "steam_api.dll",
                             "steamclient.dll", "SteamClient64.dll", "steamclient_x.dll", "msvcr110.dll", "vcruntime140.dll",
                             "version.dll", "d3dx9_43.dll", "d3dcompiler_47.dll", "ucrtbase.dll", "kernel32.dll", "USER32.dll",
                             "ntdll.dll", "xinput1_3.dll", "ws2_32.dll"}) {
        CHECK(app_local_dll_path(leaf).empty());
        CHECK(app_local_dll_path(std::string("platforms\\") + leaf).empty());
    }
    CHECK(app_local_dll_path("platforms\\d3dx9_99.dll") == "platforms/d3dx9_99.dll");  // not a donor name

    // One nested module through the guest: LoadLibrary, GetModuleHandle, FreeLibrary agree on one key.
    Memory mem; mem.map(0x1000, 0x30000, PROT_R | PROT_W);
    ThunkTable table; map_thunk_page(mem, table);
    Host host; host.app_root = root; Registry reg;
    Guest guest(mem, host, reg); guest.cur_teb = 0x1000;
    std::vector<std::string> asked;
    guest.dll_source = [&](const std::string& name) {
        asked.push_back(name);
        if (name == "platforms/plug.dll") return tiny_dll(0x30000000u);
        if (name == "other/plug.dll") return tiny_dll(0x30010000u);
        return std::vector<uint8_t>{};
    };
    Cpu cpu(mem, table); cpu.reg[ESP] = 0x2f000; cpu.fs_base = 0x1000;

    CHECK(guest.load_guest_dll(&cpu, "..\\plug.dll", table) == 0 && guest.last_error() == 126);
    CHECK(guest.load_guest_dll(&cpu, "platforms\\..\\plug.dll", table) == 0 && guest.last_error() == 126);
    CHECK(guest.load_guest_dll(&cpu, "\\\\srv\\share\\plug.dll", table) == 0 && guest.last_error() == 126);
    CHECK(guest.load_guest_dll(&cpu, "platforms\\plug.dll:s", table) == 0 && guest.last_error() == 126);
    for (const char* bad : {"steam_api.dll ", "kernel32.dll. ", "con.dll", "sub\\nul .dll"})
        CHECK(guest.load_guest_dll(&cpu, bad, table) == 0 && guest.last_error() == 126);
    CHECK(asked.empty());                                                  // rejected before any source lookup

    const uint32_t base = guest.load_guest_dll(&cpu, "Platforms\\Plug.DLL", table);
    CHECK(base == 0x30000000u);
    CHECK(asked.size() == 1 && asked[0] == "platforms/plug.dll");
    for (const char* spelling : {"platforms\\plug.dll", "PLATFORMS/PLUG.DLL", "C:\\Game\\platforms\\plug.dll", "c:\\game\\Platforms\\Plug",
                                 "plug.dll"}) {
        CHECK(guest.module_by_name(spelling, table) == base);
    }
    CHECK(guest.module_by_name("other\\plug.dll", table) == 0 && guest.last_error() == 126);
    CHECK(guest.module_by_name("..\\plug.dll", table) == 0 && guest.last_error() == 126);
    CHECK(guest.load_guest_dll(&cpu, "C:\\Game\\platforms\\plug.dll", table) == base);  // same key: refcount, no second read
    CHECK(asked.size() == 1 && guest.dlls.at("platforms/plug.dll").refs == 2);
    CHECK(guest.module_paths.at("platforms/plug.dll") == "C:\\Game\\platforms\\plug.dll");
    // A bare name answers to the nested module it names: same base, one more reference, no second read.
    CHECK(guest.load_guest_dll(&cpu, "plug.dll", table) == base && asked.size() == 1 && guest.dlls.at("platforms/plug.dll").refs == 3);

    CHECK(guest.free_library(cpu, base) && guest.module_by_name("platforms\\plug.dll", table) == base);  // 3 -> 2
    CHECK(guest.free_library(cpu, base) && guest.module_by_name("plug.dll", table) == base);            // 2 -> 1
    CHECK(guest.free_library(cpu, base));                                                              // 1 -> unloaded
    CHECK(guest.module_by_name("platforms\\plug.dll", table) == 0);
    CHECK(guest.module_by_name("plug.dll", table) == 0);
    CHECK(guest.dlls.empty());

    // Two nested modules share a file name: the bare name answers to the first loaded, and to the second once the first is freed.
    const uint32_t first = guest.load_guest_dll(&cpu, "platforms\\plug.dll", table);
    const uint32_t second = guest.load_guest_dll(&cpu, "other\\plug.dll", table);
    CHECK(first == 0x30000000u && second == 0x30010000u);
    CHECK(guest.module_by_name("plug.dll", table) == first);
    CHECK(guest.free_library(cpu, first));
    CHECK(guest.module_by_name("plug.dll", table) == second && guest.module_by_name("other\\plug.dll", table) == second);
    CHECK(guest.load_guest_dll(&cpu, "plug.dll", table) == second && guest.dlls.at("other/plug.dll").refs == 2);
    CHECK(guest.free_library(cpu, second) && guest.free_library(cpu, second));
    CHECK(guest.dlls.empty() && guest.module_by_name("plug.dll", table) == 0);

    if (failures == 0) std::printf("X86-DLL-PATH PASS\n");
    return failures ? 1 : 0;
}
