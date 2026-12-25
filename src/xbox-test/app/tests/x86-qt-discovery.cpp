// SPDX-License-Identifier: GPL-3.0-or-later
// Offline check of what a Qt5 style plugin search needs from the PE32 host:
//  1. GetModuleFileName answers full paths (exe, top-level guest DLL, nested plugin DLL), never a bare name;
//  2. every export the host's file calls resolve by name is one the file route really provides (an unresolvable
//     GetFileAttributesExA made every extended attribute query fail, so the search saw no directories).
// argv[1] = host/x86/x86_play.h, argv[2] = uwph/kernel32/file_route.h.
#include <cstdio>
#include <cstring>
#include <fstream>
#include <set>
#include <sstream>
#include <string>
#include <vector>
#include "../host/x86/x86_play.h"
using namespace x86;

static int failures = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #cond); ++failures; } } while (0)

static std::string slurp(const char* path) {
    std::ifstream in(path, std::ios::binary); std::stringstream ss; ss << in.rdbuf(); return ss.str();
}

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

int main(int argc, char** argv) {
    if (argc < 3) { std::printf("usage: x86-qt-discovery x86_play.h file_route.h\n"); return 2; }

    // The guest's exe path: full under a known app root, untouched otherwise or when it already has a directory.
    CHECK(guest_exe_path("C:\\Game", "app.exe") == "C:\\Game\\app.exe");
    CHECK(guest_exe_path("", "app.exe") == "app.exe");
    CHECK(guest_exe_path("C:\\Game", "sub\\app.exe") == "sub\\app.exe");
    CHECK(guest_exe_path("C:\\Game", "sub/app.exe") == "sub/app.exe");

    // GetModuleFileNameA/W through the registered routes.
    Memory mem; mem.map(0x1000, 0x30000, PROT_R | PROT_W);
    ThunkTable table; map_thunk_page(mem, table);
    Host host; host.app_root = "C:\\Game"; Registry reg;
    Guest guest(mem, host, reg); guest.cur_teb = 0x1000; guest.image_base = 0x400000;
    guest.exe_path = guest_exe_path(host.app_root, "app.exe");
    guest.dll_source = [&](const std::string& name) {
        if (name == "helper.dll") return tiny_dll(0x30000000u);
        if (name == "platforms/plug.dll") return tiny_dll(0x30010000u);
        return std::vector<uint8_t>{};
    };
    guest.register_all();
    Cpu cpu(mem, table); cpu.reg[ESP] = 0x2f000; cpu.fs_base = 0x1000;
    auto call = [&](const char* name, std::initializer_list<uint32_t> args) {
        unsigned i = 0; for (uint32_t v : args) mem.w32(cpu.reg[ESP] + 4 + 4 * i++, v);
        return reg.map.at({"kernel32.dll", Registry::key_sym(name)}).fn(cpu);
    };
    const uint32_t buf = 0x20000;
    auto narrow = [&](uint32_t at) { std::string s; for (uint32_t i = 0; mem.r8(at + i); ++i) s.push_back(char(mem.r8(at + i))); return s; };
    auto wide = [&](uint32_t at) { std::string s; for (uint32_t i = 0; mem.r(at + 2 * i, 2); ++i) s.push_back(char(mem.r(at + 2 * i, 2))); return s; };

    const uint32_t helper = guest.load_guest_dll(&cpu, "helper.dll", table);
    const uint32_t plug = guest.load_guest_dll(&cpu, "C:\\Game\\platforms\\plug.dll", table);
    CHECK(helper == 0x30000000u && plug == 0x30010000u);
    const std::string exe = "C:\\Game\\app.exe";
    CHECK(call("GetModuleFileNameW", {0, buf, 260}) == exe.size() && wide(buf) == exe);
    CHECK(call("GetModuleFileNameA", {0, buf, 260}) == exe.size() && narrow(buf) == exe);
    CHECK(call("GetModuleFileNameW", {0x400000, buf, 260}) == exe.size() && wide(buf) == exe);
    const std::string top = "C:\\Game\\helper.dll", nested = "C:\\Game\\platforms\\plug.dll";
    CHECK(call("GetModuleFileNameW", {helper, buf, 260}) == top.size() && wide(buf) == top);
    CHECK(call("GetModuleFileNameA", {helper, buf, 260}) == top.size() && narrow(buf) == top);
    CHECK(call("GetModuleFileNameW", {plug, buf, 260}) == nested.size() && wide(buf) == nested);
    // A short buffer truncates and terminates, as before.
    CHECK(call("GetModuleFileNameW", {helper, buf, 8}) == 8 && wide(buf) == top.substr(0, 7) && guest.last_error() == 122);

    // Non-ASCII UTF-8 app_root matches the pinned x86-steam-provider contract: UTF-8 for A, UTF-16 for W.
    guest.exe_path = "C:\\Caf\xC3\xA9\\app.exe";
    CHECK(call("GetModuleFileNameA", {0, buf, 260}) == 16 && narrow(buf) == "C:\\Caf\xC3\xA9\\app.exe");
    CHECK(call("GetModuleFileNameW", {0, buf, 260}) == 15 && mem.r(buf + 12, 2) == 0x00E9u);
    guest.exe_path = guest_exe_path(host.app_root, "app.exe");

    // Contract: each resolve_file("kernel32.dll", "Name") the host's file calls make is provided by the file route.
    const std::string play = slurp(argv[1]), route = slurp(argv[2]);
    CHECK(!play.empty() && !route.empty());
    const std::string needle = "resolve_file(\"kernel32.dll\",\"";
    std::set<std::string> asked;
    for (size_t at = play.find(needle); at != std::string::npos; at = play.find(needle, at + 1)) {
        const size_t from = at + needle.size(), to = play.find('"', from);
        if (to != std::string::npos) asked.insert(play.substr(from, to - from));
    }
    CHECK(asked.size() > 10);
    for (const std::string& name : asked) {
        const bool provided = route.find("K32_FILE(" + name + ")") != std::string::npos ||
                              route.find("!strcmp(name, \"" + name + "\")") != std::string::npos;
        if (!provided) std::printf("unresolvable file route export: %s\n", name.c_str());
        CHECK(provided);
    }

    if (failures == 0) std::printf("X86-QT-DISCOVERY PASS\n");
    return failures ? 1 : 0;
}
