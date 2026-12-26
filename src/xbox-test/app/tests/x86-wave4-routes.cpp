// SPDX-License-Identifier: GPL-3.0-or-later
// Offline contract test for the Sweep #4 batch 1 routes (x86_wave4_routes.h). All 58 exports must be bound by
// Guest::register_all() with their stdcall slot counts, and unchanged by a second call to register_wave4_routes().
// Each route then runs through the registry with a 0xdeadbeef sentinel just past its arguments, and is checked
// against its Win32 result, its last error, or the bound route it forwards to.
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <stdexcept>
#include <string>
#include <vector>
#include "../host/x86/x86_wave4_routes.h"
using namespace x86;

static int checks, failures;
#define CHECK(value) do { ++checks; if (!(value)) { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #value); } } while (0)

struct Expected { const char* dll; const char* name; unsigned argc; };
// Independent copy of the export list and stdcall slot counts (32-bit SDK prototypes; POINT by value takes two dwords).
static const Expected expected[] = {
    {"kernel32.dll", "GetLongPathNameA", 3}, {"kernel32.dll", "GetVolumeInformationA", 8}, {"kernel32.dll", "GetDriveTypeA", 1},
    {"kernel32.dll", "GetTempPathA", 2}, {"kernel32.dll", "OpenMutexA", 3}, {"kernel32.dll", "Process32First", 2},
    {"kernel32.dll", "Process32Next", 2}, {"kernel32.dll", "GetConsoleCursorInfo", 2},
    {"kernel32.dll", "GetConsoleScreenBufferInfo", 2}, {"kernel32.dll", "SetConsoleCursorInfo", 2},
    {"kernel32.dll", "SetConsoleCursorPosition", 2}, {"kernel32.dll", "SetConsoleTextAttribute", 2},
    {"kernel32.dll", "CreateWaitableTimerW", 3}, {"kernel32.dll", "ExpandEnvironmentStringsW", 3},
    {"kernel32.dll", "FatalAppExitA", 2}, {"kernel32.dll", "IsBadCodePtr", 1},
    {"user32.dll", "AppendMenuA", 4}, {"user32.dll", "BringWindowToTop", 1}, {"user32.dll", "CreateCaret", 4},
    {"user32.dll", "DestroyCaret", 0}, {"user32.dll", "FillRect", 3}, {"user32.dll", "FlashWindowEx", 1},
    {"user32.dll", "GetCursor", 0}, {"user32.dll", "HideCaret", 1}, {"user32.dll", "OpenIcon", 1},
    {"user32.dll", "SetCaretPos", 2}, {"user32.dll", "ShowCaret", 1}, {"user32.dll", "WindowFromPoint", 2},
    {"user32.dll", "FindWindowExA", 4}, {"user32.dll", "WaitForInputIdle", 2}, {"user32.dll", "GetKeyboardLayoutList", 2},
    {"gdi32.dll", "GetCharABCWidthsA", 4}, {"gdi32.dll", "IntersectClipRect", 5}, {"gdi32.dll", "SelectClipRgn", 2},
    {"gdi32.dll", "ExtTextOutA", 8}, {"gdi32.dll", "GetCharacterPlacementA", 6}, {"gdi32.dll", "GetFontLanguageInfo", 1},
    {"gdi32.dll", "GetOutlineTextMetricsA", 3}, {"gdi32.dll", "MoveToEx", 4}, {"gdi32.dll", "SetTextAlign", 2},
    {"wininet.dll", "InternetOpenA", 5}, {"wininet.dll", "InternetConnectA", 8}, {"wininet.dll", "HttpOpenRequestA", 8},
    {"wininet.dll", "HttpSendRequestA", 5}, {"wininet.dll", "HttpQueryInfoA", 5},
    {"ole32.dll", "CoInitializeSecurity", 9},
    {"oleaut32.dll", "SysAllocStringByteLen", 2},
    {"comctl32.dll", "InitCommonControlsEx", 1},
    {"gdiplus.dll", "GdiplusStartup", 3}, {"gdiplus.dll", "GdiplusShutdown", 1},
    {"imm32.dll", "ImmDisableIME", 1}, {"imm32.dll", "ImmGetDefaultIMEWnd", 1},
    {"shell32.dll", "SHGetMalloc", 1},
    {"winmm.dll", "mixerSetControlDetails", 3}, {"winmm.dll", "mmioClose", 2},
    {"avifil32.dll", "AVIFileExit", 0}, {"avifil32.dll", "AVIStreamRelease", 1},
    {"msvfw32.dll", "ICClose", 1},
};
static_assert(sizeof expected / sizeof expected[0] == 58, "batch 1 is 58 exports");

// Guest addresses: the stack sits at kStack and grows down, and every buffer comes from the guest heap.
constexpr uint32_t kStack = 0x2f000;
constexpr uint32_t kSentinel = 0xdeadbeefu;
constexpr uint32_t kHwnd = 0x1234u, kDc = 0x1234u, kUnmapped = 0x40000000u, kInvalid = 0xffffffffu;
constexpr uint32_t kErrInvalidHandle = 6u, kErrInvalidParameter = 87u, kErrNotImplemented = 120u;
constexpr uint32_t kErrInternetCannotConnect = 12029u, kErrBufferOverflow = 111u;
constexpr uint32_t kHrPointer = 0x80004003u, kHrNoInterface = 0x80004002u, kHrInvalidArg = 0x80070057u;
constexpr uint32_t kHrOutOfMemory = 0x8007000Eu;
const char* const kKernel32 = "kernel32.dll", *const kUser32 = "user32.dll", *const kGdi32 = "gdi32.dll";
const char* const kWininet = "wininet.dll", *const kOleaut32 = "oleaut32.dll", *const kComctl32 = "comctl32.dll";
const char* const kGdiplus = "gdiplus.dll", *const kImm32 = "imm32.dll", *const kShell32 = "shell32.dll";
const char* const kWinmm = "winmm.dll", *const kAvifil32 = "avifil32.dll", *const kMsvfw32 = "msvfw32.dll";
const char* const kOle32 = "ole32.dll";

// IID_IMalloc and IID_IStream in guest (little-endian) byte order, spelled out here rather than taken from the header.
static const uint8_t kIidMallocBytes[16] = {0x02, 0, 0, 0, 0, 0, 0, 0, 0xC0, 0, 0, 0, 0, 0, 0, 0x46};
static const uint8_t kIidStreamBytes[16] = {0x0C, 0, 0, 0, 0, 0, 0, 0, 0xC0, 0, 0, 0, 0, 0, 0, 0x46};

// A route's return value and the last error it left.
struct Result { uint32_t ret; uint32_t err; };

int main() {
    Memory mem;
    mem.map(0x1000, 0x30000, PROT_R | PROT_W | PROT_X);
    mem.map(TEB_ADDR, 0x1000, PROT_R | PROT_W);
    ThunkTable table;
    Host host;
    Registry reg;
    Guest guest(mem, host, reg);
    guest.cur_teb = 0x1000;
    Cpu cpu(mem, table);
    cpu.reg[ESP] = kStack;
    cpu.fs_base = 0x1000;

    // Registration: Guest::register_all() binds all 58 keys, and calling register_wave4_routes() again changes nothing.
    guest.register_all();
    const size_t base = reg.map.size();
    for (const Expected& e : expected) {
        auto it = reg.map.find({e.dll, Registry::key_sym(e.name)});
        CHECK(it != reg.map.end());
        if (it != reg.map.end()) CHECK(it->second.argc == e.argc);
    }
    auto ordinal = reg.ordinals.find({std::string(kOleaut32), uint16_t(150)});
    CHECK(ordinal != reg.ordinals.end() && ordinal->second == "sysallocstringbytelen");
    register_wave4_routes(guest);
    CHECK(reg.map.size() == base);

    // Calls dll!name with args in the stack slots. The dword just past the route's argc holds a sentinel that must survive.
    auto call = [&](const char* dll, const char* name, std::initializer_list<uint32_t> args) -> uint32_t {
        auto it = reg.map.find({std::string(dll), Registry::key_sym(name)});
        CHECK(it != reg.map.end());
        if (it == reg.map.end()) return 0u;
        CHECK(args.size() == it->second.argc);
        const uint32_t esp = cpu.reg[ESP];
        uint32_t index = 0;
        for (uint32_t v : args) mem.w32(esp + 4 + 4 * index++, v);
        mem.w32(esp + 4 + 4 * it->second.argc, kSentinel);
        mem.w32(cpu.fs_base + 0x34, 0u);
        const uint32_t ret = it->second.fn(cpu);
        CHECK(mem.r32(esp + 4 + 4 * it->second.argc) == kSentinel);
        return ret;
    };
    auto run = [&](const char* dll, const char* name, std::initializer_list<uint32_t> args) -> Result {
        const uint32_t ret = call(dll, name, args);
        return Result{ret, mem.r32(cpu.fs_base + 0x34)};
    };
    // Calls slot `slot` of the vtable of obj. obj is the first stdcall argument.
    auto vcall = [&](uint32_t obj, uint32_t slot, std::initializer_list<uint32_t> args) -> uint32_t {
        const Thunk* t = table.at(mem.r32(mem.r32(obj) + 4 * slot));
        CHECK(t != nullptr);
        if (!t) return 0u;
        CHECK(args.size() + 1 == t->argc);
        const uint32_t esp = cpu.reg[ESP];
        mem.w32(esp + 4, obj);
        uint32_t index = 1;
        for (uint32_t v : args) mem.w32(esp + 4 + 4 * index++, v);
        mem.w32(esp + 4 + 4 * t->argc, kSentinel);
        mem.w32(cpu.fs_base + 0x34, 0u);
        const uint32_t ret = t->fn(cpu);
        CHECK(mem.r32(esp + 4 + 4 * t->argc) == kSentinel);
        return ret;
    };
    auto buf = [&](uint32_t bytes) -> uint32_t {
        const uint32_t p = guest.heap.alloc(bytes);
        const std::vector<uint8_t> zero(bytes, 0);
        mem.write_bytes(p, zero.data(), bytes);
        return p;
    };
    auto put_ansi = [&](const std::string& s) -> uint32_t {
        const uint32_t p = buf(uint32_t(s.size() + 1));
        mem.write_bytes(p, s.c_str(), uint32_t(s.size() + 1));
        return p;
    };
    auto put_wide = [&](const std::u16string& s) -> uint32_t {
        const uint32_t p = buf(uint32_t(2 * (s.size() + 1)));
        for (size_t i = 0; i < s.size(); ++i) mem.w(p + uint32_t(2 * i), s[i], 2);
        return p;
    };
    auto get_wide = [&](uint32_t p) -> std::u16string {
        std::u16string s;
        for (uint32_t i = 0;; ++i) {
            const uint32_t unit = mem.r(p + 2 * i, 2);
            if (!unit) break;
            s.push_back(char16_t(unit));
        }
        return s;
    };
    auto narrow = [](const std::u16string& s) -> std::string {
        std::string out;
        for (char16_t unit : s) out.push_back(char(unit));
        return out;
    };

    // ---- kernel32.dll ----
    {
        // The ANSI path routes widen their input and copy the wide result back.
        const uint32_t drive_a = call(kKernel32, "GetDriveTypeA", {put_ansi("C:\\")});
        CHECK(drive_a == call(kKernel32, "GetDriveTypeW", {put_wide(u"C:\\")}));

        const uint32_t temp_a = buf(520), temp_w = buf(520);
        const uint32_t temp_ret_a = call(kKernel32, "GetTempPathA", {260, temp_a});
        const uint32_t temp_ret_w = call(kKernel32, "GetTempPathW", {260, temp_w});
        CHECK(temp_ret_a == temp_ret_w);
        if (temp_ret_a != 0 && temp_ret_a < 260) CHECK(mem.read_cstr(temp_a) == narrow(get_wide(temp_w)));

        const uint32_t long_a = buf(520), long_w = buf(520);
        const uint32_t long_ret_a = call(kKernel32, "GetLongPathNameA", {put_ansi("C:\\wave4\\probe.txt"), long_a, 260});
        const uint32_t long_ret_w = call(kKernel32, "GetLongPathNameW", {put_wide(u"C:\\wave4\\probe.txt"), long_w, 260});
        CHECK(long_ret_a == long_ret_w);
        if (long_ret_a != 0 && long_ret_a < 260) CHECK(mem.read_cstr(long_a) == narrow(get_wide(long_w)));

        const uint32_t vol_a = buf(260), fs_a = buf(260), vol_w = buf(520), fs_w = buf(520);
        const uint32_t serial = buf(4), maxc = buf(4), flags = buf(4);
        const uint32_t vol_ret_a = call(kKernel32, "GetVolumeInformationA",
                                        {put_ansi("C:\\"), vol_a, 260, serial, maxc, flags, fs_a, 260});
        const uint32_t vol_ret_w = call(kKernel32, "GetVolumeInformationW",
                                        {put_wide(u"C:\\"), vol_w, 260, serial, maxc, flags, fs_w, 260});
        CHECK(vol_ret_a == vol_ret_w);
        if (vol_ret_a) {
            CHECK(mem.read_cstr(vol_a) == narrow(get_wide(vol_w)));
            CHECK(mem.read_cstr(fs_a) == narrow(get_wide(fs_w)));
        }

        const Result mutex_a = run(kKernel32, "OpenMutexA", {0x1F0001u, 0u, put_ansi("wave4-probe")});
        const Result mutex_w = run(kKernel32, "OpenMutexW", {0x1F0001u, 0u, put_wide(u"wave4-probe")});
        CHECK(mutex_a.ret == mutex_w.ret && mutex_a.err == mutex_w.err);

        const Result timer_a = run(kKernel32, "CreateWaitableTimerA", {0u, 0u, 0u});
        const Result timer_w = run(kKernel32, "CreateWaitableTimerW", {0u, 0u, 0u});
        CHECK(timer_a.ret == timer_w.ret && timer_a.err == timer_w.err);

        // Environment expansion: set variables expand, unset ones stay as written, and a short buffer gets no output.
        const uint32_t plain = put_wide(u"plain text"), plain_out = buf(40);
        CHECK(call(kKernel32, "ExpandEnvironmentStringsW", {plain, plain_out, 40}) == 11);
        CHECK(get_wide(plain_out) == u"plain text");
        guest.guest_environment["wave4_probe"] = "expanded";
        const uint32_t var = put_wide(u"<%WAVE4_PROBE%>"), var_out = buf(40);
        CHECK(call(kKernel32, "ExpandEnvironmentStringsW", {var, var_out, 40}) == 11);
        CHECK(get_wide(var_out) == u"<expanded>");
        const uint32_t short_out = buf(16);
        CHECK(call(kKernel32, "ExpandEnvironmentStringsW", {var, short_out, 8}) == 11);
        CHECK(mem.r32(short_out) == 0u);
        const uint32_t unset = put_wide(u"%WAVE4_NOPE%"), unset_out = buf(40);
        CHECK(call(kKernel32, "ExpandEnvironmentStringsW", {unset, unset_out, 40}) == 13);
        CHECK(get_wide(unset_out) == u"%WAVE4_NOPE%");

        // Small buffers: a path longer than the buffer is reported by its length and nothing is written into the buffer.
        const uint32_t tiny_temp = buf(8), tiny_temp_w = buf(1024);
        for (uint32_t i = 0; i < 8; ++i) mem.w8(tiny_temp + i, 0x41);
        const uint32_t tiny_temp_ret = call(kKernel32, "GetTempPathA", {4u, tiny_temp});
        CHECK(tiny_temp_ret == call(kKernel32, "GetTempPathW", {4u, tiny_temp_w}));
        if (tiny_temp_ret != 0u && tiny_temp_ret < 4u) {
            CHECK(mem.read_cstr(tiny_temp) == narrow(get_wide(tiny_temp_w)));
        } else {
            for (uint32_t i = 0; i < 8; ++i) CHECK(mem.r(tiny_temp + i, 1) == 0x41u);
        }
        const uint32_t tiny_long = buf(8), tiny_long_w = buf(1024);
        for (uint32_t i = 0; i < 8; ++i) mem.w8(tiny_long + i, 0x41);
        const uint32_t tiny_long_ret = call(kKernel32, "GetLongPathNameA", {put_ansi("C:\\wave4\\probe.txt"), tiny_long, 4u});
        CHECK(tiny_long_ret == call(kKernel32, "GetLongPathNameW", {put_wide(u"C:\\wave4\\probe.txt"), tiny_long_w, 4u}));
        if (tiny_long_ret != 0u && tiny_long_ret < 4u) {
            CHECK(mem.read_cstr(tiny_long) == narrow(get_wide(tiny_long_w)));
        } else {
            for (uint32_t i = 0; i < 8; ++i) CHECK(mem.r(tiny_long + i, 1) == 0x41u);
        }

        // Expansion cap: 8 references to a 4000-character value stay under 32767 characters; 10 exceed it.
        guest.guest_environment["wave4_big"] = std::string(4000, 'x');
        std::u16string eight_refs, ten_refs;
        for (int n = 0; n < 8; ++n) eight_refs += u"%WAVE4_BIG%";
        for (int n = 0; n < 10; ++n) ten_refs += u"%WAVE4_BIG%";
        const Result over = run(kKernel32, "ExpandEnvironmentStringsW", {put_wide(ten_refs), 0u, 0u});
        CHECK(over.ret == 0u && over.err == kErrBufferOverflow);
        const uint32_t under_out = buf(64004);
        CHECK(call(kKernel32, "ExpandEnvironmentStringsW", {put_wide(eight_refs), under_out, 32001u}) == 32001u);
        CHECK(get_wide(under_out).size() == 32000u);

        // Pointer checks: a mapped code address is executable, a null or unmapped address is bad.
        CHECK(call(kKernel32, "IsBadCodePtr", {0x2000u}) == 0u);
        CHECK(call(kKernel32, "IsBadCodePtr", {0u}) == 1u);
        CHECK(call(kKernel32, "IsBadCodePtr", {kUnmapped}) == 1u);

        // Console handles never exist here, and a handle that is not a process snapshot is invalid for Process32First/Next.
        const Result con[] = {
            run(kKernel32, "Process32First", {kHwnd, buf(296)}),
            run(kKernel32, "Process32Next", {kHwnd, buf(296)}),
            run(kKernel32, "GetConsoleCursorInfo", {kHwnd, buf(8)}),
            run(kKernel32, "GetConsoleScreenBufferInfo", {kHwnd, buf(22)}),
            run(kKernel32, "SetConsoleCursorInfo", {kHwnd, buf(8)}),
            run(kKernel32, "SetConsoleCursorPosition", {kHwnd, 0u}),
            run(kKernel32, "SetConsoleTextAttribute", {kHwnd, 7u}),
        };
        for (const Result& r : con) CHECK(r.ret == 0u && r.err == kErrInvalidHandle);

        // FatalAppExitA never returns: it ends the guest through ExitProcess with exit code 1.
        static_cast<void>(call(kKernel32, "FatalAppExitA", {1u, put_ansi("fatal")}));
        CHECK(cpu.exited && cpu.exit_code == 1u);
        cpu.exited = false;
        cpu.exit_code = 0;
    }

    // ---- user32.dll ----
    {
        // A separator carries no string, so its lpNewItem passes through; a string item is widened.
        const Result sep_a = run(kUser32, "AppendMenuA", {kHwnd, 0x800u, 0u, 0u});
        const Result sep_w = run(kUser32, "AppendMenuW", {kHwnd, 0x800u, 0u, 0u});
        CHECK(sep_a.ret == sep_w.ret && sep_a.err == sep_w.err);
        const Result str_a = run(kUser32, "AppendMenuA", {kHwnd, 0u, 7u, put_ansi("item")});
        const Result str_w = run(kUser32, "AppendMenuW", {kHwnd, 0u, 7u, put_wide(u"item")});
        CHECK(str_a.ret == str_w.ret && str_a.err == str_w.err);

        // BringWindowToTop forwards to a seven-slot SetWindowPos while its own argc is one: the guard keeps the caller's dwords.
        const Result bring_a = run(kUser32, "BringWindowToTop", {kHwnd});
        const Result bring_w = run(kUser32, "SetWindowPos", {kHwnd, 0u, 0u, 0u, 0u, 0u, 0x3u});
        CHECK(bring_a.ret == bring_w.ret && bring_a.err == bring_w.err);

        // No caret is ever created.
        const Result create = run(kUser32, "CreateCaret", {kHwnd, 0u, 0u, 0u});
        CHECK(create.ret == 0u && create.err == kErrNotImplemented);
        const Result destroy = run(kUser32, "DestroyCaret", {});
        CHECK(destroy.ret == 0u && destroy.err == kErrInvalidHandle);
        const Result hide = run(kUser32, "HideCaret", {kHwnd});
        CHECK(hide.ret == 0u && hide.err == kErrInvalidHandle);
        const Result caret_pos = run(kUser32, "SetCaretPos", {1u, 2u});
        CHECK(caret_pos.ret == 0u && caret_pos.err == kErrInvalidHandle);
        const Result show = run(kUser32, "ShowCaret", {kHwnd});
        CHECK(show.ret == 0u && show.err == kErrInvalidHandle);
        const Result fill = run(kUser32, "FillRect", {0u, 0u, 0u});
        CHECK(fill.ret == 0u && fill.err == kErrNotImplemented);

        // FLASHWINFO with cbSize 20 reports no flash; any other cbSize is rejected.
        const uint32_t flash = buf(20);
        mem.w32(flash, 20u);
        const Result flash_ok = run(kUser32, "FlashWindowEx", {flash});
        CHECK(flash_ok.ret == 0u && flash_ok.err == 0u);
        const uint32_t flash_bad = buf(20);
        mem.w32(flash_bad, 4u);
        const Result flash_err = run(kUser32, "FlashWindowEx", {flash_bad});
        CHECK(flash_err.ret == 0u && flash_err.err == kErrInvalidParameter);

        // GetCursor reports the hCursor that GetCursorInfo reports while the cursor is showing, and NULL otherwise.
        const uint32_t info = buf(20);
        mem.w32(info, 20u);
        const uint32_t cursor_info = call(kUser32, "GetCursorInfo", {info});
        const uint32_t want_cursor = (cursor_info && (mem.r32(info + 4) & 1u)) ? mem.r32(info + 8) : 0u;
        CHECK(call(kUser32, "GetCursor", {}) == want_cursor);

        // OpenIcon succeeds when the bound ShowWindow(SW_RESTORE) leaves no error.
        static_cast<void>(call(kUser32, "ShowWindow", {kHwnd, 9u}));
        const uint32_t show_ok = mem.r32(cpu.fs_base + 0x34) == 0u ? 1u : 0u;
        const Result icon = run(kUser32, "OpenIcon", {kHwnd});
        CHECK(icon.ret == show_ok);

        CHECK(call(kUser32, "WindowFromPoint", {10u, 10u}) == 0u);
        CHECK(call(kUser32, "GetKeyboardLayoutList", {0u, 0u}) == 1u);
        CHECK(call(kUser32, "GetKeyboardLayoutList", {0xFFFFFFFFu, 0u}) == 1u);
        const uint32_t layouts = buf(4);
        CHECK(call(kUser32, "GetKeyboardLayoutList", {2u, layouts}) == 1u && mem.r32(layouts) == 0x04090409u);
        const Result layout_bad = run(kUser32, "GetKeyboardLayoutList", {1u, kUnmapped});
        CHECK(layout_bad.ret == 0u && layout_bad.err == 998u);
        const Result la_wrap = run(kKernel32, "LocalAlloc", {0u, 0xFFFFFFF9u});
        CHECK(la_wrap.ret == 0u && la_wrap.err == 8u);
        const Result ga_wrap = run(kKernel32, "GlobalAlloc", {0u, 0xFFFFFFF9u});
        CHECK(ga_wrap.ret == 0u && ga_wrap.err == 8u);
        const Result ha_wrap = run(kKernel32, "HeapAlloc", {0x50000000u, 0u, 0xFFFFFFF9u});
        CHECK(ha_wrap.ret == 0u && ha_wrap.err == 8u);
        CHECK(call(kOle32, "CoTaskMemAlloc", {0xFFFFFFF9u}) == 0u);

        // FindWindowExA with a parent is not implemented; a top-level search matches FindWindowW.
        const Result nested = run(kUser32, "FindWindowExA", {kHwnd, 0u, 0u, 0u});
        CHECK(nested.ret == 0u && nested.err == kErrNotImplemented);
        const uint32_t find_a = call(kUser32, "FindWindowExA", {0u, 0u, put_ansi("wave4-class"), 0u});
        const uint32_t find_w = call(kUser32, "FindWindowW", {put_wide(u"wave4-class"), 0u});
        CHECK(find_a == find_w);

        CHECK(call(kUser32, "WaitForInputIdle", {kInvalid, 0u}) == 0u);
        const Result idle = run(kUser32, "WaitForInputIdle", {kHwnd, 0u});
        CHECK(idle.ret == kInvalid && idle.err == kErrInvalidHandle);
    }

    // ---- gdi32.dll ----
    {
        const Result abc = run(kGdi32, "GetCharABCWidthsA", {kDc, 65u, 66u, 0u});
        CHECK(abc.ret == 0u && abc.err == kErrNotImplemented);
        const Result clip = run(kGdi32, "IntersectClipRect", {kDc, 0u, 0u, 0u, 0u});
        CHECK(clip.ret == 0u && clip.err == kErrNotImplemented);
        const Result sel = run(kGdi32, "SelectClipRgn", {kDc, 0u});
        CHECK(sel.ret == 0u && sel.err == kErrNotImplemented);
        const Result move = run(kGdi32, "MoveToEx", {kDc, 1u, 2u, 0u});
        CHECK(move.ret == 0u && move.err == kErrNotImplemented);
        const Result outline = run(kGdi32, "GetOutlineTextMetricsA", {kDc, 0u, 0u});
        CHECK(outline.ret == 0u && outline.err == kErrNotImplemented);
        const Result align = run(kGdi32, "SetTextAlign", {kDc, 0u});
        CHECK(align.ret == kInvalid && align.err == kErrNotImplemented);
        CHECK(call(kGdi32, "GetFontLanguageInfo", {kDc}) == 0u);

        // ExtTextOutA widens its counted text and matches ExtTextOutW.
        const uint32_t ext_a = call(kGdi32, "ExtTextOutA", {kDc, 0u, 0u, 0u, 0u, put_ansi("ab"), 2u, 0u});
        const uint32_t ext_w = call(kGdi32, "ExtTextOutW", {kDc, 0u, 0u, 0u, 0u, put_wide(u"ab"), 2u, 0u});
        CHECK(ext_a == ext_w);

        // GetCharacterPlacementA matches the wide form without results, and restores lpOutString after redirecting it.
        const uint32_t place_a = call(kGdi32, "GetCharacterPlacementA", {kDc, put_ansi("ab"), 2u, 0u, 0u, 0u});
        const uint32_t place_w = call(kGdi32, "GetCharacterPlacementW", {kDc, put_wide(u"ab"), 2u, 0u, 0u, 0u});
        CHECK(place_a == place_w);
        const uint32_t results = buf(36), out_chars = buf(8);
        mem.w32(results, 36u);
        mem.w32(results + 4, out_chars);
        static_cast<void>(call(kGdi32, "GetCharacterPlacementA", {kDc, put_ansi("ab"), 2u, 0u, results, 0u}));
        CHECK(mem.r32(results + 4) == out_chars);
    }

    // ---- wininet.dll ----
    {
        // An open session handle is opened through InternetOpenW; a session is only checked for null versus open.
        const uint32_t session_a = call(kWininet, "InternetOpenA", {put_ansi("agent"), 1u, 0u, 0u, 0u});
        const uint32_t session_w = call(kWininet, "InternetOpenW", {put_wide(u"agent"), 1u, 0u, 0u, 0u});
        CHECK((session_a != 0) == (session_w != 0));

        const Result null_connect = run(kWininet, "InternetConnectA", {0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u});
        CHECK(null_connect.ret == 0u && null_connect.err == kErrInvalidHandle);
        const Result connect = run(kWininet, "InternetConnectA", {kHwnd, 0u, 0u, 0u, 0u, 0u, 0u, 0u});
        CHECK(connect.ret == 0u && connect.err == kErrInternetCannotConnect);
        const Result open_request = run(kWininet, "HttpOpenRequestA", {0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u});
        CHECK(open_request.ret == 0u && open_request.err == kErrInvalidHandle);
        const Result send = run(kWininet, "HttpSendRequestA", {kHwnd, 0u, 0u, 0u, 0u});
        CHECK(send.ret == 0u && send.err == kErrInternetCannotConnect);
        const Result query = run(kWininet, "HttpQueryInfoA", {0u, 0u, 0u, 0u, 0u});
        CHECK(query.ret == 0u && query.err == kErrInvalidHandle);
    }

    // ---- ole32.dll and oleaut32.dll ----
    {
        CHECK(call(kOle32, "CoInitializeSecurity", {0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u}) == 0u);

        // Ordinal #150 is SysAllocStringByteLen: a BSTR whose length prefix is the byte count, with one character per byte.
        const uint32_t bstr = call(kOleaut32, "SysAllocStringByteLen", {put_ansi("AB"), 2u});
        CHECK(bstr != 0u);
        CHECK(mem.r32(bstr - 4) == 4u);
        CHECK(call(kOleaut32, "SysStringLen", {bstr}) == 2u);
        CHECK(get_wide(bstr) == u"AB");
        const uint32_t zeroed = call(kOleaut32, "SysAllocStringByteLen", {0u, 3u});
        CHECK(zeroed != 0u && call(kOleaut32, "SysStringLen", {zeroed}) == 3u);
        CHECK(mem.r(zeroed, 2) == 0u && mem.r(zeroed + 2, 2) == 0u && mem.r(zeroed + 4, 2) == 0u);
        const uint32_t empty = call(kOleaut32, "SysAllocStringByteLen", {put_ansi(""), 0u});
        CHECK(empty != 0u && call(kOleaut32, "SysStringLen", {empty}) == 0u);
    }

    // ---- comctl32.dll, gdiplus.dll, imm32.dll ----
    {
        const uint32_t icc = buf(8);
        mem.w32(icc, 8u);
        CHECK(call(kComctl32, "InitCommonControlsEx", {icc}) == 1u);
        const uint32_t short_icc = buf(8);
        mem.w32(short_icc, 4u);
        const Result icc_short = run(kComctl32, "InitCommonControlsEx", {short_icc});
        CHECK(icc_short.ret == 0u && icc_short.err == kErrInvalidParameter);
        const Result icc_null = run(kComctl32, "InitCommonControlsEx", {0u});
        CHECK(icc_null.ret == 0u && icc_null.err == kErrInvalidParameter);

        // GDI+ startup issues a non-zero token and returns Ok (0) so callers reach the GDI+ routes.
        const uint32_t token = buf(4);
        mem.w32(token, 0xffffffffu);
        CHECK(call(kGdiplus, "GdiplusStartup", {token, 0u, 0u}) == 0u);
        CHECK(mem.r32(token) == 1u);
        CHECK(call(kGdiplus, "GdiplusStartup", {0u, 0u, 0u}) == 2u);
        CHECK(call(kGdiplus, "GdiplusShutdown", {1u}) == 0u);

        CHECK(call(kImm32, "ImmDisableIME", {1u}) == 1u);
        CHECK(call(kImm32, "ImmGetDefaultIMEWnd", {kHwnd}) == 0u);
    }

    // ---- shell32.dll: SHGetMalloc and its IMalloc vtable ----
    {
        const uint32_t out = buf(4);
        CHECK(call(kShell32, "SHGetMalloc", {out}) == 0u);
        const uint32_t obj = mem.r32(out);
        CHECK(obj != 0u);
        const uint32_t again = buf(4);
        CHECK(call(kShell32, "SHGetMalloc", {again}) == 0u && mem.r32(again) == obj);
        CHECK(call(kShell32, "SHGetMalloc", {0u}) == kHrInvalidArg);

        const uint32_t iid_malloc = buf(16), iid_stream = buf(16), ppv = buf(4);
        mem.write_bytes(iid_malloc, kIidMallocBytes, 16);
        mem.write_bytes(iid_stream, kIidStreamBytes, 16);
        CHECK(vcall(obj, 0, {iid_malloc, ppv}) == 0u && mem.r32(ppv) == obj);
        CHECK(vcall(obj, 0, {iid_stream, ppv}) == kHrNoInterface && mem.r32(ppv) == 0u);
        CHECK(vcall(obj, 0, {iid_malloc, 0u}) == kHrPointer);

        const uint32_t added = vcall(obj, 1, {});
        const uint32_t released = vcall(obj, 2, {});
        CHECK(released + 1 == added);

        const uint32_t p = vcall(obj, 3, {16u});
        CHECK(p != 0u);
        CHECK(vcall(obj, 6, {p}) == 16u);
        CHECK(vcall(obj, 7, {p}) == 1u);
        CHECK(vcall(obj, 7, {kHwnd}) == 0u);
        const uint32_t q = vcall(obj, 4, {p, 32u});
        CHECK(q != 0u && vcall(obj, 6, {q}) == 32u);
        CHECK(vcall(obj, 6, {p}) == kInvalid);
        CHECK(vcall(obj, 4, {0u, 8u}) != 0u);
        CHECK(vcall(obj, 4, {kHwnd, 8u}) == 0u);
        CHECK(vcall(obj, 5, {q}) == 0u && vcall(obj, 6, {q}) == kInvalid);
        CHECK(vcall(obj, 8, {}) == 0u);
        CHECK(vcall(obj, 6, {kHwnd}) == kInvalid);

        // Sizes above the cap, including wrapping values, fail with NULL and leave the heap alone.
        CHECK(vcall(obj, 3, {0xFFFFFFF9u}) == 0u);
        CHECK(vcall(obj, 3, {0xFFFFFFFFu}) == 0u);
        CHECK(vcall(obj, 3, {0x7FFFFFF1u}) == 0u);
        CHECK(vcall(obj, 4, {0u, 0x7FFFFFF1u}) == 0u);
        const uint32_t keep = vcall(obj, 3, {32u});
        CHECK(keep != 0u && vcall(obj, 6, {keep}) == 32u);
        CHECK(vcall(obj, 4, {keep, 0xFFFFFFF9u}) == 0u);
        CHECK(vcall(obj, 6, {keep}) == 32u);      // the old block survives a refused grow
        CHECK(vcall(obj, 4, {keep, 0u}) == 0u);   // Realloc(pv, 0) frees the block
        CHECK(vcall(obj, 6, {keep}) == kInvalid);

        // A thunk table with room for three thunks cannot take the fourth: the build fails with E_OUTOFMEMORY and
        // leaves no thunk behind, because QueryInterface, AddRef and Release are rolled back with it.
        ThunkTable tight;
        tight.capacity = 3;
        Cpu tight_cpu(mem, tight);
        tight_cpu.reg[ESP] = kStack;
        tight_cpu.fs_base = 0x1000;
        const uint32_t tight_out = buf(4);
        mem.w32(kStack + 4, tight_out);
        const auto sh_route = reg.map.find({std::string(kShell32), Registry::key_sym("SHGetMalloc")});
        CHECK(sh_route != reg.map.end());
        if (sh_route != reg.map.end()) CHECK(sh_route->second.fn(tight_cpu) == kHrOutOfMemory);
        CHECK(tight.entries.empty());
        CHECK(mem.r32(tight_out) == 0u);
    }

    // ---- StackSlots on unwind ----
    // OpenIcon has argc one and forwards to ShowWindow, which takes two slots. The forward overwrites the dword past
    // OpenIcon's argument. When ShowWindow throws, the guard must put the caller's dwords back as the exception unwinds.
    {
        const auto open_icon = reg.map.find({std::string(kUser32), Registry::key_sym("OpenIcon")});
        const auto show_window = reg.map.find({std::string(kUser32), Registry::key_sym("ShowWindow")});
        CHECK(open_icon != reg.map.end() && show_window != reg.map.end());
        if (open_icon != reg.map.end() && show_window != reg.map.end()) {
            const auto original = show_window->second.fn;
            show_window->second.fn = [](Cpu&) -> uint32_t { throw std::runtime_error("wave4 test: ShowWindow unwinds"); };
            const uint32_t esp = cpu.reg[ESP];
            mem.w32(esp + 4, kHwnd);
            mem.w32(esp + 8, kSentinel);
            bool threw = false;
            try {
                static_cast<void>(open_icon->second.fn(cpu));
            } catch (const std::runtime_error&) {
                threw = true;
            }
            show_window->second.fn = original;
            CHECK(threw);
            CHECK(mem.r32(esp + 4) == kHwnd);
            CHECK(mem.r32(esp + 8) == kSentinel);
        }
    }

    // ---- winmm.dll, avifil32.dll, msvfw32.dll ----
    {
        const uint32_t details = buf(24);
        mem.w32(details, 24u);
        CHECK(call(kWinmm, "mixerSetControlDetails", {0u, details, 0u}) == 5u);
        const uint32_t short_details = buf(24);
        mem.w32(short_details, 20u);
        CHECK(call(kWinmm, "mixerSetControlDetails", {0u, short_details, 0u}) == 11u);
        CHECK(call(kWinmm, "mixerSetControlDetails", {0u, 0u, 0u}) == 11u);
        CHECK(call(kWinmm, "mmioClose", {0u, 0u}) == 5u);

        CHECK(call(kAvifil32, "AVIFileExit", {}) == 0u);
        CHECK(call(kAvifil32, "AVIStreamRelease", {kHwnd}) == 0u);

        CHECK(call(kMsvfw32, "ICClose", {0u}) == 0xfffffff8u);
    }

    std::printf("x86-wave4-routes: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
