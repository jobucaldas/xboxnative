// SPDX-License-Identifier: GPL-3.0-or-later
// Offline contract test for x86_wave14_routes.h. Guest::register_all() binds none of the 96 names or 21 ordinals,
// register_wave14_routes() binds all of them with their slot counts and calling conventions, and a second call adds nothing. Each
// route runs with a sentinel just past its arguments and is checked against its result, its last error and the guest memory it
// writes. Forward targets and the registry are recording stubs, so no window, socket, registry key or file is touched.
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>
#include "../host/x86/x86_wave14_routes.h"
using namespace x86;

static int checks, failures;
#define CHECK(value) do { ++checks; if (!(value)) { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #value); } } while (0)

struct Expected { const char* dll; const char* name; unsigned argc; Conv conv; };
// Independent copy of the names, slot counts and conventions, from the Wine 10.0 spec files.
static const Expected expected[] = {
    {"avifil32.dll", "AVIFileInit", 0, Conv::Stdcall}, {"avifil32.dll", "AVIFileOpenA", 4, Conv::Stdcall},
    {"avifil32.dll", "AVIFileRelease", 1, Conv::Stdcall}, {"avifil32.dll", "AVIFileGetStream", 4, Conv::Stdcall},
    {"avifil32.dll", "AVIFileCreateStreamA", 3, Conv::Stdcall}, {"avifil32.dll", "AVIMakeCompressedStream", 4, Conv::Stdcall},
    {"avifil32.dll", "AVISaveOptions", 5, Conv::Stdcall}, {"avifil32.dll", "AVIStreamInfoA", 3, Conv::Stdcall},
    {"avifil32.dll", "AVIStreamSetFormat", 4, Conv::Stdcall}, {"avifil32.dll", "AVIStreamWrite", 8, Conv::Stdcall},
    {"avifil32.dll", "AVIStreamGetFrameOpen", 2, Conv::Stdcall}, {"avifil32.dll", "AVIStreamGetFrame", 2, Conv::Stdcall},
    {"avifil32.dll", "AVIStreamGetFrameClose", 1, Conv::Stdcall},
    {"cabinet.dll", "FDICreate", 9, Conv::Cdecl}, {"cabinet.dll", "FDIIsCabinet", 3, Conv::Cdecl},
    {"cabinet.dll", "FDICopy", 7, Conv::Cdecl}, {"cabinet.dll", "FDIDestroy", 1, Conv::Cdecl},
    {"comctl32.dll", "CreateUpDownControl", 12, Conv::Stdcall}, {"comctl32.dll", "CreateStatusWindowW", 4, Conv::Stdcall},
    {"comctl32.dll", "ImageList_Add", 3, Conv::Stdcall}, {"comctl32.dll", "ImageList_AddMasked", 3, Conv::Stdcall},
    {"comctl32.dll", "ImageList_BeginDrag", 4, Conv::Stdcall}, {"comctl32.dll", "ImageList_DragEnter", 3, Conv::Stdcall},
    {"comctl32.dll", "ImageList_DragLeave", 1, Conv::Stdcall}, {"comctl32.dll", "ImageList_DragMove", 2, Conv::Stdcall},
    {"comctl32.dll", "ImageList_EndDrag", 0, Conv::Stdcall}, {"comctl32.dll", "ImageList_GetIcon", 3, Conv::Stdcall},
    {"comctl32.dll", "ImageList_GetIconSize", 3, Conv::Stdcall}, {"comctl32.dll", "ImageList_GetImageCount", 1, Conv::Stdcall},
    {"comctl32.dll", "ImageList_Remove", 2, Conv::Stdcall}, {"comctl32.dll", "ImageList_Replace", 4, Conv::Stdcall},
    {"comctl32.dll", "ImageList_SetBkColor", 2, Conv::Stdcall}, {"comctl32.dll", "ImageList_SetDragCursorImage", 4, Conv::Stdcall},
    {"gdi32.dll", "RemoveFontResourceA", 1, Conv::Stdcall}, {"gdi32.dll", "GdiAlphaBlend", 11, Conv::Stdcall},
    {"gdi32.dll", "SetDCPenColor", 2, Conv::Stdcall},
    {"glu32.dll", "gluLookAt", 18, Conv::Stdcall}, {"glu32.dll", "gluPerspective", 8, Conv::Stdcall},
    {"glu32.dll", "gluProject", 12, Conv::Stdcall}, {"glu32.dll", "gluUnProject", 12, Conv::Stdcall},
    {"glu32.dll", "gluNewTess", 0, Conv::Stdcall}, {"glu32.dll", "gluDeleteTess", 1, Conv::Stdcall},
    {"glu32.dll", "gluBeginPolygon", 1, Conv::Stdcall}, {"glu32.dll", "gluEndPolygon", 1, Conv::Stdcall},
    {"glu32.dll", "gluTessCallback", 3, Conv::Stdcall}, {"glu32.dll", "gluTessVertex", 3, Conv::Stdcall},
    {"glu32.dll", "gluErrorString", 1, Conv::Stdcall},
    {"kernel32.dll", "GetNumberFormatA", 6, Conv::Stdcall}, {"kernel32.dll", "UnlockFileEx", 5, Conv::Stdcall},
    {"kernel32.dll", "ProcessIdToSessionId", 2, Conv::Stdcall}, {"kernel32.dll", "IsProcessInJob", 3, Conv::Stdcall},
    {"mscms.dll", "OpenColorProfileW", 4, Conv::Stdcall}, {"mscms.dll", "CloseColorProfile", 1, Conv::Stdcall},
    {"mscms.dll", "CreateColorTransformW", 4, Conv::Stdcall}, {"mscms.dll", "DeleteColorTransform", 1, Conv::Stdcall},
    {"mscms.dll", "TranslateBitmapBits", 11, Conv::Stdcall},
    {"msi.dll", "MsiLocateComponentW", 3, Conv::Stdcall},
    {"msimg32.dll", "AlphaBlend", 11, Conv::Stdcall},
    {"msvfw32.dll", "VideoForWindowsVersion", 0, Conv::Stdcall},
    {"netapi32.dll", "Netbios", 1, Conv::Stdcall},
    {"ole32.dll", "OleDuplicateData", 3, Conv::Stdcall}, {"ole32.dll", "OleIsCurrentClipboard", 1, Conv::Stdcall},
    {"oleacc.dll", "AccessibleObjectFromWindow", 4, Conv::Stdcall},
    {"oleaut32.dll", "SafeArrayCreate", 3, Conv::Stdcall}, {"oleaut32.dll", "VarBstrFromDate", 5, Conv::Stdcall},
    {"oleaut32.dll", "VariantTimeToDosDateTime", 4, Conv::Stdcall}, {"oleaut32.dll", "DosDateTimeToVariantTime", 3, Conv::Stdcall},
    {"oleaut32.dll", "SystemTimeToVariantTime", 2, Conv::Stdcall}, {"oleaut32.dll", "VariantTimeToSystemTime", 3, Conv::Stdcall},
    {"oleaut32.dll", "SafeArrayGetUBound", 3, Conv::Stdcall}, {"oleaut32.dll", "SafeArrayGetLBound", 3, Conv::Stdcall},
    {"oleaut32.dll", "SafeArrayLock", 1, Conv::Stdcall}, {"oleaut32.dll", "SafeArrayUnlock", 1, Conv::Stdcall},
    {"oleaut32.dll", "SafeArrayAccessData", 2, Conv::Stdcall}, {"oleaut32.dll", "SafeArrayUnaccessData", 1, Conv::Stdcall},
    {"oleaut32.dll", "GetActiveObject", 3, Conv::Stdcall},
    {"psapi.dll", "QueryWorkingSet", 3, Conv::Stdcall},
    {"rpcrt4.dll", "UuidToStringW", 2, Conv::Stdcall}, {"rpcrt4.dll", "RpcStringFreeW", 1, Conv::Stdcall},
    {"shlwapi.dll", "SHGetValueA", 6, Conv::Stdcall}, {"shlwapi.dll", "StrCmpW", 2, Conv::Stdcall},
    {"shlwapi.dll", "PathGetCharTypeW", 1, Conv::Stdcall}, {"shlwapi.dll", "PathRemoveExtensionW", 1, Conv::Stdcall},
    {"shlwapi.dll", "UrlCreateFromPathA", 4, Conv::Stdcall}, {"shlwapi.dll", "UrlCreateFromPathW", 4, Conv::Stdcall},
    {"user32.dll", "MessageBoxExW", 5, Conv::Stdcall}, {"user32.dll", "SetMenuInfo", 2, Conv::Stdcall},
    {"user32.dll", "GetMenuStringW", 5, Conv::Stdcall}, {"user32.dll", "GetMenuDefaultItem", 3, Conv::Stdcall},
    {"user32.dll", "LoadCursorFromFileA", 1, Conv::Stdcall},
    {"userenv.dll", "CreateEnvironmentBlock", 3, Conv::Stdcall}, {"userenv.dll", "DestroyEnvironmentBlock", 1, Conv::Stdcall},
    {"userenv.dll", "GetProfileType", 1, Conv::Stdcall},
    {"ws2_32.dll", "WSASocketW", 6, Conv::Stdcall}, {"ws2_32.dll", "GetAddrInfoW", 4, Conv::Stdcall},
    {"ws2_32.dll", "FreeAddrInfoW", 1, Conv::Stdcall},
};
static_assert(sizeof expected / sizeof expected[0] == 96, "96 route names: the export set");

struct ExpectedOrdinal { const char* dll; uint16_t number; const char* name; };
static const ExpectedOrdinal expected_ordinals[] = {
    {"cabinet.dll", 20, "FDICreate"}, {"cabinet.dll", 21, "FDIIsCabinet"}, {"cabinet.dll", 22, "FDICopy"},
    {"cabinet.dll", 23, "FDIDestroy"}, {"comctl32.dll", 16, "CreateUpDownControl"}, {"msi.dll", 90, "MsiLocateComponentW"},
    {"msvfw32.dll", 2, "VideoForWindowsVersion"}, {"oleaut32.dll", 10, "VariantCopy"},
    {"oleaut32.dll", 13, "VariantTimeToDosDateTime"}, {"oleaut32.dll", 14, "DosDateTimeToVariantTime"},
    {"oleaut32.dll", 15, "SafeArrayCreate"}, {"oleaut32.dll", 19, "SafeArrayGetUBound"}, {"oleaut32.dll", 20, "SafeArrayGetLBound"},
    {"oleaut32.dll", 21, "SafeArrayLock"}, {"oleaut32.dll", 22, "SafeArrayUnlock"}, {"oleaut32.dll", 23, "SafeArrayAccessData"},
    {"oleaut32.dll", 24, "SafeArrayUnaccessData"}, {"oleaut32.dll", 35, "GetActiveObject"}, {"oleaut32.dll", 114, "VarBstrFromDate"},
    {"oleaut32.dll", 184, "SystemTimeToVariantTime"}, {"oleaut32.dll", 185, "VariantTimeToSystemTime"},
};
static_assert(sizeof expected_ordinals / sizeof expected_ordinals[0] == 21, "21 ordinals: the ordinal set");

// Guest addresses. The stack sits at kStack. 0x1000 to 0x31000 is mapped read, write and execute.
constexpr uint32_t kStack = 0x2f000;
constexpr uint32_t kSentinel = 0xdeadbeefu;
constexpr uint32_t kUnmapped = 0x40000000u;
constexpr uint32_t kHdcKnown = 0x1234u, kHdcMissing = 0x9999u;
constexpr uint32_t kErrInvalidHandle = 6u, kErrInvalidParameter = 87u, kErrCallNotImplemented = 120u;
constexpr uint32_t kErrInsufficientBuffer = 122u, kErrFileNotFound = 2u, kErrInvalidMenu = 1401u, kWsaHostNotFound = 11001u;
constexpr uint32_t kHrInvalidArg = 0x80070057u, kHrNotImplemented = 0x80004001u, kHrPointer = 0x80004003u;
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

static uint32_t buf(Rig& r, uint32_t bytes) {
    const uint32_t p = r.guest.heap.alloc(bytes);
    const std::vector<uint8_t> zero(bytes, 0u);
    r.mem.write_bytes(p, zero.data(), bytes);
    return p;
}

static void put_ansi(Rig& r, uint32_t addr, const char* s) {
    r.mem.write_bytes(addr, s, static_cast<uint32_t>(std::strlen(s) + 1u));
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

// A NUL-terminated UTF-16 copy of `text` on the guest heap.
static uint32_t wide(Rig& r, const std::string& text) {
    const uint32_t p = buf(r, 2u * static_cast<uint32_t>(text.size() + 1u));
    for (uint32_t i = 0; i < text.size(); ++i) r.mem.w(p + 2u * i, static_cast<uint8_t>(text[i]), 2u);
    return p;
}

static std::u16string get_wide(Rig& r, uint32_t addr) {
    std::u16string s;
    for (uint32_t i = 0; i < 300u; ++i) {
        const uint32_t unit = r.mem.r(addr + 2u * i, 2u);
        if (unit == 0u) break;
        s.push_back(static_cast<char16_t>(unit));
    }
    return s;
}

static std::vector<uint32_t> zeros(size_t n) { return std::vector<uint32_t>(n, 0u); }

// The eleven dwords of GdiAlphaBlend, with the destination and the source DC.
static std::vector<uint32_t> blend_args(uint32_t dst, uint32_t src) {
    return {dst, 0u, 0u, 0u, 0u, src, 0u, 0u, 0u, 0u, 0u};
}

// Recording stubs for the forward targets. Each keeps how many times it ran and the dwords of its last call.
struct Call { unsigned count = 0; std::vector<uint32_t> args; };
static std::map<std::string, Call> calls_by_name;

static void add_stub(Rig& r, const char* dll, const char* name, unsigned argc, std::function<uint32_t(Cpu&)> fn) {
    const std::string key = std::string(dll) + "!" + name;
    calls_by_name[key] = Call{};
    r.reg.add(dll, name, Conv::Stdcall, argc, [key, argc, fn](Cpu& c) -> uint32_t {
        Call& call = calls_by_name[key];
        ++call.count;
        call.args.clear();
        for (unsigned i = 0; i < argc; ++i) call.args.push_back(c.arg(i));
        return fn ? fn(c) : 0u;
    });
}

static unsigned call_count(const char* dll, const char* name) { return calls_by_name[std::string(dll) + "!" + name].count; }
static const std::vector<uint32_t>& call_args(const char* dll, const char* name) {
    return calls_by_name[std::string(dll) + "!" + name].args;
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
        if (it->second.argc != e.argc || it->second.conv != e.conv) {
            ++failures;
            std::printf("FAIL %s: %s!%s argc %u conv %d\n", label, e.dll, e.name, it->second.argc, static_cast<int>(it->second.conv));
        }
    }
}

// The ordinal table: every ordinal maps to its name.
static void check_ordinals(Registry& reg, const char* label) {
    for (const ExpectedOrdinal& o : expected_ordinals) {
        auto it = reg.ordinals.find({std::string(o.dll), o.number});
        ++checks;
        if (it == reg.ordinals.end() || it->second != Registry::key_sym(o.name)) {
            ++failures;
            std::printf("FAIL %s: %s#%u is not %s\n", label, o.dll, static_cast<unsigned>(o.number), o.name);
        }
    }
}

int main() {
    // ---- register_all binds none of the 96 names or 21 ordinals, and the register call adds exactly them ----
    {
        Rig r;
        r.guest.register_all();
        CHECK(r.reg.map.count({std::string("oleaut32.dll"), Registry::key_sym("VariantCopy")}) == 1u);
        const size_t names_before = r.reg.map.size(), ordinals_before = r.reg.ordinals.size();
        for (const Expected& e : expected) CHECK(r.reg.map.count({std::string(e.dll), Registry::key_sym(e.name)}) == 0u);
        for (const ExpectedOrdinal& o : expected_ordinals) CHECK(r.reg.ordinals.count({std::string(o.dll), o.number}) == 0u);
        register_wave14_routes(r.guest);
        CHECK(r.reg.map.size() == names_before + 96u);
        CHECK(r.reg.ordinals.size() == ordinals_before + 21u);
        check_table(r.reg, "register_all");
        check_ordinals(r.reg, "register_all");
        // ordinal 10 of oleaut32 is VariantCopy, and VariantCopy is the bound name
        CHECK((r.reg.ordinals[{std::string("oleaut32.dll"), 10u}] == Registry::key_sym("VariantCopy")));
        register_wave14_routes(r.guest);
        CHECK(r.reg.map.size() == names_before + 96u);
        CHECK(r.reg.ordinals.size() == ordinals_before + 21u);
    }

    // ---- a blank registry gets all 96 names and 21 ordinals, and a second call adds nothing ----
    {
        Rig r;
        register_wave14_routes(r.guest);
        CHECK(r.reg.map.size() == 96u);
        CHECK(r.reg.ordinals.size() == 21u);
        check_table(r.reg, "blank");
        check_ordinals(r.reg, "blank");
        register_wave14_routes(r.guest);
        CHECK(r.reg.map.size() == 96u);
        CHECK(r.reg.ordinals.size() == 21u);
    }

    // ---- a route and an ordinal bound before the call are kept, and the rest are added ----
    {
        Rig r;
        r.reg.add("user32.dll", "SetMenuInfo", Conv::Stdcall, 2u, [](Cpu&) -> uint32_t { return 77u; });
        r.reg.add_ordinal("oleaut32.dll", 15u, "PreboundSafeArrayCreate");
        register_wave14_routes(r.guest);
        CHECK(r.reg.map.size() == 96u);
        CHECK(r.reg.ordinals.size() == 21u);
        CHECK(invoke(r, "user32.dll", "SetMenuInfo", {0u, 0u}).ret == 77u);
        CHECK((r.reg.ordinals[{std::string("oleaut32.dll"), 15u}] == Registry::key_sym("PreboundSafeArrayCreate")));
    }

    // ---- avifil32, cabinet, comctl32, ole32 and oleacc: fixed results, outputs zeroed where they are writable ----
    {
        Rig r;
        register_wave14_routes(r.guest);
        Outcome o = invoke(r, "avifil32.dll", "AVIFileInit", {});
        CHECK(o.ret == 0u && o.err == 0u);
        o = invoke(r, "avifil32.dll", "AVIFileRelease", {1u});
        CHECK(o.ret == 0u && o.err == 0u);
        const uint32_t ppfile = buf(r, 4);
        r.mem.w32(ppfile, 0xAAAAAAAAu);
        o = invoke(r, "avifil32.dll", "AVIFileOpenA", {ppfile, 0u, 0u, 0u});
        CHECK(o.ret == 0x8004406Fu && r.mem.r32(ppfile) == 0u);
        CHECK(invoke(r, "avifil32.dll", "AVIFileOpenA", {kUnmapped, 0u, 0u, 0u}).ret == 0x8004406Fu);
        const uint32_t ppavi = buf(r, 4);
        r.mem.w32(ppavi, 0xAAAAAAAAu);
        o = invoke(r, "avifil32.dll", "AVIFileGetStream", {0u, ppavi, 0u, 0u});
        CHECK(o.ret == 0x80044073u && r.mem.r32(ppavi) == 0u);
        r.mem.w32(ppavi, 0xAAAAAAAAu);
        o = invoke(r, "avifil32.dll", "AVIFileCreateStreamA", {0u, ppavi, 0u});
        CHECK(o.ret == 0x80044065u && r.mem.r32(ppavi) == 0u);
        const uint32_t ppcomp = buf(r, 4);
        r.mem.w32(ppcomp, 0xAAAAAAAAu);
        o = invoke(r, "avifil32.dll", "AVIMakeCompressedStream", {ppcomp, 0u, 0u, 0u});
        CHECK(o.ret == 0x80044065u && r.mem.r32(ppcomp) == 0u);
        CHECK(invoke(r, "avifil32.dll", "AVISaveOptions", {0u, 0u, 0u, 0u, 0u}).ret == 0u);
        CHECK(invoke(r, "avifil32.dll", "AVIStreamInfoA", {0u, 0u, 0u}).ret == 0x80044068u);
        CHECK(invoke(r, "avifil32.dll", "AVIStreamSetFormat", {0u, 0u, 0u, 0u}).ret == 0x80044068u);
        CHECK(invoke(r, "avifil32.dll", "AVIStreamWrite", {0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u}).ret == 0x80044068u);
        CHECK(invoke(r, "avifil32.dll", "AVIStreamGetFrameOpen", {0u, 0u}).ret == 0u);
        CHECK(invoke(r, "avifil32.dll", "AVIStreamGetFrame", {0u, 0u}).ret == 0u);
        o = invoke(r, "avifil32.dll", "AVIStreamGetFrameClose", {0u});
        CHECK(o.ret == 0x80044068u && o.err == 0u);

        // cabinet, cdecl: FDICreate zeroes the 12-byte ERF when it is writable and returns NULL
        const uint32_t perf = buf(r, 12);
        r.mem.w32(perf, 0xAAAAAAAAu);
        r.mem.w32(perf + 8u, 0xAAAAAAAAu);
        CHECK(invoke(r, "cabinet.dll", "FDICreate", {0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, perf}).ret == 0u);
        CHECK(r.mem.r32(perf) == 0u && r.mem.r32(perf + 8u) == 0u);
        CHECK(invoke(r, "cabinet.dll", "FDICreate", {0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, kUnmapped}).ret == 0u);
        CHECK(invoke(r, "cabinet.dll", "FDIIsCabinet", {0u, 0u, 0u}).ret == 0u);
        CHECK(invoke(r, "cabinet.dll", "FDICopy", {0u, 0u, 0u, 0u, 0u, 0u, 0u}).ret == 0u);
        CHECK(invoke(r, "cabinet.dll", "FDIDestroy", {0u}).ret == 0u);

        // comctl32: the two window functions fail with ERROR_CALL_NOT_IMPLEMENTED, and the image list stubs return fixed values
        o = invoke(r, "comctl32.dll", "CreateUpDownControl", zeros(12));
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented);
        o = invoke(r, "comctl32.dll", "CreateStatusWindowW", zeros(4));
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented);
        CHECK(invoke(r, "comctl32.dll", "ImageList_Add", zeros(3)).ret == kMinusOne);
        CHECK(invoke(r, "comctl32.dll", "ImageList_AddMasked", zeros(3)).ret == kMinusOne);
        CHECK(invoke(r, "comctl32.dll", "ImageList_SetBkColor", zeros(2)).ret == kMinusOne);
        CHECK(invoke(r, "comctl32.dll", "ImageList_BeginDrag", zeros(4)).ret == 0u);
        CHECK(invoke(r, "comctl32.dll", "ImageList_DragEnter", zeros(3)).ret == 0u);
        CHECK(invoke(r, "comctl32.dll", "ImageList_DragLeave", zeros(1)).ret == 0u);
        CHECK(invoke(r, "comctl32.dll", "ImageList_DragMove", zeros(2)).ret == 0u);
        CHECK(invoke(r, "comctl32.dll", "ImageList_EndDrag", {}).ret == 0u);
        CHECK(invoke(r, "comctl32.dll", "ImageList_GetIcon", zeros(3)).ret == 0u);
        CHECK(invoke(r, "comctl32.dll", "ImageList_GetImageCount", zeros(1)).ret == 0u);
        CHECK(invoke(r, "comctl32.dll", "ImageList_Remove", zeros(2)).ret == 0u);
        CHECK(invoke(r, "comctl32.dll", "ImageList_Replace", zeros(4)).ret == 0u);
        CHECK(invoke(r, "comctl32.dll", "ImageList_SetDragCursorImage", zeros(4)).ret == 0u);
        // ImageList_GetIconSize leaves its two outputs alone
        const uint32_t cx = buf(r, 4), cy = buf(r, 4);
        r.mem.w32(cx, 0xAAu);
        r.mem.w32(cy, 0xBBu);
        CHECK(invoke(r, "comctl32.dll", "ImageList_GetIconSize", {0u, cx, cy}).ret == 0u);
        CHECK(r.mem.r32(cx) == 0xAAu && r.mem.r32(cy) == 0xBBu);

        // ole32 and oleacc
        CHECK(invoke(r, "ole32.dll", "OleDuplicateData", zeros(3)).ret == 0u);
        CHECK(invoke(r, "ole32.dll", "OleIsCurrentClipboard", zeros(1)).ret == 1u);
        const uint32_t pobj = buf(r, 4);
        r.mem.w32(pobj, 0xAAAAAAAAu);
        CHECK(invoke(r, "oleacc.dll", "AccessibleObjectFromWindow", {0u, 0u, 0u, pobj}).ret == 0x80004002u);
        CHECK(r.mem.r32(pobj) == 0u);
        CHECK(invoke(r, "oleacc.dll", "AccessibleObjectFromWindow", {0u, 0u, 0u, kUnmapped}).ret == 0x80004002u);
    }

    // ---- gdi32, glu32 and msimg32: the DC checks, the pen colour and the error strings ----
    {
        Rig r;
        register_wave14_routes(r.guest);
        r.guest.gdi_dcs[kHdcKnown];
        Outcome o = invoke(r, "gdi32.dll", "GdiAlphaBlend", blend_args(kHdcMissing, kHdcKnown));
        CHECK(o.ret == 0u && o.err == kErrInvalidHandle);
        o = invoke(r, "gdi32.dll", "GdiAlphaBlend", blend_args(kHdcKnown, kHdcMissing));
        CHECK(o.ret == 0u && o.err == kErrInvalidHandle);
        o = invoke(r, "gdi32.dll", "GdiAlphaBlend", blend_args(kHdcKnown, kHdcKnown));
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented);
        o = invoke(r, "msimg32.dll", "AlphaBlend", blend_args(kHdcMissing, kHdcKnown));
        CHECK(o.ret == 0u && o.err == kErrInvalidHandle);
        o = invoke(r, "msimg32.dll", "AlphaBlend", blend_args(kHdcKnown, kHdcKnown));
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented);
        o = invoke(r, "gdi32.dll", "RemoveFontResourceA", {0u});
        CHECK(o.ret == 0u && o.err == kErrFileNotFound);
        // SetDCPenColor starts at black, returns the previous colour, and fails with CLR_INVALID for an unknown DC
        o = invoke(r, "gdi32.dll", "SetDCPenColor", {kHdcKnown, 0x010203u});
        CHECK(o.ret == 0u);
        CHECK(invoke(r, "gdi32.dll", "SetDCPenColor", {kHdcKnown, 0x0405u}).ret == 0x010203u);
        o = invoke(r, "gdi32.dll", "SetDCPenColor", {kHdcMissing, 0x00FF00u});
        CHECK(o.ret == kMinusOne && o.err == kErrInvalidHandle);
        CHECK(invoke(r, "gdi32.dll", "SetDCPenColor", {0u, 0u}).ret == kMinusOne);

        // glu32 routes that return nothing: all are 0
        CHECK(invoke(r, "glu32.dll", "gluLookAt", zeros(18)).ret == 0u);
        CHECK(invoke(r, "glu32.dll", "gluPerspective", zeros(8)).ret == 0u);
        CHECK(invoke(r, "glu32.dll", "gluProject", zeros(12)).ret == 0u);
        CHECK(invoke(r, "glu32.dll", "gluUnProject", zeros(12)).ret == 0u);
        CHECK(invoke(r, "glu32.dll", "gluNewTess", {}).ret == 0u);
        CHECK(invoke(r, "glu32.dll", "gluDeleteTess", zeros(1)).ret == 0u);
        CHECK(invoke(r, "glu32.dll", "gluBeginPolygon", zeros(1)).ret == 0u);
        CHECK(invoke(r, "glu32.dll", "gluEndPolygon", zeros(1)).ret == 0u);
        CHECK(invoke(r, "glu32.dll", "gluTessCallback", zeros(3)).ret == 0u);
        CHECK(invoke(r, "glu32.dll", "gluTessVertex", zeros(3)).ret == 0u);

        // gluErrorString: each message is a guest string, cached per message, and an unknown code is "unknown error"
        const uint32_t none = invoke(r, "glu32.dll", "gluErrorString", {0u}).ret;
        CHECK(none != 0u && get_ansi(r, none) == "no error");
        CHECK(invoke(r, "glu32.dll", "gluErrorString", {0u}).ret == none);
        CHECK(get_ansi(r, invoke(r, "glu32.dll", "gluErrorString", {0x0500u}).ret) == "invalid enumerant");
        CHECK(get_ansi(r, invoke(r, "glu32.dll", "gluErrorString", {0x0502u}).ret) == "invalid operation");
        CHECK(get_ansi(r, invoke(r, "glu32.dll", "gluErrorString", {0x0505u}).ret) == "out of memory");
        CHECK(get_ansi(r, invoke(r, "glu32.dll", "gluErrorString", {0x9999u}).ret) == "unknown error");
        CHECK(get_ansi(r, invoke(r, "glu32.dll", "gluErrorString", {0x0506u}).ret) == "unknown error");
    }

    // ---- kernel32: GetNumberFormatA, UnlockFileEx, ProcessIdToSessionId and IsProcessInJob ----
    {
        Rig r;
        register_wave14_routes(r.guest);
        const uint32_t value = buf(r, 32), out = buf(r, 32);
        put_ansi(r, value, "1234567.891");
        // the size query is the length with the NUL, and no output is written
        Outcome o = invoke(r, "kernel32.dll", "GetNumberFormatA", {0x0409u, 0u, value, 0u, 0u, 0u});
        CHECK(o.ret == 13u && o.err == 0u);
        o = invoke(r, "kernel32.dll", "GetNumberFormatA", {0x0409u, 0u, value, 0u, out, 13u});
        CHECK(o.ret == 13u && get_ansi(r, out) == "1,234,567.89");
        o = invoke(r, "kernel32.dll", "GetNumberFormatA", {0x0409u, 0u, value, 0u, out, 12u});
        CHECK(o.ret == 0u && o.err == kErrInsufficientBuffer);
        put_ansi(r, value, "-0.5");
        o = invoke(r, "kernel32.dll", "GetNumberFormatA", {0u, 0u, value, 0u, out, 32u});
        CHECK(o.ret == 6u && get_ansi(r, out) == "-0.50");
        put_ansi(r, value, "007");
        o = invoke(r, "kernel32.dll", "GetNumberFormatA", {0u, 0u, value, 0u, out, 32u});
        CHECK(o.ret == 5u && get_ansi(r, out) == "7.00");
        // a format with three digits, a comma decimal and a dot thousands separator: the fraction is cut, not rounded
        const uint32_t format = buf(r, 24), decimal = buf(r, 4), thousand = buf(r, 4);
        put_ansi(r, decimal, ",");
        put_ansi(r, thousand, ".");
        r.mem.w32(format, 3u);
        r.mem.w32(format + 12u, decimal);
        r.mem.w32(format + 16u, thousand);
        put_ansi(r, value, "1234.5678");
        o = invoke(r, "kernel32.dll", "GetNumberFormatA", {0u, 0u, value, format, out, 32u});
        CHECK(o.ret == 10u && get_ansi(r, out) == "1.234,567");
        // errors: a missing or bad value, a negative capacity, a NumDigits above 32, a NULL separator, an unwritable output
        CHECK(invoke(r, "kernel32.dll", "GetNumberFormatA", {0u, 0u, 0u, 0u, out, 32u}).err == kErrInvalidParameter);
        put_ansi(r, value, "abc");
        CHECK(invoke(r, "kernel32.dll", "GetNumberFormatA", {0u, 0u, value, 0u, out, 32u}).err == kErrInvalidParameter);
        put_ansi(r, value, "1.2.3");
        CHECK(invoke(r, "kernel32.dll", "GetNumberFormatA", {0u, 0u, value, 0u, out, 32u}).err == kErrInvalidParameter);
        CHECK(invoke(r, "kernel32.dll", "GetNumberFormatA", {0u, 0u, value, 0u, out, kMinusOne}).err == kErrInvalidParameter);
        r.mem.w32(format, 33u);
        CHECK(invoke(r, "kernel32.dll", "GetNumberFormatA", {0u, 0u, value, format, out, 32u}).err == kErrInvalidParameter);
        r.mem.w32(format, 3u);
        r.mem.w32(format + 12u, 0u);
        CHECK(invoke(r, "kernel32.dll", "GetNumberFormatA", {0u, 0u, value, format, out, 32u}).err == kErrInvalidParameter);
        CHECK(invoke(r, "kernel32.dll", "GetNumberFormatA", {0u, 0u, value, 0u, kUnmapped, 32u}).err == kErrInvalidParameter);

        // ProcessIdToSessionId: the current process and 0 are session 1; another process is refused and the output is left alone
        const uint32_t session = buf(r, 4);
        CHECK(invoke(r, "kernel32.dll", "ProcessIdToSessionId", {0x1000u, session}).ret == 1u);
        CHECK(r.mem.r32(session) == 1u);
        r.mem.w32(session, 0u);
        CHECK(invoke(r, "kernel32.dll", "ProcessIdToSessionId", {0u, session}).ret == 1u);
        CHECK(r.mem.r32(session) == 1u);
        r.mem.w32(session, 0xAAu);
        o = invoke(r, "kernel32.dll", "ProcessIdToSessionId", {0x2222u, session});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter && r.mem.r32(session) == 0xAAu);
        o = invoke(r, "kernel32.dll", "ProcessIdToSessionId", {0x1000u, kUnmapped});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);

        // IsProcessInJob: the current process with no job is FALSE, and any other handle is ERROR_INVALID_HANDLE
        const uint32_t result = buf(r, 4);
        r.mem.w32(result, 0xAAu);
        o = invoke(r, "kernel32.dll", "IsProcessInJob", {kMinusOne, 0u, result});
        CHECK(o.ret == 1u && r.mem.r32(result) == 0u);
        r.mem.w32(result, 0xAAu);
        o = invoke(r, "kernel32.dll", "IsProcessInJob", {0x1234u, 0u, result});
        CHECK(o.ret == 0u && o.err == kErrInvalidHandle && r.mem.r32(result) == 0xAAu);
        o = invoke(r, "kernel32.dll", "IsProcessInJob", {kMinusOne, 5u, result});
        CHECK(o.ret == 0u && o.err == kErrInvalidHandle);
        o = invoke(r, "kernel32.dll", "IsProcessInJob", {kMinusOne, 0u, kUnmapped});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);
    }

    // ---- kernel32 UnlockFileEx forwards the handle, offsets and counts to UnlockFile, and reports what UnlockFile reports ----
    {
        Rig r;
        register_wave14_routes(r.guest);
        const uint32_t overlapped = buf(r, 20);
        r.mem.w32(overlapped + 8u, 0x11111111u);
        r.mem.w32(overlapped + 12u, 0x22222222u);
        // with UnlockFile unbound, the call is ERROR_CALL_NOT_IMPLEMENTED and FALSE
        Outcome o = invoke(r, "kernel32.dll", "UnlockFileEx", {0x50000001u, 0u, 0x30u, 0x40u, overlapped});
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented);
        // the handle, the offsets and the counts are forwarded, and UnlockFile's result is returned
        add_stub(r, "kernel32.dll", "UnlockFile", 5u, [](Cpu&) -> uint32_t { return 1u; });
        CHECK(invoke(r, "kernel32.dll", "UnlockFileEx", {0x50000001u, 0u, 0x30u, 0x40u, overlapped}).ret == 1u);
        CHECK(call_args("kernel32.dll", "UnlockFile") == (std::vector<uint32_t>{0x50000001u, 0x11111111u, 0x22222222u, 0x30u, 0x40u}));
        // UnlockFile's failure and its last error come back unchanged
        r.reg.add("kernel32.dll", "UnlockFile", Conv::Stdcall, 5u, [&r](Cpu&) -> uint32_t {
            r.guest.set_last_error(158u);  // ERROR_NOT_LOCKED
            return 0u;
        });
        o = invoke(r, "kernel32.dll", "UnlockFileEx", {0x50000001u, 0u, 0x30u, 0x40u, overlapped});
        CHECK(o.ret == 0u && o.err == 158u);
        r.reg.add("kernel32.dll", "UnlockFile", Conv::Stdcall, 5u, [&r](Cpu&) -> uint32_t {
            r.guest.set_last_error(kErrInvalidHandle);
            return 0u;
        });
        o = invoke(r, "kernel32.dll", "UnlockFileEx", {0x1234u, 0u, 0x30u, 0x40u, overlapped});
        CHECK(o.ret == 0u && o.err == kErrInvalidHandle);
        // a nonzero reserved value or an unreadable OVERLAPPED is ERROR_INVALID_PARAMETER, and UnlockFile is not called
        add_stub(r, "kernel32.dll", "UnlockFile", 5u, [](Cpu&) -> uint32_t { return 1u; });
        o = invoke(r, "kernel32.dll", "UnlockFileEx", {0x50000001u, 1u, 0x30u, 0x40u, overlapped});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);
        o = invoke(r, "kernel32.dll", "UnlockFileEx", {0x50000001u, 0u, 0x30u, 0x40u, kUnmapped});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);
        CHECK(call_count("kernel32.dll", "UnlockFile") == 0u);
    }

    // ---- mscms, msi, msvfw32, netapi32, oleaut32, psapi: fixed results ----
    {
        Rig r;
        register_wave14_routes(r.guest);
        Outcome o = invoke(r, "mscms.dll", "OpenColorProfileW", zeros(4));
        CHECK(o.ret == 0u && o.err == kErrFileNotFound);
        o = invoke(r, "mscms.dll", "CloseColorProfile", zeros(1));
        CHECK(o.ret == 0u && o.err == kErrInvalidHandle);
        o = invoke(r, "mscms.dll", "CreateColorTransformW", zeros(4));
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented);
        o = invoke(r, "mscms.dll", "DeleteColorTransform", zeros(1));
        CHECK(o.ret == 0u && o.err == kErrInvalidHandle);
        o = invoke(r, "mscms.dll", "TranslateBitmapBits", zeros(11));
        CHECK(o.ret == 0u && o.err == kErrInvalidHandle);
        CHECK(invoke(r, "msi.dll", "MsiLocateComponentW", zeros(3)).ret == kMinusOne);
        CHECK(invoke(r, "msvfw32.dll", "VideoForWindowsVersion", {}).ret == 0x0001000Au);

        // Netbios writes NRC_SYSTEM to ncb_retcode (offset 1) and ncb_cmd_cplt (offset 49) when the NCB is writable
        const uint32_t ncb = buf(r, 64);
        CHECK(invoke(r, "netapi32.dll", "Netbios", {ncb}).ret == 0x40u);
        CHECK(r.mem.r8(ncb + 1u) == 0x40u && r.mem.r8(ncb + 49u) == 0x40u);
        CHECK(invoke(r, "netapi32.dll", "Netbios", {kUnmapped}).ret == 0x40u);

        CHECK(invoke(r, "oleaut32.dll", "SafeArrayCreate", zeros(3)).ret == 0u);
        const uint32_t bstr = buf(r, 4);
        r.mem.w32(bstr, 0xAAAAAAAAu);
        CHECK(invoke(r, "oleaut32.dll", "VarBstrFromDate", {0u, 0u, 0u, 0u, bstr}).ret == kHrNotImplemented);
        CHECK(r.mem.r32(bstr) == 0u);
        CHECK(invoke(r, "oleaut32.dll", "VariantTimeToDosDateTime", zeros(4)).ret == 0u);
        CHECK(invoke(r, "oleaut32.dll", "DosDateTimeToVariantTime", zeros(3)).ret == 0u);
        CHECK(invoke(r, "oleaut32.dll", "SystemTimeToVariantTime", zeros(2)).ret == 0u);
        CHECK(invoke(r, "oleaut32.dll", "VariantTimeToSystemTime", zeros(3)).ret == 0u);
        CHECK(invoke(r, "oleaut32.dll", "SafeArrayGetUBound", zeros(3)).ret == kHrInvalidArg);
        CHECK(invoke(r, "oleaut32.dll", "SafeArrayGetLBound", zeros(3)).ret == kHrInvalidArg);
        CHECK(invoke(r, "oleaut32.dll", "SafeArrayLock", zeros(1)).ret == kHrInvalidArg);
        CHECK(invoke(r, "oleaut32.dll", "SafeArrayUnlock", zeros(1)).ret == kHrInvalidArg);
        const uint32_t pdata = buf(r, 4);
        r.mem.w32(pdata, 0xAAAAAAAAu);
        CHECK(invoke(r, "oleaut32.dll", "SafeArrayAccessData", {0u, pdata}).ret == kHrInvalidArg);
        CHECK(r.mem.r32(pdata) == 0u);
        CHECK(invoke(r, "oleaut32.dll", "SafeArrayUnaccessData", zeros(1)).ret == kHrInvalidArg);
        const uint32_t punk = buf(r, 4);
        r.mem.w32(punk, 0xAAAAAAAAu);
        CHECK(invoke(r, "oleaut32.dll", "GetActiveObject", {0u, 0u, punk}).ret == 0x800401E3u);
        CHECK(r.mem.r32(punk) == 0u);

        o = invoke(r, "psapi.dll", "QueryWorkingSet", zeros(3));
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented);
    }

    // ---- rpcrt4: UuidToStringW and RpcStringFreeW ----
    {
        Rig r;
        register_wave14_routes(r.guest);
        const uint32_t uuid = buf(r, 16), out = buf(r, 4);
        const uint8_t id[16] = {0x78, 0x56, 0x34, 0x12, 0xBC, 0x9A, 0xF0, 0xDE, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88};
        r.mem.write_bytes(uuid, id, 16u);
        Outcome o = invoke(r, "rpcrt4.dll", "UuidToStringW", {uuid, out});
        const uint32_t text = r.mem.r32(out);
        CHECK(o.ret == 0u && text != 0u && get_wide(r, text) == u"12345678-9abc-def0-1122-334455667788");
        CHECK(r.guest.heap.size_of(text) >= 74u);  // the heap rounds each block up to 8 bytes
        o = invoke(r, "rpcrt4.dll", "RpcStringFreeW", {out});
        CHECK(o.ret == 0u && r.mem.r32(out) == 0u && r.guest.heap.size_of(text) == 0u);

        // the nil UUID is written for a NULL UUID
        o = invoke(r, "rpcrt4.dll", "UuidToStringW", {0u, out});
        CHECK(o.ret == 0u && get_wide(r, r.mem.r32(out)) == u"00000000-0000-0000-0000-000000000000");
        CHECK(invoke(r, "rpcrt4.dll", "RpcStringFreeW", {out}).ret == 0u);
        // an unwritable output, or an unreadable UUID, is RPC_S_INVALID_ARG; the output is cleared for the unreadable UUID
        CHECK(invoke(r, "rpcrt4.dll", "UuidToStringW", {0u, kUnmapped}).ret == kErrInvalidParameter);
        r.mem.w32(out, 0xAAu);
        CHECK(invoke(r, "rpcrt4.dll", "UuidToStringW", {kUnmapped, out}).ret == kErrInvalidParameter);
        CHECK(r.mem.r32(out) == 0u);
        CHECK(invoke(r, "rpcrt4.dll", "RpcStringFreeW", {kUnmapped}).ret == kErrInvalidParameter);
        // a pointer that is not a guest heap block is cleared and not released
        r.mem.w32(out, 0x12345u);
        CHECK(invoke(r, "rpcrt4.dll", "RpcStringFreeW", {out}).ret == 0u && r.mem.r32(out) == 0u);
    }

    // ---- shlwapi: StrCmpW, PathGetCharTypeW, PathRemoveExtensionW and UrlCreateFromPathA and W ----
    {
        Rig r;
        register_wave14_routes(r.guest);
        const uint32_t a = wide(r, "a"), abc = wide(r, "abc"), abd = wide(r, "abd"), ab = wide(r, "ab");
        CHECK(invoke(r, "shlwapi.dll", "StrCmpW", {0u, 0u}).ret == 0u);
        CHECK(invoke(r, "shlwapi.dll", "StrCmpW", {0u, a}).ret == kMinusOne);
        CHECK(invoke(r, "shlwapi.dll", "StrCmpW", {a, 0u}).ret == 1u);
        CHECK(invoke(r, "shlwapi.dll", "StrCmpW", {abc, abd}).ret == kMinusOne);
        CHECK(invoke(r, "shlwapi.dll", "StrCmpW", {abd, abc}).ret == 1u);
        CHECK(invoke(r, "shlwapi.dll", "StrCmpW", {ab, abc}).ret == kMinusOne);
        CHECK(invoke(r, "shlwapi.dll", "StrCmpW", {abc, ab}).ret == 1u);
        CHECK(invoke(r, "shlwapi.dll", "StrCmpW", {abc, wide(r, "abc")}).ret == 0u);
        Outcome o = invoke(r, "shlwapi.dll", "StrCmpW", {kUnmapped, a});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);

        // the character classes, with Wine's flag values: LFN 1, SHORT 2, WILD 4, SEPARATOR 8
        CHECK(invoke(r, "shlwapi.dll", "PathGetCharTypeW", {'A'}).ret == 3u);
        CHECK(invoke(r, "shlwapi.dll", "PathGetCharTypeW", {' '}).ret == 1u);
        CHECK(invoke(r, "shlwapi.dll", "PathGetCharTypeW", {'\\'}).ret == 8u);
        CHECK(invoke(r, "shlwapi.dll", "PathGetCharTypeW", {':'}).ret == 8u);
        CHECK(invoke(r, "shlwapi.dll", "PathGetCharTypeW", {'*'}).ret == 4u);
        CHECK(invoke(r, "shlwapi.dll", "PathGetCharTypeW", {'?'}).ret == 4u);
        CHECK(invoke(r, "shlwapi.dll", "PathGetCharTypeW", {'/'}).ret == 0u);
        CHECK(invoke(r, "shlwapi.dll", "PathGetCharTypeW", {'<'}).ret == 0u);
        CHECK(invoke(r, "shlwapi.dll", "PathGetCharTypeW", {9u}).ret == 0u);
        CHECK(invoke(r, "shlwapi.dll", "PathGetCharTypeW", {0u}).ret == 0u);
        CHECK(invoke(r, "shlwapi.dll", "PathGetCharTypeW", {'.'}).ret == 3u);
        CHECK(invoke(r, "shlwapi.dll", "PathGetCharTypeW", {';'}).ret == 1u);
        CHECK(invoke(r, "shlwapi.dll", "PathGetCharTypeW", {'0'}).ret == 3u);
        CHECK(invoke(r, "shlwapi.dll", "PathGetCharTypeW", {'+'}).ret == 3u);
        CHECK(invoke(r, "shlwapi.dll", "PathGetCharTypeW", {126u}).ret == 3u);
        CHECK(invoke(r, "shlwapi.dll", "PathGetCharTypeW", {0x80u}).ret == 3u);
        CHECK(invoke(r, "shlwapi.dll", "PathGetCharTypeW", {0x10041u}).ret == 3u);

        // PathRemoveExtensionW cuts the last dot of the leaf, and stops at a separator or a space
        const uint32_t path = wide(r, "C:\\dir.x\\file.txt");
        CHECK(invoke(r, "shlwapi.dll", "PathRemoveExtensionW", {path}).ret == 0u);
        CHECK(get_wide(r, path) == u"C:\\dir.x\\file");
        const char* kept[] = {"file", "dir.x\\name", "a.b c", "a.b/c"};
        for (const char* text : kept) {
            const uint32_t p = wide(r, text);
            CHECK(invoke(r, "shlwapi.dll", "PathRemoveExtensionW", {p}).ret == 0u);
            CHECK(get_wide(r, p) == std::u16string(text, text + std::strlen(text)));
        }
        const uint32_t slash = wide(r, "a/b.c");
        CHECK(invoke(r, "shlwapi.dll", "PathRemoveExtensionW", {slash}).ret == 0u);
        CHECK(get_wide(r, slash) == u"a/b");
        CHECK(invoke(r, "shlwapi.dll", "PathRemoveExtensionW", {0u}).ret == 0u);
        // a dot in a read-only page is not written: ERROR_INVALID_PARAMETER, with the page left alone and no fault
        const uint32_t readonly = 0x50000u;
        r.mem.map(readonly, 0x1000u, PROT_R | PROT_W);
        r.mem.w(readonly, 0x61u, 2u);
        r.mem.w(readonly + 2u, 0x2Eu, 2u);
        r.mem.w(readonly + 4u, 0x62u, 2u);
        r.mem.w(readonly + 6u, 0u, 2u);
        r.mem.protect(readonly, 0x1000u, PROT_R);
        o = invoke(r, "shlwapi.dll", "PathRemoveExtensionW", {readonly});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter && r.mem.r(readonly + 2u, 2u) == 0x2Eu);

        // UrlCreateFromPathA: a drive path becomes file:///, with the slashes flipped and the space and percent escaped
        const uint32_t apath = buf(r, 32), url = buf(r, 64), cch = buf(r, 4);
        put_ansi(r, apath, "C:\\a b\\c");
        r.mem.w32(cch, 64u);
        o = invoke(r, "shlwapi.dll", "UrlCreateFromPathA", {apath, url, cch, 0u});
        CHECK(o.ret == 0u && get_ansi(r, url) == "file:///C:/a%20b/c" && r.mem.r32(cch) == 18u);
        // a length that is too small is E_POINTER with the needed length, the NUL included
        r.mem.w32(cch, 10u);
        CHECK(invoke(r, "shlwapi.dll", "UrlCreateFromPathA", {apath, url, cch, 0u}).ret == kHrPointer && r.mem.r32(cch) == 19u);
        // a reserved value, a NULL output and an unwritable length are E_INVALIDARG; so is a path that is not a drive path
        r.mem.w32(cch, 64u);
        CHECK(invoke(r, "shlwapi.dll", "UrlCreateFromPathA", {apath, url, cch, 1u}).ret == kHrInvalidArg);
        CHECK(invoke(r, "shlwapi.dll", "UrlCreateFromPathA", {apath, 0u, cch, 0u}).ret == kHrInvalidArg);
        CHECK(invoke(r, "shlwapi.dll", "UrlCreateFromPathA", {apath, url, kUnmapped, 0u}).ret == kHrInvalidArg);
        put_ansi(r, apath, "\\\\srv\\x");
        CHECK(invoke(r, "shlwapi.dll", "UrlCreateFromPathA", {apath, url, cch, 0u}).ret == kHrInvalidArg);
        put_ansi(r, apath, "C:\\100%");
        o = invoke(r, "shlwapi.dll", "UrlCreateFromPathA", {apath, url, cch, 0u});
        CHECK(o.ret == 0u && get_ansi(r, url) == "file:///C:/100%25");

        // UrlCreateFromPathW: the same rules on UTF-16 units
        const uint32_t wpath = wide(r, "D:\\x y"), wurl = buf(r, 2u * 64u);
        r.mem.w32(cch, 64u);
        o = invoke(r, "shlwapi.dll", "UrlCreateFromPathW", {wpath, wurl, cch, 0u});
        CHECK(o.ret == 0u && get_wide(r, wurl) == u"file:///D:/x%20y" && r.mem.r32(cch) == 16u);
    }

    // ---- user32, userenv and ws2_32: the forwards, and the fixed results ----
    {
        Rig r;
        register_wave14_routes(r.guest);
        add_stub(r, "user32.dll", "MessageBoxW", 4u, [](Cpu&) -> uint32_t { return 0x55u; });
        Outcome o = invoke(r, "user32.dll", "MessageBoxExW", {1u, 2u, 3u, 4u, 5u});
        CHECK(o.ret == 0x55u && call_count("user32.dll", "MessageBoxW") == 1u);
        CHECK(call_args("user32.dll", "MessageBoxW") == (std::vector<uint32_t>{1u, 2u, 3u, 4u}));
        o = invoke(r, "user32.dll", "SetMenuInfo", {0u, 0u});
        CHECK(o.ret == 0u && o.err == kErrInvalidMenu);
        const uint32_t menu = buf(r, 8);
        r.mem.w(menu, 0xAAAAu, 2u);
        o = invoke(r, "user32.dll", "GetMenuStringW", {0u, 0u, menu, 4u, 0u});
        CHECK(o.ret == 0u && o.err == kErrInvalidMenu && r.mem.r(menu, 2u) == 0xAAAAu);
        r.mem.w(menu, 0xAAAAu, 2u);
        CHECK(invoke(r, "user32.dll", "GetMenuStringW", {0u, 0u, menu, 0u, 0u}).err == kErrInvalidMenu);
        CHECK(r.mem.r(menu, 2u) == 0xAAAAu);
        CHECK(invoke(r, "user32.dll", "GetMenuStringW", {0u, 0u, kUnmapped, 4u, 0u}).err == kErrInvalidMenu);
        o = invoke(r, "user32.dll", "GetMenuDefaultItem", zeros(3));
        CHECK(o.ret == kMinusOne && o.err == kErrInvalidMenu);
        o = invoke(r, "user32.dll", "LoadCursorFromFileA", {0u});
        CHECK(o.ret == 0u && o.err == kErrFileNotFound);

        const uint32_t env = buf(r, 4);
        r.mem.w32(env, 0xAAAAAAAAu);
        o = invoke(r, "userenv.dll", "CreateEnvironmentBlock", {env, 0u, 0u});
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented && r.mem.r32(env) == 0u);
        CHECK(invoke(r, "userenv.dll", "DestroyEnvironmentBlock", {0u}).err == kErrInvalidParameter);
        const uint32_t profile = buf(r, 4);
        r.mem.w32(profile, 0xAAAAAAAAu);
        CHECK(invoke(r, "userenv.dll", "GetProfileType", {profile}).ret == 1u && r.mem.r32(profile) == 0u);
        o = invoke(r, "userenv.dll", "GetProfileType", {kUnmapped});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);

        add_stub(r, "ws2_32.dll", "socket", 3u, [](Cpu&) -> uint32_t { return 0x77u; });
        CHECK(invoke(r, "ws2_32.dll", "WSASocketW", {2u, 1u, 6u, 0u, 0u, 0u}).ret == 0x77u);
        CHECK(call_args("ws2_32.dll", "socket") == (std::vector<uint32_t>{2u, 1u, 6u}));
        const uint32_t info = buf(r, 4);
        r.mem.w32(info, 0xAAAAAAAAu);
        o = invoke(r, "ws2_32.dll", "GetAddrInfoW", {0u, 0u, 0u, info});
        CHECK(o.ret == kWsaHostNotFound && o.err == kWsaHostNotFound && r.mem.r32(info) == 0u);
        CHECK(invoke(r, "ws2_32.dll", "FreeAddrInfoW", {0u}).ret == 0u);
    }

    // ---- without the forward targets, the forwards report ERROR_CALL_NOT_IMPLEMENTED, and SHGetValueA leaves the registry alone ----
    {
        Rig r;
        register_wave14_routes(r.guest);
        Outcome o = invoke(r, "user32.dll", "MessageBoxExW", {1u, 2u, 3u, 4u, 5u});
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented);
        o = invoke(r, "ws2_32.dll", "WSASocketW", {2u, 1u, 6u, 0u, 0u, 0u});
        CHECK(o.ret == kMinusOne && o.err == kErrCallNotImplemented);
        const uint32_t sub8 = buf(r, 16);
        put_ansi(r, sub8, "Software");
        CHECK(invoke(r, "shlwapi.dll", "SHGetValueA", {0x80000001u, sub8, 0u, 0u, 0u, 0u}).ret == kErrCallNotImplemented);
        CHECK(invoke(r, "shlwapi.dll", "SHGetValueA", {0x80000001u, 0u, 0u, 0u, 0u, 0u}).ret == kErrCallNotImplemented);
        CHECK(invoke(r, "shlwapi.dll", "SHGetValueA", {0x80000001u, kUnmapped, 0u, 0u, 0u, 0u}).ret == kErrInvalidParameter);
    }

    // ---- shlwapi SHGetValueA: the subkey is opened, the value read, and the key closed, each through the registry routes ----
    {
        Rig r;
        register_wave14_routes(r.guest);
        uint32_t open_status = 0u, query_status = 0u;
        add_stub(r, "advapi32.dll", "RegOpenKeyExA", 5u, [&r, &open_status](Cpu& c) -> uint32_t {
            if (open_status == 0u) r.mem.w32(c.arg(4u), 0x4444u);
            return open_status;
        });
        add_stub(r, "advapi32.dll", "RegQueryValueExA", 6u, [&query_status](Cpu&) -> uint32_t { return query_status; });
        add_stub(r, "advapi32.dll", "RegCloseKey", 1u, [](Cpu&) -> uint32_t { return 0u; });
        const uint32_t sub = buf(r, 16), value = buf(r, 16), type = buf(r, 4), data = buf(r, 16), cb = buf(r, 4);
        put_ansi(r, sub, "Software\\X");
        put_ansi(r, value, "V");
        // a subkey opens the key, the value is read from the opened key, and the key is closed
        Outcome o = invoke(r, "shlwapi.dll", "SHGetValueA", {0x80000001u, sub, value, type, data, cb});
        CHECK(o.ret == 0u);
        CHECK(call_count("advapi32.dll", "RegOpenKeyExA") == 1u);
        CHECK(call_args("advapi32.dll", "RegOpenKeyExA").size() == 5u);
        CHECK(call_args("advapi32.dll", "RegOpenKeyExA")[0] == 0x80000001u && call_args("advapi32.dll", "RegOpenKeyExA")[1] == sub);
        CHECK(call_args("advapi32.dll", "RegOpenKeyExA")[3] == 1u);
        CHECK(call_count("advapi32.dll", "RegQueryValueExA") == 1u);
        CHECK(call_args("advapi32.dll", "RegQueryValueExA") == (std::vector<uint32_t>{0x4444u, value, 0u, type, data, cb}));
        CHECK(call_count("advapi32.dll", "RegCloseKey") == 1u && call_args("advapi32.dll", "RegCloseKey") == std::vector<uint32_t>{0x4444u});

        // a NULL or empty subkey reads the value from hkey itself, and opens nothing
        const auto reset = [&]() {
            calls_by_name.clear();
            add_stub(r, "advapi32.dll", "RegOpenKeyExA", 5u, [&r, &open_status](Cpu& c) -> uint32_t {
                if (open_status == 0u) r.mem.w32(c.arg(4u), 0x4444u);
                return open_status;
            });
            add_stub(r, "advapi32.dll", "RegQueryValueExA", 6u, [&query_status](Cpu&) -> uint32_t { return query_status; });
            add_stub(r, "advapi32.dll", "RegCloseKey", 1u, [](Cpu&) -> uint32_t { return 0u; });
        };
        reset();
        o = invoke(r, "shlwapi.dll", "SHGetValueA", {0x80000001u, 0u, value, type, data, cb});
        CHECK(o.ret == 0u && call_count("advapi32.dll", "RegOpenKeyExA") == 0u && call_count("advapi32.dll", "RegCloseKey") == 0u);
        CHECK(call_args("advapi32.dll", "RegQueryValueExA")[0] == 0x80000001u);
        reset();
        put_ansi(r, sub, "");
        o = invoke(r, "shlwapi.dll", "SHGetValueA", {0x80000001u, sub, value, type, data, cb});
        CHECK(o.ret == 0u && call_count("advapi32.dll", "RegOpenKeyExA") == 0u);
        CHECK(call_args("advapi32.dll", "RegQueryValueExA")[0] == 0x80000001u);

        // a failed open is returned as it is, and nothing is read or closed
        reset();
        put_ansi(r, sub, "Software\\X");
        open_status = 2u;
        o = invoke(r, "shlwapi.dll", "SHGetValueA", {0x80000001u, sub, value, type, data, cb});
        CHECK(o.ret == 2u && call_count("advapi32.dll", "RegQueryValueExA") == 0u && call_count("advapi32.dll", "RegCloseKey") == 0u);
        open_status = 0u;

        // the query's status is returned: 234 is ERROR_MORE_DATA
        reset();
        query_status = 234u;
        CHECK(invoke(r, "shlwapi.dll", "SHGetValueA", {0x80000001u, sub, value, type, data, cb}).ret == 234u);
        query_status = 0u;

        // an unreadable subkey is ERROR_INVALID_PARAMETER and nothing is opened
        reset();
        CHECK(invoke(r, "shlwapi.dll", "SHGetValueA", {0x80000001u, kUnmapped, value, type, data, cb}).ret == kErrInvalidParameter);
        CHECK(call_count("advapi32.dll", "RegOpenKeyExA") == 0u);
    }

    // ---- rpcrt4: at most 4096 UUID strings are live, and a freed string frees its slot ----
    {
        Rig r;
        register_wave14_routes(r.guest);
        const uint32_t out = buf(r, 4);
        std::vector<uint32_t> strings;
        for (uint32_t i = 0; i < 4096u; ++i) {
            CHECK(invoke(r, "rpcrt4.dll", "UuidToStringW", {0u, out}).ret == 0u);
            strings.push_back(r.mem.r32(out));
        }
        Outcome o = invoke(r, "rpcrt4.dll", "UuidToStringW", {0u, out});
        CHECK(o.ret == 14u && r.mem.r32(out) == 0u);
        // freeing a live string releases it and reclaims its slot
        r.mem.w32(out, strings[0]);
        CHECK(invoke(r, "rpcrt4.dll", "RpcStringFreeW", {out}).ret == 0u && r.mem.r32(out) == 0u);
        // freeing it again releases nothing, because it is no longer live, and the pointer is still cleared
        r.mem.w32(out, strings[0]);
        CHECK(invoke(r, "rpcrt4.dll", "RpcStringFreeW", {out}).ret == 0u && r.mem.r32(out) == 0u);
        CHECK(r.guest.heap.size_of(strings[0]) == 0u);
        CHECK(invoke(r, "rpcrt4.dll", "UuidToStringW", {0u, out}).ret == 0u);
    }

    std::printf("x86-wave14-routes: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
