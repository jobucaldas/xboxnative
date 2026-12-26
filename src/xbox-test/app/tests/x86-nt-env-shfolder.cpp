// SPDX-License-Identifier: GPL-3.0-or-later
// Focused guest contract test: standard NT environment variables, msvcrt getenv,
// harness overrides, SHFOLDER.DLL routing through LoadLibrary and GetProcAddress,
// and MessageBox default buttons.
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <string>
#include "../host/x86/x86_guest.h"
using namespace x86;

static int checks, failures;
#define CHECK(value) do { ++checks; if (!(value)) { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #value); } } while (0)

static std::u16string wide(const char* s) {
    std::u16string out;
    for (const char* p = s; *p; ++p) out.push_back(char16_t(static_cast<unsigned char>(*p)));
    return out;
}

static uint32_t invoke(Registry& reg, Memory& mem, Cpu& cpu, const char* dll, const char* name, std::initializer_list<uint32_t> args) {
    unsigned index = 0; for (uint32_t value : args) mem.w32(cpu.reg[ESP] + 4 + 4 * index++, value);
    return reg.map.at({dll, Registry::key_sym(name)}).fn(cpu);
}

int main() {
    Memory mem; mem.map(0x1000, 0x30000, PROT_R | PROT_W); mem.map(TEB_ADDR, 0x1000, PROT_R | PROT_W);
    ThunkTable table; Host host; Registry reg; Guest guest(mem, host, reg); guest.cur_teb = 0x1000; guest.register_all();
    Cpu cpu(mem, table); cpu.reg[ESP] = 0x2f000;
    auto call = [&](const char* dll, const char* name, std::initializer_list<uint32_t> args) -> uint32_t {
        return invoke(reg, mem, cpu, dll, name, args);
    };

    // Standard NT variables, read back through the ANSI and wide routes.
    const std::pair<const char*, const char*> nt[] = {
        {"OS", "Windows_NT"}, {"SystemRoot", "C:\\Windows"}, {"windir", "C:\\Windows"},
        {"ComSpec", "C:\\Windows\\system32\\cmd.exe"}, {"PROCESSOR_ARCHITECTURE", "x86"},
        {"USERPROFILE", "C:\\Users\\Player"}, {"APPDATA", "C:\\Users\\Player\\AppData\\Roaming"}};
    for (const auto& var : nt) {
        const uint32_t n = call("kernel32.dll", "GetEnvironmentVariableA", {guest.put_str(var.first), 0x4000, 256});
        CHECK(n == std::strlen(var.second) && mem.read_cstr(0x4000, 256) == var.second);
        const uint32_t w = call("kernel32.dll", "GetEnvironmentVariableW", {guest.put_wstr(wide(var.first)), 0x4100, 128});
        CHECK(w == std::strlen(var.second) && guest.wstr(0x4100) == wide(var.second));
    }
    CHECK(call("kernel32.dll", "GetEnvironmentVariableA", {guest.put_str("NT_ENV_ABSENT"), 0x4000, 256}) == 0 && guest.last_error() == 203);

    // The ANSI block lists every seeded name as NAME=value, one NUL-terminated entry each.
    std::string lines;
    for (uint32_t p = call("kernel32.dll", "GetEnvironmentStrings", {}); ; ) {
        const std::string entry = mem.read_cstr(p, 512);
        if (entry.empty()) break;
        lines += entry + "\n";
        p += uint32_t(entry.size() + 1);
    }
    for (const auto& var : nt) CHECK(lines.find(std::string(var.first) + "=" + var.second + "\n") != std::string::npos);

    // msvcrt getenv reads the same block: case-insensitive, 0 for missing or null names.
    CHECK(mem.read_cstr(call("msvcrt.dll", "getenv", {guest.put_str("OS")}), 256) == "Windows_NT");
    CHECK(mem.read_cstr(call("msvcrt.dll", "getenv", {guest.put_str("os")}), 256) == "Windows_NT");
    CHECK(call("msvcrt.dll", "getenv", {guest.put_str("NT_ENV_ABSENT")}) == 0);
    CHECK(call("msvcrt.dll", "getenv", {0}) == 0);

    // Set, override and delete still work on a seeded name.
    CHECK(call("kernel32.dll", "SetEnvironmentVariableA", {guest.put_str("OS"), guest.put_str("Custom")}) == 1);
    CHECK(call("kernel32.dll", "GetEnvironmentVariableA", {guest.put_str("os"), 0x4000, 256}) == 6 && mem.read_cstr(0x4000, 256) == "Custom");
    CHECK(mem.read_cstr(call("msvcrt.dll", "getenv", {guest.put_str("OS")}), 256) == "Custom");
    CHECK(call("kernel32.dll", "SetEnvironmentVariableA", {guest.put_str("OS"), 0}) == 1);
    CHECK(call("kernel32.dll", "GetEnvironmentVariableA", {guest.put_str("OS"), 0x4000, 256}) == 0 && guest.last_error() == 203);
    CHECK(call("msvcrt.dll", "getenv", {guest.put_str("OS")}) == 0);

    // A harness value set before register_all() is kept; only names it lacks are seeded.
    Memory mem2; mem2.map(0x1000, 0x30000, PROT_R | PROT_W); mem2.map(TEB_ADDR, 0x1000, PROT_R | PROT_W);
    ThunkTable table2; Host host2; Registry reg2; Guest guest2(mem2, host2, reg2);
    guest2.guest_environment["os"] = "Harness"; guest2.guest_environment_names["os"] = "OS";
    guest2.cur_teb = 0x1000; guest2.register_all();
    Cpu cpu2(mem2, table2); cpu2.reg[ESP] = 0x2f000;
    CHECK(invoke(reg2, mem2, cpu2, "kernel32.dll", "GetEnvironmentVariableA", {guest2.put_str("OS"), 0x4000, 256}) == 7 && mem2.read_cstr(0x4000, 256) == "Harness");
    CHECK(invoke(reg2, mem2, cpu2, "kernel32.dll", "GetEnvironmentVariableA", {guest2.put_str("SystemRoot"), 0x4000, 256}) == 10 && mem2.read_cstr(0x4000, 256) == "C:\\Windows");

    // shfolder.dll: served as an OS module, with GetProcAddress returning the aliased shell32 thunks.
    CHECK(guest.os_served("shfolder.dll"));
    const uint32_t module = call("kernel32.dll", "LoadLibraryA", {guest.put_str("SHFOLDER.DLL")});
    CHECK(module != 0);
    const uint32_t proc_a = call("kernel32.dll", "GetProcAddress", {module, guest.put_str("SHGetFolderPathA")});
    const uint32_t proc_w = call("kernel32.dll", "GetProcAddress", {module, guest.put_str("SHGetFolderPathW")});
    const Thunk* thunk_a = table.at(proc_a);
    const Thunk* thunk_w = table.at(proc_w);
    CHECK(thunk_a && thunk_a->dll == "shfolder.dll" && thunk_a->name == "SHGetFolderPathA" && thunk_a->argc == 5);
    CHECK(thunk_w && thunk_w->dll == "shfolder.dll" && thunk_w->name == "SHGetFolderPathW" && thunk_w->argc == 5);
    CHECK(call("kernel32.dll", "GetProcAddress", {module, guest.put_str("SHGetFolderPathX")}) == 0);
    // The alias reaches the shell32 handler: same arguments, same result.
    CHECK(call("shfolder.dll", "SHGetFolderPathA", {0, 5, 0, 0, 0x4200}) == call("shell32.dll", "SHGetFolderPathA", {0, 5, 0, 0, 0x4200}));
    CHECK(call("shfolder.dll", "SHGetFolderPathW", {0, 5, 0, 0, 0x4200}) == call("shell32.dll", "SHGetFolderPathW", {0, 5, 0, 0, 0x4200}));
#if !defined(_WIN32)
    // Off Windows both handlers report E_NOTIMPL without touching the host Shell API.
    CHECK(call("shfolder.dll", "SHGetFolderPathA", {0, 5, 0, 0, 0x4200}) == 0x80004001u);
    CHECK(call("shfolder.dll", "SHGetFolderPathW", {0, 5, 0, 0, 0x4200}) == 0x80004001u);
#endif

    // MessageBox returns the default button: uType & 0xF picks the set, MB_DEFBUTTON2/3/4 picks the
    // default within it, and an index past the set falls back to its first button.
    struct Case { uint32_t style, want; };
    const Case cases[] = {
        {0x000, 1}, {0x100, 1}, {0x200, 1}, {0x300, 1},    // MB_OK
        {0x001, 1}, {0x101, 2}, {0x201, 1}, {0x301, 1},    // MB_OKCANCEL
        {0x002, 3}, {0x102, 4}, {0x202, 5}, {0x302, 3},    // MB_ABORTRETRYIGNORE
        {0x003, 6}, {0x103, 7}, {0x203, 2}, {0x303, 6},    // MB_YESNOCANCEL
        {0x004, 6}, {0x104, 7}, {0x204, 6},                // MB_YESNO
        {0x005, 4}, {0x105, 2}, {0x205, 4},                // MB_RETRYCANCEL
        {0x006, 2}, {0x106, 10}, {0x206, 11}, {0x306, 2},  // MB_CANCELTRYCONTINUE
        {0x1000 | 0x10 | 0x101, 2},                        // MB_SYSTEMMODAL and MB_ICONERROR do not count
        {0x007, 1}, {0x00F, 1}, {0x107, 1},                // kind 7 and above is not a button set: 1
        {0x401, 1}, {0x403, 6}, {0x506, 2}, {0xF05, 4},    // default index 4 or above falls back to the first button
    };
    for (const Case& k : cases) {
        CHECK(call("user32.dll", "MessageBoxA", {0, guest.put_str("text"), guest.put_str("title"), k.style}) == k.want);
        CHECK(call("user32.dll", "MessageBoxW", {0, guest.put_wstr(u"text"), guest.put_wstr(u"title"), k.style}) == k.want);
    }

    std::printf("x86-nt-env-shfolder: %d checks, %d failures\n", checks, failures); return failures ? 1 : 0;
}
