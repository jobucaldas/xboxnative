// SPDX-License-Identifier: GPL-3.0-or-later
// Offline contract test for x86_wave16_routes.h. Verifies none of the 105 stdcall exports collide with
// Guest::register_all(), checks exact slot counts and calling conventions, verifies idempotence and pre-bound
// preservation, and tests every real implementation, forwarder, fail-closed code, output zeroing path and
// guest pointer boundary under ASan and UBSan.
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include "../host/x86/x86_wave16_routes.h"
using namespace x86;

static int checks, failures;
#define CHECK(value) do { ++checks; if (!(value)) { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #value); } } while (0)

struct Expected { const char* dll; const char* name; unsigned argc; };
// Independent list of all 105 stdcall exports and dword counts from the i686-w64-mingw32 import libs.
static const Expected expected[] = {
    {"advapi32.dll", "ConvertStringSecurityDescriptorToSecurityDescriptorW", 4},
    {"advapi32.dll", "GetSecurityDescriptorSacl", 4},
    {"advapi32.dll", "InitializeAcl", 3},
    {"comdlg32.dll", "FindTextW", 1},
    {"comdlg32.dll", "GetFileTitleA", 3},
    {"comdlg32.dll", "PageSetupDlgW", 1},
    {"comdlg32.dll", "ReplaceTextW", 1},
    {"crypt32.dll", "CertAddStoreToCollection", 4},
    {"crypt32.dll", "CertCompareCertificate", 3},
    {"crypt32.dll", "CertCreateCertificateContext", 3},
    {"crypt32.dll", "CertFindRDNAttr", 2},
    {"crypt32.dll", "CertNameToStrW", 5},
    {"crypt32.dll", "CertVerifyRevocation", 7},
    {"crypt32.dll", "CertVerifySubjectCertificateContext", 3},
    {"crypt32.dll", "CertVerifyTimeValidity", 2},
    {"crypt32.dll", "CryptEncodeObjectEx", 7},
    {"crypt32.dll", "CryptGetMessageCertificates", 5},
    {"crypt32.dll", "CryptVerifyMessageSignature", 7},
    {"gdi32.dll", "CopyEnhMetaFileW", 2},
    {"gdi32.dll", "CreateBitmapIndirect", 1},
    {"gdi32.dll", "CreatePenIndirect", 1},
    {"gdi32.dll", "CreateRoundRectRgn", 6},
    {"gdi32.dll", "ExtFloodFill", 5},
    {"gdi32.dll", "FillPath", 1},
    {"gdi32.dll", "FillRgn", 3},
    {"gdi32.dll", "FrameRgn", 5},
    {"gdi32.dll", "GetBoundsRect", 3},
    {"gdi32.dll", "GetDIBColorTable", 4},
    {"gdi32.dll", "GetICMProfileA", 3},
    {"gdi32.dll", "GetLayout", 1},
    {"gdi32.dll", "GetMetaFileBitsEx", 3},
    {"gdi32.dll", "GetRegionData", 3},
    {"gdi32.dll", "GetTextCharacterExtra", 1},
    {"gdi32.dll", "GetTextExtentPointW", 4},
    {"gdi32.dll", "GetWinMetaFileBits", 5},
    {"gdi32.dll", "PtInRegion", 3},
    {"gdi32.dll", "RoundRect", 7},
    {"gdi32.dll", "SetLayout", 2},
    {"gdi32.dll", "SetMetaFileBitsEx", 2},
    {"gdi32.dll", "SetPixelV", 4},
    {"gdi32.dll", "SetWinMetaFileBits", 4},
    {"gdiplus.dll", "GdipBitmapLockBits", 5},
    {"gdiplus.dll", "GdipBitmapUnlockBits", 2},
    {"gdiplus.dll", "GdipCreateBitmapFromHBITMAP", 3},
    {"gdiplus.dll", "GdipCreateBitmapFromStream", 2},
    {"gdiplus.dll", "GdipCreateFromHDC", 2},
    {"gdiplus.dll", "GdipDrawImageI", 4},
    {"gdiplus.dll", "GdipGetImagePalette", 3},
    {"gdiplus.dll", "GdipGetImagePaletteSize", 2},
    {"gdiplus.dll", "GdipGetImagePixelFormat", 2},
    {"gdiplus.dll", "GdipSetInterpolationMode", 2},
    {"hid.dll", "HidD_GetAttributes", 2},
    {"hid.dll", "HidD_GetIndexedString", 4},
    {"hid.dll", "HidD_GetManufacturerString", 3},
    {"hid.dll", "HidP_InitializeReportForID", 5},
    {"hid.dll", "HidP_SetUsageValue", 8},
    {"hid.dll", "HidP_SetUsageValueArray", 9},
    {"kernel32.dll", "GlobalGetAtomNameW", 3},
    {"ole32.dll", "CreateBindCtx", 2},
    {"ole32.dll", "IsAccelerator", 4},
    {"ole32.dll", "OleCreate", 7},
    {"ole32.dll", "OleCreateMenuDescriptor", 2},
    {"ole32.dll", "OleDestroyMenuDescriptor", 1},
    {"ole32.dll", "OleSetContainedObject", 2},
    {"ole32.dll", "OleTranslateAccelerator", 3},
    {"secur32.dll", "QueryContextAttributesA", 3},
    {"shell32.dll", "SHGetDesktopFolder", 1},
    {"shell32.dll", "SHGetDiskFreeSpaceExW", 4},
    {"shell32.dll", "SHGetFileInfoA", 5},
    {"shell32.dll", "SHGetFileInfoW", 5},
    {"shell32.dll", "ShellExecuteExW", 1},
    {"shlwapi.dll", "PathSkipRootA", 1},
    {"urlmon.dll", "CopyStgMedium", 2},
    {"user32.dll", "CharToOemW", 2},
    {"user32.dll", "ChildWindowFromPoint", 3},
    {"user32.dll", "ChildWindowFromPointEx", 4},
    {"user32.dll", "DdeClientTransaction", 8},
    {"user32.dll", "DdeConnect", 4},
    {"user32.dll", "DdeCreateDataHandle", 7},
    {"user32.dll", "DdeCreateStringHandleA", 3},
    {"user32.dll", "DdeCreateStringHandleW", 3},
    {"user32.dll", "DdeDisconnect", 1},
    {"user32.dll", "DdeFreeDataHandle", 1},
    {"user32.dll", "DdeFreeStringHandle", 2},
    {"user32.dll", "DdeGetData", 4},
    {"user32.dll", "DdeGetLastError", 1},
    {"user32.dll", "DdeInitializeW", 4},
    {"user32.dll", "DdeNameService", 4},
    {"user32.dll", "DdePostAdvise", 3},
    {"user32.dll", "DdeQueryStringW", 5},
    {"user32.dll", "DdeUninitialize", 1},
    {"user32.dll", "DefFrameProcW", 5},
    {"user32.dll", "DragDetect", 3},
    {"user32.dll", "FlashWindow", 2},
    {"user32.dll", "SetCaretBlinkTime", 1},
    {"winhttp.dll", "WinHttpCrackUrl", 4},
    {"winhttp.dll", "WinHttpSetOption", 4},
    {"winmm.dll", "joyGetThreshold", 2},
    {"winmm.dll", "joyReleaseCapture", 1},
    {"winmm.dll", "joySetCapture", 4},
    {"winmm.dll", "joySetThreshold", 2},
    {"winmm.dll", "mixerGetDevCapsA", 3},
    {"winmm.dll", "mixerGetID", 3},
    {"winspool.drv", "DocumentPropertiesA", 6},
    {"winspool.drv", "OpenPrinterA", 3},
};
static_assert(sizeof expected / sizeof expected[0] == 105, "105 route names expected");

constexpr uint32_t kStack = 0x2f000u;
constexpr uint32_t kSentinel = 0xdeadbeefu;
constexpr uint32_t kUnmapped = 0x40000000u;
constexpr uint32_t kWrap = 0xFFFFFFF0u;
constexpr uint32_t kReadOnly = 0x50000u;
constexpr uint32_t kHdcKnown = 0x1234u, kHdcMissing = 0x9999u;
constexpr uint32_t kWindowKnown = 0x2222u, kWindowMissing = 0x9999u;
constexpr uint32_t kErrFileNotFound = 2u, kErrAccessDenied = 5u, kErrInvalidHandle = 6u, kErrNotEnoughMemory = 8u;
constexpr uint32_t kErrInvalidParameter = 87u, kErrCallNotImplemented = 120u, kErrInsufficientBuffer = 122u;
constexpr uint32_t kErrMoreData = 234u, kErrNoAccess = 998u, kErrUnknownRevision = 1305u;
constexpr uint32_t kErrInvalidSecurityDescr = 1338u, kErrInvalidWindow = 1400u, kErrInvalidPrinterName = 1801u;
constexpr uint32_t kHrOk = 0u, kHrNotImplemented = 0x80004001u, kHrPointer = 0x80004003u;
constexpr uint32_t kHrHandle = 0x80070006u, kHrInvalidArg = 0x80070057u, kSecUnsupported = 0x80090302u;
constexpr uint32_t kGdiError = 0xFFFFFFFFu, kCharExtraError = 0x80000000u, kFail = 0xFFFFFFFFu;
constexpr uint32_t kGdipOk = 0u, kGdipInvalidParameter = 2u, kGdipNotImplemented = 6u;
constexpr uint32_t kPixelFormat32bppArgb = 0x0026200Au;
constexpr uint32_t kHidInvalidPreparsed = 0xC0110001u;
constexpr uint32_t kDmlerrDllNotInitialized = 0x4003u, kDmlerrInvalidParam = 0x4006u, kDmlerrSysError = 0x400Fu;
constexpr uint32_t kMmsysBadDeviceId = 2u, kMmsysInvalHandle = 5u, kMmsysInvalParam = 11u;
constexpr uint32_t kJoyErrParms = 165u, kJoyErrUnplugged = 167u;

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

static uint32_t put_ansi(Rig& r, const std::string& s) {
    const uint32_t p = buf(r, static_cast<uint32_t>(s.size() + 1u));
    r.mem.write_bytes(p, s.c_str(), static_cast<uint32_t>(s.size() + 1u));
    return p;
}

static uint32_t put_wide(Rig& r, const std::u16string& s) {
    const uint32_t p = buf(r, static_cast<uint32_t>((s.size() + 1u) * 2u));
    for (size_t i = 0; i < s.size(); ++i) r.mem.w(p + static_cast<uint32_t>(i * 2u), s[i], 2u);
    r.mem.w(p + static_cast<uint32_t>(s.size() * 2u), 0u, 2u);
    return p;
}

static std::u16string read_wide_n(Rig& r, uint32_t p, uint32_t len) {
    std::u16string out;
    out.reserve(len);
    for (uint32_t i = 0; i < len; ++i) out.push_back(static_cast<char16_t>(r.mem.r(p + i * 2u, 2u)));
    return out;
}

static std::vector<uint32_t> zeros(size_t n) { return std::vector<uint32_t>(n, 0u); }

static std::vector<uint32_t> make_args(size_t n, size_t slot, uint32_t value) {
    std::vector<uint32_t> args = zeros(n);
    args[slot] = value;
    return args;
}

static void map_read_only(Rig& r) {
    if (!r.mem.range_accessible(kReadOnly, 0x1000u, PROT_R)) {
        r.mem.map(kReadOnly, 0x1000u, PROT_R | PROT_W);
        fill(r, kReadOnly, 0x1000u, 0xAAu);
        r.mem.protect(kReadOnly, 0x1000u, PROT_R);
    }
}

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
            std::printf("FAIL %s: %s!%s argc %u (want %u stdcall)\n", label, e.dll, e.name, it->second.argc, e.argc);
        }
    }
}

struct Case { const char* dll; const char* name; std::vector<uint32_t> args; uint32_t ret; uint32_t err; };

static void run_cases(Rig& r, const std::vector<Case>& cases) {
    for (const Case& k : cases) {
        const Outcome o = invoke(r, k.dll, k.name, k.args);
        ++checks;
        if (o.ret != k.ret || o.err != k.err) {
            ++failures;
            std::printf("FAIL %s!%s: ret 0x%x err %u, want ret 0x%x err %u\n",
                        k.dll, k.name, o.ret, o.err, k.ret, k.err);
        }
    }
}

static bool is_all_zero(Rig& r, uint32_t p, uint32_t n) {
    for (uint32_t i = 0; i < n; ++i) {
        if (r.mem.r8(p + i) != 0u) return false;
    }
    return true;
}

int main() {
    // ---- register_all() already binds all 105 exports; repeat registration is a no-op ----
    {
        Rig r;
        r.guest.register_all();
        const size_t before = r.reg.map.size();
        check_table(r.reg, "register_all");
        register_wave16_routes(r.guest);
        CHECK(r.reg.map.size() == before);
    }

    // ---- blank registry gets 105 routes and repeated calls are idempotent ----
    {
        Rig r;
        register_wave16_routes(r.guest);
        CHECK(r.reg.map.size() == 105u);
        check_table(r.reg, "blank");
        register_wave16_routes(r.guest);
        CHECK(r.reg.map.size() == 105u);
    }

    // ---- pre-bound routes are preserved ----
    {
        Rig r;
        r.reg.add("shlwapi.dll", "PathSkipRootA", Conv::Stdcall, 1u, [](Cpu&) -> uint32_t { return 0x12345678u; });
        r.reg.add("kernel32.dll", "GlobalGetAtomNameW", Conv::Stdcall, 3u, [](Cpu&) -> uint32_t { return 99u; });
        register_wave16_routes(r.guest);
        CHECK(r.reg.map.size() == 105u);
        check_table(r.reg, "pre-bound");
        CHECK(invoke(r, "shlwapi.dll", "PathSkipRootA", {0u}).ret == 0x12345678u);
        CHECK(invoke(r, "kernel32.dll", "GlobalGetAtomNameW", zeros(3)).ret == 99u);
    }

    // ---- GlobalGetAtomNameW + GlobalGetAtomNameA forwarding + double-registration safety ----
    {
        Rig r;
        r.guest.register_all();
        register_wave16_routes(r.guest);
        register_wave16_routes(r.guest);  // must not double-wrap GlobalAddAtomW / GlobalDeleteAtom
        map_read_only(r);

        const uint32_t mixed = put_wide(r, u"MixedCaseAtom");
        const uint32_t lower = put_wide(r, u"mixedcaseatom");
        const uint32_t out_w = buf(r, 64u);
        const uint32_t out_a = buf(r, 64u);

        const Outcome add1 = invoke(r, "kernel32.dll", "GlobalAddAtomW", {mixed});
        CHECK(add1.ret >= 0xC000u && add1.err == 0u);
        const Outcome get1 = invoke(r, "kernel32.dll", "GlobalGetAtomNameW", {add1.ret, out_w, 32u});
        CHECK(get1.ret == 13u && get1.err == 0u);
        CHECK(read_wide_n(r, out_w, 13u) == u"MixedCaseAtom" && r.mem.r(out_w + 26u, 2u) == 0u);

        // Case-insensitive duplicate keeps original casing and bumps refcount.
        const Outcome add2 = invoke(r, "kernel32.dll", "GlobalAddAtomW", {lower});
        CHECK(add2.ret == add1.ret && add2.err == 0u);
        CHECK(invoke(r, "kernel32.dll", "GlobalDeleteAtom", {add1.ret}).ret == 0u);
        fill(r, out_w, 64u, 0xAAu);
        const Outcome get2 = invoke(r, "kernel32.dll", "GlobalGetAtomNameW", {add1.ret, out_w, 32u});
        CHECK(get2.ret == 13u && get2.err == 0u && read_wide_n(r, out_w, 13u) == u"MixedCaseAtom");

        // GlobalGetAtomNameA forwards through GlobalGetAtomNameW once bound.
        fill(r, out_a, 64u, 0xAAu);
        const Outcome get_a = invoke(r, "kernel32.dll", "GlobalGetAtomNameA", {add1.ret, out_a, 32u});
        CHECK(get_a.ret == 13u && get_a.err == 0u && r.mem.read_cstr(out_a) == "MixedCaseAtom");

        // Truncation paths.
        fill(r, out_w, 64u, 0xAAu);
        const Outcome trunc5 = invoke(r, "kernel32.dll", "GlobalGetAtomNameW", {add1.ret, out_w, 5u});
        CHECK(trunc5.ret == 4u && trunc5.err == kErrMoreData);
        CHECK(read_wide_n(r, out_w, 4u) == u"Mixe" && r.mem.r(out_w + 8u, 2u) == 0u);
        const Outcome trunc1 = invoke(r, "kernel32.dll", "GlobalGetAtomNameW", {add1.ret, out_w, 1u});
        CHECK(trunc1.ret == 0u && trunc1.err == kErrMoreData && r.mem.r(out_w, 2u) == 0u);
        CHECK(invoke(r, "kernel32.dll", "GlobalGetAtomNameW", {add1.ret, out_w, 0u}).err == kErrMoreData);
        CHECK(invoke(r, "kernel32.dll", "GlobalGetAtomNameW", {add1.ret, out_w, 0xFFFFFFFFu}).err == kErrMoreData);

        // Bad buffer pointers.
        CHECK(invoke(r, "kernel32.dll", "GlobalGetAtomNameW", {add1.ret, 0u, 16u}).err == kErrInvalidParameter);
        CHECK(invoke(r, "kernel32.dll", "GlobalGetAtomNameW", {add1.ret, kUnmapped, 16u}).err == kErrInvalidParameter);
        CHECK(invoke(r, "kernel32.dll", "GlobalGetAtomNameW", {add1.ret, kWrap, 16u}).err == kErrInvalidParameter);
        const Outcome ro = invoke(r, "kernel32.dll", "GlobalGetAtomNameW", {add1.ret, kReadOnly, 16u});
        CHECK(ro.ret == 0u && ro.err == kErrInvalidParameter && r.mem.r32(kReadOnly) == 0xAAAAAAAAu);

        // Second delete removes atom completely (proves no double-wrap).
        CHECK(invoke(r, "kernel32.dll", "GlobalDeleteAtom", {add1.ret}).ret == 0u);
        CHECK(invoke(r, "kernel32.dll", "GlobalGetAtomNameW", {add1.ret, out_w, 32u}).err == kErrInvalidHandle);

        // Integer atoms, zero atom and unknown atom.
        for (const auto& pair : std::vector<std::pair<uint32_t, std::u16string>>{
                 {1u, u"#1"}, {42u, u"#42"}, {0xBFFFu, u"#49151"}}) {
            fill(r, out_w, 64u, 0xAAu);
            const Outcome gi = invoke(r, "kernel32.dll", "GlobalGetAtomNameW", {pair.first, out_w, 16u});
            CHECK(gi.ret == pair.second.size() && gi.err == 0u);
            CHECK(read_wide_n(r, out_w, gi.ret) == pair.second && r.mem.r(out_w + gi.ret * 2u, 2u) == 0u);
        }
        const Outcome ia = invoke(r, "kernel32.dll", "GlobalGetAtomNameA", {42u, out_a, 16u});
        CHECK(ia.ret == 3u && ia.err == 0u && r.mem.read_cstr(out_a) == "#42");
        CHECK(invoke(r, "kernel32.dll", "GlobalGetAtomNameW", {0u, out_w, 16u}).err == kErrInvalidHandle);
        CHECK(invoke(r, "kernel32.dll", "GlobalGetAtomNameW", {0xC123u, out_w, 16u}).err == kErrInvalidHandle);
    }

    // ---- GlobalAddAtomA and GlobalAddAtomW share one atom table on Guest ----
    {
        Rig r;
        register_wave6_routes(r.guest);
        const uint32_t out_w = buf(r, 64u), out_a = buf(r, 64u);
        const Outcome id_a = invoke(r, "kernel32.dll", "GlobalAddAtomA", {put_ansi(r, "PreAnsi")});
        r.guest.register_all();
        const Outcome id_w = invoke(r, "kernel32.dll", "GlobalAddAtomW", {put_wide(r, u"PostWide")});
        CHECK(id_a.ret == 0xC000u && id_w.ret == 0xC001u);
        const Outcome gw_a = invoke(r, "kernel32.dll", "GlobalGetAtomNameW", {id_a.ret, out_w, 32u});
        const Outcome ga_a = invoke(r, "kernel32.dll", "GlobalGetAtomNameA", {id_a.ret, out_a, 32u});
        CHECK(gw_a.ret == 7u && gw_a.err == 0u && read_wide_n(r, out_w, 7u) == u"PreAnsi");
        CHECK(ga_a.ret == 7u && ga_a.err == 0u && r.mem.read_cstr(out_a) == "PreAnsi");
        const Outcome gw_w = invoke(r, "kernel32.dll", "GlobalGetAtomNameW", {id_w.ret, out_w, 32u});
        const Outcome ga_w = invoke(r, "kernel32.dll", "GlobalGetAtomNameA", {id_w.ret, out_a, 32u});
        CHECK(gw_w.ret == 8u && gw_w.err == 0u && read_wide_n(r, out_w, 8u) == u"PostWide");
        CHECK(ga_w.ret == 8u && ga_w.err == 0u && r.mem.read_cstr(out_a) == "PostWide");
        // Deleting the ANSI-added atom removes it from the shared table.
        CHECK(invoke(r, "kernel32.dll", "GlobalDeleteAtom", {id_a.ret}).ret == 0u);
        const Outcome gw_gone = invoke(r, "kernel32.dll", "GlobalGetAtomNameW", {id_a.ret, out_w, 32u});
        CHECK(gw_gone.ret == 0u && gw_gone.err == kErrInvalidHandle);
        // Case-insensitive lookup finds the wide atom via ANSI.
        CHECK(invoke(r, "kernel32.dll", "GlobalAddAtomA", {put_ansi(r, "postwide")}).ret == id_w.ret);
        CHECK(invoke(r, "kernel32.dll", "GlobalDeleteAtom", {id_w.ret}).ret == 0u);
        CHECK(invoke(r, "kernel32.dll", "GlobalDeleteAtom", {id_w.ret}).ret == 0u);
        const Outcome gw_w_gone = invoke(r, "kernel32.dll", "GlobalGetAtomNameW", {id_w.ret, out_w, 32u});
        CHECK(gw_w_gone.ret == 0u && gw_w_gone.err == kErrInvalidHandle);
        // Latin-1 case folding matches across ANSI and wide atom routes.
        const Outcome id_l1 = invoke(r, "kernel32.dll", "GlobalAddAtomA", {put_ansi(r, "\xE9")});
        CHECK(id_l1.ret >= 0xC000u && id_l1.err == 0u);
        CHECK(invoke(r, "kernel32.dll", "GlobalFindAtomA", {put_ansi(r, "\xE9")}).ret == id_l1.ret);
        CHECK(invoke(r, "kernel32.dll", "GlobalFindAtomA", {put_ansi(r, "\xC9")}).ret == id_l1.ret);
        CHECK(invoke(r, "kernel32.dll", "GlobalFindAtomW", {put_wide(r, u"\u00E9")}).ret == id_l1.ret);
        CHECK(invoke(r, "kernel32.dll", "GlobalFindAtomW", {put_wide(r, u"\u00C9")}).ret == id_l1.ret);
        CHECK(invoke(r, "kernel32.dll", "GlobalAddAtomW", {put_wide(r, u"\u00C9")}).ret == id_l1.ret);
        fill(r, out_w, 64u, 0xAAu);
        const Outcome gw_l1 = invoke(r, "kernel32.dll", "GlobalGetAtomNameW", {id_l1.ret, out_w, 32u});
        CHECK(gw_l1.ret == 1u && gw_l1.err == 0u && read_wide_n(r, out_w, 1u) == u"\u00E9");
        CHECK(invoke(r, "kernel32.dll", "GlobalDeleteAtom", {id_l1.ret}).ret == 0u);
        CHECK(invoke(r, "kernel32.dll", "GlobalDeleteAtom", {id_l1.ret}).ret == 0u);
        const Outcome gw_l1_gone = invoke(r, "kernel32.dll", "GlobalGetAtomNameW", {id_l1.ret, out_w, 32u});
        CHECK(gw_l1_gone.ret == 0u && gw_l1_gone.err == kErrInvalidHandle);
        // GlobalAddAtomA integer rejection is preserved.
        const Outcome int_a = invoke(r, "kernel32.dll", "GlobalAddAtomA", {42u});
        CHECK(int_a.ret == 0u && int_a.err == kErrInvalidParameter);
    }

    // ---- PathSkipRootA ----
    {
        Rig r;
        register_wave16_routes(r.guest);
        const auto check_skip = [&r](const std::string& in, const char* want) {
            const uint32_t p = put_ansi(r, in);
            const Outcome o = invoke(r, "shlwapi.dll", "PathSkipRootA", {p});
            if (want == nullptr) {
                CHECK(o.ret == 0u);
            } else {
                CHECK(o.ret != 0u && r.mem.read_cstr(o.ret) == want);
            }
        };
        check_skip("C:\\dir\\file", "dir\\file");
        check_skip("C:\\", "");
        check_skip("C:rel", "rel");
        check_skip("C:", "");
        check_skip("c:\\a", "a");
        check_skip("\\dir", "dir");
        check_skip("\\", "");
        check_skip("\\\\srv\\shr\\a\\b", "a\\b");
        check_skip("\\\\srv\\shr", "");
        check_skip("", nullptr);
        check_skip("rel\\path", nullptr);
        check_skip("/", nullptr);
        check_skip("\\\\", nullptr);
        check_skip("\\\\\\a", nullptr);
        check_skip("\\\\srv", nullptr);
        check_skip("\\\\srv\\", nullptr);
        check_skip("\\\\srv\\\\a", nullptr);
        check_skip("1:\\a", nullptr);
        CHECK(invoke(r, "shlwapi.dll", "PathSkipRootA", {0u}).ret == 0u);
        CHECK(invoke(r, "shlwapi.dll", "PathSkipRootA", {kUnmapped}).ret == 0u);
        CHECK(invoke(r, "shlwapi.dll", "PathSkipRootA", {kWrap}).ret == 0u);
    }

    // ---- GetTextExtentPointW (forwarded and fallback) ----
    {
        Rig r;
        r.guest.register_all();
        register_wave16_routes(r.guest);
        map_read_only(r);
        const uint32_t hdc = invoke(r, "gdi32.dll", "CreateCompatibleDC", {0u}).ret;
        const uint32_t sz = buf(r, 8u);
        const uint32_t text = put_wide(r, u"Hello");

        Outcome o = invoke(r, "gdi32.dll", "GetTextExtentPointW", {hdc, text, 5u, sz});
        CHECK(o.ret == 1u && o.err == 0u && r.mem.r32(sz) == 40u && r.mem.r32(sz + 4u) == 16u);
        const uint32_t face = put_wide(r, u"Test");
        const uint32_t font = invoke(r, "gdi32.dll", "CreateFontW",
                                     {20u, 12u, 0u, 0u, 400u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, face}).ret;
        CHECK(font != 0u);
        invoke(r, "gdi32.dll", "SelectObject", {hdc, font});
        o = invoke(r, "gdi32.dll", "GetTextExtentPointW", {hdc, text, 5u, sz});
        CHECK(o.ret == 1u && r.mem.r32(sz) == 60u && r.mem.r32(sz + 4u) == 20u);
        o = invoke(r, "gdi32.dll", "GetTextExtentPointW", {hdc, 0u, 0u, sz});
        CHECK(o.ret == 1u && r.mem.r32(sz) == 0u && r.mem.r32(sz + 4u) == 20u);

        CHECK(invoke(r, "gdi32.dll", "GetTextExtentPointW", {hdc, text, 0xFFFFFFFFu, sz}).err == kErrInvalidParameter);
        CHECK(invoke(r, "gdi32.dll", "GetTextExtentPointW", {kHdcMissing, text, 5u, sz}).err == kErrInvalidHandle);
        CHECK(invoke(r, "gdi32.dll", "GetTextExtentPointW", {hdc, text, 5u, 0u}).err == kErrInvalidParameter);
        CHECK(invoke(r, "gdi32.dll", "GetTextExtentPointW", {hdc, text, 5u, kReadOnly}).err == kErrInvalidParameter);
        CHECK(invoke(r, "gdi32.dll", "GetTextExtentPointW", {hdc, text, 5u, kWrap}).err == kErrInvalidParameter);
        CHECK(invoke(r, "gdi32.dll", "GetTextExtentPointW", {hdc, kUnmapped, 5u, sz}).err == kErrInvalidParameter);
        CHECK(invoke(r, "gdi32.dll", "GetTextExtentPointW", {hdc, kWrap, 5u, sz}).err == kErrInvalidParameter);

        // Blank-registry fallback path.
        Rig b;
        register_wave16_routes(b.guest);
        b.guest.gdi_dcs[kHdcKnown];
        const uint32_t bsz = buf(b, 8u);
        const uint32_t btxt = put_wide(b, u"ABCD");
        const Outcome bo = invoke(b, "gdi32.dll", "GetTextExtentPointW", {kHdcKnown, btxt, 4u, bsz});
        CHECK(bo.ret == 1u && bo.err == 0u && b.mem.r32(bsz) == 32u && b.mem.r32(bsz + 4u) == 16u);
        CHECK(invoke(b, "gdi32.dll", "GetTextExtentPointW", {kHdcMissing, btxt, 4u, bsz}).err == kErrInvalidHandle);
        CHECK(invoke(b, "gdi32.dll", "GetTextExtentPointW", {kHdcKnown, kUnmapped, 4u, bsz}).err == kErrInvalidParameter);
    }

    // ---- CharToOemW ----
    {
        Rig r;
        register_wave16_routes(r.guest);
        map_read_only(r);
        const uint32_t out = buf(r, 64u);

        const uint32_t ascii = put_wide(r, u"Hello");
        Outcome o = invoke(r, "user32.dll", "CharToOemW", {ascii, out});
        CHECK(o.ret == 1u && o.err == 0u && r.mem.read_cstr(out) == "Hello");

        const uint32_t empty = put_wide(r, u"");
        o = invoke(r, "user32.dll", "CharToOemW", {empty, out});
        CHECK(o.ret == 1u && r.mem.r8(out) == 0u);

        // CP437 characters, Latin best-fit ('A'), and unmappable CJK ('?').
        const uint32_t special = put_wide(r, std::u16string{0x00E9u, 0x00FCu, 0x00C7u, 0x2500u, 0x00A3u, 0x00C0u, 0x4E2Du});
        o = invoke(r, "user32.dll", "CharToOemW", {special, out});
        const uint8_t want[] = {0x82u, 0x81u, 0x80u, 0xC4u, 0x9Cu, 'A', '?', 0u};
        CHECK(o.ret == 1u);
        for (uint32_t i = 0; i < sizeof want; ++i) CHECK(r.mem.r8(out + i) == want[i]);

        // In-place conversion.
        const uint32_t inplace = put_wide(r, u"Test");
        o = invoke(r, "user32.dll", "CharToOemW", {inplace, inplace});
        CHECK(o.ret == 1u && r.mem.read_cstr(inplace) == "Test");

        CHECK(invoke(r, "user32.dll", "CharToOemW", {0u, out}).err == kErrInvalidParameter);
        CHECK(invoke(r, "user32.dll", "CharToOemW", {kUnmapped, out}).err == kErrInvalidParameter);
        CHECK(invoke(r, "user32.dll", "CharToOemW", {kWrap, out}).err == kErrInvalidParameter);
        CHECK(invoke(r, "user32.dll", "CharToOemW", {ascii, 0u}).err == kErrInvalidParameter);
        CHECK(invoke(r, "user32.dll", "CharToOemW", {ascii, kReadOnly}).err == kErrInvalidParameter);
        CHECK(invoke(r, "user32.dll", "CharToOemW", {ascii, kWrap}).err == kErrInvalidParameter);
    }

    // ---- GetLayout / SetLayout with 4096-entry cap and dead-DC reclamation ----
    {
        Rig r;
        r.guest.register_all();
        register_wave16_routes(r.guest);
        const uint32_t hdc = invoke(r, "gdi32.dll", "CreateCompatibleDC", {0u}).ret;
        CHECK(invoke(r, "gdi32.dll", "GetLayout", {hdc}).ret == 0u);
        CHECK(invoke(r, "gdi32.dll", "SetLayout", {hdc, 1u}).ret == 0u);
        CHECK(invoke(r, "gdi32.dll", "GetLayout", {hdc}).ret == 1u);
        CHECK(invoke(r, "gdi32.dll", "SetLayout", {hdc, 9u}).ret == 1u);
        CHECK(invoke(r, "gdi32.dll", "GetLayout", {hdc}).ret == 9u);
        CHECK(invoke(r, "gdi32.dll", "SetLayout", {hdc, 8u}).ret == 9u);
        CHECK(invoke(r, "gdi32.dll", "GetLayout", {hdc}).ret == 8u);
        for (uint32_t invalid : {2u, 4u, 0x10u, 0xFFFFFFFFu}) {
            const Outcome bad = invoke(r, "gdi32.dll", "SetLayout", {hdc, invalid});
            CHECK(bad.ret == kGdiError && bad.err == kErrInvalidParameter);
        }
        CHECK(invoke(r, "gdi32.dll", "GetLayout", {hdc}).ret == 8u);
        CHECK(invoke(r, "gdi32.dll", "SetLayout", {hdc, 0u}).ret == 8u);
        CHECK(invoke(r, "gdi32.dll", "GetLayout", {kHdcMissing}).ret == kGdiError);
        CHECK(invoke(r, "gdi32.dll", "GetLayout", {0u}).err == kErrInvalidHandle);
        CHECK(invoke(r, "gdi32.dll", "SetLayout", {kHdcMissing, 1u}).err == kErrInvalidHandle);
        CHECK(invoke(r, "gdi32.dll", "DeleteDC", {hdc}).ret == 1u);

        // 4200 create-set-delete cycles reclaim dead entries at the 4096 cap.
        for (uint32_t i = 0; i < 4200u; ++i) {
            const uint32_t d = invoke(r, "gdi32.dll", "CreateCompatibleDC", {0u}).ret;
            CHECK(invoke(r, "gdi32.dll", "SetLayout", {d, 1u}).ret == 0u);
            CHECK(invoke(r, "gdi32.dll", "DeleteDC", {d}).ret == 1u);
        }
        // 4096 live DCs fill the cap; the 4097th fails until one is deleted.
        std::vector<uint32_t> live;
        for (uint32_t i = 0; i < 4096u; ++i) {
            const uint32_t d = invoke(r, "gdi32.dll", "CreateCompatibleDC", {0u}).ret;
            live.push_back(d);
            CHECK(invoke(r, "gdi32.dll", "SetLayout", {d, 1u}).ret == 0u);
        }
        const uint32_t extra = invoke(r, "gdi32.dll", "CreateCompatibleDC", {0u}).ret;
        const Outcome full = invoke(r, "gdi32.dll", "SetLayout", {extra, 1u});
        CHECK(full.ret == kGdiError && full.err == kErrNotEnoughMemory);
        CHECK(invoke(r, "gdi32.dll", "DeleteDC", {live[0]}).ret == 1u);
        CHECK(invoke(r, "gdi32.dll", "SetLayout", {extra, 1u}).ret == 0u);
    }

    // ---- InitializeAcl and GetSecurityDescriptorSacl ----
    {
        Rig r;
        r.guest.register_all();
        register_wave16_routes(r.guest);
        map_read_only(r);

        const uint32_t acl = buf(r, 32u);
        Outcome o = invoke(r, "advapi32.dll", "InitializeAcl", {acl, 15u, 2u});
        CHECK(o.ret == 1u && o.err == 0u && r.mem.r8(acl) == 2u && r.mem.r(acl + 2u, 2u) == 12u);
        CHECK(r.mem.r(acl + 4u, 2u) == 0u && r.mem.r(acl + 6u, 2u) == 0u);
        CHECK(invoke(r, "advapi32.dll", "InitializeAcl", {acl, 8u, 4u}).ret == 1u);
        CHECK(invoke(r, "advapi32.dll", "InitializeAcl", {acl, 7u, 2u}).err == kErrInsufficientBuffer);
        CHECK(invoke(r, "advapi32.dll", "InitializeAcl", {acl, 0x10000u, 2u}).err == kErrInvalidParameter);
        CHECK(invoke(r, "advapi32.dll", "InitializeAcl", {acl, 16u, 1u}).err == kErrUnknownRevision);
        CHECK(invoke(r, "advapi32.dll", "InitializeAcl", {acl, 16u, 5u}).err == kErrUnknownRevision);
        CHECK(invoke(r, "advapi32.dll", "InitializeAcl", {kReadOnly, 16u, 2u}).err == kErrInvalidParameter);
        CHECK(invoke(r, "advapi32.dll", "InitializeAcl", {kUnmapped, 16u, 2u}).err == kErrInvalidParameter);
        CHECK(invoke(r, "advapi32.dll", "InitializeAcl", {kWrap, 16u, 2u}).err == kErrInvalidParameter);

        const uint32_t sd = buf(r, 20u), present = buf(r, 4u), sacl_out = buf(r, 4u), defaulted = buf(r, 4u);
        CHECK(invoke(r, "advapi32.dll", "InitializeSecurityDescriptor", {sd, 1u}).ret == 1u);
        r.mem.w32(present, 1u);
        o = invoke(r, "advapi32.dll", "GetSecurityDescriptorSacl", {sd, present, 0u, 0u});
        CHECK(o.ret == 1u && o.err == 0u && r.mem.r32(present) == 0u);
        r.mem.w32(present, 1u);
        r.mem.w32(sacl_out, 0xAAAAAAAAu);
        r.mem.w32(defaulted, 0xAAAAAAAAu);
        o = invoke(r, "advapi32.dll", "GetSecurityDescriptorSacl", {sd, present, sacl_out, defaulted});
        CHECK(o.ret == 1u && o.err == 0u && r.mem.r32(present) == 0u && r.mem.r32(sacl_out) == 0u &&
              r.mem.r32(defaulted) == 0u);

        // Absolute SD with SE_SACL_PRESENT and SE_SACL_DEFAULTED.
        r.mem.w(sd + 2u, 0x0030u, 2u);
        r.mem.w32(sd + 12u, acl);
        o = invoke(r, "advapi32.dll", "GetSecurityDescriptorSacl", {sd, present, sacl_out, defaulted});
        CHECK(o.ret == 1u && r.mem.r32(present) == 1u && r.mem.r32(sacl_out) == acl && r.mem.r32(defaulted) == 1u);

        // Self-relative SD with offset and with wrap-around offset.
        r.mem.w(sd + 2u, 0x8010u, 2u);
        r.mem.w32(sd + 12u, 0x20u);
        o = invoke(r, "advapi32.dll", "GetSecurityDescriptorSacl", {sd, present, sacl_out, defaulted});
        CHECK(o.ret == 1u && r.mem.r32(present) == 1u && r.mem.r32(sacl_out) == sd + 0x20u && r.mem.r32(defaulted) == 0u);
        r.mem.w32(sd + 12u, 0xFFFFFFF8u);
        r.mem.w32(present, 0x55u);
        o = invoke(r, "advapi32.dll", "GetSecurityDescriptorSacl", {sd, present, sacl_out, defaulted});
        CHECK(o.ret == 0u && o.err == kErrInvalidSecurityDescr && r.mem.r32(present) == 0x55u);

        r.mem.w8(sd, 2u);
        CHECK(invoke(r, "advapi32.dll", "GetSecurityDescriptorSacl", {sd, present, sacl_out, defaulted}).err == kErrUnknownRevision);
        CHECK(invoke(r, "advapi32.dll", "GetSecurityDescriptorSacl", {kUnmapped, present, sacl_out, defaulted}).err == kErrInvalidParameter);
        CHECK(invoke(r, "advapi32.dll", "GetSecurityDescriptorSacl", {sd, kReadOnly, sacl_out, defaulted}).err == kErrInvalidParameter);
    }

    // ---- GetFileTitleA ----
    {
        Rig r;
        register_wave16_routes(r.guest);
        map_read_only(r);
        const uint32_t path = put_ansi(r, "C:\\dir\\doc.txt");
        const uint32_t out = buf(r, 32u);
        CHECK(invoke(r, "comdlg32.dll", "GetFileTitleA", {path, out, 32u}).ret == 0u);
        CHECK(r.mem.read_cstr(out) == "doc.txt");
        CHECK(invoke(r, "comdlg32.dll", "GetFileTitleA", {path, out, 4u}).ret == 8u);
        CHECK(invoke(r, "comdlg32.dll", "GetFileTitleA", {put_ansi(r, "dir\\*.txt"), out, 32u}).ret == kFail);
        CHECK(invoke(r, "comdlg32.dll", "GetFileTitleA", {put_ansi(r, "a[0]"), out, 32u}).ret == kFail);
        CHECK(invoke(r, "comdlg32.dll", "GetFileTitleA", {put_ansi(r, "C:\\dir\\"), out, 32u}).ret == kFail);
        CHECK(invoke(r, "comdlg32.dll", "GetFileTitleA", {put_ansi(r, ""), out, 32u}).ret == kFail);
        CHECK(invoke(r, "comdlg32.dll", "GetFileTitleA", {0u, out, 32u}).ret == kFail);
        CHECK(invoke(r, "comdlg32.dll", "GetFileTitleA", {kUnmapped, out, 32u}).ret == kFail);
        CHECK(invoke(r, "comdlg32.dll", "GetFileTitleA", {path, kReadOnly, 32u}).ret == kFail);
    }

    // ---- CreatePenIndirect, CreateBitmapIndirect, SetPixelV, GetTextCharacterExtra ----
    {
        Rig r;
        r.guest.register_all();
        register_wave16_routes(r.guest);

        const uint32_t lp = buf(r, 16u);
        r.mem.w32(lp, 0u);
        r.mem.w32(lp + 4u, 2u);
        r.mem.w32(lp + 12u, 0x00112233u);
        const uint32_t pen = invoke(r, "gdi32.dll", "CreatePenIndirect", {lp}).ret;
        CHECK(pen != 0u && r.guest.gdi_objects.count(pen) != 0);
        CHECK(invoke(r, "gdi32.dll", "DeleteObject", {pen}).ret == 1u);
        CHECK(invoke(r, "gdi32.dll", "CreatePenIndirect", {kUnmapped}).err == kErrInvalidParameter);

        const uint32_t bm = buf(r, 24u);
        r.mem.w32(bm + 4u, 4u);
        r.mem.w32(bm + 8u, 4u);
        r.mem.w(bm + 16u, 1u, 2u);
        r.mem.w(bm + 18u, 32u, 2u);
        const uint32_t bmp = invoke(r, "gdi32.dll", "CreateBitmapIndirect", {bm}).ret;
        CHECK(bmp != 0u && r.guest.gdi_objects.count(bmp) != 0);
        const uint32_t bits = buf(r, 64u);
        r.mem.w32(bm + 20u, bits);
        const uint32_t bmp2 = invoke(r, "gdi32.dll", "CreateBitmapIndirect", {bm}).ret;
        CHECK(bmp2 != 0u);
        r.mem.w32(bm + 20u, kUnmapped);
        CHECK(invoke(r, "gdi32.dll", "CreateBitmapIndirect", {bm}).err == kErrInvalidParameter);
        r.mem.w(bm + 18u, 3u, 2u);
        r.mem.w32(bm + 20u, 0u);
        CHECK(invoke(r, "gdi32.dll", "CreateBitmapIndirect", {bm}).err == kErrInvalidParameter);

        const uint32_t hdc = invoke(r, "gdi32.dll", "CreateCompatibleDC", {0u}).ret;
        invoke(r, "gdi32.dll", "SelectObject", {hdc, bmp});
        CHECK(invoke(r, "gdi32.dll", "SetPixelV", {hdc, 1u, 2u, 0x00336699u}).ret == 1u);
        CHECK(invoke(r, "gdi32.dll", "GetPixel", {hdc, 1u, 2u}).ret == 0x00336699u);
        CHECK(invoke(r, "gdi32.dll", "SetPixelV", {hdc, 99u, 99u, 0x00112233u}).ret == 0u);
        CHECK(invoke(r, "gdi32.dll", "SetPixelV", {kHdcMissing, 0u, 0u, 0u}).err == kErrInvalidHandle);

        CHECK(invoke(r, "gdi32.dll", "GetTextCharacterExtra", {hdc}).ret == 0u);
        const Outcome ce = invoke(r, "gdi32.dll", "GetTextCharacterExtra", {kHdcMissing});
        CHECK(ce.ret == kCharExtraError && ce.err == kErrInvalidHandle);
    }

    // ---- GdipDrawImageI and GdipGetImagePixelFormat (bound GDI+ backend and blank registry) ----
    {
        Rig r;
        r.guest.register_all();
        register_wave16_routes(r.guest);
        map_read_only(r);
        const uint32_t src_out = buf(r, 4u), dst_out = buf(r, 4u), gfx_out = buf(r, 4u), fmt_out = buf(r, 4u), px = buf(r, 4u);
        CHECK(invoke(r, "gdiplus.dll", "GdipCreateBitmapFromScan0", {2u, 2u, 8u, kPixelFormat32bppArgb, 0u, src_out}).ret == kGdipOk);
        CHECK(invoke(r, "gdiplus.dll", "GdipCreateBitmapFromScan0", {4u, 4u, 16u, kPixelFormat32bppArgb, 0u, dst_out}).ret == kGdipOk);
        const uint32_t src = r.mem.r32(src_out), dst = r.mem.r32(dst_out);
        CHECK(invoke(r, "gdiplus.dll", "GdipGetImageGraphicsContext", {dst, gfx_out}).ret == kGdipOk);
        const uint32_t gfx = r.mem.r32(gfx_out);
        CHECK(invoke(r, "gdiplus.dll", "GdipBitmapSetPixel", {src, 0u, 0u, 0xFF112233u}).ret == kGdipOk);
        CHECK(invoke(r, "gdiplus.dll", "GdipDrawImageI", {gfx, src, 1u, 1u}).ret == kGdipOk);
        CHECK(invoke(r, "gdiplus.dll", "GdipBitmapGetPixel", {dst, 1u, 1u, px}).ret == kGdipOk);
        CHECK(r.mem.r32(px) == 0xFF112233u);
        fill(r, fmt_out, 4u, 0xAAu);
        CHECK(invoke(r, "gdiplus.dll", "GdipGetImagePixelFormat", {src, fmt_out}).ret == kGdipNotImplemented);
        CHECK(r.mem.r32(fmt_out) == 0u);
        CHECK(invoke(r, "gdiplus.dll", "GdipGetImagePixelFormat", {0x1234u, fmt_out}).ret == kGdipInvalidParameter);
        CHECK(invoke(r, "gdiplus.dll", "GdipGetImagePixelFormat", {src, 0u}).ret == kGdipInvalidParameter);
        CHECK(invoke(r, "gdiplus.dll", "GdipGetImagePixelFormat", {src, kReadOnly}).ret == kGdipInvalidParameter);
        CHECK(r.mem.r32(kReadOnly) == 0xAAAAAAAAu);
        CHECK(invoke(r, "gdiplus.dll", "GdipDrawImageI", {0u, src, 0u, 0u}).ret == kGdipInvalidParameter);

        Rig b;
        register_wave16_routes(b.guest);
        const uint32_t bfmt = buf(b, 4u);
        fill(b, bfmt, 4u, 0xAAu);
        CHECK(invoke(b, "gdiplus.dll", "GdipDrawImageI", {1u, 2u, 0u, 0u}).ret == kGdipNotImplemented);
        CHECK(invoke(b, "gdiplus.dll", "GdipGetImagePixelFormat", {1u, bfmt}).ret == kGdipNotImplemented);
        CHECK(b.mem.r32(bfmt) == 0u);
    }

    // ---- SHGetDiskFreeSpaceExW, DefFrameProcW, FlashWindow, CopyStgMedium ----
    {
        Rig r;
        r.guest.register_all();
        register_wave16_routes(r.guest);
        r.host.window_handles[kWindowKnown] = 0x5678u;
        map_read_only(r);

        CHECK(invoke(r, "shell32.dll", "SHGetDiskFreeSpaceExW", {kUnmapped, 0u, 0u, 0u}).err == kErrInvalidParameter);
        CHECK(invoke(r, "shell32.dll", "SHGetDiskFreeSpaceExW", {0u, kReadOnly, 0u, 0u}).err == kErrInvalidParameter);
        // Valid call forwards to GetDiskFreeSpaceExW (which fails honestly offline with no file backend).
        const uint32_t free_bytes = buf(r, 8u);
        const Outcome df = invoke(r, "shell32.dll", "SHGetDiskFreeSpaceExW", {put_wide(r, u"C:\\"), free_bytes, 0u, 0u});
        CHECK(df.ret == 0u && df.err != kErrInvalidParameter);

        CHECK(invoke(r, "user32.dll", "DefFrameProcW", {kWindowKnown, 0x99u, 0u, 0u, 0u}).err == kErrCallNotImplemented);
        CHECK(invoke(r, "user32.dll", "DefFrameProcW", {kWindowKnown, 0u, 0u, 0u, 0u}).ret == 0u);
        CHECK(invoke(r, "user32.dll", "FlashWindow", {kWindowKnown, 1u}).ret == 0u);
        CHECK(invoke(r, "user32.dll", "FlashWindow", {kWindowKnown, 1u}).err == 0u);
        CHECK(invoke(r, "user32.dll", "FlashWindow", {kWindowMissing, 1u}).err == kErrInvalidWindow);

        const uint32_t s = buf(r, 12u), d = buf(r, 12u);
        fill(r, d, 12u, 0xAAu);
        CHECK(invoke(r, "urlmon.dll", "CopyStgMedium", {s, d}).ret == kHrOk && is_all_zero(r, d, 12u));
        CHECK(invoke(r, "urlmon.dll", "CopyStgMedium", {s, s}).ret == kHrOk && is_all_zero(r, s, 12u));
        r.mem.w32(s, 1u);
        fill(r, d, 12u, 0xAAu);
        CHECK(invoke(r, "urlmon.dll", "CopyStgMedium", {s, d}).ret == kHrNotImplemented && is_all_zero(r, d, 12u));
        CHECK(invoke(r, "urlmon.dll", "CopyStgMedium", {0u, d}).ret == kHrPointer);
        CHECK(invoke(r, "urlmon.dll", "CopyStgMedium", {s, kReadOnly}).ret == kHrInvalidArg);
    }

    // ---- all remaining fail-closed, dialog, DDEML, HID, OLE, WinHTTP, WinMM, Winspool and output-zeroing routes ----
    {
        Rig r;
        register_wave16_routes(r.guest);
        r.host.window_handles[kWindowKnown] = 0x5678u;
        r.guest.gdi_dcs[kHdcKnown];
        map_read_only(r);

        const uint32_t fr_bad = buf(r, 40u), fr_ok = buf(r, 40u), ps_ok = buf(r, 84u);
        r.mem.w32(fr_ok, 40u);
        r.mem.w32(ps_ok, 84u);
        const uint32_t uc_ok = buf(r, 60u);
        r.mem.w32(uc_ok, 60u);
        const uint32_t msg = buf(r, 28u);
        const uint32_t url = put_wide(r, u"http://example.invalid");

        run_cases(r, {
            // comdlg32.dll
            {"comdlg32.dll", "FindTextW", {fr_bad}, 0u, kErrInvalidParameter},
            {"comdlg32.dll", "FindTextW", {fr_ok}, 0u, kErrCallNotImplemented},
            {"comdlg32.dll", "ReplaceTextW", {fr_ok}, 0u, kErrCallNotImplemented},
            {"comdlg32.dll", "PageSetupDlgW", {0u}, 0u, kErrInvalidParameter},
            {"comdlg32.dll", "PageSetupDlgW", {ps_ok}, 0u, kErrCallNotImplemented},
            // crypt32.dll (CertVerifyTimeValidity must return -1, never 0)
            {"crypt32.dll", "CertAddStoreToCollection", zeros(4), 0u, kErrCallNotImplemented},
            {"crypt32.dll", "CertCompareCertificate", zeros(3), 0u, kErrCallNotImplemented},
            {"crypt32.dll", "CertCreateCertificateContext", zeros(3), 0u, kErrCallNotImplemented},
            {"crypt32.dll", "CertFindRDNAttr", zeros(2), 0u, kErrCallNotImplemented},
            {"crypt32.dll", "CertNameToStrW", zeros(5), 0u, kErrCallNotImplemented},
            {"crypt32.dll", "CertVerifyRevocation", zeros(7), 0u, kErrCallNotImplemented},
            {"crypt32.dll", "CertVerifySubjectCertificateContext", zeros(3), 0u, kErrCallNotImplemented},
            {"crypt32.dll", "CertVerifyTimeValidity", zeros(2), kFail, kErrCallNotImplemented},
            {"crypt32.dll", "CryptEncodeObjectEx", zeros(7), 0u, kErrCallNotImplemented},
            {"crypt32.dll", "CryptGetMessageCertificates", zeros(5), 0u, kErrCallNotImplemented},
            // gdi32.dll
            {"gdi32.dll", "CopyEnhMetaFileW", zeros(2), 0u, kErrInvalidHandle},
            {"gdi32.dll", "CreateRoundRectRgn", zeros(6), 0u, kErrCallNotImplemented},
            {"gdi32.dll", "ExtFloodFill", zeros(5), 0u, kErrInvalidHandle},
            {"gdi32.dll", "ExtFloodFill", make_args(5, 0, kHdcKnown), 0u, kErrCallNotImplemented},
            {"gdi32.dll", "FillPath", zeros(1), 0u, kErrInvalidHandle},
            {"gdi32.dll", "FillPath", {kHdcKnown}, 0u, kErrCallNotImplemented},
            {"gdi32.dll", "FillRgn", zeros(3), 0u, kErrInvalidHandle},
            {"gdi32.dll", "FrameRgn", zeros(5), 0u, kErrInvalidHandle},
            {"gdi32.dll", "GetBoundsRect", make_args(3, 0, kHdcKnown), 0u, kErrCallNotImplemented},
            {"gdi32.dll", "GetDIBColorTable", make_args(4, 0, kHdcKnown), 0u, kErrCallNotImplemented},
            {"gdi32.dll", "GetICMProfileA", make_args(3, 0, kHdcKnown), 0u, kErrCallNotImplemented},
            {"gdi32.dll", "GetMetaFileBitsEx", zeros(3), 0u, kErrInvalidHandle},
            {"gdi32.dll", "GetRegionData", zeros(3), 0u, kErrInvalidHandle},
            {"gdi32.dll", "GetWinMetaFileBits", zeros(5), 0u, kErrInvalidHandle},
            {"gdi32.dll", "PtInRegion", zeros(3), 0u, kErrInvalidHandle},
            {"gdi32.dll", "RoundRect", make_args(7, 0, kHdcKnown), 0u, kErrCallNotImplemented},
            {"gdi32.dll", "SetMetaFileBitsEx", zeros(2), 0u, kErrCallNotImplemented},
            {"gdi32.dll", "SetWinMetaFileBits", zeros(4), 0u, kErrCallNotImplemented},
            // gdiplus.dll
            {"gdiplus.dll", "GdipBitmapUnlockBits", zeros(2), kGdipInvalidParameter, 0u},
            {"gdiplus.dll", "GdipBitmapUnlockBits", {1u, 2u}, kGdipNotImplemented, 0u},
            {"gdiplus.dll", "GdipGetImagePalette", {1u, buf(r, 16u), 0u}, kGdipInvalidParameter, 0u},
            {"gdiplus.dll", "GdipGetImagePalette", {1u, buf(r, 16u), 16u}, kGdipNotImplemented, 0u},
            {"gdiplus.dll", "GdipSetInterpolationMode", {0u, 0u}, kGdipInvalidParameter, 0u},
            {"gdiplus.dll", "GdipSetInterpolationMode", {1u, 8u}, kGdipInvalidParameter, 0u},
            {"gdiplus.dll", "GdipSetInterpolationMode", {1u, 7u}, kGdipNotImplemented, 0u},
            // hid.dll
            {"hid.dll", "HidD_GetAttributes", zeros(2), 0u, kErrInvalidHandle},
            {"hid.dll", "HidD_GetIndexedString", zeros(4), 0u, kErrInvalidHandle},
            {"hid.dll", "HidD_GetManufacturerString", zeros(3), 0u, kErrInvalidHandle},
            {"hid.dll", "HidP_InitializeReportForID", zeros(5), kHidInvalidPreparsed, 0u},
            {"hid.dll", "HidP_SetUsageValue", zeros(8), kHidInvalidPreparsed, 0u},
            {"hid.dll", "HidP_SetUsageValueArray", zeros(9), kHidInvalidPreparsed, 0u},
            // ole32.dll
            {"ole32.dll", "CreateBindCtx", {1u, buf(r, 4u)}, kHrInvalidArg, 0u},
            {"ole32.dll", "CreateBindCtx", {0u, 0u}, kHrPointer, 0u},
            {"ole32.dll", "IsAccelerator", {0u, 0u, msg, 0u}, 0u, kErrInvalidParameter},
            {"ole32.dll", "IsAccelerator", {0u, 1u, msg, 0u}, 0u, kErrInvalidHandle},
            {"ole32.dll", "IsAccelerator", {1u, 1u, msg, 0u}, 0u, kErrCallNotImplemented},
            {"ole32.dll", "OleCreate", zeros(7), kHrPointer, 0u},
            {"ole32.dll", "OleCreateMenuDescriptor", zeros(2), 0u, kErrCallNotImplemented},
            {"ole32.dll", "OleDestroyMenuDescriptor", {0u}, kHrInvalidArg, 0u},
            {"ole32.dll", "OleDestroyMenuDescriptor", {1u}, kHrHandle, 0u},
            {"ole32.dll", "OleSetContainedObject", {0u, 1u}, kHrInvalidArg, 0u},
            {"ole32.dll", "OleSetContainedObject", {1u, 1u}, kHrNotImplemented, 0u},
            {"ole32.dll", "OleTranslateAccelerator", {0u, 1u, 1u}, kHrInvalidArg, 0u},
            {"ole32.dll", "OleTranslateAccelerator", {1u, 1u, 1u}, kHrNotImplemented, 0u},
            // secur32.dll
            {"secur32.dll", "QueryContextAttributesA", zeros(3), kSecUnsupported, 0u},
            // shell32.dll
            {"shell32.dll", "SHGetDesktopFolder", {kReadOnly}, kHrInvalidArg, 0u},
            {"shell32.dll", "SHGetFileInfoA", zeros(5), 0u, kErrCallNotImplemented},
            {"shell32.dll", "SHGetFileInfoW", zeros(5), 0u, kErrCallNotImplemented},
            // user32.dll
            {"user32.dll", "ChildWindowFromPoint", make_args(3, 0, kWindowKnown), 0u, kErrCallNotImplemented},
            {"user32.dll", "ChildWindowFromPoint", make_args(3, 0, kWindowMissing), 0u, kErrInvalidWindow},
            {"user32.dll", "ChildWindowFromPointEx", make_args(4, 0, kWindowKnown), 0u, kErrCallNotImplemented},
            {"user32.dll", "DragDetect", make_args(3, 0, kWindowKnown), 0u, kErrCallNotImplemented},
            {"user32.dll", "SetCaretBlinkTime", {500u}, 0u, kErrCallNotImplemented},
            {"user32.dll", "DdeConnect", zeros(4), 0u, 0u},
            {"user32.dll", "DdeCreateDataHandle", zeros(7), 0u, 0u},
            {"user32.dll", "DdeCreateStringHandleA", zeros(3), 0u, 0u},
            {"user32.dll", "DdeCreateStringHandleW", zeros(3), 0u, 0u},
            {"user32.dll", "DdeDisconnect", zeros(1), 0u, 0u},
            {"user32.dll", "DdeFreeDataHandle", zeros(1), 0u, 0u},
            {"user32.dll", "DdeFreeStringHandle", zeros(2), 0u, 0u},
            {"user32.dll", "DdeGetData", zeros(4), 0u, 0u},
            {"user32.dll", "DdeGetLastError", zeros(1), kDmlerrDllNotInitialized, 0u},
            {"user32.dll", "DdeInitializeW", {kReadOnly, 0u, 0u, 0u}, kDmlerrInvalidParam, 0u},
            {"user32.dll", "DdeInitializeW", {buf(r, 4u), 0u, 0u, 1u}, kDmlerrInvalidParam, 0u},
            {"user32.dll", "DdeNameService", zeros(4), 0u, 0u},
            {"user32.dll", "DdePostAdvise", zeros(3), 0u, 0u},
            {"user32.dll", "DdeQueryStringW", zeros(5), 0u, 0u},
            {"user32.dll", "DdeUninitialize", zeros(1), 0u, 0u},
            // winhttp.dll
            {"winhttp.dll", "WinHttpCrackUrl", {0u, 0u, 0u, uc_ok}, 0u, kErrInvalidParameter},
            {"winhttp.dll", "WinHttpCrackUrl", {url, 0u, 0u, uc_ok}, 0u, kErrCallNotImplemented},
            {"winhttp.dll", "WinHttpSetOption", {1u, 0u, 0u, 0u}, 0u, kErrInvalidHandle},
            {"winhttp.dll", "WinHttpSetOption", {0u, 0u, kUnmapped, 4u}, 0u, kErrInvalidParameter},
            {"winhttp.dll", "WinHttpSetOption", {0u, 0u, 0u, 0u}, 0u, kErrCallNotImplemented},
            // winmm.dll
            {"winmm.dll", "joyGetThreshold", {0u, kReadOnly}, kJoyErrParms, 0u},
            {"winmm.dll", "joyGetThreshold", {16u, buf(r, 4u)}, kJoyErrParms, 0u},
            {"winmm.dll", "joyGetThreshold", {0xFFFFFFFFu, buf(r, 4u)}, kJoyErrParms, 0u},
            {"winmm.dll", "joyReleaseCapture", {0u}, kJoyErrUnplugged, 0u},
            {"winmm.dll", "joyReleaseCapture", {15u}, kJoyErrUnplugged, 0u},
            {"winmm.dll", "joyReleaseCapture", {16u}, kJoyErrParms, 0u},
            {"winmm.dll", "joyReleaseCapture", {0xFFFFFFFFu}, kJoyErrParms, 0u},
            {"winmm.dll", "joySetCapture", {kWindowMissing, 0u, 0u, 0u}, kJoyErrParms, 0u},
            {"winmm.dll", "joySetCapture", {kWindowKnown, 0u, 0u, 0u}, kJoyErrUnplugged, 0u},
            {"winmm.dll", "joySetCapture", {kWindowKnown, 15u, 0u, 0u}, kJoyErrUnplugged, 0u},
            {"winmm.dll", "joySetCapture", {kWindowKnown, 16u, 0u, 0u}, kJoyErrParms, 0u},
            {"winmm.dll", "joySetCapture", {kWindowKnown, 0xFFFFFFFFu, 0u, 0u}, kJoyErrParms, 0u},
            {"winmm.dll", "joySetThreshold", {0u, 1u}, kJoyErrUnplugged, 0u},
            {"winmm.dll", "joySetThreshold", {15u, 1u}, kJoyErrUnplugged, 0u},
            {"winmm.dll", "joySetThreshold", {16u, 1u}, kJoyErrParms, 0u},
            {"winmm.dll", "joySetThreshold", {0xFFFFFFFFu, 1u}, kJoyErrParms, 0u},
            {"winmm.dll", "mixerGetDevCapsA", {0u, 0u, 0u}, kMmsysInvalParam, 0u},
            {"winmm.dll", "mixerGetDevCapsA", {0u, buf(r, 48u), 48u}, kMmsysBadDeviceId, 0u},
            {"winmm.dll", "mixerGetID", {0u, kReadOnly, 0u}, kMmsysInvalParam, 0u},
            // winspool.drv
            {"winspool.drv", "DocumentPropertiesA", zeros(6), kFail, kErrInvalidHandle},
            {"winspool.drv", "OpenPrinterA", {0u, kReadOnly, 0u}, 0u, kErrInvalidParameter},
        });

        // Output-pointer zeroing checks (writable zeroed; read-only/NULL/wrap untouched).
        struct OutCheck { const char* dll; const char* name; std::vector<uint32_t> args; uint32_t slot; uint32_t bytes; uint32_t ret; uint32_t err; };
        const std::vector<OutCheck> outs = {
            {"advapi32.dll", "ConvertStringSecurityDescriptorToSecurityDescriptorW", zeros(4), 2u, 4u, 0u, kErrCallNotImplemented},
            {"advapi32.dll", "ConvertStringSecurityDescriptorToSecurityDescriptorW", zeros(4), 3u, 4u, 0u, kErrCallNotImplemented},
            {"crypt32.dll", "CryptVerifyMessageSignature", zeros(7), 6u, 4u, 0u, kErrCallNotImplemented},
            {"gdiplus.dll", "GdipBitmapLockBits", make_args(5, 0, 1u), 4u, 24u, kGdipNotImplemented, 0u},
            {"gdiplus.dll", "GdipCreateBitmapFromHBITMAP", make_args(3, 0, 1u), 2u, 4u, kGdipNotImplemented, 0u},
            {"gdiplus.dll", "GdipCreateBitmapFromStream", make_args(2, 0, 1u), 1u, 4u, kGdipNotImplemented, 0u},
            {"gdiplus.dll", "GdipCreateFromHDC", make_args(2, 0, 1u), 1u, 4u, kGdipNotImplemented, 0u},
            {"gdiplus.dll", "GdipGetImagePaletteSize", make_args(2, 0, 1u), 1u, 4u, kGdipNotImplemented, 0u},
            {"ole32.dll", "CreateBindCtx", zeros(2), 1u, 4u, kHrNotImplemented, 0u},
            {"ole32.dll", "OleCreate", zeros(7), 6u, 4u, kHrNotImplemented, 0u},
            {"shell32.dll", "SHGetDesktopFolder", zeros(1), 0u, 4u, kHrNotImplemented, 0u},
            {"user32.dll", "DdeClientTransaction", zeros(8), 7u, 4u, 0u, 0u},
            {"user32.dll", "DdeInitializeW", zeros(4), 0u, 4u, kDmlerrSysError, 0u},
            {"winmm.dll", "joyGetThreshold", {15u, 0u}, 1u, 4u, kJoyErrUnplugged, 0u},
            {"winmm.dll", "mixerGetID", zeros(3), 1u, 4u, kMmsysBadDeviceId, 0u},
            {"winmm.dll", "mixerGetID", make_args(3, 2, 0x80000000u), 1u, 4u, kMmsysInvalHandle, 0u},
            {"winspool.drv", "OpenPrinterA", zeros(3), 1u, 4u, 0u, kErrInvalidPrinterName},
        };
        for (const OutCheck& k : outs) {
            const uint32_t out = buf(r, k.bytes);
            fill(r, out, k.bytes, 0xAAu);
            auto args = k.args;
            args[k.slot] = out;
            const Outcome o = invoke(r, k.dll, k.name, args);
            CHECK(is_all_zero(r, out, k.bytes) && o.ret == k.ret && o.err == k.err);
        }

        // ShellExecuteExW: writes hInstApp = 5 and hProcess = 0 only for cbSize >= 60 and writable struct.
        const uint32_t sei = buf(r, 60u);
        fill(r, sei, 60u, 0xAAu);
        r.mem.w32(sei, 60u);
        Outcome se = invoke(r, "shell32.dll", "ShellExecuteExW", {sei});
        CHECK(se.ret == 0u && se.err == kErrAccessDenied && r.mem.r32(sei + 32u) == kErrAccessDenied && r.mem.r32(sei + 56u) == 0u);
        const uint32_t sei_short = buf(r, 60u);
        fill(r, sei_short, 60u, 0xAAu);
        r.mem.w32(sei_short, 40u);
        se = invoke(r, "shell32.dll", "ShellExecuteExW", {sei_short});
        CHECK(se.ret == 0u && se.err == kErrAccessDenied && r.mem.r32(sei_short + 32u) == 0xAAAAAAAAu);
        CHECK(invoke(r, "shell32.dll", "ShellExecuteExW", {0u}).err == kErrInvalidParameter);
        CHECK(invoke(r, "shell32.dll", "ShellExecuteExW", {kUnmapped}).err == kErrNoAccess);
        CHECK(invoke(r, "shell32.dll", "ShellExecuteExW", {kReadOnly}).err == kErrAccessDenied);
        CHECK(r.mem.r32(kReadOnly) == 0xAAAAAAAAu);

        // Read-only, wrap-around and rejected outputs stay untouched.
        const uint32_t joy_out = buf(r, 4u);
        fill(r, joy_out, 4u, 0xAAu);
        CHECK(invoke(r, "winmm.dll", "joyGetThreshold", {16u, joy_out}).ret == kJoyErrParms);
        CHECK(r.mem.r32(joy_out) == 0xAAAAAAAAu);
        CHECK(invoke(r, "advapi32.dll", "ConvertStringSecurityDescriptorToSecurityDescriptorW", {0u, 0u, kReadOnly, kWrap}).err == kErrCallNotImplemented);
        CHECK(r.mem.r32(kReadOnly) == 0xAAAAAAAAu);
        CHECK(invoke(r, "crypt32.dll", "CryptVerifyMessageSignature", make_args(7, 6, kReadOnly)).err == kErrCallNotImplemented);
        CHECK(r.mem.r32(kReadOnly) == 0xAAAAAAAAu);
    }

    std::printf("x86-wave16-routes: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
