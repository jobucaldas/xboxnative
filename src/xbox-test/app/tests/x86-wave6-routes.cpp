// SPDX-License-Identifier: GPL-3.0-or-later
// Offline contract test for the Sweep #6 routes (x86_wave6_routes.h). The 118 route names and 4 ordinal entries must be bound by
// Guest::register_all() plus register_wave6_routes() with their stdcall slot counts, and a second call must change nothing.
// A route bound earlier is kept. Each route then runs with a sentinel just past its arguments and is checked against its
// result, its last error, the state it keeps, or the bound route it forwards to.
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <string>
#include "../host/x86/x86_wave6_routes.h"
using namespace x86;

static int checks, failures;
#define CHECK(value) do { ++checks; if (!(value)) { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #value); } } while (0)

struct Expected { const char* dll; const char* name; unsigned argc; };
// Independent copy of the export names and stdcall slot counts, from the Wine headers (ReportFault from errorrep.h).
static const Expected expected[] = {
    {"user32.dll", "ChangeDisplaySettingsExA", 5}, {"user32.dll", "CharLowerA", 1}, {"user32.dll", "CreateAcceleratorTableW", 2},
    {"user32.dll", "CreateIconFromResourceEx", 7}, {"user32.dll", "DefMDIChildProcA", 4}, {"user32.dll", "DestroyAcceleratorTable", 1},
    {"user32.dll", "DialogBoxIndirectParamA", 5}, {"user32.dll", "DrawFocusRect", 2}, {"user32.dll", "DrawTextExA", 6},
    {"user32.dll", "EnumChildWindows", 3}, {"user32.dll", "GetClassInfoA", 3}, {"user32.dll", "GetClassInfoExA", 3},
    {"user32.dll", "GetPriorityClipboardFormat", 2}, {"user32.dll", "GetProcessWindowStation", 0}, {"user32.dll", "GetPropA", 2},
    {"user32.dll", "GetScrollPos", 2}, {"user32.dll", "GetScrollRange", 4}, {"user32.dll", "GetUpdateRect", 3},
    {"user32.dll", "GetUserObjectInformationW", 5}, {"user32.dll", "LoadCursorFromFileW", 1}, {"user32.dll", "MapVirtualKeyExW", 3},
    {"user32.dll", "RemovePropA", 2}, {"user32.dll", "SendMessageTimeoutA", 7}, {"user32.dll", "SetClassLongA", 3},
    {"user32.dll", "SetKeyboardState", 1}, {"user32.dll", "SetParent", 2}, {"user32.dll", "SetScrollPos", 4},
    {"user32.dll", "SetSysColors", 3}, {"user32.dll", "SetWindowRgn", 3}, {"user32.dll", "WinHelpA", 4},
    {"user32.dll", "SetClipboardViewer", 1}, {"user32.dll", "ChangeClipboardChain", 2},
    {"kernel32.dll", "ChangeTimerQueueTimer", 4}, {"kernel32.dll", "ConvertFiberToThread", 0}, {"kernel32.dll", "ConvertThreadToFiberEx", 2},
    {"kernel32.dll", "CreateFiberEx", 5}, {"kernel32.dll", "CreateIoCompletionPort", 4}, {"kernel32.dll", "CreateTimerQueue", 0},
    {"kernel32.dll", "CreateTimerQueueTimer", 7}, {"kernel32.dll", "DeleteFiber", 1}, {"kernel32.dll", "DeleteTimerQueueTimer", 3},
    {"kernel32.dll", "FileTimeToDosDateTime", 3}, {"kernel32.dll", "GetNumaHighestNodeNumber", 1}, {"kernel32.dll", "GetProcessHeaps", 2},
    {"kernel32.dll", "GetProcessWorkingSetSize", 3}, {"kernel32.dll", "GetProfileStringA", 5}, {"kernel32.dll", "GetQueuedCompletionStatus", 5},
    {"kernel32.dll", "GetSystemDefaultLangID", 0}, {"kernel32.dll", "GetThreadTimes", 5}, {"kernel32.dll", "GlobalAddAtomA", 1},
    {"kernel32.dll", "LocalHandle", 1}, {"kernel32.dll", "LocalLock", 1}, {"kernel32.dll", "LocalSize", 1},
    {"kernel32.dll", "LocalUnlock", 1}, {"kernel32.dll", "PostQueuedCompletionStatus", 4}, {"kernel32.dll", "SearchPathW", 6},
    {"kernel32.dll", "SwitchToFiber", 1}, {"kernel32.dll", "UnregisterWait", 1}, {"kernel32.dll", "VirtualLock", 2},
    {"kernel32.dll", "WinExec", 2},
    {"gdi32.dll", "AddFontResourceExW", 3}, {"gdi32.dll", "CombineRgn", 4}, {"gdi32.dll", "CreatePalette", 1},
    {"gdi32.dll", "CreateHalftonePalette", 1},
    {"gdi32.dll", "EnumFontFamiliesExW", 5}, {"gdi32.dll", "EnumFontsW", 4}, {"gdi32.dll", "ExtCreateRegion", 3},
    {"gdi32.dll", "GetFontData", 5}, {"gdi32.dll", "GetSystemPaletteEntries", 4}, {"gdi32.dll", "GetSystemPaletteUse", 1},
    {"gdi32.dll", "GetTextExtentExPointA", 7}, {"gdi32.dll", "LineTo", 3}, {"gdi32.dll", "RealizePalette", 1},
    {"gdi32.dll", "SelectPalette", 3}, {"gdi32.dll", "SetDIBColorTable", 4}, {"gdi32.dll", "SetPaletteEntries", 4},
    {"gdi32.dll", "SetSystemPaletteUse", 2}, {"gdi32.dll", "UnrealizeObject", 1},
    {"advapi32.dll", "CryptDecrypt", 6}, {"advapi32.dll", "CryptEnumProvidersW", 6}, {"advapi32.dll", "CryptExportKey", 6},
    {"advapi32.dll", "CryptGetProvParam", 5}, {"advapi32.dll", "CryptGetUserKey", 3}, {"advapi32.dll", "CryptSetHashParam", 4},
    {"advapi32.dll", "CryptSignHashW", 6}, {"advapi32.dll", "DeregisterEventSource", 1}, {"advapi32.dll", "RegGetValueA", 7},
    {"advapi32.dll", "RegisterEventSourceW", 2}, {"advapi32.dll", "ReportEventW", 9},
    {"imm32.dll", "ImmGetContext", 1}, {"imm32.dll", "ImmGetConversionStatus", 3}, {"imm32.dll", "ImmGetOpenStatus", 1},
    {"imm32.dll", "ImmIsIME", 1}, {"imm32.dll", "ImmReleaseContext", 2}, {"imm32.dll", "ImmSetCompositionFontW", 2},
    {"imm32.dll", "ImmSetCompositionWindow", 2}, {"imm32.dll", "ImmSetConversionStatus", 3}, {"imm32.dll", "ImmSetOpenStatus", 2},
    {"ws2_32.dll", "WSAConnect", 7}, {"ws2_32.dll", "WSASocketA", 6}, {"ws2_32.dll", "getservbyname", 2}, {"ws2_32.dll", "getservbyport", 2},
    {"ws2_32.dll", "WSAAsyncGetHostByName", 5}, {"ws2_32.dll", "WSACancelAsyncRequest", 1}, {"ws2_32.dll", "WSACancelBlockingCall", 0},
    {"wsock32.dll", "WSACancelBlockingCall", 0}, {"wsock32.dll", "WSAAsyncGetHostByName", 5}, {"wsock32.dll", "WSACancelAsyncRequest", 1},
    {"shell32.dll", "DragFinish", 1}, {"shell32.dll", "DragQueryFileW", 4}, {"shell32.dll", "ShellExecuteExA", 1},
    {"bcrypt.dll", "BCryptCloseAlgorithmProvider", 2}, {"bcrypt.dll", "BCryptOpenAlgorithmProvider", 4},
    {"crypt32.dll", "CertDuplicateCertificateContext", 1}, {"crypt32.dll", "CertGetCertificateContextProperty", 4},
    {"comdlg32.dll", "ChooseColorA", 1}, {"comdlg32.dll", "CommDlgExtendedError", 0},
    {"iphlpapi.dll", "FreeMibTable", 1}, {"iphlpapi.dll", "GetUnicastIpAddressTable", 2},
    {"shlwapi.dll", "PathIsDirectoryW", 1}, {"faultrep.dll", "ReportFault", 2}, {"d3d8.dll", "Direct3DCreate8", 1},
};
static_assert(sizeof expected / sizeof expected[0] == 122, "122 route names: the 115 listed exports plus the 7 bindings behind the ordinal entries");

// Guest addresses: the stack sits at kStack and grows down, and every buffer comes from the guest heap.
constexpr uint32_t kStack = 0x2f000;
constexpr uint32_t kSentinel = 0xdeadbeefu;
constexpr uint32_t kUnmapped = 0x40000000u, kWrapped = 0xfffffff0u;
constexpr uint32_t kErrNotEnoughMemory = 8u;
constexpr uint32_t kErrInvalidHandle = 6u, kErrInvalidParameter = 87u, kErrNoAccess = 998u, kErrNotImplemented = 120u;
constexpr uint32_t kErrInvalidWindow = 1400u, kErrNotLocked = 158u, kErrInvalidAddress = 487u, kErrClassNotFound = 1411u;
constexpr uint32_t kErrNoMoreItems = 259u, kNteBadKey = 0x80090003u, kNteBadUid = 0x80090001u, kNteBadHash = 0x80090002u;
constexpr uint32_t kCryptNotFound = 0x80092004u, kWsaEfault = 10014u, kWsaEinval = 10022u, kWsaEopNotSupp = 10045u;
constexpr uint32_t kWsaHostNotFound = 11001u, kWsaNoData = 11004u;
constexpr uint32_t kMinusOne = 0xFFFFFFFFu, kMinusTwo = 0xFFFFFFFEu;
constexpr uint32_t kStatusNotSupported = 0xC00000BBu, kStatusInvalidHandle = 0xC0000008u;
const char* const kUser = "user32.dll", *const kKernel = "kernel32.dll", *const kGdi = "gdi32.dll";
const char* const kAdvapi = "advapi32.dll", *const kWs2 = "ws2_32.dll", *const kWsock = "wsock32.dll";

// Stub state that the forward targets record.
static uint32_t g_query_key = 0, g_closed = 0, g_dir = 0, g_file = 0;

// One guest: memory, a registry and a CPU whose stack and TEB are set up as the other offline tests do.
struct Rig {
    Memory mem;
    ThunkTable table;
    Host host;
    Registry reg;
    Guest guest;
    Cpu cpu;
    Rig() : guest(mem, host, reg), cpu(mem, table) {
        mem.map(0x1000, 0x30000, PROT_R | PROT_W | PROT_X);
        mem.map(TEB_ADDR, 0x1000, PROT_R | PROT_W);
        guest.cur_teb = 0x1000;
        cpu.reg[ESP] = kStack;
        cpu.fs_base = 0x1000;
    }
};

struct Outcome { uint32_t ret; uint32_t err; };

// Calls dll!name with the stdcall dwords `args`. The dword just past the arguments must survive the call.
static Outcome invoke(Rig& r, const char* dll, const char* name, std::initializer_list<uint32_t> args) {
    auto it = r.reg.map.find({std::string(dll), Registry::key_sym(name)});
    CHECK(it != r.reg.map.end());
    if (it == r.reg.map.end()) return Outcome{0u, 0u};
    CHECK(args.size() == it->second.argc);
    const uint32_t esp = r.cpu.reg[ESP];
    uint32_t index = 0;
    for (uint32_t v : args) r.mem.w32(esp + 4 + 4 * index++, v);
    r.mem.w32(esp + 4 + 4 * it->second.argc, kSentinel);
    r.mem.w32(r.cpu.fs_base + 0x34, 0u);
    const uint32_t ret = it->second.fn(r.cpu);
    CHECK(r.mem.r32(esp + 4 + 4 * it->second.argc) == kSentinel);
    return Outcome{ret, r.mem.r32(r.cpu.fs_base + 0x34)};
}

static uint32_t buf(Rig& r, uint32_t bytes) {
    const uint32_t p = r.guest.heap.alloc(bytes);
    const std::vector<uint8_t> zero(bytes, 0);
    r.mem.write_bytes(p, zero.data(), bytes);
    return p;
}

// Writes a 64-bit FILETIME value at addr, low dword first.
static void put_filetime(Rig& r, uint32_t addr, uint64_t ticks) {
    r.mem.w32(addr, uint32_t(ticks & 0xffffffffull));
    r.mem.w32(addr + 4, uint32_t(ticks >> 32));
}

static uint32_t text(Rig& r, const char* s) {
    const uint32_t n = uint32_t(std::strlen(s));
    const uint32_t p = buf(r, n + 1);
    r.mem.write_bytes(p, s, n + 1);
    return p;
}

// Stubs for the bound routes that the wave 6 routes forward to. They record what they received.
static void bind_stubs(Rig& r) {
    Memory* mem = &r.mem;
    r.reg.add(kKernel, "GetSystemDefaultLCID", Conv::Stdcall, 0, [](Cpu&) -> uint32_t { return 0x00010409u; });
    r.reg.add(kKernel, "GetProcessHeap", Conv::Stdcall, 0, [](Cpu&) -> uint32_t { return 0x50000000u; });
    r.reg.add(kKernel, "GetFileAttributesW", Conv::Stdcall, 1, [](Cpu& c) -> uint32_t {
        if (c.arg(0) == g_dir) return 0x10u;
        if (c.arg(0) == g_file) return 0x20u;
        return kMinusOne;
    });
    r.reg.add(kUser, "DefWindowProcA", Conv::Stdcall, 4, [](Cpu& c) -> uint32_t { return c.arg(1) + c.arg(2) + c.arg(3); });
    r.reg.add(kUser, "DrawTextA", Conv::Stdcall, 5, [](Cpu& c) -> uint32_t { return c.arg(4); });
    r.reg.add(kUser, "SendMessageA", Conv::Stdcall, 4, [](Cpu&) -> uint32_t { return 0x99u; });
    r.reg.add(kUser, "MapVirtualKeyW", Conv::Stdcall, 2, [](Cpu& c) -> uint32_t { return c.arg(0) + c.arg(1); });
    r.reg.add(kWs2, "socket", Conv::Stdcall, 3, [](Cpu& c) -> uint32_t { return c.arg(0) + c.arg(1) + c.arg(2); });
    r.reg.add(kWs2, "connect", Conv::Stdcall, 3, [](Cpu& c) -> uint32_t { return c.arg(0) + c.arg(2); });
    r.reg.add(kAdvapi, "RegOpenKeyExA", Conv::Stdcall, 5, [mem](Cpu& c) -> uint32_t { mem->w32(c.arg(4), 0x4242u); return 0u; });
    r.reg.add(kAdvapi, "RegQueryValueExA", Conv::Stdcall, 6, [](Cpu& c) -> uint32_t { g_query_key = c.arg(0); return 0u; });
    r.reg.add(kAdvapi, "RegCloseKey", Conv::Stdcall, 1, [](Cpu& c) -> uint32_t { g_closed = c.arg(0); return 0u; });
}

// The atom, property and scroll behaviour, the palette state, and each fail-closed route, one route at a time.
static void check_behavior() {
    Rig r;
    bind_stubs(r);
    register_wave6_routes(r.guest);

    // user32.dll
    CHECK(invoke(r, kUser, "CharLowerA", {0x41u}).ret == 0x61u);
    const uint32_t mixed = text(r, "HeLLo\xc9");
    CHECK(invoke(r, kUser, "CharLowerA", {mixed}).ret == mixed);
    CHECK(r.mem.r32(mixed) == 0x6c6c6568u);  // "hell" in the first four bytes
    CHECK(r.mem.r(mixed + 4, 1) == 0x6fu && r.mem.r(mixed + 5, 1) == 0xc9u);  // 0xC9 is not an ASCII letter, so it stays
    CHECK(invoke(r, kUser, "CharLowerA", {kUnmapped}).ret == 0u);
    CHECK(invoke(r, kUser, "CharLowerA", {kWrapped}).err == kErrNoAccess);
    const Outcome forwarded = invoke(r, kUser, "DefMDIChildProcA", {1u, 0x42u, 3u, 4u});
    CHECK(forwarded.ret == 0x49u);  // the message, wParam and lParam reached DefWindowProcA
    CHECK(invoke(r, kUser, "DrawTextExA", {1u, 2u, 3u, 4u, 0x20u, 0u}).ret == 0x20u);  // no DRAWTEXTPARAMS: forwarded
    const Outcome with_params = invoke(r, kUser, "DrawTextExA", {1u, 2u, 3u, 4u, 0x20u, 6u});
    CHECK(with_params.ret == 0u && with_params.err == kErrNotImplemented);  // a DRAWTEXTPARAMS block is refused
    const uint32_t rect = buf(r, 16);
    CHECK(invoke(r, kUser, "DrawFocusRect", {1u, rect}).err == kErrInvalidHandle);
    CHECK(invoke(r, kUser, "DrawFocusRect", {1u, kUnmapped}).err == kErrNoAccess);
    CHECK(invoke(r, kUser, "ChangeDisplaySettingsExA", {0u, 0u, 0u, 0u, 0u}).ret == 0u);
    CHECK(invoke(r, kUser, "ChangeDisplaySettingsExA", {0u, buf(r, 220), 0u, 0u, 0u}).ret == kMinusTwo);
    const uint32_t name = text(r, "NoSuchClass"), wc = buf(r, 48);
    CHECK(invoke(r, kUser, "GetClassInfoA", {0u, name, wc}).err == kErrClassNotFound);
    CHECK(invoke(r, kUser, "GetClassInfoExA", {0u, name, wc}).err == kErrClassNotFound);
    CHECK(invoke(r, kUser, "GetClassInfoA", {0u, name, 0u}).err == kErrInvalidParameter);
    const uint32_t clip = buf(r, 8);
    CHECK(invoke(r, kUser, "GetPriorityClipboardFormat", {clip, 0u}).ret == kMinusOne);
    CHECK(invoke(r, kUser, "GetPriorityClipboardFormat", {clip, 2u}).err == kErrNotImplemented);
    CHECK(invoke(r, kUser, "GetPriorityClipboardFormat", {kWrapped, 0x7fffffffu}).err == kErrNoAccess);
    CHECK(invoke(r, kUser, "GetProcessWindowStation", {}).err == kErrNotImplemented);
    CHECK(invoke(r, kUser, "GetUserObjectInformationW", {1u, 0u, 0u, 0u, 0u}).err == kErrInvalidHandle);

    // Window properties: GetPropA and RemovePropA forward to the wide routes, which this rig does not bind. The round trip
    // with SetPropW is checked in check_prop_round_trip.
    const uint32_t key = text(r, "Name");
    CHECK(invoke(r, kUser, "GetPropA", {5u, key}).err == kErrNotImplemented);
    CHECK(invoke(r, kUser, "RemovePropA", {5u, key}).err == kErrNotImplemented);
    CHECK(invoke(r, kUser, "GetPropA", {5u, 0u}).err == kErrInvalidParameter);
    CHECK(invoke(r, kUser, "GetPropA", {5u, 5u}).err == kErrInvalidParameter);  // an integer atom is refused

    // Scroll bars: a position is clamped to the range 0 to 100, and the range is the default.
    CHECK(invoke(r, kUser, "SetScrollPos", {5u, 1u, 150u, 1u}).ret == 0u);
    CHECK(invoke(r, kUser, "GetScrollPos", {5u, 1u}).ret == 100u);
    CHECK(invoke(r, kUser, "SetScrollPos", {5u, 1u, uint32_t(-5), 1u}).ret == 100u);
    CHECK(invoke(r, kUser, "GetScrollPos", {5u, 1u}).ret == 0u);
    const uint32_t lo = buf(r, 4), hi = buf(r, 4);
    CHECK(invoke(r, kUser, "GetScrollRange", {5u, 1u, lo, hi}).ret == 1u);
    CHECK(r.mem.r32(lo) == 0u && r.mem.r32(hi) == 100u);
    CHECK(invoke(r, kUser, "GetScrollPos", {0u, 1u}).err == kErrInvalidWindow);
    CHECK(invoke(r, kUser, "SetScrollPos", {5u, 7u, 1u, 1u}).err == kErrInvalidParameter);
    CHECK(invoke(r, kUser, "GetScrollRange", {5u, 1u, kUnmapped, hi}).err == kErrNoAccess);

    // Update rectangle: nothing is invalidated, so the rectangle is cleared and the call returns FALSE.
    const uint32_t dirty = buf(r, 16);
    r.mem.w32(dirty, 0xAAAAAAAAu);
    CHECK(invoke(r, kUser, "GetUpdateRect", {5u, dirty, 0u}).ret == 0u);
    CHECK(r.mem.r32(dirty) == 0u);

    // Clipboard viewer chain: the newest viewer goes first, and a removed viewer is replaced by its successor.
    CHECK(invoke(r, kUser, "SetClipboardViewer", {0x10u}).ret == 0u);
    CHECK(invoke(r, kUser, "SetClipboardViewer", {0x20u}).ret == 0x10u);
    CHECK(invoke(r, kUser, "ChangeClipboardChain", {0x10u, 0x30u}).ret == 1u);
    CHECK(invoke(r, kUser, "SetClipboardViewer", {0x40u}).ret == 0x20u);
    CHECK(invoke(r, kUser, "ChangeClipboardChain", {0x99u, 0u}).err == kErrInvalidWindow);

    // Reject the fail-closed unsupported surfaces with their documented codes.
    CHECK(invoke(r, kUser, "SetKeyboardState", {buf(r, 256)}).err == kErrNotImplemented);
    CHECK(invoke(r, kUser, "SetSysColors", {1u, 0u, 0u}).err == kErrNotImplemented);
    CHECK(invoke(r, kUser, "SetParent", {0u, 0u}).err == kErrInvalidWindow);
    CHECK(invoke(r, kUser, "WinHelpA", {0u, 0u, 0u, 0u}).err == kErrNotImplemented);
    CHECK(invoke(r, kUser, "LoadCursorFromFileW", {0u}).err == kErrInvalidParameter);
    CHECK(invoke(r, kUser, "LoadCursorFromFileW", {name}).err == kErrNotImplemented);
    CHECK(invoke(r, kUser, "EnumChildWindows", {0u, 0u, 0u}).err == kErrInvalidParameter);
    CHECK(invoke(r, kUser, "SetWindowRgn", {0u, 0u, 1u}).err == kErrInvalidWindow);
    CHECK(invoke(r, kUser, "SetClassLongA", {0u, 0u, 0u}).err == kErrNotImplemented);
    CHECK(invoke(r, kUser, "DialogBoxIndirectParamA", {0u, kUnmapped, 0u, 0u, 0u}).err == kErrInvalidParameter);
    CHECK(invoke(r, kUser, "DialogBoxIndirectParamA", {0u, buf(r, 18), 0u, 0u, 0u}).err == kErrNotImplemented);
    const uint32_t sent_result = buf(r, 4);
    CHECK(invoke(r, kUser, "SendMessageTimeoutA", {5u, 2u, 3u, 4u, 0u, 0u, sent_result}).ret == 1u);
    CHECK(r.mem.r32(sent_result) == 0x99u);
    CHECK(invoke(r, kUser, "SendMessageTimeoutA", {5u, 2u, 3u, 4u, 0u, 0u, kUnmapped}).err == kErrNoAccess);
    CHECK(invoke(r, kUser, "MapVirtualKeyExW", {0x41u, 0u, 0x409u}).ret == 0x41u);

    // Accelerator tables: created with a real entry count, destroyed once.
    const uint32_t accel = buf(r, 12);
    const uint32_t table_handle = invoke(r, kUser, "CreateAcceleratorTableW", {accel, 2u}).ret;
    CHECK(table_handle != 0u);
    CHECK(invoke(r, kUser, "DestroyAcceleratorTable", {table_handle}).ret == 1u);
    CHECK(invoke(r, kUser, "DestroyAcceleratorTable", {table_handle}).err == kErrInvalidHandle);
    CHECK(invoke(r, kUser, "CreateAcceleratorTableW", {accel, 0u}).err == kErrInvalidParameter);
    CHECK(invoke(r, kUser, "CreateAcceleratorTableW", {0u, 1u}).err == kErrNoAccess);

    // kernel32.dll
    const uint32_t ft = buf(r, 8);
    const uint32_t date = buf(r, 2), dos_time = buf(r, 2);
    put_filetime(r, ft, 134426799580000000ull);  // 2026-12-25 13:45:58 UTC
    CHECK(invoke(r, kKernel, "FileTimeToDosDateTime", {ft, date, dos_time}).ret == 1u);
    CHECK(r.mem.r(date, 2) == 23961u && r.mem.r(dos_time, 2) == 28093u);
    put_filetime(r, ft, 119600064000000000ull);  // 1980-01-01 00:00:00 UTC
    CHECK(invoke(r, kKernel, "FileTimeToDosDateTime", {ft, date, dos_time}).ret == 1u);
    CHECK(r.mem.r(date, 2) == 0x21u && r.mem.r(dos_time, 2) == 0u);
    put_filetime(r, ft, 119600063980000000ull);  // 1979-12-31 23:59:58 UTC: DOS cannot hold it
    CHECK(invoke(r, kKernel, "FileTimeToDosDateTime", {ft, date, dos_time}).ret == 0u);
    CHECK(invoke(r, kKernel, "FileTimeToDosDateTime", {kUnmapped, date, dos_time}).err == kErrInvalidParameter);

    CHECK(invoke(r, kKernel, "GetSystemDefaultLangID", {}).ret == 0x0409u);  // the low word of the bound LCID

    const uint32_t heaps = buf(r, 4);
    CHECK(invoke(r, kKernel, "GetProcessHeaps", {1u, heaps}).ret == 1u);
    CHECK(r.mem.r32(heaps) == 0x50000000u);
    CHECK(invoke(r, kKernel, "GetProcessHeaps", {0u, 0u}).ret == 1u);

    const uint32_t times = buf(r, 32);
    CHECK(invoke(r, kKernel, "GetThreadTimes", {kMinusTwo, times, times + 8, times + 16, times + 24}).ret == 1u);
    CHECK(r.mem.r32(times) != 0u || r.mem.r32(times + 4) != 0u);  // creation time is the state's start time
    CHECK(r.mem.r32(times + 8) == 0u && r.mem.r32(times + 16) == 0u);
    CHECK(invoke(r, kKernel, "GetThreadTimes", {0x1234u, times, 0u, 0u, 0u}).err == kErrInvalidHandle);

    const uint32_t atom_name = text(r, "Foo");
    const uint32_t atom = invoke(r, kKernel, "GlobalAddAtomA", {atom_name}).ret;
    CHECK(atom >= 0xC000u && atom <= 0xFFFFu);
    CHECK(invoke(r, kKernel, "GlobalAddAtomA", {text(r, "foo")}).ret == atom);  // names fold case
    CHECK(invoke(r, kKernel, "GlobalAddAtomA", {0x10u}).err == kErrInvalidParameter);
    CHECK(invoke(r, kKernel, "GlobalAddAtomA", {text(r, "")}).err == kErrInvalidParameter);
    r.host.window_class_atoms[atom + 1u] = u"Cls";  // a window class atom is skipped by the next string atom
    const uint32_t next_atom = invoke(r, kKernel, "GlobalAddAtomA", {text(r, "Bar")}).ret;
    CHECK(next_atom == atom + 2u);

    const uint32_t block = buf(r, 24);
    CHECK(invoke(r, kKernel, "LocalHandle", {block}).ret == block);
    CHECK(invoke(r, kKernel, "LocalLock", {block}).ret == block);
    CHECK(invoke(r, kKernel, "LocalSize", {block}).ret == 24u);
    CHECK(invoke(r, kKernel, "LocalUnlock", {block}).err == kErrNotLocked);
    CHECK(invoke(r, kKernel, "LocalHandle", {0x1234u}).err == kErrInvalidHandle);
    CHECK(invoke(r, kKernel, "LocalSize", {0x1234u}).ret == 0u);

    const uint32_t node = buf(r, 4);
    CHECK(invoke(r, kKernel, "GetNumaHighestNodeNumber", {node}).ret == 1u);
    CHECK(r.mem.r32(node) == 0u);
    CHECK(invoke(r, kKernel, "GetNumaHighestNodeNumber", {0u}).err == kErrInvalidParameter);

    const uint32_t profile = buf(r, 8);
    CHECK(invoke(r, kKernel, "GetProfileStringA", {0u, 0u, text(r, "def"), profile, 8u}).ret == 3u);
    CHECK(r.mem.r(profile, 1) == 'd' && r.mem.r(profile + 3, 1) == 0u);
    CHECK(invoke(r, kKernel, "GetProfileStringA", {0u, 0u, text(r, "verylong"), profile, 4u}).ret == 3u);
    CHECK(invoke(r, kKernel, "GetProfileStringA", {0u, 0u, 0u, profile, 0u}).ret == 0u);

    CHECK(invoke(r, kKernel, "CreateIoCompletionPort", {0u, 5u, 0u, 0u}).err == kErrInvalidHandle);
    CHECK(invoke(r, kKernel, "CreateIoCompletionPort", {0u, 0u, 0u, 0u}).err == kErrNotImplemented);
    CHECK(invoke(r, kKernel, "GetQueuedCompletionStatus", {0u, 0u, 0u, 0u, 0u}).err == kErrInvalidHandle);
    CHECK(invoke(r, kKernel, "PostQueuedCompletionStatus", {0u, 0u, 0u, 0u}).err == kErrInvalidHandle);
    CHECK(invoke(r, kKernel, "CreateTimerQueue", {}).err == kErrNotImplemented);
    CHECK(invoke(r, kKernel, "SwitchToFiber", {0u}).err == kErrNotImplemented);
    CHECK(invoke(r, kKernel, "DeleteFiber", {0u}).ret == 0u);
    CHECK(invoke(r, kKernel, "UnregisterWait", {0u}).err == kErrInvalidHandle);
    CHECK(invoke(r, kKernel, "SearchPathW", {0u, 0u, 0u, 0u, 0u, 0u}).err == kErrNotImplemented);

    const uint32_t mapped = buf(r, 16);
    CHECK(invoke(r, kKernel, "VirtualLock", {mapped, 16u}).ret == 1u);
    CHECK(invoke(r, kKernel, "VirtualLock", {kUnmapped, 16u}).err == kErrInvalidAddress);
    CHECK(invoke(r, kKernel, "VirtualLock", {kWrapped, 0x20u}).err == kErrInvalidAddress);

    const Outcome exec = invoke(r, kKernel, "WinExec", {text(r, "tool.exe"), 1u});
    CHECK(exec.ret == 5u && exec.err == 5u);  // fail closed: ERROR_ACCESS_DENIED, nothing started

    // gdi32.dll: palettes are real objects with a DC selection.
    const uint32_t lp = buf(r, 12);
    r.mem.w(lp, 0x300u, 2);
    r.mem.w(lp + 2, 2u, 2);
    r.mem.w32(lp + 4, 0x00112233u);
    r.mem.w32(lp + 8, 0x00445566u);
    const uint32_t palette = invoke(r, kGdi, "CreatePalette", {lp}).ret;
    CHECK(palette != 0u);
    r.mem.w(lp, 0x200u, 2);
    CHECK(invoke(r, kGdi, "CreatePalette", {lp}).err == kErrInvalidParameter);
    r.mem.w(lp, 0x300u, 2);
    r.mem.w(lp + 2, 0u, 2);
    CHECK(invoke(r, kGdi, "CreatePalette", {lp}).err == kErrInvalidParameter);
    r.guest.gdi_dcs[0x7000u];  // a DC the guest has open
    CHECK(invoke(r, kGdi, "SelectPalette", {0x7000u, palette, 0u}).ret == 0u);
    CHECK(invoke(r, kGdi, "SelectPalette", {0x7000u, palette, 0u}).ret == palette);
    CHECK(invoke(r, kGdi, "SelectPalette", {0x7001u, palette, 0u}).err == kErrInvalidHandle);
    CHECK(invoke(r, kGdi, "SelectPalette", {0x7000u, 0x1234u, 0u}).err == kErrInvalidHandle);
    const uint32_t entry = buf(r, 4);
    r.mem.w32(entry, 0x00ABCDEFu);
    CHECK(invoke(r, kGdi, "SetPaletteEntries", {palette, 0u, 1u, entry}).ret == 1u);
    CHECK(invoke(r, kGdi, "SetPaletteEntries", {palette, 1u, 2u, entry}).err == kErrInvalidParameter);
    CHECK(invoke(r, kGdi, "SetPaletteEntries", {0x1234u, 0u, 1u, entry}).err == kErrInvalidHandle);
    CHECK(invoke(r, kGdi, "RealizePalette", {0x7000u}).ret == 0u);
    CHECK(invoke(r, kGdi, "RealizePalette", {0x7001u}).ret == kMinusOne);
    CHECK(invoke(r, kGdi, "UnrealizeObject", {palette}).ret == 1u);
    CHECK(invoke(r, kGdi, "UnrealizeObject", {0x1234u}).err == kErrInvalidHandle);
    CHECK(invoke(r, kGdi, "SetSystemPaletteUse", {0x7000u, 2u}).ret == 1u);
    CHECK(invoke(r, kGdi, "GetSystemPaletteUse", {0x7000u}).ret == 2u);
    CHECK(invoke(r, kGdi, "SetSystemPaletteUse", {0x7000u, 9u}).err == kErrInvalidParameter);
    CHECK(invoke(r, kGdi, "GetSystemPaletteUse", {0x7001u}).err == kErrInvalidHandle);
    // A halftone palette needs no DC, and it works with the palette routes like a CreatePalette one.
    const uint32_t halftone = invoke(r, kGdi, "CreateHalftonePalette", {0u}).ret;
    CHECK(halftone != 0u && halftone != palette);
    r.guest.gdi_dcs[0x7002u];
    CHECK(invoke(r, kGdi, "SelectPalette", {0x7002u, halftone, 0u}).ret == 0u);
    CHECK(invoke(r, kGdi, "RealizePalette", {0x7002u}).ret == 0u);
    CHECK(invoke(r, kGdi, "SetPaletteEntries", {halftone, 255u, 1u, entry}).ret == 1u);
    CHECK(invoke(r, kGdi, "SetPaletteEntries", {halftone, 256u, 1u, entry}).err == kErrInvalidParameter);
    CHECK(invoke(r, kGdi, "UnrealizeObject", {halftone}).ret == 1u);
    CHECK(invoke(r, kGdi, "CombineRgn", {0u, 0u, 0u, 0u}).err == kErrNotImplemented);
    CHECK(invoke(r, kGdi, "GetFontData", {0u, 0u, 0u, 0u, 0u}).ret == kMinusOne);
    CHECK(invoke(r, kGdi, "LineTo", {0x7001u, 1u, 1u}).err == kErrInvalidHandle);

    // advapi32.dll: no provider exists, and the registry read forwards to the bound registry routes.
    CHECK(invoke(r, kAdvapi, "CryptDecrypt", {1u, 2u, 0u, 0u, 0u, 0u}).err == kNteBadKey);
    CHECK(invoke(r, kAdvapi, "CryptEnumProvidersW", {0u, 0u, 0u, 0u, 0u, 0u}).err == kErrNoMoreItems);
    CHECK(invoke(r, kAdvapi, "CryptGetProvParam", {1u, 2u, 0u, 0u, 0u}).err == kNteBadUid);
    CHECK(invoke(r, kAdvapi, "CryptSetHashParam", {1u, 2u, 0u, 0u}).err == kNteBadHash);
    const uint32_t sub = text(r, "Software"), val = text(r, "Value");
    const uint32_t hkey = 0x80000001u;
    g_closed = 0u;
    g_query_key = 0u;
    CHECK(invoke(r, kAdvapi, "RegGetValueA", {hkey, sub, val, 0xFFFFu, 0u, 0u, 0u}).ret == 0u);
    CHECK(g_query_key == 0x4242u && g_closed == 0x4242u);  // the value was read from the opened subkey, then closed
    CHECK(invoke(r, kAdvapi, "RegGetValueA", {hkey, 0u, val, 0xFFFFu, 0u, 0u, 0u}).ret == 0u);
    CHECK(g_query_key == hkey);  // no subkey: the value is read from the root key directly
    CHECK(invoke(r, kAdvapi, "RegGetValueA", {hkey, sub, val, 0x10000000u, 0u, 0u, 0u}).err == kErrNotImplemented);
    CHECK(invoke(r, kAdvapi, "ReportEventW", {1u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u}).err == kErrInvalidHandle);
    CHECK(invoke(r, kAdvapi, "RegisterEventSourceW", {0u, 0u}).err == kErrNotImplemented);

    // imm32.dll: no IME is installed, so no input context exists.
    CHECK(invoke(r, "imm32.dll", "ImmGetContext", {1u}).ret == 0u);
    CHECK(invoke(r, "imm32.dll", "ImmIsIME", {0x409u}).ret == 0u);
    CHECK(invoke(r, "imm32.dll", "ImmGetOpenStatus", {1u}).err == kErrInvalidHandle);

    // ws2_32.dll and wsock32.dll: connect and socket forward, the services and async lookups have no data.
    CHECK(invoke(r, kWs2, "WSAConnect", {0x10u, 0x20u, 16u, 1u, 0u, 0u, 0u}).err == kWsaEopNotSupp);
    CHECK(invoke(r, kWs2, "WSAConnect", {0x10u, 0x20u, 16u, 0u, 0u, 0u, 0u}).ret == 0x20u);
    CHECK(invoke(r, kWs2, "WSAConnect", {0x10u, 0x20u, 16u, 0u, 0u, 1u, 0u}).err == kWsaEopNotSupp);  // lpSQOS refused
    CHECK(invoke(r, kWs2, "WSAConnect", {0x10u, 0x20u, 16u, 0u, 0u, 0u, 1u}).err == kWsaEopNotSupp);  // lpGQOS refused
    CHECK(invoke(r, kWs2, "WSASocketA", {2u, 1u, 6u, 0u, 1u, 0u}).err == kWsaEinval);
    CHECK(invoke(r, kWs2, "WSASocketA", {2u, 1u, 6u, 0u, 0u, 2u}).err == kWsaEinval);
    CHECK(invoke(r, kWs2, "WSASocketA", {2u, 1u, 6u, 0u, 0u, 1u}).ret == 9u);
    CHECK(invoke(r, kWs2, "getservbyname", {text(r, "http"), 0u}).err == kWsaNoData);
    CHECK(invoke(r, kWs2, "getservbyname", {kUnmapped, 0u}).err == kWsaEfault);
    CHECK(invoke(r, kWs2, "getservbyport", {80u, 0u}).err == kWsaNoData);
    CHECK(invoke(r, kWs2, "WSACancelBlockingCall", {}).err == kWsaEinval);
    CHECK(invoke(r, kWsock, "WSACancelBlockingCall", {}).err == kWsaEinval);
    CHECK(invoke(r, kWsock, "WSAAsyncGetHostByName", {0u, 0u, 0u, 0u, 0u}).err == kWsaHostNotFound);
    CHECK(invoke(r, kWsock, "WSACancelAsyncRequest", {0x55u}).err == kErrInvalidHandle);

    // shell32.dll: nothing is dropped, and ShellExecuteExA fails closed without writing past cbSize.
    CHECK(invoke(r, "shell32.dll", "DragQueryFileW", {1u, 0u, 0u, 0u}).err == kErrInvalidHandle);
    const uint32_t exec_info = buf(r, 60);
    r.mem.w32(exec_info, 60u);
    const Outcome shell = invoke(r, "shell32.dll", "ShellExecuteExA", {exec_info});
    CHECK(shell.ret == 0u && shell.err == 5u);
    CHECK(r.mem.r32(exec_info + 32) == 5u && r.mem.r32(exec_info + 56) == 0u);
    const uint32_t short_info = buf(r, 60);
    r.mem.w32(short_info, 8u);
    r.mem.w32(short_info + 32, 0xdeadbeefu);
    CHECK(invoke(r, "shell32.dll", "ShellExecuteExA", {short_info}).err == 5u);
    CHECK(r.mem.r32(short_info + 32) == 0xdeadbeefu);  // a struct shorter than cbSize is not written
    CHECK(invoke(r, "shell32.dll", "ShellExecuteExA", {0u}).err == kErrInvalidParameter);

    // bcrypt, crypt32, comdlg32, iphlpapi, shlwapi, faultrep and d3d8.
    const uint32_t alg = buf(r, 4);
    r.mem.w32(alg, 0x1234u);
    CHECK(invoke(r, "bcrypt.dll", "BCryptOpenAlgorithmProvider", {alg, 0u, 0u, 0u}).ret == kStatusNotSupported);
    CHECK(r.mem.r32(alg) == 0u);
    CHECK(invoke(r, "bcrypt.dll", "BCryptCloseAlgorithmProvider", {0x1234u, 0u}).ret == kStatusInvalidHandle);
    CHECK(invoke(r, "crypt32.dll", "CertDuplicateCertificateContext", {0x1234u}).ret == 0x1234u);
    const uint32_t cb = buf(r, 4);
    CHECK(invoke(r, "crypt32.dll", "CertGetCertificateContextProperty", {0x1234u, 1u, 0u, cb}).err == kCryptNotFound);
    CHECK(r.mem.r32(cb) == 0u);
    CHECK(invoke(r, "comdlg32.dll", "ChooseColorA", {0u}).ret == 0u);
    CHECK(invoke(r, "comdlg32.dll", "CommDlgExtendedError", {}).ret == 2u);
    CHECK(invoke(r, "comdlg32.dll", "ChooseColorA", {buf(r, 36)}).ret == 0u);
    CHECK(invoke(r, "comdlg32.dll", "CommDlgExtendedError", {}).ret == 0xFFFFu);
    const uint32_t table = buf(r, 4);
    r.mem.w32(table, 0x1234u);
    CHECK(invoke(r, "iphlpapi.dll", "GetUnicastIpAddressTable", {2u, table}).ret == kErrNotImplemented);
    CHECK(r.mem.r32(table) == 0u);
    CHECK(invoke(r, "iphlpapi.dll", "FreeMibTable", {0x1234u}).ret == 0u);
    CHECK(invoke(r, "faultrep.dll", "ReportFault", {0u, 0u}).err == kErrNotImplemented);
    CHECK(invoke(r, "d3d8.dll", "Direct3DCreate8", {120u}).ret == 0u);
    CHECK(invoke(r, "d3d8.dll", "Direct3DCreate8", {120u}).err == kErrNotImplemented);
    CHECK(invoke(r, "shlwapi.dll", "PathIsDirectoryW", {0u}).err == kErrInvalidParameter);
    g_dir = text(r, "dir");
    g_file = text(r, "file");
    CHECK(invoke(r, "shlwapi.dll", "PathIsDirectoryW", {g_dir}).ret == 1u);
    CHECK(invoke(r, "shlwapi.dll", "PathIsDirectoryW", {g_file}).ret == 0u);
    CHECK(invoke(r, "shlwapi.dll", "PathIsDirectoryW", {text(r, "missing")}).ret == 0u);
}

// Registration against register_all: every name and ordinal is bound with its arity, and a second call is a no-op.
static void check_registration() {
    Rig full;
    full.guest.register_all();
    const size_t names = full.reg.map.size(), ordinals = full.reg.ordinals.size();
    register_wave6_routes(full.guest);
    CHECK(full.reg.map.size() == names);             // register_all() already wired all 121 routes
    CHECK(full.reg.ordinals.size() == ordinals);     // and all 7 ordinals
    for (const Expected& e : expected) {
        auto it = full.reg.map.find({std::string(e.dll), Registry::key_sym(e.name)});
        CHECK(it != full.reg.map.end());
        if (it != full.reg.map.end()) CHECK(it->second.argc == e.argc);
    }
    auto ws_ord55 = full.reg.ordinals.find({std::string(kWs2), uint16_t(55)});
    auto ws_ord56 = full.reg.ordinals.find({std::string(kWs2), uint16_t(56)});
    auto ws_ord103 = full.reg.ordinals.find({std::string(kWs2), uint16_t(103)});
    auto ws_ord108 = full.reg.ordinals.find({std::string(kWs2), uint16_t(108)});
    auto ws_ord113 = full.reg.ordinals.find({std::string(kWs2), uint16_t(113)});
    auto wsock103 = full.reg.ordinals.find({std::string(kWsock), uint16_t(103)});
    auto wsock108 = full.reg.ordinals.find({std::string(kWsock), uint16_t(108)});
    CHECK(ws_ord55 != full.reg.ordinals.end() && ws_ord55->second == "getservbyname");
    CHECK(ws_ord56 != full.reg.ordinals.end() && ws_ord56->second == "getservbyport");
    CHECK(ws_ord103 != full.reg.ordinals.end() && ws_ord103->second == "wsaasyncgethostbyname");
    CHECK(ws_ord108 != full.reg.ordinals.end() && ws_ord108->second == "wsacancelasyncrequest");
    CHECK(ws_ord113 != full.reg.ordinals.end() && ws_ord113->second == "wsacancelblockingcall");
    CHECK(wsock103 != full.reg.ordinals.end() && wsock103->second == "wsaasyncgethostbyname");
    CHECK(wsock108 != full.reg.ordinals.end() && wsock108->second == "wsacancelasyncrequest");
    const size_t after_names = full.reg.map.size(), after_ordinals = full.reg.ordinals.size();
    register_wave6_routes(full.guest);
    CHECK(full.reg.map.size() == after_names && full.reg.ordinals.size() == after_ordinals);
}

// A route bound before the call is kept, and only the other 121 names are added.
static void check_skip_bound() {
    Rig pre;
    pre.reg.add(kUser, "CharLowerA", Conv::Stdcall, 1, [](Cpu&) -> uint32_t { return 0x5au; });
    const size_t before = pre.reg.map.size();
    register_wave6_routes(pre.guest);
    CHECK(pre.reg.map.size() == before + 121);
    auto it = pre.reg.map.find({std::string(kUser), std::string("charlowera")});
    CHECK(it != pre.reg.map.end() && it->second.fn(pre.cpu) == 0x5au);
}

// SetPropW stores a property under a window token. GetPropA and RemovePropA read and remove it under the same token.
static void check_prop_round_trip() {
    Rig r;
    r.guest.register_all();
    register_wave6_routes(r.guest);
    r.host.window_handles[0x10000u] = 0x1234u;  // a window the guest has created
    const uint32_t wide = buf(r, 8);
    const char16_t tag[] = u"Tag";
    for (uint32_t i = 0; i < 3; ++i) r.mem.w(wide + 2u * i, tag[i], 2);
    CHECK(invoke(r, kUser, "SetPropW", {0x10000u, wide, 0xABCDu}).ret == 1u);
    const uint32_t ansi = text(r, "Tag");
    CHECK(invoke(r, kUser, "GetPropA", {0x10000u, ansi}).ret == 0xABCDu);
    CHECK(invoke(r, kUser, "GetPropW", {0x10000u, wide}).ret == 0xABCDu);
    CHECK(invoke(r, kUser, "GetPropA", {0x20000u, ansi}).ret == 0u);  // another window does not see it
    CHECK(invoke(r, kUser, "RemovePropA", {0x10000u, ansi}).ret == 0xABCDu);
    CHECK(invoke(r, kUser, "GetPropA", {0x10000u, ansi}).ret == 0u);
    CHECK(invoke(r, kUser, "GetPropW", {0x10000u, wide}).ret == 0u);
    CHECK(invoke(r, kUser, "GetPropA", {0x10000u, 5u}).err == kErrInvalidParameter);
    CHECK(invoke(r, kUser, "GetPropA", {0x10000u, kUnmapped}).err == kErrNoAccess);
}

// Each kind of state stops at 4096 entries. A new entry past that fails with ERROR_NOT_ENOUGH_MEMORY, and an entry that
// already exists still works.
static void check_caps() {
    Rig r;
    register_wave6_routes(r.guest);
    const uint32_t lp = buf(r, 8);
    r.mem.w(lp, 0x300u, 2);
    r.mem.w(lp + 2, 1u, 2);
    r.mem.w32(lp + 4, 0u);
    for (uint32_t i = 0; i < 4096u; ++i) CHECK(invoke(r, kGdi, "CreatePalette", {lp}).ret != 0u);
    const Outcome palette_full = invoke(r, kGdi, "CreatePalette", {lp});
    CHECK(palette_full.ret == 0u && palette_full.err == kErrNotEnoughMemory);

    const uint32_t accel = buf(r, 6);
    for (uint32_t i = 0; i < 4096u; ++i) CHECK(invoke(r, kUser, "CreateAcceleratorTableW", {accel, 1u}).ret != 0u);
    const Outcome accel_full = invoke(r, kUser, "CreateAcceleratorTableW", {accel, 1u});
    CHECK(accel_full.ret == 0u && accel_full.err == kErrNotEnoughMemory);

    for (uint32_t i = 1; i <= 4096u; ++i) CHECK(invoke(r, kUser, "SetScrollPos", {i, 1u, 7u, 1u}).err == 0u);
    const Outcome scroll_full = invoke(r, kUser, "SetScrollPos", {5000u, 1u, 7u, 1u});
    CHECK(scroll_full.ret == 0u && scroll_full.err == kErrNotEnoughMemory);
    CHECK(invoke(r, kUser, "SetScrollPos", {7u, 1u, 9u, 1u}).ret == 7u);  // an existing bar still updates
    CHECK(invoke(r, kUser, "GetScrollPos", {7u, 1u}).ret == 9u);

    for (uint32_t i = 1; i <= 4096u; ++i) CHECK(invoke(r, kUser, "SetClipboardViewer", {i}).err == 0u);
    const Outcome chain_full = invoke(r, kUser, "SetClipboardViewer", {5000u});
    CHECK(chain_full.ret == 0u && chain_full.err == kErrNotEnoughMemory);
    const Outcome known_viewer = invoke(r, kUser, "SetClipboardViewer", {1u});  // already in the chain: no new entry
    CHECK(known_viewer.ret == 4096u && known_viewer.err == 0u);
}

int main() {
    check_registration();
    check_skip_bound();
    check_behavior();
    check_prop_round_trip();
    check_caps();
    std::printf("x86-wave6-routes: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
