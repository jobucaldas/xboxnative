// SPDX-License-Identifier: GPL-3.0-or-later
// Offline check of app-root-relative DLL paths: the path policy (classify_dll_path,
// app_local_dll_path) and one nested module through the guest's LoadLibrary core.
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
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

// A PE32 DLL exporting "fn" (ordinal 1, returns 5). With import_dll set, it imports "fn" from that DLL twice:
// by name (IAT slot 0x2160) and by ordinal 1 (IAT slot 0x2164). Code sits on page 0x1000 and every table on page
// 0x2000: the loader writes the IAT, and a written copy-on-write page loses execute, so the code page is never written.
static std::vector<uint8_t> export_dll(uint32_t base, const std::string& self, const std::string& import_dll) {
    std::vector<uint8_t> f(0x1600, 0);
    auto put = [&f](size_t at, uint32_t v, int n) { for (int i = 0; i < n; ++i) f[at + i] = uint8_t(v >> (8 * i)); };
    auto str = [&f](size_t at, const std::string& v) { std::memcpy(&f[at], v.c_str(), v.size() + 1); };
    auto at = [](uint32_t rva) { return size_t(rva - 0x1000 + 0x200); };  // section RVA 0x1000 is file 0x200
    put(0, 0x5a4d, 2); put(0x3c, 0x80, 4);
    put(0x80, 0x4550, 4); put(0x84, 0x14c, 2); put(0x86, 1, 2); put(0x94, 224, 2); put(0x96, 0x2102, 2);
    const size_t opt = 0x98;
    put(opt, 0x10b, 2); put(opt + 16, 0x1000, 4); put(opt + 28, base, 4); put(opt + 32, 0x1000, 4); put(opt + 36, 0x200, 4);
    put(opt + 56, 0x3000, 4); put(opt + 60, 0x200, 4); put(opt + 92, 16, 4);
    put(opt + 96, 0x2200, 4); put(opt + 100, 40, 4);                                   // export directory
    if (!import_dll.empty()) { put(opt + 104, 0x2100, 4); put(opt + 108, 40, 4); }     // import directory
    const size_t sec = opt + 224;
    std::memcpy(&f[sec], ".text", 5); put(sec + 8, 0x1400, 4); put(sec + 12, 0x1000, 4);
    put(sec + 16, 0x1400, 4); put(sec + 20, 0x200, 4); put(sec + 36, 0x60000020u, 4);
    const uint8_t entry[] = {0xB8, 1, 0, 0, 0, 0xC2, 0x0C, 0};  // mov eax,1; ret 12
    const uint8_t fn[] = {0xB8, 5, 0, 0, 0, 0xC3};              // mov eax,5; ret
    std::memcpy(&f[at(0x1000)], entry, sizeof entry);
    std::memcpy(&f[at(0x1040)], fn, sizeof fn);
    const size_t exp = at(0x2200);                              // export directory, EAT 0x2240, names 0x2244, ordinals 0x2248
    put(exp + 12, 0x2260, 4); put(exp + 16, 1, 4); put(exp + 20, 1, 4); put(exp + 24, 1, 4);
    put(exp + 28, 0x2240, 4); put(exp + 32, 0x2244, 4); put(exp + 36, 0x2248, 4);
    put(at(0x2240), 0x1040, 4); put(at(0x2244), 0x2250, 4); put(at(0x2248), 0, 2);
    str(at(0x2250), "fn"); str(at(0x2260), self);
    if (!import_dll.empty()) {
        put(at(0x2100), 0x2140, 4); put(at(0x2100) + 12, 0x2190, 4); put(at(0x2100) + 16, 0x2160, 4);  // descriptor
        put(at(0x2140), 0x21A0, 4); put(at(0x2140) + 4, 0x80000001u, 4);                              // INT: name, ordinal 1
        put(at(0x2160), 0x21A0, 4); put(at(0x2160) + 4, 0x80000001u, 4);                              // IAT
        str(at(0x2190), import_dll); put(at(0x21A0), 0, 2); str(at(0x21A2), "fn");
    }
    return f;
}

// External modules: an absolute path under %TEMP%, %TMP% or %LOCALAPPDATA% loads its own file through the guest file
// layer, keys by its validated full path, answers by full path and file name, and binds named and ordinal imports.
// Refused paths and blocked names never reach the file layer; a missing file falls back to dll_source by file name.
static void external_dll_checks() {
    setenv("TEMP", "C:\\Users\\tester\\AppData\\Local\\Temp", 1);
    setenv("TMP", "C:\\Users\\tester\\AppData\\Local\\Temp", 1);
    setenv("LOCALAPPDATA", "C:\\Users\\tester\\AppData\\Local", 1);
    const std::string temp = "C:\\Users\\tester\\AppData\\Local\\Temp\\";
    const std::string ext = temp + "mrt1.tmp\\foo.dll";
    auto wide = [](const std::string& s) { std::u16string w; for (char c : s) w.push_back(char16_t(c >= 'A' && c <= 'Z' ? c + 32 : (unsigned char)c)); return w; };  // NTFS names are case-blind; keys are lowercase
    std::map<std::u16string, std::vector<uint8_t>> disk;  // the host's files, by the path the guest passes
    std::map<std::u16string, uint32_t> attrs;             // attributes the test sets on a path (a reparse point, a folder)
    disk[wide(ext)] = export_dll(0x30040000u, "foo.dll", "helper.dll");
    disk[wide(temp + "msvcr100.dll")] = export_dll(0x30090000u, "msvcr100.dll", "");
    disk[wide("C:\\Windows\\System32\\bar.dll")] = export_dll(0x30070000u, "bar.dll", "");
    std::map<std::string, std::vector<uint8_t>> sources = {  // dll_source: the game's own files, by file name
        {"helper.dll", export_dll(0x30050000u, "helper.dll", "")},
        {"bar.dll", export_dll(0x30060000u, "bar.dll", "")},
        {"baz.dll", export_dll(0x30080000u, "baz.dll", "")},
    };
    std::vector<std::string> asked;
    std::vector<std::u16string> opened;         // every path the guest asked the file layer to open
    std::vector<std::vector<uint8_t>> handles;  // open files; handle = index + 1
    auto opened_path = [&](const std::string& p) { return std::find(opened.begin(), opened.end(), wide(p)) != opened.end(); };

    Host host; host.app_root = "C:\\Game";
    host.file_call = [&](Host::FileCall& q) {
        q.succeeded = false; q.error = 2;
        if (q.kind == Host::FileCall::Kind::CreateW) {
            std::u16string p = q.path_w;  // NTFS names are case-blind, as wide() treats them
            for (auto& c : p) if (c >= u'A' && c <= u'Z') c = char16_t(c + 32);
            opened.push_back(p);
            auto file = disk.find(p);
            if (file == disk.end()) return;
            handles.push_back(file->second);
            q.value = handles.size(); q.succeeded = true;
        } else if (q.kind == Host::FileCall::Kind::Size) {
            const auto& bytes = handles.at(q.handle - 1);
            q.value = uint32_t(bytes.size()); q.args[1] = uint32_t(uint64_t(bytes.size()) >> 32); q.succeeded = true;
        } else if (q.kind == Host::FileCall::Kind::Read) {
            const auto& bytes = handles.at(q.handle - 1);
            const size_t n = std::min<size_t>(q.args[0], bytes.size());
            q.data.assign(bytes.begin(), bytes.begin() + n); q.args[1] = uint32_t(n); q.succeeded = true;
        } else if (q.kind == Host::FileCall::Kind::AttributesA) {
            const std::u16string p = wide(q.path_a);
            bool parent = false;  // a folder holding files on disk
            for (const auto& d : disk) parent = parent || (d.first.size() > p.size() && d.first.compare(0, p.size(), p) == 0 && d.first[p.size()] == u'\\');
            auto set = attrs.find(p);
            if (set != attrs.end()) { q.value = set->second; q.succeeded = true; }
            else if (disk.count(p)) { q.value = 0x20; q.succeeded = true; }  // FILE_ATTRIBUTE_ARCHIVE: a file
            else if (parent) { q.value = 0x10; q.succeeded = true; }        // FILE_ATTRIBUTE_DIRECTORY
        } else if (q.kind == Host::FileCall::Kind::Close) q.succeeded = true;
    };
    Memory mem; mem.map(0x1000, 0x30000, PROT_R | PROT_W);
    ThunkTable table; map_thunk_page(mem, table);
    Registry reg;
    Guest guest(mem, host, reg); guest.cur_teb = 0x1000;
    guest.dll_source = [&](const std::string& name) {
        asked.push_back(name);
        auto src = sources.find(name);
        return src == sources.end() ? std::vector<uint8_t>{} : src->second;
    };
    Cpu cpu(mem, table); cpu.reg[ESP] = 0x2f000; cpu.fs_base = 0x1000;

    // 1. An allowed external file: read through the file layer, keyed by its full path, imports bound.
    const uint32_t base = guest.load_guest_dll(&cpu, ext, table);
    const std::string key = "c:/users/tester/appdata/local/temp/mrt1.tmp/foo.dll";
    CHECK(base == 0x30040000u);
    CHECK(guest.dlls.count(key) == 1 && guest.dlls.at(key).image.base == base);
    CHECK(guest.module_paths.at(key) == "c:\\users\\tester\\appdata\\local\\temp\\mrt1.tmp\\foo.dll");
    CHECK(asked == std::vector<std::string>{"helper.dll"});  // foo.dll itself never came from dll_source
    CHECK(mem.r32(base + 0x2160) == 0x30051040u && mem.r32(base + 0x2164) == 0x30051040u);  // helper fn: by name and by ordinal

    // 2. The full path, the file name and a repeat load answer to one module; the file is read once.
    CHECK(guest.module_by_name(ext, table) == base);
    CHECK(guest.module_by_name("foo.dll", table) == base && guest.module_by_name("FOO.DLL", table) == base);
    CHECK(guest.load_guest_dll(&cpu, ext, table) == base && guest.dlls.at(key).refs == 2);
    CHECK(guest.load_guest_dll(&cpu, "foo.dll", table) == base && guest.dlls.at(key).refs == 3);
    CHECK(std::count(opened.begin(), opened.end(), wide(ext)) == 1 && asked.size() == 1);
    CHECK(guest.free_library(cpu, base) && guest.free_library(cpu, base) && guest.free_library(cpu, base));  // 3 -> 2 -> 1 -> unloaded
    CHECK(guest.dlls.count(key) == 0 && guest.module_by_name("foo.dll", table) == 0);

    // 3. Paths that must never reach the file layer fail with ERROR_MOD_NOT_FOUND.
    const std::vector<std::string> refused = {
        temp + "..\\..\\foo.dll",                                   // leaves the folder
        temp + "bad:stream\\foo.dll",                               // ':' in a component
        temp + "con\\foo.dll",                                      // reserved device name
        temp + "\\foo.dll",                                         // empty component
        "\\\\srv\\share\\mrt1.tmp\\foo.dll",                        // UNC
        "\\\\?\\C:\\Users\\tester\\AppData\\Local\\Temp\\foo.dll",  // device path
    };
    for (const auto& bad : refused) CHECK(guest.load_guest_dll(&cpu, bad, table) == 0 && guest.last_error() == 126);
    CHECK(opened.size() == 1);  // only the allowed load in step 1 reached the file layer

    // 4. A blocked file name keeps its file-name key and never reads the external file.
    CHECK(guest.load_guest_dll(&cpu, temp + "msvcr100.dll", table) == 0 && guest.last_error() == 126);
    CHECK(asked.back() == "msvcr100.dll" && !opened_path(temp + "msvcr100.dll"));
    (void)guest.load_guest_dll(&cpu, temp + "kernel32.dll", table);  // answered from the OS surface, as before
    CHECK(!opened_path(temp + "kernel32.dll"));

    // 5. A missing file in an allowed folder, or a file outside the allowed folders, falls back to dll_source by file name.
    CHECK(guest.load_guest_dll(&cpu, temp + "missing\\baz.dll", table) == 0x30080000u);
    CHECK(!opened_path(temp + "missing\\baz.dll") && asked.back() == "baz.dll");  // no such folder: refused before any open
    const uint32_t outside = guest.load_guest_dll(&cpu, "C:\\Windows\\System32\\bar.dll", table);
    CHECK(outside == 0x30060000u && !opened_path("C:\\Windows\\System32\\bar.dll"));
    CHECK(guest.module_by_name("bar.dll", table) == outside);

    // 6. An extensionless external path reads the ".dll" file of that name, not the app root's same-named DLL.
    disk[wide(temp + "mrt2\\foo.dll")] = export_dll(0x300B0000u, "foo.dll", "");
    sources["foo.dll"] = export_dll(0x300C0000u, "foo.dll", "");  // the app root's copy: reached only by a fallback
    const uint32_t extensionless = guest.load_guest_dll(&cpu, temp + "mrt2\\foo", table);
    CHECK(extensionless == 0x300B0000u && guest.dlls.count("c:/users/tester/appdata/local/temp/mrt2/foo.dll") == 1);
    CHECK(std::find(asked.begin(), asked.end(), "foo.dll") == asked.end());

    // 7. A reparse point on the way to the file or on the file itself, and a folder at the leaf, refuse the read: nothing opens.
    disk[wide(temp + "junction\\jn.dll")] = export_dll(0x300D0000u, "jn.dll", "");
    attrs[wide(temp + "junction")] = 0x410u;     // a folder that is a reparse point (0x400 | 0x10)
    disk[wide(temp + "linked.dll")] = export_dll(0x300E0000u, "linked.dll", "");
    attrs[wide(temp + "linked.dll")] = 0x420u;   // a file that is a reparse point (symbolic link)
    attrs[wide(temp + "folder.dll")] = 0x10u;    // a folder named like a DLL
    for (const char* refused_path : {"junction\\jn.dll", "linked.dll", "folder.dll"})
        CHECK(guest.load_guest_dll(&cpu, temp + refused_path, table) == 0 && guest.last_error() == 126);
    CHECK(!opened_path(temp + "junction\\jn.dll") && !opened_path(temp + "linked.dll") && !opened_path(temp + "folder.dll"));
    CHECK(guest.dlls.count("jn.dll") == 0 && guest.dlls.count("linked.dll") == 0);

    // 8. The main image's own full path answers its base outside the app root, by GetModuleHandle and LoadLibrary alike.
    guest.image_base = 0x400000u;
    guest.exe_path = "D:\\Tools\\main.exe";
    CHECK(guest.module_by_name("D:\\Tools\\main.exe", table) == 0x400000u);
    CHECK(guest.load_guest_dll(&cpu, "d:/tools/MAIN.EXE", table) == 0x400000u);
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

    external_dll_checks();
    if (failures == 0) std::printf("X86-DLL-PATH PASS\n");
    return failures ? 1 : 0;
}
