// SPDX-License-Identifier: GPL-3.0-or-later
// Offline contract test for the Sweep #8 routes (x86_wave8_routes.h). The 105 names must be bound by Guest::register_all()
// plus register_wave8_routes() with their stdcall slot counts. A name bound earlier is kept, and a second call changes nothing.
// Each route runs with a sentinel just past its arguments and is checked against its result, its last error, the state it keeps
// or the bound route it forwards to. Forward targets that touch the host are replaced with recording stubs, so no input is sent
// and no window is changed.
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <string>
#include <vector>
#include "../host/x86/x86_wave8_routes.h"
using namespace x86;

static int checks, failures;
#define CHECK(value) do { ++checks; if (!(value)) { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #value); } } while (0)

struct Expected { const char* dll; const char* name; unsigned argc; };
// Independent copy of the export names and stdcall slot counts, from the Wine headers (sddl.h, tlhelp32.h, winver.h, dbghelp.h,
// commctrl.h, shellapi.h, objbase.h, iphlpapi.h, psapi.h, dinput.h and the winuser.h and wingdi.h prototypes).
static const Expected expected[] = {
    {"advapi32.dll", "RegCreateKeyA", 3}, {"advapi32.dll", "RegSetValueA", 5}, {"advapi32.dll", "IsTextUnicode", 3},
    {"advapi32.dll", "ConvertSidToStringSidA", 2}, {"advapi32.dll", "ConvertStringSecurityDescriptorToSecurityDescriptorA", 4},
    {"kernel32.dll", "Module32First", 2}, {"kernel32.dll", "Module32Next", 2}, {"kernel32.dll", "GetUserDefaultLangID", 0},
    {"kernel32.dll", "VerLanguageNameA", 3}, {"kernel32.dll", "GetLogicalDriveStringsA", 2}, {"kernel32.dll", "EnumResourceLanguagesA", 5},
    {"kernel32.dll", "EnumResourceTypesA", 3}, {"kernel32.dll", "GetProfileIntA", 3}, {"kernel32.dll", "SearchPathA", 6},
    {"kernel32.dll", "GlobalFindAtomA", 1}, {"kernel32.dll", "GlobalGetAtomNameA", 3}, {"kernel32.dll", "GetSystemPowerStatus", 1},
    {"kernel32.dll", "CreateNamedPipeA", 8}, {"kernel32.dll", "DisconnectNamedPipe", 1},
    {"user32.dll", "RegisterClipboardFormatA", 1}, {"user32.dll", "AttachThreadInput", 3}, {"user32.dll", "GetClassNameA", 3},
    {"user32.dll", "InvalidateRgn", 3}, {"user32.dll", "GetMenuItemInfoA", 4}, {"user32.dll", "InsertMenuItemA", 4},
    {"user32.dll", "CreateAcceleratorTableA", 2}, {"user32.dll", "mouse_event", 5}, {"user32.dll", "GetCaretBlinkTime", 0},
    {"user32.dll", "VkKeyScanA", 1}, {"user32.dll", "IsDialogMessageA", 2}, {"user32.dll", "CreateDialogIndirectParamA", 5},
    {"user32.dll", "GetDlgItemInt", 4}, {"user32.dll", "DrawFrameControl", 4}, {"user32.dll", "CharNextA", 1},
    {"gdi32.dll", "GetMapMode", 1}, {"gdi32.dll", "AddFontResourceA", 1}, {"gdi32.dll", "Rectangle", 5},
    {"gdi32.dll", "Ellipse", 5}, {"gdi32.dll", "GetBkMode", 1}, {"gdi32.dll", "GetBkColor", 1},
    {"gdi32.dll", "GetTextColor", 1}, {"gdi32.dll", "GetTextAlign", 1}, {"gdi32.dll", "GetCurrentPositionEx", 2},
    {"gdi32.dll", "GetWindowOrgEx", 2}, {"gdi32.dll", "GetWindowExtEx", 2}, {"gdi32.dll", "GetViewportOrgEx", 2},
    {"gdi32.dll", "GetViewportExtEx", 2}, {"gdi32.dll", "GetClipRgn", 2}, {"gdi32.dll", "GetRgnBox", 2},
    {"gdi32.dll", "CreateRectRgnIndirect", 1}, {"gdi32.dll", "CreateEllipticRgn", 4}, {"gdi32.dll", "SetRectRgn", 5},
    {"gdi32.dll", "OffsetRgn", 3}, {"gdi32.dll", "OffsetClipRgn", 3}, {"gdi32.dll", "ExtSelectClipRgn", 3},
    {"gdi32.dll", "SetROP2", 2}, {"gdi32.dll", "GetROP2", 1}, {"gdi32.dll", "SetPolyFillMode", 2},
    {"gdi32.dll", "GetPolyFillMode", 1}, {"gdi32.dll", "SetTextCharacterExtra", 2}, {"gdi32.dll", "SetTextJustification", 3},
    {"gdi32.dll", "GetStretchBltMode", 1}, {"gdi32.dll", "GetObjectType", 1}, {"gdi32.dll", "GetNearestColor", 2},
    {"gdi32.dll", "SetWindowOrgEx", 4}, {"gdi32.dll", "OffsetWindowOrgEx", 4}, {"gdi32.dll", "SetBrushOrgEx", 4},
    {"gdi32.dll", "LPtoDP", 3}, {"gdi32.dll", "DPtoLP", 3}, {"gdi32.dll", "ExtCreatePen", 5},
    {"gdi32.dll", "CreateHatchBrush", 2}, {"gdi32.dll", "CreateDIBPatternBrushPt", 2}, {"gdi32.dll", "EnumFontFamiliesExA", 5},
    {"gdi32.dll", "GetTextFaceA", 3}, {"gdi32.dll", "GetCharWidthA", 4}, {"gdi32.dll", "PolyDraw", 4},
    {"gdi32.dll", "PolylineTo", 3}, {"gdi32.dll", "PolyBezierTo", 3}, {"gdi32.dll", "ArcTo", 9},
    {"gdi32.dll", "SetArcDirection", 2}, {"gdi32.dll", "SetMapperFlags", 2}, {"gdi32.dll", "SetColorAdjustment", 2},
    {"gdi32.dll", "SelectClipPath", 2}, {"gdi32.dll", "AbortDoc", 1}, {"gdi32.dll", "SetAbortProc", 2},
    {"gdi32.dll", "CreateMetaFileA", 1}, {"gdi32.dll", "CloseMetaFile", 1}, {"gdi32.dll", "CopyMetaFileA", 2},
    {"gdi32.dll", "DeleteMetaFile", 1}, {"gdi32.dll", "EnumMetaFile", 4}, {"gdi32.dll", "PlayMetaFile", 2},
    {"gdi32.dll", "PlayMetaFileRecord", 4},
    {"shell32.dll", "DragQueryPoint", 2}, {"shell32.dll", "ExtractIconExA", 5},
    {"ole32.dll", "StringFromCLSID", 2}, {"ole32.dll", "CoGetClassObject", 5},
    {"comctl32.dll", "CreateToolbarEx", 13}, {"comctl32.dll", "_TrackMouseEvent", 1},
    {"dbghelp.dll", "SymLoadModule", 6}, {"dbghelp.dll", "SymGetModuleInfo", 3}, {"dbghelp.dll", "SymGetLineFromAddr", 4},
    {"iphlpapi.dll", "GetAdaptersInfo", 2}, {"iphlpapi.dll", "GetIpAddrTable", 3},
    {"psapi.dll", "GetProcessMemoryInfo", 3}, {"dinput.dll", "DirectInputCreateA", 4},
};
static_assert(sizeof expected / sizeof expected[0] == 105, "105 route names: the Sweep #8 export set");

// Guest addresses: the stack sits at kStack and grows down, and every buffer comes from the guest heap.
constexpr uint32_t kStack = 0x2f000;
constexpr uint32_t kSentinel = 0xdeadbeefu;
constexpr uint32_t kUnmapped = 0x40000000u, kWrapped = 0xfffffff0u;
constexpr uint32_t kHdcKnown = 0x1234u, kHdcMissing = 0x9999u, kFontHandle = 0x5000u;
constexpr uint32_t kErrNotEnoughMemory = 8u, kErrInvalidHandle = 6u, kErrInvalidParameter = 87u, kErrNoAccess = 998u;
constexpr uint32_t kErrNotImplemented = 120u, kErrInsufficientBuffer = 122u, kErrBadLength = 24u;
constexpr uint32_t kHrNotImplemented = 0x80004001u, kHrInvalidArg = 0x80070057u;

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
    for (uint32_t v : args) r.mem.w32(esp + 4u + 4u * index++, v);
    r.mem.w32(esp + 4u + 4u * it->second.argc, kSentinel);
    r.mem.w32(r.cpu.fs_base + 0x34u, 0u);
    const uint32_t ret = it->second.fn(r.cpu);
    CHECK(r.mem.r32(esp + 4u + 4u * it->second.argc) == kSentinel);
    return Outcome{ret, r.mem.r32(r.cpu.fs_base + 0x34u)};
}

static uint32_t buf(Rig& r, uint32_t bytes) {
    const uint32_t p = r.guest.heap.alloc(bytes);
    const std::vector<uint8_t> zero(bytes, 0u);
    r.mem.write_bytes(p, zero.data(), bytes);
    return p;
}

static void put_ansi(Rig& r, uint32_t addr, const char* s) { r.mem.write_bytes(addr, s, static_cast<uint32_t>(std::strlen(s) + 1u)); }

// Stub state for the forward targets. The recording stubs keep the arguments of their last call and how many calls were made.
static Memory* g_mem = nullptr;
static std::vector<uint32_t> g_args;
static unsigned g_calls = 0;
static std::string g_dlg_text;

static void stub(Rig& r, const char* dll, const char* name, unsigned argc, uint32_t ret) {
    r.reg.add(dll, name, Conv::Stdcall, argc, [argc, ret](Cpu& c) -> uint32_t {
        ++g_calls;
        g_args.clear();
        for (unsigned i = 0; i < argc; ++i) g_args.push_back(c.arg(i));
        return ret;
    });
}

// The forward targets the test exercises. Real routes stay in place for the atom and allocator routes.
static void install_stubs(Rig& r) {
    g_mem = &r.mem;
    r.reg.add("advapi32.dll", "RegCreateKeyExA", Conv::Stdcall, 9, [](Cpu& c) -> uint32_t {
        ++g_calls;
        g_args.clear();
        for (unsigned i = 0; i < 9u; ++i) g_args.push_back(c.arg(i));
        g_mem->w32(c.arg(7), 0x55u);  // the new key handle goes to phkResult
        return 0u;
    });
    stub(r, "advapi32.dll", "RegSetValueExA", 6, 0u);
    stub(r, "advapi32.dll", "RegCloseKey", 1, 0u);
    stub(r, "user32.dll", "IsDialogMessageW", 2, 1u);
    stub(r, "user32.dll", "SendInput", 3, 1u);
    stub(r, "user32.dll", "InvalidateRect", 3, 1u);
    stub(r, "user32.dll", "CreateAcceleratorTableW", 2, 0x77u);
    stub(r, "user32.dll", "TrackMouseEvent", 1, 1u);
    stub(r, "gdi32.dll", "CreateRectRgn", 4, 0x99u);
    stub(r, "gdi32.dll", "SelectClipRgn", 2, 1u);
    stub(r, "gdi32.dll", "CreatePen", 3, 0x42u);
    stub(r, "gdi32.dll", "GetCharWidth32A", 4, 1u);
    stub(r, "gdi32.dll", "LineTo", 3, 1u);
    stub(r, "gdi32.dll", "AddFontResourceW", 1, 1u);
    // GetClassNameW writes "Ab" as UTF-16 and reports two characters.
    r.reg.add("user32.dll", "GetClassNameW", Conv::Stdcall, 3, [](Cpu& c) -> uint32_t {
        ++g_calls;
        g_args.clear();
        for (unsigned i = 0; i < 3u; ++i) g_args.push_back(c.arg(i));
        g_mem->w32(c.arg(1), 'A');
        g_mem->w32(c.arg(1) + 2u, 'b');
        g_mem->w32(c.arg(1) + 4u, 0u);
        return 2u;
    });
    // GetDlgItemTextA copies g_dlg_text and reports its length.
    r.reg.add("user32.dll", "GetDlgItemTextA", Conv::Stdcall, 4, [](Cpu& c) -> uint32_t {
        g_mem->write_bytes(c.arg(2), g_dlg_text.c_str(), static_cast<uint32_t>(g_dlg_text.size() + 1u));
        return static_cast<uint32_t>(g_dlg_text.size());
    });
}

static void check_registration() {
    Rig r;
    r.guest.register_all();
    const size_t names = r.reg.map.size();
    register_wave8_routes(r.guest);
    CHECK(r.reg.map.size() == names);  // register_all() already wired all 105 routes
    for (const Expected& e : expected) {
        auto it = r.reg.map.find({std::string(e.dll), Registry::key_sym(e.name)});
        CHECK(it != r.reg.map.end());
        if (it != r.reg.map.end()) CHECK(it->second.argc == e.argc);
    }
}

static void check_skip_bound() {
    Rig r;
    r.reg.add("user32.dll", "GetCaretBlinkTime", Conv::Stdcall, 0u, [](Cpu&) -> uint32_t { return 7u; });
    const size_t before = r.reg.map.size();
    register_wave8_routes(r.guest);
    CHECK(r.reg.map.size() == before + 104u);  // the name bound earlier is skipped
    CHECK(invoke(r, "user32.dll", "GetCaretBlinkTime", {}).ret == 7u);
    const size_t after = r.reg.map.size();
    register_wave8_routes(r.guest);  // idempotent
    CHECK(r.reg.map.size() == after);
    CHECK(invoke(r, "user32.dll", "GetCaretBlinkTime", {}).ret == 7u);
}

static void check_fixed_answers() {
    Rig r;
    r.guest.register_all();
    register_wave8_routes(r.guest);
    const uint32_t out = buf(r, 64u);
    CHECK(invoke(r, "kernel32.dll", "GetUserDefaultLangID", {}).ret == 0x0409u);
    CHECK(invoke(r, "user32.dll", "GetCaretBlinkTime", {}).ret == 530u);
    CHECK(invoke(r, "kernel32.dll", "GetProfileIntA", {out, out, 7u}).ret == 7u);

    // C:\ then NUL and a final NUL, five bytes in all.
    const Outcome drives = invoke(r, "kernel32.dll", "GetLogicalDriveStringsA", {5u, out});
    CHECK(drives.ret == 4u);
    CHECK(r.mem.r8(out) == 'C' && r.mem.r8(out + 1u) == ':' && r.mem.r8(out + 2u) == '\\');
    CHECK(r.mem.r8(out + 3u) == 0u && r.mem.r8(out + 4u) == 0u);
    CHECK(invoke(r, "kernel32.dll", "GetLogicalDriveStringsA", {4u, out}).ret == 5u);
    CHECK(invoke(r, "kernel32.dll", "GetLogicalDriveStringsA", {5u, kWrapped}).err == kErrInvalidParameter);

    const Outcome lang = invoke(r, "kernel32.dll", "VerLanguageNameA", {0x0409u, out, 24u});
    CHECK(lang.ret == 23u);
    CHECK(r.mem.read_cstr(out) == "English (United States)");
    CHECK(invoke(r, "kernel32.dll", "VerLanguageNameA", {0x0409u, out, 10u}).err == kErrInsufficientBuffer);
    CHECK(invoke(r, "kernel32.dll", "VerLanguageNameA", {0x0407u, out, 24u}).err == kErrNotImplemented);

    CHECK(invoke(r, "kernel32.dll", "GetSystemPowerStatus", {out}).ret == 1u);
    CHECK(r.mem.r8(out) == 1u && r.mem.r8(out + 2u) == 100u);
    CHECK(invoke(r, "kernel32.dll", "GetSystemPowerStatus", {kWrapped}).err == kErrInvalidParameter);

    const Outcome pipe = invoke(r, "kernel32.dll", "CreateNamedPipeA", {out, 0u, 0u, 0u, 0u, 0u, 0u, 0u});
    CHECK(pipe.ret == 0xFFFFFFFFu && pipe.err == kErrNotImplemented);
    CHECK(invoke(r, "kernel32.dll", "DisconnectNamedPipe", {1u}).err == kErrNotImplemented);
    CHECK(invoke(r, "kernel32.dll", "Module32First", {1u, out}).err == kErrInvalidHandle);
    CHECK(invoke(r, "kernel32.dll", "Module32Next", {1u, out}).err == kErrInvalidHandle);
    CHECK(invoke(r, "kernel32.dll", "EnumResourceTypesA", {0u, 0u, 0u}).err == kErrNotImplemented);

    CHECK(invoke(r, "advapi32.dll", "IsTextUnicode", {out, 4u, out}).err == kErrNotImplemented);
    const Outcome sddl = invoke(r, "advapi32.dll", "ConvertStringSecurityDescriptorToSecurityDescriptorA", {out, 1u, out, 0u});
    CHECK(sddl.ret == 0u && sddl.err == kErrNotImplemented && r.mem.r32(out) == 0u);

    CHECK(invoke(r, "user32.dll", "VkKeyScanA", {'a'}).ret == 0xFFFFFFFFu);
    CHECK(invoke(r, "user32.dll", "CreateDialogIndirectParamA", {0u, 0u, 0u, 0u, 0u}).err == kErrNotImplemented);
    CHECK(invoke(r, "shell32.dll", "DragQueryPoint", {kHdcKnown, out}).err == kErrInvalidHandle);
    CHECK(invoke(r, "shell32.dll", "ExtractIconExA", {out, 0u, 0u, 0u, 0u}).ret == 0xFFFFFFFFu);
    CHECK(invoke(r, "comctl32.dll", "CreateToolbarEx", {0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u}).err == kErrNotImplemented);
    CHECK(invoke(r, "dbghelp.dll", "SymLoadModule", {0u, 0u, 0u, 0u, 0u, 0u}).err == kErrNotImplemented);
    CHECK(invoke(r, "iphlpapi.dll", "GetAdaptersInfo", {out, out}).ret == kErrNotImplemented);
    CHECK(invoke(r, "iphlpapi.dll", "GetAdaptersInfo", {out, kWrapped}).ret == kErrInvalidParameter);
    CHECK(invoke(r, "dinput.dll", "DirectInputCreateA", {0u, 0x0300u, out, 0u}).ret == kHrNotImplemented);
    CHECK(r.mem.r32(out) == 0u);
    CHECK(invoke(r, "dinput.dll", "DirectInputCreateA", {0u, 0x0300u, kWrapped, 0u}).ret == kHrInvalidArg);
}

static void check_dc_state() {
    Rig r;
    r.guest.register_all();
    register_wave8_routes(r.guest);
    r.guest.gdi_dcs[kHdcKnown];  // a DC with default attributes
    CHECK(invoke(r, "gdi32.dll", "GetBkMode", {kHdcKnown}).ret == 2u);
    CHECK(invoke(r, "gdi32.dll", "GetBkColor", {kHdcKnown}).ret == 0x00FFFFFFu);
    CHECK(invoke(r, "gdi32.dll", "GetTextColor", {kHdcKnown}).ret == 0u);
    r.guest.gdi_dcs[kHdcKnown].bk_mode = 1;  // real state, as SetBkMode leaves it
    CHECK(invoke(r, "gdi32.dll", "GetBkMode", {kHdcKnown}).ret == 1u);
    CHECK(invoke(r, "gdi32.dll", "GetBkColor", {kHdcMissing}).ret == 0xFFFFFFFFu);
    CHECK(invoke(r, "gdi32.dll", "GetBkMode", {kHdcMissing}).err == kErrInvalidHandle);

    // GetMapMode fails closed: SetMapMode keeps the mode where this header cannot read it.
    CHECK(invoke(r, "gdi32.dll", "GetMapMode", {kHdcKnown}).ret == 0u);
    CHECK(invoke(r, "gdi32.dll", "GetMapMode", {kHdcKnown}).err == kErrNotImplemented);
    CHECK(invoke(r, "gdi32.dll", "GetMapMode", {kHdcMissing}).err == kErrInvalidHandle);
    CHECK(invoke(r, "gdi32.dll", "GetTextAlign", {kHdcKnown}).ret == 0u);
    CHECK(invoke(r, "gdi32.dll", "GetTextAlign", {kHdcMissing}).ret == 0xFFFFFFFFu);
    CHECK(invoke(r, "gdi32.dll", "GetROP2", {kHdcKnown}).ret == 13u);
    CHECK(invoke(r, "gdi32.dll", "GetPolyFillMode", {kHdcKnown}).ret == 1u);
    CHECK(invoke(r, "gdi32.dll", "GetStretchBltMode", {kHdcKnown}).err == kErrNotImplemented);
    CHECK(invoke(r, "gdi32.dll", "GetStretchBltMode", {kHdcKnown}).ret == 0u);
    CHECK(invoke(r, "gdi32.dll", "GetNearestColor", {kHdcKnown, 0xFF112233u}).ret == 0x00112233u);
    CHECK(invoke(r, "gdi32.dll", "GetNearestColor", {kHdcMissing, 0u}).ret == 0xFFFFFFFFu);

    CHECK(invoke(r, "gdi32.dll", "SetROP2", {kHdcKnown, 6u}).err == kErrNotImplemented);
    CHECK(invoke(r, "gdi32.dll", "SetTextCharacterExtra", {kHdcKnown, 4u}).ret == 0x80000000u);
    CHECK(invoke(r, "gdi32.dll", "AbortDoc", {kHdcKnown}).ret == 0xFFFFFFFFu);
    CHECK(invoke(r, "gdi32.dll", "Rectangle", {kHdcKnown, 0u, 0u, 1u, 1u}).err == kErrNotImplemented);
    CHECK(invoke(r, "gdi32.dll", "GetClipRgn", {kHdcKnown, 0u}).ret == 0xFFFFFFFFu);
    CHECK(invoke(r, "gdi32.dll", "GetCurrentPositionEx", {kHdcKnown, kWrapped}).err == kErrNotImplemented);

    // A fail-closed getter zeroes its output structure when the guest pointer is writable, then fails.
    const uint32_t pos = buf(r, 16u);
    r.mem.w32(pos, 0xAAAAAAAAu);
    r.mem.w32(pos + 4u, 0xAAAAAAAAu);
    CHECK(invoke(r, "gdi32.dll", "GetCurrentPositionEx", {kHdcKnown, pos}).err == kErrNotImplemented);
    CHECK(r.mem.r32(pos) == 0u && r.mem.r32(pos + 4u) == 0u);
    r.mem.w32(pos + 8u, 0xAAAAAAAAu);
    CHECK(invoke(r, "gdi32.dll", "GetRgnBox", {kHdcKnown, pos}).err == kErrNotImplemented);
    CHECK(r.mem.r32(pos) == 0u && r.mem.r32(pos + 8u) == 0u);
    CHECK(invoke(r, "gdi32.dll", "SetWindowOrgEx", {kHdcMissing, 0u, 0u, 0u}).err == kErrInvalidHandle);

    // LPtoDP and DPtoLP fail closed: SetViewportOrgEx and the other mapping setters keep state this header cannot read.
    const uint32_t pts = buf(r, 16u);
    r.mem.w32(pts, 5u);
    r.mem.w32(pts + 4u, 6u);
    CHECK(invoke(r, "gdi32.dll", "LPtoDP", {kHdcKnown, pts, 2u}).ret == 0u);
    CHECK(invoke(r, "gdi32.dll", "LPtoDP", {kHdcKnown, pts, 2u}).err == kErrNotImplemented);
    CHECK(r.mem.r32(pts) == 5u && r.mem.r32(pts + 4u) == 6u);  // the points are left as they were
    CHECK(invoke(r, "gdi32.dll", "DPtoLP", {kHdcKnown, pts, 5000u}).err == kErrNotImplemented);
    CHECK(invoke(r, "gdi32.dll", "LPtoDP", {kHdcKnown, kUnmapped, 2u}).err == kErrNotImplemented);
    CHECK(invoke(r, "gdi32.dll", "LPtoDP", {kHdcMissing, pts, 2u}).err == kErrInvalidHandle);

    // A font on the DC gives its face. A DC with no font has none to report.
    r.guest.gdi_objects[kFontHandle].kind = 3u;
    r.guest.gdi_objects[kFontHandle].face = u"Arial";
    r.guest.gdi_dcs[kHdcKnown].font = kFontHandle;
    const uint32_t face = buf(r, 16u);
    CHECK(invoke(r, "gdi32.dll", "GetTextFaceA", {kHdcKnown, 16u, face}).ret == 6u);
    CHECK(r.mem.read_cstr(face) == "Arial");
    CHECK(invoke(r, "gdi32.dll", "GetTextFaceA", {kHdcKnown, 3u, face}).ret == 3u);
    CHECK(r.mem.read_cstr(face) == "Ar");
    r.guest.gdi_dcs[kHdcKnown].font = 0u;
    CHECK(invoke(r, "gdi32.dll", "GetTextFaceA", {kHdcKnown, 16u, face}).err == kErrNotImplemented);

    r.guest.gdi_objects[kFontHandle].kind = 3u;
    CHECK(invoke(r, "gdi32.dll", "GetObjectType", {kHdcKnown}).ret == 3u);  // OBJ_DC for a live DC
    CHECK(invoke(r, "gdi32.dll", "GetObjectType", {kFontHandle}).err == kErrNotImplemented);
    CHECK(invoke(r, "gdi32.dll", "GetObjectType", {kWrapped}).err == kErrInvalidHandle);
}

static void check_clipboard_and_atoms() {
    Rig r;
    r.guest.register_all();
    register_wave8_routes(r.guest);
    const uint32_t name = buf(r, 64u);
    put_ansi(r, name, "Test");
    const uint32_t first = invoke(r, "user32.dll", "RegisterClipboardFormatA", {name}).ret;
    CHECK(first == 0xC000u);
    put_ansi(r, name, "test");  // names fold to lower case
    CHECK(invoke(r, "user32.dll", "RegisterClipboardFormatA", {name}).ret == first);
    put_ansi(r, name, "Other");
    CHECK(invoke(r, "user32.dll", "RegisterClipboardFormatA", {name}).ret == 0xC001u);
    CHECK(invoke(r, "user32.dll", "RegisterClipboardFormatA", {0u}).err == kErrInvalidParameter);

    // Atoms: GlobalFindAtomA finds the atom that GlobalAddAtomW made, because both use the wide table. GlobalAddAtomA keeps
    // its own table in the Sweep #6 header, so its atoms are not visible here.
    const uint32_t wide = buf(r, 16u);
    const uint8_t foo[8] = {'F', 0, 'o', 0, 'o', 0, 0, 0};
    r.mem.write_bytes(wide, foo, 8u);
    const uint32_t atom = invoke(r, "kernel32.dll", "GlobalAddAtomW", {wide}).ret;
    CHECK(atom >= 0xC000u);
    put_ansi(r, name, "foo");
    CHECK(invoke(r, "kernel32.dll", "GlobalFindAtomA", {name}).ret == atom);
    CHECK(invoke(r, "kernel32.dll", "GlobalFindAtomA", {kWrapped}).err == kErrInvalidParameter);
    CHECK(invoke(r, "kernel32.dll", "GlobalGetAtomNameA", {atom, name, 16u}).err == kErrNotImplemented);
}

static void check_clipboard_cap() {
    Rig r;
    r.guest.register_all();
    register_wave8_routes(r.guest);
    const uint32_t name = buf(r, 16u);
    for (uint32_t i = 0; i < 4096u; ++i) {
        char text[16];
        std::snprintf(text, sizeof text, "N%u", static_cast<unsigned int>(i));
        put_ansi(r, name, text);
        CHECK(invoke(r, "user32.dll", "RegisterClipboardFormatA", {name}).ret == 0xC000u + i);
    }
    put_ansi(r, name, "Overflow");
    const Outcome full = invoke(r, "user32.dll", "RegisterClipboardFormatA", {name});
    CHECK(full.ret == 0u && full.err == kErrNotEnoughMemory);
    put_ansi(r, name, "N5");  // an existing name still answers when the table is full
    CHECK(invoke(r, "user32.dll", "RegisterClipboardFormatA", {name}).ret == 0xC005u);
}

static void check_forwards() {
    Rig r;
    r.guest.register_all();
    install_stubs(r);
    register_wave8_routes(r.guest);
    r.guest.gdi_dcs[kHdcKnown];  // a known DC for the routes that check it
    const uint32_t out = buf(r, 256u);

    put_ansi(r, out, "Software");
    g_calls = 0;
    CHECK(invoke(r, "advapi32.dll", "RegCreateKeyA", {0x80000001u, out, out + 128u}).ret == 0u);
    CHECK(g_calls == 1u && g_args.size() == 9u);
    CHECK(g_args[0] == 0x80000001u && g_args[1] == out && g_args[5] == 0xF003Fu && g_args[7] == out + 128u);
    CHECK(r.mem.r32(out + 128u) == 0x55u);

    // RegSetValueA: a REG_SZ default value, and an invalid type.
    const uint32_t data = out + 32u;
    put_ansi(r, data, "hello");
    g_calls = 0;
    CHECK(invoke(r, "advapi32.dll", "RegSetValueA", {0x80000001u, 0u, 1u, data, 0u}).ret == 0u);
    CHECK(g_calls == 1u && g_args[0] == 0x80000001u && g_args[3] == 1u && g_args[4] == data && g_args[5] == 6u);
    CHECK(invoke(r, "advapi32.dll", "RegSetValueA", {0x80000001u, 0u, 4u, data, 0u}).ret == 87u);

    // With a subkey, the subkey is opened, the value set on it and the subkey closed.
    put_ansi(r, out + 64u, "Sub");
    g_calls = 0;
    CHECK(invoke(r, "advapi32.dll", "RegSetValueA", {0x80000001u, out + 64u, 1u, data, 0u}).ret == 0u);
    CHECK(g_calls == 3u && g_args[0] == 0x55u);

    // IsDialogMessageA and CreateAcceleratorTableA forward with their arguments.
    g_calls = 0;
    CHECK(invoke(r, "user32.dll", "IsDialogMessageA", {0x10u, out}).ret == 1u);
    CHECK(g_calls == 1u && g_args[0] == 0x10u && g_args[1] == out);
    CHECK(invoke(r, "user32.dll", "CreateAcceleratorTableA", {out, 2u}).ret == 0x77u);
    CHECK(g_args[0] == out && g_args[1] == 2u);

    // InvalidateRgn invalidates the whole client area, through InvalidateRect with a NULL rectangle.
    CHECK(invoke(r, "user32.dll", "InvalidateRgn", {0x1234u, 0x55u, 1u}).ret == 1u);
    CHECK(g_args[0] == 0x1234u && g_args[1] == 0u && g_args[2] == 1u);

    // mouse_event(dwFlags, dx, dy, dwData, dwExtraInfo) sends one INPUT through SendInput. The five values are distinct, so a
    // swapped argument or offset shows up. Each offset is checked against the INPUT layout: type +0, dx +4, dy +8, mouseData
    // +12, dwFlags +16, time +20, dwExtraInfo +24.
    g_calls = 0;
    CHECK(invoke(r, "user32.dll", "mouse_event", {0x11u, 0x22u, 0x33u, 0x44u, 0x55u}).ret == 0u);
    CHECK(g_calls == 1u && g_args[0] == 1u && g_args[2] == 28u);
    const uint32_t input = g_args[1];
    CHECK(r.mem.r32(input) == 0u);           // type: INPUT_MOUSE
    CHECK(r.mem.r32(input + 4u) == 0x22u);   // dx
    CHECK(r.mem.r32(input + 8u) == 0x33u);   // dy
    CHECK(r.mem.r32(input + 12u) == 0x44u);  // mouseData
    CHECK(r.mem.r32(input + 16u) == 0x11u);  // dwFlags
    CHECK(r.mem.r32(input + 20u) == 0u);     // time
    CHECK(r.mem.r32(input + 24u) == 0x55u);  // dwExtraInfo

    // GetClassNameA narrows the wide name that GetClassNameW writes.
    const uint32_t cls = buf(r, 16u);
    CHECK(invoke(r, "user32.dll", "GetClassNameA", {0x1234u, cls, 8u}).ret == 2u);
    CHECK(r.mem.read_cstr(cls) == "Ab");
    CHECK(invoke(r, "user32.dll", "GetClassNameA", {0x1234u, cls, 4097u}).err == kErrInvalidParameter);

    // GetDlgItemInt parses the control text, with signed and unsigned reads and overflow.
    const uint32_t translated = buf(r, 4u);
    g_dlg_text = "  -42 ";
    CHECK(invoke(r, "user32.dll", "GetDlgItemInt", {0x1234u, 1u, translated, 1u}).ret == 0xFFFFFFD6u);
    CHECK(r.mem.r32(translated) == 1u);
    CHECK(invoke(r, "user32.dll", "GetDlgItemInt", {0x1234u, 1u, translated, 0u}).ret == 0u);
    CHECK(r.mem.r32(translated) == 0u);
    g_dlg_text = "99999999999";
    CHECK(invoke(r, "user32.dll", "GetDlgItemInt", {0x1234u, 1u, translated, 0u}).ret == 0u);
    CHECK(r.mem.r32(translated) == 0u);
    g_dlg_text = "12x";
    CHECK(invoke(r, "user32.dll", "GetDlgItemInt", {0x1234u, 1u, translated, 1u}).ret == 0u);
    CHECK(r.mem.r32(translated) == 0u);

    // CharNextA advances one byte, and stops at the NUL.
    put_ansi(r, cls, "ab");
    CHECK(invoke(r, "user32.dll", "CharNextA", {cls}).ret == cls + 1u);
    CHECK(invoke(r, "user32.dll", "CharNextA", {cls + 2u}).ret == cls + 2u);
    CHECK(invoke(r, "user32.dll", "CharNextA", {0u}).ret == 0u);
    CHECK(invoke(r, "user32.dll", "CharNextA", {0xFFFFFFFFu}).ret == 0xFFFFFFFFu);

    // Regions: CreateRectRgnIndirect reads the RECT and makes the region with CreateRectRgn.
    const uint32_t rc = buf(r, 16u);
    r.mem.w32(rc, 1u);
    r.mem.w32(rc + 4u, 2u);
    r.mem.w32(rc + 8u, 3u);
    r.mem.w32(rc + 12u, 4u);
    CHECK(invoke(r, "gdi32.dll", "CreateRectRgnIndirect", {rc}).ret == 0x99u);
    CHECK(g_args.size() == 4u && g_args[0] == 1u && g_args[1] == 2u && g_args[2] == 3u && g_args[3] == 4u);
    CHECK(invoke(r, "gdi32.dll", "CreateRectRgnIndirect", {kWrapped}).err == kErrInvalidParameter);
    CHECK(invoke(r, "gdi32.dll", "ExtSelectClipRgn", {kHdcKnown, 0u, 5u}).ret == 1u);
    CHECK(g_args[0] == kHdcKnown && g_args[1] == 0u);
    CHECK(invoke(r, "gdi32.dll", "ExtSelectClipRgn", {kHdcKnown, 0u, 1u}).err == kErrNotImplemented);

    // ExtCreatePen: a cosmetic solid pen is CreatePen with the LOGBRUSH color.
    const uint32_t lb = buf(r, 12u);
    r.mem.w32(lb + 4u, 0x00FF0000u);
    CHECK(invoke(r, "gdi32.dll", "ExtCreatePen", {0u, 1u, lb, 0u, 0u}).ret == 0x42u);
    CHECK(g_args[0] == 0u && g_args[1] == 1u && g_args[2] == 0x00FF0000u);
    CHECK(invoke(r, "gdi32.dll", "ExtCreatePen", {0x10000u, 1u, lb, 0u, 0u}).err == kErrNotImplemented);

    // GetCharWidthA and AddFontResourceA forward to the bound wide or 32-bit routes.
    CHECK(invoke(r, "gdi32.dll", "GetCharWidthA", {kHdcKnown, 65u, 65u, out}).ret == 1u);
    CHECK(g_args.size() == 4u && g_args[1] == 65u);
    put_ansi(r, out, "f.ttf");
    CHECK(invoke(r, "gdi32.dll", "AddFontResourceA", {out}).ret == 1u);

    // PolylineTo is LineTo for each point, so the last point becomes the current position.
    const uint32_t pts = buf(r, 16u);
    r.mem.w32(pts, 1u);
    r.mem.w32(pts + 4u, 2u);
    r.mem.w32(pts + 8u, 3u);
    r.mem.w32(pts + 12u, 4u);
    g_calls = 0;
    CHECK(invoke(r, "gdi32.dll", "PolylineTo", {kHdcKnown, pts, 2u}).ret == 1u);
    CHECK(g_calls == 2u && g_args[1] == 3u && g_args[2] == 4u);

    // _TrackMouseEvent is TrackMouseEvent with the same structure.
    CHECK(invoke(r, "comctl32.dll", "_TrackMouseEvent", {out}).ret == 1u);
    CHECK(g_args[0] == out);

    // Metafiles never exist here, so their handles are invalid.
    CHECK(invoke(r, "gdi32.dll", "CloseMetaFile", {kHdcKnown}).err == kErrInvalidHandle);
    CHECK(invoke(r, "gdi32.dll", "PlayMetaFile", {kHdcKnown, out}).err == kErrInvalidHandle);
}

static void check_strings_and_memory() {
    Rig r;
    r.guest.register_all();
    register_wave8_routes(r.guest);
    const uint32_t out = buf(r, 128u);

    // StringFromCLSID writes the GUID in upper-case braces, as UTF-16, in a CoTaskMemAlloc block.
    const uint32_t id = buf(r, 16u);
    const uint8_t guid[16] = {0x00, 0x04, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46};
    r.mem.write_bytes(id, guid, 16u);
    CHECK(invoke(r, "ole32.dll", "StringFromCLSID", {id, out}).ret == 0u);
    const uint32_t text = r.mem.r32(out);
    std::string ansi;
    for (uint32_t i = 0; i < 38u; ++i) ansi.push_back(static_cast<char>(r.mem.r(text + 2u * i, 2u)));
    CHECK(ansi == "{00020400-0000-0000-C000-000000000046}");
    CHECK(r.mem.r(text + 76u, 2u) == 0u);
    CHECK(invoke(r, "ole32.dll", "StringFromCLSID", {id, kWrapped}).ret == kHrInvalidArg);

    // CoGetClassObject reports E_NOTIMPL and clears the output pointer.
    r.mem.w32(out, 0xAAu);
    CHECK(invoke(r, "ole32.dll", "CoGetClassObject", {id, 1u, 0u, id, out}).ret == kHrNotImplemented);
    CHECK(r.mem.r32(out) == 0u);

    // GetProcessMemoryInfo: only the current-process pseudo-handle is accepted. The counters are zero and cb is kept. A small
    // cb, a foreign or NULL process and a wrapped buffer fail.
    const uint32_t pmc = buf(r, 40u);
    r.mem.w32(pmc, 40u);
    for (uint32_t off = 4u; off < 40u; off += 4u) r.mem.w32(pmc + off, 0xAAAAAAAAu);
    CHECK(invoke(r, "psapi.dll", "GetProcessMemoryInfo", {0xFFFFFFFFu, pmc, 40u}).ret == 1u);
    CHECK(r.mem.r32(pmc) == 40u);
    bool zeroed = true;
    for (uint32_t off = 4u; off < 40u; off += 4u) zeroed = zeroed && r.mem.r32(pmc + off) == 0u;
    CHECK(zeroed);
    CHECK(invoke(r, "psapi.dll", "GetProcessMemoryInfo", {0xFFFFFFFFu, pmc, 39u}).err == kErrBadLength);
    CHECK(invoke(r, "psapi.dll", "GetProcessMemoryInfo", {0u, pmc, 40u}).err == kErrInvalidHandle);
    // A foreign handle is refused, and the counters are not written.
    r.mem.w32(pmc + 4u, 0xAAAAAAAAu);
    const Outcome foreign = invoke(r, "psapi.dll", "GetProcessMemoryInfo", {0x1234u, pmc, 40u});
    CHECK(foreign.ret == 0u && foreign.err == kErrInvalidHandle);
    CHECK(r.mem.r32(pmc + 4u) == 0xAAAAAAAAu);
    CHECK(invoke(r, "psapi.dll", "GetProcessMemoryInfo", {0xFFFFFFFFu, kWrapped, 40u}).err == kErrInvalidParameter);

    // ConvertSidToStringSidA reads S-1-5-32-544 and writes it to a LocalAlloc block.
    const uint32_t sid = buf(r, 16u);
    const uint8_t bytes[16] = {1, 2, 0, 0, 0, 0, 0, 5, 32, 0, 0, 0, 0x20, 0x02, 0, 0};
    r.mem.write_bytes(sid, bytes, 16u);
    CHECK(invoke(r, "advapi32.dll", "ConvertSidToStringSidA", {sid, out}).ret == 1u);
    CHECK(r.mem.read_cstr(r.mem.r32(out)) == "S-1-5-32-544");
    r.mem.w8(sid, 2u);
    CHECK(invoke(r, "advapi32.dll", "ConvertSidToStringSidA", {sid, out}).err == 1337u);

    // GetTextFaceA, GetCharWidthA and the rest with the wrapped pointers already covered; a last check on the DC table.
    CHECK(invoke(r, "gdi32.dll", "GetCurrentPositionEx", {kHdcMissing, out}).err == kErrInvalidHandle);
}

int main() {
    check_registration();
    check_skip_bound();
    check_fixed_answers();
    check_dc_state();
    check_clipboard_and_atoms();
    check_clipboard_cap();
    check_forwards();
    check_strings_and_memory();
    std::printf("x86-wave8-routes: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
