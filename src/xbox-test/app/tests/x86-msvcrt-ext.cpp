// SPDX-License-Identifier: GPL-3.0-or-later
// Offline contract test for the msvcrt.dll extension routes (x86_msvcrt_ext.h): the 49 exports must be absent from
// Guest::register_all() and present afterwards as cdecl routes, registration must be idempotent and must leave an
// already-bound name alone, then every route is driven through the registry with its guest-memory edge cases.
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <set>
#include <string>
#include <vector>
#include "../host/x86/x86_msvcrt_ext.h"
using namespace x86;
namespace ext = x86::msvcrt_ext;

static int checks, failures;
#define CHECK(value) do { ++checks; if (!(value)) { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #value); } } while (0)
#define NEAR(a, b) CHECK(near_value((a), (b)))

static bool near_value(double a, double b) {
    if (std::isnan(a) || std::isnan(b)) return std::isnan(a) && std::isnan(b);
    if (std::isinf(a) || std::isinf(b)) return a == b;
    return std::fabs(a - b) <= 1e-12 * std::max(1.0, std::fabs(b));
}

struct Expected { const char* name; unsigned argc; };
// Independent copy of the export list and argument slot counts (a double takes two slots).
static const Expected expected_routes[] = {
    {"_CIacos", 0}, {"_CIasin", 0}, {"_CIatan", 0}, {"_CIatan2", 0}, {"_CIcos", 0}, {"_CIexp", 0}, {"_CIfmod", 0},
    {"_CIlog", 0}, {"_CIpow", 0}, {"_CIsin", 0}, {"_CIsqrt", 0}, {"__dllonexit", 3}, {"_purecall", 0},
    {"_XcptFilter", 2}, {"__CxxFrameHandler", 4}, {"_clearfp", 0}, {"_controlfp", 2}, {"_finite", 2}, {"_isnan", 2},
    {"_itoa", 3}, {"_strdate", 1}, {"_strtime", 1}, {"_tempnam", 2}, {"_vsnwprintf", 4}, {"??2@YAPAXI@Z", 1},
    {"??3@YAXPAX@Z", 1}, {"?terminate@@YAXXZ", 0}, {"atof", 1}, {"ceil", 2}, {"floor", 2}, {"frexp", 3},
    {"ldexp", 3}, {"modf", 3}, {"rand", 0}, {"srand", 1}, {"sscanf", 2}, {"strtod", 2}, {"isalnum", 1},
    {"isalpha", 1}, {"isdigit", 1}, {"isleadbyte", 1}, {"isspace", 1}, {"iswalpha", 1}, {"iswdigit", 1},
    {"iswpunct", 1}, {"iswspace", 1}, {"isxdigit", 1},
};
static const char* const expected_data[] = {"__badioinfo", "__pioinfo"};

constexpr uint32_t kStack = 0x2f000;
constexpr uint32_t kText = 0x2d000, kFmt = 0x2d400, kOut = 0x2d800, kVa = 0x2e000, kPtr = 0x2e100, kWide = 0x2d600;
constexpr uint32_t kD0 = 0x2e200, kD1 = 0x2e240, kD2 = 0x2e280, kD3 = 0x2e2c0, kTable = 0x2c000, kPtrs = 0x2c100;
constexpr uint32_t kEnd = 0x31000;  // first unmapped address
constexpr uint32_t kEinval = 22u, kErange = 34u, kEnomem = 12u, kEof = 0xffffffffu;

struct Env {
    Memory mem; ThunkTable table; Host host; Registry reg;
    std::unique_ptr<Guest> guest; std::unique_ptr<Cpu> cpu;
    Env() {
        mem.map(0x1000, 0x30000, PROT_R | PROT_W | PROT_X);
        mem.map(TEB_ADDR, 0x1000, PROT_R | PROT_W);
        guest = std::make_unique<Guest>(mem, host, reg);
        guest->cur_teb = 0x1000;
        cpu = std::make_unique<Cpu>(mem, table);
        cpu->reg[ESP] = kStack;
        cpu->fs_base = 0x1000;
    }
};

struct Args {
    std::vector<uint32_t> v;
    Args& u(uint32_t x) { v.push_back(x); return *this; }
    Args& d(double x) {
        uint64_t bits = 0;
        std::memcpy(&bits, &x, sizeof bits);
        v.push_back(static_cast<uint32_t>(bits & 0xffffffffu));
        v.push_back(static_cast<uint32_t>(bits >> 32));
        return *this;
    }
};

// Runs a route with its cdecl arguments on the guest stack. The route must leave ESP, its argument slots and the dword
// just past them alone: the caller owns them.
static uint32_t call(Env& e, const char* name, const Args& a = Args()) {
    auto it = e.reg.map.find({"msvcrt.dll", Registry::key_sym(name)});
    CHECK(it != e.reg.map.end());
    if (it == e.reg.map.end()) return 0xdeadbeefu;
    const uint32_t esp = e.cpu->reg[ESP];
    for (size_t i = 0; i < a.v.size(); ++i) e.mem.w32(esp + 4u + 4u * static_cast<uint32_t>(i), a.v[i]);
    const uint32_t sentinel_at = esp + 4u + 4u * static_cast<uint32_t>(a.v.size());
    e.mem.w32(sentinel_at, 0xdeadbeefu);
    const uint32_t ret = it->second.fn(*e.cpu);
    CHECK(e.cpu->reg[ESP] == esp);
    CHECK(e.mem.r32(sentinel_at) == 0xdeadbeefu);
    for (size_t i = 0; i < a.v.size(); ++i) CHECK(e.mem.r32(esp + 4u + 4u * static_cast<uint32_t>(i)) == a.v[i]);
    return ret;
}

static void put_c(Env& e, uint32_t at, const char* s) { e.mem.write_bytes(at, s, static_cast<uint32_t>(std::strlen(s) + 1)); }
static void put_w(Env& e, uint32_t at, const std::u16string& s) {
    for (size_t i = 0; i <= s.size(); ++i) e.mem.w(at + 2u * static_cast<uint32_t>(i), i < s.size() ? s[i] : 0u, 2);
}
static std::u16string read_w(Env& e, uint32_t at, uint32_t units) {
    std::u16string s;
    for (uint32_t i = 0; i < units; ++i) s.push_back(static_cast<char16_t>(e.mem.r(at + 2u * i, 2)));
    return s;
}
static void put_va(Env& e, uint32_t at, const std::vector<uint32_t>& words) {
    for (size_t i = 0; i < words.size(); ++i) e.mem.w32(at + 4u * static_cast<uint32_t>(i), words[i]);
}
static double st0(Env& e) { return static_cast<double>(e.cpu->fpu.get(0)); }
static uint32_t err(Env& e) { return e.mem.r32(e.guest->errno_ptr); }
static void clear_err(Env& e) { e.mem.w32(e.guest->errno_ptr, 0); }
static uint32_t dwords(double v, bool high) {
    uint64_t bits = 0;
    std::memcpy(&bits, &v, sizeof bits);
    return static_cast<uint32_t>(high ? bits >> 32 : bits & 0xffffffffu);
}

// Runs a double-returning route and pops its result.
static double run_double(Env& e, const char* name, const Args& a) {
    e.cpu->fpu.init();
    call(e, name, a);
    CHECK(!e.cpu->fpu.is_empty(0));
    const double v = st0(e);
    e.cpu->fpu.pop();
    return v;
}

static bool registered(Env& e, const char* name) {
    return e.reg.map.count({"msvcrt.dll", Registry::key_sym(name)}) != 0 || e.reg.data.count({"msvcrt.dll", Registry::key_sym(name)}) != 0;
}

int main() {
    auto env = std::make_unique<Env>();
    Env& e = *env;
    e.guest->register_all();

    // ---- registration ----
    CHECK(sizeof expected_routes / sizeof expected_routes[0] == 47 && sizeof expected_data / sizeof expected_data[0] == 2);
    std::set<std::string> names;
    for (const Expected& x : expected_routes) { CHECK(names.insert(x.name).second); CHECK(!registered(e, x.name)); }
    for (const char* x : expected_data) { CHECK(names.insert(x).second); CHECK(!registered(e, x)); }
    CHECK(names.size() == 49);

    // rand starts from seed 1 whatever ran before: checked on the first call of the process.
    ext::Report first = ext::register_routes(*e.guest);
    CHECK(first.added == 49 && first.skipped == 0);
    for (const Expected& x : expected_routes) {
        auto it = e.reg.map.find({"msvcrt.dll", Registry::key_sym(x.name)});
        CHECK(it != e.reg.map.end());
        if (it != e.reg.map.end()) { CHECK(it->second.argc == x.argc); CHECK(it->second.conv == Conv::Cdecl); }
    }
    for (const char* x : expected_data) CHECK(e.reg.data.count({"msvcrt.dll", Registry::key_sym(x)}) == 1);
    const size_t routes_after_first = e.reg.map.size(), data_after_first = e.reg.data.size();
    const ext::Report second = ext::register_routes(*e.guest);
    CHECK(second.added == 0 && second.skipped == 49);
    CHECK(e.reg.map.size() == routes_after_first && e.reg.data.size() == data_after_first);
    register_msvcrt_ext_routes(*e.guest);  // the void wrapper is the same no-op
    CHECK(e.reg.map.size() == routes_after_first);
    CHECK(call(e, "rand") == 41u);  // default seed 1

    {   // An already-bound name, route or data, is skipped and keeps its binding.
        Env other;
        other.guest->register_all();
        other.reg.add("msvcrt.dll", "floor", Conv::Cdecl, 2, [](Cpu&) -> uint32_t { return 0x77u; });
        other.reg.add_data("msvcrt.dll", "__badioinfo", 0x1234u);
        const ext::Report r = ext::register_routes(*other.guest);
        CHECK(r.added == 47 && r.skipped == 2);
        CHECK(call(other, "floor", Args().d(1.5)) == 0x77u);
        CHECK(other.reg.data.at({"msvcrt.dll", "__badioinfo"}) == 0x1234u);
    }

    // ---- _CI* x87 intrinsics ----
    struct Unary { const char* name; double in; double out; };
    const Unary unary[] = {
        {"_CIacos", 0.5, std::acos(0.5)}, {"_CIasin", 0.5, std::asin(0.5)}, {"_CIatan", 1.0, std::atan(1.0)},
        {"_CIcos", 1.0, std::cos(1.0)}, {"_CIexp", 2.0, std::exp(2.0)}, {"_CIlog", 10.0, std::log(10.0)},
        {"_CIsin", 1.0, std::sin(1.0)}, {"_CIsqrt", 2.0, std::sqrt(2.0)}, {"_CIsqrt", 0.0, 0.0},
    };
    for (const Unary& u : unary) {
        e.cpu->fpu.init();
        e.cpu->fpu.push(42.0L);
        e.cpu->fpu.push(static_cast<Wide>(u.in));
        e.cpu->reg[EAX] = 0x12345678u;
        call(e, u.name);
        NEAR(st0(e), u.out);
        CHECK(static_cast<double>(e.cpu->fpu.get(1)) == 42.0);  // only ST(0) is replaced
        CHECK(e.cpu->reg[EAX] == 0x12345678u);
    }
    e.cpu->fpu.init(); e.cpu->fpu.push(-1.0L); call(e, "_CIsqrt"); CHECK(std::isnan(st0(e)));
    e.cpu->fpu.init(); call(e, "_CIsin"); CHECK(std::isnan(st0(e)));  // empty stack: indefinite

    // Two operands: f(ST(1), ST(0)), both popped, result pushed.
    struct Binary { const char* name; double x, y, out; };
    const Binary binary[] = {
        {"_CIpow", 2.0, 10.0, 1024.0}, {"_CIpow", 10.0, 2.0, 100.0}, {"_CIatan2", 1.0, -1.0, std::atan2(1.0, -1.0)},
        {"_CIatan2", -1.0, 1.0, std::atan2(-1.0, 1.0)}, {"_CIfmod", 7.5, 2.0, 1.5}, {"_CIfmod", 2.0, 7.5, 2.0},
    };
    for (const Binary& b : binary) {
        e.cpu->fpu.init();
        e.cpu->fpu.push(42.0L);
        e.cpu->fpu.push(static_cast<Wide>(b.x));  // loaded first, deeper in the stack
        e.cpu->fpu.push(static_cast<Wide>(b.y));
        call(e, b.name);
        NEAR(st0(e), b.out);
        CHECK(static_cast<double>(e.cpu->fpu.get(1)) == 42.0);
        CHECK(e.cpu->fpu.is_empty(2));
    }
    e.cpu->fpu.init(); e.cpu->fpu.push(3.0L); call(e, "_CIpow");
    CHECK(std::isnan(st0(e)) && e.cpu->fpu.is_empty(1));  // one operand missing
    e.cpu->fpu.init(); call(e, "_CIatan2"); CHECK(std::isnan(st0(e)) && e.cpu->fpu.is_empty(1));

    // ---- __dllonexit ----
    {
        const uint32_t pbegin = kPtr, pend = kPtr + 4u;
        uint32_t t = e.guest->heap.alloc(8);
        e.mem.w32(t, 0x1111u); e.mem.w32(t + 4u, 0x2222u);
        e.mem.w32(pbegin, t); e.mem.w32(pend, t + 8u);
        CHECK(call(e, "__dllonexit", Args().u(0x3333u).u(pbegin).u(pend)) == 0x3333u);
        const uint32_t nb = e.mem.r32(pbegin), ne = e.mem.r32(pend);
        CHECK(ne - nb == 12u);
        CHECK(e.mem.r32(nb) == 0x1111u && e.mem.r32(nb + 4u) == 0x2222u && e.mem.r32(nb + 8u) == 0x3333u);
        CHECK(e.guest->heap.size_of(nb) != 0u);
        if (nb != t) CHECK(e.guest->heap.size_of(t) == 0u);  // the old table is released
        // A table that lives in an image is copied, never freed.
        e.mem.w32(kTable, 0xaaaau);
        e.mem.w32(pbegin, kTable); e.mem.w32(pend, kTable + 4u);
        CHECK(call(e, "__dllonexit", Args().u(0xbbbbu).u(pbegin).u(pend)) == 0xbbbbu);
        CHECK(e.mem.r32(e.mem.r32(pbegin)) == 0xaaaau && e.mem.r32(e.mem.r32(pend) - 4u) == 0xbbbbu);
        CHECK(e.mem.r32(kTable) == 0xaaaau);
        // Both pointers null: an empty table that is allocated on first use.
        e.mem.w32(pbegin, 0); e.mem.w32(pend, 0);
        CHECK(call(e, "__dllonexit", Args().u(0xccccu).u(pbegin).u(pend)) == 0xccccu);
        CHECK(e.mem.r32(pend) - e.mem.r32(pbegin) == 4u && e.mem.r32(e.mem.r32(pbegin)) == 0xccccu);
        // Rejected shapes: unreadable slot pointers, misaligned or reversed ranges, a null begin with an end.
        CHECK(call(e, "__dllonexit", Args().u(1).u(0).u(pend)) == 0u);
        CHECK(call(e, "__dllonexit", Args().u(1).u(pbegin).u(kEnd)) == 0u);
        e.mem.w32(pbegin, kTable); e.mem.w32(pend, kTable + 6u);
        CHECK(call(e, "__dllonexit", Args().u(1).u(pbegin).u(pend)) == 0u);
        e.mem.w32(pend, kTable - 8u);
        CHECK(call(e, "__dllonexit", Args().u(1).u(pbegin).u(pend)) == 0u);
        e.mem.w32(pbegin, 0); e.mem.w32(pend, kTable);
        CHECK(call(e, "__dllonexit", Args().u(1).u(pbegin).u(pend)) == 0u);
        CHECK(e.mem.r32(pbegin) == 0u && e.mem.r32(pend) == kTable);  // a rejected call changes nothing
    }

    // ---- _purecall, terminate, __CxxFrameHandler, _XcptFilter ----
    e.cpu->exited = false; e.host.err.clear();
    call(e, "_purecall");
    CHECK(e.cpu->exited && e.cpu->exit_code == 3u && e.host.err.find("R6025") != std::string::npos);
    e.cpu->exited = false; e.cpu->exit_code = 0;
    call(e, "?terminate@@YAXXZ");
    CHECK(e.cpu->exited && e.cpu->exit_code == 3u);
    e.cpu->exited = false;
    CHECK(call(e, "__CxxFrameHandler", Args().u(kPtrs).u(0).u(0).u(0)) == 1u);  // ExceptionContinueSearch
    {
        // The default UnhandledExceptionFilter route answers EXCEPTION_EXECUTE_HANDLER with no filter installed.
        CHECK(call(e, "_XcptFilter", Args().u(0xc0000005u).u(kPtrs)) == 1u);
        uint32_t seen = 0;
        e.reg.add("kernel32.dll", "UnhandledExceptionFilter", Conv::Stdcall, 1, [&seen](Cpu& c) -> uint32_t { seen = c.arg(0); return 7u; });
        CHECK(call(e, "_XcptFilter", Args().u(0xc0000005u).u(kPtrs)) == 7u && seen == kPtrs);  // pointers reach the filter
        e.reg.map.erase({"kernel32.dll", Registry::key_sym("UnhandledExceptionFilter")});
        CHECK(call(e, "_XcptFilter", Args().u(0xc0000005u).u(kPtrs)) == 0u);  // EXCEPTION_CONTINUE_SEARCH
    }

    // ---- floating-point environment ----
    e.cpu->fpu.sw = 0x0004u | 0x0100u;  // zero-divide flag, C0
    e.cpu->mxcsr = 0x1f80u | 0x0020u;   // inexact flag
    CHECK(call(e, "_clearfp") == 9u);
    CHECK(e.cpu->fpu.sw == 0x0100u && e.cpu->mxcsr == 0x1f80u);
    CHECK(call(e, "_clearfp") == 0u);
    e.cpu->fpu.sw = 0x003fu;
    CHECK(call(e, "_clearfp") == 0x8001fu);
    e.cpu->fpu.sw = 0u;

    e.cpu->fpu.cw = 0x037fu; e.cpu->mxcsr = 0x1f80u;
    CHECK(call(e, "_controlfp", Args().u(0).u(0)) == 0x8001fu);
    CHECK(call(e, "_controlfp", Args().u(0x300u).u(0x300u)) == 0x8031fu);
    CHECK(e.cpu->fpu.cw == 0x0f7fu && e.cpu->mxcsr == 0x7f80u);
    CHECK(call(e, "_controlfp", Args().u(0x10000u).u(0x30000u)) == 0x9031fu);
    CHECK(e.cpu->fpu.cw == 0x0e7fu);
    CHECK(call(e, "_controlfp", Args().u(0).u(0x4u)) == 0x9031bu);  // unmask overflow
    CHECK(e.cpu->fpu.cw == 0x0e77u && e.cpu->mxcsr == 0x7b80u);
    CHECK(call(e, "_controlfp", Args().u(0).u(0x80000u)) == 0x9031bu);  // the denormal mask is not changeable here
    CHECK(e.cpu->fpu.cw == 0x0e77u);
    CHECK((call(e, "_controlfp", Args().u(0x1u).u(0x8001fu)) & 0x8001fu) == 0x80001u);
    CHECK((e.cpu->fpu.cw & 0x3fu) == 0x22u && ((e.cpu->mxcsr >> 7) & 0x3fu) == 0x22u);
    e.cpu->mxcsr &= ~0x6000u;  // SSE rounding now differs from the x87 control word
    CHECK((call(e, "_controlfp", Args().u(0).u(0)) & 0x80000000u) != 0u);
    e.cpu->fpu.cw = 0x037fu; e.cpu->mxcsr = 0x1f80u;

    CHECK(call(e, "_finite", Args().d(1.5)) == 1u && call(e, "_finite", Args().d(INFINITY)) == 0u);
    CHECK(call(e, "_finite", Args().d(NAN)) == 0u);
    CHECK(call(e, "_isnan", Args().d(NAN)) == 1u && call(e, "_isnan", Args().d(1.5)) == 0u);
    CHECK(call(e, "_isnan", Args().d(INFINITY)) == 0u);

    // ---- _itoa ----
    struct Itoa { int32_t value; uint32_t radix; const char* text; };
    const Itoa itoa_cases[] = {
        {255, 16, "ff"}, {-255, 10, "-255"}, {-1, 16, "ffffffff"}, {0, 10, "0"}, {35, 36, "z"},
        {static_cast<int32_t>(0x80000000u), 10, "-2147483648"}, {-1, 2, "11111111111111111111111111111111"}, {8, 8, "10"},
    };
    for (const Itoa& t : itoa_cases) {
        e.mem.write_bytes(kOut, "XXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXX", 41);
        CHECK(call(e, "_itoa", Args().u(static_cast<uint32_t>(t.value)).u(kOut).u(t.radix)) == kOut);
        CHECK(e.mem.read_cstr(kOut) == t.text);
        CHECK(e.mem.r8(kOut + static_cast<uint32_t>(std::strlen(t.text)) + 1u) == 'X');  // nothing past the terminator
    }
    clear_err(e);
    e.mem.w8(kOut, 'X');
    CHECK(call(e, "_itoa", Args().u(5).u(kOut).u(1)) == kOut && e.mem.r8(kOut) == 0 && err(e) == kEinval);
    clear_err(e);
    CHECK(call(e, "_itoa", Args().u(5).u(kOut).u(37)) == kOut && err(e) == kEinval);
    clear_err(e);
    CHECK(call(e, "_itoa", Args().u(5).u(0).u(10)) == 0u && err(e) == kEinval);  // null buffer, valid radix
    clear_err(e);
    CHECK(call(e, "_itoa", Args().u(255).u(kEnd - 2u).u(10)) == 0u && err(e) == kEinval);  // "255" needs 4 bytes
    clear_err(e);
    CHECK(call(e, "_itoa", Args().u(255).u(kEnd - 3u).u(16)) == kEnd - 3u && e.mem.read_cstr(kEnd - 3u) == "ff");  // exact fit

    // ---- _strdate, _strtime ----
    {
        const uint16_t sample[8] = {2003, 7, 0, 4, 9, 5, 3, 0}, century[8] = {2100, 12, 0, 31, 23, 59, 59, 0};
        CHECK(ext::format_strdate(sample) == "07/04/03" && ext::format_strtime(sample) == "09:05:03");
        CHECK(ext::format_strdate(century) == "12/31/00" && ext::format_strtime(century) == "23:59:59");
        auto local = e.reg.map.find({"kernel32.dll", Registry::key_sym("GetLocalTime")});
        CHECK(local != e.reg.map.end());
        e.mem.w32(kStack + 4u, kD0);
        local->second.fn(*e.cpu);
        uint16_t now[8];
        for (uint32_t i = 0; i < 8; ++i) now[i] = static_cast<uint16_t>(e.mem.r(kD0 + 2u * i, 2));
        e.mem.write_bytes(kOut, "XXXXXXXXXXXX", 13);
        CHECK(call(e, "_strdate", Args().u(kOut)) == kOut && e.mem.read_cstr(kOut) == ext::format_strdate(now));
        CHECK(e.mem.r8(kOut + 9u) == 'X');
        CHECK(call(e, "_strtime", Args().u(kOut)) == kOut && e.mem.read_cstr(kOut) == ext::format_strtime(now));
        clear_err(e);
        CHECK(call(e, "_strdate", Args().u(0)) == 0u && err(e) == kEinval);
        clear_err(e);
        CHECK(call(e, "_strtime", Args().u(kEnd - 8u)) == 0u && err(e) == kEinval);  // 9 bytes are required
        CHECK(call(e, "_strtime", Args().u(kEnd - 9u)) == kEnd - 9u);
    }

    // ---- _tempnam ----
    {
        put_c(e, kText, "C:\\Temp"); put_c(e, kFmt, "ab");
        const uint32_t a = call(e, "_tempnam", Args().u(kText).u(kFmt));
        CHECK(a != 0u && e.mem.read_cstr(a) == "C:\\Temp\\ab1");
        const uint32_t b = call(e, "_tempnam", Args().u(kText).u(kFmt));
        CHECK(b != 0u && b != a && e.mem.read_cstr(b) == "C:\\Temp\\ab2");
        put_c(e, kText, "C:\\Temp\\");
        const uint32_t c3 = call(e, "_tempnam", Args().u(kText).u(kFmt));
        CHECK(e.mem.read_cstr(c3) == "C:\\Temp\\ab3");
        const uint32_t d = call(e, "_tempnam", Args().u(0).u(0));
        CHECK(e.mem.read_cstr(d) == "\\4");
        for (uint32_t p : {a, b, c3, d}) { call(e, "free", Args().u(p)); CHECK(e.guest->heap.size_of(p) == 0u); }
        clear_err(e);
        e.mem.write_bytes(kText, std::string(300, 'q').c_str(), 301);  // longer than a path
        CHECK(call(e, "_tempnam", Args().u(kText).u(0)) == 0u && err(e) == kEinval);
        clear_err(e);
        CHECK(call(e, "_tempnam", Args().u(kEnd).u(0)) == 0u && err(e) == kEinval);
        clear_err(e);
        CHECK(call(e, "_tempnam", Args().u(0).u(kEnd)) == 0u && err(e) == kEinval);
    }

    // ---- operator new and delete ----
    {
        const uint32_t p = call(e, "??2@YAPAXI@Z", Args().u(16));
        CHECK(p != 0u && p % 8u == 0u && e.guest->heap.size_of(p) >= 16u);
        e.mem.w32(p, 0x1234u); e.mem.w32(p + 12u, 0x5678u);
        CHECK(e.mem.r32(p) == 0x1234u);
        call(e, "??3@YAXPAX@Z", Args().u(p));
        CHECK(e.guest->heap.size_of(p) == 0u);
        call(e, "??3@YAXPAX@Z", Args().u(0));  // delete NULL is harmless
        call(e, "??3@YAXPAX@Z", Args().u(0x2d123u));  // an address the heap never issued is ignored
        CHECK(call(e, "??2@YAPAXI@Z", Args().u(0)) != 0u);
        clear_err(e);
        CHECK(call(e, "??2@YAPAXI@Z", Args().u(0x7fffffffu)) == 0u && err(e) == kEnomem);
        CHECK(call(e, "??2@YAPAXI@Z", Args().u(0xffffffffu)) == 0u);
    }

    // ---- atof, strtod ----
    struct Num { const char* text; double value; uint32_t used; };
    const Num numbers[] = {
        {"3.14159", 3.14159, 7}, {"  -2.5e3xyz", -2500.0, 8}, {"12abc", 12.0, 2}, {"  42", 42.0, 4}, {"abc", 0.0, 0},
        {".5", 0.5, 2}, {"5.", 5.0, 2}, {"1e", 1.0, 1}, {"1e+", 1.0, 1}, {"1e5", 1e5, 3}, {"0x10", 0.0, 1}, {".", 0.0, 0},
        {"+", 0.0, 0}, {"-.e3", 0.0, 0}, {"4.9e-324", 4.9e-324, 8}, {"", 0.0, 0}, {"1E2", 100.0, 3}, {"7,5", 7.0, 1},
    };
    for (const Num& n : numbers) {
        put_c(e, kText, n.text);
        e.mem.w32(kPtr, 0xffffffffu);
        clear_err(e);
        NEAR(run_double(e, "strtod", Args().u(kText).u(kPtr)), n.value);
        CHECK(e.mem.r32(kPtr) == kText + n.used);
        CHECK(err(e) == 0u);
        NEAR(run_double(e, "atof", Args().u(kText)), n.value);
    }
    put_c(e, kText, "-0");
    CHECK(std::signbit(run_double(e, "atof", Args().u(kText))));
    put_c(e, kText, "1e999");
    clear_err(e);
    CHECK(std::isinf(run_double(e, "atof", Args().u(kText))) && err(e) == kErange);
    put_c(e, kText, "-1e999"); clear_err(e);
    CHECK(run_double(e, "strtod", Args().u(kText).u(0)) == -INFINITY && err(e) == kErange);  // a null endptr is allowed
    put_c(e, kText, "1e-999"); clear_err(e);
    CHECK(run_double(e, "atof", Args().u(kText)) == 0.0 && err(e) == kErange);
    put_c(e, kText, "5"); clear_err(e);
    NEAR(run_double(e, "strtod", Args().u(kText).u(kEnd)), 5.0);  // an unwritable endptr is ignored
    CHECK(err(e) == 0u);
    CHECK(run_double(e, "atof", Args().u(0)) == 0.0 && err(e) == kEinval);
    clear_err(e);
    CHECK(run_double(e, "atof", Args().u(kEnd)) == 0.0 && err(e) == kEinval);

    // ---- ceil, floor, frexp, ldexp, modf ----
    NEAR(run_double(e, "ceil", Args().d(-1.5)), -1.0); NEAR(run_double(e, "ceil", Args().d(1.2)), 2.0);
    NEAR(run_double(e, "floor", Args().d(-1.5)), -2.0); NEAR(run_double(e, "floor", Args().d(1.9)), 1.0);
    NEAR(run_double(e, "floor", Args().d(3.0)), 3.0);
    CHECK(std::signbit(run_double(e, "ceil", Args().d(-0.5))));
    struct Frexp { double in, mantissa; int32_t exponent; };
    const Frexp frexps[] = {{8.0, 0.5, 4}, {-3.0, -0.75, 2}, {0.0, 0.0, 0}, {INFINITY, INFINITY, 0}, {0.1, 0.8, -3}};
    for (const Frexp& f : frexps) {
        e.mem.w32(kPtr, 0xffffffffu);
        NEAR(run_double(e, "frexp", Args().d(f.in).u(kPtr)), f.mantissa);
        CHECK(static_cast<int32_t>(e.mem.r32(kPtr)) == f.exponent);
    }
    clear_err(e);
    NEAR(run_double(e, "frexp", Args().d(8.0).u(0)), 0.5);  // a null exponent pointer is reported, not dereferenced
    CHECK(err(e) == kEinval);
    clear_err(e);
    NEAR(run_double(e, "ldexp", Args().d(0.75).u(4)), 12.0); NEAR(run_double(e, "ldexp", Args().d(1.0).u(static_cast<uint32_t>(-3))), 0.125);
    CHECK(run_double(e, "ldexp", Args().d(0.0).u(10)) == 0.0 && err(e) == 0u);
    CHECK(std::isinf(run_double(e, "ldexp", Args().d(1.0).u(5000))) && err(e) == kErange);
    clear_err(e);
    CHECK(run_double(e, "ldexp", Args().d(1.0).u(static_cast<uint32_t>(-5000))) == 0.0 && err(e) == kErange);
    clear_err(e);
    NEAR(run_double(e, "modf", Args().d(-3.75).u(kPtr)), -0.75);
    {
        const uint64_t bits = (uint64_t(e.mem.r32(kPtr + 4u)) << 32) | e.mem.r32(kPtr);
        double whole = 0.0;
        std::memcpy(&whole, &bits, sizeof whole);
        NEAR(whole, -3.0);
    }
    NEAR(run_double(e, "modf", Args().d(5.0).u(kPtr)), 0.0);
    CHECK(e.mem.r32(kPtr) == dwords(5.0, false) && e.mem.r32(kPtr + 4u) == dwords(5.0, true));
    NEAR(run_double(e, "modf", Args().d(2.5).u(kEnd - 4u)), 0.5);  // only 4 of the 8 bytes are mapped
    CHECK(err(e) == kEinval);
    clear_err(e);

    // ---- rand, srand ----
    {
        static const uint32_t classic[10] = {41u, 18467u, 6334u, 26500u, 19169u, 15724u, 11478u, 29358u, 26962u, 24464u};
        call(e, "srand", Args().u(1));
        for (uint32_t v : classic) CHECK(call(e, "rand") == v);
        uint32_t model = 0x12345u;
        call(e, "srand", Args().u(0x12345u));
        for (int i = 0; i < 100; ++i) {
            model = model * 214013u + 2531011u;
            CHECK(call(e, "rand") == ((model >> 16) & 0x7fffu));
        }
        call(e, "srand", Args().u(1));
        CHECK(call(e, "rand") == 41u);  // reseeding restarts the sequence
    }

    // ---- sscanf ----
    auto scan = [&](const char* input, const char* format, std::vector<uint32_t> dests) -> uint32_t {
        put_c(e, kText, input);
        put_c(e, kFmt, format);
        Args a;
        a.u(kText).u(kFmt);
        for (uint32_t d : dests) a.u(d);
        clear_err(e);
        return call(e, "sscanf", a);
    };
    for (uint32_t at : {kD0, kD1, kD2, kD3}) for (uint32_t i = 0; i < 16; i += 4) e.mem.w32(at + i, 0xccccccccu);
    CHECK(scan("42 abc 3.5", "%d %s %f", {kD0, kD1, kD2}) == 3u);
    CHECK(e.mem.r32(kD0) == 42u && e.mem.read_cstr(kD1) == "abc" && e.mem.r32(kD2) == 0x40600000u);  // 3.5f
    CHECK(scan("  -17", "%d", {kD0}) == 1u && static_cast<int32_t>(e.mem.r32(kD0)) == -17);
    CHECK(scan("0x1F", "%x", {kD0}) == 1u && e.mem.r32(kD0) == 31u);
    CHECK(scan("ff", "%x", {kD0}) == 1u && e.mem.r32(kD0) == 255u);
    CHECK(scan("0x1f", "%i", {kD0}) == 1u && e.mem.r32(kD0) == 31u);
    CHECK(scan("017", "%i", {kD0}) == 1u && e.mem.r32(kD0) == 15u);
    CHECK(scan("10", "%i", {kD0}) == 1u && e.mem.r32(kD0) == 10u);
    CHECK(scan("17", "%o", {kD0}) == 1u && e.mem.r32(kD0) == 15u);
    CHECK(scan("4000000000", "%u", {kD0}) == 1u && e.mem.r32(kD0) == 4000000000u);
    CHECK(scan("12345", "%2d%2d", {kD0, kD1}) == 2u && e.mem.r32(kD0) == 12u && e.mem.r32(kD1) == 34u);
    CHECK(scan("ab", "%c%c", {kD0, kD1}) == 2u && e.mem.r8(kD0) == 'a' && e.mem.r8(kD1) == 'b');
    e.mem.write_bytes(kD0, "XXXXXXXX", 8);
    CHECK(scan("abcdef", "%3c", {kD0}) == 1u && e.mem.r8(kD0 + 2u) == 'c' && e.mem.r8(kD0 + 3u) == 'X');  // no terminator
    CHECK(scan("abcabxyz", "%[a-c]", {kD0}) == 1u && e.mem.read_cstr(kD0) == "abcab");
    CHECK(scan("foo,bar", "%[^,],%s", {kD0, kD1}) == 2u && e.mem.read_cstr(kD0) == "foo" && e.mem.read_cstr(kD1) == "bar");
    CHECK(scan("]x]a", "%[]x]", {kD0}) == 1u && e.mem.read_cstr(kD0) == "]x]");
    CHECK(scan("zzz", "%[a-c]", {kD0}) == 0u);
    CHECK(scan("1 2", "%*d %d", {kD0}) == 1u && e.mem.r32(kD0) == 2u);
    CHECK(scan("abc", "abc%n", {kD0}) == 0u && e.mem.r32(kD0) == 3u);
    CHECK(scan("12 ", "%d%n", {kD0, kD1}) == 1u && e.mem.r32(kD1) == 2u);
    CHECK(scan("", "%d", {kD0}) == kEof);
    CHECK(scan("   ", "%d", {kD0}) == kEof);
    CHECK(scan("x", "%d", {kD0}) == 0u);
    CHECK(scan("5", "%d %d", {kD0, kD1}) == 1u);
    CHECK(scan("a=5", "a=%d", {kD0}) == 1u && e.mem.r32(kD0) == 5u);
    CHECK(scan("b=5", "a=%d", {kD0}) == 0u);
    CHECK(scan("", "a", {}) == kEof);
    CHECK(scan("abc", "", {}) == 0u);
    CHECK(scan("50%", "%d%%", {kD0}) == 1u && e.mem.r32(kD0) == 50u);
    e.mem.w32(kD0, 0xccccccccu);
    CHECK(scan("70000", "%hd", {kD0}) == 1u && e.mem.r32(kD0) == 0xcccc1170u);  // 70000 & 0xffff == 0x1170, two bytes only
    e.mem.w32(kD0, 0xccccccccu);
    CHECK(scan("300", "%hhd", {kD0}) == 1u && e.mem.r32(kD0) == 0xcccccc2cu);
    CHECK(scan("-5", "%I64d", {kD0}) == 1u && e.mem.r32(kD0) == 0xfffffffbu && e.mem.r32(kD0 + 4u) == 0xffffffffu);
    CHECK(scan("5000000000", "%lld", {kD0}) == 1u && e.mem.r32(kD0) == 0x2a05f200u && e.mem.r32(kD0 + 4u) == 1u);
    CHECK(scan("2.5e2", "%lf", {kD0}) == 1u && e.mem.r32(kD0) == dwords(250.0, false) && e.mem.r32(kD0 + 4u) == dwords(250.0, true));
    e.mem.w32(kD0 + 4u, 0xccccccccu);
    CHECK(scan("1.5", "%f", {kD0}) == 1u && e.mem.r32(kD0) == 0x3fc00000u && e.mem.r32(kD0 + 4u) == 0xccccccccu);
    CHECK(scan("1e300", "%f", {kD0}) == 1u && e.mem.r32(kD0) == 0x7f800000u);  // beyond float range: infinity
    CHECK(scan("abcdef", "%3s", {kD0}) == 1u && e.mem.read_cstr(kD0) == "abc");
    CHECK(scan("1.5 x", "%e %s", {kD0, kD1}) == 2u && e.mem.read_cstr(kD1) == "x");
    CHECK(scan("12345678", "%p", {kD0}) == 1u && e.mem.r32(kD0) == 0x12345678u);
    CHECK(scan("5 6", "%d %d", {kD0, 0u}) == 1u && err(e) == kEinval);  // null destination stops the scan
    CHECK(scan("5 6", "%d %d", {kD0, kEnd - 2u}) == 1u && err(e) == kEinval);  // 2 of 4 bytes mapped
    CHECK(scan("abcdef", "%s", {kEnd - 3u}) == 0u && err(e) == kEinval);  // "abcdef" needs 7 bytes
    CHECK(scan("5", "%q", {kD0}) == 0u);  // unknown conversion
    clear_err(e);
    CHECK(call(e, "sscanf", Args().u(0).u(kFmt)) == kEof && err(e) == kEinval);
    clear_err(e);
    CHECK(call(e, "sscanf", Args().u(kText).u(kEnd)) == kEof && err(e) == kEinval);
    clear_err(e);

    // ---- character classes ----
    struct Ctype { int32_t ch; bool alnum, alpha, digit, space, xdigit; };
    const Ctype ctypes[] = {
        {'A', true, true, false, false, true}, {'g', true, true, false, false, false}, {'f', true, true, false, false, true},
        {'0', true, false, true, false, true}, {' ', false, false, false, true, false}, {'\n', false, false, false, true, false},
        {'\t', false, false, false, true, false}, {'!', false, false, false, false, false}, {0, false, false, false, false, false},
        {127, false, false, false, false, false}, {-1, false, false, false, false, false}, {200, false, false, false, false, false},
        {0x141, false, false, false, false, false},
    };
    for (const Ctype& t : ctypes) {
        const uint32_t ch = static_cast<uint32_t>(t.ch);
        CHECK((call(e, "isalnum", Args().u(ch)) != 0u) == t.alnum);
        CHECK((call(e, "isalpha", Args().u(ch)) != 0u) == t.alpha);
        CHECK((call(e, "isdigit", Args().u(ch)) != 0u) == t.digit);
        CHECK((call(e, "isspace", Args().u(ch)) != 0u) == t.space);
        CHECK((call(e, "isxdigit", Args().u(ch)) != 0u) == t.xdigit);
        CHECK(call(e, "isleadbyte", Args().u(ch)) == 0u);
    }
    CHECK(call(e, "isdigit", Args().u('7')) == 4u && call(e, "isspace", Args().u(' ')) == 8u && call(e, "isxdigit", Args().u('b')) == 0x80u);
    CHECK((call(e, "isalpha", Args().u('q')) & 0x103u) != 0u);
    struct Wctype { uint32_t wc; bool alpha, digit, space, punct; };
    const Wctype wctypes[] = {
        {'a', true, false, false, false}, {'Z', true, false, false, false}, {'5', false, true, false, false},
        {' ', false, false, true, false}, {'!', false, false, false, true}, {0x00e9u, true, false, false, false},
        {0x00d7u, false, false, false, true}, {0x00a0u, false, false, true, false}, {0x3042u, true, false, false, false},
        {0x4e00u, true, false, false, false}, {0xff10u, false, true, false, false}, {0x3000u, false, false, true, false},
        {0xff01u, false, false, false, true}, {0x0416u, true, false, false, false}, {0xffffu, false, false, false, false},
        {0x0001u, false, false, false, false}, {0x10041u, true, false, false, false},  // only the low 16 bits count
    };
    for (const Wctype& t : wctypes) {
        CHECK((call(e, "iswalpha", Args().u(t.wc)) != 0u) == t.alpha);
        CHECK((call(e, "iswdigit", Args().u(t.wc)) != 0u) == t.digit);
        CHECK((call(e, "iswspace", Args().u(t.wc)) != 0u) == t.space);
        CHECK((call(e, "iswpunct", Args().u(t.wc)) != 0u) == t.punct);
    }

    // ---- _vsnwprintf ----
    auto wprint = [&](const char16_t* format, std::vector<uint32_t> words, uint32_t count, uint32_t dst = kOut) -> uint32_t {
        put_w(e, kWide, format);
        put_va(e, kVa, words);
        clear_err(e);
        return call(e, "_vsnwprintf", Args().u(dst).u(count).u(kWide).u(kVa));
    };
    auto printed = [&](const char16_t* format, std::vector<uint32_t> words, const char16_t* result) {
        const std::u16string want(result);
        const uint32_t n = wprint(format, std::move(words), 128);
        CHECK(n == want.size());
        CHECK(read_w(e, kOut, static_cast<uint32_t>(want.size() + 1)) == want + std::u16string(1, u'\0'));
    };
    put_w(e, 0x2d200u, u"wide"); put_c(e, 0x2d280u, "narrow");
    printed(u"%d-%u", {static_cast<uint32_t>(-5), 7u}, u"-5-7");
    printed(u"%s|%hs|%S|%ls", {0x2d200u, 0x2d280u, 0x2d280u, 0x2d200u}, u"wide|narrow|narrow|wide");
    printed(u"%c%C%hc", {'A', 'B', 'C'}, u"ABC");
    printed(u"%5d|%-5d|%05d", {42u, 42u, 42u}, u"   42|42   |00042");
    printed(u"%x %X %o %%", {255u, 255u, 8u}, u"ff FF 10 %");
    printed(u"%.3f", {dwords(3.14159, false), dwords(3.14159, true)}, u"3.142");
    printed(u"%8.2f|", {dwords(3.14159, false), dwords(3.14159, true)}, u"    3.14|");
    printed(u"%*d|%-*d|", {6u, 42u, 6u, 42u}, u"    42|42    |");
    printed(u"%*d|", {static_cast<uint32_t>(-6), 42u}, u"42    |");  // a negative width left-justifies
    printed(u"%.2s", {0x2d200u}, u"wi");
    printed(u"%6s|%-6s|", {0x2d200u, 0x2d200u}, u"  wide|wide  |");
    printed(u"%s", {0u}, u"(null)");
    printed(u"%y", {}, u"%y");
    printed(u"a%lld", {0xfffffffbu, 0xffffffffu}, u"a-5");
    printed(u"%p", {0x1234u}, u"0x00001234");
    put_w(e, 0x2d300u, u"\u3042\u3044");
    printed(u"%s!", {0x2d300u}, u"\u3042\u3044!");  // non-ASCII wide text survives
    e.mem.w32(kPtr, 0xffffffffu);
    printed(u"abc%nX", {kPtr}, u"abcX");
    CHECK(e.mem.r32(kPtr) == 3u);
    // Count handling: truncation fills the buffer without a terminator and reports -1.
    e.mem.write_bytes(kOut, "\xaa\xaa\xaa\xaa\xaa\xaa\xaa\xaa\xaa\xaa\xaa\xaa\xaa\xaa", 14);
    CHECK(wprint(u"abcdef", {}, 3) == kEof);
    CHECK(read_w(e, kOut, 3) == u"abc" && e.mem.r(kOut + 6u, 2) == 0xaaaau);
    CHECK(wprint(u"abcdef", {}, 6) == 6u);  // exact fit: no terminator
    CHECK(read_w(e, kOut, 6) == u"abcdef" && e.mem.r(kOut + 12u, 2) == 0xaaaau);
    CHECK(wprint(u"abcdef", {}, 7) == 6u && e.mem.r(kOut + 12u, 2) == 0u);
    CHECK(wprint(u"", {}, 0) == 0u);
    CHECK(wprint(u"abcdef", {}, 0) == kEof);
    CHECK(wprint(u"abcdef", {}, 0, 0) == 6u);  // NULL buffer and zero count: length query
    CHECK(wprint(u"abcdef", {}, 5, 0) == kEof && err(e) == kEinval);
    CHECK(wprint(u"abcdef", {}, 4, kEnd - 6u) == kEof && err(e) == kEinval);  // 4 units need 8 bytes, 6 are mapped
    CHECK(wprint(u"ab", {}, 3, kEnd - 6u) == 2u && read_w(e, kEnd - 6u, 2) == u"ab");  // 3 units fit exactly
    // Bad inputs: nothing is written and the result is -1 with EINVAL.
    clear_err(e);
    CHECK(call(e, "_vsnwprintf", Args().u(kOut).u(16).u(0).u(kVa)) == kEof && err(e) == kEinval);
    clear_err(e);
    CHECK(call(e, "_vsnwprintf", Args().u(kOut).u(16).u(kEnd).u(kVa)) == kEof && err(e) == kEinval);
    CHECK(wprint(u"%d%d", {1u, 2u}, 16) == 2u);
    put_w(e, kWide, u"%d%d");
    e.mem.w32(kEnd - 4u, 9u);
    clear_err(e);
    CHECK(call(e, "_vsnwprintf", Args().u(kOut).u(16).u(kWide).u(kEnd - 4u)) == kEof && err(e) == kEinval);  // va_list ends early
    CHECK(wprint(u"%99999d", {1u}, 16) == kEof && err(e) == kEinval);  // width above the limit
    CHECK(wprint(u"%.99999s", {0x2d200u}, 16) == kEof);
    e.mem.w(kEnd - 2u, 'x', 2);  // one readable non-NUL unit, then unmapped memory
    CHECK(wprint(u"%s", {kEnd - 2u}, 16) == kEof && err(e) == kEinval);  // unterminated string at the end of memory

    // ---- __badioinfo, __pioinfo ----
    {
        const uint32_t bad = e.reg.data.at({"msvcrt.dll", "__badioinfo"}), pio = e.reg.data.at({"msvcrt.dll", "__pioinfo"});
        CHECK(ext::writable(e.mem, bad, 36) && ext::writable(e.mem, pio, 64 * 4));
        CHECK(e.mem.r32(bad) == 0xffffffffu && e.mem.r8(bad + 4u) == 0x80u);
        const uint32_t block = e.mem.r32(pio);
        CHECK(block != 0u && ext::writable(e.mem, block, 32 * 36));
        for (uint32_t slot = 1; slot < 64; ++slot) CHECK(e.mem.r32(pio + 4u * slot) == 0u);
        CHECK(e.mem.r32(block) == Host::H_STDIN && e.mem.r32(block + 36u) == Host::H_STDOUT && e.mem.r32(block + 72u) == Host::H_STDERR);
        CHECK(e.mem.r8(block + 4u) == 0x81u && e.mem.r8(block + 36u + 4u) == 0x81u && e.mem.r8(block + 72u + 4u) == 0x81u);
        CHECK(e.mem.r32(block + 3u * 36u) == 0xffffffffu && e.mem.r8(block + 3u * 36u + 4u) == 0u);
        CHECK(e.mem.r32(block + 31u * 36u) == 0xffffffffu);
        CHECK(call(e, "_get_osfhandle", Args().u(1)) == e.mem.r32(block + 36u));  // agrees with the existing fd mapping
    }

    std::printf("x86-msvcrt-ext: %d checks, %d failures\n", checks, failures);
    if (failures == 0) std::printf("X86-MSVCRT-EXT PASS\n");
    return failures ? 1 : 0;
}
