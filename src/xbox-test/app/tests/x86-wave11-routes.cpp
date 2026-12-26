// SPDX-License-Identifier: GPL-3.0-or-later
// Offline contract test for the Sweep #11 routes (x86_wave11_routes.h). The 64 names must be bound by register_wave11_routes() with
// their slot counts and calling conventions, and a name bound earlier is kept. A second call changes nothing. Guest::register_all()
// binds none of the 64 names, which the first block checks. Each route runs with a sentinel just past its arguments and is checked
// against its result, its last error, the output it writes or the bound route it forwards to. Forward targets are recording stubs,
// so no window, clipboard or icon is touched.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <map>
#include <string>
#include <vector>
#include "../host/x86/x86_wave11_routes.h"
using namespace x86;

static int checks, failures;
#define CHECK(value) do { ++checks; if (!(value)) { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #value); } } while (0)

struct Expected { const char* dll; const char* name; unsigned argc; Conv conv; };
// Independent copy of the export names, slot counts and conventions, from the Wine headers under /usr/include/wine/windows, and the
// MSDN prototypes where no Wine header exists (CorBindToRuntimeEx and the msvcrt names).
static const Expected expected[] = {
    {"crypt32.dll", "CertGetNameStringW", 6, Conv::Stdcall}, {"crypt32.dll", "CryptMsgClose", 1, Conv::Stdcall},
    {"dinput.dll", "DirectInputCreateEx", 5, Conv::Stdcall},
    {"gdi32.dll", "GetPixelFormat", 1, Conv::Stdcall},
    {"imm32.dll", "ImmIsUIMessageA", 4, Conv::Stdcall}, {"imm32.dll", "ImmSetCompositionStringW", 6, Conv::Stdcall},
    {"kernel32.dll", "DosDateTimeToFileTime", 3, Conv::Stdcall}, {"kernel32.dll", "FillConsoleOutputAttribute", 5, Conv::Stdcall},
    {"kernel32.dll", "FillConsoleOutputCharacterA", 5, Conv::Stdcall}, {"kernel32.dll", "SetLocalTime", 1, Conv::Stdcall},
    {"mscoree.dll", "CorBindToRuntimeEx", 6, Conv::Stdcall},
    {"msvcrt.dll", "_CItan", 0, Conv::Cdecl}, {"msvcrt.dll", "_getdrives", 0, Conv::Cdecl},
    {"msvcrt.dll", "_snwprintf", 3, Conv::Cdecl}, {"msvcrt.dll", "log10", 2, Conv::Cdecl},
    {"msvcrt.dll", "wcstoul", 3, Conv::Cdecl}, {"msvcrt.dll", "wctomb", 2, Conv::Cdecl},
    {"rpcrt4.dll", "RpcStringFreeA", 1, Conv::Stdcall}, {"rpcrt4.dll", "UuidCreate", 1, Conv::Stdcall},
    {"rpcrt4.dll", "UuidToStringA", 2, Conv::Stdcall},
    {"shell32.dll", "ExtractIconA", 3, Conv::Stdcall},
    {"shlwapi.dll", "PathAddBackslashA", 1, Conv::Stdcall}, {"shlwapi.dll", "PathIsUNCA", 1, Conv::Stdcall},
    {"shlwapi.dll", "PathStripToRootA", 1, Conv::Stdcall}, {"shlwapi.dll", "UrlUnescapeA", 4, Conv::Stdcall},
    {"user32.dll", "CopyAcceleratorTableA", 3, Conv::Stdcall}, {"user32.dll", "CountClipboardFormats", 0, Conv::Stdcall},
    {"user32.dll", "CreateIconFromResource", 4, Conv::Stdcall}, {"user32.dll", "CreateMenu", 0, Conv::Stdcall},
    {"user32.dll", "DefFrameProcA", 5, Conv::Stdcall}, {"user32.dll", "DialogBoxIndirectParamW", 5, Conv::Stdcall},
    {"user32.dll", "GetClipboardSequenceNumber", 0, Conv::Stdcall}, {"user32.dll", "GetDCEx", 3, Conv::Stdcall},
    {"user32.dll", "GetDialogBaseUnits", 0, Conv::Stdcall}, {"user32.dll", "GetNextDlgGroupItem", 3, Conv::Stdcall},
    {"user32.dll", "GetScrollInfo", 3, Conv::Stdcall}, {"user32.dll", "GrayStringA", 9, Conv::Stdcall},
    {"user32.dll", "InSendMessage", 0, Conv::Stdcall}, {"user32.dll", "InsertMenuA", 5, Conv::Stdcall},
    {"user32.dll", "LoadBitmapA", 2, Conv::Stdcall}, {"user32.dll", "MapDialogRect", 2, Conv::Stdcall},
    {"user32.dll", "ReuseDDElParam", 5, Conv::Stdcall}, {"user32.dll", "ScrollWindow", 5, Conv::Stdcall},
    {"user32.dll", "ScrollWindowEx", 8, Conv::Stdcall}, {"user32.dll", "SendNotifyMessageA", 4, Conv::Stdcall},
    {"user32.dll", "SetDlgItemInt", 4, Conv::Stdcall}, {"user32.dll", "SetScrollInfo", 4, Conv::Stdcall},
    {"user32.dll", "SetWindowContextHelpId", 2, Conv::Stdcall}, {"user32.dll", "ShowOwnedPopups", 2, Conv::Stdcall},
    {"user32.dll", "ShowWindowAsync", 2, Conv::Stdcall}, {"user32.dll", "TabbedTextOutA", 8, Conv::Stdcall},
    {"user32.dll", "TrackPopupMenuEx", 6, Conv::Stdcall}, {"user32.dll", "UnpackDDElParam", 4, Conv::Stdcall},
    {"wininet.dll", "HttpAddRequestHeadersA", 4, Conv::Stdcall}, {"wininet.dll", "InternetGetLastResponseInfoA", 3, Conv::Stdcall},
    {"winmm.dll", "auxGetDevCapsA", 3, Conv::Stdcall}, {"winmm.dll", "auxGetNumDevs", 0, Conv::Stdcall},
    {"winmm.dll", "auxGetVolume", 2, Conv::Stdcall}, {"winmm.dll", "auxSetVolume", 2, Conv::Stdcall},
    {"winmm.dll", "midiOutReset", 1, Conv::Stdcall}, {"winmm.dll", "mmioAdvance", 3, Conv::Stdcall},
    {"winmm.dll", "mmioCreateChunk", 3, Conv::Stdcall}, {"winmm.dll", "mmioSetInfo", 3, Conv::Stdcall},
    {"winmm.dll", "mmioWrite", 3, Conv::Stdcall},
};
static_assert(sizeof expected / sizeof expected[0] == 64, "64 route names: the Sweep #11 export set");

// Guest addresses. The stack sits at kStack. 0x1000 to 0x31000 is mapped read, write and execute.
constexpr uint32_t kStack = 0x2f000;
constexpr uint32_t kSentinel = 0xdeadbeefu;
constexpr uint32_t kUnmapped = 0x40000000u;
constexpr uint32_t kHdcKnown = 0x1234u, kHdcMissing = 0x9999u, kWindow = 0x5100u;
constexpr uint32_t kErrInvalidHandle = 6u, kErrInvalidParameter = 87u, kErrInsufficientBuffer = 122u;
constexpr uint32_t kErrCallNotImplemented = 120u, kErrInvalidWindow = 1400u, kErrInvalidMenu = 1401u, kErrNoAccess = 998u;
constexpr uint32_t kHrInvalidArg = 0x80070057u, kHrNotImplemented = 0x80004001u, kHrPointer = 0x80004003u;
constexpr uint32_t kMmsysInvalParam = 11u, kMmsysBadDeviceId = 2u, kMmsysInvalHandle = 5u;
constexpr uint32_t kMinusOne = 0xFFFFFFFFu;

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

// Calls dll!name with the dwords `args`, which must be the route's slot count. The dword just past the arguments must survive.
static Outcome invoke(Rig& r, const char* dll, const char* name, const std::vector<uint32_t>& args) {
    auto it = r.reg.map.find({std::string(dll), Registry::key_sym(name)});
    CHECK(it != r.reg.map.end());
    if (it == r.reg.map.end()) return Outcome{0u, 0u};
    CHECK(args.size() == it->second.argc);
    const uint32_t esp = r.cpu.reg[ESP];
    for (uint32_t i = 0; i < args.size(); ++i) r.mem.w32(esp + 4u + 4u * i, args[i]);
    r.mem.w32(esp + 4u + 4u * static_cast<uint32_t>(args.size()), kSentinel);
    r.mem.w32(r.cpu.fs_base + 0x34u, 0u);
    const uint32_t ret = it->second.fn(r.cpu);
    CHECK(r.mem.r32(esp + 4u + 4u * static_cast<uint32_t>(args.size())) == kSentinel);
    return Outcome{ret, r.mem.r32(r.cpu.fs_base + 0x34u)};
}

// The same for a variadic cdecl route, which takes more dwords than its slot count.
static Outcome invoke_va(Rig& r, const char* dll, const char* name, const std::vector<uint32_t>& args) {
    auto it = r.reg.map.find({std::string(dll), Registry::key_sym(name)});
    CHECK(it != r.reg.map.end());
    if (it == r.reg.map.end()) return Outcome{0u, 0u};
    const uint32_t esp = r.cpu.reg[ESP];
    for (uint32_t i = 0; i < args.size(); ++i) r.mem.w32(esp + 4u + 4u * i, args[i]);
    r.mem.w32(esp + 4u + 4u * static_cast<uint32_t>(args.size()), kSentinel);
    const uint32_t ret = it->second.fn(r.cpu);
    CHECK(r.mem.r32(esp + 4u + 4u * static_cast<uint32_t>(args.size())) == kSentinel);
    return Outcome{ret, r.mem.r32(r.cpu.fs_base + 0x34u)};
}

static uint32_t buf(Rig& r, uint32_t bytes) {
    const uint32_t p = r.guest.heap.alloc(bytes);
    const std::vector<uint8_t> zero(bytes, 0u);
    r.mem.write_bytes(p, zero.data(), bytes);
    return p;
}

static void fill(Rig& r, uint32_t addr, uint32_t bytes, uint8_t value) {
    for (uint32_t i = 0; i < bytes; ++i) r.mem.w8(addr + i, value);
}

static bool all_bytes(Rig& r, uint32_t addr, uint32_t bytes, uint8_t value) {
    for (uint32_t i = 0; i < bytes; ++i) {
        if (r.mem.r8(addr + i) != value) return false;
    }
    return true;
}

static void put_ansi(Rig& r, uint32_t addr, const char* s) {
    r.mem.write_bytes(addr, s, static_cast<uint32_t>(std::strlen(s) + 1u));
}

static void put_wide(Rig& r, uint32_t addr, const char16_t* s) {
    uint32_t units = 0;
    while (s[units] != u'\0') ++units;
    for (uint32_t i = 0; i <= units; ++i) r.mem.w(addr + 2u * i, static_cast<uint32_t>(s[i]), 2u);
}

static std::string get_ansi(Rig& r, uint32_t addr) {
    std::string s;
    for (uint32_t i = 0; i < 300u; ++i) {
        const uint8_t b = r.mem.r8(addr + i);
        if (b == 0u) break;
        s.push_back(static_cast<char>(b));
    }
    return s;
}

static std::u16string get_wide(Rig& r, uint32_t addr, uint32_t units) {
    std::u16string s;
    for (uint32_t i = 0; i < units; ++i) {
        const char16_t u = static_cast<char16_t>(r.mem.r(addr + 2u * i, 2u));
        if (u == u'\0') break;
        s.push_back(u);
    }
    return s;
}

// A SYSTEMTIME: eight WORDs (year, month, day of week, day, hour, minute, second, milliseconds).
static void put_systemtime(Rig& r, uint32_t addr, uint32_t year, uint32_t month, uint32_t day, uint32_t hour, uint32_t minute,
                           uint32_t second, uint32_t ms) {
    const uint32_t words[8] = {year, month, 0u, day, hour, minute, second, ms};
    for (uint32_t i = 0; i < 8u; ++i) r.mem.w(addr + 2u * i, words[i], 2u);
}

// Recording stubs for the forward targets. Each keeps the dwords of its last call and how many calls were made.
struct Stub { unsigned calls = 0; std::vector<uint32_t> args; };
static std::map<std::string, Stub> stubs;

static void stub(Rig& r, const char* dll, const char* name, unsigned argc, uint32_t ret, Conv conv = Conv::Stdcall) {
    const std::string key = std::string(dll) + "!" + name;
    stubs[key] = Stub{};
    r.reg.add(dll, name, conv, argc, [key, argc, ret](Cpu& c) -> uint32_t {
        Stub& s = stubs[key];
        ++s.calls;
        s.args.clear();
        for (unsigned i = 0; i < argc; ++i) s.args.push_back(c.arg(i));
        return ret;
    });
}

// The 64-name table and the fixed values the tests use, in the order the routes are listed.
static void check_table(Registry& reg, const char* label) {
    for (const Expected& e : expected) {
        auto it = reg.map.find({std::string(e.dll), Registry::key_sym(e.name)});
        if (it == reg.map.end()) {
            ++failures;
            std::printf("FAIL %s: %s!%s is not bound\n", label, e.dll, e.name);
            continue;
        }
        ++checks;
        if (it->second.argc != e.argc || it->second.conv != e.conv) {
            ++failures;
            std::printf("FAIL %s: %s!%s argc %u conv %d\n", label, e.dll, e.name, it->second.argc, static_cast<int>(it->second.conv));
        }
    }
}

int main() {
    // ---- against Guest::register_all(): none of the 64 names is pre-bound, and the registration adds exactly 64 ----
    {
        Memory mem;
        mem.map(0x1000, 0x30000, PROT_R | PROT_W | PROT_X);
        mem.map(TEB_ADDR, 0x1000, PROT_R | PROT_W);
        ThunkTable table;
        Host host;
        Registry reg;
        Guest guest(mem, host, reg);
        guest.cur_teb = 0x1000;
        guest.register_all();
        const size_t before = reg.map.size();
        size_t collisions = 0;
        for (const Expected& e : expected) {
            if (reg.map.count({std::string(e.dll), Registry::key_sym(e.name)})) ++collisions;
        }
        CHECK(collisions == 0u);
        register_wave11_routes(guest);
        CHECK(reg.map.size() == before + 64u);
        check_table(reg, "register_all");
        register_wave11_routes(guest);
        CHECK(reg.map.size() == before + 64u);
    }

    // ---- a blank registry gets all 64 names with their argc and conventions, and a second call adds nothing ----
    {
        Rig r;
        register_wave11_routes(r.guest);
        CHECK(r.reg.map.size() == 64u);
        check_table(r.reg, "blank");
        register_wave11_routes(r.guest);
        CHECK(r.reg.map.size() == 64u);
    }

    // ---- a name bound earlier is kept as it is ----
    {
        Rig r;
        stub(r, "user32.dll", "CountClipboardFormats", 0, 0x33u);
        register_wave11_routes(r.guest);
        CHECK(r.reg.map.size() == 64u);
        CHECK(invoke(r, "user32.dll", "CountClipboardFormats", {}).ret == 0x33u);
    }

    // ---- every route: results, last errors and the outputs it writes ----
    {
        Rig r;
        register_wave11_routes(r.guest);
        r.guest.gdi_dcs[kHdcKnown];
        r.guest.host.window_handles[kWindow] = 1u;
        const uint32_t name = buf(r, 32), out = buf(r, 16), rect = buf(r, 16), info = buf(r, 64);
        put_ansi(r, name, "Obj");

        // ---- crypt32 ----
        Outcome o = invoke(r, "crypt32.dll", "CertGetNameStringW", {0u, 1u, 0u, 0u, out, 8u});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);
        o = invoke(r, "crypt32.dll", "CertGetNameStringW", {0x1234u, 1u, 0u, 0u, out, 8u});
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented);
        CHECK(invoke(r, "crypt32.dll", "CryptMsgClose", {0u}).ret == 1u);
        o = invoke(r, "crypt32.dll", "CryptMsgClose", {0x1234u});
        CHECK(o.ret == 0u && o.err == kErrInvalidHandle);

        // ---- dinput: DirectInputCreateEx validates the IID and the output, then clears the output and is not implemented ----
        o = invoke(r, "dinput.dll", "DirectInputCreateEx", {1u, 0x0800u, kUnmapped, out, 0u});
        CHECK(o.ret == kHrInvalidArg);
        o = invoke(r, "dinput.dll", "DirectInputCreateEx", {1u, 0x0800u, out, kUnmapped, 0u});
        CHECK(o.ret == kHrInvalidArg);
        r.mem.w32(out, 0xAAAAu);
        o = invoke(r, "dinput.dll", "DirectInputCreateEx", {1u, 0x0800u, out, out, 0u});
        CHECK(o.ret == kHrNotImplemented && r.mem.r32(out) == 0u);

        // ---- gdi32: GetPixelFormat is 0 for a known DC and invalid for an unknown one ----
        o = invoke(r, "gdi32.dll", "GetPixelFormat", {kHdcKnown});
        CHECK(o.ret == 0u && o.err == 0u);
        o = invoke(r, "gdi32.dll", "GetPixelFormat", {kHdcMissing});
        CHECK(o.ret == 0u && o.err == kErrInvalidHandle);

        // ---- imm32 ----
        CHECK(invoke(r, "imm32.dll", "ImmIsUIMessageA", {kWindow, 0x281u, 0u, 0u}).ret == 0u);
        o = invoke(r, "imm32.dll", "ImmSetCompositionStringW", {0x1234u, 0u, 0u, 0u, 0u, 0u});
        CHECK(o.ret == 0u && o.err == kErrInvalidHandle);

        // ---- kernel32: DosDateTimeToFileTime is the UTC inverse of the wave 6 split ----
        const uint32_t ft = buf(r, 8);
        CHECK(invoke(r, "kernel32.dll", "DosDateTimeToFileTime", {0x21u, 0u, kUnmapped}).ret == 0u);
        o = invoke(r, "kernel32.dll", "DosDateTimeToFileTime", {0x21u, 0u, ft});
        CHECK(o.ret == 1u && r.mem.r64(ft) == 119600064000000000ull);  // 1980-01-01 00:00:00 UTC
        o = invoke(r, "kernel32.dll", "DosDateTimeToFileTime", {10333u, 25692u, ft});
        CHECK(o.ret == 1u && r.mem.r64(ft) == 125963012960000000ull);  // 2000-02-29 12:34:56 UTC
        o = invoke(r, "kernel32.dll", "DosDateTimeToFileTime", {0xFFFF0021u, 0xFFFF0000u, ft});
        CHECK(o.ret == 1u && r.mem.r64(ft) == 119600064000000000ull);  // WORD arguments keep their low 16 bits
        o = invoke(r, "kernel32.dll", "DosDateTimeToFileTime", {0x21u, 29u, ft});
        CHECK(o.ret == 1u && r.mem.r64(ft) == 119600064580000000ull);  // seconds field 29 is 58 seconds
        o = invoke(r, "kernel32.dll", "DosDateTimeToFileTime", {93u, 0u, ft});
        CHECK(o.ret == 1u);  // 1980-02-29 exists
        const uint32_t bad_dates[] = {0x0001u, 417u, 32u, 94u, 605u};  // month 0, month 13, day 0, 1980-02-30, 1981-02-29
        for (uint32_t d : bad_dates) {
            fill(r, ft, 8u, 0xAAu);
            o = invoke(r, "kernel32.dll", "DosDateTimeToFileTime", {d, 0u, ft});
            CHECK(o.ret == 0u && o.err == kErrInvalidParameter && all_bytes(r, ft, 8u, 0xAAu));
        }
        o = invoke(r, "kernel32.dll", "DosDateTimeToFileTime", {0x21u, 49152u, ft});  // hour 24
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);
        o = invoke(r, "kernel32.dll", "DosDateTimeToFileTime", {0x21u, 1920u, ft});  // minute 60
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);
        // seconds field 30 and 31 are past the 2-second range 0 to 29, so both are refused and the output is untouched.
        for (uint32_t t : {0x1eu, 0x1fu}) {
            fill(r, ft, 8u, 0xAAu);
            o = invoke(r, "kernel32.dll", "DosDateTimeToFileTime", {0x21u, t, ft});
            CHECK(o.ret == 0u && o.err == kErrInvalidParameter && all_bytes(r, ft, 8u, 0xAAu));
        }

        o = invoke(r, "kernel32.dll", "FillConsoleOutputAttribute", {0x1234u, 7u, 4u, 0u, out});
        CHECK(o.ret == 0u && o.err == kErrInvalidHandle);
        o = invoke(r, "kernel32.dll", "FillConsoleOutputCharacterA", {0x1234u, 0x41u, 4u, 0u, out});
        CHECK(o.ret == 0u && o.err == kErrInvalidHandle);
        o = invoke(r, "kernel32.dll", "SetLocalTime", {kUnmapped});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);
        put_systemtime(r, info, 2026u, 12u, 26u, 10u, 0u, 0u, 0u);
        o = invoke(r, "kernel32.dll", "SetLocalTime", {info});
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented);
        put_systemtime(r, info, 2026u, 13u, 26u, 10u, 0u, 0u, 0u);
        o = invoke(r, "kernel32.dll", "SetLocalTime", {info});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);
        put_systemtime(r, info, 2026u, 11u, 31u, 10u, 0u, 0u, 0u);
        o = invoke(r, "kernel32.dll", "SetLocalTime", {info});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);
        put_systemtime(r, info, 1600u, 1u, 1u, 0u, 0u, 0u, 0u);
        o = invoke(r, "kernel32.dll", "SetLocalTime", {info});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);
        put_systemtime(r, info, 2026u, 1u, 1u, 0u, 0u, 0u, 1000u);
        o = invoke(r, "kernel32.dll", "SetLocalTime", {info});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);

        // ---- mscoree ----
        o = invoke(r, "mscoree.dll", "CorBindToRuntimeEx", {0u, 0u, 0u, 0u, 0u, kUnmapped});
        CHECK(o.ret == kHrInvalidArg);
        r.mem.w32(out, 0xAAAAu);
        o = invoke(r, "mscoree.dll", "CorBindToRuntimeEx", {0u, 0u, 0u, 0u, 0u, out});
        CHECK(o.ret == kHrNotImplemented && r.mem.r32(out) == 0u);

        // ---- msvcrt: _CItan is in place on ST(0) and EAX is preserved ----
        r.cpu.reg[EAX] = 0x1234u;
        r.cpu.fpu.push(static_cast<Wide>(0.5));
        o = invoke(r, "msvcrt.dll", "_CItan", {});
        CHECK(o.ret == 0x1234u && std::fabs(static_cast<double>(r.cpu.fpu.get(0)) - std::tan(0.5)) < 1e-12);
        Rig empty;
        register_wave11_routes(empty.guest);
        empty.cpu.reg[EAX] = 0x1234u;
        o = invoke(empty, "msvcrt.dll", "_CItan", {});
        CHECK(o.ret == 0x1234u && std::isnan(static_cast<double>(empty.cpu.fpu.get(0))));  // an empty stack yields NaN

        // ---- msvcrt: _getdrives reports C: when GetLogicalDrives is not bound ----
        CHECK(invoke(r, "msvcrt.dll", "_getdrives", {}).ret == 0x4u);

        // ---- msvcrt: _snwprintf formats %d, %s, %c and %x into the buffer and returns the length, or -1 when it is truncated ----
        const uint32_t dst = buf(r, 128), fmtp = buf(r, 128), sarg = buf(r, 16);
        put_wide(r, fmtp, u"n=%d s=%s c=%c x=%x");
        put_wide(r, sarg, u"ab");
        o = invoke_va(r, "msvcrt.dll", "_snwprintf", {dst, 64u, fmtp, 42u, sarg, 'Z', 0xBEEFu});
        CHECK(o.ret == 20u && get_wide(r, dst, 64u) == u"n=42 s=ab c=Z x=beef");
        o = invoke_va(r, "msvcrt.dll", "_snwprintf", {dst, 5u, fmtp, 42u, sarg, 'Z', 0xBEEFu});
        CHECK(o.ret == kMinusOne && get_wide(r, dst, 5u) == u"n=42 ");
        o = invoke_va(r, "msvcrt.dll", "_snwprintf", {0u, 0u, fmtp, 42u, sarg, 'Z', 0xBEEFu});
        CHECK(o.ret == 20u);
        o = invoke_va(r, "msvcrt.dll", "_snwprintf", {0u, 4u, fmtp, 42u, sarg, 'Z', 0xBEEFu});
        CHECK(o.ret == kMinusOne);
        o = invoke_va(r, "msvcrt.dll", "_snwprintf", {dst, 64u, kUnmapped});
        CHECK(o.ret == kMinusOne);
        put_wide(r, fmtp, u"[%s]");
        o = invoke_va(r, "msvcrt.dll", "_snwprintf", {dst, 64u, fmtp, 0u});
        CHECK(o.ret == 8u && get_wide(r, dst, 64u) == u"[(null)]");
        // A * width or precision is refused, not printed as a literal.
        put_wide(r, fmtp, u"%*d");
        CHECK(invoke_va(r, "msvcrt.dll", "_snwprintf", {dst, 64u, fmtp, 5u, 42u}).ret == kMinusOne);
        put_wide(r, fmtp, u"%.*d");
        CHECK(invoke_va(r, "msvcrt.dll", "_snwprintf", {dst, 64u, fmtp, 3u, 42u}).ret == kMinusOne);

        // ---- msvcrt: log10 reads a double and returns it in ST(0) ----
        uint64_t bits = 0;
        const double thousand = 1000.0;
        std::memcpy(&bits, &thousand, sizeof bits);
        r.cpu.reg[EAX] = 0x55u;
        o = invoke(r, "msvcrt.dll", "log10", {static_cast<uint32_t>(bits), static_cast<uint32_t>(bits >> 32)});
        CHECK(o.ret == 0x55u && std::fabs(static_cast<double>(r.cpu.fpu.get(0)) - 3.0) < 1e-12);
        const double zero = 0.0;
        std::memcpy(&bits, &zero, sizeof bits);
        o = invoke(r, "msvcrt.dll", "log10", {static_cast<uint32_t>(bits), static_cast<uint32_t>(bits >> 32)});
        CHECK(std::isinf(static_cast<double>(r.cpu.fpu.get(0))) && static_cast<double>(r.cpu.fpu.get(0)) < 0.0);

        // ---- msvcrt: wcstoul parses with the C rules and sets the end pointer ----
        const uint32_t text = buf(r, 64), endp = buf(r, 4);
        put_wide(r, text, u"  -0x1F rest");
        o = invoke(r, "msvcrt.dll", "wcstoul", {text, endp, 0u});
        CHECK(o.ret == 0xFFFFFFE1u && r.mem.r32(endp) == text + 14u);
        put_wide(r, text, u"777");
        CHECK(invoke(r, "msvcrt.dll", "wcstoul", {text, endp, 8u}).ret == 511u && r.mem.r32(endp) == text + 6u);
        put_wide(r, text, u"zz");
        CHECK(invoke(r, "msvcrt.dll", "wcstoul", {text, endp, 36u}).ret == 1295u && r.mem.r32(endp) == text + 4u);
        put_wide(r, text, u"4294967296");
        CHECK(invoke(r, "msvcrt.dll", "wcstoul", {text, endp, 10u}).ret == 0xFFFFFFFFu && r.mem.r32(endp) == text + 20u);
        put_wide(r, text, u"xyz");
        CHECK(invoke(r, "msvcrt.dll", "wcstoul", {text, endp, 10u}).ret == 0u && r.mem.r32(endp) == text);
        put_wide(r, text, u"12");
        CHECK(invoke(r, "msvcrt.dll", "wcstoul", {text, endp, 1u}).ret == 0u && r.mem.r32(endp) == text);
        put_wide(r, text, u"0x");
        CHECK(invoke(r, "msvcrt.dll", "wcstoul", {text, endp, 0u}).ret == 0u && r.mem.r32(endp) == text + 2u);
        CHECK(invoke(r, "msvcrt.dll", "wcstoul", {kUnmapped, endp, 10u}).ret == 0u);
        CHECK(invoke(r, "msvcrt.dll", "wcstoul", {text, 0u, 10u}).ret == 0u);

        // ---- msvcrt: wctomb writes one byte in the C locale ----
        const uint32_t byte = buf(r, 4);
        CHECK(invoke(r, "msvcrt.dll", "wctomb", {byte, 0x41u}).ret == 1u && r.mem.r8(byte) == 0x41u);
        CHECK(invoke(r, "msvcrt.dll", "wctomb", {byte, 0x100u}).ret == kMinusOne);
        CHECK(invoke(r, "msvcrt.dll", "wctomb", {0u, 0x41u}).ret == 0u);
        CHECK(invoke(r, "msvcrt.dll", "wctomb", {kUnmapped, 0x41u}).ret == kMinusOne);

        // ---- rpcrt4 ----
        CHECK(invoke(r, "rpcrt4.dll", "RpcStringFreeA", {kUnmapped}).ret == kErrInvalidParameter);
        const uint32_t sp = buf(r, 4);
        CHECK(invoke(r, "rpcrt4.dll", "RpcStringFreeA", {sp}).ret == 0u);
        r.mem.w32(sp, 0x12340u);
        CHECK(invoke(r, "rpcrt4.dll", "RpcStringFreeA", {sp}).ret == kErrInvalidParameter && r.mem.r32(sp) == 0x12340u);
        CHECK(invoke(r, "rpcrt4.dll", "UuidCreate", {kUnmapped}).ret == kErrInvalidParameter);
        const uint32_t id1 = buf(r, 16), id2 = buf(r, 16);
        CHECK(invoke(r, "rpcrt4.dll", "UuidCreate", {id1}).ret == 0u);
        CHECK(invoke(r, "rpcrt4.dll", "UuidCreate", {id2}).ret == 0u);
        CHECK((static_cast<uint32_t>(r.mem.r8(id1 + 7)) >> 4) == 4u && (static_cast<uint32_t>(r.mem.r8(id1 + 8)) & 0xC0u) == 0x80u);  // version 4, RFC 4122 variant
        CHECK(r.mem.read_bytes(id1, 16u) != r.mem.read_bytes(id2, 16u));
        const uint32_t uuid = buf(r, 16);
        const uint8_t fixed[16] = {0x78, 0x56, 0x34, 0x12, 0xCD, 0x0B, 0x34, 0x42, 0x9A, 0xBC, 0xDE, 0xF0, 0x01, 0x23, 0x45, 0x67};
        r.mem.write_bytes(uuid, fixed, 16u);
        CHECK(invoke(r, "rpcrt4.dll", "UuidToStringA", {kUnmapped, sp}).ret == kErrInvalidParameter);
        CHECK(invoke(r, "rpcrt4.dll", "UuidToStringA", {uuid, kUnmapped}).ret == kErrInvalidParameter);
        o = invoke(r, "rpcrt4.dll", "UuidToStringA", {uuid, sp});
        const uint32_t block = r.mem.r32(sp);
        CHECK(o.ret == 0u && get_ansi(r, block) == "12345678-0bcd-4234-9abc-def001234567");
        CHECK(r.guest.heap.size_of(block) >= 37u);
        CHECK(invoke(r, "rpcrt4.dll", "RpcStringFreeA", {sp}).ret == 0u && r.mem.r32(sp) == 0u);
        CHECK(r.guest.heap.size_of(block) == 0u);

        // ---- shell32: ExtractIconA rejects an unreadable path and is not implemented for a path ----
        o = invoke(r, "shell32.dll", "ExtractIconA", {0u, kUnmapped, 0u});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);
        o = invoke(r, "shell32.dll", "ExtractIconA", {0u, name, 0u});
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented);

        // ---- shlwapi: PathAddBackslashA ----
        const uint32_t path = buf(r, 300);
        put_ansi(r, path, "C:\\dir");
        CHECK(invoke(r, "shlwapi.dll", "PathAddBackslashA", {path}).ret == path + 7u && get_ansi(r, path) == "C:\\dir\\");
        put_ansi(r, path, "C:\\");
        CHECK(invoke(r, "shlwapi.dll", "PathAddBackslashA", {path}).ret == path + 3u && get_ansi(r, path) == "C:\\");
        put_ansi(r, path, "");
        CHECK(invoke(r, "shlwapi.dll", "PathAddBackslashA", {path}).ret == path && get_ansi(r, path).empty());
        CHECK(invoke(r, "shlwapi.dll", "PathAddBackslashA", {0u}).ret == 0u);
        std::string full(258, 'a');
        put_ansi(r, path, full.c_str());
        CHECK(invoke(r, "shlwapi.dll", "PathAddBackslashA", {path}).ret == path + 259u && get_ansi(r, path) == full + "\\");
        put_ansi(r, path, std::string(259, 'b').c_str());
        CHECK(invoke(r, "shlwapi.dll", "PathAddBackslashA", {path}).ret == 0u);

        // ---- shlwapi: PathIsUNCA ----
        put_ansi(r, path, "\\\\server\\share");
        CHECK(invoke(r, "shlwapi.dll", "PathIsUNCA", {path}).ret == 1u);
        put_ansi(r, path, "\\\\?\\C:");
        CHECK(invoke(r, "shlwapi.dll", "PathIsUNCA", {path}).ret == 0u);
        put_ansi(r, path, "\\\\.\\pipe");
        CHECK(invoke(r, "shlwapi.dll", "PathIsUNCA", {path}).ret == 0u);
        put_ansi(r, path, "C:\\x");
        CHECK(invoke(r, "shlwapi.dll", "PathIsUNCA", {path}).ret == 0u);
        put_ansi(r, path, "\\\\");
        CHECK(invoke(r, "shlwapi.dll", "PathIsUNCA", {path}).ret == 0u);
        CHECK(invoke(r, "shlwapi.dll", "PathIsUNCA", {0u}).ret == 0u);

        // ---- shlwapi: PathStripToRootA ----
        put_ansi(r, path, "C:\\a\\b");
        CHECK(invoke(r, "shlwapi.dll", "PathStripToRootA", {path}).ret == 1u && get_ansi(r, path) == "C:\\");
        const uint32_t drive = buf(r, 8);
        put_ansi(r, drive, "D:");
        CHECK(invoke(r, "shlwapi.dll", "PathStripToRootA", {drive}).ret == 1u && get_ansi(r, drive) == "D:");
        put_ansi(r, path, "\\\\server\\share\\dir\\f");
        CHECK(invoke(r, "shlwapi.dll", "PathStripToRootA", {path}).ret == 1u && get_ansi(r, path) == "\\\\server\\share");
        put_ansi(r, path, "\\\\server\\share");
        CHECK(invoke(r, "shlwapi.dll", "PathStripToRootA", {path}).ret == 1u && get_ansi(r, path) == "\\\\server\\share");
        put_ansi(r, path, "\\\\server");
        CHECK(invoke(r, "shlwapi.dll", "PathStripToRootA", {path}).ret == 1u && get_ansi(r, path) == "\\\\server");
        put_ansi(r, path, "\\dir");
        CHECK(invoke(r, "shlwapi.dll", "PathStripToRootA", {path}).ret == 1u && get_ansi(r, path) == "\\");
        put_ansi(r, path, "rel\\x");
        CHECK(invoke(r, "shlwapi.dll", "PathStripToRootA", {path}).ret == 0u && get_ansi(r, path) == "rel\\x");
        // A read-only byte at the cut makes the call FALSE and leaves the path as it was.
        r.mem.map(0x31000, 0x1000, PROT_R | PROT_W);
        put_ansi(r, 0x31000, "C:\\a");
        r.mem.protect(0x31000, 0x1000, PROT_R);
        CHECK(invoke(r, "shlwapi.dll", "PathStripToRootA", {0x31000u}).ret == 0u && get_ansi(r, 0x31000) == "C:\\a");
        CHECK(invoke(r, "shlwapi.dll", "PathStripToRootA", {0u}).ret == 0u);

        // ---- shlwapi: UrlUnescapeA ----
        const uint32_t url = buf(r, 64), decoded = buf(r, 64), cap = buf(r, 4);
        put_ansi(r, url, "a%20b%2Fc%zz%4+");
        r.mem.w32(cap, 64u);
        CHECK(invoke(r, "shlwapi.dll", "UrlUnescapeA", {url, decoded, cap, 0u}).ret == 0u);
        CHECK(get_ansi(r, decoded) == "a b/c%zz%4+" && r.mem.r32(cap) == 11u);
        r.mem.w32(cap, 5u);
        o = invoke(r, "shlwapi.dll", "UrlUnescapeA", {url, decoded, cap, 0u});
        CHECK(o.ret == kHrPointer && r.mem.r32(cap) == 12u);
        r.mem.w32(cap, 64u);
        CHECK(invoke(r, "shlwapi.dll", "UrlUnescapeA", {url, decoded, cap, 0x00400000u}).ret == kHrNotImplemented);
        r.mem.w32(cap, 77u);
        put_ansi(r, url, "%41%42");
        CHECK(invoke(r, "shlwapi.dll", "UrlUnescapeA", {url, 0u, cap, 0x00100000u}).ret == 0u && get_ansi(r, url) == "AB");
        CHECK(r.mem.r32(cap) == 77u);  // in-place mode leaves the count untouched
        CHECK(invoke(r, "shlwapi.dll", "UrlUnescapeA", {kUnmapped, decoded, cap, 0u}).ret == kHrInvalidArg);
        CHECK(invoke(r, "shlwapi.dll", "UrlUnescapeA", {url, decoded, 0u, 0u}).ret == kHrInvalidArg);
        CHECK(invoke(r, "shlwapi.dll", "UrlUnescapeA", {url, 0u, cap, 0u}).ret == kHrInvalidArg);

        // ---- user32 ----
        CHECK(invoke(r, "user32.dll", "CopyAcceleratorTableA", {0u, 0u, 0u}).ret == 0u);
        o = invoke(r, "user32.dll", "CopyAcceleratorTableA", {0u, 0u, 0u});
        CHECK(o.err == kErrInvalidHandle);
        o = invoke(r, "user32.dll", "CopyAcceleratorTableA", {0x1234u, 0u, 0u});
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented);
        CHECK(invoke(r, "user32.dll", "CountClipboardFormats", {}).ret == 0u);
        o = invoke(r, "user32.dll", "CreateIconFromResource", {name, 16u, 1u, 0x00030000u});
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented);
        o = invoke(r, "user32.dll", "CreateIconFromResource", {name, 16u, 1u, 0x12345u});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);
        o = invoke(r, "user32.dll", "CreateIconFromResource", {kUnmapped, 16u, 1u, 0x00020000u});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);
        o = invoke(r, "user32.dll", "CreateMenu", {});
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented);
        o = invoke(r, "user32.dll", "DialogBoxIndirectParamW", {0u, kUnmapped, 0u, 0u, 0u});
        CHECK(o.ret == kMinusOne && o.err == kErrInvalidParameter);
        o = invoke(r, "user32.dll", "DialogBoxIndirectParamW", {0u, info, 0u, 0u, 0u});
        CHECK(o.ret == kMinusOne && o.err == kErrCallNotImplemented);
        CHECK(invoke(r, "user32.dll", "GetClipboardSequenceNumber", {}).ret == 0u);
        CHECK(invoke(r, "user32.dll", "GetDialogBaseUnits", {}).ret == 0x00100008u);
        o = invoke(r, "user32.dll", "GetNextDlgGroupItem", {0x1234u, 0u, 0u});
        CHECK(o.ret == 0u && o.err == kErrInvalidWindow);
        o = invoke(r, "user32.dll", "GetNextDlgGroupItem", {kWindow, 0u, 0u});
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented);
        o = invoke(r, "user32.dll", "GetScrollInfo", {0x1234u, 1u, info});
        CHECK(o.ret == 0u && o.err == kErrInvalidWindow);
        o = invoke(r, "user32.dll", "GetScrollInfo", {kWindow, 4u, info});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);
        o = invoke(r, "user32.dll", "GetScrollInfo", {kWindow, 1u, kUnmapped});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);
        r.mem.w32(info, 0u);
        o = invoke(r, "user32.dll", "GetScrollInfo", {kWindow, 1u, info});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);
        r.mem.w32(info, 28u);
        o = invoke(r, "user32.dll", "GetScrollInfo", {kWindow, 1u, info});
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented);
        o = invoke(r, "user32.dll", "GrayStringA", {kHdcMissing, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u});
        CHECK(o.ret == 0u && o.err == kErrInvalidHandle);
        o = invoke(r, "user32.dll", "GrayStringA", {kHdcKnown, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u});
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented);
        CHECK(invoke(r, "user32.dll", "InSendMessage", {}).ret == 0u);
        o = invoke(r, "user32.dll", "InsertMenuA", {0x1234u, 0u, 0u, 0u, 0u});
        CHECK(o.ret == 0u && o.err == kErrInvalidMenu);
        o = invoke(r, "user32.dll", "LoadBitmapA", {0u, name});
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented);
        o = invoke(r, "user32.dll", "TrackPopupMenuEx", {0x1234u, 0u, 0u, 0u, 0u, 0u});
        CHECK(o.ret == 0u && o.err == kErrInvalidMenu);
        // MapDialogRect: a window must exist, the rectangle must be writable, and the units scale by 8/4 across and 16/8 down.
        o = invoke(r, "user32.dll", "MapDialogRect", {0x1234u, rect});
        CHECK(o.ret == 0u && o.err == kErrInvalidWindow);
        o = invoke(r, "user32.dll", "MapDialogRect", {0u, kUnmapped});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);
        r.mem.w32(rect, 1u);
        r.mem.w32(rect + 4u, 2u);
        r.mem.w32(rect + 8u, 4u);
        r.mem.w32(rect + 12u, 8u);
        o = invoke(r, "user32.dll", "MapDialogRect", {0u, rect});
        CHECK(o.ret == 1u && r.mem.r32(rect) == 2u && r.mem.r32(rect + 4u) == 4u && r.mem.r32(rect + 8u) == 8u &&
              r.mem.r32(rect + 12u) == 16u);
        CHECK(invoke(r, "user32.dll", "ReuseDDElParam", {0x10u, 0u, 0u, 0u, 0u}).ret == 0u);
        o = invoke(r, "user32.dll", "UnpackDDElParam", {0x10u, 0u, kUnmapped, out});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);
        o = invoke(r, "user32.dll", "UnpackDDElParam", {0x10u, 0u, out, out + 4u});
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented);
        o = invoke(r, "user32.dll", "ScrollWindow", {0x1234u, 1u, 1u, 0u, 0u});
        CHECK(o.ret == 0u && o.err == kErrInvalidWindow);
        o = invoke(r, "user32.dll", "ScrollWindow", {kWindow, 1u, 1u, kUnmapped, 0u});
        CHECK(o.ret == 0u && o.err == kErrNoAccess);
        o = invoke(r, "user32.dll", "ScrollWindow", {kWindow, 1u, 1u, rect, 0u});
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented);
        o = invoke(r, "user32.dll", "ScrollWindowEx", {0x1234u, 0u, 0u, 0u, 0u, 0u, 0u, 0u});
        CHECK(o.ret == 0u && o.err == kErrInvalidWindow);
        o = invoke(r, "user32.dll", "ScrollWindowEx", {kWindow, 0u, 0u, 0u, 0u, 0u, kUnmapped, 0u});
        CHECK(o.ret == 0u && o.err == kErrNoAccess);
        o = invoke(r, "user32.dll", "ScrollWindowEx", {kWindow, 0u, 0u, 0u, 0u, 0u, 0u, 0u});
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented);
        o = invoke(r, "user32.dll", "SendNotifyMessageA", {0xFFFFu, 0x10u, 0u, 0u});
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented);
        o = invoke(r, "user32.dll", "SendNotifyMessageA", {0u, 0x10u, 0u, 0u});
        CHECK(o.ret == 0u && o.err == kErrInvalidWindow);
        o = invoke(r, "user32.dll", "SendNotifyMessageA", {kWindow, 0x10u, 0u, 0u});
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented);
        o = invoke(r, "user32.dll", "SetDlgItemInt", {0x1234u, 1u, 5u, 1u});
        CHECK(o.ret == 0u && o.err == kErrInvalidWindow);
        o = invoke(r, "user32.dll", "SetDlgItemInt", {kWindow, 1u, 5u, 1u});
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented);
        o = invoke(r, "user32.dll", "SetScrollInfo", {0x1234u, 1u, info, 1u});
        CHECK(o.ret == 0u && o.err == kErrInvalidWindow);
        o = invoke(r, "user32.dll", "SetScrollInfo", {kWindow, 4u, info, 1u});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);
        o = invoke(r, "user32.dll", "SetScrollInfo", {kWindow, 1u, kUnmapped, 1u});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);
        r.mem.w32(info, 0u);
        o = invoke(r, "user32.dll", "SetScrollInfo", {kWindow, 1u, info, 1u});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);
        r.mem.w32(info, 28u);
        o = invoke(r, "user32.dll", "SetScrollInfo", {kWindow, 1u, info, 1u});
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented);
        o = invoke(r, "user32.dll", "SetWindowContextHelpId", {0x1234u, 5u});
        CHECK(o.ret == 0u && o.err == kErrInvalidWindow);
        CHECK(invoke(r, "user32.dll", "SetWindowContextHelpId", {kWindow, 0xABCDu}).ret == 1u);
        CHECK(invoke(r, "user32.dll", "SetWindowContextHelpId", {kWindow, 0x1u}).ret == 1u);
        o = invoke(r, "user32.dll", "ShowOwnedPopups", {0x1234u, 1u});
        CHECK(o.ret == 0u && o.err == kErrInvalidWindow);
        o = invoke(r, "user32.dll", "ShowOwnedPopups", {kWindow, 1u});
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented);
        o = invoke(r, "user32.dll", "ShowWindowAsync", {0x1234u, 1u});
        CHECK(o.ret == 0u && o.err == kErrInvalidWindow);
        o = invoke(r, "user32.dll", "TabbedTextOutA", {kHdcMissing, 0u, 0u, 0u, 0u, 0u, 0u, 0u});
        CHECK(o.ret == 0u && o.err == kErrInvalidHandle);
        o = invoke(r, "user32.dll", "TabbedTextOutA", {kHdcKnown, 0u, 0u, 0u, 0u, 0u, 0u, 0u});
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented);
        o = invoke(r, "user32.dll", "GetDCEx", {0x1234u, 0u, 0u});
        CHECK(o.ret == 0u && o.err == kErrInvalidWindow);
        o = invoke(r, "user32.dll", "GetDCEx", {kWindow, 0u, 0u});
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented);

        // ---- wininet ----
        o = invoke(r, "wininet.dll", "HttpAddRequestHeadersA", {0u, 0u, 0u, 0u});
        CHECK(o.ret == 0u && o.err == kErrInvalidHandle);
        o = invoke(r, "wininet.dll", "HttpAddRequestHeadersA", {0x1234u, 0u, 0u, 0u});
        CHECK(o.ret == 0u && o.err == kErrInvalidHandle);
        o = invoke(r, "wininet.dll", "InternetGetLastResponseInfoA", {out, text, kUnmapped});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);
        r.mem.w32(cap, 0u);
        o = invoke(r, "wininet.dll", "InternetGetLastResponseInfoA", {out, text, cap});
        CHECK(o.ret == 0u && o.err == kErrInsufficientBuffer && r.mem.r32(cap) == 1u);
        r.mem.w32(cap, 16u);
        r.mem.w32(out, 0xAAu);
        o = invoke(r, "wininet.dll", "InternetGetLastResponseInfoA", {out, text, cap});
        CHECK(o.ret == 1u && r.mem.r32(out) == 0u && r.mem.r32(cap) == 0u && r.mem.r8(text) == 0u);
        r.mem.w32(cap, 16u);
        o = invoke(r, "wininet.dll", "InternetGetLastResponseInfoA", {0u, text, cap});
        CHECK(o.ret == 1u);

        // ---- winmm: the aux devices and MIDI and MMIO handles are all absent ----
        o = invoke(r, "winmm.dll", "auxGetDevCapsA", {0u, 0u, 48u});
        CHECK(o.ret == kMmsysInvalParam);
        o = invoke(r, "winmm.dll", "auxGetDevCapsA", {0u, info, 0u});
        CHECK(o.ret == kMmsysInvalParam);
        o = invoke(r, "winmm.dll", "auxGetDevCapsA", {0u, info, 48u});
        CHECK(o.ret == kMmsysBadDeviceId);
        o = invoke(r, "winmm.dll", "auxGetDevCapsA", {0x1234u, info, 48u});
        CHECK(o.ret == kMmsysBadDeviceId);
        CHECK(invoke(r, "winmm.dll", "auxGetNumDevs", {}).ret == 0u);
        CHECK(invoke(r, "winmm.dll", "auxGetVolume", {0u, 0u}).ret == kMmsysInvalParam);
        CHECK(invoke(r, "winmm.dll", "auxGetVolume", {0u, info}).ret == kMmsysBadDeviceId);
        CHECK(invoke(r, "winmm.dll", "auxSetVolume", {0u, 0x1234u}).ret == kMmsysBadDeviceId);
        CHECK(invoke(r, "winmm.dll", "midiOutReset", {0x1234u}).ret == kMmsysInvalHandle);
        CHECK(invoke(r, "winmm.dll", "midiOutReset", {0u}).ret == kMmsysInvalHandle);
        CHECK(invoke(r, "winmm.dll", "mmioAdvance", {0x1234u, 0u, 0u}).ret == kMmsysInvalHandle);
        CHECK(invoke(r, "winmm.dll", "mmioCreateChunk", {0x1234u, 0u, 0u}).ret == kMmsysInvalHandle);
        CHECK(invoke(r, "winmm.dll", "mmioSetInfo", {0x1234u, 0u, 0u}).ret == kMmsysInvalHandle);
        CHECK(invoke(r, "winmm.dll", "mmioWrite", {0x1234u, name, 4u}).ret == kMinusOne);
    }

    // ---- forwarding: bound targets receive the arguments, and their results are the route's results ----
    {
        Rig r;
        register_wave11_routes(r.guest);
        r.guest.host.window_handles[kWindow] = 1u;
        stub(r, "user32.dll", "DefWindowProcA", 4, 0x77u);
        Outcome o = invoke(r, "user32.dll", "DefFrameProcA", {kWindow, 0u, 0x10u, 1u, 2u});
        CHECK(o.ret == 0x77u && stubs["user32.dll!DefWindowProcA"].args == (std::vector<uint32_t>{kWindow, 0x10u, 1u, 2u}));
        o = invoke(r, "user32.dll", "DefFrameProcA", {kWindow, 0x1234u, 0x10u, 1u, 2u});
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented && stubs["user32.dll!DefWindowProcA"].calls == 1u);

        stub(r, "user32.dll", "GetDC", 1, 0x55u);
        o = invoke(r, "user32.dll", "GetDCEx", {0u, 0x9u, 0x2u});
        CHECK(o.ret == 0x55u && stubs["user32.dll!GetDC"].args == (std::vector<uint32_t>{0u}));

        stub(r, "user32.dll", "LoadImageA", 6, 0x66u);
        o = invoke(r, "user32.dll", "LoadBitmapA", {0x400000u, 0x1234u});
        CHECK(o.ret == 0x66u && stubs["user32.dll!LoadImageA"].args == (std::vector<uint32_t>{0x400000u, 0x1234u, 0u, 0u, 0u, 0u}));

        stub(r, "user32.dll", "PostMessageA", 4, 1u);
        o = invoke(r, "user32.dll", "SendNotifyMessageA", {kWindow, 0x10u, 3u, 4u});
        CHECK(o.ret == 1u && stubs["user32.dll!PostMessageA"].args == (std::vector<uint32_t>{kWindow, 0x10u, 3u, 4u}));
        o = invoke(r, "user32.dll", "SendNotifyMessageA", {0xFFFFu, 0x10u, 3u, 4u});
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented && stubs["user32.dll!PostMessageA"].calls == 1u);

        stub(r, "user32.dll", "ShowWindow", 2, 1u);
        o = invoke(r, "user32.dll", "ShowWindowAsync", {kWindow, 5u});
        CHECK(o.ret == 1u && stubs["user32.dll!ShowWindow"].args == (std::vector<uint32_t>{kWindow, 5u}));

        stub(r, "kernel32.dll", "GetLogicalDrives", 0, 0x5u);
        CHECK(invoke(r, "msvcrt.dll", "_getdrives", {}).ret == 0x5u);
        CHECK(stubs["kernel32.dll!GetLogicalDrives"].calls == 1u);

        // ---- the 0x1000 to 0x31000 mapping and the 4 GiB wrap: a range that ends past 4 GiB is refused ----
        Rig w;
        register_wave11_routes(w.guest);
        const uint32_t high = 0xFFFFFFF0u;
        CHECK(invoke(w, "rpcrt4.dll", "UuidCreate", {high}).ret == kErrInvalidParameter);
        CHECK(invoke(w, "shlwapi.dll", "PathIsUNCA", {high}).ret == 0u);
        CHECK(invoke(w, "winmm.dll", "auxGetDevCapsA", {0u, high, 48u}).ret == kMmsysInvalParam);
    }

    std::printf("x86-wave11-routes: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
