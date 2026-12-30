// SPDX-License-Identifier: GPL-3.0-or-later
// Offline contract test for the donor dependency routes (x86_donor_deps_routes.h). Guest::register_all()
// binds all 63 names with their slot counts and calling conventions, and calling register_donor_deps_routes() again
// changes nothing. On a blank registry register_donor_deps_routes() adds exactly 63 names, and a name bound earlier is
// kept. Each route runs with a sentinel
// just past its arguments and is checked against its result, its last error or errno, and the guest memory it writes.
// The destructive file guard is a recording stub, so no file is opened, created, moved or deleted.
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <utility>
#include <vector>
#include "../host/x86/x86_donor_deps_routes.h"
using namespace x86;

static int checks = 0, failures = 0;
#define CHECK(value) do { ++checks; if (!(value)) { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #value); } } while (0)

struct Expected { const char* dll; const char* name; unsigned argc; Conv conv; };
// Independent copy of the 62 export names, slot counts and conventions, from the Wine .spec tables.
static const Expected expected[] = {
    {"msvcrt.dll", "___lc_codepage_func", 0, Conv::Cdecl}, {"msvcrt.dll", "___lc_collate_cp_func", 0, Conv::Cdecl},
    {"msvcrt.dll", "___lc_handle_func", 0, Conv::Cdecl}, {"msvcrt.dll", "__pctype_func", 0, Conv::Cdecl},
    {"msvcrt.dll", "__uncaught_exception", 0, Conv::Cdecl}, {"msvcrt.dll", "_hypot", 4, Conv::Cdecl},
    {"msvcrt.dll", "_invalid_parameter", 5, Conv::Cdecl}, {"msvcrt.dll", "_scprintf", 1, Conv::Cdecl},
    {"msvcrt.dll", "_strtoi64", 3, Conv::Cdecl}, {"msvcrt.dll", "_strtoui64", 3, Conv::Cdecl},
    {"msvcrt.dll", "_wfsopen", 3, Conv::Cdecl}, {"msvcrt.dll", "cosh", 2, Conv::Cdecl},
    {"msvcrt.dll", "mbstowcs_s", 5, Conv::Cdecl}, {"msvcrt.dll", "sinh", 2, Conv::Cdecl},
    {"advapi32.dll", "RegDeleteTreeW", 2, Conv::Stdcall},
    {"ole32.dll", "HBITMAP_UserSize", 3, Conv::Stdcall}, {"ole32.dll", "HBITMAP_UserMarshal", 3, Conv::Stdcall},
    {"ole32.dll", "HBITMAP_UserUnmarshal", 3, Conv::Stdcall}, {"ole32.dll", "HBITMAP_UserFree", 2, Conv::Stdcall},
    {"ole32.dll", "HICON_UserSize", 3, Conv::Stdcall}, {"ole32.dll", "HICON_UserMarshal", 3, Conv::Stdcall},
    {"ole32.dll", "HICON_UserUnmarshal", 3, Conv::Stdcall}, {"ole32.dll", "HICON_UserFree", 2, Conv::Stdcall},
    {"ole32.dll", "HPALETTE_UserSize", 3, Conv::Stdcall}, {"ole32.dll", "HPALETTE_UserMarshal", 3, Conv::Stdcall},
    {"ole32.dll", "HPALETTE_UserUnmarshal", 3, Conv::Stdcall}, {"ole32.dll", "HPALETTE_UserFree", 2, Conv::Stdcall},
    {"ole32.dll", "PropVariantCopy", 2, Conv::Stdcall},
    {"oleaut32.dll", "BSTR_UserSize", 3, Conv::Stdcall}, {"oleaut32.dll", "BSTR_UserMarshal", 3, Conv::Stdcall},
    {"oleaut32.dll", "BSTR_UserUnmarshal", 3, Conv::Stdcall}, {"oleaut32.dll", "BSTR_UserFree", 2, Conv::Stdcall},
    {"oleaut32.dll", "LPSAFEARRAY_UserSize", 3, Conv::Stdcall}, {"oleaut32.dll", "LPSAFEARRAY_UserMarshal", 3, Conv::Stdcall},
    {"oleaut32.dll", "LPSAFEARRAY_UserUnmarshal", 3, Conv::Stdcall}, {"oleaut32.dll", "LPSAFEARRAY_UserFree", 2, Conv::Stdcall},
    {"oleaut32.dll", "VariantCopy", 2, Conv::Stdcall}, {"oleaut32.dll", "VariantCopyInd", 2, Conv::Stdcall},
    {"propsys.dll", "PropVariantChangeType", 4, Conv::Stdcall}, {"propsys.dll", "PropVariantCompareEx", 4, Conv::Stdcall},
    {"rpcrt4.dll", "UuidFromStringW", 2, Conv::Stdcall}, {"rpcrt4.dll", "NdrOleAllocate", 1, Conv::Stdcall},
    {"rpcrt4.dll", "NdrOleFree", 1, Conv::Stdcall}, {"rpcrt4.dll", "CStdStubBuffer_AddRef", 1, Conv::Stdcall},
    {"rpcrt4.dll", "CStdStubBuffer_Connect", 2, Conv::Stdcall}, {"rpcrt4.dll", "CStdStubBuffer_CountRefs", 1, Conv::Stdcall},
    {"rpcrt4.dll", "CStdStubBuffer_DebugServerQueryInterface", 2, Conv::Stdcall},
    {"rpcrt4.dll", "CStdStubBuffer_DebugServerRelease", 2, Conv::Stdcall}, {"rpcrt4.dll", "CStdStubBuffer_Disconnect", 1, Conv::Stdcall},
    {"rpcrt4.dll", "CStdStubBuffer_Invoke", 3, Conv::Stdcall}, {"rpcrt4.dll", "CStdStubBuffer_IsIIDSupported", 2, Conv::Stdcall},
    {"rpcrt4.dll", "CStdStubBuffer_QueryInterface", 3, Conv::Stdcall}, {"rpcrt4.dll", "IUnknown_AddRef_Proxy", 1, Conv::Stdcall},
    {"rpcrt4.dll", "IUnknown_QueryInterface_Proxy", 3, Conv::Stdcall}, {"rpcrt4.dll", "IUnknown_Release_Proxy", 1, Conv::Stdcall},
    {"rpcrt4.dll", "NdrCStdStubBuffer2_Release", 2, Conv::Stdcall}, {"rpcrt4.dll", "NdrCStdStubBuffer_Release", 2, Conv::Stdcall},
    {"rpcrt4.dll", "NdrDllCanUnloadNow", 1, Conv::Stdcall}, {"rpcrt4.dll", "NdrDllGetClassObject", 6, Conv::Stdcall},
    {"rpcrt4.dll", "NdrStubCall2", 4, Conv::Stdcall}, {"rpcrt4.dll", "NdrStubForwardingFunction", 4, Conv::Stdcall},
    {"shlwapi.dll", "SHStrDupW", 2, Conv::Stdcall}, {"shlwapi.dll", "SHCreateStreamOnFileW", 3, Conv::Stdcall},
};
static_assert(sizeof expected / sizeof expected[0] == 63, "63 donor dependency exports in 7 DLLs");

constexpr uint32_t kStack = 0x2f000u;
constexpr uint32_t kSentinel = 0xdeadbeefu;
constexpr uint32_t kErrnoEnoent = 2u, kErrnoEacces = 13u, kErrnoEinval = 22u, kErrnoErange = 34u;
constexpr uint32_t kErrAccessDenied = 5u, kErrFileNotFound = 2u, kErrInvalidParameter = 87u, kErrInvalidHandle = 6u;
constexpr uint32_t kHrInvalidArg = 0x80070057u, kHrNotImpl = 0x80004001u, kHrNoInterface = 0x80004002u;
constexpr uint32_t kHrOverflow = 0x8002000Au, kHrBadVarType = 0x80020008u, kHrAccessDenied = 0x80070005u;
constexpr uint32_t kHrClassNotAvailable = 0x80040111u, kRpcInvalidStringUuid = 1705u, kStrunctate = 80u;
constexpr uint32_t kTruncate = 0xFFFFFFFFu;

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

// The shipping order: Guest::register_all() first, then the donor routes.
static void setup(Rig& r) {
    r.guest.register_all();
    register_donor_deps_routes(r.guest);
}

// Records each destructive-guard call and answers with guard_allow.
static int guard_calls = 0;
static bool guard_allow = false;
static std::string guard_op;
static std::u16string guard_path;
static bool recording_guard(const char* op, const std::u16string& path) {
    ++guard_calls;
    guard_op = op;
    guard_path = path;
    return guard_allow;
}

struct Outcome { uint32_t ret; uint32_t err; uint32_t edx; };

// Calls dll!name with the dwords in args. The dword just past the arguments must survive the call.
static Outcome invoke(Rig& r, const char* dll, const char* name, const std::vector<uint32_t>& args) {
    auto it = r.reg.map.find({std::string(dll), Registry::key_sym(name)});
    CHECK(it != r.reg.map.end());
    if (it == r.reg.map.end()) return Outcome{0u, 0u, 0u};
    const uint32_t esp = r.cpu.reg[ESP];
    for (uint32_t i = 0; i < args.size(); ++i) r.mem.w32(esp + 4u + 4u * i, args[i]);
    const uint32_t sentinel_at = esp + 4u + 4u * uint32_t(args.size());
    r.mem.w32(sentinel_at, kSentinel);
    r.mem.w32(r.cpu.fs_base + 0x34u, 0u);
    r.cpu.reg[EDX] = 0u;
    const uint32_t ret = it->second.fn(r.cpu);
    CHECK(r.mem.r32(sentinel_at) == kSentinel);
    return Outcome{ret, r.mem.r32(r.cpu.fs_base + 0x34u), r.cpu.reg[EDX]};
}

static uint32_t alloc_zero(Rig& r, uint32_t bytes) {
    const uint32_t p = r.guest.heap.alloc(bytes);
    r.mem.write_bytes(p, std::vector<uint8_t>(bytes, 0u).data(), bytes);
    return p;
}

static uint32_t put_ansi(Rig& r, const char* s) {
    const uint32_t n = uint32_t(std::strlen(s)) + 1u;
    const uint32_t p = r.guest.heap.alloc(n);
    r.mem.write_bytes(p, s, n);
    return p;
}

static uint32_t put_wide(Rig& r, const std::u16string& s) {
    const uint32_t p = r.guest.heap.alloc(uint32_t(s.size() + 1) * 2u);
    for (size_t i = 0; i <= s.size(); ++i) r.mem.w(p + uint32_t(i) * 2u, i < s.size() ? uint32_t(s[i]) : 0u, 2);
    return p;
}

static std::u16string get_wide(Rig& r, uint32_t p) {
    std::u16string s;
    for (uint32_t i = 0;; ++i) {
        const uint32_t unit = r.mem.r(p + 2u * i, 2);
        if (!unit) break;
        s.push_back(char16_t(unit));
    }
    return s;
}

// The dwords of doubles, low dword first, as the x86 stack carries them.
static std::vector<uint32_t> dwords(const std::vector<double>& values) {
    std::vector<uint32_t> out;
    for (double d : values) {
        uint64_t bits = 0;
        std::memcpy(&bits, &d, sizeof bits);
        out.push_back(uint32_t(bits));
        out.push_back(uint32_t(bits >> 32));
    }
    return out;
}

static double read_double_at(Rig& r, uint32_t p) {
    const uint64_t bits = uint64_t(r.mem.r32(p)) | (uint64_t(r.mem.r32(p + 4)) << 32);
    double d = 0.0;
    std::memcpy(&d, &bits, sizeof d);
    return d;
}

static void write_variant_i4(Rig& r, uint32_t p, uint32_t value) {
    r.mem.w(p, 3u, 2);
    r.mem.w32(p + 8, value);
}

// Writes a VT_BYREF | base value at p that points at target.
static void put_byref(Rig& r, uint32_t p, uint32_t vt, uint32_t target) {
    r.mem.w(p, vt, 2);
    r.mem.w32(p + 8, target);
}

// A BSTR block with its byte-length prefix and terminating NUL, returned as the BSTR pointer.
static uint32_t put_bstr(Rig& r, const std::u16string& s) {
    const uint32_t block = r.guest.heap.alloc(uint32_t(s.size() * 2u) + 6u);
    r.mem.w32(block, uint32_t(s.size() * 2u));
    for (size_t i = 0; i <= s.size(); ++i) r.mem.w(block + 4u + 2u * uint32_t(i), i < s.size() ? uint32_t(s[i]) : 0u, 2);
    return block + 4u;
}

static void fill16(Rig& r, uint32_t p, uint8_t b) {
    r.mem.write_bytes(p, std::vector<uint8_t>(16, b).data(), 16);
}

static bool is_filled16(Rig& r, uint32_t p, uint8_t b) {
    for (uint32_t i = 0; i < 16; ++i)
        if (r.mem.r8(p + i) != b) return false;
    return true;
}

// A chain of len VT_BYREF | VT_VARIANT nodes ending at an I4 holding 99. Returns the first node.
static uint32_t build_variant_chain(Rig& r, uint32_t len) {
    uint32_t next = alloc_zero(r, 16);
    write_variant_i4(r, next, 99u);
    for (uint32_t i = 1; i < len; ++i) {
        const uint32_t node = alloc_zero(r, 16);
        put_byref(r, node, 0x400Cu, next);
        next = node;
    }
    return next;
}

static void check_collisions_and_bindings() {
    // Guest::register_all() binds all 63 donor routes, and a second call adds nothing.
    Rig r;
    r.guest.register_all();
    const size_t before = r.reg.map.size();
    const size_t data_before = r.reg.data.size();
    for (const Expected& e : expected) {
        auto it = r.reg.map.find({std::string(e.dll), Registry::key_sym(e.name)});
        CHECK(it != r.reg.map.end());
        if (it != r.reg.map.end()) {
            CHECK(it->second.argc == e.argc);
            CHECK(it->second.conv == e.conv);
        }
    }
    register_donor_deps_routes(r.guest);
    CHECK(r.reg.map.size() == before);
    CHECK(r.reg.data.size() == data_before);

    // A blank registry gets exactly the 63 names and zero data entries, and a second call adds nothing.
    Rig blank;
    register_donor_deps_routes(blank.guest);
    CHECK(blank.reg.map.size() == 63u);
    CHECK(blank.reg.data.empty());
    register_donor_deps_routes(blank.guest);
    CHECK(blank.reg.map.size() == 63u);

    // A name bound before the donor routes is kept.
    Rig kept;
    kept.reg.add("advapi32.dll", "RegDeleteTreeW", Conv::Stdcall, 2, [](Cpu&) -> uint32_t { return 0x1234u; });
    register_donor_deps_routes(kept.guest);
    CHECK(kept.reg.map.size() == 63u);
    CHECK(invoke(kept, "advapi32.dll", "RegDeleteTreeW", {1u, 0u}).ret == 0x1234u);
}

static void check_msvcrt_basics() {
    Rig r;
    setup(r);
    CHECK(invoke(r, "msvcrt.dll", "___lc_codepage_func", {}).ret == 0u);
    CHECK(invoke(r, "msvcrt.dll", "___lc_collate_cp_func", {}).ret == 0u);
    CHECK(invoke(r, "msvcrt.dll", "__uncaught_exception", {}).ret == 0u);

    // The LCID table is allocated once and holds 24 zero bytes.
    const uint32_t lc = invoke(r, "msvcrt.dll", "___lc_handle_func", {}).ret;
    CHECK(lc != 0u);
    CHECK(invoke(r, "msvcrt.dll", "___lc_handle_func", {}).ret == lc);
    CHECK(r.mem.r32(lc) == 0u && r.mem.r32(lc + 20u) == 0u);

    // __pctype_func reuses the table msvcrt already publishes through the _pctype data export.
    const uint32_t pc = invoke(r, "msvcrt.dll", "__pctype_func", {}).ret;
    CHECK(pc != 0u);
    CHECK(invoke(r, "msvcrt.dll", "__pctype_func", {}).ret == pc);
    const auto slot = r.reg.data.find({std::string("msvcrt.dll"), std::string("_pctype")});
    if (slot != r.reg.data.end()) CHECK(pc == r.mem.r32(slot->second));
    CHECK(r.mem.r(pc - 2u, 2) == 0u);                    // pctype[-1] is the EOF entry
    CHECK(r.mem.r(pc + 2u * 'A', 2) == 0x181u);          // upper | alpha | hex
    CHECK(r.mem.r(pc + 2u * ' ', 2) == 0x48u);           // space | blank
    CHECK(r.mem.r(pc + 2u * '5', 2) == 0x84u);           // digit | hex
    CHECK(r.mem.r(pc + 2u * '!', 2) == 0x10u);           // punct
    CHECK(r.mem.r(pc + 2u * 0x80u, 2) == 0u);            // unclassified high byte

    // Without the _pctype export the table is built here, with the same contents.
    Rig lazy;
    setup(lazy);
    const std::pair<std::string, std::string> key{"msvcrt.dll", "_pctype"};
    lazy.reg.data.erase(key);
    const uint32_t built = invoke(lazy, "msvcrt.dll", "__pctype_func", {}).ret;
    CHECK(built != 0u);
    CHECK(lazy.mem.r(built - 2u, 2) == 0u);
    CHECK(lazy.mem.r(built + 2u * 'z', 2) == 0x102u);    // lower | alpha
    CHECK(lazy.mem.r(built + 2u * 'f', 2) == 0x182u);    // lower | alpha | hex
    CHECK(lazy.mem.r(built + 2u * '5', 2) == 0x84u);     // digit | hex, no alpha
}

static void check_msvcrt_math_and_text() {
    Rig r;
    setup(r);
    CHECK(invoke(r, "msvcrt.dll", "_hypot", dwords({3.0, 4.0})).ret == 0u);
    CHECK(std::fabs(double(r.cpu.fpu.get(0)) - 5.0) < 1e-12);
    CHECK(invoke(r, "msvcrt.dll", "cosh", dwords({0.0})).ret == 0u);
    CHECK(std::fabs(double(r.cpu.fpu.get(0)) - 1.0) < 1e-12);
    CHECK(invoke(r, "msvcrt.dll", "sinh", dwords({1.0})).ret == 0u);
    CHECK(std::fabs(double(r.cpu.fpu.get(0)) - 1.1752011936438014) < 1e-12);

    const Outcome bad = invoke(r, "msvcrt.dll", "_invalid_parameter", {0u, 0u, 0u, 0u, 0u});
    CHECK(bad.ret == 0u);
    CHECK(r.mem.r32(r.guest.errno_ptr) == kErrnoEinval);
    CHECK(bad.err == kErrInvalidParameter);

    // Varargs start at argument 1 and run past the declared argc, so the format and its values are passed as a list.
    const uint32_t fmt = put_ansi(r, "%d-%s-%5.2f");
    const uint32_t word = put_ansi(r, "ab");
    std::vector<uint32_t> args = {fmt, 42u, word};
    const std::vector<uint32_t> pi = dwords({3.14159});
    args.insert(args.end(), pi.begin(), pi.end());
    CHECK(invoke(r, "msvcrt.dll", "_scprintf", args).ret == 11u);  // "42-ab- 3.14"
    CHECK(invoke(r, "msvcrt.dll", "_scprintf", {put_ansi(r, "%I64d"), 0u, 0x100u}).ret == 13u);  // 2^40
    const Outcome null_fmt = invoke(r, "msvcrt.dll", "_scprintf", {0u});
    CHECK(null_fmt.ret == 0xFFFFFFFFu);
    CHECK(r.mem.r32(r.guest.errno_ptr) == kErrnoEinval);

    // _strtoi64: leading white space, sign, 0x prefix in base 0, endptr at the first unparsed byte.
    const uint32_t text = put_ansi(r, "  -0x1F rest");
    const uint32_t endp = alloc_zero(r, 4);
    const Outcome neg = invoke(r, "msvcrt.dll", "_strtoi64", {text, endp, 0u});
    CHECK(neg.ret == 0xFFFFFFE1u && neg.edx == 0xFFFFFFFFu);  // -31
    CHECK(r.mem.r32(endp) == text + 7u);
    const Outcome big = invoke(r, "msvcrt.dll", "_strtoi64", {put_ansi(r, "99999999999999999999"), 0u, 10u});
    CHECK(big.ret == 0xFFFFFFFFu && big.edx == 0x7FFFFFFFu);  // INT64_MAX
    CHECK(r.mem.r32(r.guest.errno_ptr) == kErrnoErange);
    const Outcome small = invoke(r, "msvcrt.dll", "_strtoi64", {put_ansi(r, "-99999999999999999999"), 0u, 10u});
    CHECK(small.ret == 0u && small.edx == 0x80000000u);  // INT64_MIN
    const Outcome badbase = invoke(r, "msvcrt.dll", "_strtoi64", {text, endp, 1u});
    CHECK(badbase.ret == 0u && badbase.edx == 0u);
    CHECK(r.mem.r32(r.guest.errno_ptr) == kErrnoEinval);
    CHECK(r.mem.r32(endp) == text);
    const Outcome none = invoke(r, "msvcrt.dll", "_strtoi64", {put_ansi(r, "   "), endp, 10u});
    CHECK(none.ret == 0u && none.edx == 0u);

    // _strtoui64: a negative value wraps modulo 2^64, and overflow clamps to UINT64_MAX.
    const Outcome wrap = invoke(r, "msvcrt.dll", "_strtoui64", {put_ansi(r, "-1"), 0u, 10u});
    CHECK(wrap.ret == 0xFFFFFFFFu && wrap.edx == 0xFFFFFFFFu);
    const Outcome umax = invoke(r, "msvcrt.dll", "_strtoui64", {put_ansi(r, "18446744073709551616"), 0u, 10u});
    CHECK(umax.ret == 0xFFFFFFFFu && umax.edx == 0xFFFFFFFFu);
    CHECK(r.mem.r32(r.guest.errno_ptr) == kErrnoErange);
    const uint32_t hex = put_ansi(r, "0x10");
    const Outcome hexed = invoke(r, "msvcrt.dll", "_strtoui64", {hex, endp, 16u});
    CHECK(hexed.ret == 16u && hexed.edx == 0u);
    CHECK(r.mem.r32(endp) == hex + 4u);
}

static void check_msvcrt_files_and_mbs() {
    Rig r;
    setup(r);
    r.host.destructive_file_guard = recording_guard;

    // _wfsopen: a missing name or mode is EINVAL; read modes are ENOENT; write modes ask the guard first.
    const uint32_t name = put_wide(r, u"C:/a/../b.txt");
    const Outcome no_name = invoke(r, "msvcrt.dll", "_wfsopen", {0u, put_wide(r, u"w"), 0u});
    CHECK(no_name.ret == 0u && r.mem.r32(r.guest.errno_ptr) == kErrnoEinval);
    const Outcome read_only = invoke(r, "msvcrt.dll", "_wfsopen", {name, put_wide(r, u"r"), 0u});
    CHECK(read_only.ret == 0u && read_only.err == kErrFileNotFound);
    CHECK(r.mem.r32(r.guest.errno_ptr) == kErrnoEnoent);
    CHECK(guard_calls == 0);
    guard_allow = false;
    const Outcome denied = invoke(r, "msvcrt.dll", "_wfsopen", {name, put_wide(r, u"w"), 0u});
    CHECK(denied.ret == 0u && denied.err == kErrAccessDenied);
    CHECK(r.mem.r32(r.guest.errno_ptr) == kErrnoEacces);
    CHECK(guard_calls == 1 && guard_op == "_wfsopen");
    CHECK(guard_path == std::u16string(u"C:\\b.txt"));  // canonicalized before the guard sees it
    guard_allow = true;
    const Outcome allowed = invoke(r, "msvcrt.dll", "_wfsopen", {name, put_wide(r, u"a+"), 0u});
    CHECK(allowed.ret == 0u && allowed.err == kErrFileNotFound);  // no FILE layer: still ENOENT
    CHECK(guard_calls == 2);

    // A leading .. on a relative name is kept, so the guard sees the climb; a .. after a segment still resolves.
    guard_allow = false;
    CHECK(invoke(r, "msvcrt.dll", "_wfsopen", {put_wide(r, u"..\\..\\secret.txt"), put_wide(r, u"w"), 0u}).err == kErrAccessDenied);
    CHECK(guard_path == std::u16string(u"..\\..\\secret.txt"));
    CHECK(invoke(r, "msvcrt.dll", "_wfsopen", {put_wide(r, u"a/../../b.txt"), put_wide(r, u"w"), 0u}).err == kErrAccessDenied);
    CHECK(guard_path == std::u16string(u"..\\b.txt"));
    CHECK(guard_calls == 4);

    // mbstowcs_s: args are (pRet, dst, sizeInWords, src, count).
    const uint32_t ret = alloc_zero(r, 4);
    const uint32_t dst = alloc_zero(r, 32);
    const uint32_t abc = put_ansi(r, "abc");
    CHECK(invoke(r, "msvcrt.dll", "mbstowcs_s", {ret, 0u, 0u, abc, 8u}).ret == 0u);
    CHECK(r.mem.r32(ret) == 4u);  // size query: three characters and the terminator
    CHECK(invoke(r, "msvcrt.dll", "mbstowcs_s", {ret, dst, 8u, abc, 8u}).ret == 0u);
    CHECK(r.mem.r32(ret) == 4u && get_wide(r, dst) == u"abc");
    const Outcome overflow = invoke(r, "msvcrt.dll", "mbstowcs_s", {ret, dst, 2u, abc, 8u});
    CHECK(overflow.ret == kErrnoErange && r.mem.r32(ret) == 0u && r.mem.r(dst, 2) == 0u);
    const Outcome trunc = invoke(r, "msvcrt.dll", "mbstowcs_s", {ret, dst, 3u, put_ansi(r, "abcdef"), kTruncate});
    CHECK(trunc.ret == kStrunctate && r.mem.r32(ret) == 3u && get_wide(r, dst) == u"ab");
    // Without _TRUNCATE a source longer than count converts count characters and a terminator when they fit.
    CHECK(invoke(r, "msvcrt.dll", "mbstowcs_s", {ret, dst, 4u, put_ansi(r, "abcdef"), 3u}).ret == 0u);
    CHECK(r.mem.r32(ret) == 4u && get_wide(r, dst) == u"abc");
    // sizeInWords <= count cannot hold count characters and the terminator: ERANGE, dst[0] zeroed.
    CHECK(invoke(r, "msvcrt.dll", "mbstowcs_s", {ret, dst, 3u, put_ansi(r, "abcdef"), 3u}).ret == kErrnoErange);
    CHECK(r.mem.r32(ret) == 0u && r.mem.r(dst, 2) == 0u);
    CHECK(invoke(r, "msvcrt.dll", "mbstowcs_s", {ret, dst, 8u, 0u, 8u}).ret == kErrnoEinval);
    CHECK(r.mem.r32(ret) == 0u);
    CHECK(invoke(r, "msvcrt.dll", "mbstowcs_s", {ret, dst, 0u, abc, 8u}).ret == kErrnoEinval);
    CHECK(invoke(r, "msvcrt.dll", "mbstowcs_s", {0u, dst, 8u, abc, 8u}).ret == kErrnoEinval);
}

static void check_fail_closed_and_rpc_ole() {
    Rig r;
    setup(r);
    CHECK(invoke(r, "advapi32.dll", "RegDeleteTreeW", {0u, 0u}).ret == kErrInvalidHandle);
    CHECK(invoke(r, "advapi32.dll", "RegDeleteTreeW", {1u, 0u}).ret == kErrAccessDenied);

    CHECK(invoke(r, "ole32.dll", "HBITMAP_UserSize", {0u, 100u, 0u}).ret == 100u);
    CHECK(invoke(r, "ole32.dll", "HICON_UserMarshal", {0u, 77u, 0u}).ret == 77u);
    CHECK(invoke(r, "oleaut32.dll", "BSTR_UserUnmarshal", {0u, 55u, 0u}).ret == 55u);
    CHECK(invoke(r, "oleaut32.dll", "LPSAFEARRAY_UserFree", {0u, 0u}).ret == 0u);

    // PropVariantCopy: scalars copy, LPWSTR duplicates, BSTR and unknown types are refused and the dest is zeroed.
    const uint32_t src = alloc_zero(r, 16), dst = alloc_zero(r, 16);
    write_variant_i4(r, src, 42u);
    CHECK(invoke(r, "ole32.dll", "PropVariantCopy", {dst, src}).ret == 0u);
    CHECK(r.mem.r(dst, 2) == 3u && r.mem.r32(dst + 8) == 42u);
    r.mem.w(src, 31u, 2);
    r.mem.w32(src + 8, put_wide(r, u"hi"));
    CHECK(invoke(r, "ole32.dll", "PropVariantCopy", {dst, src}).ret == 0u);
    CHECK(r.mem.r32(dst + 8) != r.mem.r32(src + 8) && get_wide(r, r.mem.r32(dst + 8)) == u"hi");
    r.mem.w(src, 8u, 2);
    CHECK(invoke(r, "ole32.dll", "PropVariantCopy", {dst, src}).ret == kHrNotImpl && r.mem.r(dst, 2) == 0u);
    r.mem.w(src, 15u, 2);
    CHECK(invoke(r, "ole32.dll", "PropVariantCopy", {dst, src}).ret == kHrBadVarType);
    CHECK(invoke(r, "ole32.dll", "PropVariantCopy", {0u, src}).ret == kHrInvalidArg);

    // VariantCopy: equal pointers succeed, scalars copy, BSTR duplicates with its length prefix, others are refused.
    write_variant_i4(r, src, 9u);
    CHECK(invoke(r, "oleaut32.dll", "VariantCopy", {src, src}).ret == 0u);
    CHECK(invoke(r, "oleaut32.dll", "VariantCopy", {dst, src}).ret == 0u && r.mem.r32(dst + 8) == 9u);
    const uint32_t bstr_block = alloc_zero(r, 10);
    r.mem.w32(bstr_block, 4u);
    r.mem.w(bstr_block + 4u, 'x', 2);
    r.mem.w(bstr_block + 6u, 'y', 2);
    r.mem.w(src, 8u, 2);
    r.mem.w32(src + 8, bstr_block + 4u);
    CHECK(invoke(r, "oleaut32.dll", "VariantCopy", {dst, src}).ret == 0u);
    const uint32_t copied = r.mem.r32(dst + 8);
    CHECK(copied != bstr_block + 4u && r.mem.r32(copied - 4u) == 4u && get_wide(r, copied) == u"xy");
    r.mem.w(src, 31u, 2);
    CHECK(invoke(r, "oleaut32.dll", "VariantCopy", {dst, src}).ret == kHrNotImpl);
    r.mem.w(src, 64u, 2);
    CHECK(invoke(r, "oleaut32.dll", "VariantCopy", {dst, src}).ret == kHrNotImpl);
    CHECK(invoke(r, "oleaut32.dll", "VariantCopy", {0u, src}).ret == kHrInvalidArg);
}

static void check_variant_copy_ind() {
    Rig r;
    setup(r);
    CHECK(r.reg.ordinals.at({"oleaut32.dll", 11}) == Registry::key_sym("VariantCopyInd"));
    Rig kept;
    kept.reg.add_ordinal("oleaut32.dll", 11, "SomethingElse");
    register_donor_deps_routes(kept.guest);
    CHECK(kept.reg.ordinals.at({"oleaut32.dll", 11}) == Registry::key_sym("SomethingElse"));

    const uint32_t dst = alloc_zero(r, 16), src = alloc_zero(r, 16), pointee = alloc_zero(r, 16);
    const auto ind = [&r](uint32_t d, uint32_t s) { return invoke(r, "oleaut32.dll", "VariantCopyInd", {d, s}).ret; };

    // Not by reference: a scalar copies, equal pointers succeed in place, and a BSTR is duplicated.
    write_variant_i4(r, src, 9u);
    CHECK(ind(dst, src) == 0u && r.mem.r(dst, 2) == 3u && r.mem.r32(dst + 8) == 9u);
    CHECK(ind(src, src) == 0u && r.mem.r(src, 2) == 3u && r.mem.r32(src + 8) == 9u);
    const uint32_t bstr = put_bstr(r, u"xy");
    r.mem.w(src, 8u, 2);
    r.mem.w32(src + 8, bstr);
    CHECK(ind(dst, src) == 0u && r.mem.r(dst, 2) == 8u && r.mem.r32(dst + 8) != bstr);
    CHECK(get_wide(r, r.mem.r32(dst + 8)) == u"xy");
    CHECK(ind(0u, src) == kHrInvalidArg && ind(dst, 0u) == kHrInvalidArg && ind(dst, 0x40000000u) == kHrInvalidArg);

    // VT_BYREF scalars copy their value, clear the rest of dst, and work in place.
    r.mem.w32(pointee, 0x12345678u);
    put_byref(r, src, 0x4003u, pointee);
    fill16(r, dst, 0xAAu);
    CHECK(ind(dst, src) == 0u && r.mem.r(dst, 2) == 3u && r.mem.r32(dst + 8) == 0x12345678u);
    CHECK(r.mem.r(dst + 2, 2) == 0u && r.mem.r32(dst + 4) == 0u && r.mem.r32(dst + 12) == 0u);
    r.mem.w(pointee, 0xFFFEu, 2);
    put_byref(r, src, 0x4002u, pointee);
    CHECK(ind(dst, src) == 0u && r.mem.r(dst, 2) == 2u && r.mem.r32(dst + 8) == 0xFFFEu && r.mem.r32(dst + 12) == 0u);
    r.mem.w(pointee, 0xFFFFu, 2);
    put_byref(r, src, 0x400Bu, pointee);
    CHECK(ind(dst, src) == 0u && r.mem.r(dst, 2) == 11u && r.mem.r32(dst + 8) == 0xFFFFu);
    r.mem.w(pointee, 0xABu, 1);
    put_byref(r, src, 0x4011u, pointee);
    CHECK(ind(dst, src) == 0u && r.mem.r(dst, 2) == 17u && r.mem.r32(dst + 8) == 0xABu);
    r.mem.w32(pointee, 0u);
    r.mem.w32(pointee + 4, 0x3FF80000u);
    put_byref(r, src, 0x4005u, pointee);
    CHECK(ind(dst, src) == 0u && r.mem.r(dst, 2) == 5u && read_double_at(r, dst + 8) == 1.5);
    r.mem.w32(pointee, 77u);
    put_byref(r, src, 0x4003u, pointee);
    CHECK(ind(src, src) == 0u && r.mem.r(src, 2) == 3u && r.mem.r32(src + 8) == 77u);
    put_byref(r, src, 0x4003u, 0u);
    fill16(r, dst, 0xAAu);
    CHECK(ind(dst, src) == kHrInvalidArg && is_filled16(r, dst, 0xAAu));
    put_byref(r, src, 0x4003u, 0x40000000u);
    CHECK(ind(dst, src) == kHrInvalidArg && is_filled16(r, dst, 0xAAu));

    // VT_BYREF | VT_BSTR copies the string, and a null BSTR copies as null.
    const uint32_t stored = put_bstr(r, u"xy");
    r.mem.w32(pointee, stored);
    put_byref(r, src, 0x4008u, pointee);
    fill16(r, dst, 0xAAu);
    CHECK(ind(dst, src) == 0u && r.mem.r(dst, 2) == 8u && r.mem.r32(dst + 8) != stored);
    CHECK(get_wide(r, r.mem.r32(dst + 8)) == u"xy" && r.mem.r32(r.mem.r32(dst + 8) - 4u) == 4u);
    r.mem.w32(pointee, stored);
    CHECK(ind(src, src) == 0u && r.mem.r(src, 2) == 8u && get_wide(r, r.mem.r32(src + 8)) == u"xy");
    r.mem.w32(pointee, 0u);
    put_byref(r, src, 0x4008u, pointee);
    CHECK(ind(dst, src) == 0u && r.mem.r(dst, 2) == 8u && r.mem.r32(dst + 8) == 0u);
    r.mem.w32(pointee, 0x40000000u);
    put_byref(r, src, 0x4008u, pointee);
    fill16(r, dst, 0xAAu);
    CHECK(ind(dst, src) == kHrInvalidArg && is_filled16(r, dst, 0xAAu));

    // VT_BYREF | VT_VARIANT follows the chain to the VARIANT it names.
    const uint32_t target = alloc_zero(r, 16);
    write_variant_i4(r, target, 7u);
    put_byref(r, src, 0x400Cu, target);
    fill16(r, dst, 0xAAu);
    CHECK(ind(dst, src) == 0u && r.mem.r(dst, 2) == 3u && r.mem.r32(dst + 8) == 7u);
    const uint32_t hop = alloc_zero(r, 16);
    put_byref(r, hop, 0x400Cu, target);
    put_byref(r, src, 0x400Cu, hop);
    CHECK(ind(dst, src) == 0u && r.mem.r(dst, 2) == 3u && r.mem.r32(dst + 8) == 7u);
    r.mem.w32(pointee, 42u);
    put_byref(r, hop, 0x4003u, pointee);
    put_byref(r, src, 0x400Cu, hop);
    CHECK(ind(dst, src) == 0u && r.mem.r(dst, 2) == 3u && r.mem.r32(dst + 8) == 42u);
    put_byref(r, src, 0x400Cu, target);
    CHECK(ind(src, src) == 0u && r.mem.r(src, 2) == 3u && r.mem.r32(src + 8) == 7u);
    put_byref(r, src, 0x400Cu, build_variant_chain(r, 8));
    CHECK(ind(dst, src) == 0u && r.mem.r(dst, 2) == 3u && r.mem.r32(dst + 8) == 99u);
    put_byref(r, src, 0x400Cu, build_variant_chain(r, 9));
    fill16(r, dst, 0xAAu);
    CHECK(ind(dst, src) == kHrInvalidArg && is_filled16(r, dst, 0xAAu));
    put_byref(r, src, 0x400Cu, src);
    CHECK(ind(dst, src) == kHrInvalidArg && is_filled16(r, dst, 0xAAu));
    CHECK(ind(src, src) == kHrInvalidArg && r.mem.r(src, 2) == 0x400Cu && r.mem.r32(src + 8) == src);
    const uint32_t dangling = alloc_zero(r, 16);
    put_byref(r, dangling, 0x400Cu, 0u);
    put_byref(r, src, 0x400Cu, dangling);
    CHECK(ind(dst, src) == kHrInvalidArg);
    put_byref(r, dangling, 0x4009u, pointee);
    fill16(r, dst, 0xAAu);
    CHECK(ind(dst, src) == kHrNotImpl && is_filled16(r, dst, 0xAAu));

    // VT_BYREF | VT_DISPATCH and VT_BYREF | VT_ARRAY are not copied: E_NOTIMPL and dst is untouched.
    put_byref(r, src, 0x4009u, pointee);
    fill16(r, dst, 0xAAu);
    CHECK(ind(dst, src) == kHrNotImpl && is_filled16(r, dst, 0xAAu));
    put_byref(r, src, 0x6003u, pointee);
    CHECK(ind(dst, src) == kHrNotImpl && is_filled16(r, dst, 0xAAu));
}

static void check_propsys() {
    Rig r;
    setup(r);
    const uint32_t src = alloc_zero(r, 16), dst = alloc_zero(r, 16);
    write_variant_i4(r, src, 42u);
    CHECK(invoke(r, "propsys.dll", "PropVariantChangeType", {dst, src, 0u, 5u}).ret == 0u);
    CHECK(r.mem.r(dst, 2) == 5u && read_double_at(r, dst + 8) == 42.0);

    write_variant_i4(r, src, 42u);
    r.mem.w(src, 5u, 2);
    r.mem.w32(src + 8, 0u);
    r.mem.w32(src + 12, 0u);
    const std::vector<uint32_t> two_half = dwords({2.5});
    r.mem.w32(src + 8, two_half[0]);
    r.mem.w32(src + 12, two_half[1]);
    CHECK(invoke(r, "propsys.dll", "PropVariantChangeType", {dst, src, 0u, 3u}).ret == 0u);
    CHECK(r.mem.r(dst, 2) == 3u && r.mem.r32(dst + 8) == 3u);  // 2.5 rounds to 3

    write_variant_i4(r, src, 100000u);
    CHECK(invoke(r, "propsys.dll", "PropVariantChangeType", {dst, src, 0u, 2u}).ret == kHrOverflow);
    CHECK(r.mem.r(dst, 2) == 0u);

    r.mem.w(src, 0u, 2);
    CHECK(invoke(r, "propsys.dll", "PropVariantChangeType", {dst, src, 0u, 3u}).ret == 0u);
    CHECK(r.mem.r(dst, 2) == 3u && r.mem.r32(dst + 8) == 0u);

    r.mem.w(src, 8u, 2);
    CHECK(invoke(r, "propsys.dll", "PropVariantChangeType", {dst, src, 0u, 3u}).ret == kHrNotImpl);
    CHECK(invoke(r, "propsys.dll", "PropVariantChangeType", {0u, src, 0u, 3u}).ret == kHrInvalidArg);

    // PropVariantCompareEx: -1, 0 or 1, and 0 for a pointer that is not there.
    const uint32_t one = alloc_zero(r, 16), two = alloc_zero(r, 16);
    write_variant_i4(r, one, 1u);
    write_variant_i4(r, two, 2u);
    CHECK(invoke(r, "propsys.dll", "PropVariantCompareEx", {one, two, 0u, 0u}).ret == 0xFFFFFFFFu);
    CHECK(invoke(r, "propsys.dll", "PropVariantCompareEx", {two, two, 0u, 0u}).ret == 0u);
    r.mem.w(one, 31u, 2);
    r.mem.w32(one + 8, put_wide(r, u"b"));
    r.mem.w(two, 31u, 2);
    r.mem.w32(two + 8, put_wide(r, u"a"));
    CHECK(invoke(r, "propsys.dll", "PropVariantCompareEx", {one, two, 0u, 0u}).ret == 1u);
    CHECK(invoke(r, "propsys.dll", "PropVariantCompareEx", {0u, two, 0u, 0u}).ret == 0u);
}

static void check_rpc_and_shlwapi() {
    Rig r;
    setup(r);
    // UuidFromStringW: the GUID's Data1 to Data3 are little-endian, Data4 is as written.
    const uint32_t out = alloc_zero(r, 16);
    CHECK(invoke(r, "rpcrt4.dll", "UuidFromStringW", {put_wide(r, u"6ba7b810-9dad-11d1-80b4-00c04fd430c8"), out}).ret == 0u);
    const uint8_t want[16] = {0x10, 0xb8, 0xa7, 0x6b, 0xad, 0x9d, 0xd1, 0x11, 0x80, 0xb4, 0x00, 0xc0, 0x4f, 0xd4, 0x30, 0xc8};
    bool same = true;
    for (uint32_t i = 0; i < 16; ++i) same = same && r.mem.r8(out + i) == want[i];
    CHECK(same);
    CHECK(invoke(r, "rpcrt4.dll", "UuidFromStringW", {put_wide(r, u"6ba7b810x9dad-11d1-80b4-00c04fd430c8"), out}).ret ==
          kRpcInvalidStringUuid);
    CHECK(invoke(r, "rpcrt4.dll", "UuidFromStringW", {put_wide(r, u"6ba7b810-9dad-11d1-80b4-00c04fd430c8"), 0u}).ret ==
          kErrInvalidParameter);
    CHECK(invoke(r, "rpcrt4.dll", "UuidFromStringW", {0u, out}).ret == 0u && r.mem.r32(out) == 0u);

    const Outcome alloc = invoke(r, "rpcrt4.dll", "NdrOleAllocate", {0u});
    CHECK(alloc.ret != 0u);
    CHECK(invoke(r, "rpcrt4.dll", "NdrOleFree", {alloc.ret}).ret == 0u);
    CHECK(r.guest.heap.size_of(alloc.ret) == 0u);
    CHECK(invoke(r, "rpcrt4.dll", "NdrOleFree", {0u}).ret == 0u);

    // Stub and proxy constants, and the interface pointers that are zeroed on the way out.
    CHECK(invoke(r, "rpcrt4.dll", "CStdStubBuffer_AddRef", {0u}).ret == 1u);
    CHECK(invoke(r, "rpcrt4.dll", "CStdStubBuffer_Connect", {0u, 0u}).ret == kHrNotImpl);
    CHECK(invoke(r, "rpcrt4.dll", "CStdStubBuffer_CountRefs", {0u}).ret == 0u);
    CHECK(invoke(r, "rpcrt4.dll", "CStdStubBuffer_Invoke", {0u, 0u, 0u}).ret == kHrNotImpl);
    CHECK(invoke(r, "rpcrt4.dll", "IUnknown_AddRef_Proxy", {0u}).ret == 1u);
    CHECK(invoke(r, "rpcrt4.dll", "IUnknown_Release_Proxy", {0u}).ret == 0u);
    CHECK(invoke(r, "rpcrt4.dll", "NdrDllCanUnloadNow", {0u}).ret == 1u);
    CHECK(invoke(r, "rpcrt4.dll", "NdrStubCall2", {0u, 0u, 0u, 0u}).ret == kHrNotImpl);
    CHECK(invoke(r, "rpcrt4.dll", "NdrStubForwardingFunction", {0u, 0u, 0u, 0u}).ret == 0u);
    const uint32_t ppv = alloc_zero(r, 4);
    r.mem.w32(ppv, 0xFFFFFFFFu);
    CHECK(invoke(r, "rpcrt4.dll", "CStdStubBuffer_DebugServerQueryInterface", {0u, ppv}).ret == kHrNotImpl);
    CHECK(r.mem.r32(ppv) == 0u);
    r.mem.w32(ppv, 0xFFFFFFFFu);
    CHECK(invoke(r, "rpcrt4.dll", "CStdStubBuffer_QueryInterface", {0u, 0u, ppv}).ret == kHrNoInterface);
    CHECK(r.mem.r32(ppv) == 0u);
    r.mem.w32(ppv, 0xFFFFFFFFu);
    CHECK(invoke(r, "rpcrt4.dll", "IUnknown_QueryInterface_Proxy", {0u, 0u, ppv}).ret == kHrNoInterface);
    CHECK(r.mem.r32(ppv) == 0u);
    r.mem.w32(ppv, 0xFFFFFFFFu);
    CHECK(invoke(r, "rpcrt4.dll", "NdrDllGetClassObject", {0u, 0u, 0u, 0u, 0u, ppv}).ret == kHrClassNotAvailable);
    CHECK(r.mem.r32(ppv) == 0u);

    // SHStrDupW copies the string into a new block; a null source fails and leaves the out pointer zero.
    const uint32_t copy_out = alloc_zero(r, 4);
    CHECK(invoke(r, "shlwapi.dll", "SHStrDupW", {put_wide(r, u"hi"), copy_out}).ret == 0u);
    CHECK(get_wide(r, r.mem.r32(copy_out)) == u"hi");
    r.mem.w32(copy_out, 0xFFFFFFFFu);
    CHECK(invoke(r, "shlwapi.dll", "SHStrDupW", {0u, copy_out}).ret == kHrInvalidArg && r.mem.r32(copy_out) == 0u);
    CHECK(invoke(r, "shlwapi.dll", "SHStrDupW", {put_wide(r, u"x"), 0u}).ret == kHrInvalidArg);

    // SHCreateStreamOnFileW: read modes are not implemented; a write mode asks the guard and is denied without one.
    const uint32_t stream = alloc_zero(r, 4);
    r.mem.w32(stream, 0xFFFFFFFFu);
    CHECK(invoke(r, "shlwapi.dll", "SHCreateStreamOnFileW", {put_wide(r, u"C:\\x.bin"), 0u, stream}).ret == kHrNotImpl);
    CHECK(r.mem.r32(stream) == 0u);
    CHECK(invoke(r, "shlwapi.dll", "SHCreateStreamOnFileW", {put_wide(r, u"C:\\x.bin"), 1u, stream}).ret == kHrAccessDenied);
    CHECK(invoke(r, "shlwapi.dll", "SHCreateStreamOnFileW", {0u, 0u, stream}).ret == kHrInvalidArg);
    CHECK(invoke(r, "shlwapi.dll", "SHCreateStreamOnFileW", {put_wide(r, u"C:\\x.bin"), 0u, 0u}).ret == kHrInvalidArg);
    r.host.destructive_file_guard = recording_guard;
    guard_allow = false;
    guard_calls = 0;
    CHECK(invoke(r, "shlwapi.dll", "SHCreateStreamOnFileW", {put_wide(r, u"C:\\x.bin"), 0x1000u, stream}).ret == kHrAccessDenied);
    CHECK(guard_calls == 1 && guard_op == "SHCreateStreamOnFileW" && guard_path == std::u16string(u"C:\\x.bin"));
    CHECK(invoke(r, "shlwapi.dll", "SHCreateStreamOnFileW", {put_wide(r, u"..\\..\\secret.txt"), 0x1000u, stream}).ret == kHrAccessDenied);
    CHECK(guard_path == std::u16string(u"..\\..\\secret.txt"));
    guard_allow = true;
    CHECK(invoke(r, "shlwapi.dll", "SHCreateStreamOnFileW", {put_wide(r, u"C:\\x.bin"), 2u, stream}).ret == kHrNotImpl);
}

// _scprintf refuses %n and any width or precision above 4096, literal or from a `*` argument, and never lets an
// out-of-range count reach the formatter.
static void check_scprintf_limits() {
    Rig r;
    setup(r);
    const uint32_t target = alloc_zero(r, 4);
    CHECK(invoke(r, "msvcrt.dll", "_scprintf", {put_ansi(r, "%n"), target}).ret == 0xFFFFFFFFu);
    CHECK(r.mem.r32(r.guest.errno_ptr) == kErrnoEinval && r.mem.r32(target) == 0u);
    CHECK(invoke(r, "msvcrt.dll", "_scprintf", {put_ansi(r, "%5n"), target}).ret == 0xFFFFFFFFu);
    CHECK(r.mem.r32(target) == 0u);
    CHECK(invoke(r, "msvcrt.dll", "_scprintf", {put_ansi(r, "%999999999d"), 1u}).ret == 0xFFFFFFFFu);
    CHECK(r.mem.r32(r.guest.errno_ptr) == kErrnoEinval);
    CHECK(invoke(r, "msvcrt.dll", "_scprintf", {put_ansi(r, "%9999999999d"), 1u}).ret == 0xFFFFFFFFu);
    CHECK(invoke(r, "msvcrt.dll", "_scprintf", {put_ansi(r, "%.999999999s"), put_ansi(r, "x")}).ret == 0xFFFFFFFFu);
    CHECK(invoke(r, "msvcrt.dll", "_scprintf", {put_ansi(r, "%4097d"), 1u}).ret == 0xFFFFFFFFu);
    CHECK(invoke(r, "msvcrt.dll", "_scprintf", {put_ansi(r, "%4096d"), 1u}).ret == 4096u);  // the cap itself is allowed

    // A `*` width above the cap, and INT_MIN, are refused. A negative width is left-justified at its magnitude.
    CHECK(invoke(r, "msvcrt.dll", "_scprintf", {put_ansi(r, "%*d"), 5000u, 7u}).ret == 0xFFFFFFFFu);
    CHECK(invoke(r, "msvcrt.dll", "_scprintf", {put_ansi(r, "%*d"), 0x80000000u, 7u}).ret == 0xFFFFFFFFu);
    CHECK(r.mem.r32(r.guest.errno_ptr) == kErrnoEinval);
    CHECK(invoke(r, "msvcrt.dll", "_scprintf", {put_ansi(r, "%*d"), 0xFFFFFFFBu, 7u}).ret == 5u);  // "7    "

    // A `*` precision above the cap is refused before the double is read. j reads as z, one slot.
    CHECK(invoke(r, "msvcrt.dll", "_scprintf", {put_ansi(r, "%.*f"), 5000u}).ret == 0xFFFFFFFFu);
    CHECK(invoke(r, "msvcrt.dll", "_scprintf", {put_ansi(r, "%jd"), 42u}).ret == 2u);
}

int main() {
    check_collisions_and_bindings();
    check_msvcrt_basics();
    check_msvcrt_math_and_text();
    check_msvcrt_files_and_mbs();
    check_fail_closed_and_rpc_ole();
    check_variant_copy_ind();
    check_propsys();
    check_rpc_and_shlwapi();
    check_scprintf_limits();
    std::printf("x86-donor-deps-routes: %d checks, %d failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
