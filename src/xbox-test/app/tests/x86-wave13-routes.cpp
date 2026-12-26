// SPDX-License-Identifier: GPL-3.0-or-later
// Offline contract test for the wave 13 routes (x86_wave13_routes.h). None of the 56 names may be bound by Guest::register_all(),
// and register_wave13_routes() must add exactly those 56 names and the six ordinals. A second call changes nothing. Each route runs
// with a sentinel just past its arguments and is checked against its result, its last error and the output it writes. Forward
// targets and the file host are recording stubs, so no file, window, GDI object or shutdown is touched.
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>
#include "../host/x86/x86_wave13_routes.h"
using namespace x86;

static int checks, failures;
#define CHECK(value) do { ++checks; if (!(value)) { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #value); } } while (0)

struct Expected { const char* dll; const char* name; unsigned argc; Conv conv; };
// Independent copy of the names, slot counts and conventions, from the Wine 11.23 headers and export tables.
static const Expected expected[] = {
    {"advapi32.dll", "CheckTokenMembership", 3, Conv::Stdcall}, {"advapi32.dll", "SetEntriesInAclW", 4, Conv::Stdcall},
    {"comctl32.dll", "ImageList_Create", 5, Conv::Stdcall}, {"comctl32.dll", "ImageList_Destroy", 1, Conv::Stdcall},
    {"comctl32.dll", "ImageList_ReplaceIcon", 3, Conv::Stdcall},
    {"dbghelp.dll", "StackWalk64", 9, Conv::Stdcall}, {"dbghelp.dll", "SymEnumTypes", 5, Conv::Stdcall},
    {"dbghelp.dll", "SymFunctionTableAccess64", 3, Conv::Stdcall}, {"dbghelp.dll", "SymGetModuleBase64", 3, Conv::Stdcall},
    {"dbghelp.dll", "SymGetModuleInfo64", 4, Conv::Stdcall}, {"dbghelp.dll", "SymGetModuleInfoW64", 4, Conv::Stdcall},
    {"dbghelp.dll", "SymGetSymFromAddr64", 5, Conv::Stdcall}, {"dbghelp.dll", "SymGetTypeInfo", 6, Conv::Stdcall},
    {"dbghelp.dll", "SymLoadModule64", 7, Conv::Stdcall},
    {"gdi32.dll", "CreateBrushIndirect", 1, Conv::Stdcall}, {"gdi32.dll", "CreateICW", 4, Conv::Stdcall},
    {"gdi32.dll", "CreateScalableFontResourceW", 4, Conv::Stdcall}, {"gdi32.dll", "MaskBlt", 12, Conv::Stdcall},
    {"gdi32.dll", "RemoveFontResourceExA", 3, Conv::Stdcall}, {"gdi32.dll", "SetDCBrushColor", 2, Conv::Stdcall},
    {"gdiplus.dll", "GdipGetImageEncodersSize", 2, Conv::Stdcall}, {"gdiplus.dll", "GdipGetImageEncoders", 3, Conv::Stdcall},
    {"gdiplus.dll", "GdipSaveImageToFile", 4, Conv::Stdcall},
    {"hid.dll", "HidD_FreePreparsedData", 1, Conv::Stdcall}, {"hid.dll", "HidD_GetPreparsedData", 2, Conv::Stdcall},
    {"hid.dll", "HidD_GetProductString", 3, Conv::Stdcall}, {"hid.dll", "HidP_GetButtonCaps", 4, Conv::Stdcall},
    {"hid.dll", "HidP_GetCaps", 2, Conv::Stdcall}, {"hid.dll", "HidP_GetData", 6, Conv::Stdcall},
    {"hid.dll", "HidP_GetValueCaps", 4, Conv::Stdcall}, {"hid.dll", "HidP_MaxDataListLength", 2, Conv::Stdcall},
    {"imagehlp.dll", "MakeSureDirectoryPathExists", 1, Conv::Stdcall},
    {"imm32.dll", "ImmIsUIMessageW", 4, Conv::Stdcall},
    {"kernel32.dll", "GetGeoInfoA", 5, Conv::Stdcall}, {"kernel32.dll", "SetCriticalSectionSpinCount", 2, Conv::Stdcall},
    {"kernel32.dll", "SetProcessWorkingSetSize", 3, Conv::Stdcall},
    {"ole32.dll", "CreateClassMoniker", 2, Conv::Stdcall}, {"ole32.dll", "GetRunningObjectTable", 2, Conv::Stdcall},
    {"oleaut32.dll", "SafeArrayDestroy", 1, Conv::Stdcall}, {"oleaut32.dll", "GetErrorInfo", 2, Conv::Stdcall},
    {"oleaut32.dll", "SetErrorInfo", 2, Conv::Stdcall}, {"oleaut32.dll", "CreateErrorInfo", 1, Conv::Stdcall},
    {"oleaut32.dll", "OleLoadPicture", 5, Conv::Stdcall},
    {"powrprof.dll", "ReadPwrScheme", 2, Conv::Stdcall}, {"powrprof.dll", "SetActivePwrScheme", 3, Conv::Stdcall},
    {"shell32.dll", "SHAppBarMessage", 2, Conv::Stdcall},
    {"shlwapi.dll", "PathCanonicalizeA", 2, Conv::Stdcall},
    {"user32.dll", "CharPrevA", 2, Conv::Stdcall}, {"user32.dll", "DrawStateW", 10, Conv::Stdcall},
    {"user32.dll", "GetMenuItemInfoW", 4, Conv::Stdcall}, {"user32.dll", "GetTabbedTextExtentW", 5, Conv::Stdcall},
    {"user32.dll", "LookupIconIdFromDirectory", 2, Conv::Stdcall}, {"user32.dll", "LookupIconIdFromDirectoryEx", 5, Conv::Stdcall},
    {"user32.dll", "SetMenuDefaultItem", 3, Conv::Stdcall},
    {"x3daudio1_4.dll", "X3DAudioInitialize", 3, Conv::Cdecl}, {"x3daudio1_4.dll", "X3DAudioCalculate", 5, Conv::Cdecl},
};
static_assert(sizeof expected / sizeof expected[0] == 56, "56 route names: the wave 13 export set");

// Guest addresses. The stack sits at kStack. 0x1000 to 0x31000 is mapped read, write and execute.
constexpr uint32_t kStack = 0x2f000;
constexpr uint32_t kSentinel = 0xdeadbeefu;
constexpr uint32_t kUnmapped = 0x40000000u;
constexpr uint32_t kHdcKnown = 0x1234u, kHdcMissing = 0x9999u;
constexpr uint32_t kErrInvalidHandle = 6u, kErrInvalidParameter = 87u, kErrCallNotImplemented = 120u, kErrAccessDenied = 5u;
constexpr uint32_t kErrPathNotFound = 3u;
constexpr uint32_t kErrModNotFound = 126u, kErrInvalidName = 123u, kErrMenuItemNotFound = 1456u, kErrInvalidMenu = 1401u;
constexpr uint32_t kErrInsufficientBuffer = 122u, kErrInvalidFlags = 1004u, kErrFileNotFound = 2u, kErrAlreadyExists = 183u;
constexpr uint32_t kHrInvalidArg = 0x80070057u, kHrNotImplemented = 0x80004001u, kHrPointer = 0x80004003u;
constexpr uint32_t kHrUnexpected = 0x8000FFFFu, kHidInvalidPreparsed = 0xC0110001u, kMinusOne = 0xFFFFFFFFu;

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

static std::string get_ansi(Rig& r, uint32_t addr) {
    std::string s;
    for (uint32_t i = 0; i < 300u; ++i) {
        const uint8_t b = r.mem.r8(addr + i);
        if (b == 0u) break;
        s.push_back(static_cast<char>(b));
    }
    return s;
}

static std::string narrow16(const std::u16string& s) {
    std::string out;
    for (char16_t ch : s) out.push_back(static_cast<char>(ch));
    return out;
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

// The 56-name table: every name is bound with its slot count and convention.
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

// Writes a GRPICONDIR with three entries: 16x16 at 8 bits id 5, 32x32 at 32 bits id 7, and 32x32 at 1 bit id 9.
static void make_icon_dir(Rig& r, uint32_t dir, uint32_t count, uint32_t type) {
    r.mem.w(dir, 0u, 2u);
    r.mem.w(dir + 2u, type, 2u);
    r.mem.w(dir + 4u, count, 2u);
    const uint8_t sizes[3] = {16u, 32u, 32u};
    const uint32_t bits[3] = {8u, 32u, 1u}, ids[3] = {5u, 7u, 9u};
    for (uint32_t i = 0; i < count && i < 3u; ++i) {
        const uint32_t e = dir + 6u + 14u * i;
        r.mem.w8(e, sizes[i]);
        r.mem.w8(e + 1u, sizes[i]);
        r.mem.w8(e + 2u, 0u);
        r.mem.w8(e + 3u, 0u);
        r.mem.w(e + 4u, 1u, 2u);
        r.mem.w(e + 6u, bits[i], 2u);
        r.mem.w32(e + 8u, 0u);
        r.mem.w(e + 12u, ids[i], 2u);
    }
}

// The file host for MakeSureDirectoryPathExists: the guard and the file calls are recorded.
static std::vector<std::string> guard_paths, made_paths;
static bool guard_allow = true;
static uint32_t file_error = 0u;
// When set, the guard allows only paths under this root. The traversal cases set it.
static std::string allowed_root;

static void wire_file_host(Rig& r) {
    guard_paths.clear();
    made_paths.clear();
    guard_allow = true;
    file_error = 0u;
    allowed_root.clear();
    r.host.destructive_file_guard = [](const char* op, const std::u16string& path) -> bool {
        if (std::strcmp(op, "MakeSureDirectoryPathExists") != 0) return false;
        const std::string narrow = narrow16(path);
        guard_paths.push_back(narrow);
        if (!allowed_root.empty() && narrow.compare(0u, allowed_root.size(), allowed_root) != 0) return false;
        return guard_allow;
    };
    r.host.file_call = [](Host::FileCall& q) {
        made_paths.push_back(q.path_a);
        q.succeeded = file_error == 0u;
        q.error = file_error;
    };
}

int main() {
    // ---- register_all binds none of the 56 names, so the wave 13 registration adds exactly 56 names and 6 ordinals ----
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
        size_t collisions = 0;
        for (const Expected& e : expected) {
            if (reg.map.count({std::string(e.dll), Registry::key_sym(e.name)}) != 0u) {
                ++collisions;
                std::printf("FAIL collision: %s!%s is bound by register_all\n", e.dll, e.name);
            }
        }
        CHECK(collisions == 0u);
        const std::pair<std::string, uint16_t> ordinal_keys[] = {
            {"oleaut32.dll", 16u}, {"oleaut32.dll", 200u}, {"oleaut32.dll", 201u}, {"oleaut32.dll", 202u},
            {"oleaut32.dll", 418u}, {"wsock32.dll", 113u},
        };
        for (const auto& key : ordinal_keys) CHECK(reg.ordinals.count(key) == 0u);
        const size_t names_before = reg.map.size(), ordinals_before = reg.ordinals.size();
        register_wave13_routes(guest);
        CHECK(reg.map.size() == names_before + 56u);
        CHECK(reg.ordinals.size() == ordinals_before + 6u);
        check_table(reg, "register_all");
        register_wave13_routes(guest);
        CHECK(reg.map.size() == names_before + 56u);
        CHECK(reg.ordinals.size() == ordinals_before + 6u);
    }

    // ---- a blank registry gets all 56 names with their argc and conventions, and a second call adds nothing ----
    {
        Rig r;
        register_wave13_routes(r.guest);
        CHECK(r.reg.map.size() == 56u);
        check_table(r.reg, "blank");
        register_wave13_routes(r.guest);
        CHECK(r.reg.map.size() == 56u);
    }

    // ---- a name bound earlier is kept as it is ----
    {
        Rig r;
        stub(r, "user32.dll", "CharPrevA", 2, 0x33u);
        register_wave13_routes(r.guest);
        CHECK(r.reg.map.size() == 56u);
        CHECK(invoke(r, "user32.dll", "CharPrevA", {0x100u, 0x101u}).ret == 0x33u);
    }

    // ---- every route: results, last errors and the outputs it writes ----
    {
        Rig r;
        register_wave13_routes(r.guest);
        r.guest.gdi_dcs[kHdcKnown];
        stub(r, "gdi32.dll", "CreateDCW", 4, 0x77u);
        stub(r, "x3daudio1_7.dll", "X3DAudioInitialize", 3, 0x55u, Conv::Cdecl);
        stub(r, "x3daudio1_7.dll", "X3DAudioCalculate", 5, 0u, Conv::Cdecl);
        Outcome o{};

        // advapi32: CheckTokenMembership needs a readable SID and a writable output; SetEntriesInAclW clears its output
        const uint32_t sid = buf(r, 8), member = buf(r, 4), acl = buf(r, 4);
        r.mem.w32(member, 0xAAu);
        o = invoke(r, "advapi32.dll", "CheckTokenMembership", {0u, sid, member});
        CHECK(o.ret == 1u && r.mem.r32(member) == 0u);
        o = invoke(r, "advapi32.dll", "CheckTokenMembership", {0u, 0u, member});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);
        o = invoke(r, "advapi32.dll", "CheckTokenMembership", {0u, sid, 0u});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);
        r.mem.w32(acl, 0xAAu);
        o = invoke(r, "advapi32.dll", "SetEntriesInAclW", {1u, 0u, 0u, acl});
        CHECK(o.ret == kErrCallNotImplemented && r.mem.r32(acl) == 0u);
        o = invoke(r, "advapi32.dll", "SetEntriesInAclW", {1u, 0u, 0u, 0u});
        CHECK(o.ret == kErrInvalidParameter);

        // comctl32: image lists need a positive size, and a handle is removed once
        o = invoke(r, "comctl32.dll", "ImageList_Create", {16u, 16u, 0x20u, 0u, 0u});
        const uint32_t himl = o.ret;
        CHECK(himl != 0u);
        CHECK(invoke(r, "comctl32.dll", "ImageList_Create", {0u, 16u, 0x20u, 0u, 0u}).ret == 0u);
        CHECK(invoke(r, "comctl32.dll", "ImageList_Create", {16u, kMinusOne, 0x20u, 0u, 0u}).ret == 0u);
        CHECK(invoke(r, "comctl32.dll", "ImageList_Destroy", {0u}).ret == 0u);
        CHECK(invoke(r, "comctl32.dll", "ImageList_Destroy", {0x1234u}).ret == 0u);
        CHECK(invoke(r, "comctl32.dll", "ImageList_Destroy", {himl}).ret == 1u);
        CHECK(invoke(r, "comctl32.dll", "ImageList_Destroy", {himl}).ret == 0u);
        const uint32_t himl2 = invoke(r, "comctl32.dll", "ImageList_Create", {16u, 16u, 0x20u, 0u, 0u}).ret;
        CHECK(invoke(r, "comctl32.dll", "ImageList_ReplaceIcon", {himl2, kMinusOne, 1u}).ret == 0u);
        CHECK(invoke(r, "comctl32.dll", "ImageList_ReplaceIcon", {himl2, kMinusOne, 1u}).ret == 1u);
        CHECK(invoke(r, "comctl32.dll", "ImageList_ReplaceIcon", {himl2, 0u, 1u}).ret == 0u);
        CHECK(invoke(r, "comctl32.dll", "ImageList_ReplaceIcon", {himl2, 5u, 1u}).ret == kMinusOne);
        CHECK(invoke(r, "comctl32.dll", "ImageList_ReplaceIcon", {0x1234u, kMinusOne, 1u}).ret == kMinusOne);

        // dbghelp: no module is loaded, so the lookups are ERROR_MOD_NOT_FOUND; SymLoadModule64 names the empty load
        r.cpu.reg[EDX] = 0xDEADu;
        o = invoke(r, "dbghelp.dll", "SymGetModuleBase64", {1u, 0x400000u, 0u});
        CHECK(o.ret == 0u && o.err == kErrModNotFound && r.cpu.reg[EDX] == 0u);
        CHECK(invoke(r, "dbghelp.dll", "SymEnumTypes", {1u, 0x400000u, 0u, 0u, 0u}).err == kErrModNotFound);
        CHECK(invoke(r, "dbghelp.dll", "SymFunctionTableAccess64", {1u, 0x400000u, 0u}).ret == 0u);
        CHECK(invoke(r, "dbghelp.dll", "SymGetModuleInfo64", {1u, 0x400000u, 0u, 0u}).err == kErrModNotFound);
        CHECK(invoke(r, "dbghelp.dll", "SymGetModuleInfoW64", {1u, 0x400000u, 0u, 0u}).err == kErrModNotFound);
        CHECK(invoke(r, "dbghelp.dll", "SymGetSymFromAddr64", {1u, 0x400000u, 0u, 0u, 0u}).err == kErrModNotFound);
        CHECK(invoke(r, "dbghelp.dll", "SymGetTypeInfo", {1u, 0x400000u, 0u, 0u, 0u, 0u}).err == kErrModNotFound);
        r.cpu.reg[EDX] = 0xDEADu;
        o = invoke(r, "dbghelp.dll", "SymLoadModule64", {1u, 0u, 0u, 0u, 0u, 0u, 0u});
        CHECK(o.ret == 0u && o.err == kErrInvalidName && r.cpu.reg[EDX] == 0u);
        o = invoke(r, "dbghelp.dll", "SymLoadModule64", {1u, 0u, 0x5000u, 0u, 0u, 0u, 0u});
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented);
        o = invoke(r, "dbghelp.dll", "StackWalk64", {0u, 1u, 1u, 0u, 0u, 0u, 0u, 0u, 0u});
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented);

        // gdi32: a brush takes the LOGBRUSH colour; CreateICW forwards to CreateDCW; SetDCBrushColor starts at white
        const uint32_t logbrush = buf(r, 12);
        r.mem.w32(logbrush, 0u);
        r.mem.w32(logbrush + 4u, 0x00FF0000u);
        o = invoke(r, "gdi32.dll", "CreateBrushIndirect", {logbrush});
        CHECK(o.ret != 0u && r.guest.gdi_objects[o.ret].kind == 2u && r.guest.gdi_objects[o.ret].color == 0x00FF0000u);
        CHECK(invoke(r, "gdi32.dll", "CreateBrushIndirect", {0u}).err == kErrInvalidParameter);
        r.mem.w32(logbrush, 3u);
        o = invoke(r, "gdi32.dll", "CreateBrushIndirect", {logbrush});
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented);
        o = invoke(r, "gdi32.dll", "CreateICW", {1u, 2u, 3u, 4u});
        CHECK(o.ret == 0x77u && args_of("gdi32.dll", "CreateDCW") == (std::vector<uint32_t>{1u, 2u, 3u, 4u}));
        CHECK(invoke(r, "gdi32.dll", "CreateScalableFontResourceW", {0u, 0u, 0u, 0u}).err == kErrCallNotImplemented);
        // MaskBlt: both DCs must be known. A valid pair is TRUE; a NULL or unknown destination or source is ERROR_INVALID_HANDLE.
        const uint32_t mask_args[12] = {kHdcKnown, 0u, 0u, 0u, 0u, kHdcKnown, 0u, 0u, 0u, 0u, 0u, 0u};
        o = invoke(r, "gdi32.dll", "MaskBlt", std::vector<uint32_t>(mask_args, mask_args + 12));
        CHECK(o.ret == 1u);
        const uint32_t mask_null_dst[12] = {0u, 0u, 0u, 0u, 0u, kHdcKnown, 0u, 0u, 0u, 0u, 0u, 0u};
        o = invoke(r, "gdi32.dll", "MaskBlt", std::vector<uint32_t>(mask_null_dst, mask_null_dst + 12));
        CHECK(o.ret == 0u && o.err == kErrInvalidHandle);
        const uint32_t mask_unknown_dst[12] = {kHdcMissing, 0u, 0u, 0u, 0u, kHdcKnown, 0u, 0u, 0u, 0u, 0u, 0u};
        o = invoke(r, "gdi32.dll", "MaskBlt", std::vector<uint32_t>(mask_unknown_dst, mask_unknown_dst + 12));
        CHECK(o.ret == 0u && o.err == kErrInvalidHandle);
        const uint32_t mask_unknown_src[12] = {kHdcKnown, 0u, 0u, 0u, 0u, kHdcMissing, 0u, 0u, 0u, 0u, 0u, 0u};
        o = invoke(r, "gdi32.dll", "MaskBlt", std::vector<uint32_t>(mask_unknown_src, mask_unknown_src + 12));
        CHECK(o.ret == 0u && o.err == kErrInvalidHandle);
        const uint32_t font = buf(r, 8);
        put_ansi(r, font, "x.fon");
        // No font is ever loaded, so a named font is absent. NULL and an empty name are ERROR_PATH_NOT_FOUND, as Wine returns them.
        o = invoke(r, "gdi32.dll", "RemoveFontResourceExA", {font, 0u, 0u});
        CHECK(o.ret == 0u && o.err == kErrFileNotFound);
        o = invoke(r, "gdi32.dll", "RemoveFontResourceExA", {0u, 0u, 0u});
        CHECK(o.ret == 0u && o.err == kErrPathNotFound);
        const uint32_t empty_name = buf(r, 4);
        o = invoke(r, "gdi32.dll", "RemoveFontResourceExA", {empty_name, 0u, 0u});
        CHECK(o.ret == 0u && o.err == kErrPathNotFound);
        o = invoke(r, "gdi32.dll", "RemoveFontResourceExA", {kUnmapped, 0u, 0u});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);
        CHECK(invoke(r, "gdi32.dll", "SetDCBrushColor", {kHdcKnown, 0x00112233u}).ret == 0x00FFFFFFu);
        CHECK(invoke(r, "gdi32.dll", "SetDCBrushColor", {kHdcKnown, 0x00445566u}).ret == 0x00112233u);
        o = invoke(r, "gdi32.dll", "SetDCBrushColor", {kHdcMissing, 1u});
        CHECK(o.ret == kMinusOne && o.err == kErrInvalidHandle);

        // gdiplus: no encoders are reported, and a NULL argument is InvalidParameter (2)
        const uint32_t num = buf(r, 4), size = buf(r, 4);
        r.mem.w32(num, 0xAAu);
        r.mem.w32(size, 0xAAu);
        CHECK(invoke(r, "gdiplus.dll", "GdipGetImageEncodersSize", {num, size}).ret == 0u);
        CHECK(r.mem.r32(num) == 0u && r.mem.r32(size) == 0u);
        CHECK(invoke(r, "gdiplus.dll", "GdipGetImageEncodersSize", {0u, size}).ret == 2u);
        CHECK(invoke(r, "gdiplus.dll", "GdipGetImageEncoders", {0u, 0u, 0u}).ret == 0u);
        CHECK(invoke(r, "gdiplus.dll", "GdipGetImageEncoders", {1u, 0u, 0u}).ret == 2u);
        CHECK(invoke(r, "gdiplus.dll", "GdipSaveImageToFile", {0u, font, 0u, 0u}).ret == 2u);
        CHECK(invoke(r, "gdiplus.dll", "GdipSaveImageToFile", {0x1234u, 0u, 0u, 0u}).ret == 2u);
        CHECK(invoke(r, "gdiplus.dll", "GdipSaveImageToFile", {0x1234u, font, 0u, 0u}).ret == 6u);

        // hid: the handle is never valid, and every HidP call reads a preparsed block that is never issued
        const uint32_t preparsed = buf(r, 4);
        r.mem.w32(preparsed, 0xAAu);
        CHECK(invoke(r, "hid.dll", "HidD_FreePreparsedData", {0x1234u}).ret == 1u);
        o = invoke(r, "hid.dll", "HidD_GetPreparsedData", {0x1234u, preparsed});
        CHECK(o.ret == 0u && o.err == kErrInvalidHandle && r.mem.r32(preparsed) == 0u);
        o = invoke(r, "hid.dll", "HidD_GetProductString", {0x1234u, buf(r, 16), 16u});
        CHECK(o.ret == 0u && o.err == kErrInvalidHandle);
        CHECK(invoke(r, "hid.dll", "HidP_GetButtonCaps", {0u, 0u, 0u, 0u}).ret == kHidInvalidPreparsed);
        CHECK(invoke(r, "hid.dll", "HidP_GetCaps", {0u, 0u}).ret == kHidInvalidPreparsed);
        CHECK(invoke(r, "hid.dll", "HidP_GetData", {0u, 0u, 0u, 0u, 0u, 0u}).ret == kHidInvalidPreparsed);
        CHECK(invoke(r, "hid.dll", "HidP_GetValueCaps", {0u, 0u, 0u, 0u}).ret == kHidInvalidPreparsed);
        CHECK(invoke(r, "hid.dll", "HidP_MaxDataListLength", {0u, 0u}).ret == 0u);

        // imagehlp: every directory is created through the file host, behind the guard
        wire_file_host(r);
        o = invoke(r, "imagehlp.dll", "MakeSureDirectoryPathExists", {font});
        CHECK(o.ret == 1u);  // "x.fon" has no backslash, so nothing is created
        CHECK(guard_paths.empty() && made_paths.empty());
        const uint32_t deep = buf(r, 32);
        put_ansi(r, deep, "C:\\a\\b\\c.txt");
        o = invoke(r, "imagehlp.dll", "MakeSureDirectoryPathExists", {deep});
        CHECK(o.ret == 1u);
        CHECK(guard_paths == (std::vector<std::string>{"C:\\a", "C:\\a\\b"}));
        CHECK(made_paths == (std::vector<std::string>{"C:\\a", "C:\\a\\b"}));
        wire_file_host(r);
        put_ansi(r, deep, "C:\\a\\");
        CHECK(invoke(r, "imagehlp.dll", "MakeSureDirectoryPathExists", {deep}).ret == 1u);
        CHECK(made_paths == (std::vector<std::string>{"C:\\a"}));
        wire_file_host(r);
        guard_allow = false;
        put_ansi(r, deep, "C:\\a\\b\\c");
        o = invoke(r, "imagehlp.dll", "MakeSureDirectoryPathExists", {deep});
        CHECK(o.ret == 0u && o.err == kErrAccessDenied && made_paths.empty());
        wire_file_host(r);
        file_error = kErrAlreadyExists;
        CHECK(invoke(r, "imagehlp.dll", "MakeSureDirectoryPathExists", {deep}).ret == 1u);
        wire_file_host(r);
        file_error = kErrFileNotFound;
        o = invoke(r, "imagehlp.dll", "MakeSureDirectoryPathExists", {deep});
        CHECK(o.ret == 0u && o.err == kErrFileNotFound);
        wire_file_host(r);
        r.host.destructive_file_guard = nullptr;
        o = invoke(r, "imagehlp.dll", "MakeSureDirectoryPathExists", {deep});
        CHECK(o.ret == 0u && o.err == kErrAccessDenied && made_paths.empty());
        wire_file_host(r);
        r.host.file_call = nullptr;
        o = invoke(r, "imagehlp.dll", "MakeSureDirectoryPathExists", {deep});
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented);
        CHECK(invoke(r, "imagehlp.dll", "MakeSureDirectoryPathExists", {0u}).err == kErrInvalidParameter);

        // Traversal: ".." is resolved before the guard sees the path, so a walk out of the allowed root is refused
        const uint32_t traversal = buf(r, 128);
        wire_file_host(r);
        allowed_root = "C:\\allowed";
        put_ansi(r, traversal, "C:\\allowed\\..\\..\\outside\\file.txt");
        o = invoke(r, "imagehlp.dll", "MakeSureDirectoryPathExists", {traversal});
        CHECK(o.ret == 0u && o.err == kErrAccessDenied);
        CHECK(guard_paths == (std::vector<std::string>{"C:\\outside"}));
        CHECK(made_paths.empty());
        // A ".." that stays under the root is resolved, and only the directory under the root is created
        wire_file_host(r);
        allowed_root = "C:\\allowed";
        put_ansi(r, traversal, "C:\\allowed\\sub\\..\\file.txt");
        CHECK(invoke(r, "imagehlp.dll", "MakeSureDirectoryPathExists", {traversal}).ret == 1u);
        CHECK(guard_paths == (std::vector<std::string>{"C:\\allowed"}));
        CHECK(made_paths == (std::vector<std::string>{"C:\\allowed"}));
        // A relative path that climbs above its start is refused before the guard runs
        wire_file_host(r);
        put_ansi(r, traversal, "allowed\\..\\..\\outside");
        o = invoke(r, "imagehlp.dll", "MakeSureDirectoryPathExists", {traversal});
        CHECK(o.ret == 0u && o.err == kErrAccessDenied && guard_paths.empty() && made_paths.empty());
        wire_file_host(r);

        // imm32 has no IME state to answer from
        CHECK(invoke(r, "imm32.dll", "ImmIsUIMessageW", {0u, 0u, 0u, 0u}).ret == 0u);

        // kernel32: GetGeoInfoA answers the United States, and the spin count is the field at offset 20
        const uint32_t geo = buf(r, 16);
        o = invoke(r, "kernel32.dll", "GetGeoInfoA", {244u, 4u, geo, 64u, 0x409u});
        CHECK(o.ret == 3u && get_ansi(r, geo) == "US");
        CHECK(invoke(r, "kernel32.dll", "GetGeoInfoA", {244u, 5u, geo, 64u, 0x409u}).ret == 4u);
        CHECK(invoke(r, "kernel32.dll", "GetGeoInfoA", {244u, 1u, geo, 64u, 0x409u}).ret == 4u);
        CHECK(invoke(r, "kernel32.dll", "GetGeoInfoA", {244u, 4u, 0u, 0u, 0x409u}).ret == 3u);
        o = invoke(r, "kernel32.dll", "GetGeoInfoA", {244u, 4u, geo, 2u, 0x409u});
        CHECK(o.ret == 0u && o.err == kErrInsufficientBuffer);
        o = invoke(r, "kernel32.dll", "GetGeoInfoA", {244u, 99u, geo, 64u, 0x409u});
        CHECK(o.ret == 0u && o.err == kErrInvalidFlags);
        o = invoke(r, "kernel32.dll", "GetGeoInfoA", {1u, 4u, geo, 64u, 0x409u});
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented);
        const uint32_t cs = buf(r, 24);
        r.mem.w32(cs + 20u, 1234u);
        CHECK(invoke(r, "kernel32.dll", "SetCriticalSectionSpinCount", {cs, 77u}).ret == 1234u);
        CHECK(r.mem.r32(cs + 20u) == 77u);
        o = invoke(r, "kernel32.dll", "SetCriticalSectionSpinCount", {kUnmapped, 1u});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);
        CHECK(invoke(r, "kernel32.dll", "SetProcessWorkingSetSize", {kMinusOne, 1u, 2u}).ret == 1u);
        o = invoke(r, "kernel32.dll", "SetProcessWorkingSetSize", {0x1234u, 1u, 2u});
        CHECK(o.ret == 0u && o.err == kErrInvalidHandle);
        r.guest.process_handles.insert(0x78000001u);
        CHECK(invoke(r, "kernel32.dll", "SetProcessWorkingSetSize", {0x78000001u, 1u, 2u}).ret == 1u);

        // ole32: the output is cleared, and NULL is E_POINTER
        const uint32_t out = buf(r, 4);
        r.mem.w32(out, 0xAAu);
        CHECK(invoke(r, "ole32.dll", "CreateClassMoniker", {0u, out}).ret == kHrNotImplemented && r.mem.r32(out) == 0u);
        CHECK(invoke(r, "ole32.dll", "CreateClassMoniker", {0u, 0u}).ret == kHrPointer);
        r.mem.w32(out, 0xAAu);
        CHECK(invoke(r, "ole32.dll", "GetRunningObjectTable", {0u, out}).ret == kHrNotImplemented && r.mem.r32(out) == 0u);
        r.mem.w32(out, 0xAAu);
        CHECK(invoke(r, "ole32.dll", "GetRunningObjectTable", {1u, out}).ret == kHrUnexpected && r.mem.r32(out) == 0u);
        CHECK(invoke(r, "ole32.dll", "GetRunningObjectTable", {0u, 0u}).ret == kHrPointer);

        // oleaut32, by name and by ordinal: GetErrorInfo is S_FALSE, SetErrorInfo is S_OK, NULL SafeArrayDestroy is S_OK
        CHECK(invoke(r, "oleaut32.dll", "SafeArrayDestroy", {0u}).ret == 0u);
        CHECK(invoke(r, "oleaut32.dll", "SafeArrayDestroy", {0x55u}).ret == kHrInvalidArg);
        r.mem.w32(out, 0xAAu);
        CHECK(invoke(r, "oleaut32.dll", "GetErrorInfo", {0u, out}).ret == 1u && r.mem.r32(out) == 0u);
        CHECK(invoke(r, "oleaut32.dll", "GetErrorInfo", {0u, kUnmapped}).ret == kHrInvalidArg);
        CHECK(invoke(r, "oleaut32.dll", "SetErrorInfo", {0u, 0u}).ret == 0u);
        r.mem.w32(out, 0xAAu);
        CHECK(invoke(r, "oleaut32.dll", "CreateErrorInfo", {out}).ret == kHrNotImplemented && r.mem.r32(out) == 0u);
        CHECK(invoke(r, "oleaut32.dll", "CreateErrorInfo", {0u}).ret == kHrInvalidArg);
        // OleLoadPicture: a NULL output is E_POINTER, a writable output is cleared, and an unwritable one is left alone. Ordinal 418 is the same route.
        r.mem.w32(out, 0xAAu);
        CHECK(invoke(r, "oleaut32.dll", "OleLoadPicture", {0u, 0u, 0u, 0u, out}).ret == kHrNotImplemented);
        CHECK(r.mem.r32(out) == 0u);
        CHECK(invoke(r, "oleaut32.dll", "OleLoadPicture", {0u, 0u, 0u, 0u, 0u}).ret == kHrPointer);
        CHECK(invoke(r, "oleaut32.dll", "OleLoadPicture", {0u, 0u, 0u, 0u, kUnmapped}).ret == kHrNotImplemented);
        const std::string ole_load = r.reg.ordinals.at({std::string("oleaut32.dll"), 418u});
        CHECK(ole_load == Registry::key_sym("OleLoadPicture"));
        r.mem.w32(out, 0xAAu);
        CHECK(invoke(r, "oleaut32.dll", ole_load.c_str(), {0u, 0u, 0u, 0u, out}).ret == kHrNotImplemented);
        CHECK(r.mem.r32(out) == 0u);
        CHECK(invoke(r, "oleaut32.dll", ole_load.c_str(), {0u, 0u, 0u, 0u, 0u}).ret == kHrPointer);

        // powrprof: scheme 0 is the only scheme and is zeroed; the active scheme is set from a readable policy
        const uint32_t policy = buf(r, 144), global = buf(r, 192);
        fill(r, policy, 144, 0xAAu);
        CHECK(invoke(r, "powrprof.dll", "ReadPwrScheme", {0u, policy}).ret == 1u && all_bytes(r, policy, 144, 0u));
        o = invoke(r, "powrprof.dll", "ReadPwrScheme", {3u, policy});
        CHECK(o.ret == 0u && o.err == kErrFileNotFound);
        o = invoke(r, "powrprof.dll", "ReadPwrScheme", {0u, 0u});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);
        CHECK(invoke(r, "powrprof.dll", "SetActivePwrScheme", {3u, global, policy}).ret == 1u);
        CHECK(invoke(r, "powrprof.dll", "SetActivePwrScheme", {3u, 0u, 0u}).ret == 1u);
        o = invoke(r, "powrprof.dll", "SetActivePwrScheme", {3u, kUnmapped, 0u});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);

        // shell32: the taskbar is the bottom 40 pixels of the 1280 by 720 screen, and a short block is refused
        const uint32_t abd = buf(r, 36);
        r.mem.w32(abd, 36u);
        CHECK(invoke(r, "shell32.dll", "SHAppBarMessage", {4u, abd}).ret == 0u);
        CHECK(invoke(r, "shell32.dll", "SHAppBarMessage", {5u, abd}).ret == 1u);
        CHECK(r.mem.r32(abd + 12u) == 3u && r.mem.r32(abd + 16u) == 0u && r.mem.r32(abd + 20u) == 680u);
        CHECK(r.mem.r32(abd + 24u) == 1280u && r.mem.r32(abd + 28u) == 720u);
        CHECK(invoke(r, "shell32.dll", "SHAppBarMessage", {99u, abd}).ret == 0u);
        r.mem.w32(abd, 8u);
        o = invoke(r, "shell32.dll", "SHAppBarMessage", {5u, abd});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);
        o = invoke(r, "shell32.dll", "SHAppBarMessage", {5u, 0u});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);

        // shlwapi: PathCanonicalizeA collapses "." and ".." the way PathCanonicalizeW does
        const uint32_t src = buf(r, 320), dst = buf(r, 320);
        put_ansi(r, src, "C:\\a\\..\\b\\.\\c");
        CHECK(invoke(r, "shlwapi.dll", "PathCanonicalizeA", {dst, src}).ret == 1u && get_ansi(r, dst) == "C:\\b\\c");
        put_ansi(r, src, "C:\\..\\x");
        CHECK(invoke(r, "shlwapi.dll", "PathCanonicalizeA", {dst, src}).ret == 1u && get_ansi(r, dst) == "C:\\x");
        o = invoke(r, "shlwapi.dll", "PathCanonicalizeA", {dst, 0u});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);

        // user32: CharPrevA steps back one byte; text is measured in 8 by 16 cells with tabs
        CHECK(invoke(r, "user32.dll", "CharPrevA", {0x100u, 0x105u}).ret == 0x104u);
        CHECK(invoke(r, "user32.dll", "CharPrevA", {0x100u, 0x100u}).ret == 0x100u);
        CHECK(invoke(r, "user32.dll", "CharPrevA", {0u, 0x100u}).ret == 0u);
        o = invoke(r, "user32.dll", "DrawStateW", {0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u});
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented);
        o = invoke(r, "user32.dll", "GetMenuItemInfoW", {0x1234u, 0u, 0u, 0u});
        CHECK(o.ret == 0u && o.err == kErrMenuItemNotFound);
        const uint32_t text = buf(r, 16), stops = buf(r, 4);
        r.mem.w(text, 'a', 2u);
        r.mem.w(text + 2u, 'b', 2u);
        CHECK(invoke(r, "user32.dll", "GetTabbedTextExtentW", {0u, text, 2u, 0u, 0u}).ret == 0x00100010u);
        r.mem.w(text + 2u, 9u, 2u);
        r.mem.w(text + 4u, 'b', 2u);
        CHECK(invoke(r, "user32.dll", "GetTabbedTextExtentW", {0u, text, 3u, 0u, 0u}).ret == 0x00100048u);
        r.mem.w32(stops, 32u);
        CHECK(invoke(r, "user32.dll", "GetTabbedTextExtentW", {0u, text, 3u, 1u, stops}).ret == 0x00100028u);
        CHECK(invoke(r, "user32.dll", "GetTabbedTextExtentW", {0u, 0u, 3u, 0u, 0u}).ret == 0u);
        o = invoke(r, "user32.dll", "GetTabbedTextExtentW", {0u, text, 2u, 0x2000u, stops});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);

        // icons: GRPICONDIR entries choose the closest size; monochrome prefers one-bit entries; a bad type is refused
        const uint32_t dir = buf(r, 64), bad_type = buf(r, 64), empty = buf(r, 8);
        make_icon_dir(r, dir, 3u, 1u);
        make_icon_dir(r, bad_type, 3u, 3u);
        make_icon_dir(r, empty, 0u, 1u);
        CHECK(invoke(r, "user32.dll", "LookupIconIdFromDirectory", {dir, 1u}).ret == 7u);
        CHECK(invoke(r, "user32.dll", "LookupIconIdFromDirectoryEx", {dir, 1u, 16u, 16u, 0u}).ret == 5u);
        CHECK(invoke(r, "user32.dll", "LookupIconIdFromDirectoryEx", {dir, 1u, 32u, 32u, 0u}).ret == 7u);
        CHECK(invoke(r, "user32.dll", "LookupIconIdFromDirectoryEx", {dir, 1u, 32u, 32u, 1u}).ret == 9u);
        CHECK(invoke(r, "user32.dll", "LookupIconIdFromDirectoryEx", {dir, 1u, 0u, 0u, 0u}).ret == 7u);
        CHECK(invoke(r, "user32.dll", "LookupIconIdFromDirectoryEx", {empty, 1u, 32u, 32u, 0u}).ret == 0u);
        o = invoke(r, "user32.dll", "LookupIconIdFromDirectory", {bad_type, 1u});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);
        o = invoke(r, "user32.dll", "LookupIconIdFromDirectory", {0u, 1u});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);
        o = invoke(r, "user32.dll", "SetMenuDefaultItem", {0x1234u, 0u, 0u});
        CHECK(o.ret == 0u && o.err == kErrInvalidMenu);

        // x3daudio1_4 forwards both calls to x3daudio1_7 with the same dwords
        o = invoke(r, "x3daudio1_4.dll", "X3DAudioInitialize", {1u, 0x3f800000u, buf(r, 20)});
        CHECK(o.ret == 0x55u && calls("x3daudio1_7.dll", "X3DAudioInitialize") == 1u);
        CHECK(invoke(r, "x3daudio1_4.dll", "X3DAudioInitialize", {1u, 0x3f800000u, 0u}).ret == kHrInvalidArg);
        CHECK(invoke(r, "x3daudio1_4.dll", "X3DAudioCalculate", {1u, 2u, 3u, 4u, 5u}).ret == 0u);
        CHECK(args_of("x3daudio1_7.dll", "X3DAudioCalculate") == (std::vector<uint32_t>{1u, 2u, 3u, 4u, 5u}));
    }

    // ---- without the forward targets, the x3daudio and CreateICW names report not implemented, and nothing is touched ----
    {
        Rig r;
        register_wave13_routes(r.guest);
        const uint32_t inst = buf(r, 20);
        CHECK(invoke(r, "x3daudio1_4.dll", "X3DAudioInitialize", {1u, 0u, inst}).ret == kHrNotImplemented);
        CHECK(invoke(r, "x3daudio1_4.dll", "X3DAudioCalculate", {0u, 0u, 0u, 0u, 0u}).ret == 0u);
        CHECK(invoke(r, "gdi32.dll", "CreateICW", {0u, 0u, 0u, 0u}).err == kErrCallNotImplemented);
    }

    // ---- with register_all, ordinal 113 of wsock32 reaches the wave 6 WSACancelBlockingCall route, bound by name ----
    {
        Rig r;
        r.guest.register_all();
        register_wave13_routes(r.guest);
        const std::string name = r.reg.ordinals.at({std::string("wsock32.dll"), 113u});
        CHECK(name == Registry::key_sym("WSACancelBlockingCall"));
        CHECK(r.reg.map.count({std::string("wsock32.dll"), name}) == 1u);
        // WSACancelBlockingCall returns SOCKET_ERROR with WSAEINVAL (10022) when no blocking call is in progress.
        const Outcome o = invoke(r, "wsock32.dll", name.c_str(), {});
        CHECK(o.ret == 0xFFFFFFFFu && o.err == 10022u);
    }

    std::printf("x86-wave13-routes: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
