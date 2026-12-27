// SPDX-License-Identifier: GPL-3.0-or-later
// Offline contract test for the Sweep #9 routes (x86_wave9_routes.h). The 39 names must be bound by register_wave9_routes() with
// their slot counts and calling conventions, and the 5 oleaut32.dll ordinals must map to their names. A name or ordinal bound
// earlier is kept, and a second call changes nothing. Each route runs with a sentinel just past its arguments and is checked
// against its result, its last error, the output it writes or the bound route it forwards to. Forward targets are recording
// stubs, so no window, directory or registry is touched.
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <map>
#include <string>
#include <vector>
#include "../host/x86/x86_wave9_routes.h"
using namespace x86;

static int checks, failures;
#define CHECK(value) do { ++checks; if (!(value)) { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #value); } } while (0)

struct Expected { const char* dll; const char* name; unsigned argc; Conv conv; };
// Independent copy of the export names, slot counts and conventions, from the Wine headers (winbase.h, winreg.h, winuser.h,
// wingdi.h, ddraw.h, ole2.h, objbase.h, oleauto.h) and msvcrt/direct.h, stdlib.h and malloc.h.
static const Expected expected[] = {
    {"kernel32.dll", "lstrcatA", 2, Conv::Stdcall}, {"kernel32.dll", "VirtualQueryEx", 4, Conv::Stdcall},
    {"advapi32.dll", "RegQueryValueA", 4, Conv::Stdcall}, {"advapi32.dll", "RegQueryInfoKeyA", 12, Conv::Stdcall},
    {"user32.dll", "BeginDeferWindowPos", 1, Conv::Stdcall}, {"user32.dll", "DeferWindowPos", 8, Conv::Stdcall},
    {"user32.dll", "EndDeferWindowPos", 1, Conv::Stdcall}, {"user32.dll", "DrawEdge", 4, Conv::Stdcall},
    {"user32.dll", "EnumThreadWindows", 3, Conv::Stdcall}, {"user32.dll", "GetInputState", 0, Conv::Stdcall},
    {"user32.dll", "GetMenuStringA", 5, Conv::Stdcall}, {"user32.dll", "GetTabbedTextExtentA", 5, Conv::Stdcall},
    {"user32.dll", "InvertRect", 2, Conv::Stdcall}, {"user32.dll", "LoadMenuIndirectA", 1, Conv::Stdcall},
    {"user32.dll", "LockWindowUpdate", 1, Conv::Stdcall}, {"user32.dll", "ModifyMenuA", 5, Conv::Stdcall},
    {"user32.dll", "SetPropA", 3, Conv::Stdcall}, {"user32.dll", "SetScrollRange", 5, Conv::Stdcall},
    {"user32.dll", "TranslateMDISysAccel", 2, Conv::Stdcall},
    {"gdi32.dll", "GetNearestPaletteIndex", 2, Conv::Stdcall}, {"gdi32.dll", "GetTextExtentPointA", 4, Conv::Stdcall},
    {"gdi32.dll", "Polygon", 3, Conv::Stdcall},
    {"ddraw.dll", "DirectDrawCreateEx", 4, Conv::Stdcall}, {"ddraw.dll", "DirectDrawEnumerateExA", 3, Conv::Stdcall},
    {"ole32.dll", "CLSIDFromProgID", 2, Conv::Stdcall}, {"ole32.dll", "OleLockRunning", 3, Conv::Stdcall},
    {"oleaut32.dll", "SysStringByteLen", 1, Conv::Stdcall}, {"oleaut32.dll", "LoadTypeLib", 2, Conv::Stdcall},
    {"oleaut32.dll", "LoadRegTypeLib", 5, Conv::Stdcall}, {"oleaut32.dll", "VarUI4FromStr", 4, Conv::Stdcall},
    {"oleaut32.dll", "OleCreateFontIndirect", 3, Conv::Stdcall},
    {"msvcrt.dll", "_chdir", 1, Conv::Cdecl}, {"msvcrt.dll", "_chdrive", 1, Conv::Cdecl}, {"msvcrt.dll", "_ltoa", 3, Conv::Cdecl},
    {"msvcrt.dll", "_fcvt", 5, Conv::Cdecl}, {"msvcrt.dll", "_gcvt", 4, Conv::Cdecl}, {"msvcrt.dll", "_makepath", 5, Conv::Cdecl},
    {"msvcrt.dll", "_heapmin", 0, Conv::Cdecl}, {"msvcrt.dll", "_msize", 1, Conv::Cdecl},
};
static_assert(sizeof expected / sizeof expected[0] == 39, "39 route names: the Sweep #9 export set");

struct ExpectedOrdinal { uint16_t ordinal; const char* name; };
static const ExpectedOrdinal ordinals[] = {
    {149, "SysStringByteLen"}, {161, "LoadTypeLib"}, {162, "LoadRegTypeLib"}, {277, "VarUI4FromStr"}, {420, "OleCreateFontIndirect"},
};
static_assert(sizeof ordinals / sizeof ordinals[0] == 5, "5 oleaut32.dll ordinals");

// Guest addresses. The stack sits at kStack. 0x1000 to 0x31000 is mapped read, write and execute. kRwOnly is writable but not
// executable, and kUnmapped and kWrapped are not mapped at all.
constexpr uint32_t kStack = 0x2f000;
constexpr uint32_t kSentinel = 0xdeadbeefu;
constexpr uint32_t kUnmapped = 0x40000000u, kWrapped = 0xfffffff0u, kRwOnly = 0x50000u, kExecCode = 0x2000u;
constexpr uint32_t kHdcKnown = 0x1234u, kHdcMissing = 0x9999u, kPalette = 0x4242u;
constexpr uint32_t kErrInvalidHandle = 6u, kErrInvalidParameter = 87u, kErrNoAccess = 998u, kErrInvalidWindow = 1400u;
constexpr uint32_t kErrCallNotImplemented = 120u;
constexpr uint32_t kHrInvalidArg = 0x80070057u, kHrNotImplemented = 0x80004001u, kHrFail = 0x80004005u;
constexpr uint32_t kHrDdNoDraw = 0x887600DEu, kHrCoClassString = 0x800401F3u, kHrRegdbClassNotReg = 0x80040154u;
constexpr uint32_t kHrTypeCantLoad = 0x80029C4Au, kHrTypeNotRegistered = 0x8002801Du;
constexpr uint32_t kHrDispMismatch = 0x80020005u, kHrDispOverflow = 0x8002000Au;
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

static void put_ansi(Rig& r, uint32_t addr, const char* s) {
    r.mem.write_bytes(addr, s, static_cast<uint32_t>(std::strlen(s) + 1u));
}

static void put_wide(Rig& r, uint32_t addr, const char* s) {
    const size_t n = std::strlen(s);
    std::vector<uint8_t> units(2u * (n + 1u), 0u);
    for (size_t i = 0; i < n; ++i) units[2u * i] = static_cast<uint8_t>(s[i]);
    r.mem.write_bytes(addr, units.data(), static_cast<uint32_t>(units.size()));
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

static std::string get_wide(Rig& r, uint32_t addr) {
    std::string s;
    for (uint32_t i = 0; i < 256u; ++i) {
        const uint32_t unit = r.mem.r(addr + 2u * i, 2u);
        if (unit == 0u) break;
        s.push_back(static_cast<char>(unit & 0xFFu));
    }
    return s;
}

static void split(double d, uint32_t& lo, uint32_t& hi) {
    uint64_t bits = 0;
    std::memcpy(&bits, &d, sizeof bits);
    lo = static_cast<uint32_t>(bits & 0xFFFFFFFFu);
    hi = static_cast<uint32_t>(bits >> 32);
}

// Recording stubs for the forward targets. Each keeps the dwords of its last call and how many calls were made.
struct Stub { unsigned calls = 0; std::vector<uint32_t> args; uint32_t ret = 0u; };
static std::map<std::string, Stub> stubs;

static Stub& stub_state(const char* dll, const char* name) { return stubs[std::string(dll) + "!" + name]; }

static void stub(Rig& r, const char* dll, const char* name, unsigned argc, uint32_t ret, Conv conv = Conv::Stdcall) {
    stub_state(dll, name).ret = ret;
    const std::string key = std::string(dll) + "!" + name;
    r.reg.add(dll, name, conv, argc, [key, argc](Cpu& c) -> uint32_t {
        Stub& s = stubs[key];
        ++s.calls;
        s.args.clear();
        for (unsigned i = 0; i < argc; ++i) s.args.push_back(c.arg(i));
        return s.ret;
    });
}

static uint32_t errno_cell(Rig& r) { return r.mem.r32(r.guest.errno_ptr); }
static void clear_errno(Rig& r) { r.mem.w32(r.guest.errno_ptr, 0u); }

int main() {
    // ---- against Guest::register_all(): all 39 names and 5 ordinals are already wired, and a second call adds nothing ----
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
        const size_t names = reg.map.size(), ords = reg.ordinals.size();
        for (const Expected& e : expected) {
            auto it = reg.map.find({std::string(e.dll), Registry::key_sym(e.name)});
            CHECK(it != reg.map.end());
            if (it != reg.map.end()) CHECK(it->second.argc == e.argc && it->second.conv == e.conv);
        }
        for (const ExpectedOrdinal& o : ordinals) {
            auto it = reg.ordinals.find({std::string("oleaut32.dll"), o.ordinal});
            CHECK(it != reg.ordinals.end());
            if (it != reg.ordinals.end()) CHECK(it->second == Registry::key_sym(o.name));
        }
        register_wave9_routes(guest);
        CHECK(reg.map.size() == names);
        CHECK(reg.ordinals.size() == ords);
    }

    // ---- registration: a blank registry gets all 39 names and 5 ordinals, and a second call adds nothing ----
    {
        Rig r;
        register_wave9_routes(r.guest);
        CHECK(r.reg.map.size() == 39u);
        CHECK(r.reg.ordinals.size() == 5u);
        for (const Expected& e : expected) {
            auto it = r.reg.map.find({std::string(e.dll), Registry::key_sym(e.name)});
            CHECK(it != r.reg.map.end());
            if (it == r.reg.map.end()) continue;
            CHECK(it->second.argc == e.argc);
            CHECK(it->second.conv == e.conv);
        }
        for (const ExpectedOrdinal& o : ordinals) {
            auto it = r.reg.ordinals.find({std::string("oleaut32.dll"), o.ordinal});
            CHECK(it != r.reg.ordinals.end());
            if (it != r.reg.ordinals.end()) CHECK(it->second == Registry::key_sym(o.name));
        }
        register_wave9_routes(r.guest);
        CHECK(r.reg.map.size() == 39u);
        CHECK(r.reg.ordinals.size() == 5u);
    }

    // ---- a name and an ordinal bound earlier are kept ----
    {
        Rig r;
        stub(r, "kernel32.dll", "lstrcatA", 7, 0x55u);
        r.reg.add_ordinal("oleaut32.dll", 277, "Preset");
        register_wave9_routes(r.guest);
        auto kept = r.reg.map.find({std::string("kernel32.dll"), Registry::key_sym("lstrcatA")});
        CHECK(kept != r.reg.map.end() && kept->second.argc == 7u);
        auto preset = r.reg.ordinals.find({std::string("oleaut32.dll"), uint16_t(277)});
        CHECK(preset != r.reg.ordinals.end() && preset->second == "preset");
        auto other = r.reg.ordinals.find({std::string("oleaut32.dll"), uint16_t(149)});
        CHECK(other != r.reg.ordinals.end() && other->second == "sysstringbytelen");
        CHECK(r.reg.map.size() == 39u);
        CHECK(r.reg.ordinals.size() == 5u);
    }

    // ---- routes with no forward target: the answers of this host and the fail-closed codes ----
    {
        Rig r;
        register_wave9_routes(r.guest);
        r.guest.errno_ptr = buf(r, 16);
        r.guest.gdi_dcs[kHdcKnown];
        r.guest.gdi_objects[kPalette];

        // lstrcatA: appends in place, and refuses a bad or wrapped pointer, a NULL source, or a tail past the mapping.
        const uint32_t d = buf(r, 32), s = buf(r, 16), e = buf(r, 16);
        put_ansi(r, d, "ab");
        put_ansi(r, s, "cd");
        Outcome o = invoke(r, "kernel32.dll", "lstrcatA", {d, s});
        CHECK(o.ret == d && get_ansi(r, d) == "abcd");
        put_ansi(r, e, "");
        o = invoke(r, "kernel32.dll", "lstrcatA", {d, e});
        CHECK(o.ret == d && get_ansi(r, d) == "abcd");
        o = invoke(r, "kernel32.dll", "lstrcatA", {d, 0u});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter && get_ansi(r, d) == "abcd");
        o = invoke(r, "kernel32.dll", "lstrcatA", {0u, s});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);
        o = invoke(r, "kernel32.dll", "lstrcatA", {kWrapped, s});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);
        const uint32_t edge = 0x30FF0u;  // 15 characters end at 0x30FFE, and the source's NUL would land past 0x31000
        put_ansi(r, edge, "xxxxxxxxxxxxxxx");
        put_ansi(r, s, "zzzz");
        o = invoke(r, "kernel32.dll", "lstrcatA", {edge, s});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter && get_ansi(r, edge) == "xxxxxxxxxxxxxxx");

        // VirtualQueryEx answers for the current process only, and forwards to an unbound VirtualQuery as not implemented.
        o = invoke(r, "kernel32.dll", "VirtualQueryEx", {0x1234u, 0x2000u, 0x3000u, 28u});
        CHECK(o.ret == 0u && o.err == kErrInvalidHandle);
        o = invoke(r, "kernel32.dll", "VirtualQueryEx", {kMinusOne, 0x2000u, 0x3000u, 28u});
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented);

        // RegQueryValueA with its forward targets unbound: RegOpenKeyExA and RegQueryValueExA are not bound in this rig.
        const uint32_t sub = buf(r, 16);
        put_ansi(r, sub, "Sub");
        o = invoke(r, "advapi32.dll", "RegQueryValueA", {0x80000001u, 0u, 0x2000u, 0x3000u});
        CHECK(o.ret == kErrCallNotImplemented);
        o = invoke(r, "advapi32.dll", "RegQueryValueA", {0x80000001u, sub, 0x2000u, 0x3000u});
        CHECK(o.ret == kErrCallNotImplemented);
        o = invoke(r, "advapi32.dll", "RegQueryValueA", {0x80000001u, kWrapped, 0x2000u, 0x3000u});
        CHECK(o.ret == kErrInvalidParameter);

        // RegQueryInfoKeyA without RegQueryInfoKeyW fails closed and clears every output the caller can write.
        const uint32_t cls = buf(r, 16), cch = buf(r, 4), ft = buf(r, 8);
        uint32_t dw[7];
        for (uint32_t& v : dw) v = buf(r, 4);
        for (uint32_t i = 0; i < 7u; ++i) r.mem.w32(dw[i], 0xAAAAAAAAu);
        r.mem.w32(cch, 5u);
        r.mem.w8(cls, 'x');
        r.mem.w32(ft, 0x11111111u);
        o = invoke(r, "advapi32.dll", "RegQueryInfoKeyA",
                   {0x80000001u, cls, cch, 0u, dw[0], dw[1], dw[2], dw[3], dw[4], dw[5], dw[6], ft});
        CHECK(o.ret == kErrCallNotImplemented);
        CHECK(r.mem.r8(cls) == 0u && r.mem.r32(cch) == 0u && r.mem.r32(ft) == 0u && r.mem.r32(ft + 4u) == 0u);
        for (uint32_t i = 0; i < 7u; ++i) CHECK(r.mem.r32(dw[i]) == 0u);

        // user32: DC routes, the deferred window positions, menus, and the scroll range that stays where wave6 keeps it.
        o = invoke(r, "user32.dll", "GetInputState", {});
        CHECK(o.ret == 0u);
        o = invoke(r, "user32.dll", "BeginDeferWindowPos", {2u});
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented);
        o = invoke(r, "user32.dll", "BeginDeferWindowPos", {kMinusOne});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);
        o = invoke(r, "user32.dll", "DeferWindowPos", {0x55u, 0u, 0u, 0u, 0u, 0u, 0u, 0u});
        CHECK(o.ret == 0u && o.err == kErrInvalidHandle);
        o = invoke(r, "user32.dll", "EndDeferWindowPos", {0x55u});
        CHECK(o.ret == 0u && o.err == kErrInvalidHandle);
        o = invoke(r, "user32.dll", "DrawEdge", {kHdcMissing, 0u, 0u, 0u});
        CHECK(o.ret == 0u && o.err == kErrInvalidHandle);
        o = invoke(r, "user32.dll", "DrawEdge", {kHdcKnown, 0u, 0u, 0u});
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented);
        o = invoke(r, "user32.dll", "InvertRect", {kHdcMissing, 0u});
        CHECK(o.ret == 0u && o.err == kErrInvalidHandle);
        o = invoke(r, "user32.dll", "InvertRect", {kHdcKnown, 0u});
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented);
        o = invoke(r, "user32.dll", "GetTabbedTextExtentA", {kHdcMissing, 0u, 0u, 0u, 0u});
        CHECK(o.ret == 0u && o.err == kErrInvalidHandle);
        const uint32_t menuText = buf(r, 16);
        r.mem.w8(menuText, 'x');
        o = invoke(r, "user32.dll", "GetMenuStringA", {0x40u, 1u, menuText, 16u, 0u});
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented && r.mem.r8(menuText) == 0u);
        o = invoke(r, "user32.dll", "GetMenuStringA", {0u, 1u, menuText, 16u, 0u});
        CHECK(o.ret == 0u && o.err == kErrInvalidHandle);
        o = invoke(r, "user32.dll", "LoadMenuIndirectA", {0x1000u});
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented);
        o = invoke(r, "user32.dll", "LockWindowUpdate", {0x10u});
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented);
        o = invoke(r, "user32.dll", "TranslateMDISysAccel", {0u, 0u});
        CHECK(o.ret == 0u && o.err == kErrInvalidWindow);
        o = invoke(r, "user32.dll", "TranslateMDISysAccel", {0x10u, 0u});
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented);
        o = invoke(r, "user32.dll", "SetScrollRange", {0u, 0u, 1u, 2u, 0u});
        CHECK(o.ret == 0u && o.err == kErrInvalidWindow);
        o = invoke(r, "user32.dll", "SetScrollRange", {0x10u, 4u, 0u, 1u, 0u});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);
        o = invoke(r, "user32.dll", "SetScrollRange", {0x10u, 0u, 0u, 100u, 1u});
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented);
        o = invoke(r, "user32.dll", "EnumThreadWindows", {1u, kExecCode, 0u});
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented);
        o = invoke(r, "user32.dll", "ModifyMenuA", {0x40u, 0u, 0u, 0u, menuText});
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented);
        const uint32_t prop = buf(r, 16);
        put_ansi(r, prop, "Key");
        o = invoke(r, "user32.dll", "SetPropA", {0x10u, 0x1000u, 1u});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);
        o = invoke(r, "user32.dll", "SetPropA", {0x10u, kWrapped, 1u});
        CHECK(o.ret == 0u && o.err == kErrNoAccess);
        o = invoke(r, "user32.dll", "SetPropA", {0x10u, prop, 1u});
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented);

        // gdi32: palettes are not modeled, so a palette handle that exists is not implemented and any other is invalid.
        o = invoke(r, "gdi32.dll", "GetNearestPaletteIndex", {kPalette, 0u});
        CHECK(o.ret == kMinusOne && o.err == kErrCallNotImplemented);
        o = invoke(r, "gdi32.dll", "GetNearestPaletteIndex", {kHdcMissing, 0u});
        CHECK(o.ret == kMinusOne && o.err == kErrInvalidHandle);
        o = invoke(r, "gdi32.dll", "Polygon", {kHdcMissing, 0u, 3u});
        CHECK(o.ret == 0u && o.err == kErrInvalidHandle);
        o = invoke(r, "gdi32.dll", "Polygon", {kHdcKnown, 0u, 3u});
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented);
        o = invoke(r, "gdi32.dll", "GetTextExtentPointA", {kHdcKnown, prop, 3u, 0u});
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented);

        // ddraw: no device, so the object is not created and the enumeration reports unsupported after the callback check.
        const uint32_t ddOut = buf(r, 4);
        r.mem.w32(ddOut, 0xDEADu);
        o = invoke(r, "ddraw.dll", "DirectDrawCreateEx", {0u, ddOut, 0u, 0u});
        CHECK(o.ret == kHrDdNoDraw && r.mem.r32(ddOut) == 0u);
        o = invoke(r, "ddraw.dll", "DirectDrawCreateEx", {0u, 0u, 0u, 0u});
        CHECK(o.ret == kHrInvalidArg);
        o = invoke(r, "ddraw.dll", "DirectDrawEnumerateExA", {kExecCode, 0u, 0u});
        CHECK(o.ret == kHrNotImplemented);
        o = invoke(r, "ddraw.dll", "DirectDrawEnumerateExA", {0u, 0u, 0u});
        CHECK(o.ret == kHrInvalidArg);
        o = invoke(r, "ddraw.dll", "DirectDrawEnumerateExA", {kRwOnly, 0u, 0u});
        CHECK(o.ret == kHrInvalidArg);
        o = invoke(r, "ddraw.dll", "DirectDrawEnumerateExA", {kUnmapped, 0u, 0u});
        CHECK(o.ret == kHrInvalidArg);

        // ole32 and oleaut32.
        const uint32_t progId = buf(r, 32), emptyId = buf(r, 4), clsid = buf(r, 16);
        put_wide(r, progId, "Foo");
        for (uint32_t i = 0; i < 16u; ++i) r.mem.w8(clsid + i, 0xAAu);
        o = invoke(r, "ole32.dll", "CLSIDFromProgID", {progId, clsid});
        CHECK(o.ret == kHrRegdbClassNotReg);
        bool zeroed = true;
        for (uint32_t i = 0; i < 16u; ++i) zeroed = zeroed && r.mem.r8(clsid + i) == 0u;
        CHECK(zeroed);
        put_wide(r, emptyId, "");
        o = invoke(r, "ole32.dll", "CLSIDFromProgID", {emptyId, clsid});
        CHECK(o.ret == kHrCoClassString);
        o = invoke(r, "ole32.dll", "CLSIDFromProgID", {0u, clsid});
        CHECK(o.ret == kHrInvalidArg);
        o = invoke(r, "ole32.dll", "CLSIDFromProgID", {progId, kUnmapped});
        CHECK(o.ret == kHrInvalidArg);
        o = invoke(r, "ole32.dll", "OleLockRunning", {0u, 1u, 0u});
        CHECK(o.ret == kHrInvalidArg);
        o = invoke(r, "ole32.dll", "OleLockRunning", {0x1234u, 1u, 0u});
        CHECK(o.ret == kHrFail);

        const uint32_t bstrBlock = buf(r, 16);
        r.mem.w32(bstrBlock, 6u);
        o = invoke(r, "oleaut32.dll", "SysStringByteLen", {bstrBlock + 4u});
        CHECK(o.ret == 6u);
        o = invoke(r, "oleaut32.dll", "SysStringByteLen", {0u});
        CHECK(o.ret == 0u);
        o = invoke(r, "oleaut32.dll", "SysStringByteLen", {4u});
        CHECK(o.ret == 0u);

        const uint32_t libOut = buf(r, 4);
        r.mem.w32(libOut, 0xDDu);
        o = invoke(r, "oleaut32.dll", "LoadTypeLib", {progId, libOut});
        CHECK(o.ret == kHrTypeCantLoad && r.mem.r32(libOut) == 0u);
        o = invoke(r, "oleaut32.dll", "LoadTypeLib", {progId, kUnmapped});
        CHECK(o.ret == kHrTypeCantLoad);
        r.mem.w32(libOut, 0xDDu);
        o = invoke(r, "oleaut32.dll", "LoadRegTypeLib", {clsid, 1u, 0u, 0u, libOut});
        CHECK(o.ret == kHrTypeNotRegistered && r.mem.r32(libOut) == 0u);

        // VarUI4FromStr parses an unsigned decimal. The output is written only on success.
        const uint32_t varOut = buf(r, 4);
        const struct { const char* text; uint32_t hr; uint32_t value; } cases[] = {
            {"42", 0u, 42u}, {" 7 ", 0u, 7u}, {"+9", 0u, 9u}, {"4294967295", 0u, 0xFFFFFFFFu}, {"-0", 0u, 0u},
            {"4294967296", kHrDispOverflow, 0x55u}, {"-1", kHrDispOverflow, 0x55u}, {"abc", kHrDispMismatch, 0x55u},
            {"", kHrDispMismatch, 0x55u}, {"1 2", kHrDispMismatch, 0x55u},
        };
        for (const auto& k : cases) {
            const uint32_t text = buf(r, 64);
            put_wide(r, text, k.text);
            r.mem.w32(varOut, 0x55u);
            o = invoke(r, "oleaut32.dll", "VarUI4FromStr", {text, 0x409u, 0u, varOut});
            CHECK(o.ret == k.hr);
            CHECK(r.mem.r32(varOut) == k.value);
        }
        o = invoke(r, "oleaut32.dll", "VarUI4FromStr", {progId, 0u, 0u, kUnmapped});
        CHECK(o.ret == kHrInvalidArg);
        o = invoke(r, "oleaut32.dll", "VarUI4FromStr", {kUnmapped, 0u, 0u, varOut});
        CHECK(o.ret == kHrInvalidArg);
        const uint32_t fontOut = buf(r, 4);
        r.mem.w32(fontOut, 0x77u);
        o = invoke(r, "oleaut32.dll", "OleCreateFontIndirect", {0x1234u, 0x1234u, fontOut});
        CHECK(o.ret == kHrNotImplemented && r.mem.r32(fontOut) == 0u);

        // msvcrt: the cdecl routes. errno is checked through the guest cell.
        const uint32_t path = buf(r, 32);
        put_ansi(r, path, "C:\\");
        o = invoke(r, "msvcrt.dll", "_chdir", {path});
        CHECK(o.ret == kMinusOne && errno_cell(r) == 22u);
        clear_errno(r);
        o = invoke(r, "msvcrt.dll", "_chdir", {kUnmapped});
        CHECK(o.ret == kMinusOne && errno_cell(r) == 22u);

        clear_errno(r);
        CHECK(invoke(r, "msvcrt.dll", "_chdrive", {3u}).ret == 0u && errno_cell(r) == 0u);
        CHECK(invoke(r, "msvcrt.dll", "_chdrive", {4u}).ret == kMinusOne && errno_cell(r) == 13u);
        CHECK(invoke(r, "msvcrt.dll", "_chdrive", {0u}).ret == kMinusOne && errno_cell(r) == 22u);
        CHECK(invoke(r, "msvcrt.dll", "_chdrive", {kMinusOne}).ret == kMinusOne && errno_cell(r) == 22u);
        CHECK(invoke(r, "msvcrt.dll", "_chdrive", {27u}).ret == kMinusOne && errno_cell(r) == 22u);

        const uint32_t num = buf(r, 64);
        clear_errno(r);
        CHECK(invoke(r, "msvcrt.dll", "_ltoa", {0xFFFFFF01u, num, 10u}).ret == num && get_ansi(r, num) == "-255");
        CHECK(invoke(r, "msvcrt.dll", "_ltoa", {255u, num, 16u}).ret == num && get_ansi(r, num) == "ff");
        CHECK(invoke(r, "msvcrt.dll", "_ltoa", {35u, num, 36u}).ret == num && get_ansi(r, num) == "z");
        CHECK(invoke(r, "msvcrt.dll", "_ltoa", {0x80000000u, num, 10u}).ret == num &&
              get_ansi(r, num) == "-2147483648");
        CHECK(invoke(r, "msvcrt.dll", "_ltoa", {0u, num, 10u}).ret == num && get_ansi(r, num) == "0");
        CHECK(invoke(r, "msvcrt.dll", "_ltoa", {0xFFFFFFFFu, num, 2u}).ret == num &&
              get_ansi(r, num) == std::string(32u, '1'));
        clear_errno(r);
        CHECK(invoke(r, "msvcrt.dll", "_ltoa", {5u, num, 1u}).ret == 0u && errno_cell(r) == 22u);
        CHECK(invoke(r, "msvcrt.dll", "_ltoa", {5u, num, 37u}).ret == 0u && errno_cell(r) == 22u);
        CHECK(invoke(r, "msvcrt.dll", "_ltoa", {5u, kUnmapped, 10u}).ret == 0u && errno_cell(r) == 22u);

        // _fcvt: digits without the point, the point's position, and the sign. A non-finite value is EDOM.
        uint32_t lo = 0, hi = 0;
        const uint32_t decpt = buf(r, 4), sgn = buf(r, 4);
        split(123.456, lo, hi);
        uint32_t p = invoke(r, "msvcrt.dll", "_fcvt", {lo, hi, 2u, decpt, sgn}).ret;
        CHECK(p != 0u && get_ansi(r, p) == "12346" && r.mem.r32(decpt) == 3u && r.mem.r32(sgn) == 0u);
        split(-0.5, lo, hi);
        p = invoke(r, "msvcrt.dll", "_fcvt", {lo, hi, 1u, decpt, sgn}).ret;
        CHECK(p != 0u && get_ansi(r, p) == "5" && r.mem.r32(decpt) == 0u && r.mem.r32(sgn) == 1u);
        split(0.0, lo, hi);
        p = invoke(r, "msvcrt.dll", "_fcvt", {lo, hi, 0u, decpt, sgn}).ret;
        CHECK(p != 0u && get_ansi(r, p) == "0" && r.mem.r32(decpt) == 0u);
        split(123.456, lo, hi);
        p = invoke(r, "msvcrt.dll", "_fcvt", {lo, hi, 0xFFFFFFFEu, decpt, sgn}).ret;
        CHECK(p != 0u && get_ansi(r, p) == "123" && r.mem.r32(decpt) == 3u);
        clear_errno(r);
        p = invoke(r, "msvcrt.dll", "_fcvt", {0u, 0x7FF80000u, 2u, decpt, sgn}).ret;
        CHECK(p == 0u && errno_cell(r) == 33u);
        p = invoke(r, "msvcrt.dll", "_fcvt", {lo, hi, 2u, kUnmapped, sgn}).ret;
        CHECK(p == 0u && errno_cell(r) == 22u);

        // _gcvt: %g text in the caller's buffer.
        split(0.0001234, lo, hi);
        CHECK(invoke(r, "msvcrt.dll", "_gcvt", {lo, hi, 3u, num}).ret == num && get_ansi(r, num) == "0.000123");
        split(1.5, lo, hi);
        CHECK(invoke(r, "msvcrt.dll", "_gcvt", {lo, hi, 6u, num}).ret == num && get_ansi(r, num) == "1.5");
        clear_errno(r);
        CHECK(invoke(r, "msvcrt.dll", "_gcvt", {0u, 0x7FF80000u, 3u, num}).ret == 0u && errno_cell(r) == 33u);
        split(1.5, lo, hi);
        CHECK(invoke(r, "msvcrt.dll", "_gcvt", {lo, hi, 3u, kUnmapped}).ret == 0u && errno_cell(r) == 22u);

        // _makepath: each part is joined with its separator only when it is missing.
        const uint32_t drive = buf(r, 8), dir = buf(r, 16), name = buf(r, 16), ext = buf(r, 8), fullDrive = buf(r, 8);
        const uint32_t dirSlash = buf(r, 16), extDot = buf(r, 8);
        put_ansi(r, drive, "C");
        put_ansi(r, dir, "\\dir");
        put_ansi(r, name, "file");
        put_ansi(r, ext, "txt");
        put_ansi(r, fullDrive, "C:");
        put_ansi(r, dirSlash, "dir/");
        put_ansi(r, extDot, ".x");
        CHECK(invoke(r, "msvcrt.dll", "_makepath", {path, drive, dir, name, ext}).ret == 0u &&
              get_ansi(r, path) == "C:\\dir\\file.txt");
        CHECK(invoke(r, "msvcrt.dll", "_makepath", {path, fullDrive, dirSlash, name, extDot}).ret == 0u &&
              get_ansi(r, path) == "C:dir/file.x");
        CHECK(invoke(r, "msvcrt.dll", "_makepath", {path, 0u, 0u, 0u, 0u}).ret == 0u && get_ansi(r, path).empty());
        clear_errno(r);
        CHECK(invoke(r, "msvcrt.dll", "_makepath", {0u, drive, dir, name, ext}).ret == 0u && errno_cell(r) == 22u);
        CHECK(invoke(r, "msvcrt.dll", "_makepath", {kUnmapped, drive, dir, name, ext}).ret == 0u && errno_cell(r) == 22u);
        CHECK(invoke(r, "msvcrt.dll", "_makepath", {path, kWrapped, dir, name, ext}).ret == 0u && errno_cell(r) == 22u);

        CHECK(invoke(r, "msvcrt.dll", "_heapmin", {}).ret == 0u);

        // _msize: the requested size the guest heap recorded for a live block, and -1 with EINVAL for anything else.
        const uint32_t block = r.guest.heap.alloc(40u);
        clear_errno(r);
        CHECK(invoke(r, "msvcrt.dll", "_msize", {block}).ret == 40u);
        const uint32_t odd_block = r.guest.heap.alloc(13u);
        CHECK(invoke(r, "msvcrt.dll", "_msize", {odd_block}).ret == 13u);
        const uint32_t zero_block = r.guest.heap.alloc(0u);
        clear_errno(r);
        CHECK(invoke(r, "msvcrt.dll", "_msize", {zero_block}).ret == 0u && errno_cell(r) == 0u);
        CHECK(invoke(r, "msvcrt.dll", "_msize", {0u}).ret == kMinusOne && errno_cell(r) == 22u);
        CHECK(invoke(r, "msvcrt.dll", "_msize", {block + 4u}).ret == kMinusOne && errno_cell(r) == 22u);
        r.guest.heap.release(zero_block);
        r.guest.heap.release(odd_block);
        r.guest.heap.release(block);
        CHECK(invoke(r, "msvcrt.dll", "_msize", {block}).ret == kMinusOne);
    }

    // ---- forwarding: the bound targets receive the arguments, and their results are the route's results ----
    {
        Rig r;
        register_wave9_routes(r.guest);
        stubs.clear();
        r.guest.errno_ptr = buf(r, 16);
        stub(r, "kernel32.dll", "VirtualQuery", 3, 0x1Cu);
        stub(r, "advapi32.dll", "RegQueryValueExA", 6, 0u);
        stub(r, "advapi32.dll", "RegCloseKey", 1, 0u);
        stub(r, "gdi32.dll", "GetTextExtentPoint32A", 4, 1u);
        stub(r, "user32.dll", "ModifyMenuW", 5, 1u);
        stub(r, "user32.dll", "SetPropW", 3, 1u);
        stub(r, "kernel32.dll", "SetCurrentDirectoryA", 1, 1u);
        // RegOpenKeyExA writes the new handle into phkResult, which is argument 4.
        r.reg.add("advapi32.dll", "RegOpenKeyExA", Conv::Stdcall, 5, [&r](Cpu& c) -> uint32_t {
            Stub& s = stubs["advapi32.dll!RegOpenKeyExA"];
            ++s.calls;
            s.args = {c.arg(0u), c.arg(1u), c.arg(2u), c.arg(3u), c.arg(4u)};
            if (s.ret == 0u) r.mem.w32(c.arg(4u), 0x77u);
            return s.ret;
        });
        // RegQueryInfoKeyW writes a wide class name of two characters and its count.
        r.reg.add("advapi32.dll", "RegQueryInfoKeyW", Conv::Stdcall, 12, [&r](Cpu& c) -> uint32_t {
            Stub& s = stubs["advapi32.dll!RegQueryInfoKeyW"];
            ++s.calls;
            s.args.clear();
            for (unsigned i = 0; i < 12u; ++i) s.args.push_back(c.arg(i));
            if (c.arg(1u) != 0u) {
                r.mem.w(c.arg(1u), 'a', 2u);
                r.mem.w(c.arg(1u) + 2u, 'b', 2u);
                r.mem.w(c.arg(1u) + 4u, 0u, 2u);
            }
            if (c.arg(2u) != 0u) r.mem.w32(c.arg(2u), 2u);
            return s.ret;
        });

        // VirtualQueryEx for the current process forwards its three arguments to VirtualQuery.
        Outcome o = invoke(r, "kernel32.dll", "VirtualQueryEx", {kMinusOne, 0x1234u, 0x5678u, 28u});
        CHECK(o.ret == 0x1Cu && stubs["kernel32.dll!VirtualQuery"].args == (std::vector<uint32_t>{0x1234u, 0x5678u, 28u}));

        // RegQueryValueA on the default value forwards straight to RegQueryValueExA.
        o = invoke(r, "advapi32.dll", "RegQueryValueA", {0x80000001u, 0u, 0x2000u, 0x3000u});
        CHECK(o.ret == 0u);
        CHECK(stubs["advapi32.dll!RegQueryValueExA"].args ==
              (std::vector<uint32_t>{0x80000001u, 0u, 0u, 0u, 0x2000u, 0x3000u}));

        // A named subkey is opened, queried on the new handle, and closed.
        const uint32_t sub = buf(r, 16);
        put_ansi(r, sub, "Sub");
        o = invoke(r, "advapi32.dll", "RegQueryValueA", {0x80000001u, sub, 0x2000u, 0x3000u});
        CHECK(o.ret == 0u);
        CHECK(stubs["advapi32.dll!RegOpenKeyExA"].args.size() == 5u && stubs["advapi32.dll!RegOpenKeyExA"].args[1] == sub &&
              stubs["advapi32.dll!RegOpenKeyExA"].args[3] == 0x20019u);
        CHECK(stubs["advapi32.dll!RegQueryValueExA"].args[0] == 0x77u);
        CHECK(stubs["advapi32.dll!RegCloseKey"].args == (std::vector<uint32_t>{0x77u}));

        // A failed open returns its code and queries nothing.
        const unsigned queries = stubs["advapi32.dll!RegQueryValueExA"].calls;
        stubs["advapi32.dll!RegOpenKeyExA"].ret = 2u;
        o = invoke(r, "advapi32.dll", "RegQueryValueA", {0x80000001u, sub, 0x2000u, 0x3000u});
        CHECK(o.ret == 2u && stubs["advapi32.dll!RegQueryValueExA"].calls == queries);
        stubs["advapi32.dll!RegOpenKeyExA"].ret = 0u;

        // RegQueryInfoKeyA with a class buffer: the wide route gets a wide buffer, and the class comes back narrow.
        const uint32_t cls = buf(r, 16), cch = buf(r, 4);
        r.mem.w32(cch, 8u);
        o = invoke(r, "advapi32.dll", "RegQueryInfoKeyA", {0x80000001u, cls, cch, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u});
        CHECK(o.ret == 0u && get_ansi(r, cls) == "ab" && r.mem.r32(cch) == 2u);
        CHECK(stubs["advapi32.dll!RegQueryInfoKeyW"].args[1] != cls && stubs["advapi32.dll!RegQueryInfoKeyW"].args[2] == cch);
        o = invoke(r, "advapi32.dll", "RegQueryInfoKeyA", {0x80000001u, 0u, cch, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u});
        CHECK(o.ret == 0u && stubs["advapi32.dll!RegQueryInfoKeyW"].args[1] == 0u);

        // ModifyMenuA widens the text and passes the position, flags and id through. A bitmap is passed as it is.
        const uint32_t menuText = buf(r, 16);
        put_ansi(r, menuText, "Hi");
        o = invoke(r, "user32.dll", "ModifyMenuA", {0x40u, 2u, 0u, 9u, menuText});
        CHECK(o.ret == 1u);
        const std::vector<uint32_t>& m = stubs["user32.dll!ModifyMenuW"].args;
        CHECK(m.size() == 5u && m[0] == 0x40u && m[1] == 2u && m[2] == 0u && m[3] == 9u);
        CHECK(m.size() == 5u && get_wide(r, m[4]) == "Hi");
        o = invoke(r, "user32.dll", "ModifyMenuA", {0x40u, 2u, 4u, 9u, 0x1234u});
        CHECK(o.ret == 1u && stubs["user32.dll!ModifyMenuW"].args[4] == 0x1234u);

        // SetPropA widens the name and forwards the handle.
        const uint32_t prop = buf(r, 16);
        put_ansi(r, prop, "Key");
        o = invoke(r, "user32.dll", "SetPropA", {0x10u, prop, 0x99u});
        CHECK(o.ret == 1u);
        const std::vector<uint32_t>& sp = stubs["user32.dll!SetPropW"].args;
        CHECK(sp.size() == 3u && sp[0] == 0x10u && sp[2] == 0x99u && get_wide(r, sp[1]) == "Key");

        // GetTextExtentPointA is GetTextExtentPoint32A with the same four arguments.
        o = invoke(r, "gdi32.dll", "GetTextExtentPointA", {kHdcKnown, prop, 3u, 0x4000u});
        CHECK(o.ret == 1u && stubs["gdi32.dll!GetTextExtentPoint32A"].args == (std::vector<uint32_t>{kHdcKnown, prop, 3u, 0x4000u}));

        // _chdir forwards its path. A failed change sets errno and _doserrno from the Win32 error.
        const uint32_t path = buf(r, 32);
        put_ansi(r, path, "C:\\games");
        clear_errno(r);
        o = invoke(r, "msvcrt.dll", "_chdir", {path});
        CHECK(o.ret == 0u && stubs["kernel32.dll!SetCurrentDirectoryA"].args == (std::vector<uint32_t>{path}));
        CHECK(errno_cell(r) == 0u);
    }
    {
        Rig r;
        register_wave9_routes(r.guest);
        stubs.clear();
        r.guest.errno_ptr = buf(r, 16);
        const uint32_t dosWord = buf(r, 4);
        const uint32_t path = buf(r, 32);
        put_ansi(r, path, "Z:\\nope");
        r.reg.add("kernel32.dll", "SetCurrentDirectoryA", Conv::Stdcall, 1, [&r](Cpu&) -> uint32_t {
            r.guest.set_last_error(3u);  // ERROR_PATH_NOT_FOUND
            return 0u;
        });
        r.reg.add("msvcrt.dll", "__doserrno", Conv::Cdecl, 0, [dosWord](Cpu&) -> uint32_t { return dosWord; });
        Outcome o = invoke(r, "msvcrt.dll", "_chdir", {path});
        CHECK(o.ret == kMinusOne && errno_cell(r) == 2u && r.mem.r32(dosWord) == 3u);
        r.reg.add("kernel32.dll", "SetCurrentDirectoryA", Conv::Stdcall, 1, [&r](Cpu&) -> uint32_t {
            r.guest.set_last_error(5u);  // ERROR_ACCESS_DENIED
            return 0u;
        });
        o = invoke(r, "msvcrt.dll", "_chdir", {path});
        CHECK(o.ret == kMinusOne && errno_cell(r) == 13u && r.mem.r32(dosWord) == 5u);
    }

    std::printf("x86-wave9-routes: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
