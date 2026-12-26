// SPDX-License-Identifier: GPL-3.0-or-later
// Offline contract test for the Sweep #12 routes (x86_wave12_routes.h). The 99 names must be bound by register_wave12_routes() with
// their slot counts and calling conventions, and a name bound earlier is kept. A second call changes nothing, and Guest::register_all()
// binds none of the 99 names, so every name is new. Each route runs with a sentinel just past its arguments and is checked against its
// result, its last error, the output it writes or the forward target it calls. Forward targets are recording stubs, so no file, window,
// clipboard, socket or shutdown is touched.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>
#include "../host/x86/x86_wave12_routes.h"
using namespace x86;

static int checks, failures;
#define CHECK(value) do { ++checks; if (!(value)) { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #value); } } while (0)

struct Expected { const char* dll; const char* name; unsigned argc; Conv conv; };
// Independent copy of the export names, slot counts and conventions, from the Wine headers and the Wine 11.23 PE32 export tables.
// The shell32 ordinal 74 is checked separately below.
static const Expected expected[] = {
    {"kernel32.dll", "FindAtomA", 1, Conv::Stdcall}, {"kernel32.dll", "AddAtomA", 1, Conv::Stdcall},
    {"kernel32.dll", "GetAtomNameA", 3, Conv::Stdcall}, {"kernel32.dll", "DeleteAtom", 1, Conv::Stdcall},
    {"kernel32.dll", "GetComputerNameW", 2, Conv::Stdcall}, {"kernel32.dll", "FlushConsoleInputBuffer", 1, Conv::Stdcall},
    {"kernel32.dll", "GetNumaNodeProcessorMask", 2, Conv::Stdcall}, {"kernel32.dll", "ReplaceFileW", 6, Conv::Stdcall},
    {"kernel32.dll", "CopyFileExW", 6, Conv::Stdcall}, {"kernel32.dll", "CreateMailslotA", 4, Conv::Stdcall},
    {"kernel32.dll", "FatalAppExitW", 2, Conv::Stdcall}, {"kernel32.dll", "FindFirstChangeNotificationA", 3, Conv::Stdcall},
    {"kernel32.dll", "GetCompressedFileSizeA", 2, Conv::Stdcall}, {"kernel32.dll", "GetMailslotInfo", 5, Conv::Stdcall},
    {"kernel32.dll", "GetNumaProcessorNode", 2, Conv::Stdcall}, {"kernel32.dll", "GetNumberFormatW", 6, Conv::Stdcall},
    {"kernel32.dll", "GetProfileStringW", 5, Conv::Stdcall}, {"kernel32.dll", "LockFileEx", 6, Conv::Stdcall},
    {"kernel32.dll", "SetDllDirectoryW", 1, Conv::Stdcall}, {"kernel32.dll", "SetHandleInformation", 3, Conv::Stdcall},
    {"kernel32.dll", "SetThreadLocale", 1, Conv::Stdcall}, {"kernel32.dll", "WriteProfileStringW", 3, Conv::Stdcall},
    {"kernel32.dll", "_llseek", 3, Conv::Stdcall}, {"kernel32.dll", "_lopen", 2, Conv::Stdcall},
    {"kernel32.dll", "_lread", 3, Conv::Stdcall}, {"kernel32.dll", "_lwrite", 3, Conv::Stdcall},
    {"shlwapi.dll", "PathCanonicalizeW", 2, Conv::Stdcall}, {"shlwapi.dll", "PathStripPathW", 1, Conv::Stdcall},
    {"shlwapi.dll", "SHDeleteKeyA", 2, Conv::Stdcall}, {"shlwapi.dll", "SHDeleteKeyW", 2, Conv::Stdcall},
    {"powrprof.dll", "GetActivePwrScheme", 1, Conv::Stdcall},
    {"x3daudio1_6.dll", "X3DAudioInitialize", 3, Conv::Cdecl}, {"x3daudio1_6.dll", "X3DAudioCalculate", 5, Conv::Cdecl},
    {"x3daudio1_2.dll", "_X3DAudioInitialize@12", 3, Conv::Stdcall}, {"x3daudio1_2.dll", "_X3DAudioCalculate@20", 5, Conv::Stdcall},
    {"dbghelp.dll", "SymGetLineFromAddr64", 5, Conv::Stdcall}, {"dbghelp.dll", "UnDecorateSymbolName", 4, Conv::Stdcall},
    {"advapi32.dll", "RegisterEventSourceA", 2, Conv::Stdcall}, {"advapi32.dll", "ReportEventA", 9, Conv::Stdcall},
    {"advapi32.dll", "CryptVerifySignatureA", 6, Conv::Stdcall}, {"advapi32.dll", "LookupPrivilegeValueA", 3, Conv::Stdcall},
    {"dnsapi.dll", "DnsQuery_A", 6, Conv::Stdcall}, {"dnsapi.dll", "DnsFree", 2, Conv::Stdcall},
    {"winhttp.dll", "WinHttpGetIEProxyConfigForCurrentUser", 1, Conv::Stdcall},
    {"opengl32.dll", "wglShareLists", 2, Conv::Stdcall}, {"msimg32.dll", "TransparentBlt", 11, Conv::Stdcall},
    {"psapi.dll", "GetMappedFileNameW", 4, Conv::Stdcall}, {"ws2_32.dll", "WSASendDisconnect", 2, Conv::Stdcall},
    {"imm32.dll", "ImmAssociateContextEx", 3, Conv::Stdcall}, {"imm32.dll", "ImmCreateContext", 0, Conv::Stdcall},
    {"imm32.dll", "ImmDestroyContext", 1, Conv::Stdcall},
    {"comdlg32.dll", "ChooseColorW", 1, Conv::Stdcall}, {"comdlg32.dll", "ChooseFontW", 1, Conv::Stdcall},
    {"comdlg32.dll", "PrintDlgW", 1, Conv::Stdcall},
    {"shell32.dll", "ExtractIconExW", 5, Conv::Stdcall}, {"shell32.dll", "Shell_NotifyIconA", 2, Conv::Stdcall},
    {"shell32.dll", "SHCreateStdEnumFmtEtc", 3, Conv::Stdcall},
    {"winmm.dll", "mixerGetControlDetailsW", 3, Conv::Stdcall}, {"winmm.dll", "mixerGetLineControlsW", 3, Conv::Stdcall},
    {"winmm.dll", "mixerGetLineInfoW", 3, Conv::Stdcall},
    {"ole32.dll", "CoLockObjectExternal", 3, Conv::Stdcall}, {"ole32.dll", "RevokeDragDrop", 1, Conv::Stdcall},
    {"ole32.dll", "DoDragDrop", 4, Conv::Stdcall}, {"ole32.dll", "OleFlushClipboard", 0, Conv::Stdcall},
    {"ole32.dll", "OleGetClipboard", 1, Conv::Stdcall}, {"ole32.dll", "OleRun", 1, Conv::Stdcall},
    {"ole32.dll", "OleSetClipboard", 1, Conv::Stdcall},
    {"secur32.dll", "AcquireCredentialsHandleA", 9, Conv::Stdcall}, {"secur32.dll", "ApplyControlToken", 2, Conv::Stdcall},
    {"secur32.dll", "DecryptMessage", 4, Conv::Stdcall}, {"secur32.dll", "DeleteSecurityContext", 1, Conv::Stdcall},
    {"secur32.dll", "EncryptMessage", 4, Conv::Stdcall}, {"secur32.dll", "FreeContextBuffer", 1, Conv::Stdcall},
    {"secur32.dll", "FreeCredentialsHandle", 1, Conv::Stdcall},
    {"wininet.dll", "HttpOpenRequestW", 8, Conv::Stdcall}, {"wininet.dll", "HttpQueryInfoW", 5, Conv::Stdcall},
    {"wininet.dll", "HttpSendRequestW", 5, Conv::Stdcall}, {"wininet.dll", "InternetConnectW", 8, Conv::Stdcall},
    {"wininet.dll", "InternetGetCookieA", 4, Conv::Stdcall}, {"wininet.dll", "InternetReadFileExA", 4, Conv::Stdcall},
    {"wininet.dll", "InternetSetCookieA", 3, Conv::Stdcall}, {"wininet.dll", "InternetSetOptionW", 4, Conv::Stdcall},
    {"user32.dll", "CheckMenuRadioItem", 5, Conv::Stdcall}, {"user32.dll", "DefMDIChildProcW", 4, Conv::Stdcall},
    {"user32.dll", "GetThreadDesktop", 1, Conv::Stdcall}, {"user32.dll", "GetUserObjectInformationA", 5, Conv::Stdcall},
    {"user32.dll", "SetMenuItemInfoA", 4, Conv::Stdcall}, {"user32.dll", "SetMenuItemInfoW", 4, Conv::Stdcall},
    {"user32.dll", "wvsprintfW", 3, Conv::Stdcall}, {"user32.dll", "OpenDesktopA", 4, Conv::Stdcall},
    {"user32.dll", "EnumDesktopWindows", 3, Conv::Stdcall}, {"user32.dll", "CloseDesktop", 1, Conv::Stdcall},
    {"user32.dll", "FindWindowExW", 4, Conv::Stdcall}, {"user32.dll", "RegisterClipboardFormatW", 1, Conv::Stdcall},
    {"user32.dll", "GetClipboardFormatNameW", 3, Conv::Stdcall}, {"user32.dll", "EnumClipboardFormats", 1, Conv::Stdcall},
    {"user32.dll", "CloseWindow", 1, Conv::Stdcall}, {"user32.dll", "ExitWindowsEx", 2, Conv::Stdcall},
    {"user32.dll", "WINNLSEnableIME", 2, Conv::Stdcall},
};
static_assert(sizeof expected / sizeof expected[0] == 99, "99 route names: the Sweep #12 export set");

// Guest addresses. The stack sits at kStack. 0x1000 to 0x31000 is mapped read, write and execute.
constexpr uint32_t kStack = 0x2f000;
constexpr uint32_t kSentinel = 0xdeadbeefu;
constexpr uint32_t kUnmapped = 0x40000000u;
constexpr uint32_t kHdcKnown = 0x1234u, kHdcMissing = 0x9999u, kWindow = 0x5100u, kFileKnown = 0x4000u;
constexpr uint32_t kErrInvalidHandle = 6u, kErrInvalidParameter = 87u, kErrCallNotImplemented = 120u, kErrInvalidWindow = 1400u;
constexpr uint32_t kErrInvalidMenu = 1401u, kErrNoAccess = 998u, kErrNoMoreItems = 259u, kErrInsufficientBuffer = 122u;
constexpr uint32_t kErrMoreData = 234u, kErrBufferOverflow = 111u, kErrInvalidName = 123u, kErrNoSuchPrivilege = 1313u;
constexpr uint32_t kErrRpcUnavailable = 1722u, kErrFileNotFound = 2u, kErrInternetCannotConnect = 12029u;
constexpr uint32_t kHrInvalidArg = 0x80070057u, kHrNotImplemented = 0x80004001u, kHrDragInvalidHwnd = 0x80040102u;
constexpr uint32_t kHrDragNotRegistered = 0x80040100u, kSecInvalidHandle = 0x80090301u, kSecNotFound = 0x80090305u;
constexpr uint32_t kNteBadHash = 0x80090002u, kMmsysInvalParam = 11u, kMmsysNoDriver = 6u, kMinusOne = 0xFFFFFFFFu;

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

static unsigned calls(const char* dll, const char* name) { return stubs[std::string(dll) + "!" + name].calls; }
static const std::vector<uint32_t>& args_of(const char* dll, const char* name) { return stubs[std::string(dll) + "!" + name].args; }

// The 99-name table and the conventions the tests use.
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
    // ---- register_all binds none of the 99 names, so the wave 12 call adds all of them, and a second call adds none ----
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
        register_wave12_routes(guest);
        CHECK(reg.map.size() == before + 99u);
        check_table(reg, "register_all");
        register_wave12_routes(guest);
        CHECK(reg.map.size() == before + 99u);
        const std::pair<std::string, uint16_t> ordinal_key("shell32.dll", 74u);
        CHECK(reg.ordinals.count(ordinal_key) == 1u);
        CHECK(reg.ordinals[ordinal_key] == Registry::key_sym("SHCreateStdEnumFmtEtc"));
    }

    // ---- a blank registry gets all 99 names with their argc and conventions, and a second call adds nothing ----
    {
        Rig r;
        register_wave12_routes(r.guest);
        CHECK(r.reg.map.size() == 99u);
        check_table(r.reg, "blank");
        register_wave12_routes(r.guest);
        CHECK(r.reg.map.size() == 99u);
    }

    // ---- a name bound earlier is kept as it is ----
    {
        Rig r;
        stub(r, "user32.dll", "EnumClipboardFormats", 1, 0x33u);
        register_wave12_routes(r.guest);
        CHECK(r.reg.map.size() == 99u);
        CHECK(invoke(r, "user32.dll", "EnumClipboardFormats", {0u}).ret == 0x33u);
    }

    // ---- every route: results, last errors and the outputs it writes ----
    {
        Rig r;
        register_wave12_routes(r.guest);
        r.guest.gdi_dcs[kHdcKnown];
        r.guest.host.window_handles[kWindow] = 1u;
        r.guest.file_handles[kFileKnown] = 0x1234u;
        const uint32_t name = buf(r, 320), out = buf(r, 320), info = buf(r, 64), wide = buf(r, 700), ptr = buf(r, 16);
        put_ansi(r, name, "Hello");
        Outcome o{};

        // ---- kernel32: atoms ----
        const uint32_t hello = name;  // "Hello"
        o = invoke(r, "kernel32.dll", "AddAtomA", {hello});
        CHECK(o.ret == 0xC000u && o.err == 0u);
        o = invoke(r, "kernel32.dll", "AddAtomA", {hello});  // "Hello" again: the same atom, with one more reference
        CHECK(o.ret == 0xC000u && o.err == 0u);
        put_ansi(r, out, "HELLO");
        CHECK(invoke(r, "kernel32.dll", "FindAtomA", {out}).ret == 0xC000u);
        CHECK(invoke(r, "kernel32.dll", "GetAtomNameA", {0xC000u, info, 64u}).ret == 5u && get_ansi(r, info) == "Hello");
        CHECK(invoke(r, "kernel32.dll", "DeleteAtom", {0xC000u}).ret == 0u);
        CHECK(invoke(r, "kernel32.dll", "FindAtomA", {hello}).ret == 0xC000u);  // one reference is left
        CHECK(invoke(r, "kernel32.dll", "DeleteAtom", {0xC000u}).ret == 0u);
        o = invoke(r, "kernel32.dll", "FindAtomA", {hello});
        CHECK(o.ret == 0u && o.err == kErrFileNotFound);
        o = invoke(r, "kernel32.dll", "DeleteAtom", {0xC000u});
        CHECK(o.ret == 0xC000u && o.err == kErrInvalidHandle);
        put_ansi(r, out, "Other");
        CHECK(invoke(r, "kernel32.dll", "AddAtomA", {out}).ret == 0xC000u);  // the lowest free atom is reused
        CHECK(invoke(r, "kernel32.dll", "DeleteAtom", {0xC000u}).ret == 0u);
        // integer atoms pass through with no table entry
        o = invoke(r, "kernel32.dll", "AddAtomA", {0x123u});
        CHECK(o.ret == 0x123u && o.err == 0u);
        o = invoke(r, "kernel32.dll", "DeleteAtom", {0x123u});
        CHECK(o.ret == 0u && o.err == 0u);
        CHECK(invoke(r, "kernel32.dll", "FindAtomA", {0x123u}).ret == 0x123u);
        o = invoke(r, "kernel32.dll", "GetAtomNameA", {0x123u, info, 64u});
        CHECK(o.ret == 4u && get_ansi(r, info) == "#291");
        o = invoke(r, "kernel32.dll", "FindAtomA", {0xC000u});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);
        o = invoke(r, "kernel32.dll", "AddAtomA", {0u});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);
        o = invoke(r, "kernel32.dll", "FindAtomA", {0u});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);
        // case-insensitive folding, a 255 character name is accepted and a 256 character name is refused
        std::string long255(255, 'a'), long256(256, 'a');
        put_ansi(r, out, long255.c_str());
        o = invoke(r, "kernel32.dll", "AddAtomA", {out});
        CHECK(o.ret >= 0xC000u && o.err == 0u);
        put_ansi(r, out, long256.c_str());
        o = invoke(r, "kernel32.dll", "AddAtomA", {out});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);
        put_ansi(r, out, "");
        o = invoke(r, "kernel32.dll", "AddAtomA", {out});
        CHECK(o.ret == 0u && o.err == kErrInvalidName);
        // a name longer than the buffer is cut to size - 1 and reports ERROR_MORE_DATA
        put_ansi(r, out, "Abc");
        const uint32_t abc = invoke(r, "kernel32.dll", "AddAtomA", {out}).ret;
        o = invoke(r, "kernel32.dll", "GetAtomNameA", {abc, info, 3u});
        CHECK(o.ret == 2u && o.err == kErrMoreData && get_ansi(r, info) == "Ab");
        o = invoke(r, "kernel32.dll", "GetAtomNameA", {abc, info, 0u});
        CHECK(o.ret == 0u && o.err == kErrMoreData);
        o = invoke(r, "kernel32.dll", "GetAtomNameA", {0xC123u, info, 64u});
        CHECK(o.ret == 0u && o.err == kErrInvalidHandle);

        // ---- kernel32: GetComputerNameW ----
        const uint32_t size_ptr = buf(r, 4);
        r.mem.w32(size_ptr, 4u);
        o = invoke(r, "kernel32.dll", "GetComputerNameW", {info, size_ptr});
        CHECK(o.ret == 0u && o.err == kErrBufferOverflow && r.mem.r32(size_ptr) == 11u);
        r.mem.w32(size_ptr, 32u);
        o = invoke(r, "kernel32.dll", "GetComputerNameW", {info, size_ptr});
        CHECK(o.ret == 1u && get_wide(r, info, 32u) == u"XBOXNATIVE" && r.mem.r32(size_ptr) == 10u);
        o = invoke(r, "kernel32.dll", "GetComputerNameW", {info, kUnmapped});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);

        CHECK(invoke(r, "kernel32.dll", "FlushConsoleInputBuffer", {0x1234u}).ret == 0u);
        o = invoke(r, "kernel32.dll", "FlushConsoleInputBuffer", {0x1234u});
        CHECK(o.err == kErrInvalidHandle);

        // ---- kernel32: NUMA reports one processor on node 0 ----
        o = invoke(r, "kernel32.dll", "GetNumaNodeProcessorMask", {0u, info});
        CHECK(o.ret == 1u && r.mem.r64(info) == 1ull);
        o = invoke(r, "kernel32.dll", "GetNumaNodeProcessorMask", {1u, info});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);
        o = invoke(r, "kernel32.dll", "GetNumaNodeProcessorMask", {0u, kUnmapped});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);
        r.mem.w8(out, 0xEEu);
        o = invoke(r, "kernel32.dll", "GetNumaProcessorNode", {0u, out});
        CHECK(o.ret == 1u && r.mem.r8(out) == 0u);
        o = invoke(r, "kernel32.dll", "GetNumaProcessorNode", {1u, out});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);

        // ---- kernel32: unimplemented surfaces fail closed ----
        o = invoke(r, "kernel32.dll", "ReplaceFileW", {kUnmapped, name, 0u, 0u, 0u, 0u});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);
        o = invoke(r, "kernel32.dll", "ReplaceFileW", {name, name, 0u, 0u, 0u, 0u});
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented);
        o = invoke(r, "kernel32.dll", "CreateMailslotA", {0u, 0u, 0u, 0u});
        CHECK(o.ret == kMinusOne && o.err == kErrInvalidParameter);
        o = invoke(r, "kernel32.dll", "CreateMailslotA", {name, 0u, 0u, 0u});
        CHECK(o.ret == kMinusOne && o.err == kErrCallNotImplemented);
        o = invoke(r, "kernel32.dll", "FindFirstChangeNotificationA", {0u, 0u, 0u});
        CHECK(o.ret == kMinusOne && o.err == kErrInvalidParameter);
        o = invoke(r, "kernel32.dll", "FindFirstChangeNotificationA", {name, 0u, 0u});
        CHECK(o.ret == kMinusOne && o.err == kErrCallNotImplemented);
        o = invoke(r, "kernel32.dll", "GetCompressedFileSizeA", {0u, 0u});
        CHECK(o.ret == kMinusOne && o.err == kErrInvalidParameter);
        o = invoke(r, "kernel32.dll", "GetCompressedFileSizeA", {name, 0u});
        CHECK(o.ret == kMinusOne && o.err == kErrCallNotImplemented);
        CHECK(invoke(r, "kernel32.dll", "GetMailslotInfo", {0u, 0u, 0u, 0u, 0u}).ret == 0u);
        o = invoke(r, "kernel32.dll", "GetNumberFormatW", {0x409u, 0u, 0u, 0u, 0u, 0u});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);
        put_wide(r, wide, u"1234");
        o = invoke(r, "kernel32.dll", "GetNumberFormatW", {0x409u, 0u, wide, 0u, 0u, 0u});
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented);
        o = invoke(r, "kernel32.dll", "SetDllDirectoryW", {0u});
        CHECK(o.ret == 1u);
        o = invoke(r, "kernel32.dll", "SetDllDirectoryW", {wide});
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented);
        o = invoke(r, "kernel32.dll", "SetDllDirectoryW", {kUnmapped});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);
        o = invoke(r, "kernel32.dll", "SetHandleInformation", {0x1234u, 1u, 0u});
        CHECK(o.ret == 0u && o.err == kErrInvalidHandle);
        o = invoke(r, "kernel32.dll", "SetHandleInformation", {kFileKnown, 0x10u, 0u});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);
        o = invoke(r, "kernel32.dll", "SetHandleInformation", {kFileKnown, 1u, 0u});
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented);
        o = invoke(r, "kernel32.dll", "SetThreadLocale", {0u});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);
        o = invoke(r, "kernel32.dll", "SetThreadLocale", {0x409u});
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented);
        o = invoke(r, "kernel32.dll", "WriteProfileStringW", {0u, 0u, 0u});
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented);
        o = invoke(r, "kernel32.dll", "WriteProfileStringW", {kUnmapped, 0u, 0u});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);
        o = invoke(r, "kernel32.dll", "LockFileEx", {0x1234u, 0u, 0u, 0u, 0u, ptr});
        CHECK(o.ret == 0u && o.err == kErrInvalidHandle);
        o = invoke(r, "kernel32.dll", "LockFileEx", {kFileKnown, 0u, 0u, 0u, 0u, ptr});
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented);
        o = invoke(r, "kernel32.dll", "LockFileEx", {kFileKnown, 0u, 0u, 0u, 0u, kUnmapped});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);

        // GetProfileStringW: the default string is cut to size - 1 units and NUL-terminated
        put_wide(r, wide, u"abcdef");
        o = invoke(r, "kernel32.dll", "GetProfileStringW", {0u, 0u, wide, out, 4u});
        CHECK(o.ret == 3u && get_wide(r, out, 8u) == u"abc");
        CHECK(invoke(r, "kernel32.dll", "GetProfileStringW", {0u, 0u, wide, out, 0u}).ret == 0u);
        o = invoke(r, "kernel32.dll", "GetProfileStringW", {0u, 0u, wide, kUnmapped, 4u});
        CHECK(o.ret == 0u && o.err == kErrNoAccess);

        // ---- shlwapi: PathCanonicalizeW ----
        auto canon = [&r, wide](const char16_t* in, const char16_t* want) {
            const uint32_t src_p = wide;
            put_wide(r, src_p, in);
            const uint32_t dst = buf(r, 600);
            const Outcome res = invoke(r, "shlwapi.dll", "PathCanonicalizeW", {dst, src_p});
            const bool same = res.ret == 1u && get_wide(r, dst, 300u) == std::u16string(want);
            CHECK(same);
            if (!same) std::printf("  canonicalize input mismatch\n");
        };
        canon(u"C:\\foo\\..\\bar", u"C:\\bar");
        canon(u"C:\\foo\\.\\bar", u"C:\\foo\\bar");
        canon(u"C:\\..\\foo", u"C:\\foo");
        canon(u"..\\foo", u"..\\foo");
        canon(u"C:\\foo\\", u"C:\\foo\\");
        canon(u"C:\\foo\\..\\", u"C:\\");
        canon(u"C:\\a\\.", u"C:\\a\\.");
        canon(u"C:", u"C:\\");
        canon(u"", u"\\");
        canon(u"foo\\..", u"\\");
        canon(u"C:\\a\\b\\..\\..\\..\\..", u"C:\\");
        canon(u"a\\.\\", u"a\\");
        canon(u"\\\\server\\share\\..", u"\\\\server");
        canon(u"\\\\server\\share", u"\\\\server\\share");
        canon(u"\\\\server\\share\\", u"\\\\server\\share\\");
        canon(u"C:..", u"C:..");
        canon(u"C:a\\..\\b", u"C:b");
        canon(u"x\\..\\y\\..\\z", u"z");
        canon(u"C:\\", u"C:\\");
        canon(u".", u".");
        canon(u"..", u"..");
        canon(u"a\\b\\.", u"a\\b\\.");
        canon(u"C:\\ab\\..\\..\\cd\\..\\ef", u"C:\\ef");
        put_wide(r, wide, u"C:\\x");
        o = invoke(r, "shlwapi.dll", "PathCanonicalizeW", {kUnmapped, wide});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);
        o = invoke(r, "shlwapi.dll", "PathCanonicalizeW", {out, kUnmapped});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);

        // ---- shlwapi: PathStripPathW moves the name to the front, and leaves a path with no name as it is ----
        auto strip = [&r, wide](const char16_t* in, const char16_t* want) {
            put_wide(r, wide, in);
            CHECK(invoke(r, "shlwapi.dll", "PathStripPathW", {wide}).ret == 0u);
            CHECK(get_wide(r, wide, 64u) == std::u16string(want));
        };
        strip(u"C:\\a\\b.txt", u"b.txt");
        strip(u"dir\\", u"dir\\");
        strip(u"C:file", u"file");
        strip(u"a/b", u"b");
        strip(u"\\\\server\\share", u"share");
        strip(u"foo", u"foo");
        strip(u"a:b", u"b");
        strip(u"C:\\", u"C:\\");
        CHECK(invoke(r, "shlwapi.dll", "PathStripPathW", {kUnmapped}).ret == 0u);
        r.mem.map(0x31000, 0x1000, PROT_R | PROT_W);
        put_wide(r, 0x31000, u"C:\\a\\b");
        r.mem.protect(0x31000, 0x1000, PROT_R);
        CHECK(invoke(r, "shlwapi.dll", "PathStripPathW", {0x31000u}).ret == 0u && get_wide(r, 0x31000, 16u) == u"C:\\a\\b");

        // ---- shlwapi: SHDeleteKey validates the subkey, then is not implemented ----
        CHECK(invoke(r, "shlwapi.dll", "SHDeleteKeyA", {0x80000001u, 0u}).ret == kErrInvalidParameter);
        CHECK(invoke(r, "shlwapi.dll", "SHDeleteKeyA", {0x80000001u, name}).ret == kErrCallNotImplemented);
        CHECK(invoke(r, "shlwapi.dll", "SHDeleteKeyW", {0x80000001u, 0u}).ret == kErrInvalidParameter);
        put_wide(r, wide, u"Software\\X");
        CHECK(invoke(r, "shlwapi.dll", "SHDeleteKeyW", {0x80000001u, wide}).ret == kErrCallNotImplemented);

        // ---- powrprof: scheme 0 is written to a writable PUINT ----
        r.mem.w32(out, 0xAAu);
        o = invoke(r, "powrprof.dll", "GetActivePwrScheme", {out});
        CHECK(o.ret == 1u && r.mem.r32(out) == 0u);
        o = invoke(r, "powrprof.dll", "GetActivePwrScheme", {0u});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);
        o = invoke(r, "powrprof.dll", "GetActivePwrScheme", {kUnmapped});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);

        // ---- dbghelp: SymGetLineFromAddr64 takes five dwords; UnDecorateSymbolName ----
        o = invoke(r, "dbghelp.dll", "SymGetLineFromAddr64", {0x1234u, 0x400000u, 0u, 0u, info});
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented);
        o = invoke(r, "dbghelp.dll", "SymGetLineFromAddr64", {0x1234u, 0x400000u, 0u, 0u, 0u});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);
        o = invoke(r, "dbghelp.dll", "SymGetLineFromAddr64", {0x1234u, 0x400000u, 0u, kUnmapped, info});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);
        put_ansi(r, out, "main");
        o = invoke(r, "dbghelp.dll", "UnDecorateSymbolName", {out, info, 16u, 0u});
        CHECK(o.ret == 4u && get_ansi(r, info) == "main");
        put_ansi(r, out, "?foo@@YAXXZ");
        o = invoke(r, "dbghelp.dll", "UnDecorateSymbolName", {out, info, 16u, 0u});
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented);
        put_ansi(r, out, "main");
        o = invoke(r, "dbghelp.dll", "UnDecorateSymbolName", {out, info, 4u, 0u});
        CHECK(o.ret == 0u && o.err == kErrInsufficientBuffer);
        o = invoke(r, "dbghelp.dll", "UnDecorateSymbolName", {0u, info, 16u, 0u});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);

        // ---- advapi32 ----
        o = invoke(r, "advapi32.dll", "RegisterEventSourceA", {0u, 0u});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);
        o = invoke(r, "advapi32.dll", "RegisterEventSourceA", {0u, name});
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented);
        o = invoke(r, "advapi32.dll", "ReportEventA", {0x1234u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u});
        CHECK(o.ret == 0u && o.err == kErrInvalidHandle);
        o = invoke(r, "advapi32.dll", "CryptVerifySignatureA", {0u, 0u, 0u, 0u, 0u, 0u});
        CHECK(o.ret == 0u && o.err == kNteBadHash);
        o = invoke(r, "advapi32.dll", "CryptVerifySignatureA", {5u, 0u, 0u, 0u, 0u, 0u});
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented);
        o = invoke(r, "advapi32.dll", "LookupPrivilegeValueA", {0u, name, info});
        CHECK(o.ret == 0u && o.err == kErrNoSuchPrivilege);  // "Hello" is not a privilege
        put_ansi(r, out, "SeShutdownPrivilege");
        r.mem.w32(info, 0xAAu);
        o = invoke(r, "advapi32.dll", "LookupPrivilegeValueA", {0u, out, info});
        CHECK(o.ret == 1u && r.mem.r32(info) == 19u && r.mem.r32(wave11::addr_add(info, 4u)) == 0u);
        put_ansi(r, out, "seshutdownprivilege");
        o = invoke(r, "advapi32.dll", "LookupPrivilegeValueA", {0u, out, info});
        CHECK(o.ret == 1u && r.mem.r32(info) == 19u);
        put_ansi(r, out, "SeNoSuchPrivilege");
        o = invoke(r, "advapi32.dll", "LookupPrivilegeValueA", {0u, out, info});
        CHECK(o.ret == 0u && o.err == kErrNoSuchPrivilege);
        put_ansi(r, out, "SeShutdownPrivilege");
        o = invoke(r, "advapi32.dll", "LookupPrivilegeValueA", {0u, 0u, info});
        CHECK(o.ret == 0u && o.err == kErrNoSuchPrivilege);
        put_ansi(r, ptr, "\\\\server");
        o = invoke(r, "advapi32.dll", "LookupPrivilegeValueA", {ptr, out, info});
        CHECK(o.ret == 0u && o.err == kErrRpcUnavailable);
        put_ansi(r, ptr, "");
        o = invoke(r, "advapi32.dll", "LookupPrivilegeValueA", {ptr, out, info});
        CHECK(o.ret == 1u && r.mem.r32(info) == 19u);
        o = invoke(r, "advapi32.dll", "LookupPrivilegeValueA", {0u, out, 0u});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);

        // ---- dnsapi: no record is answered; the result is cleared ----
        r.mem.w32(info, 0xAAu);
        o = invoke(r, "dnsapi.dll", "DnsQuery_A", {name, 1u, 0u, 0u, info, 0u});
        CHECK(o.ret == kErrCallNotImplemented && r.mem.r32(info) == 0u);
        o = invoke(r, "dnsapi.dll", "DnsQuery_A", {0u, 1u, 0u, 0u, info, 0u});
        CHECK(o.ret == kErrInvalidParameter);
        CHECK(invoke(r, "dnsapi.dll", "DnsFree", {kUnmapped, 0u}).ret == 0u);

        // ---- winhttp: the proxy configuration is cleared ----
        fill(r, ptr, 16u, 0xAAu);
        CHECK(invoke(r, "winhttp.dll", "WinHttpGetIEProxyConfigForCurrentUser", {ptr}).ret == 1u && all_bytes(r, ptr, 16u, 0u));
        o = invoke(r, "winhttp.dll", "WinHttpGetIEProxyConfigForCurrentUser", {kUnmapped});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);

        // ---- opengl32, msimg32, psapi, ws2_32 ----
        o = invoke(r, "opengl32.dll", "wglShareLists", {0u, 1u});
        CHECK(o.ret == 0u && o.err == kErrInvalidHandle);
        o = invoke(r, "opengl32.dll", "wglShareLists", {1u, 2u});
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented);
        const uint32_t blt_dst = kHdcMissing, blt_src = kHdcKnown;
        o = invoke(r, "msimg32.dll", "TransparentBlt", {blt_dst, 0u, 0u, 0u, 0u, blt_src, 0u, 0u, 0u, 0u, 0u});
        CHECK(o.ret == 0u && o.err == kErrInvalidHandle);
        o = invoke(r, "msimg32.dll", "TransparentBlt", {blt_src, 0u, 0u, 0u, 0u, blt_dst, 0u, 0u, 0u, 0u, 0u});
        CHECK(o.ret == 0u && o.err == kErrInvalidHandle);
        o = invoke(r, "msimg32.dll", "TransparentBlt", {blt_src, 0u, 0u, 0u, 0u, blt_src, 0u, 0u, 0u, 0u, 0u});
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented);
        o = invoke(r, "psapi.dll", "GetMappedFileNameW", {0u, 0u, 0u, 0u});
        CHECK(o.ret == 0u && o.err == kErrInvalidHandle);
        o = invoke(r, "psapi.dll", "GetMappedFileNameW", {1u, 0u, 0u, 0u});
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented);
        o = invoke(r, "ws2_32.dll", "WSASendDisconnect", {0x44u, 0u});
        CHECK(o.ret == kMinusOne && o.err == kErrCallNotImplemented);  // shutdown is not bound on this rig

        // ---- imm32: no IME context exists ----
        o = invoke(r, "imm32.dll", "ImmAssociateContextEx", {kWindow, 0u, 0u});
        CHECK(o.ret == 1u);
        o = invoke(r, "imm32.dll", "ImmAssociateContextEx", {kWindow, 0x1234u, 0u});
        CHECK(o.ret == 0u && o.err == kErrInvalidHandle);
        o = invoke(r, "imm32.dll", "ImmAssociateContextEx", {0x7777u, 0u, 0u});
        CHECK(o.ret == 0u && o.err == kErrInvalidWindow);
        o = invoke(r, "imm32.dll", "ImmAssociateContextEx", {kWindow, 0u, 0x100u});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);
        o = invoke(r, "imm32.dll", "ImmCreateContext", {});
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented);
        o = invoke(r, "imm32.dll", "ImmDestroyContext", {0x1234u});
        CHECK(o.ret == 0u && o.err == kErrInvalidHandle);

        // ---- comdlg32: the structure is checked, then the dialog is not implemented ----
        r.mem.w32(info, 36u);
        CHECK(invoke(r, "comdlg32.dll", "ChooseColorW", {info}).err == kErrCallNotImplemented);
        r.mem.w32(info, 35u);
        CHECK(invoke(r, "comdlg32.dll", "ChooseColorW", {info}).err == kErrInvalidParameter);
        CHECK(invoke(r, "comdlg32.dll", "ChooseColorW", {kUnmapped}).err == kErrInvalidParameter);
        r.mem.w32(info, 60u);
        CHECK(invoke(r, "comdlg32.dll", "ChooseFontW", {info}).err == kErrCallNotImplemented);
        r.mem.w32(info, 66u);
        CHECK(invoke(r, "comdlg32.dll", "PrintDlgW", {info}).err == kErrCallNotImplemented);
        r.mem.w32(info, 68u);
        CHECK(invoke(r, "comdlg32.dll", "PrintDlgW", {info}).err == kErrInvalidParameter);

        // ---- shell32: icons are not read; the tray and the enumerator are not modeled ----
        put_wide(r, wide, u"x.bin");
        r.mem.w32(out, 0xAAu);
        r.mem.w32(wave11::addr_add(out, 4u), 0xAAu);
        o = invoke(r, "shell32.dll", "ExtractIconExW", {wide, 0u, out, wave11::addr_add(out, 4u), 1u});
        CHECK(o.ret == kMinusOne && o.err == kErrCallNotImplemented && r.mem.r32(out) == 0u && r.mem.r32(wave11::addr_add(out, 4u)) == 0u);
        o = invoke(r, "shell32.dll", "ExtractIconExW", {kUnmapped, 0u, 0u, 0u, 1u});
        CHECK(o.ret == kMinusOne && o.err == kErrInvalidParameter);
        o = invoke(r, "shell32.dll", "Shell_NotifyIconA", {9u, info});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);
        o = invoke(r, "shell32.dll", "Shell_NotifyIconA", {0u, info});
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented);
        o = invoke(r, "shell32.dll", "Shell_NotifyIconA", {0u, kUnmapped});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);
        r.mem.w32(out, 0xAAu);
        CHECK(invoke(r, "shell32.dll", "SHCreateStdEnumFmtEtc", {0u, 0u, out}).ret == kHrNotImplemented && r.mem.r32(out) == 0u);
        CHECK(invoke(r, "shell32.dll", "SHCreateStdEnumFmtEtc", {0x2000u, info, out}).ret == kHrInvalidArg);
        CHECK(invoke(r, "shell32.dll", "SHCreateStdEnumFmtEtc", {0u, 0u, kUnmapped}).ret == kHrInvalidArg);
        CHECK(invoke(r, "shell32.dll", "SHCreateStdEnumFmtEtc", {1u, kUnmapped, out}).ret == kHrInvalidArg);

        // ---- winmm: no mixer device; a NULL details pointer is MMSYSERR_INVALPARAM ----
        CHECK(invoke(r, "winmm.dll", "mixerGetControlDetailsW", {0u, 0u, 0u}).ret == kMmsysInvalParam);
        CHECK(invoke(r, "winmm.dll", "mixerGetControlDetailsW", {0u, info, 0u}).ret == kMmsysNoDriver);
        CHECK(invoke(r, "winmm.dll", "mixerGetLineControlsW", {0u, 0u, 0u}).ret == kMmsysInvalParam);
        CHECK(invoke(r, "winmm.dll", "mixerGetLineControlsW", {0u, info, 0u}).ret == kMmsysNoDriver);
        CHECK(invoke(r, "winmm.dll", "mixerGetLineInfoW", {0u, 0u, 0u}).ret == kMmsysInvalParam);
        CHECK(invoke(r, "winmm.dll", "mixerGetLineInfoW", {0u, info, 0u}).ret == kMmsysNoDriver);

        // ---- ole32 ----
        CHECK(invoke(r, "ole32.dll", "CoLockObjectExternal", {0u, 1u, 0u}).ret == kHrInvalidArg);
        CHECK(invoke(r, "ole32.dll", "CoLockObjectExternal", {1u, 1u, 0u}).ret == kHrNotImplemented);
        CHECK(invoke(r, "ole32.dll", "RevokeDragDrop", {0x1234u}).ret == kHrDragInvalidHwnd);
        CHECK(invoke(r, "ole32.dll", "RevokeDragDrop", {kWindow}).ret == kHrDragNotRegistered);
        r.mem.w32(out, 0xAAu);
        CHECK(invoke(r, "ole32.dll", "DoDragDrop", {0u, 1u, 0u, out}).ret == kHrInvalidArg && r.mem.r32(out) == 0u);
        r.mem.w32(out, 0xAAu);
        CHECK(invoke(r, "ole32.dll", "DoDragDrop", {1u, 1u, 0u, out}).ret == kHrNotImplemented && r.mem.r32(out) == 0u);
        CHECK(invoke(r, "ole32.dll", "OleFlushClipboard", {}).ret == 0u);
        CHECK(invoke(r, "ole32.dll", "OleGetClipboard", {kUnmapped}).ret == kHrInvalidArg);
        r.mem.w32(out, 0xAAu);
        CHECK(invoke(r, "ole32.dll", "OleGetClipboard", {out}).ret == kHrNotImplemented && r.mem.r32(out) == 0u);
        CHECK(invoke(r, "ole32.dll", "OleRun", {0u}).ret == kHrInvalidArg);
        CHECK(invoke(r, "ole32.dll", "OleRun", {1u}).ret == kHrNotImplemented);
        CHECK(invoke(r, "ole32.dll", "OleSetClipboard", {1u}).ret == kHrNotImplemented);

        // ---- secur32: no package, no context, no credential handle ----
        fill(r, ptr, 8u, 0xAAu);
        CHECK(invoke(r, "secur32.dll", "AcquireCredentialsHandleA", {0u, name, 2u, 0u, 0u, 0u, 0u, ptr, 0u}).ret == kSecNotFound);
        CHECK(all_bytes(r, ptr, 8u, 0u));
        CHECK(invoke(r, "secur32.dll", "ApplyControlToken", {0u, 0u}).ret == kSecInvalidHandle);
        CHECK(invoke(r, "secur32.dll", "DecryptMessage", {0u, 0u, 0u, 0u}).ret == kSecInvalidHandle);
        CHECK(invoke(r, "secur32.dll", "DeleteSecurityContext", {0u}).ret == kSecInvalidHandle);
        CHECK(invoke(r, "secur32.dll", "EncryptMessage", {0u, 0u, 0u, 0u}).ret == kSecInvalidHandle);
        CHECK(invoke(r, "secur32.dll", "FreeContextBuffer", {0u}).ret == 0u);
        CHECK(invoke(r, "secur32.dll", "FreeContextBuffer", {ptr}).ret == kSecInvalidHandle);
        CHECK(invoke(r, "secur32.dll", "FreeCredentialsHandle", {0u}).ret == kSecInvalidHandle);

        // ---- wininet: no handle is ever issued; a NULL handle is invalid, any other cannot connect ----
        CHECK(invoke(r, "wininet.dll", "HttpOpenRequestW", {0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u}).err == kErrInvalidHandle);
        CHECK(invoke(r, "wininet.dll", "HttpOpenRequestW", {0x1234u, 0u, 0u, 0u, 0u, 0u, 0u, 0u}).err == kErrInternetCannotConnect);
        CHECK(invoke(r, "wininet.dll", "HttpQueryInfoW", {0u, 0u, 0u, 0u, 0u}).err == kErrInvalidHandle);
        CHECK(invoke(r, "wininet.dll", "HttpQueryInfoW", {0x1234u, 0u, 0u, 0u, 0u}).err == kErrInternetCannotConnect);
        CHECK(invoke(r, "wininet.dll", "HttpSendRequestW", {0u, 0u, 0u, 0u, 0u}).err == kErrInvalidHandle);
        CHECK(invoke(r, "wininet.dll", "HttpSendRequestW", {0x1234u, 0u, 0u, 0u, 0u}).err == kErrInternetCannotConnect);
        CHECK(invoke(r, "wininet.dll", "InternetConnectW", {0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u}).err == kErrInvalidHandle);
        CHECK(invoke(r, "wininet.dll", "InternetConnectW", {0x1234u, 0u, 0u, 0u, 0u, 0u, 0u, 0u}).err == kErrInternetCannotConnect);
        put_ansi(r, out, "http://example.invalid/");
        r.mem.w32(info, 0xAAu);
        o = invoke(r, "wininet.dll", "InternetGetCookieA", {out, 0u, 0u, info});
        CHECK(o.ret == 0u && o.err == kErrNoMoreItems && r.mem.r32(info) == 0u);
        o = invoke(r, "wininet.dll", "InternetGetCookieA", {out, 0u, 0u, kUnmapped});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);
        o = invoke(r, "wininet.dll", "InternetGetCookieA", {0u, 0u, 0u, info});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);
        CHECK(invoke(r, "wininet.dll", "InternetReadFileExA", {0x1234u, 0u, 0u, 0u}).err == kErrInvalidHandle);
        o = invoke(r, "wininet.dll", "InternetSetCookieA", {0u, 0u, 0u});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);
        o = invoke(r, "wininet.dll", "InternetSetCookieA", {out, 0u, 0u});
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented);
        o = invoke(r, "wininet.dll", "InternetSetOptionW", {0u, 0u, kUnmapped, 4u});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);
        o = invoke(r, "wininet.dll", "InternetSetOptionW", {0u, 0u, 0u, 0u});
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented);

        // ---- user32: menus and desktops do not exist ----
        CHECK(invoke(r, "user32.dll", "CheckMenuRadioItem", {0u, 0u, 0u, 0u, 0u}).err == kErrInvalidMenu);
        CHECK(invoke(r, "user32.dll", "DefMDIChildProcW", {0x1234u, 0u, 0u, 0u}).err == kErrInvalidWindow);
        CHECK(invoke(r, "user32.dll", "GetThreadDesktop", {1u}).err == kErrCallNotImplemented);
        CHECK(invoke(r, "user32.dll", "GetUserObjectInformationA", {0u, 0u, 0u, 0u, 0u}).err == kErrInvalidHandle);
        CHECK(invoke(r, "user32.dll", "SetMenuItemInfoA", {0u, 0u, 0u, 0u}).err == kErrInvalidMenu);
        CHECK(invoke(r, "user32.dll", "SetMenuItemInfoW", {0u, 0u, 0u, 0u}).err == kErrInvalidMenu);
        CHECK(invoke(r, "user32.dll", "OpenDesktopA", {0u, 0u, 0u, 0u}).err == kErrInvalidParameter);
        CHECK(invoke(r, "user32.dll", "OpenDesktopA", {name, 0u, 0u, 0u}).err == kErrCallNotImplemented);
        CHECK(invoke(r, "user32.dll", "EnumDesktopWindows", {0u, 0u, 0u}).err == kErrInvalidHandle);
        CHECK(invoke(r, "user32.dll", "CloseDesktop", {0x1234u}).err == kErrInvalidHandle);
        CHECK(invoke(r, "user32.dll", "FindWindowExW", {0x1234u, 0u, 0u, 0u}).err == kErrInvalidWindow);
        CHECK(invoke(r, "user32.dll", "FindWindowExW", {0u, kWindow, 0u, 0u}).err == kErrCallNotImplemented);
        CHECK(invoke(r, "user32.dll", "EnumClipboardFormats", {2u}).ret == 0u);
        CHECK(invoke(r, "user32.dll", "CloseWindow", {0x1234u}).err == kErrInvalidWindow);
        CHECK(invoke(r, "user32.dll", "ExitWindowsEx", {2u, 0u}).err == kErrCallNotImplemented);
        CHECK(invoke(r, "user32.dll", "WINNLSEnableIME", {kWindow, 1u}).err == kErrCallNotImplemented);

        // wvsprintfW reads its arguments from the va_list pointer; "n=%d s=%s" with 42 and "ab"
        put_wide(r, wide, u"n=%d s=%s");
        const uint32_t va = buf(r, 8), sarg = buf(r, 16);
        r.mem.w32(va, 42u);
        r.mem.w32(wave11::addr_add(va, 4u), sarg);
        put_wide(r, sarg, u"ab");
        o = invoke(r, "user32.dll", "wvsprintfW", {out, wide, va});
        CHECK(o.ret == 9u && get_wide(r, out, 32u) == u"n=42 s=ab");
        CHECK(invoke(r, "user32.dll", "wvsprintfW", {kUnmapped, wide, va}).ret == kMinusOne);

        // ---- user32 clipboard formats: registered names keep their id, and the copy is cut to count - 1 ----
        put_wide(r, wide, u"XboxProbe");
        const uint32_t fmt_id = invoke(r, "user32.dll", "RegisterClipboardFormatW", {wide}).ret;
        CHECK(fmt_id >= 0xC000u && fmt_id <= 0xFFFFu);
        put_wide(r, wide, u"XBOXPROBE");
        CHECK(invoke(r, "user32.dll", "RegisterClipboardFormatW", {wide}).ret == fmt_id);
        o = invoke(r, "user32.dll", "GetClipboardFormatNameW", {fmt_id, out, 64u});
        CHECK(o.ret == 9u && get_wide(r, out, 32u) == u"XboxProbe");
        CHECK(invoke(r, "user32.dll", "GetClipboardFormatNameW", {fmt_id, out, 4u}).ret == 3u);
        CHECK(get_wide(r, out, 8u) == u"Xbo");
        o = invoke(r, "user32.dll", "GetClipboardFormatNameW", {fmt_id, out, 1u});
        CHECK(o.ret == 0u && o.err == kErrInsufficientBuffer);
        o = invoke(r, "user32.dll", "GetClipboardFormatNameW", {fmt_id, out, 0u});
        CHECK(o.ret == 0u && o.err == kErrInsufficientBuffer);
        o = invoke(r, "user32.dll", "GetClipboardFormatNameW", {0xC7FEu, out, 8u});
        CHECK(o.ret == 0u && o.err == kErrInvalidHandle);
        o = invoke(r, "user32.dll", "GetClipboardFormatNameW", {2u, out, 8u});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);
        put_wide(r, wide, u"");
        o = invoke(r, "user32.dll", "RegisterClipboardFormatW", {wide});
        CHECK(o.ret == 0u && o.err == kErrInvalidName);
        o = invoke(r, "user32.dll", "RegisterClipboardFormatW", {0u});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);
        std::u16string long_name(299, u'y');
        put_wide(r, wide, long_name.c_str());
        o = invoke(r, "user32.dll", "RegisterClipboardFormatW", {wide});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);
    }

    // ---- advapi32 privilege table: 35 names whose LUIDs are 2..36, each used once; SeSyncAgentPrivilege is 26 ----
    {
        Rig r;
        register_wave12_routes(r.guest);
        uint32_t seen[37] = {};
        for (const wave12::Privilege& p : wave12::kPrivileges) {
            CHECK(p.luid >= 2u && p.luid <= 36u);
            if (p.luid >= 2u && p.luid <= 36u) CHECK(seen[p.luid]++ == 0u);
        }
        CHECK(sizeof wave12::kPrivileges / sizeof wave12::kPrivileges[0] == 35u);
        const uint32_t name = buf(r, 64), luid = buf(r, 16);
        put_ansi(r, name, "SeSyncAgentPrivilege");
        Outcome o = invoke(r, "advapi32.dll", "LookupPrivilegeValueA", {0u, name, luid});
        CHECK(o.ret == 1u && r.mem.r32(luid) == 26u && r.mem.r32(wave11::addr_add(luid, 4u)) == 0u);
        put_ansi(r, name, "SeUnsolicitedInputPrivilege");
        o = invoke(r, "advapi32.dll", "LookupPrivilegeValueA", {0u, name, luid});
        CHECK(o.ret == 0u && o.err == kErrNoSuchPrivilege);
    }

    // ---- forwarding: bound targets receive the arguments, and their results are the route's results ----
    {
        Rig r;
        stub(r, "x3daudio1_7.dll", "X3DAudioInitialize", 3, 0x77u, Conv::Cdecl);
        stub(r, "x3daudio1_7.dll", "X3DAudioCalculate", 5, 0u, Conv::Cdecl);
        stub(r, "kernel32.dll", "CopyFileW", 3, 1u);
        stub(r, "kernel32.dll", "ExitProcess", 1, 0u);
        stub(r, "kernel32.dll", "SetFilePointer", 4, 0x55u);
        stub(r, "kernel32.dll", "CreateFileA", 7, 0x66u);
        stub(r, "ws2_32.dll", "shutdown", 2, 0u);
        stub(r, "user32.dll", "DefWindowProcW", 4, 0x88u);
        stub(r, "user32.dll", "ShowWindow", 2, 1u);
        stub(r, "user32.dll", "FindWindowW", 2, 0x99u);
        register_wave12_routes(r.guest);
        r.guest.host.window_handles[kWindow] = 1u;
        r.guest.file_handles[kFileKnown] = 0x1234u;
        const uint32_t name = buf(r, 64), buf16 = buf(r, 64), tmp = buf(r, 16);
        put_ansi(r, name, "f.bin");
        Outcome o{};

        // x3daudio: the instance must be writable, then the call goes to x3daudio1_7 with the same dwords
        o = invoke(r, "x3daudio1_6.dll", "X3DAudioInitialize", {1u, 0x3f800000u, tmp});
        CHECK(o.ret == 0x77u && args_of("x3daudio1_7.dll", "X3DAudioInitialize") == (std::vector<uint32_t>{1u, 0x3f800000u, tmp}));
        o = invoke(r, "x3daudio1_6.dll", "X3DAudioInitialize", {1u, 0x3f800000u, kUnmapped});
        CHECK(o.ret == kHrInvalidArg && calls("x3daudio1_7.dll", "X3DAudioInitialize") == 1u);
        o = invoke(r, "x3daudio1_2.dll", "_X3DAudioInitialize@12", {2u, 0x3f800000u, tmp});
        CHECK(o.ret == 0x77u && calls("x3daudio1_7.dll", "X3DAudioInitialize") == 2u);
        o = invoke(r, "x3daudio1_6.dll", "X3DAudioCalculate", {0x10u, 0x20u, 0x30u, 4u, 0x50u});
        CHECK(calls("x3daudio1_7.dll", "X3DAudioCalculate") == 1u && args_of("x3daudio1_7.dll", "X3DAudioCalculate") ==
              (std::vector<uint32_t>{0x10u, 0x20u, 0x30u, 4u, 0x50u}));
        invoke(r, "x3daudio1_2.dll", "_X3DAudioCalculate@20", {0x11u, 0x21u, 0x31u, 5u, 0x51u});
        CHECK(calls("x3daudio1_7.dll", "X3DAudioCalculate") == 2u);

        // CopyFileExW: a plain call with FAIL_IF_EXISTS forwards to CopyFileW with the flag as the third argument
        o = invoke(r, "kernel32.dll", "CopyFileExW", {name, name, 0u, 0u, 0u, 1u});
        CHECK(o.ret == 1u && args_of("kernel32.dll", "CopyFileW") == (std::vector<uint32_t>{name, name, 1u}));
        o = invoke(r, "kernel32.dll", "CopyFileExW", {name, name, 0x1234u, 0u, 0u, 0u});
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented && calls("kernel32.dll", "CopyFileW") == 1u);

        // FatalAppExitW ends the process through ExitProcess(1)
        invoke(r, "kernel32.dll", "FatalAppExitW", {0u, name});
        CHECK(calls("kernel32.dll", "ExitProcess") == 1u && args_of("kernel32.dll", "ExitProcess") == std::vector<uint32_t>{1u});

        // _llseek forwards to SetFilePointer with a NULL high word; an origin past 2 is refused
        o = invoke(r, "kernel32.dll", "_llseek", {kFileKnown, 0x10u, 1u});
        CHECK(o.ret == 0x55u && args_of("kernel32.dll", "SetFilePointer") == (std::vector<uint32_t>{kFileKnown, 0x10u, 0u, 1u}));
        o = invoke(r, "kernel32.dll", "_llseek", {kFileKnown, 0x10u, 3u});
        CHECK(o.ret == kMinusOne && o.err == kErrInvalidParameter && calls("kernel32.dll", "SetFilePointer") == 1u);

        // _lopen maps the OF_ mode to CreateFileA's access and opens only an existing file
        const uint32_t read_access = 0x80000000u, write_access = 0x40000000u, both = 0xC0000000u;
        o = invoke(r, "kernel32.dll", "_lopen", {name, 0u});
        CHECK(o.ret == 0x66u && args_of("kernel32.dll", "CreateFileA") ==
              (std::vector<uint32_t>{name, read_access, 3u, 0u, 3u, 0x80u, 0u}));
        invoke(r, "kernel32.dll", "_lopen", {name, 1u});
        CHECK(args_of("kernel32.dll", "CreateFileA")[1] == write_access);
        invoke(r, "kernel32.dll", "_lopen", {name, 2u});
        CHECK(args_of("kernel32.dll", "CreateFileA")[1] == both);
        o = invoke(r, "kernel32.dll", "_lopen", {name, 3u});
        CHECK(o.ret == kMinusOne && o.err == kErrInvalidParameter);
        o = invoke(r, "kernel32.dll", "_lopen", {name, 0x100u});
        CHECK(o.ret == kMinusOne && o.err == kErrInvalidParameter);
        o = invoke(r, "kernel32.dll", "_lopen", {kUnmapped, 0u});
        CHECK(o.ret == kMinusOne && o.err == kErrInvalidParameter);
        CHECK(calls("kernel32.dll", "CreateFileA") == 3u);

        // _lread and _lwrite take the byte count from the dword that ReadFile and WriteFile fill in
        Memory* mem = &r.mem;
        r.reg.add("kernel32.dll", "ReadFile", Conv::Stdcall, 5, [mem](Cpu& c) -> uint32_t {
            if (c.arg(0u) == 0x9999u) return 0u;
            mem->w32(c.arg(3u), c.arg(2u));
            return 1u;
        });
        r.reg.add("kernel32.dll", "WriteFile", Conv::Stdcall, 5, [mem](Cpu& c) -> uint32_t {
            if (c.arg(0u) == 0x9999u) return 0u;
            mem->w32(c.arg(3u), c.arg(2u));
            return 1u;
        });
        o = invoke(r, "kernel32.dll", "_lread", {kFileKnown, buf16, 5u});
        CHECK(o.ret == 5u);
        o = invoke(r, "kernel32.dll", "_lread", {kFileKnown, buf16, 0u});
        CHECK(o.ret == 0u);
        o = invoke(r, "kernel32.dll", "_lread", {kFileKnown, kUnmapped, 5u});
        CHECK(o.ret == kMinusOne && o.err == kErrInvalidParameter);
        o = invoke(r, "kernel32.dll", "_lread", {0x9999u, buf16, 4u});
        CHECK(o.ret == kMinusOne);
        o = invoke(r, "kernel32.dll", "_lwrite", {kFileKnown, buf16, 4u});
        CHECK(o.ret == 4u);
        o = invoke(r, "kernel32.dll", "_lwrite", {kFileKnown, kUnmapped, 4u});
        CHECK(o.ret == kMinusOne && o.err == kErrInvalidParameter);
        o = invoke(r, "kernel32.dll", "_lwrite", {0x9999u, buf16, 4u});
        CHECK(o.ret == kMinusOne);

        // WSASendDisconnect forwards to shutdown with SD_SEND, and the buffer is not read
        o = invoke(r, "ws2_32.dll", "WSASendDisconnect", {0x44u, 0u});
        CHECK(o.ret == 0u && args_of("ws2_32.dll", "shutdown") == (std::vector<uint32_t>{0x44u, 1u}));

        // DefMDIChildProcW forwards a known window to DefWindowProcW; CloseWindow minimizes it through ShowWindow
        o = invoke(r, "user32.dll", "DefMDIChildProcW", {kWindow, 0x10u, 1u, 2u});
        CHECK(o.ret == 0x88u && args_of("user32.dll", "DefWindowProcW") == (std::vector<uint32_t>{kWindow, 0x10u, 1u, 2u}));
        o = invoke(r, "user32.dll", "CloseWindow", {kWindow});
        CHECK(o.ret == 1u && args_of("user32.dll", "ShowWindow") == (std::vector<uint32_t>{kWindow, 6u}));

        // FindWindowExW with no parent and no child is a FindWindowW search
        put_wide(r, buf16, u"cls");
        o = invoke(r, "user32.dll", "FindWindowExW", {0u, 0u, buf16, 0u});
        CHECK(o.ret == 0x99u && args_of("user32.dll", "FindWindowW") == (std::vector<uint32_t>{buf16, 0u}));
    }

    std::printf("x86-wave12-routes: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
