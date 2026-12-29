// SPDX-License-Identifier: GPL-3.0-or-later
// Offline contract test for x86_wave15_routes.h. Guest::register_all() binds all 142 names with their slot counts and calling
// convention, and calling register_wave15_routes() again adds nothing. Each route runs with a sentinel just past its
// arguments and is checked against its result, its last error, the stack pointer and the guest memory it writes. Window, DC and menu
// state is the Guest's own, so no host window, device context, file or registry key is touched.
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include "../host/x86/x86_wave15_routes.h"
using namespace x86;

static int checks, failures;
#define CHECK(value) do { ++checks; if (!(value)) { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #value); } } while (0)

struct Expected { const char* dll; const char* name; unsigned argc; };
// Independent copy of the names and dword counts, from the Wine 10.0 spec files. Every name is stdcall.
static const Expected expected[] = {
    {"advapi32.dll", "EqualSid", 2}, {"advapi32.dll", "CloseTrace", 2}, {"advapi32.dll", "ControlTraceW", 5},
    {"advapi32.dll", "ConvertSidToStringSidW", 2}, {"advapi32.dll", "ConvertStringSidToSidW", 2},
    {"advapi32.dll", "CreateProcessAsUserW", 11}, {"advapi32.dll", "CreateRestrictedToken", 9},
    {"advapi32.dll", "CreateWellKnownSid", 4}, {"advapi32.dll", "CryptGenKey", 4}, {"advapi32.dll", "DuplicateTokenEx", 6},
    {"advapi32.dll", "GetSecurityInfo", 8}, {"advapi32.dll", "GetTraceEnableFlags", 2}, {"advapi32.dll", "GetTraceEnableLevel", 2},
    {"advapi32.dll", "GetTraceLoggerHandle", 1}, {"advapi32.dll", "OpenTraceW", 1}, {"advapi32.dll", "ProcessTrace", 4},
    {"advapi32.dll", "RegDisablePredefinedCache", 0}, {"advapi32.dll", "RegisterTraceGuidsW", 8}, {"advapi32.dll", "RevertToSelf", 0},
    {"advapi32.dll", "SetSecurityInfo", 7}, {"advapi32.dll", "SetThreadToken", 2}, {"advapi32.dll", "SetTokenInformation", 4},
    {"advapi32.dll", "StartTraceW", 3}, {"advapi32.dll", "TraceEvent", 3}, {"advapi32.dll", "UnregisterTraceGuids", 2},
    {"comdlg32.dll", "PrintDlgExW", 1},
    {"crypt32.dll", "CertCompareCertificateName", 3}, {"crypt32.dll", "CertRDNValueToStrW", 4},
    {"crypt32.dll", "CryptDecodeObjectEx", 8}, {"crypt32.dll", "CryptFindOIDInfo", 3},
    {"crypt32.dll", "CertAddEncodedCertificateToStore", 6}, {"crypt32.dll", "CertAddSerializedElementToStore", 8},
    {"crypt32.dll", "CertFindExtension", 3}, {"crypt32.dll", "CertGetPublicKeyLength", 2},
    {"crypt32.dll", "CertSetCertificateContextProperty", 4}, {"crypt32.dll", "CertVerifyCertificateChainPolicy", 4},
    {"crypt32.dll", "CryptAcquireCertificatePrivateKey", 6}, {"crypt32.dll", "CryptExportPublicKeyInfoEx", 8},
    {"crypt32.dll", "CryptHashCertificate", 7}, {"crypt32.dll", "CryptSignAndEncodeCertificate", 9},
    {"dhcpcsvc.dll", "DhcpCApiInitialize", 1}, {"dhcpcsvc.dll", "DhcpRequestParams", 11},
    {"gdi32.dll", "GetWorldTransform", 2}, {"gdi32.dll", "SetGraphicsMode", 2}, {"gdi32.dll", "SetWorldTransform", 2},
    {"gdi32.dll", "StartDocW", 2}, {"gdi32.dll", "StrokePath", 1}, {"gdi32.dll", "CancelDC", 1},
    {"gdi32.dll", "CloseEnhMetaFile", 1}, {"gdi32.dll", "CreateEnhMetaFileW", 4}, {"gdi32.dll", "DeleteEnhMetaFile", 1},
    {"gdi32.dll", "EnumEnhMetaFile", 5}, {"gdi32.dll", "GdiComment", 3}, {"gdi32.dll", "GetEnhMetaFileBits", 3},
    {"gdi32.dll", "GetEnhMetaFileHeader", 3}, {"gdi32.dll", "GetEnhMetaFileW", 1}, {"gdi32.dll", "GetFontUnicodeRanges", 2},
    {"gdi32.dll", "GetICMProfileW", 3}, {"gdi32.dll", "GetTextExtentPointI", 4}, {"gdi32.dll", "GetTextFaceW", 3},
    {"gdi32.dll", "ModifyWorldTransform", 3}, {"gdi32.dll", "PathToRegion", 1}, {"gdi32.dll", "PlayEnhMetaFile", 3},
    {"gdi32.dll", "PlayEnhMetaFileRecord", 4}, {"gdi32.dll", "PolyBezier", 3}, {"gdi32.dll", "SetEnhMetaFileBits", 2},
    {"gdi32.dll", "SetMiterLimit", 3}, {"gdi32.dll", "StrokeAndFillPath", 1},
    {"imm32.dll", "ImmDisableTextFrameService", 1}, {"imm32.dll", "ImmGetIMEFileNameW", 3}, {"imm32.dll", "ImmSetCandidateWindow", 2},
    {"iphlpapi.dll", "CancelIPChangeNotify", 1}, {"iphlpapi.dll", "NotifyAddrChange", 2},
    {"kernel32.dll", "CreateRemoteThread", 7}, {"kernel32.dll", "DefineDosDeviceW", 3},
    {"kernel32.dll", "FillConsoleOutputCharacterW", 5}, {"kernel32.dll", "GetComputerNameExW", 3},
    {"kernel32.dll", "GetNamedPipeInfo", 5}, {"kernel32.dll", "QueryDosDeviceW", 3},
    {"kernel32.dll", "QueryInformationJobObject", 5}, {"kernel32.dll", "QueueUserWorkItem", 3},
    {"kernel32.dll", "RtlCaptureContext", 1}, {"kernel32.dll", "TerminateJobObject", 2}, {"kernel32.dll", "VirtualAllocEx", 5},
    {"kernel32.dll", "VirtualFreeEx", 4}, {"kernel32.dll", "VirtualProtectEx", 5}, {"kernel32.dll", "WriteConsoleInputW", 4},
    {"kernel32.dll", "WriteProcessMemory", 5}, {"kernel32.dll", "FindFirstVolumeW", 2}, {"kernel32.dll", "FindNextVolumeW", 3},
    {"kernel32.dll", "FindVolumeClose", 1},
    {"secur32.dll", "AcquireCredentialsHandleW", 9}, {"secur32.dll", "CompleteAuthToken", 2},
    {"secur32.dll", "InitializeSecurityContextA", 12}, {"secur32.dll", "InitializeSecurityContextW", 12},
    {"secur32.dll", "QuerySecurityPackageInfoW", 2},
    {"setupapi.dll", "SetupDiBuildDriverInfoList", 3}, {"setupapi.dll", "SetupDiDestroyDriverInfoList", 3},
    {"setupapi.dll", "SetupDiEnumDriverInfoW", 5}, {"setupapi.dll", "SetupDiGetClassDevsW", 4},
    {"setupapi.dll", "SetupDiGetDeviceInstallParamsW", 3}, {"setupapi.dll", "SetupDiSetDeviceInstallParamsW", 3},
    {"urlmon.dll", "CoInternetCreateSecurityManager", 3},
    {"user32.dll", "DrawStateA", 10}, {"user32.dll", "UpdateLayeredWindow", 9}, {"user32.dll", "SetLayeredWindowAttributes", 4},
    {"user32.dll", "SubtractRect", 3}, {"user32.dll", "IsMenu", 1}, {"user32.dll", "IsCharLowerA", 1},
    {"user32.dll", "EnableScrollBar", 3}, {"user32.dll", "GetClipboardFormatNameA", 3}, {"user32.dll", "GetWindowRgn", 2},
    {"user32.dll", "InsertMenuItemW", 4}, {"user32.dll", "NotifyWinEvent", 4},
    {"usp10.dll", "ScriptCPtoX", 9}, {"usp10.dll", "ScriptFreeCache", 1}, {"usp10.dll", "ScriptGetFontProperties", 3},
    {"usp10.dll", "ScriptItemize", 7}, {"usp10.dll", "ScriptLayout", 4}, {"usp10.dll", "ScriptPlace", 9},
    {"usp10.dll", "ScriptShape", 10}, {"usp10.dll", "ScriptStringAnalyse", 13}, {"usp10.dll", "ScriptStringFree", 1},
    {"usp10.dll", "ScriptStringOut", 8}, {"usp10.dll", "ScriptXtoCP", 9},
    {"usp10.dll", "ScriptApplyDigitSubstitution", 3}, {"usp10.dll", "ScriptBreak", 4}, {"usp10.dll", "ScriptGetProperties", 2},
    {"usp10.dll", "ScriptJustify", 6}, {"usp10.dll", "ScriptRecordDigitSubstitution", 2}, {"usp10.dll", "ScriptStringCPtoX", 4},
    {"usp10.dll", "ScriptString_pSize", 1}, {"usp10.dll", "ScriptTextOut", 14},
    {"winmm.dll", "midiInGetDevCapsW", 3}, {"winmm.dll", "midiOutGetDevCapsW", 3},
    {"winspool.drv", "EnumPrintersW", 7}, {"winspool.drv", "GetPrinterDriverW", 6},
    {"ws2_32.dll", "WSADuplicateSocketW", 3}, {"ws2_32.dll", "WSALookupServiceBeginW", 3}, {"ws2_32.dll", "WSALookupServiceEnd", 1},
    {"ws2_32.dll", "WSALookupServiceNextW", 4}, {"ws2_32.dll", "WSCEnumProtocols", 4},
};
static_assert(sizeof expected / sizeof expected[0] == 142, "142 route names: the export set");

// Guest addresses. The stack sits at kStack. 0x1000 to 0x31000 is mapped read, write and execute.
constexpr uint32_t kStack = 0x2f000u;
constexpr uint32_t kSentinel = 0xdeadbeefu;
constexpr uint32_t kUnmapped = 0x40000000u;
constexpr uint32_t kWrap = 0xFFFFFFF0u;
constexpr uint32_t kReadOnly = 0x50000u;
constexpr uint32_t kHdcKnown = 0x1234u, kHdcOther = 0x1235u, kHdcMissing = 0x9999u;
constexpr uint32_t kWindowKnown = 0x2222u, kWindowMissing = 0x9999u, kMenuKnown = 0x12340000u;
constexpr uint32_t kErrInvalidHandle = 6u, kErrNoMoreFiles = 18u, kErrInvalidParameter = 87u, kErrNotEnoughMemory = 8u;
constexpr uint32_t kErrCallNotImplemented = 120u, kErrInvalidWindow = 1400u, kErrInvalidMenu = 1401u, kWsaOpNotSupported = 10045u;
constexpr uint32_t kHrNotImplemented = 0x80004001u, kHrInvalidArg = 0x80070057u, kSecUnsupported = 0x80090302u;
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

// Calls dll!name with the dwords `args`, which must be the route's slot count. The dword just past the arguments must survive, and
// the stack pointer must be where it was.
// `last_error` is the Win32 last error the call starts with, so a route that leaves it alone keeps that value.
static Outcome invoke(Rig& r, const char* dll, const char* name, const std::vector<uint32_t>& args, uint32_t last_error = 0u) {
    auto it = r.reg.map.find({std::string(dll), Registry::key_sym(name)});
    CHECK(it != r.reg.map.end());
    if (it == r.reg.map.end()) return Outcome{0u, 0u};
    CHECK(args.size() == it->second.argc);
    const uint32_t esp = r.cpu.reg[ESP];
    for (uint32_t i = 0; i < args.size(); ++i) r.mem.w32(esp + 4u + 4u * i, args[i]);
    r.mem.w32(esp + 4u + 4u * static_cast<uint32_t>(args.size()), kSentinel);
    r.mem.w32(r.cpu.fs_base + 0x34u, last_error);
    const uint32_t ret = it->second.fn(r.cpu);
    CHECK(r.mem.r32(esp + 4u + 4u * static_cast<uint32_t>(args.size())) == kSentinel);
    CHECK(r.cpu.reg[ESP] == esp);
    return Outcome{ret, r.mem.r32(r.cpu.fs_base + 0x34u)};
}

static void fill(Rig& r, uint32_t p, uint32_t n, uint8_t byte) {
    const std::vector<uint8_t> data(n, byte);
    r.mem.write_bytes(p, data.data(), n);
}

static uint32_t buf(Rig& r, uint32_t bytes) {
    const uint32_t p = r.guest.heap.alloc(bytes);
    fill(r, p, bytes, 0u);
    return p;
}

static std::vector<uint32_t> zeros(size_t n) { return std::vector<uint32_t>(n, 0u); }

// `n` zero dwords with `value` in slot `slot`.
static std::vector<uint32_t> make_args(size_t n, size_t slot, uint32_t value) {
    std::vector<uint32_t> args = zeros(n);
    args[slot] = value;
    return args;
}

static uint32_t fbits(float f) {
    uint32_t bits = 0u;
    std::memcpy(&bits, &f, sizeof bits);
    return bits;
}

// A read-only page at kReadOnly, filled with 0xAA.
static void map_read_only(Rig& r) {
    r.mem.map(kReadOnly, 0x1000u, PROT_R | PROT_W);
    fill(r, kReadOnly, 0x1000u, 0xAAu);
    r.mem.protect(kReadOnly, 0x1000u, PROT_R);
}

// The table: every name is bound with its slot count and convention.
static void check_table(Registry& reg, const char* label) {
    for (const Expected& e : expected) {
        auto it = reg.map.find({std::string(e.dll), Registry::key_sym(e.name)});
        if (it == reg.map.end()) {
            ++failures;
            std::printf("FAIL %s: %s!%s is not bound\n", label, e.dll, e.name);
            continue;
        }
        ++checks;
        if (it->second.argc != e.argc || it->second.conv != Conv::Stdcall) {
            ++failures;
            std::printf("FAIL %s: %s!%s argc %u\n", label, e.dll, e.name, it->second.argc);
        }
    }
}

// A route, its arguments and the result it must give.
struct Case { const char* dll; const char* name; std::vector<uint32_t> args; uint32_t ret; uint32_t err; };

static void run_cases(Rig& r, const std::vector<Case>& cases) {
    for (const Case& k : cases) {
        const Outcome o = invoke(r, k.dll, k.name, k.args);
        ++checks;
        if (o.ret != k.ret || o.err != k.err) {
            ++failures;
            std::printf("FAIL %s!%s: ret %u err %u, want ret %u err %u\n", k.dll, k.name, o.ret, o.err, k.ret, k.err);
        }
    }
}

// A route that writes through one output pointer: the pointer's bytes are cleared, and the result is checked.
struct OutCase { const char* dll; const char* name; unsigned argc; unsigned slot; uint32_t bytes; uint32_t ret; uint32_t err; };

static void run_out_cases(Rig& r, const std::vector<OutCase>& cases) {
    for (const OutCase& k : cases) {
        const uint32_t out = buf(r, k.bytes);
        fill(r, out, k.bytes, 0xAAu);
        const Outcome o = invoke(r, k.dll, k.name, make_args(k.argc, k.slot, out));
        bool cleared = true;
        for (uint32_t i = 0; i < k.bytes; ++i) cleared = cleared && r.mem.r8(out + i) == 0u;
        ++checks;
        if (!cleared || o.ret != k.ret || o.err != k.err) {
            ++failures;
            std::printf("FAIL %s!%s: cleared %d ret %u err %u, want ret %u err %u\n", k.dll, k.name, cleared ? 1 : 0, o.ret, o.err, k.ret, k.err);
        }
    }
}

static void put_xform(Rig& r, uint32_t p, const float* m) {
    for (uint32_t i = 0; i < 6; ++i) r.mem.w32(p + 4u * i, fbits(m[i]));
}

static bool xform_is(Rig& r, uint32_t p, const float* m) {
    for (uint32_t i = 0; i < 6; ++i) {
        if (r.mem.r32(p + 4u * i) != fbits(m[i])) return false;
    }
    return true;
}

static uint32_t rect_at(Rig& r, int32_t l, int32_t t, int32_t rr, int32_t b) {
    const uint32_t p = buf(r, 16u);
    r.mem.w32(p, static_cast<uint32_t>(l));
    r.mem.w32(p + 4u, static_cast<uint32_t>(t));
    r.mem.w32(p + 8u, static_cast<uint32_t>(rr));
    r.mem.w32(p + 12u, static_cast<uint32_t>(b));
    return p;
}

static bool rect_is(Rig& r, uint32_t p, int32_t l, int32_t t, int32_t rr, int32_t b) {
    return static_cast<int32_t>(r.mem.r32(p)) == l && static_cast<int32_t>(r.mem.r32(p + 4u)) == t &&
           static_cast<int32_t>(r.mem.r32(p + 8u)) == rr && static_cast<int32_t>(r.mem.r32(p + 12u)) == b;
}

static Outcome subtract(Rig& r, uint32_t dest, uint32_t first, uint32_t second) {
    return invoke(r, "user32.dll", "SubtractRect", {dest, first, second});
}

// A SID with `count` subauthorities, starting at `first`, on the guest heap.
static uint32_t make_sid(Rig& r, uint8_t revision, uint8_t count, uint32_t first) {
    const uint32_t p = buf(r, 8u + 4u * count);
    r.mem.w8(p, revision);
    r.mem.w8(p + 1u, count);
    r.mem.w8(p + 7u, 5u);
    for (uint32_t i = 0; i < count; ++i) r.mem.w32(p + 8u + 4u * i, first + i);
    return p;
}

int main() {
    // ---- register_all already binds all 142 names, and a second register_wave15_routes call adds nothing ----
    {
        Rig r;
        r.guest.register_all();
        const size_t before = r.reg.map.size();
        check_table(r.reg, "register_all");
        register_wave15_routes(r.guest);
        CHECK(r.reg.map.size() == before);
    }

    // ---- a blank registry gets all 142 names, and a second call adds nothing ----
    {
        Rig r;
        register_wave15_routes(r.guest);
        CHECK(r.reg.map.size() == 142u);
        check_table(r.reg, "blank");
        register_wave15_routes(r.guest);
        CHECK(r.reg.map.size() == 142u);
    }

    // ---- a route bound before the call is kept, and the other 141 are added ----
    {
        Rig r;
        r.reg.add("user32.dll", "SubtractRect", Conv::Stdcall, 3u, [](Cpu&) -> uint32_t { return 77u; });
        register_wave15_routes(r.guest);
        CHECK(r.reg.map.size() == 142u);
        check_table(r.reg, "pre-bound");
        CHECK(invoke(r, "user32.dll", "SubtractRect", zeros(3)).ret == 77u);
    }

    // ---- fixed results with no last error: the values the host answers with ----
    {
        Rig r;
        register_wave15_routes(r.guest);
        run_cases(r, {
            {"advapi32.dll", "RevertToSelf", {}, 1u, 0u},
            {"advapi32.dll", "RegDisablePredefinedCache", {}, 0u, 0u},
            {"advapi32.dll", "GetTraceEnableFlags", zeros(2), 0u, 0u},
            {"advapi32.dll", "GetTraceEnableLevel", zeros(2), 0u, 0u},
            {"imm32.dll", "ImmDisableTextFrameService", zeros(1), 1u, 0u},
            {"user32.dll", "NotifyWinEvent", zeros(4), 0u, 0u},
            {"winmm.dll", "midiInGetDevCapsW", zeros(3), 2u, 0u},
            {"winmm.dll", "midiOutGetDevCapsW", zeros(3), 2u, 0u},
            {"comdlg32.dll", "PrintDlgExW", zeros(1), kHrNotImplemented, 0u},
            {"urlmon.dll", "CoInternetCreateSecurityManager", zeros(3), kHrNotImplemented, 0u},
            {"secur32.dll", "CompleteAuthToken", zeros(2), kSecUnsupported, 0u},
            {"usp10.dll", "ScriptFreeCache", zeros(1), kHrNotImplemented, 0u},
            {"usp10.dll", "ScriptItemize", zeros(7), kHrNotImplemented, 0u},
            {"usp10.dll", "ScriptLayout", zeros(4), kHrNotImplemented, 0u},
            {"usp10.dll", "ScriptPlace", zeros(9), kHrNotImplemented, 0u},
            {"usp10.dll", "ScriptShape", zeros(10), kHrNotImplemented, 0u},
            {"usp10.dll", "ScriptCPtoX", zeros(9), kHrNotImplemented, 0u},
            {"usp10.dll", "ScriptStringFree", zeros(1), kHrNotImplemented, 0u},
            {"usp10.dll", "ScriptStringOut", zeros(8), kHrNotImplemented, 0u},
            {"usp10.dll", "ScriptXtoCP", zeros(9), kHrNotImplemented, 0u},
        });
    }

    // ---- fail-closed routes that return their code without a last error ----
    {
        Rig r;
        register_wave15_routes(r.guest);
        run_cases(r, {
            {"advapi32.dll", "CloseTrace", zeros(2), kErrCallNotImplemented, 0u},
            {"advapi32.dll", "ControlTraceW", zeros(5), kErrCallNotImplemented, 0u},
            {"advapi32.dll", "ProcessTrace", zeros(4), kErrCallNotImplemented, 0u},
            {"advapi32.dll", "TraceEvent", zeros(3), kErrCallNotImplemented, 0u},
            {"advapi32.dll", "UnregisterTraceGuids", zeros(2), kErrCallNotImplemented, 0u},
            {"advapi32.dll", "SetSecurityInfo", zeros(7), kErrCallNotImplemented, 0u},
            {"advapi32.dll", "GetSecurityInfo", zeros(8), kErrCallNotImplemented, 0u},
            {"advapi32.dll", "RegisterTraceGuidsW", zeros(8), kErrCallNotImplemented, 0u},
            {"advapi32.dll", "StartTraceW", zeros(3), kErrCallNotImplemented, 0u},
            {"dhcpcsvc.dll", "DhcpCApiInitialize", zeros(1), kErrCallNotImplemented, 0u},
            {"dhcpcsvc.dll", "DhcpRequestParams", zeros(11), kErrCallNotImplemented, 0u},
            {"iphlpapi.dll", "NotifyAddrChange", zeros(2), kErrCallNotImplemented, 0u},
        });
    }

    // ---- fail-closed routes that set ERROR_CALL_NOT_IMPLEMENTED ----
    {
        Rig r;
        register_wave15_routes(r.guest);
        run_cases(r, {
            {"advapi32.dll", "CreateWellKnownSid", zeros(4), 0u, kErrCallNotImplemented},
            {"advapi32.dll", "ConvertSidToStringSidW", zeros(2), 0u, kErrCallNotImplemented},
            {"advapi32.dll", "ConvertStringSidToSidW", zeros(2), 0u, kErrCallNotImplemented},
            {"advapi32.dll", "CreateProcessAsUserW", zeros(11), 0u, kErrCallNotImplemented},
            {"advapi32.dll", "CreateRestrictedToken", zeros(9), 0u, kErrCallNotImplemented},
            {"advapi32.dll", "CryptGenKey", zeros(4), 0u, kErrCallNotImplemented},
            {"advapi32.dll", "DuplicateTokenEx", zeros(6), 0u, kErrCallNotImplemented},
            {"advapi32.dll", "OpenTraceW", zeros(1), kMinusOne, kErrCallNotImplemented},
            {"advapi32.dll", "SetThreadToken", zeros(2), 0u, kErrCallNotImplemented},
            {"advapi32.dll", "SetTokenInformation", zeros(4), 0u, kErrCallNotImplemented},
            {"crypt32.dll", "CertCompareCertificateName", zeros(3), 0u, kErrCallNotImplemented},
            {"crypt32.dll", "CertRDNValueToStrW", zeros(4), 0u, kErrCallNotImplemented},
            {"crypt32.dll", "CryptDecodeObjectEx", zeros(8), 0u, kErrCallNotImplemented},
            {"crypt32.dll", "CryptFindOIDInfo", zeros(3), 0u, kErrCallNotImplemented},
            {"crypt32.dll", "CertAddEncodedCertificateToStore", zeros(6), 0u, kErrCallNotImplemented},
            {"crypt32.dll", "CertAddSerializedElementToStore", zeros(8), 0u, kErrCallNotImplemented},
            {"crypt32.dll", "CertFindExtension", zeros(3), 0u, kErrCallNotImplemented},
            {"crypt32.dll", "CertGetPublicKeyLength", zeros(2), 0u, kErrCallNotImplemented},
            {"crypt32.dll", "CertSetCertificateContextProperty", zeros(4), 0u, kErrCallNotImplemented},
            {"crypt32.dll", "CertVerifyCertificateChainPolicy", zeros(4), 0u, kErrCallNotImplemented},
            {"crypt32.dll", "CryptAcquireCertificatePrivateKey", zeros(6), 0u, kErrCallNotImplemented},
            {"crypt32.dll", "CryptExportPublicKeyInfoEx", zeros(8), 0u, kErrCallNotImplemented},
            {"crypt32.dll", "CryptHashCertificate", zeros(7), 0u, kErrCallNotImplemented},
            {"crypt32.dll", "CryptSignAndEncodeCertificate", zeros(9), 0u, kErrCallNotImplemented},
            {"gdi32.dll", "CreateEnhMetaFileW", zeros(4), 0u, kErrCallNotImplemented},
            {"gdi32.dll", "GetEnhMetaFileW", zeros(1), 0u, kErrCallNotImplemented},
            {"gdi32.dll", "SetEnhMetaFileBits", zeros(2), 0u, kErrCallNotImplemented},
            {"imm32.dll", "ImmGetIMEFileNameW", zeros(3), 0u, kErrCallNotImplemented},
            {"imm32.dll", "ImmSetCandidateWindow", zeros(2), 0u, kErrCallNotImplemented},
            {"iphlpapi.dll", "CancelIPChangeNotify", zeros(1), 0u, kErrCallNotImplemented},
            {"kernel32.dll", "CreateRemoteThread", zeros(7), 0u, kErrCallNotImplemented},
            {"kernel32.dll", "DefineDosDeviceW", zeros(3), 0u, kErrCallNotImplemented},
            {"kernel32.dll", "FillConsoleOutputCharacterW", zeros(5), 0u, kErrCallNotImplemented},
            {"kernel32.dll", "GetComputerNameExW", zeros(3), 0u, kErrCallNotImplemented},
            {"kernel32.dll", "GetNamedPipeInfo", zeros(5), 0u, kErrCallNotImplemented},
            {"kernel32.dll", "QueryDosDeviceW", zeros(3), 0u, kErrCallNotImplemented},
            {"kernel32.dll", "QueryInformationJobObject", zeros(5), 0u, kErrCallNotImplemented},
            {"kernel32.dll", "QueueUserWorkItem", zeros(3), 0u, kErrCallNotImplemented},
            {"kernel32.dll", "TerminateJobObject", zeros(2), 0u, kErrCallNotImplemented},
            {"kernel32.dll", "VirtualAllocEx", zeros(5), 0u, kErrCallNotImplemented},
            {"kernel32.dll", "VirtualFreeEx", zeros(4), 0u, kErrCallNotImplemented},
            {"kernel32.dll", "VirtualProtectEx", zeros(5), 0u, kErrCallNotImplemented},
            {"kernel32.dll", "WriteConsoleInputW", zeros(4), 0u, kErrCallNotImplemented},
            {"kernel32.dll", "WriteProcessMemory", zeros(5), 0u, kErrCallNotImplemented},
            {"user32.dll", "GetClipboardFormatNameA", zeros(3), 0u, kErrCallNotImplemented},
            {"winspool.drv", "EnumPrintersW", zeros(7), 0u, kErrCallNotImplemented},
            {"winspool.drv", "GetPrinterDriverW", zeros(6), 0u, kErrCallNotImplemented},
            {"setupapi.dll", "SetupDiGetClassDevsW", zeros(4), kMinusOne, kErrCallNotImplemented},
        });
    }

    // ---- handle failures: ERROR_INVALID_HANDLE for a DC, a trace-free handle or a device set that cannot exist ----
    {
        Rig r;
        register_wave15_routes(r.guest);
        run_cases(r, {
            {"gdi32.dll", "StartDocW", zeros(2), kMinusOne, kErrInvalidHandle},
            {"gdi32.dll", "CancelDC", zeros(1), 0u, kErrInvalidHandle},
            {"gdi32.dll", "StrokePath", zeros(1), 0u, kErrInvalidHandle},
            {"gdi32.dll", "StrokeAndFillPath", zeros(1), 0u, kErrInvalidHandle},
            {"gdi32.dll", "PathToRegion", zeros(1), 0u, kErrInvalidHandle},
            {"gdi32.dll", "PolyBezier", zeros(3), 0u, kErrInvalidHandle},
            {"gdi32.dll", "SetMiterLimit", zeros(3), 0u, kErrInvalidHandle},
            {"gdi32.dll", "GdiComment", zeros(3), 0u, kErrInvalidHandle},
            {"gdi32.dll", "GetFontUnicodeRanges", zeros(2), 0u, kErrInvalidHandle},
            {"gdi32.dll", "GetICMProfileW", zeros(3), 0u, kErrInvalidHandle},
            {"gdi32.dll", "GetTextExtentPointI", zeros(4), 0u, kErrInvalidHandle},
            {"gdi32.dll", "GetTextFaceW", zeros(3), 0u, kErrInvalidHandle},
            {"gdi32.dll", "PlayEnhMetaFileRecord", zeros(4), 0u, kErrInvalidHandle},
            {"gdi32.dll", "DeleteEnhMetaFile", zeros(1), 0u, kErrInvalidHandle},
            {"gdi32.dll", "CloseEnhMetaFile", zeros(1), 0u, kErrInvalidHandle},
            {"gdi32.dll", "EnumEnhMetaFile", zeros(5), 0u, kErrInvalidHandle},
            {"gdi32.dll", "GetEnhMetaFileBits", zeros(3), 0u, kErrInvalidHandle},
            {"gdi32.dll", "GetEnhMetaFileHeader", zeros(3), 0u, kErrInvalidHandle},
            {"gdi32.dll", "PlayEnhMetaFile", zeros(3), 0u, kErrInvalidHandle},
            {"user32.dll", "DrawStateA", zeros(10), 0u, kErrInvalidHandle},
            {"kernel32.dll", "FindVolumeClose", zeros(1), 0u, kErrInvalidHandle},
            {"setupapi.dll", "SetupDiBuildDriverInfoList", zeros(3), 0u, kErrInvalidHandle},
            {"setupapi.dll", "SetupDiDestroyDriverInfoList", zeros(3), 0u, kErrInvalidHandle},
            {"setupapi.dll", "SetupDiEnumDriverInfoW", zeros(5), 0u, kErrInvalidHandle},
            {"setupapi.dll", "SetupDiGetDeviceInstallParamsW", zeros(3), 0u, kErrInvalidHandle},
            {"setupapi.dll", "SetupDiSetDeviceInstallParamsW", zeros(3), 0u, kErrInvalidHandle},
            {"ws2_32.dll", "WSALookupServiceEnd", zeros(1), kMinusOne, kErrInvalidHandle},
            {"ws2_32.dll", "WSALookupServiceNextW", zeros(4), kMinusOne, kErrInvalidHandle},
        });
    }

    // ---- Winsock and volume routes with their own codes ----
    {
        Rig r;
        register_wave15_routes(r.guest);
        run_cases(r, {
            {"ws2_32.dll", "WSADuplicateSocketW", zeros(3), kMinusOne, kWsaOpNotSupported},
            {"ws2_32.dll", "WSALookupServiceBeginW", zeros(3), kMinusOne, kWsaOpNotSupported},
            {"ws2_32.dll", "WSCEnumProtocols", zeros(4), kMinusOne, kWsaOpNotSupported},
            {"kernel32.dll", "FindFirstVolumeW", zeros(2), kMinusOne, kErrNoMoreFiles},
            {"kernel32.dll", "FindNextVolumeW", zeros(3), 0u, kErrNoMoreFiles},
            {"secur32.dll", "AcquireCredentialsHandleW", zeros(9), kSecUnsupported, 0u},
            {"secur32.dll", "InitializeSecurityContextA", zeros(12), kSecUnsupported, 0u},
            {"secur32.dll", "InitializeSecurityContextW", zeros(12), kSecUnsupported, 0u},
            {"secur32.dll", "QuerySecurityPackageInfoW", zeros(2), kSecUnsupported, 0u},
        });
        // WSCEnumProtocols writes WSAEOPNOTSUPP to lpErrno, and a read-only lpErrno is left alone
        const uint32_t errno_out = buf(r, 4u);
        CHECK(invoke(r, "ws2_32.dll", "WSCEnumProtocols", make_args(4, 3, errno_out)).ret == kMinusOne);
        CHECK(r.mem.r32(errno_out) == kWsaOpNotSupported);
        map_read_only(r);
        const Outcome o = invoke(r, "ws2_32.dll", "WSCEnumProtocols", make_args(4, 3, kReadOnly));
        CHECK(o.ret == kMinusOne && o.err == kWsaOpNotSupported && r.mem.r32(kReadOnly) == 0xAAAAAAAAu);
    }

    // ---- window, menu and DC routes: a held handle is not implemented, an unknown one is the error for its kind ----
    {
        Rig r;
        register_wave15_routes(r.guest);
        r.host.window_handles[kWindowKnown] = 0x5678u;
        r.guest.menus[kMenuKnown];
        r.guest.gdi_dcs[kHdcKnown];
        run_cases(r, {
            {"user32.dll", "UpdateLayeredWindow", zeros(9), 0u, kErrInvalidWindow},
            {"user32.dll", "SetLayeredWindowAttributes", zeros(4), 0u, kErrInvalidWindow},
            {"user32.dll", "EnableScrollBar", zeros(3), 0u, kErrInvalidWindow},
            {"user32.dll", "GetWindowRgn", zeros(2), 0u, kErrInvalidWindow},
            {"user32.dll", "InsertMenuItemW", zeros(4), 0u, kErrInvalidMenu},
            {"user32.dll", "UpdateLayeredWindow", make_args(9, 0, kWindowKnown), 0u, kErrCallNotImplemented},
            {"user32.dll", "GetWindowRgn", make_args(2, 0, kWindowKnown), 0u, kErrCallNotImplemented},
            {"user32.dll", "InsertMenuItemW", make_args(4, 0, kMenuKnown), 0u, kErrCallNotImplemented},
            {"user32.dll", "DrawStateA", make_args(10, 0, kHdcKnown), 0u, kErrCallNotImplemented},
            {"user32.dll", "UpdateLayeredWindow", make_args(9, 0, kWindowMissing), 0u, kErrInvalidWindow},
            {"gdi32.dll", "CancelDC", make_args(1, 0, kHdcKnown), 0u, kErrCallNotImplemented},
            {"gdi32.dll", "StartDocW", make_args(2, 0, kHdcKnown), kMinusOne, kErrCallNotImplemented},
        });
    }

    // ---- output pointers of fail-closed and forwarded-result routes are cleared when they are writable ----
    {
        Rig r;
        register_wave15_routes(r.guest);
        run_out_cases(r, {
            {"advapi32.dll", "ConvertSidToStringSidW", 2, 1, 4, 0u, kErrCallNotImplemented},
            {"advapi32.dll", "ConvertStringSidToSidW", 2, 1, 4, 0u, kErrCallNotImplemented},
            {"advapi32.dll", "CreateProcessAsUserW", 11, 10, 16, 0u, kErrCallNotImplemented},
            {"advapi32.dll", "CreateRestrictedToken", 9, 8, 4, 0u, kErrCallNotImplemented},
            {"advapi32.dll", "CryptGenKey", 4, 3, 4, 0u, kErrCallNotImplemented},
            {"advapi32.dll", "DuplicateTokenEx", 6, 5, 4, 0u, kErrCallNotImplemented},
            {"advapi32.dll", "GetSecurityInfo", 8, 3, 4, kErrCallNotImplemented, 0u},
            {"advapi32.dll", "RegisterTraceGuidsW", 8, 7, 8, kErrCallNotImplemented, 0u},
            {"advapi32.dll", "StartTraceW", 3, 0, 8, kErrCallNotImplemented, 0u},
            {"crypt32.dll", "CertAddEncodedCertificateToStore", 6, 5, 4, 0u, kErrCallNotImplemented},
            {"crypt32.dll", "CertAddSerializedElementToStore", 8, 7, 4, 0u, kErrCallNotImplemented},
            {"crypt32.dll", "CryptAcquireCertificatePrivateKey", 6, 3, 4, 0u, kErrCallNotImplemented},
            {"iphlpapi.dll", "NotifyAddrChange", 2, 0, 4, kErrCallNotImplemented, 0u},
            {"kernel32.dll", "CreateRemoteThread", 7, 6, 4, 0u, kErrCallNotImplemented},
            {"kernel32.dll", "FillConsoleOutputCharacterW", 5, 4, 4, 0u, kErrCallNotImplemented},
            {"kernel32.dll", "VirtualProtectEx", 5, 4, 4, 0u, kErrCallNotImplemented},
            {"kernel32.dll", "WriteConsoleInputW", 4, 3, 4, 0u, kErrCallNotImplemented},
            {"kernel32.dll", "WriteProcessMemory", 5, 4, 4, 0u, kErrCallNotImplemented},
            {"secur32.dll", "AcquireCredentialsHandleW", 9, 7, 8, kSecUnsupported, 0u},
            {"secur32.dll", "InitializeSecurityContextA", 12, 8, 8, kSecUnsupported, 0u},
            {"secur32.dll", "InitializeSecurityContextW", 12, 8, 8, kSecUnsupported, 0u},
            {"secur32.dll", "QuerySecurityPackageInfoW", 2, 1, 4, kSecUnsupported, 0u},
            {"urlmon.dll", "CoInternetCreateSecurityManager", 3, 1, 4, kHrNotImplemented, 0u},
            {"usp10.dll", "ScriptStringAnalyse", 13, 12, 4, kHrNotImplemented, 0u},
            {"ws2_32.dll", "WSALookupServiceBeginW", 3, 2, 4, kMinusOne, kWsaOpNotSupported},
        });
        // An output that is NULL, or that lies past 4 GiB, is left alone and does not fault
        CHECK(invoke(r, "advapi32.dll", "ConvertSidToStringSidW", zeros(2)).err == kErrCallNotImplemented);
        CHECK(invoke(r, "advapi32.dll", "ConvertSidToStringSidW", make_args(2, 1, kWrap)).err == kErrCallNotImplemented);
        map_read_only(r);
        CHECK(invoke(r, "advapi32.dll", "ConvertSidToStringSidW", make_args(2, 1, kReadOnly)).err == kErrCallNotImplemented);
        CHECK(r.mem.r32(kReadOnly) == 0xAAAAAAAAu);
    }

    // ---- EqualSid: valid SIDs compare by their bytes, and any other SID compares unequal ----
    {
        Rig r;
        register_wave15_routes(r.guest);
        const uint32_t a = make_sid(r, 1, 1, 18), a2 = make_sid(r, 1, 1, 18), other = make_sid(r, 1, 1, 19);
        const uint32_t two = make_sid(r, 1, 2, 18), two2 = make_sid(r, 1, 2, 18);
        const uint32_t rev2 = make_sid(r, 2, 1, 18), rev2b = make_sid(r, 2, 1, 18);
        const uint32_t big = make_sid(r, 1, 16, 1), big2 = make_sid(r, 1, 16, 1);
        Outcome o = invoke(r, "advapi32.dll", "EqualSid", {a, a2});
        CHECK(o.ret == 1u && o.err == 0u);
        o = invoke(r, "advapi32.dll", "EqualSid", {a, other});
        CHECK(o.ret == 0u && o.err == 0u);
        o = invoke(r, "advapi32.dll", "EqualSid", {a, two});
        CHECK(o.ret == 0u && o.err == 0u);
        o = invoke(r, "advapi32.dll", "EqualSid", {two, two2});
        CHECK(o.ret == 1u && o.err == 0u);
        o = invoke(r, "advapi32.dll", "EqualSid", {rev2, rev2b});
        CHECK(o.ret == 0u && o.err == 0u);
        o = invoke(r, "advapi32.dll", "EqualSid", {big, big2});
        CHECK(o.ret == 0u && o.err == 0u);
        o = invoke(r, "advapi32.dll", "EqualSid", {0u, a});
        CHECK(o.ret == 0u && o.err == 0u);
        o = invoke(r, "advapi32.dll", "EqualSid", {a, kUnmapped});
        CHECK(o.ret == 0u && o.err == 0u);
        o = invoke(r, "advapi32.dll", "EqualSid", {kWrap, kWrap});
        CHECK(o.ret == 0u && o.err == 0u);
    }

    // ---- SubtractRect: the rectangle with the overlap cut away, an empty result, and the error paths ----
    {
        Rig r;
        register_wave15_routes(r.guest);
        const uint32_t dest = buf(r, 16u);
        const uint32_t base = rect_at(r, 0, 0, 10, 10);
        Outcome o = subtract(r, dest, base, rect_at(r, 20, 20, 30, 30));
        CHECK(o.ret == 1u && rect_is(r, dest, 0, 0, 10, 10));
        o = subtract(r, dest, base, rect_at(r, -5, -5, 20, 20));
        CHECK(o.ret == 0u && o.err == 0u && rect_is(r, dest, 0, 0, 0, 0));
        o = subtract(r, dest, base, rect_at(r, -5, 0, 5, 10));
        CHECK(o.ret == 1u && rect_is(r, dest, 5, 0, 10, 10));
        o = subtract(r, dest, base, rect_at(r, 5, 0, 20, 10));
        CHECK(o.ret == 1u && rect_is(r, dest, 0, 0, 5, 10));
        o = subtract(r, dest, base, rect_at(r, 0, -5, 10, 5));
        CHECK(o.ret == 1u && rect_is(r, dest, 0, 5, 10, 10));
        o = subtract(r, dest, base, rect_at(r, 0, 5, 10, 20));
        CHECK(o.ret == 1u && rect_is(r, dest, 0, 0, 10, 5));
        o = subtract(r, dest, base, rect_at(r, 5, 5, 20, 20));
        CHECK(o.ret == 1u && rect_is(r, dest, 0, 0, 10, 10));
        const uint32_t empty = rect_at(r, 0, 0, 0, 0);
        o = subtract(r, dest, empty, rect_at(r, 0, 0, 10, 10));
        CHECK(o.ret == 0u && o.err == 0u && rect_is(r, dest, 0, 0, 0, 0));
        o = subtract(r, dest, base, rect_at(r, 5, 5, 5, 20));
        CHECK(o.ret == 1u && rect_is(r, dest, 0, 0, 10, 10));
        // a NULL or unwritable destination, and an unreadable source, are ERROR_INVALID_PARAMETER and write nothing
        o = subtract(r, 0u, base, base);
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);
        o = subtract(r, 0xFFFFFFF8u, base, base);
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);
        map_read_only(r);
        o = subtract(r, kReadOnly, base, base);
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter && r.mem.r32(kReadOnly) == 0xAAAAAAAAu);
        fill(r, dest, 16u, 0xAAu);
        o = subtract(r, dest, kUnmapped, base);
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter && r.mem.r8(dest) == 0xAAu);
        o = subtract(r, dest, base, kUnmapped);
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter && r.mem.r8(dest) == 0xAAu);
        // an empty first source is FALSE without reading the second, so an unreadable second is not an error there
        o = subtract(r, dest, empty, kUnmapped);
        CHECK(o.ret == 0u && o.err == 0u && rect_is(r, dest, 0, 0, 0, 0));
    }

    // ---- IsCharLowerA: ASCII a to z only, with no last error ----
    {
        Rig r;
        register_wave15_routes(r.guest);
        run_cases(r, {
            {"user32.dll", "IsCharLowerA", {'a'}, 1u, 0u},
            {"user32.dll", "IsCharLowerA", {'z'}, 1u, 0u},
            {"user32.dll", "IsCharLowerA", {'A'}, 0u, 0u},
            {"user32.dll", "IsCharLowerA", {'@'}, 0u, 0u},
            {"user32.dll", "IsCharLowerA", {'{'}, 0u, 0u},
            {"user32.dll", "IsCharLowerA", {0xE1u}, 0u, 0u},
        });
    }

    // ---- IsMenu: a held menu is TRUE, and an unknown one is ERROR_INVALID_MENU_HANDLE ----
    {
        Rig r;
        register_wave15_routes(r.guest);
        r.guest.menus[kMenuKnown];
        run_cases(r, {
            {"user32.dll", "IsMenu", {kMenuKnown}, 1u, 0u},
            {"user32.dll", "IsMenu", {kWindowMissing}, 0u, kErrInvalidMenu},
            {"user32.dll", "IsMenu", {0u}, 0u, kErrInvalidMenu},
        });
    }

    // ---- trace handles: INVALID_PROCESSTRACE_HANDLE is all ones in EDX:EAX ----
    {
        Rig r;
        register_wave15_routes(r.guest);
        Outcome o = invoke(r, "advapi32.dll", "GetTraceLoggerHandle", zeros(1));
        CHECK(o.ret == kMinusOne && r.cpu.reg[EDX] == kMinusOne);
        o = invoke(r, "advapi32.dll", "OpenTraceW", zeros(1));
        CHECK(o.ret == kMinusOne && r.cpu.reg[EDX] == kMinusOne && o.err == kErrCallNotImplemented);
    }

    // ---- GetWorldTransform, SetGraphicsMode, SetWorldTransform and ModifyWorldTransform, per DC ----
    {
        Rig r;
        register_wave15_routes(r.guest);
        r.guest.gdi_dcs[kHdcKnown];
        r.guest.gdi_dcs[kHdcOther];
        const uint32_t xf = buf(r, 24u);
        const float identity[6] = {1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f};
        const float scale[6] = {2.0f, 0.0f, 0.0f, 2.0f, 10.0f, 20.0f};
        const float shift[6] = {1.0f, 0.0f, 0.0f, 1.0f, 5.0f, 0.0f};
        const float singular[6] = {1.0f, 2.0f, 2.0f, 4.0f, 0.0f, 0.0f};

        // a new DC is GM_COMPATIBLE with the identity transform
        Outcome o = invoke(r, "gdi32.dll", "GetWorldTransform", {kHdcKnown, xf});
        CHECK(o.ret == 1u && o.err == 0u && xform_is(r, xf, identity));
        fill(r, xf, 24u, 0xAAu);
        o = invoke(r, "gdi32.dll", "GetWorldTransform", {kHdcMissing, xf});
        CHECK(o.ret == 0u && o.err == kErrInvalidHandle && r.mem.r8(xf) == 0xAAu);
        o = invoke(r, "gdi32.dll", "GetWorldTransform", {0u, xf});
        CHECK(o.ret == 0u && o.err == kErrInvalidHandle);
        o = invoke(r, "gdi32.dll", "GetWorldTransform", {kHdcKnown, kWrap});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);
        map_read_only(r);
        o = invoke(r, "gdi32.dll", "GetWorldTransform", {kHdcKnown, kReadOnly});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter && r.mem.r32(kReadOnly) == 0xAAAAAAAAu);

        // SetGraphicsMode returns the previous mode and accepts only 1 and 2
        o = invoke(r, "gdi32.dll", "SetGraphicsMode", {kHdcKnown, 2u});
        CHECK(o.ret == 1u && o.err == 0u);
        o = invoke(r, "gdi32.dll", "SetGraphicsMode", {kHdcKnown, 2u});
        CHECK(o.ret == 2u && o.err == 0u);
        o = invoke(r, "gdi32.dll", "SetGraphicsMode", {kHdcKnown, 1u});
        CHECK(o.ret == 2u && o.err == 0u);
        o = invoke(r, "gdi32.dll", "SetGraphicsMode", {kHdcKnown, 3u});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);
        o = invoke(r, "gdi32.dll", "SetGraphicsMode", {kHdcKnown, 0u});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);
        o = invoke(r, "gdi32.dll", "SetGraphicsMode", {kHdcMissing, 2u});
        CHECK(o.ret == 0u && o.err == kErrInvalidHandle);

        // SetWorldTransform needs GM_ADVANCED and a nonsingular matrix, and then the transform is kept
        o = invoke(r, "gdi32.dll", "SetWorldTransform", {kHdcOther, xf});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);
        put_xform(r, xf, scale);
        o = invoke(r, "gdi32.dll", "SetWorldTransform", {kHdcKnown, xf});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);
        invoke(r, "gdi32.dll", "SetGraphicsMode", {kHdcKnown, 2u});
        o = invoke(r, "gdi32.dll", "SetWorldTransform", {kHdcKnown, xf});
        CHECK(o.ret == 1u && o.err == 0u);
        fill(r, xf, 24u, 0xAAu);
        CHECK(invoke(r, "gdi32.dll", "GetWorldTransform", {kHdcKnown, xf}).ret == 1u && xform_is(r, xf, scale));
        put_xform(r, xf, singular);
        o = invoke(r, "gdi32.dll", "SetWorldTransform", {kHdcKnown, xf});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);
        o = invoke(r, "gdi32.dll", "SetWorldTransform", {kHdcKnown, kUnmapped});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);
        o = invoke(r, "gdi32.dll", "SetWorldTransform", {kHdcKnown, kWrap});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);
        o = invoke(r, "gdi32.dll", "SetWorldTransform", {kHdcMissing, xf});
        CHECK(o.ret == 0u && o.err == kErrInvalidHandle);
        fill(r, xf, 24u, 0xAAu);
        CHECK(invoke(r, "gdi32.dll", "GetWorldTransform", {kHdcKnown, xf}).ret == 1u && xform_is(r, xf, scale));

        // ModifyWorldTransform: left multiply puts the new transform first, right multiply puts it last
        put_xform(r, xf, shift);
        o = invoke(r, "gdi32.dll", "ModifyWorldTransform", {kHdcKnown, xf, 2u});
        CHECK(o.ret == 1u && o.err == 0u);
        const float left[6] = {2.0f, 0.0f, 0.0f, 2.0f, 20.0f, 20.0f};
        fill(r, xf, 24u, 0xAAu);
        CHECK(invoke(r, "gdi32.dll", "GetWorldTransform", {kHdcKnown, xf}).ret == 1u && xform_is(r, xf, left));
        put_xform(r, xf, scale);
        invoke(r, "gdi32.dll", "SetWorldTransform", {kHdcKnown, xf});
        put_xform(r, xf, shift);
        o = invoke(r, "gdi32.dll", "ModifyWorldTransform", {kHdcKnown, xf, 3u});
        CHECK(o.ret == 1u);
        const float right[6] = {2.0f, 0.0f, 0.0f, 2.0f, 15.0f, 20.0f};
        fill(r, xf, 24u, 0xAAu);
        CHECK(invoke(r, "gdi32.dll", "GetWorldTransform", {kHdcKnown, xf}).ret == 1u && xform_is(r, xf, right));

        // MWT_IDENTITY resets the transform and ignores its pointer; a NULL pointer with a combine mode is refused
        o = invoke(r, "gdi32.dll", "ModifyWorldTransform", {kHdcKnown, 0u, 1u});
        CHECK(o.ret == 1u);
        fill(r, xf, 24u, 0xAAu);
        CHECK(invoke(r, "gdi32.dll", "GetWorldTransform", {kHdcKnown, xf}).ret == 1u && xform_is(r, xf, identity));
        o = invoke(r, "gdi32.dll", "ModifyWorldTransform", {kHdcKnown, 0u, 2u});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);
        o = invoke(r, "gdi32.dll", "ModifyWorldTransform", {kHdcKnown, xf, 4u});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);
        o = invoke(r, "gdi32.dll", "ModifyWorldTransform", {kHdcKnown, xf, 0u});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);
        o = invoke(r, "gdi32.dll", "ModifyWorldTransform", {kHdcKnown, kUnmapped, 2u});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);
        o = invoke(r, "gdi32.dll", "ModifyWorldTransform", {kHdcMissing, xf, 2u});
        CHECK(o.ret == 0u && o.err == kErrInvalidHandle);
        // the graphics mode is not checked by ModifyWorldTransform, so a compatible DC takes the combine
        o = invoke(r, "gdi32.dll", "ModifyWorldTransform", {kHdcOther, xf, 2u});
        CHECK(o.ret == 1u && o.err == 0u);
    }

    // ---- the per-DC state table holds at most 4096 entries; the next new DC is ERROR_NOT_ENOUGH_MEMORY ----
    {
        Rig r;
        register_wave15_routes(r.guest);
        for (uint32_t i = 0; i < 4096u; ++i) {
            const uint32_t hdc = 0x10000u + 2u * i;
            r.guest.gdi_dcs[hdc];
            CHECK(invoke(r, "gdi32.dll", "SetGraphicsMode", {hdc, 2u}).ret == 1u);
        }
        const uint32_t extra = 0x10000u + 2u * 4096u;
        r.guest.gdi_dcs[extra];
        Outcome o = invoke(r, "gdi32.dll", "SetGraphicsMode", {extra, 2u});
        CHECK(o.ret == 0u && o.err == kErrNotEnoughMemory);
        o = invoke(r, "gdi32.dll", "SetGraphicsMode", {0x10000u, 1u});
        CHECK(o.ret == 2u && o.err == 0u);
    }

    // ---- RtlCaptureContext: the CONTEXT holds the caller's registers, Eip, Esp and the segments; a bad context writes nothing ----
    {
        Rig r;
        register_wave15_routes(r.guest);
        r.cpu.reg[EAX] = 0x11u;
        r.cpu.reg[ECX] = 0x22u;
        r.cpu.reg[EDX] = 0x33u;
        r.cpu.reg[EBX] = 0x44u;
        r.cpu.reg[EBP] = 0x55u;
        r.cpu.reg[ESI] = 0x66u;
        r.cpu.reg[EDI] = 0x77u;
        r.cpu.eflags = 0x246u;
        r.cpu.seg_reg[0] = 0x23u;
        r.cpu.seg_reg[1] = 0x1bu;
        r.cpu.seg_reg[2] = 0x23u;
        r.cpu.seg_reg[3] = 0x23u;
        r.cpu.seg_reg[4] = 0x3bu;
        r.cpu.seg_reg[5] = 0x00u;
        const uint32_t ctx = buf(r, 716u);
        r.mem.w32(kStack, 0x00401234u);
        Outcome o = invoke(r, "kernel32.dll", "RtlCaptureContext", {ctx});
        CHECK(o.ret == 0u);
        CHECK(r.mem.r32(ctx) == 0x10007u);
        CHECK(r.mem.r(ctx + 140u, 2u) == 0x00u);
        CHECK(r.mem.r(ctx + 144u, 2u) == 0x3bu);
        CHECK(r.mem.r(ctx + 148u, 2u) == 0x23u);
        CHECK(r.mem.r(ctx + 152u, 2u) == 0x23u);
        CHECK(r.mem.r32(ctx + 156u) == 0x77u);
        CHECK(r.mem.r32(ctx + 160u) == 0x66u);
        CHECK(r.mem.r32(ctx + 164u) == 0x44u);
        CHECK(r.mem.r32(ctx + 168u) == 0x33u);
        CHECK(r.mem.r32(ctx + 172u) == 0x22u);
        CHECK(r.mem.r32(ctx + 176u) == 0x11u);
        CHECK(r.mem.r32(ctx + 180u) == 0x55u);
        CHECK(r.mem.r32(ctx + 184u) == 0x00401234u);
        CHECK(r.mem.r(ctx + 188u, 2u) == 0x1bu);
        CHECK(r.mem.r32(ctx + 192u) == 0x246u);
        CHECK(r.mem.r32(ctx + 196u) == kStack + 8u);
        CHECK(r.mem.r(ctx + 200u, 2u) == 0x23u);
        // NULL, unmapped, a read-only page and a context that wraps past 4 GiB are left alone and do not fault
        CHECK(invoke(r, "kernel32.dll", "RtlCaptureContext", {0u}).ret == 0u);
        CHECK(invoke(r, "kernel32.dll", "RtlCaptureContext", {kUnmapped}).ret == 0u);
        CHECK(invoke(r, "kernel32.dll", "RtlCaptureContext", {kWrap}).ret == 0u);
        map_read_only(r);
        CHECK(invoke(r, "kernel32.dll", "RtlCaptureContext", {kReadOnly}).ret == 0u);
        CHECK(r.mem.r32(kReadOnly) == 0xAAAAAAAAu);
    }

    // ---- the volume enumeration is always empty ----
    {
        Rig r;
        register_wave15_routes(r.guest);
        const uint32_t name = buf(r, 520u);
        Outcome o = invoke(r, "kernel32.dll", "FindFirstVolumeW", {name, 260u});
        CHECK(o.ret == kMinusOne && o.err == kErrNoMoreFiles);
        o = invoke(r, "kernel32.dll", "FindNextVolumeW", {0x1234u, name, 260u});
        CHECK(o.ret == 0u && o.err == kErrNoMoreFiles);
        o = invoke(r, "kernel32.dll", "FindVolumeClose", {0x1234u});
        CHECK(o.ret == 0u && o.err == kErrInvalidHandle);
    }

    // ---- MIDI device queries: no device exists, so every ID is MMSYSERR_BADDEVICEID ----
    {
        Rig r;
        register_wave15_routes(r.guest);
        run_cases(r, {
            {"winmm.dll", "midiInGetDevCapsW", {0u, 0u, 0u}, 2u, 0u},
            {"winmm.dll", "midiOutGetDevCapsW", {7u, 0u, 0u}, 2u, 0u},
        });
    }

    // ---- DCs made and deleted through the Guest's own routes do not use up the cap; live DCs with state do ----
    {
        Rig r;
        r.guest.register_all();
        register_wave15_routes(r.guest);
        const uint32_t xf = buf(r, 24u);
        const float scale[6] = {2.0f, 0.0f, 0.0f, 2.0f, 10.0f, 20.0f};
        put_xform(r, xf, scale);
        // 4200 create, set and delete cycles: once the cap is reached the entries of deleted DCs are dropped, so none is refused
        for (uint32_t i = 0; i < 4200u; ++i) {
            const uint32_t hdc = invoke(r, "gdi32.dll", "CreateCompatibleDC", {0u}).ret;
            CHECK(hdc != 0u);
            Outcome o = invoke(r, "gdi32.dll", "SetGraphicsMode", {hdc, 2u});
            CHECK(o.ret == 1u && o.err == 0u);
            o = invoke(r, "gdi32.dll", "SetWorldTransform", {hdc, xf});
            CHECK(o.ret == 1u && o.err == 0u);
            CHECK(invoke(r, "gdi32.dll", "DeleteDC", {hdc}).ret == 1u);
        }
        // 4096 live DCs with a graphics mode fill the cap: the 4097th live DC is refused, and it succeeds once a live DC is deleted
        std::vector<uint32_t> live;
        for (uint32_t i = 0; i < 4096u; ++i) {
            const uint32_t hdc = invoke(r, "gdi32.dll", "CreateCompatibleDC", {0u}).ret;
            live.push_back(hdc);
            const Outcome o = invoke(r, "gdi32.dll", "SetGraphicsMode", {hdc, 2u});
            CHECK(o.ret == 1u && o.err == 0u);
        }
        const uint32_t extra = invoke(r, "gdi32.dll", "CreateCompatibleDC", {0u}).ret;
        Outcome o = invoke(r, "gdi32.dll", "SetGraphicsMode", {extra, 2u});
        CHECK(o.ret == 0u && o.err == kErrNotEnoughMemory);
        CHECK(invoke(r, "gdi32.dll", "DeleteDC", {live[0]}).ret == 1u);
        o = invoke(r, "gdi32.dll", "SetGraphicsMode", {extra, 2u});
        CHECK(o.ret == 1u && o.err == 0u);
    }

    // ---- unmapped and wrap-around pointers are refused, not dereferenced ----
    {
        Rig r;
        register_wave15_routes(r.guest);
        r.guest.gdi_dcs[kHdcKnown];
        CHECK(invoke(r, "kernel32.dll", "RtlCaptureContext", {kUnmapped}).ret == 0u);
        Outcome o = subtract(r, 0xFFFFFFF8u, 0xFFFFFFF8u, 0xFFFFFFF8u);
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);
        o = invoke(r, "gdi32.dll", "GetWorldTransform", {kHdcKnown, kWrap});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);
        o = invoke(r, "gdi32.dll", "ModifyWorldTransform", {kHdcKnown, kWrap, 2u});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);
    }

    // ---- usp10: the eight new routes. None sets the last error, so a seeded value survives. Writable outputs are zeroed,
    // NULL and unmapped outputs are left alone, and the stack is cleaned up by invoke ----
    {
        Rig r;
        register_wave15_routes(r.guest);
        constexpr uint32_t kSeeded = 0x5Au;
        const std::vector<Case> cases = {
            {"usp10.dll", "ScriptApplyDigitSubstitution", zeros(3), kHrNotImplemented, 0u},
            {"usp10.dll", "ScriptBreak", zeros(4), kHrNotImplemented, 0u},
            {"usp10.dll", "ScriptGetProperties", zeros(2), kHrNotImplemented, 0u},
            {"usp10.dll", "ScriptJustify", zeros(6), kHrNotImplemented, 0u},
            {"usp10.dll", "ScriptRecordDigitSubstitution", zeros(2), kHrNotImplemented, 0u},
            {"usp10.dll", "ScriptStringCPtoX", zeros(4), kHrNotImplemented, 0u},
            {"usp10.dll", "ScriptString_pSize", zeros(1), 0u, 0u},
            {"usp10.dll", "ScriptTextOut", zeros(14), kHrNotImplemented, 0u},
        };
        run_cases(r, cases);
        for (const Case& k : cases) {
            const Outcome o = invoke(r, k.dll, k.name, k.args, kSeeded);
            ++checks;
            if (o.ret != k.ret || o.err != kSeeded) {
                ++failures;
                std::printf("FAIL %s!%s: ret %u err %u, want ret %u err %u\n", k.dll, k.name, o.ret, o.err, k.ret, kSeeded);
            }
        }
        run_out_cases(r, {
            {"usp10.dll", "ScriptRecordDigitSubstitution", 2, 1, 12, kHrNotImplemented, 0u},
            {"usp10.dll", "ScriptStringCPtoX", 4, 3, 4, kHrNotImplemented, 0u},
        });
        // SCRIPT_DIGITSUBSTITUTE is 12 bytes: all 12 are zeroed, and the four bytes past them are left alone
        const uint32_t dsub = buf(r, 16u);
        fill(r, dsub, 16u, 0xAAu);
        CHECK(invoke(r, "usp10.dll", "ScriptRecordDigitSubstitution", {0u, dsub}).ret == kHrNotImplemented);
        bool zeroed = true;
        for (uint32_t i = 0; i < 12u; ++i) zeroed = zeroed && r.mem.r8(dsub + i) == 0u;
        CHECK(zeroed && r.mem.r32(dsub + 12u) == 0xAAAAAAAAu);
        const uint32_t pp = buf(r, 4u), num = buf(r, 4u);
        fill(r, pp, 4u, 0xAAu);
        fill(r, num, 4u, 0xAAu);
        CHECK(invoke(r, "usp10.dll", "ScriptGetProperties", {pp, num}).ret == kHrNotImplemented);
        CHECK(r.mem.r32(pp) == 0u && r.mem.r32(num) == 0u);
        CHECK(invoke(r, "usp10.dll", "ScriptGetProperties", {0u, kUnmapped}).ret == kHrNotImplemented);
        CHECK(invoke(r, "usp10.dll", "ScriptGetProperties", {kUnmapped, 0u}).ret == kHrNotImplemented);
        map_read_only(r);
        CHECK(invoke(r, "usp10.dll", "ScriptGetProperties", {kReadOnly, kWrap}).ret == kHrNotImplemented);
        CHECK(r.mem.r32(kReadOnly) == 0xAAAAAAAAu);
    }

    // ---- ScriptGetFontProperties: E_INVALIDARG for a NULL argument, a bad cBytes or a structure that is not writable in full;
    // S_OK with exactly the 16-byte structure otherwise, and the last error is kept ----
    {
        Rig r;
        register_wave15_routes(r.guest);
        constexpr uint32_t kSeeded = 0x5Au;
        const uint32_t sfp = buf(r, 24u), psc = buf(r, 4u);
        r.mem.w32(sfp, 16u);
        run_cases(r, {
            {"usp10.dll", "ScriptGetFontProperties", {0u, psc, sfp}, kHrInvalidArg, 0u},
            {"usp10.dll", "ScriptGetFontProperties", {kHdcKnown, 0u, sfp}, kHrInvalidArg, 0u},
            {"usp10.dll", "ScriptGetFontProperties", {kHdcKnown, psc, 0u}, kHrInvalidArg, 0u},
            {"usp10.dll", "ScriptGetFontProperties", {kHdcKnown, psc, kUnmapped}, kHrInvalidArg, 0u},
            {"usp10.dll", "ScriptGetFontProperties", {kHdcKnown, psc, kWrap}, kHrInvalidArg, 0u},
        });
        for (const uint32_t bad : {0u, 12u, 20u}) {
            fill(r, sfp, 24u, 0xAAu);
            r.mem.w32(sfp, bad);
            const Outcome o = invoke(r, "usp10.dll", "ScriptGetFontProperties", {kHdcKnown, psc, sfp});
            CHECK(o.ret == kHrInvalidArg && o.err == 0u && r.mem.r32(sfp) == bad && r.mem.r32(sfp + 4u) == 0xAAAAAAAAu);
        }
        // a read-only structure is refused, and its cBytes is left as it was
        r.mem.map(kReadOnly, 0x1000u, PROT_R | PROT_W);
        r.mem.w32(kReadOnly, 16u);
        r.mem.protect(kReadOnly, 0x1000u, PROT_R);
        CHECK(invoke(r, "usp10.dll", "ScriptGetFontProperties", {kHdcKnown, psc, kReadOnly}).ret == kHrInvalidArg);
        CHECK(r.mem.r32(kReadOnly) == 16u);
        // the valid call writes exactly the 16-byte structure, keeps the bytes after it and the last error
        fill(r, sfp, 24u, 0xAAu);
        r.mem.w32(sfp, 16u);
        const Outcome ok = invoke(r, "usp10.dll", "ScriptGetFontProperties", {kHdcKnown, psc, sfp}, kSeeded);
        CHECK(ok.ret == 0u && ok.err == kSeeded);
        const uint32_t want[24] = {16, 0, 0, 0, 0x20, 0, 0x3f, 0, 0x3f, 0, 0xff, 0xff, 0, 0, 0, 0,
                                   0xAA, 0xAA, 0xAA, 0xAA, 0xAA, 0xAA, 0xAA, 0xAA};
        for (uint32_t i = 0; i < 24u; ++i) CHECK(r.mem.r8(sfp + i) == want[i]);
    }

    std::printf("x86-wave15-routes: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
