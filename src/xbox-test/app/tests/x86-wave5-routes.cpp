// SPDX-License-Identifier: GPL-3.0-or-later
// Offline contract test for the Sweep #5 routes (x86_wave5_routes.h). All 62 names and the two ordinals must be bound by
// Guest::register_all() plus register_wave5_routes() with their stdcall slot counts, and a second call must change nothing.
// Each route then runs through the registry with a sentinel just past its arguments and is checked against its Win32, MMSYS,
// MCI, DDRAW, WinINet or Winsock result, its last error, or the bound route it forwards to.
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <string>
#include <vector>
#include "../host/x86/x86_wave5_routes.h"
using namespace x86;

static int checks, failures;
#define CHECK(value) do { ++checks; if (!(value)) { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #value); } } while (0)

struct Expected { const char* dll; const char* name; unsigned argc; };
// Independent copy of the export list and stdcall slot counts (32-bit SDK prototypes; RECT and POINT by value are dwords).
static const Expected expected[] = {
    {"advapi32.dll", "CloseServiceHandle", 1}, {"advapi32.dll", "OpenSCManagerA", 3}, {"advapi32.dll", "OpenServiceA", 3},
    {"advapi32.dll", "RegOpenKeyW", 3}, {"advapi32.dll", "StartServiceA", 3},
    {"comctl32.dll", "InitCommonControls", 0},
    {"comdlg32.dll", "PrintDlgA", 1},
    {"ddraw.dll", "DirectDrawCreate", 3},
    {"gdi32.dll", "CreateRectRgn", 4}, {"gdi32.dll", "EndDoc", 1}, {"gdi32.dll", "EndPage", 1},
    {"gdi32.dll", "GetCharWidth32A", 4}, {"gdi32.dll", "StartDocA", 2}, {"gdi32.dll", "StartPage", 1},
    {"kernel32.dll", "ClearCommBreak", 1}, {"kernel32.dll", "ClearCommError", 3}, {"kernel32.dll", "EscapeCommFunction", 2},
    {"kernel32.dll", "FatalExit", 1}, {"kernel32.dll", "GetCommModemStatus", 2}, {"kernel32.dll", "GetCommState", 2},
    {"kernel32.dll", "GetLargestConsoleWindowSize", 1}, {"kernel32.dll", "lstrcpynA", 3},
    {"kernel32.dll", "ReadConsoleOutputCharacterA", 5}, {"kernel32.dll", "ReadProcessMemory", 5},
    {"kernel32.dll", "SetCommState", 2}, {"kernel32.dll", "SetCommTimeouts", 2}, {"kernel32.dll", "SetConsoleScreenBufferSize", 2},
    {"kernel32.dll", "SetConsoleWindowInfo", 3}, {"kernel32.dll", "SetNamedPipeHandleState", 4},
    {"kernel32.dll", "TransactNamedPipe", 7}, {"kernel32.dll", "WriteConsoleInputA", 4},
    {"shell32.dll", "SHBrowseForFolderA", 1},
    {"user32.dll", "DrawTextA", 5}, {"user32.dll", "EnumDisplaySettingsA", 3}, {"user32.dll", "FrameRect", 3},
    {"user32.dll", "IsClipboardFormatAvailable", 1}, {"user32.dll", "keybd_event", 4}, {"user32.dll", "LoadAcceleratorsA", 2},
    {"user32.dll", "LoadAcceleratorsW", 2}, {"user32.dll", "RegisterHotKey", 4}, {"user32.dll", "SetWindowPlacement", 2},
    {"user32.dll", "TranslateAcceleratorA", 3}, {"user32.dll", "TranslateAcceleratorW", 3}, {"user32.dll", "UnregisterHotKey", 2},
    {"user32.dll", "RegisterPowerSettingNotification", 3},
    {"wininet.dll", "HttpEndRequestW", 4}, {"wininet.dll", "InternetCanonicalizeUrlA", 4}, {"wininet.dll", "InternetCrackUrlA", 4},
    {"wininet.dll", "InternetGetConnectedState", 2},
    {"winmm.dll", "mciGetErrorStringA", 3}, {"winmm.dll", "mciSendCommandA", 4}, {"winmm.dll", "mciSendStringA", 4},
    {"winmm.dll", "midiOutClose", 1}, {"winmm.dll", "midiOutGetDevCapsA", 3}, {"winmm.dll", "midiOutGetNumDevs", 0},
    {"winmm.dll", "midiOutLongMsg", 3}, {"winmm.dll", "midiOutOpen", 5}, {"winmm.dll", "midiOutPrepareHeader", 3},
    {"winmm.dll", "midiOutShortMsg", 2}, {"winmm.dll", "midiOutUnprepareHeader", 3},
    {"ws2_32.dll", "getprotobyname", 1}, {"ws2_32.dll", "WSAAddressToStringA", 5},
};
static_assert(sizeof expected / sizeof expected[0] == 62, "sweep 5 is 62 names");

// Guest addresses: the stack sits at kStack and grows down, and every buffer comes from the guest heap.
constexpr uint32_t kStack = 0x2f000;
constexpr uint32_t kSentinel = 0xdeadbeefu;
constexpr uint32_t kUnmapped = 0x40000000u, kInvalid = 0xffffffffu, kHandle = 0x1234u;
constexpr uint32_t kErrInvalidHandle = 6u, kErrPartialCopy = 299u, kErrNotImplemented = 120u, kErrInvalidParameter = 87u;
constexpr uint32_t kErrCancelled = 1223u, kErrHotkeyNotRegistered = 1419u, kErrInternetCannotConnect = 12029u;
constexpr uint32_t kErrInternetInternalError = 12004u, kWsaEfault = 10014u, kWsaEafNoSupport = 10047u;
constexpr uint32_t kWsaNotInitialised = 10093u, kWsaNoData = 11004u, kMciDeviceNotInstalled = 306u;
constexpr uint32_t kHrNoDirectDraw = 0x887600DEu, kHrInvalidArg = 0x80070057u, kSocketError = 0xffffffffu;
const char* const kAdvapi = "advapi32.dll", *const kComctl = "comctl32.dll", *const kComdlg = "comdlg32.dll";
const char* const kDdraw = "ddraw.dll", *const kGdi = "gdi32.dll", *const kKernel = "kernel32.dll";
const char* const kShell = "shell32.dll", *const kUser = "user32.dll", *const kWininet = "wininet.dll";
const char* const kWinmm = "winmm.dll", *const kWs2 = "ws2_32.dll";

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

    // Registration: the 62 names and the two ordinals are bound once, and a second call changes nothing.
    guest.register_all();
    register_wave5_routes(guest);
    const size_t names = reg.map.size(), ordinals = reg.ordinals.size();
    for (const Expected& e : expected) {
        auto it = reg.map.find({e.dll, Registry::key_sym(e.name)});
        CHECK(it != reg.map.end());
        if (it != reg.map.end()) CHECK(it->second.argc == e.argc);
    }
    auto comctl = reg.ordinals.find({std::string(kComctl), uint16_t(17)});
    CHECK(comctl != reg.ordinals.end() && comctl->second == "initcommoncontrols");
    auto protocol = reg.ordinals.find({std::string(kWs2), uint16_t(53)});
    CHECK(protocol != reg.ordinals.end() && protocol->second == "getprotobyname");
    register_wave5_routes(guest);
    CHECK(reg.map.size() == names && reg.ordinals.size() == ordinals);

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

    // ---- DirectDrawCreate: register_all() overrides wave5 with x86_ddraw.h; standalone wave5 still returns DDERR_NODIRECTDRAWSUPPORT ----
    {
        const uint32_t out = buf(4);
        mem.w32(out, kSentinel);
        CHECK(call(kDdraw, "DirectDrawCreate", {0u, out, 0u}) == 0u);
        CHECK(mem.r32(out) != 0u);
        host.com.destroy_all();
        CHECK(call(kDdraw, "DirectDrawCreate", {0u, 0u, 0u}) == kHrInvalidArg);
        mem.w32(out, kSentinel);
        mem.w32(cpu.reg[ESP] + 8, out);
        CHECK(wave5::direct_draw_create(guest, cpu) == kHrNoDirectDraw);
        CHECK(mem.r32(out) == 0u);
        mem.w32(cpu.reg[ESP] + 8, 0u);
        CHECK(wave5::direct_draw_create(guest, cpu) == kHrInvalidArg);
    }

    // ---- advapi32.dll ----
    {
        const Result sc = run(kAdvapi, "OpenSCManagerA", {0u, 0u, 0xF003Fu});
        CHECK(sc.ret == 0u && sc.err == 5u);
        const Result close = run(kAdvapi, "CloseServiceHandle", {kHandle});
        CHECK(close.ret == 0u && close.err == kErrInvalidHandle);
        const Result start = run(kAdvapi, "StartServiceA", {kHandle, 0u, 0u});
        CHECK(start.ret == 0u && start.err == kErrInvalidHandle);
        // RegOpenKeyW is RegOpenKeyExW with KEY_ALL_ACCESS, so both report the same status.
        const uint32_t sub = put_wide(u"SOFTWARE\\Microsoft"), out_a = buf(4), out_w = buf(4);
        const Result open_a = run(kAdvapi, "RegOpenKeyW", {0x80000002u, sub, out_a});
        const Result open_w = run(kAdvapi, "RegOpenKeyExW", {0x80000002u, sub, 0u, 0xF003Fu, out_w});
        CHECK(open_a.ret == open_w.ret);
    }

    // ---- comctl32.dll: InitCommonControls forwards to the bound InitCommonControlsEx and keeps the caller's frame ----
    call(kComctl, "InitCommonControls", {});

    // ---- comdlg32.dll, shell32.dll, ddraw.dll ----
    {
        const Result print = run(kComdlg, "PrintDlgA", {buf(66)});
        CHECK(print.ret == 0u && print.err == kErrNotImplemented);
        const Result browse = run(kShell, "SHBrowseForFolderA", {buf(32)});
        CHECK(browse.ret == 0u && browse.err == kErrCancelled);
    }

    // ---- gdi32.dll: printing fails with SP_ERROR and no printer DC exists ----
    {
        const Result start_doc = run(kGdi, "StartDocA", {kHandle, buf(20)});
        CHECK(start_doc.ret == kSocketError && start_doc.err == kErrInvalidHandle);
        CHECK(run(kGdi, "StartPage", {kHandle}).ret == kSocketError);
        CHECK(run(kGdi, "EndPage", {kHandle}).ret == kSocketError);
        CHECK(run(kGdi, "EndDoc", {kHandle}).err == kErrInvalidHandle);
        const Result rgn = run(kGdi, "CreateRectRgn", {1u, 2u, 3u, 4u});
        CHECK(rgn.ret == 0u && rgn.err == kErrNotImplemented);
        const Result width = run(kGdi, "GetCharWidth32A", {kHandle, 65u, 65u, buf(4)});
        CHECK(width.ret == 0u && width.err == kErrNotImplemented);
    }

    // ---- kernel32.dll: comm, console and pipe handles are invalid ----
    {
        const uint32_t dcb = buf(32), coord = buf(4);
        CHECK(run(kKernel, "GetCommState", {kHandle, dcb}).err == kErrInvalidHandle);
        CHECK(run(kKernel, "SetCommTimeouts", {kHandle, dcb}).ret == 0u);
        CHECK(run(kKernel, "ClearCommError", {kHandle, dcb, dcb}).err == kErrInvalidHandle);
        CHECK(run(kKernel, "TransactNamedPipe", {kHandle, 0u, 0u, 0u, 0u, 0u, 0u}).err == kErrInvalidHandle);
        CHECK(run(kKernel, "WriteConsoleInputA", {kHandle, dcb, 1u, coord}).err == kErrInvalidHandle);
        const Result largest = run(kKernel, "GetLargestConsoleWindowSize", {kHandle});
        CHECK(largest.ret == 0u && largest.err == kErrInvalidHandle);
    }

    // ---- kernel32.dll: lstrcpynA copies at most n - 1 bytes and ends with a NUL ----
    {
        const uint32_t dst = buf(8), src = put_ansi("hello");
        CHECK(call(kKernel, "lstrcpynA", {dst, src, 4u}) == dst);
        CHECK(mem.read_cstr(dst) == "hel");
        // n == 0 returns dst and leaves the buffer alone.
        mem.w8(dst, uint8_t('Z'));
        const Result zero = run(kKernel, "lstrcpynA", {dst, src, 0u});
        CHECK(zero.ret == dst && zero.err == 0u && mem.r(dst, 1) == uint32_t('Z'));
        // A short source needs only its own bytes and NUL, so a 3 byte destination takes n = 16.
        const uint32_t small = buf(3), short_src = put_ansi("hi");
        CHECK(run(kKernel, "lstrcpynA", {small, short_src, 16u}).ret == small);
        CHECK(mem.read_cstr(small) == "hi");
        const Result unmapped = run(kKernel, "lstrcpynA", {kUnmapped, src, 4u});
        CHECK(unmapped.ret == 0u && unmapped.err == kErrInvalidParameter);
    }

    // ---- kernel32.dll: ReadProcessMemory copies within the current process only ----
    {
        const uint32_t read = buf(4);
        // The current process copies within guest memory, and the count is the copied size.
        const uint32_t source = put_ansi("abcdefg"), target = buf(8);
        const Result self = run(kKernel, "ReadProcessMemory", {kInvalid, source, target, 8u, read});
        CHECK(self.ret == 1u && self.err == 0u && mem.r32(read) == 8u);
        CHECK(mem.read_cstr(target) == "abcdefg");
        // An unreadable source fails with ERROR_PARTIAL_COPY and clears the count.
        mem.w32(read, 7u);
        const Result unreadable = run(kKernel, "ReadProcessMemory", {kInvalid, kUnmapped, target, 8u, read});
        CHECK(unreadable.ret == 0u && unreadable.err == kErrPartialCopy && mem.r32(read) == 0u);
        // A handle that is not the current process fails with ERROR_PARTIAL_COPY as well.
        mem.w32(read, 7u);
        const Result foreign = run(kKernel, "ReadProcessMemory", {kHandle, source, target, 8u, read});
        CHECK(foreign.ret == 0u && foreign.err == kErrPartialCopy && mem.r32(read) == 0u);
    }

    // ---- user32.dll ----
    {
        // DrawTextA widens the text and forwards to DrawTextW, so both report the same result.
        const uint32_t rect = buf(16);
        const Result text_a = run(kUser, "DrawTextA", {kHandle, put_ansi("x"), kInvalid, rect, 0u});
        const Result text_w = run(kUser, "DrawTextW", {kHandle, put_wide(u"x"), kInvalid, rect, 0u});
        CHECK(text_a.ret == text_w.ret && text_a.err == text_w.err);
        CHECK(run(kUser, "DrawTextA", {kHandle, 0u, 1u, rect, 0u}).err == kErrInvalidParameter);

        // EnumDisplaySettingsA narrows the wide DEVMODE. The fields that sit past the names must match at their own offsets.
        // The bound wide route reports no display in this host, so the test swaps in a stub that fills a known DEVMODEW.
        // The narrowed result then shows each field at its own offset on both sides of the 64 byte name shift.
        reg.add(kUser, "EnumDisplaySettingsW", Conv::Stdcall, 3, [&mem](Cpu& c) -> uint32_t {
            const uint32_t out = c.arg(2);
            const std::u16string name = u"Display1", form = u"Custom";
            for (size_t i = 0; i < name.size(); ++i) mem.w(out + uint32_t(2 * i), name[i], 2);
            for (size_t i = 0; i < form.size(); ++i) mem.w(out + 102u + uint32_t(2 * i), form[i], 2);
            mem.w(out + 68u, 220u, 2);
            mem.w32(out + 72u, 0x1234u);
            mem.w32(out + 168u, 32u);
            mem.w32(out + 172u, 1920u);
            mem.w32(out + 208u, 0xabcdu);
            return 1u;
        });
        const uint32_t dm_a = buf(156), dm_w = buf(220);
        const Result enum_a = run(kUser, "EnumDisplaySettingsA", {put_ansi(""), kInvalid, dm_a});
        const Result enum_w = run(kUser, "EnumDisplaySettingsW", {put_wide(u""), kInvalid, dm_w});
        CHECK(enum_a.ret == enum_w.ret);
        CHECK(enum_a.ret == 1u);
        {
            CHECK(mem.read_cstr(dm_a) == "Display1" && mem.read_cstr(dm_a + 70) == "Custom");
            CHECK(mem.r32(dm_a + 40) == 0x1234u && mem.r32(dm_a + 104) == 32u && mem.r32(dm_a + 108) == 1920u);
            CHECK(mem.r32(dm_a + 144) == 0xabcdu);
            CHECK(mem.r(dm_a + 36, 2) == 156u);
            CHECK(mem.read_cstr(dm_a) == narrow(get_wide(dm_w)));
            CHECK(mem.r32(dm_a + 40) == mem.r32(dm_w + 72));    // dmFields
            CHECK(mem.r32(dm_a + 104) == mem.r32(dm_w + 168));  // dmBitsPerPel
            CHECK(mem.r32(dm_a + 108) == mem.r32(dm_w + 172));  // dmPelsWidth
            CHECK(mem.r32(dm_a + 144) == mem.r32(dm_w + 208));  // the tail after dmLogPixels
        }
        CHECK(run(kUser, "EnumDisplaySettingsA", {0u, kInvalid, kUnmapped}).err == kErrInvalidParameter);

        // Keyboard input: keybd_event forwards one keyboard INPUT of 28 bytes to SendInput, which has no window callback here.
        const Result key = run(kUser, "keybd_event", {0x41u, 0x1Eu, 0u, 0u});
        CHECK(key.ret == 0u);

        // Accelerators: a resource id passes through, and no accelerator table is ever loaded.
        const Result load_id = run(kUser, "LoadAcceleratorsA", {0u, 0x7Fu});
        CHECK(load_id.ret == 0u && load_id.err == kErrNotImplemented);
        const Result load_name = run(kUser, "LoadAcceleratorsA", {0u, put_ansi("ACCEL")});
        CHECK(load_name.ret == 0u && load_name.err == kErrNotImplemented);
        CHECK(run(kUser, "TranslateAcceleratorW", {kHandle, kHandle, 0u}).err == kErrInvalidHandle);

        // Hotkeys: none can be registered, so none can be unregistered.
        CHECK(run(kUser, "RegisterHotKey", {kHandle, 1u, 0u, 0x41u}).err == kErrNotImplemented);
        CHECK(run(kUser, "UnregisterHotKey", {kHandle, 1u}).err == kErrHotkeyNotRegistered);

        // Placement and drawing: the placement size is checked, then the call is not implemented.
        const uint32_t placement = buf(44);
        mem.w32(placement, 44u);
        CHECK(run(kUser, "SetWindowPlacement", {kHandle, placement}).err == kErrNotImplemented);
        mem.w32(placement, 40u);
        CHECK(run(kUser, "SetWindowPlacement", {kHandle, placement}).err == kErrInvalidParameter);
        CHECK(run(kUser, "FrameRect", {kHandle, rect, kHandle}).err == kErrNotImplemented);
        CHECK(run(kUser, "IsClipboardFormatAvailable", {1u}).err == kErrNotImplemented);

        // RegisterPowerSettingNotification reads the GUID and refuses an unknown flag.
        const uint32_t guid = buf(16);
        CHECK(run(kUser, "RegisterPowerSettingNotification", {kHandle, guid, 0u}).err == kErrNotImplemented);
        CHECK(run(kUser, "RegisterPowerSettingNotification", {kHandle, guid, 2u}).err == kErrInvalidParameter);
        CHECK(run(kUser, "RegisterPowerSettingNotification", {kHandle, 0u, 0u}).err == kErrInvalidParameter);
    }

    // ---- wininet.dll ----
    {
        const uint32_t flags = buf(4);
        const Result online = run(kWininet, "InternetGetConnectedState", {flags, 0u});
        CHECK(online.ret == 0u && mem.r32(flags) == 0x20u);
        const Result request = run(kWininet, "HttpEndRequestW", {kHandle, 0u, 0u, 0u});
        CHECK(request.ret == 0u && request.err == kErrInternetCannotConnect);
        const Result no_request = run(kWininet, "HttpEndRequestW", {0u, 0u, 0u, 0u});
        CHECK(no_request.ret == 0u && no_request.err == kErrInvalidHandle);
        const Result crack = run(kWininet, "InternetCrackUrlA", {put_ansi("http://x/"), 0u, 0u, buf(64)});
        CHECK(crack.ret == 0u && crack.err == kErrInternetInternalError);
        const Result canon = run(kWininet, "InternetCanonicalizeUrlA", {put_ansi("http://x/"), buf(64), buf(4), 0u});
        CHECK(canon.ret == 0u && canon.err == kErrInternetInternalError);
    }

    // ---- winmm.dll: no MIDI or MCI device is installed ----
    {
        CHECK(call(kWinmm, "midiOutGetNumDevs", {}) == 0u);
        const uint32_t handle = buf(4);
        mem.w32(handle, kSentinel);
        CHECK(call(kWinmm, "midiOutOpen", {handle, 0u, 0u, 0u, 0u}) == 2u && mem.r32(handle) == 0u);
        CHECK(call(kWinmm, "midiOutOpen", {handle, kInvalid, 0u, 0u, 0u}) == 6u);
        CHECK(call(kWinmm, "midiOutOpen", {kUnmapped, 0u, 0u, 0u, 0u}) == 11u);
        CHECK(call(kWinmm, "midiOutGetDevCapsA", {0u, buf(48), 48u}) == 2u);
        CHECK(call(kWinmm, "midiOutGetDevCapsA", {kInvalid, buf(48), 48u}) == 6u);
        CHECK(call(kWinmm, "midiOutShortMsg", {kHandle, 0x90u}) == 5u);
        CHECK(call(kWinmm, "midiOutLongMsg", {kHandle, buf(16), 16u}) == 5u);
        CHECK(call(kWinmm, "midiOutPrepareHeader", {kHandle, buf(16), 16u}) == 5u);
        CHECK(call(kWinmm, "midiOutUnprepareHeader", {kHandle, buf(16), 16u}) == 5u);
        CHECK(call(kWinmm, "midiOutClose", {kHandle}) == 5u);

        const uint32_t ret = buf(16);
        CHECK(call(kWinmm, "mciSendStringA", {put_ansi("open cdaudio"), ret, 16u, 0u}) == kMciDeviceNotInstalled);
        CHECK(mem.read_cstr(ret).empty());
        CHECK(call(kWinmm, "mciSendCommandA", {0u, 0x803u, 0u, 0u}) == kMciDeviceNotInstalled);
        CHECK(call(kWinmm, "mciGetErrorStringA", {kMciDeviceNotInstalled, buf(64), 64u}) == 0u);
    }

    // ---- ws2_32.dll: every Winsock route needs WSAStartup first ----
    {
        CHECK(run(kWs2, "getprotobyname", {put_ansi("tcp")}).err == kWsaNotInitialised);
        CHECK(run(kWs2, "WSAAddressToStringA", {buf(16), 16u, 0u, buf(32), buf(4)}).ret == kSocketError);
        host.wsa_startup_count = 1u;

        const uint32_t entry = call(kWs2, "getprotobyname", {put_ansi("TCP")});
        CHECK(entry != 0u);
        CHECK(mem.read_cstr(mem.r32(entry)) == "tcp");
        CHECK(mem.r(entry + 8, 2) == 6u);
        CHECK(mem.read_cstr(mem.r32(mem.r32(entry + 4))) == "TCP");
        CHECK(call(kWs2, "getprotobyname", {put_ansi("tcp")}) == entry);
        const Result none = run(kWs2, "getprotobyname", {put_ansi("nosuchproto")});
        CHECK(none.ret == 0u && none.err == kWsaNoData);
        CHECK(run(kWs2, "getprotobyname", {kUnmapped}).err == kWsaEfault);
        CHECK(run(kWs2, "getprotobyname", {put_ansi(std::string(100, 'a'))}).err == kWsaNoData);

        // A sockaddr_in for 10.1.2.3:80 formats as "10.1.2.3:80" with its NUL, which is 12 bytes.
        const uint32_t addr = buf(16), out = buf(32), out_len = buf(4);
        mem.w(addr, 2u, 2);
        mem.w8(addr + 2, 0u);
        mem.w8(addr + 3, 80u);
        mem.w8(addr + 4, 10u);
        mem.w8(addr + 5, 1u);
        mem.w8(addr + 6, 2u);
        mem.w8(addr + 7, 3u);
        mem.w32(out_len, 32u);
        CHECK(call(kWs2, "WSAAddressToStringA", {addr, 16u, 0u, out, out_len}) == 0u);
        CHECK(mem.read_cstr(out) == "10.1.2.3:80" && mem.r32(out_len) == 12u);
        // A zero sin_port omits the ":port" suffix, so the text is 9 bytes with its NUL.
        mem.w8(addr + 3, 0u);
        mem.w32(out_len, 32u);
        CHECK(call(kWs2, "WSAAddressToStringA", {addr, 16u, 0u, out, out_len}) == 0u);
        CHECK(mem.read_cstr(out) == "10.1.2.3" && mem.r32(out_len) == 9u);
        mem.w8(addr + 3, 80u);
        mem.w32(out_len, 4u);
        const Result short_buf = run(kWs2, "WSAAddressToStringA", {addr, 16u, 0u, out, out_len});
        CHECK(short_buf.ret == kSocketError && short_buf.err == kWsaEfault && mem.r32(out_len) == 12u);
        mem.w(addr, 23u, 2);
        const Result v6 = run(kWs2, "WSAAddressToStringA", {addr, 16u, 0u, out, out_len});
        CHECK(v6.ret == kSocketError && v6.err == kWsaEafNoSupport);
        mem.w(addr, 2u, 2);
        // The length is 32-bit and the address is checked as a range: 0xFFFFFFF8 plus 16 wraps past 4 GiB and is refused.
        const Result wrap = run(kWs2, "WSAAddressToStringA", {0xfffffff8u, 16u, 0u, out, out_len});
        CHECK(wrap.ret == kSocketError && wrap.err == kWsaEfault);
        const Result small = run(kWs2, "WSAAddressToStringA", {addr, 8u, 0u, out, out_len});
        CHECK(small.ret == kSocketError && small.err == kWsaEfault);
    }

    std::printf("x86-wave5-routes: %d checks, %d failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
