// SPDX-License-Identifier: GPL-3.0-or-later
// Offline contract test for the Sweep #10 routes (x86_wave10_routes.h). The 45 names must be bound by register_wave10_routes() with
// their slot counts and calling conventions, and a name bound earlier is kept. A second call changes nothing. Guest::register_all()
// binds all 45 under these DLL names. Each route runs with a sentinel just past its arguments and is checked against its
// result, its last error, the output it writes or the bound route it forwards to. Forward targets are recording stubs, so no window,
// registry, icon or file is touched.
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <map>
#include <string>
#include <vector>
#include "../host/x86/x86_wave10_routes.h"
using namespace x86;

static int checks, failures;
#define CHECK(value) do { ++checks; if (!(value)) { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #value); } } while (0)

struct Expected { const char* dll; const char* name; unsigned argc; Conv conv; };
// Independent copy of the export names, slot counts and conventions, from the Wine specs (advapi32, comctl32, dbghelp, gdi32,
// glu32, imagehlp, imm32, ole32, rasapi32, user32, wininet and x3daudio1_3) and the Wine headers under include/ and wine/windows.
static const Expected expected[] = {
    {"advapi32.dll", "GetNamedSecurityInfoA", 8, Conv::Stdcall}, {"advapi32.dll", "LookupAccountSidA", 7, Conv::Stdcall},
    {"advapi32.dll", "RegConnectRegistryA", 3, Conv::Stdcall},
    {"comctl32.dll", "ImageList_Draw", 6, Conv::Stdcall}, {"comctl32.dll", "ImageList_GetImageInfo", 3, Conv::Stdcall},
    {"dbghelp.dll", "SymGetOptions", 0, Conv::Stdcall},
    {"gdi32.dll", "AddFontMemResourceEx", 4, Conv::Stdcall}, {"gdi32.dll", "Arc", 9, Conv::Stdcall},
    {"gdi32.dll", "CreatePolygonRgn", 3, Conv::Stdcall}, {"gdi32.dll", "EnumFontFamiliesA", 4, Conv::Stdcall},
    {"gdi32.dll", "EqualRgn", 2, Conv::Stdcall}, {"gdi32.dll", "GetCharABCWidthsW", 4, Conv::Stdcall},
    {"gdi32.dll", "Pie", 9, Conv::Stdcall}, {"gdi32.dll", "PolyPolygon", 4, Conv::Stdcall},
    {"gdi32.dll", "Polyline", 3, Conv::Stdcall}, {"gdi32.dll", "RectInRegion", 2, Conv::Stdcall},
    {"gdi32.dll", "RemoveFontMemResourceEx", 1, Conv::Stdcall}, {"gdi32.dll", "UpdateColors", 1, Conv::Stdcall},
    {"glu32.dll", "gluBuild1DMipmaps", 6, Conv::Stdcall}, {"glu32.dll", "gluBuild2DMipmaps", 7, Conv::Stdcall},
    {"glu32.dll", "gluScaleImage", 9, Conv::Stdcall},
    {"imagehlp.dll", "ImageLoad", 2, Conv::Stdcall}, {"imagehlp.dll", "ImageUnload", 1, Conv::Stdcall},
    {"imm32.dll", "ImmGetCandidateListA", 4, Conv::Stdcall}, {"imm32.dll", "ImmGetCandidateListW", 4, Conv::Stdcall},
    {"imm32.dll", "ImmGetCompositionStringA", 4, Conv::Stdcall}, {"imm32.dll", "ImmGetCompositionStringW", 4, Conv::Stdcall},
    {"imm32.dll", "ImmGetIMEFileNameA", 3, Conv::Stdcall}, {"imm32.dll", "ImmGetVirtualKey", 1, Conv::Stdcall},
    {"imm32.dll", "ImmNotifyIME", 4, Conv::Stdcall}, {"imm32.dll", "ImmSimulateHotKey", 2, Conv::Stdcall},
    {"ole32.dll", "RegisterDragDrop", 2, Conv::Stdcall}, {"ole32.dll", "ReleaseStgMedium", 1, Conv::Stdcall},
    {"rasapi32.dll", "RasEnumConnectionsA", 3, Conv::Stdcall}, {"rasapi32.dll", "RasGetConnectStatusA", 2, Conv::Stdcall},
    {"rasapi32.dll", "RasGetProjectionInfoA", 4, Conv::Stdcall},
    {"user32.dll", "CharUpperA", 1, Conv::Stdcall}, {"user32.dll", "CopyIcon", 1, Conv::Stdcall},
    {"user32.dll", "DrawIcon", 4, Conv::Stdcall}, {"user32.dll", "GetClipboardOwner", 0, Conv::Stdcall},
    {"user32.dll", "GetGuiResources", 2, Conv::Stdcall}, {"user32.dll", "GetUpdateRgn", 3, Conv::Stdcall},
    {"user32.dll", "ValidateRgn", 2, Conv::Stdcall},
    {"wininet.dll", "InternetOpenUrlA", 6, Conv::Stdcall},
    {"x3daudio1_3.dll", "X3DAudioInitialize", 3, Conv::Cdecl},
};
static_assert(sizeof expected / sizeof expected[0] == 45, "45 route names: the Sweep #10 export set");

// Guest addresses. The stack sits at kStack. 0x1000 to 0x31000 is mapped read, write and execute. kRwOnly is writable but not
// executable, and kUnmapped is not mapped at all.
constexpr uint32_t kStack = 0x2f000;
constexpr uint32_t kSentinel = 0xdeadbeefu;
constexpr uint32_t kUnmapped = 0x40000000u, kRwOnly = 0x50000u;
constexpr uint32_t kHdcKnown = 0x1234u, kHdcMissing = 0x9999u, kRegion = 0x4242u, kWindow = 0x5100u;
constexpr uint32_t kErrInvalidHandle = 6u, kErrInvalidParameter = 87u, kErrNoAccess = 998u, kErrInvalidWindow = 1400u;
constexpr uint32_t kErrCallNotImplemented = 120u, kErrCannotConnect = 12029u;
constexpr uint32_t kHrInvalidArg = 0x80070057u, kHrNotImplemented = 0x80004001u, kHrInvalidHwnd = 0x80040102u;
constexpr uint32_t kGluInvalidValue = 100901u, kGluInvalidOperation = 100904u;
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
        mem.map(kRwOnly, 0x1000, PROT_R | PROT_W);
        guest.cur_teb = 0x1000;
        cpu.reg[ESP] = kStack;
        cpu.fs_base = 0x1000;
    }
};

struct Outcome { uint32_t ret; uint32_t err; };

// Calls dll!name with the dwords `args`. The dword just past the arguments must survive the call.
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

static std::string get_ansi(Rig& r, uint32_t addr) {
    std::string s;
    for (uint32_t i = 0; i < 256u; ++i) {
        const uint8_t b = r.mem.r8(addr + i);
        if (b == 0u) break;
        s.push_back(static_cast<char>(b));
    }
    return s;
}

// Recording stubs for the forward targets. Each keeps the dwords of its last call and how many calls were made.
struct Stub { unsigned calls = 0; std::vector<uint32_t> args; uint32_t ret = 0u; };
static std::map<std::string, Stub> stubs;

static void stub(Rig& r, const char* dll, const char* name, unsigned argc, uint32_t ret, Conv conv = Conv::Stdcall) {
    const std::string key = std::string(dll) + "!" + name;
    stubs[key].ret = ret;
    r.reg.add(dll, name, conv, argc, [key, argc](Cpu& c) -> uint32_t {
        Stub& s = stubs[key];
        ++s.calls;
        s.args.clear();
        for (unsigned i = 0; i < argc; ++i) s.args.push_back(c.arg(i));
        return s.ret;
    });
}

int main() {
    // ---- against Guest::register_all(): all 45 names are already wired, and a second wave10 call adds nothing ----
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
        for (const Expected& e : expected) {
            auto it = reg.map.find({std::string(e.dll), Registry::key_sym(e.name)});
            CHECK(it != reg.map.end());
            if (it != reg.map.end()) CHECK(it->second.argc == e.argc && it->second.conv == e.conv);
        }
        register_wave10_routes(guest);
        CHECK(reg.map.size() == before);
    }

    // ---- registration: a blank registry gets all 45 names with their argc and conventions, and a second call adds nothing ----
    {
        Rig r;
        register_wave10_routes(r.guest);
        CHECK(r.reg.map.size() == 45u);
        for (const Expected& e : expected) {
            auto it = r.reg.map.find({std::string(e.dll), Registry::key_sym(e.name)});
            CHECK(it != r.reg.map.end());
            if (it == r.reg.map.end()) continue;
            CHECK(it->second.argc == e.argc);
            CHECK(it->second.conv == e.conv);
        }
        register_wave10_routes(r.guest);
        CHECK(r.reg.map.size() == 45u);
    }

    // ---- a name bound earlier is kept as it is ----
    {
        Rig r;
        stub(r, "user32.dll", "CopyIcon", 7, 0x55u);
        register_wave10_routes(r.guest);
        auto kept = r.reg.map.find({std::string("user32.dll"), Registry::key_sym("CopyIcon")});
        CHECK(kept != r.reg.map.end() && kept->second.argc == 7u);
        CHECK(r.reg.map.size() == 45u);
    }

    // ---- fail-closed routes and the answers of this host ----
    {
        Rig r;
        register_wave10_routes(r.guest);
        r.guest.gdi_dcs[kHdcKnown];
        r.guest.gdi_objects[kRegion];
        r.guest.host.window_handles[kWindow] = 1u;
        const uint32_t out5[5] = {buf(r, 4), buf(r, 4), buf(r, 4), buf(r, 4), buf(r, 4)};
        const uint32_t name = buf(r, 16), sid = buf(r, 8), pts = buf(r, 24), rect = buf(r, 16);
        put_ansi(r, name, "Obj");

        // advapi32: the name must be readable. A valid call clears the five output pointers and is not implemented.
        Outcome o = invoke(r, "advapi32.dll", "GetNamedSecurityInfoA", {0u, 1u, 4u, out5[0], out5[1], out5[2], out5[3], out5[4]});
        CHECK(o.ret == kErrInvalidParameter);
        fill(r, out5[0], 4u, 0xAAu);
        fill(r, out5[4], 4u, 0xAAu);
        o = invoke(r, "advapi32.dll", "GetNamedSecurityInfoA", {name, 1u, 4u, out5[0], out5[1], out5[2], out5[3], out5[4]});
        CHECK(o.ret == kErrCallNotImplemented);
        CHECK(all_bytes(r, out5[0], 4u, 0u) && all_bytes(r, out5[4], 4u, 0u));
        o = invoke(r, "advapi32.dll", "LookupAccountSidA", {0u, kUnmapped, 0u, 0u, 0u, 0u, 0u});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);
        o = invoke(r, "advapi32.dll", "LookupAccountSidA", {0u, sid, 0u, 0u, 0u, 0u, 0u});
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented);

        // comctl32: no image list can exist, so every list handle is invalid. GetImageInfo clears the 32-byte IMAGEINFO.
        o = invoke(r, "comctl32.dll", "ImageList_Draw", {0u, 0u, 0u, 0u, 0u, 0u});
        CHECK(o.ret == 0u && o.err == kErrInvalidHandle);
        fill(r, out5[0], 32u, 0xAAu);
        o = invoke(r, "comctl32.dll", "ImageList_GetImageInfo", {0x10u, 0u, out5[0]});
        CHECK(o.ret == 0u && o.err == kErrInvalidHandle && all_bytes(r, out5[0], 32u, 0u));

        // dbghelp: the initial default, SYMOPT_UNDNAME, as Wine's dbghelp.c starts with.
        CHECK(invoke(r, "dbghelp.dll", "SymGetOptions", {}).ret == 0x2u);

        // gdi32: font resources and regions are not modeled. DC routes split on whether the DC is known.
        const uint32_t count = buf(r, 4);
        fill(r, count, 4u, 0xAAu);
        o = invoke(r, "gdi32.dll", "AddFontMemResourceEx", {kUnmapped, 16u, 0u, count});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);
        o = invoke(r, "gdi32.dll", "AddFontMemResourceEx", {name, 16u, 0u, count});
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented && r.mem.r32(count) == 0u);
        o = invoke(r, "gdi32.dll", "CreatePolygonRgn", {pts, 0u, 1u});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);
        o = invoke(r, "gdi32.dll", "CreatePolygonRgn", {kUnmapped, 3u, 1u});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);
        o = invoke(r, "gdi32.dll", "CreatePolygonRgn", {pts, 3u, 1u});
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented);
        o = invoke(r, "gdi32.dll", "EqualRgn", {kHdcMissing, kHdcMissing});
        CHECK(o.ret == 0u && o.err == kErrInvalidHandle);
        o = invoke(r, "gdi32.dll", "EqualRgn", {kRegion, kHdcMissing});
        CHECK(o.ret == 0u && o.err == kErrInvalidHandle);
        o = invoke(r, "gdi32.dll", "EqualRgn", {kRegion, kRegion});
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented);
        o = invoke(r, "gdi32.dll", "RectInRegion", {kHdcMissing, rect});
        CHECK(o.ret == 0u && o.err == kErrInvalidHandle);
        o = invoke(r, "gdi32.dll", "RectInRegion", {kRegion, kUnmapped});
        CHECK(o.ret == 0u && o.err == kErrNoAccess);
        o = invoke(r, "gdi32.dll", "RectInRegion", {kRegion, rect});
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented);
        o = invoke(r, "gdi32.dll", "RemoveFontMemResourceEx", {0x77u});
        CHECK(o.ret == 0u && o.err == kErrInvalidHandle);
        o = invoke(r, "gdi32.dll", "Arc", {kHdcMissing, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u});
        CHECK(o.ret == 0u && o.err == kErrInvalidHandle);
        o = invoke(r, "gdi32.dll", "Pie", {kHdcKnown, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u});
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented);
        o = invoke(r, "gdi32.dll", "EnumFontFamiliesA", {kHdcKnown, 0u, 0u, 0u});
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented);
        o = invoke(r, "gdi32.dll", "GetCharABCWidthsW", {kHdcMissing, 0u, 0u, 0u});
        CHECK(o.ret == 0u && o.err == kErrInvalidHandle);
        o = invoke(r, "gdi32.dll", "PolyPolygon", {kHdcMissing, 0u, 0u, 0u});
        CHECK(o.ret == 0u && o.err == kErrInvalidHandle);
        o = invoke(r, "gdi32.dll", "Polyline", {kHdcKnown, 0u, 0u});
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented);
        o = invoke(r, "gdi32.dll", "UpdateColors", {kHdcKnown});
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented);

        // glu32: GLU codes for the argument checks. A valid request is refused as an invalid operation, with nothing written.
        const uint32_t data = buf(r, 16), dataOut = buf(r, 16);
        o = invoke(r, "glu32.dll", "gluBuild1DMipmaps", {0x0DE1u, 4u, 0u, 0x1908u, 0x1401u, data});
        CHECK(o.ret == kGluInvalidValue);
        o = invoke(r, "glu32.dll", "gluBuild1DMipmaps", {0x0DE1u, 4u, 4u, 0x1908u, 0x1401u, 0u});
        CHECK(o.ret == kGluInvalidValue);
        o = invoke(r, "glu32.dll", "gluBuild1DMipmaps", {0x0DE1u, 4u, 4u, 0x1908u, 0x1401u, data});
        CHECK(o.ret == kGluInvalidOperation);
        o = invoke(r, "glu32.dll", "gluBuild2DMipmaps", {0x0DE1u, 4u, 4u, 0u, 0x1908u, 0x1401u, data});
        CHECK(o.ret == kGluInvalidValue);
        o = invoke(r, "glu32.dll", "gluBuild2DMipmaps", {0x0DE1u, 4u, 4u, 4u, 0x1908u, 0x1401u, data});
        CHECK(o.ret == kGluInvalidOperation);
        o = invoke(r, "glu32.dll", "gluScaleImage", {0x1908u, 4u, 4u, 0x1401u, data, 2u, 0u, 0x1401u, dataOut});
        CHECK(o.ret == kGluInvalidValue);
        o = invoke(r, "glu32.dll", "gluScaleImage", {0x1908u, 4u, 4u, 0x1401u, data, 2u, 2u, 0x1401u, kUnmapped});
        CHECK(o.ret == kGluInvalidValue);
        o = invoke(r, "glu32.dll", "gluScaleImage", {0x1908u, 4u, 4u, 0x1401u, data, 2u, 2u, 0x1401u, dataOut});
        CHECK(o.ret == kGluInvalidOperation);

        // imagehlp: images are not loaded. ImageLoad fails on an unreadable name, and ImageUnload never has an image to free.
        o = invoke(r, "imagehlp.dll", "ImageLoad", {kUnmapped, 0u});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);
        o = invoke(r, "imagehlp.dll", "ImageLoad", {name, 0u});
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented);
        o = invoke(r, "imagehlp.dll", "ImageUnload", {0x1234u});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);

        // imm32: no IME context exists, so every context is invalid. VK_PROCESSKEY is the answer with no context.
        o = invoke(r, "imm32.dll", "ImmGetCandidateListA", {0x1234u, 0u, 0u, 0u});
        CHECK(o.ret == 0u && o.err == kErrInvalidHandle);
        o = invoke(r, "imm32.dll", "ImmGetCandidateListW", {0x1234u, 0u, 0u, 0u});
        CHECK(o.ret == 0u && o.err == kErrInvalidHandle);
        o = invoke(r, "imm32.dll", "ImmGetCompositionStringA", {0x1234u, 0u, 0u, 0u});
        CHECK(o.ret == 0u && o.err == kErrInvalidHandle);
        o = invoke(r, "imm32.dll", "ImmGetCompositionStringW", {0x1234u, 0u, 0u, 0u});
        CHECK(o.ret == 0u && o.err == kErrInvalidHandle);
        fill(r, name, 16u, 'x');
        o = invoke(r, "imm32.dll", "ImmGetIMEFileNameA", {0x04090409u, name, 16u});
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented && r.mem.r8(name) == 0u);
        CHECK(invoke(r, "imm32.dll", "ImmGetVirtualKey", {0x1234u}).ret == 0xE5u);
        o = invoke(r, "imm32.dll", "ImmNotifyIME", {0u, 0u, 0u, 0u});
        CHECK(o.ret == 0u && o.err == 0u);
        o = invoke(r, "imm32.dll", "ImmNotifyIME", {0x1234u, 0u, 0u, 0u});
        CHECK(o.ret == 0u && o.err == kErrInvalidHandle);
        o = invoke(r, "imm32.dll", "ImmSimulateHotKey", {0x1234u, 1u});
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented);

        // ole32: a drop target is required, and an unknown window is DRAGDROP_E_INVALIDHWND.
        CHECK(invoke(r, "ole32.dll", "RegisterDragDrop", {kWindow, 0u}).ret == kHrInvalidArg);
        CHECK(invoke(r, "ole32.dll", "RegisterDragDrop", {0x5200u, 1u}).ret == kHrInvalidHwnd);
        CHECK(invoke(r, "ole32.dll", "RegisterDragDrop", {kWindow, 1u}).ret == kHrNotImplemented);

        // rasapi32: no connections. Enumeration reports 0 and 0, and a handle is invalid.
        const uint32_t cb = buf(r, 4), conns = buf(r, 4);
        fill(r, cb, 4u, 0xAAu);
        fill(r, conns, 4u, 0xAAu);
        CHECK(invoke(r, "rasapi32.dll", "RasEnumConnectionsA", {0u, cb, conns}).ret == 0u);
        CHECK(r.mem.r32(cb) == 0u && r.mem.r32(conns) == 0u);
        CHECK(invoke(r, "rasapi32.dll", "RasEnumConnectionsA", {0u, kUnmapped, conns}).ret == kErrInvalidParameter);
        CHECK(invoke(r, "rasapi32.dll", "RasGetConnectStatusA", {0x1234u, 0u}).ret == kErrInvalidHandle);
        CHECK(invoke(r, "rasapi32.dll", "RasGetProjectionInfoA", {0x1234u, 0u, 0u, 0u}).ret == kErrInvalidHandle);

        // user32: CharUpperA uppercases a character value or an ASCII string in place. Unreadable strings are ERROR_NOACCESS.
        CHECK(invoke(r, "user32.dll", "CharUpperA", {0x61u}).ret == 0x41u);
        CHECK(invoke(r, "user32.dll", "CharUpperA", {0x31u}).ret == 0x31u);
        CHECK(invoke(r, "user32.dll", "CharUpperA", {0u}).ret == 0u);
        const uint32_t text = buf(r, 8);
        put_ansi(r, text, "abC1");
        o = invoke(r, "user32.dll", "CharUpperA", {text});
        CHECK(o.ret == text && get_ansi(r, text) == "ABC1");
        o = invoke(r, "user32.dll", "CharUpperA", {kUnmapped});
        CHECK(o.ret == 0u && o.err == kErrNoAccess);
        o = invoke(r, "user32.dll", "CopyIcon", {0x1234u});
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented);
        o = invoke(r, "user32.dll", "DrawIcon", {kHdcMissing, 0u, 0u, 0u});
        CHECK(o.ret == 0u && o.err == kErrInvalidHandle);
        CHECK(invoke(r, "user32.dll", "GetClipboardOwner", {}).ret == 0u);

        // GetGuiResources: the current process only. GR_GDIOBJECTS counts the guest GDI tables, and user objects are not modeled.
        o = invoke(r, "user32.dll", "GetGuiResources", {0x1234u, 0u});
        CHECK(o.ret == 0u && o.err == kErrInvalidHandle);
        o = invoke(r, "user32.dll", "GetGuiResources", {kMinusOne, 1u});
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented);
        o = invoke(r, "user32.dll", "GetGuiResources", {kMinusOne, 7u});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);
        const uint32_t gdi = static_cast<uint32_t>(r.guest.gdi_objects.size() + r.guest.gdi_dcs.size());
        CHECK(invoke(r, "user32.dll", "GetGuiResources", {kMinusOne, 0u}).ret == gdi);

        // GetUpdateRgn and ValidateRgn: the window must exist. No update region is tracked.
        o = invoke(r, "user32.dll", "GetUpdateRgn", {0x1234u, 0u, 0u});
        CHECK(o.ret == 0u && o.err == kErrInvalidWindow);
        o = invoke(r, "user32.dll", "GetUpdateRgn", {kWindow, 0u, 0u});
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented);
        o = invoke(r, "user32.dll", "ValidateRgn", {0u, 0u});
        CHECK(o.ret == 0u && o.err == kErrInvalidWindow);
        o = invoke(r, "user32.dll", "ValidateRgn", {kWindow, 0u});
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented);

        // wininet: a zero handle is invalid. A handle that exists is reported as unable to connect, as InternetConnectA does.
        o = invoke(r, "wininet.dll", "InternetOpenUrlA", {0u, 0u, 0u, 0u, 0u, 0u});
        CHECK(o.ret == 0u && o.err == kErrInvalidHandle);
        o = invoke(r, "wininet.dll", "InternetOpenUrlA", {0x1234u, 0u, 0u, 0u, 0u, 0u});
        CHECK(o.ret == 0u && o.err == kErrCannotConnect);

        // x3daudio1_3: the instance block is 20 bytes and must be writable. Without the 1_7 route, the call is E_NOTIMPL.
        const uint32_t instance = buf(r, 20);
        CHECK(invoke(r, "x3daudio1_3.dll", "X3DAudioInitialize", {0x1u, 0x3F800000u, kUnmapped}).ret == kHrInvalidArg);
        CHECK(invoke(r, "x3daudio1_3.dll", "X3DAudioInitialize", {0x1u, 0x3F800000u, instance}).ret == kHrNotImplemented);
    }

    // ---- forwarding: the bound targets receive the arguments, and their results are the route's results ----
    {
        Rig r;
        register_wave10_routes(r.guest);
        stubs.clear();
        stub(r, "user32.dll", "CopyImage", 5, 0x99u);
        Outcome o = invoke(r, "user32.dll", "CopyIcon", {0x1234u});
        CHECK(o.ret == 0x99u && stubs["user32.dll!CopyImage"].args == (std::vector<uint32_t>{0x1234u, 1u, 0u, 0u, 0u}));

        // RegConnectRegistryA with no machine name opens the root key again through RegOpenKeyExA with KEY_ALL_ACCESS.
        stub(r, "advapi32.dll", "RegOpenKeyExA", 5, 0u);
        const uint32_t result = buf(r, 4), empty = buf(r, 4);
        put_ansi(r, empty, "");
        o = invoke(r, "advapi32.dll", "RegConnectRegistryA", {0u, 0x80000002u, result});
        CHECK(o.ret == 0u && stubs["advapi32.dll!RegOpenKeyExA"].args ==
              (std::vector<uint32_t>{0x80000002u, 0u, 0u, 0xF003Fu, result}));
        o = invoke(r, "advapi32.dll", "RegConnectRegistryA", {empty, 0x80000002u, result});
        CHECK(o.ret == 0u && stubs["advapi32.dll!RegOpenKeyExA"].calls == 2u);
        const uint32_t remote = buf(r, 16);
        put_ansi(r, remote, "\\\\HOST");
        o = invoke(r, "advapi32.dll", "RegConnectRegistryA", {remote, 0x80000002u, result});
        CHECK(o.ret == kErrCallNotImplemented && stubs["advapi32.dll!RegOpenKeyExA"].calls == 2u);
        CHECK(invoke(r, "advapi32.dll", "RegConnectRegistryA", {0u, 0x80000002u, kUnmapped}).ret == kErrInvalidParameter);

        // ReleaseStgMedium frees a live HGLOBAL medium with no pUnkForRelease through GlobalFree, and leaves other media alone.
        stub(r, "kernel32.dll", "GlobalFree", 1, 0u);
        const uint32_t block = r.guest.heap.alloc(32u), medium = buf(r, 12);
        r.mem.w32(medium, 1u);
        r.mem.w32(medium + 4u, block);
        r.mem.w32(medium + 8u, 0u);
        CHECK(invoke(r, "ole32.dll", "ReleaseStgMedium", {medium}).ret == 0u);
        CHECK(stubs["kernel32.dll!GlobalFree"].calls == 1u && stubs["kernel32.dll!GlobalFree"].args == (std::vector<uint32_t>{block}));
        CHECK(r.mem.r32(medium) == 0u);
        // The same medium released again is TYMED_NULL now, so GlobalFree is not called a second time.
        CHECK(invoke(r, "ole32.dll", "ReleaseStgMedium", {medium}).ret == 0u && stubs["kernel32.dll!GlobalFree"].calls == 1u);
        r.mem.w32(medium, 1u);
        r.mem.w32(medium + 8u, 0x1234u);
        CHECK(invoke(r, "ole32.dll", "ReleaseStgMedium", {medium}).ret == 0u && stubs["kernel32.dll!GlobalFree"].calls == 1u);
        r.mem.w32(medium, 0u);
        CHECK(invoke(r, "ole32.dll", "ReleaseStgMedium", {medium}).ret == 0u && stubs["kernel32.dll!GlobalFree"].calls == 1u);
        r.mem.w32(medium, 1u);
        r.mem.w32(medium + 8u, 0u);
        r.mem.w32(medium + 4u, 0x12340u);
        CHECK(invoke(r, "ole32.dll", "ReleaseStgMedium", {medium}).ret == 0u && stubs["kernel32.dll!GlobalFree"].calls == 1u);
        CHECK(invoke(r, "ole32.dll", "ReleaseStgMedium", {kUnmapped}).ret == 0u && stubs["kernel32.dll!GlobalFree"].calls == 1u);

        // X3DAudioInitialize (cdecl) forwards its three dwords to the x3daudio1_7.dll route.
        stub(r, "x3daudio1_7.dll", "X3DAudioInitialize", 3, 0u, Conv::Cdecl);
        const uint32_t instance = buf(r, 20);
        o = invoke(r, "x3daudio1_3.dll", "X3DAudioInitialize", {0x1u, 0x3F800000u, instance});
        CHECK(o.ret == 0u && stubs["x3daudio1_7.dll!X3DAudioInitialize"].args ==
              (std::vector<uint32_t>{0x1u, 0x3F800000u, instance}));
    }

    std::printf("x86-wave10-routes: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
