// SPDX-License-Identifier: GPL-3.0-or-later
// Offline contract test for x86_qt_and_misc_routes.h: all 65 exports are bound once by
// Guest::register_all, each has its calling convention, argument count and ordinal, and each is called.
// The routes that change guest control flow or the FPU run as real guest code.
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <map>
#include <set>
#include <string>
#include <vector>
#include "../host/x86/x86_qt_and_misc_routes.h"
using namespace x86;

static int checks, failures;
#define CHECK(value) do { ++checks; if (!(value)) { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #value); } } while (0)

namespace {
struct Export { const char* dll; const char* name; Conv conv; unsigned argc; uint16_t ordinal; };
constexpr Conv S = Conv::Stdcall, C = Conv::Cdecl;
constexpr Export kExports[] = {
    {"d3dx11_43.dll", "D3DX11CompileFromMemory", S, 13, 0},
    {"d3dcompiler_43.dll", "D3DReflect", S, 4, 0},
    {"wldap32.dll", "ldap_err2string", C, 1, 22}, {"wldap32.dll", "ldap_first_entry", C, 2, 26},
    {"wldap32.dll", "ldap_next_entry", C, 2, 27}, {"wldap32.dll", "ldap_get_dn", C, 2, 30},
    {"wldap32.dll", "ldap_first_attribute", C, 3, 32}, {"wldap32.dll", "ldap_next_attribute", C, 3, 33},
    {"wldap32.dll", "ldap_get_values_len", C, 3, 35}, {"wldap32.dll", "ldap_msgfree", C, 1, 41},
    {"wldap32.dll", "ldap_bind_s", C, 4, 45}, {"wldap32.dll", "ldap_unbind_s", C, 1, 46},
    {"wldap32.dll", "ldap_search_s", C, 7, 50}, {"wldap32.dll", "ldap_simple_bind_s", C, 3, 60},
    {"wldap32.dll", "ldap_value_free_len", C, 1, 79}, {"wldap32.dll", "ldap_init", C, 2, 143},
    {"wldap32.dll", "ldap_memfree", C, 1, 200}, {"wldap32.dll", "ldap_set_option", C, 3, 211},
    {"wldap32.dll", "ldap_sslinit", C, 3, 217}, {"wldap32.dll", "ber_free", C, 2, 301},
    {"wininet.dll", "InternetCanonicalizeUrlW", S, 4, 0}, {"wininet.dll", "InternetCloseHandle", S, 1, 0},
    {"wininet.dll", "InternetCrackUrlW", S, 4, 0}, {"wininet.dll", "InternetGetLastResponseInfoW", S, 3, 0},
    {"wininet.dll", "InternetOpenUrlW", S, 6, 0}, {"wininet.dll", "InternetOpenW", S, 5, 0},
    {"wininet.dll", "InternetQueryDataAvailable", S, 4, 0}, {"wininet.dll", "InternetQueryOptionW", S, 4, 0},
    {"wininet.dll", "InternetReadFile", S, 4, 0}, {"wininet.dll", "InternetSetFilePointer", S, 5, 0},
    {"wininet.dll", "InternetSetStatusCallbackW", S, 2, 0}, {"wininet.dll", "InternetWriteFile", S, 4, 0},
    {"msvcrt.dll", "_aligned_malloc", C, 2, 0}, {"msvcrt.dll", "_aligned_free", C, 1, 0},
    {"msvcrt.dll", "_strdup", C, 1, 0}, {"msvcrt.dll", "_ultoa", C, 3, 0}, {"msvcrt.dll", "sin", C, 2, 0},
    {"msvcrt.dll", "_close", C, 1, 0}, {"msvcrt.dll", "_endthreadex", C, 1, 0},
    {"msvcrt.dll", "_setjmp3", C, 2, 0}, {"msvcrt.dll", "longjmp", C, 2, 0},
    {"oleaut32.dll", "OleCreatePropertyFrame", S, 11, 417}, {"oleaut32.dll", "VarBstrCmp", S, 4, 314},
    {"oleaut32.dll", "VariantChangeType", S, 4, 12}, {"oleaut32.dll", "VariantChangeTypeEx", S, 5, 147},
    {"shlwapi.dll", "PathIsUNCW", S, 1, 0}, {"shlwapi.dll", "PathStripToRootW", S, 1, 0},
    {"shlwapi.dll", "UrlUnescapeW", S, 4, 0},
    {"vcomp140.dll", "_vcomp_for_static_simple_init", C, 6, 0}, {"vcomp140.dll", "_vcomp_for_static_end", C, 0, 0},
    {"vcomp140.dll", "_vcomp_fork", C, 3, 0},
    {"winspool.drv", "OpenPrinterW", S, 3, 0}, {"winspool.drv", "ClosePrinter", S, 1, 0},
    {"winspool.drv", "DocumentPropertiesW", S, 6, 0},
    {"iphlpapi.dll", "IcmpCreateFile", S, 0, 0}, {"iphlpapi.dll", "IcmpSendEcho", S, 8, 0},
    {"ole32.dll", "CoFreeUnusedLibraries", S, 0, 0}, {"ole32.dll", "StringFromIID", S, 2, 0},
    {"oleacc.dll", "CreateStdAccessibleObject", S, 4, 0}, {"oleacc.dll", "LresultFromObject", S, 3, 0},
    {"wmvcore.dll", "WMCreateReader", S, 3, 0}, {"wmvcore.dll", "WMCreateSyncReader", S, 3, 0},
    {"msacm32.dll", "acmStreamSize", S, 4, 0},
    {"msvcp140_1.dll", "_Aligned_get_default_resource", C, 0, 0},
    {"vulkan-1.dll", "vkGetInstanceProcAddr", S, 2, 0}};

constexpr uint32_t kStack = 0x2f000, kCode = 0x40000, kData = 0x4000, kSentinel = 0xDEADBEEFu;
constexpr uint32_t kNotImpl = 0x80004001u, kInvalidArg = 0x80070057u, kPointer = 0x80004003u;

struct Fixture {
    Memory mem; ThunkTable table; Host host; Registry reg; Guest guest{mem, host, reg}; Cpu cpu{mem, table};
    std::set<std::string> called;
    Fixture() {
        mem.map(0x1000, 0x30000, PROT_R | PROT_W); mem.map(TEB_ADDR, 0x1000, PROT_R | PROT_W);
        mem.map(kCode, 0x1000, PROT_R | PROT_W | PROT_X);
        table.capacity = 512;
        guest.cur_teb = 0x1000; guest.register_all();
        cpu.fs_base = 0x1000; mem.w32(0x1000, 0xffffffffu); cpu.reg[ESP] = kStack;
    }
    uint32_t call(const char* dll, const char* name, std::initializer_list<uint32_t> args) {
        called.insert(std::string(dll) + "!" + name);
        cpu.reg[ESP] = kStack;
        unsigned i = 0; for (uint32_t v : args) mem.w32(kStack + 4 + 4 * i++, v);
        return reg.map.at({dll, Registry::key_sym(name)}).fn(cpu);
    }
    uint32_t stub(const char* dll, const char* name) {
        called.insert(std::string(dll) + "!" + name);
        return table.add(reg.map.at({dll, Registry::key_sym(name)}));
    }
    uint32_t err() { return guest.last_error(); }
    void text(uint32_t at, const std::u16string& s) { qtmisc::put_units(guest, at, s); }
    std::u16string read(uint32_t at) { return guest.wstr(at); }
    void bytes(uint32_t at, const char* s) { mem.write_bytes(at, s, uint32_t(std::strlen(s) + 1)); }
};

struct Asm {
    std::vector<uint8_t> b;
    Asm& op(std::initializer_list<uint8_t> v) { b.insert(b.end(), v); return *this; }
    Asm& imm(uint32_t v) { for (int i = 0; i < 4; ++i) b.push_back(uint8_t(v >> (8 * i))); return *this; }
};

void test_table(Fixture& f) {
    static_assert(sizeof kExports / sizeof kExports[0] == 65, "65 exports");
    std::map<std::string, unsigned> per_dll;
    std::set<std::pair<std::string, std::string>> keys;
    for (const Export& e : kExports) {
        ++per_dll[e.dll];
        auto it = f.reg.map.find({e.dll, Registry::key_sym(e.name)});
        CHECK(it != f.reg.map.end());
        CHECK(keys.insert({e.dll, Registry::key_sym(e.name)}).second);
        CHECK(!f.reg.data.count({e.dll, Registry::key_sym(e.name)}));
        if (it == f.reg.map.end()) continue;
        CHECK(it->second.dll == e.dll && it->second.name == e.name);
        CHECK(it->second.conv == e.conv);
        CHECK(it->second.argc == e.argc);
        if (e.ordinal) {
            auto o = f.reg.ordinals.find({e.dll, e.ordinal});
            CHECK(o != f.reg.ordinals.end() && o->second == Registry::key_sym(e.name));
        }
    }
    CHECK(keys.size() == 65);
    for (const auto& d : per_dll) std::printf("%s %u\n", d.first.c_str(), d.second);
}

void test_compile_com_media(Fixture& f) {
    for (uint32_t i = 0; i < 3; ++i) f.mem.w32(kData + 4 * i, kSentinel);
    CHECK(f.call("d3dx11_43.dll", "D3DX11CompileFromMemory", {1, 4, 0, 0, 0, 0, 0, 0, 0, 0, kData, kData + 4, kData + 8}) == kNotImpl);
    CHECK(f.mem.r32(kData) == 0 && f.mem.r32(kData + 4) == 0 && f.mem.r32(kData + 8) == 0);
    CHECK(f.call("d3dx11_43.dll", "D3DX11CompileFromMemory", {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, kData, 0, 0}) == kInvalidArg);
    f.mem.w32(kData, kSentinel);
    CHECK(f.call("d3dcompiler_43.dll", "D3DReflect", {1, 4, 2, kData}) == kNotImpl && f.mem.r32(kData) == 0);
    CHECK(f.call("d3dcompiler_43.dll", "D3DReflect", {0, 4, 2, kData}) == kInvalidArg);

    CHECK(f.call("ole32.dll", "CoFreeUnusedLibraries", {}) == 0);
    const uint8_t iid[16] = {0x78, 0x56, 0x34, 0x12, 0xbc, 0x9a, 0xf0, 0xde, 0x01, 0x23, 0x45, 0x67, 0x89, 0xab, 0xcd, 0xef};
    f.mem.write_bytes(kData + 0x100, iid, 16);
    CHECK(f.call("ole32.dll", "StringFromIID", {kData + 0x100, kData}) == 0);
    const uint32_t text = f.mem.r32(kData);
    CHECK(f.read(text) == u"{12345678-9ABC-DEF0-0123-456789ABCDEF}" && f.guest.heap.size_of(text));
    f.call("ole32.dll", "CoTaskMemFree", {text});
    f.called.erase("ole32.dll!CoTaskMemFree");
    CHECK(f.call("ole32.dll", "StringFromIID", {0, kData}) == kInvalidArg);

    f.mem.w32(kData, kSentinel);
    CHECK(f.call("oleacc.dll", "CreateStdAccessibleObject", {1, 0, 2, kData}) == kNotImpl && f.mem.r32(kData) == 0);
    CHECK(f.call("oleacc.dll", "CreateStdAccessibleObject", {1, 0, 2, 0}) == kPointer);
    CHECK(f.call("oleacc.dll", "LresultFromObject", {1, 0, 2}) == kNotImpl);
    for (const char* name : {"WMCreateReader", "WMCreateSyncReader"}) {
        f.mem.w32(kData, kSentinel);
        CHECK(f.call("wmvcore.dll", name, {0, 0, kData}) == kNotImpl && f.mem.r32(kData) == 0);
    }
    f.mem.w32(kData, kSentinel);
    CHECK(f.call("msacm32.dll", "acmStreamSize", {1, 64, kData, 0}) == 5 && f.mem.r32(kData) == 0);
    CHECK(f.call("vulkan-1.dll", "vkGetInstanceProcAddr", {0, kData}) == 0);

    f.mem.w32(kData, kSentinel);
    CHECK(f.call("winspool.drv", "OpenPrinterW", {0, kData, 0}) == 0 && f.mem.r32(kData) == 0 && f.err() == 1801);
    CHECK(f.call("winspool.drv", "ClosePrinter", {1}) == 0 && f.err() == 6);
    CHECK(f.call("winspool.drv", "DocumentPropertiesW", {0, 0, 0, 0, 0, 0}) == 0xffffffffu);
    CHECK(f.call("iphlpapi.dll", "IcmpCreateFile", {}) == 0xffffffffu && f.err() == 50);
    CHECK(f.call("iphlpapi.dll", "IcmpSendEcho", {0, 0, 0, 0, 0, 0, 0, 0}) == 0 && f.err() == 6);
}

void test_ldap(Fixture& f) {
    const char* dll = "wldap32.dll";
    const uint32_t ld = f.call(dll, "ldap_init", {0, 389}), ssl = f.call(dll, "ldap_sslinit", {0, 636, 1});
    CHECK(ld && ssl && ld != ssl);
    CHECK(f.call(dll, "ldap_set_option", {ld, 0x11, kData}) == 0);
    CHECK(f.call(dll, "ldap_set_option", {0x1234, 0x11, kData}) == 0x59);
    CHECK(f.call(dll, "ldap_bind_s", {ld, 0, 0, 0}) == 0x51);
    CHECK(f.call(dll, "ldap_simple_bind_s", {ld, 0, 0}) == 0x51);
    f.mem.w32(kData, kSentinel);
    CHECK(f.call(dll, "ldap_search_s", {ld, 0, 0, 0, 0, 0, kData}) == 0x51 && f.mem.r32(kData) == 0);
    const uint32_t down = f.call(dll, "ldap_err2string", {0x51});
    CHECK(f.guest.str(down) == "Server Down" && f.call(dll, "ldap_err2string", {0x51}) == down);
    CHECK(f.guest.str(f.call(dll, "ldap_err2string", {0})) == "Success");
    const uint32_t unknown = f.call(dll, "ldap_err2string", {0x1234});
    CHECK(f.guest.str(unknown) == "Unknown Error" && f.call(dll, "ldap_err2string", {0x5678}) == unknown);
    CHECK(f.call(dll, "ldap_first_entry", {ld, 0}) == 0);
    CHECK(f.call(dll, "ldap_next_entry", {ld, 0}) == 0);
    CHECK(f.call(dll, "ldap_get_dn", {ld, 0}) == 0);
    f.mem.w32(kData, kSentinel);
    CHECK(f.call(dll, "ldap_first_attribute", {ld, 0, kData}) == 0 && f.mem.r32(kData) == 0);
    CHECK(f.call(dll, "ldap_next_attribute", {ld, 0, 0}) == 0);
    CHECK(f.call(dll, "ldap_get_values_len", {ld, 0, 0}) == 0);
    CHECK(f.call(dll, "ldap_msgfree", {0}) == 0);
    CHECK(f.call(dll, "ldap_value_free_len", {0}) == 0);
    CHECK(f.call(dll, "ldap_memfree", {0}) == 0);
    CHECK(f.call(dll, "ber_free", {0, 0}) == 0);
    CHECK(f.call(dll, "ldap_unbind_s", {ld}) == 0);
    CHECK(f.call(dll, "ldap_unbind_s", {ld}) == 0x59);
    CHECK(f.call(dll, "ldap_unbind_s", {ssl}) == 0);
}

void test_wininet(Fixture& f) {
    const char* dll = "wininet.dll";
    const uint32_t url = kData + 0x400, out = kData + 0x800, len = kData + 0x3f0, uc = kData + 0x100;
    const uint32_t session = f.call(dll, "InternetOpenW", {0, 1, 0, 0, 0});
    CHECK(session);
    f.text(url, u"http://example.invalid/");
    CHECK(f.call(dll, "InternetOpenUrlW", {session, url, 0, 0, 0, 0}) == 0 && f.err() == 12029);
    CHECK(f.call(dll, "InternetOpenUrlW", {99, url, 0, 0, 0, 0}) == 0 && f.err() == 6);
    CHECK(f.call(dll, "InternetSetStatusCallbackW", {session, 0x1234}) == 0);
    CHECK(f.call(dll, "InternetSetStatusCallbackW", {session, 0}) == 0x1234);
    CHECK(f.call(dll, "InternetSetStatusCallbackW", {99, 0}) == 0xffffffffu);
    f.mem.w32(len, kSentinel);
    CHECK(f.call(dll, "InternetQueryDataAvailable", {session, len, 0, 0}) == 0 && f.mem.r32(len) == 0 && f.err() == 12018);
    f.mem.w32(len, kSentinel);
    CHECK(f.call(dll, "InternetReadFile", {99, out, 16, len}) == 0 && f.mem.r32(len) == 0 && f.err() == 6);
    f.mem.w32(len, kSentinel);
    CHECK(f.call(dll, "InternetWriteFile", {99, out, 16, len}) == 0 && f.mem.r32(len) == 0);
    CHECK(f.call(dll, "InternetSetFilePointer", {99, 0, 0, 0, 0}) == 0xffffffffu && f.err() == 6);
    CHECK(f.call(dll, "InternetQueryOptionW", {0, 2, out, len}) == 0 && f.err() == 12009);
    f.mem.w32(len, 8); f.mem.w32(out, kSentinel);
    CHECK(f.call(dll, "InternetGetLastResponseInfoW", {kData, out, len}) == 1 && f.mem.r32(kData) == 0 && f.mem.r32(len) == 0);
    CHECK(f.call(dll, "InternetCloseHandle", {session}) == 1);
    CHECK(f.call(dll, "InternetCloseHandle", {session}) == 0 && f.err() == 6);

    f.text(url, u"  HTTP://Example.invalid/a/./b/../c d?q=1 ");
    f.mem.w32(len, 4);
    CHECK(f.call(dll, "InternetCanonicalizeUrlW", {url, out, len, 0}) == 0 && f.err() == 122);
    f.mem.w32(len, 200);
    CHECK(f.call(dll, "InternetCanonicalizeUrlW", {url, out, len, 0}) == 1);
    CHECK(f.read(out) == u"http://Example.invalid/a/c%20d?q=1" && f.mem.r32(len) == f.read(out).size());

    const std::u16string full = u"https://user:pw@host.invalid:8443/p%20q?x=1#f";
    f.text(url, full);
    // Pointer mode: every length set, every pointer null.
    for (uint32_t i = 0; i < 60; i += 4) f.mem.w32(uc + i, 0);
    f.mem.w32(uc, 60);
    for (uint32_t off : {8u, 20u, 32u, 40u, 48u, 56u}) f.mem.w32(uc + off, 1);
    CHECK(f.call(dll, "InternetCrackUrlW", {url, 0, 0, uc}) == 1);
    CHECK(f.mem.r32(uc + 12) == 4 && f.mem.r(uc + 24, 2) == 8443);
    auto part = [&](uint32_t off) {
        const uint32_t p = f.mem.r32(uc + off), n = f.mem.r32(uc + off + 4);
        return p ? f.read(p).substr(0, n) : std::u16string();
    };
    CHECK(part(4) == u"https" && part(16) == u"host.invalid" && part(28) == u"user" && part(36) == u"pw");
    CHECK(part(44) == u"/p%20q" && part(52) == u"?x=1#f");
    // Buffer mode with decoding, then a buffer that is too small.
    for (uint32_t i = 0; i < 60; i += 4) f.mem.w32(uc + i, 0);
    f.mem.w32(uc, 60); f.mem.w32(uc + 44, out); f.mem.w32(uc + 48, 64);
    CHECK(f.call(dll, "InternetCrackUrlW", {url, 0, 0x90000000u, uc}) == 1);
    CHECK(f.read(out) == u"/p q?x=1#f" && f.mem.r32(uc + 48) == 10);
    // Decoding with a later pointer-mode component fails before anything is written.
    f.mem.w32(uc + 8, 0); f.mem.w32(uc + 12, kSentinel); f.mem.w32(uc + 56, 1);
    f.mem.w32(uc + 48, 64); f.mem.w32(out, kSentinel);
    CHECK(f.call(dll, "InternetCrackUrlW", {url, 0, 0x90000000u, uc}) == 0 && f.err() == 87);
    CHECK(f.mem.r32(out) == kSentinel && f.mem.r32(uc + 48) == 64 && f.mem.r32(uc + 12) == kSentinel);
    f.mem.w32(uc + 56, 0);
    f.mem.w32(uc + 48, 2);
    CHECK(f.call(dll, "InternetCrackUrlW", {url, 0, 0, uc}) == 0 && f.err() == 122 && f.mem.r32(uc + 48) > 2);
    f.text(url, u"no scheme");
    CHECK(f.call(dll, "InternetCrackUrlW", {url, 0, 0, uc}) == 0 && f.err() == 12006);
    f.text(url, u"http://h:99999/");
    CHECK(f.call(dll, "InternetCrackUrlW", {url, 0, 0, uc}) == 0 && f.err() == 12005);
}

void test_crt(Fixture& f) {
    const char* dll = "msvcrt.dll";
    const uint32_t a = f.call(dll, "_aligned_malloc", {100, 64});
    CHECK(a && a % 64 == 0);
    const size_t blocks = f.guest.heap.blocks.size();
    f.call(dll, "_aligned_free", {a});
    CHECK(f.call(dll, "_aligned_malloc", {100, 64}) == a && f.guest.heap.blocks.size() <= blocks);
    f.call(dll, "_aligned_free", {a}); f.call(dll, "_aligned_free", {a}); f.call(dll, "_aligned_free", {0});
    CHECK(f.call(dll, "_aligned_malloc", {8, 3}) == 0 && f.mem.r32(f.guest.errno_ptr) == 22);
    CHECK(f.call(dll, "_aligned_malloc", {0xffffffffu, 16}) == 0 && f.mem.r32(f.guest.errno_ptr) == 12);

    f.bytes(kData, "copy me");
    const uint32_t dup = f.call(dll, "_strdup", {kData});
    CHECK(dup != kData && f.guest.str(dup) == "copy me" && f.call(dll, "_strdup", {0}) == 0);
    CHECK(f.call(dll, "_ultoa", {0xffffffffu, kData, 16}) == kData && f.guest.str(kData) == "ffffffff");
    f.call(dll, "_ultoa", {35, kData, 36});
    CHECK(f.guest.str(kData) == "z");
    f.call(dll, "_ultoa", {1, kData, 37});
    CHECK(f.guest.str(kData).empty());
    CHECK(f.call(dll, "_close", {1}) == 0);
    CHECK(f.call(dll, "_close", {1}) == 0xffffffffu && f.mem.r32(f.guest.errno_ptr) == 9);
    CHECK(f.call(dll, "_close", {7}) == 0xffffffffu);

    CHECK(f.call(dll, "_endthreadex", {3}) == 0 && f.guest.thread_exit_code == 3);
    f.guest.in_thread_body = true;
    bool exited = false;
    try { f.call(dll, "_endthreadex", {7}); } catch (const Guest::ThreadExit&) { exited = true; }
    f.guest.in_thread_body = false;
    CHECK(exited && f.guest.thread_exit_code == 7);

    // sin: the guest pops the x87 result with fstp.
    const double half_pi = 1.5707963267948966;
    uint64_t bits = 0; std::memcpy(&bits, &half_pi, 8);
    const uint32_t sin_stub = f.stub(dll, "sin");
    Asm s;
    s.op({0x68}).imm(uint32_t(bits >> 32)).op({0x68}).imm(uint32_t(bits)).op({0xB8}).imm(sin_stub)
     .op({0xFF, 0xD0, 0x83, 0xC4, 0x08, 0xB9}).imm(kData).op({0xDD, 0x19, 0xC3});
    f.mem.write_bytes(kCode, s.b.data(), uint32_t(s.b.size()));
    f.cpu.reg[ESP] = kStack;
    f.cpu.call(kCode, {});
    double result = 0; const uint64_t stored = f.mem.r64(kData); std::memcpy(&result, &stored, 8);
    CHECK(result == 1.0);

    // setjmp, clobber EBX and the stack, longjmp(0): returns 1 with EBX back.
    const uint32_t jb = kData + 0x200, set = f.stub(dll, "_setjmp3"), jump = f.stub(dll, "longjmp");
    Asm j;
    j.op({0x53, 0xBB}).imm(0x11111111u)                              // push ebx; mov ebx
     .op({0x6A, 0x00, 0x68}).imm(jb).op({0xB8}).imm(set).op({0xFF, 0xD0, 0x83, 0xC4, 0x08})
     .op({0x85, 0xC0, 0x75, 0x00});                                  // test eax; jnz done
    const size_t branch = j.b.size();
    j.op({0xBB}).imm(0x22222222u).op({0x83, 0xEC, 0x20, 0x6A, 0x00, 0x68}).imm(jb)
     .op({0xB8}).imm(jump).op({0xFF, 0xD0, 0xCC});
    j.b[branch - 1] = uint8_t(j.b.size() - branch);
    j.op({0x89, 0x1D}).imm(kData).op({0x5B, 0xC3});                  // mov [kData], ebx; pop ebx; ret
    f.mem.write_bytes(kCode + 0x100, j.b.data(), uint32_t(j.b.size()));
    f.cpu.reg[ESP] = kStack;
    CHECK(f.cpu.call(kCode + 0x100, {}) == 1);
    CHECK(f.mem.r32(kData) == 0x11111111u && f.cpu.reg[ESP] == kStack && f.mem.r32(0x1000) == 0xffffffffu);
}

// longjmp across host callbacks and out of SEH handlers, as real guest code.
void test_longjmp_unwind(Fixture& f) {
    const uint32_t jb = kData + 0x200, top = kCode + 0x300, jumper = kCode + 0x380, faulter = kCode + 0x3a0;
    const uint32_t set = f.stub("msvcrt.dll", "_setjmp3"), jump = f.stub("msvcrt.dll", "longjmp");
    // A 1-arg callback enters with a higher ESP than the 2-arg _setjmp3, so the ESP floor misses it.
    const uint32_t callback = f.table.add(Thunk{"test", "callback", C, 1, [&f, jb](Cpu& c) -> uint32_t {
        CHECK(f.mem.r32(jb + 16) < c.reg[ESP]);
        c.call(c.arg(0), {});
        return 0;
    }});
    auto load = [&](uint32_t at, const Asm& a) { f.mem.write_bytes(at, a.b.data(), uint32_t(a.b.size())); };
    Asm thrower, fault;
    thrower.op({0x6A, 0x01, 0x68}).imm(jb).op({0xB8}).imm(jump).op({0xFF, 0xD0, 0xCC});
    fault.op({0xA1}).imm(0).op({0xC3});                                        // mov eax, [0]
    load(jumper, thrower); load(faulter, fault);
    // Registers `jumper` as SEH handler, runs setjmp, then `body`; returns longjmp's value.
    auto run = [&](const Asm& body) {
        Asm a;
        a.op({0x68}).imm(jumper).op({0x64, 0xFF, 0x35}).imm(0).op({0x64, 0x89, 0x25}).imm(0)
         .op({0x6A, 0x00, 0x68}).imm(jb).op({0xB8}).imm(set).op({0xFF, 0xD0, 0x83, 0xC4, 0x08})
         .op({0x85, 0xC0, 0x75, uint8_t(body.b.size() + 1)});                   // test eax; jnz done
        a.b.insert(a.b.end(), body.b.begin(), body.b.end());
        a.op({0xCC, 0x64, 0x8F, 0x05}).imm(0).op({0x83, 0xC4, 0x04, 0xC3});      // done: unregister; ret
        load(top, a);
        f.cpu.reg[ESP] = kStack; f.mem.w32(0x1000, 0xffffffffu);
        uint32_t result = 0;
        try { result = f.cpu.call(top, {}); }
        catch (const Fault& e) { CHECK(std::string(e.what()).find("host callback frame") != std::string::npos); }
        f.mem.w32(0x1000, 0xffffffffu);
        return result;
    };
    auto through = [&](uint32_t fn) {
        Asm a;
        a.op({0x68}).imm(fn).op({0xB8}).imm(callback).op({0xFF, 0xD0, 0x83, 0xC4, 0x04});
        return a;
    };
    Asm direct;
    direct.op({0xA1}).imm(0);
    CHECK(run(through(jumper)) == 0);   // longjmp inside a callback: rejected
    CHECK(run(direct) == 1);            // longjmp from an SEH handler: resumes
    CHECK(run(through(faulter)) == 0);  // handler for a fault inside a callback: rejected
    CHECK(f.cpu.call_entry_esps.empty() && f.cpu.seh_frames.empty());
}

void test_oleaut(Fixture& f) {
    const char* dll = "oleaut32.dll";
    CHECK(f.call(dll, "OleCreatePropertyFrame", {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}) == kNotImpl);
    auto bstr = [&](const char16_t* s) { return qtmisc::new_bstr(f.guest, s); };
    const uint32_t lower = bstr(u"abc"), upper = bstr(u"ABC"), empty = bstr(u"");
    CHECK(f.call(dll, "VarBstrCmp", {lower, upper, 0, 0}) == 2);
    CHECK(f.call(dll, "VarBstrCmp", {lower, upper, 0, 1}) == 1);
    CHECK(f.call(dll, "VarBstrCmp", {upper, lower, 0, 0}) == 0);
    CHECK(f.call(dll, "VarBstrCmp", {0, empty, 0, 0}) == 1);

    const uint32_t src = kData, dst = kData + 32;
    auto set = [&](uint32_t vt, uint64_t value) {
        for (uint32_t i = 0; i < 32; i += 4) { f.mem.w32(src + i, 0); f.mem.w32(dst + i, 0); }
        f.mem.w(src, vt, 2); f.mem.w64(src + 8, value);
    };
    auto change = [&](uint32_t to, uint32_t flags = 0) { return f.call(dll, "VariantChangeType", {dst, src, flags, to}); };
    set(3, uint32_t(-42));
    CHECK(change(8) == 0 && f.mem.r(dst, 2) == 8 && f.read(f.mem.r32(dst + 8)) == u"-42");
    CHECK(f.call(dll, "VariantChangeType", {dst, dst, 0, 2}) == 0 && f.mem.r(dst + 8, 2) == 0xffd6u);
    set(8, bstr(u" 2.5 "));
    CHECK(change(3) == 0 && f.mem.r32(dst + 8) == 2);  // round half to even
    double value = 0; uint64_t bits = 0;
    CHECK(change(5) == 0); bits = f.mem.r64(dst + 8); std::memcpy(&value, &bits, 8); CHECK(value == 2.5);
    CHECK(change(4) == 0 && f.mem.r32(dst + 8) == 0x40200000u);
    set(3, 70000);
    CHECK(change(2) == 0x8002000Au && change(18) == 0x8002000Au && change(19) == 0 && f.mem.r32(dst + 8) == 70000);
    set(11, 0xffff);
    CHECK(change(8, 2) == 0 && f.read(f.mem.r32(dst + 8)) == u"True");
    CHECK(change(18) == 0 && f.mem.r32(dst + 8) == 0xffff);
    set(8, bstr(u"false"));
    CHECK(change(11) == 0 && f.mem.r32(dst + 8) == 0);
    set(8, bstr(u"nope"));
    CHECK(change(3) == 0x80020005u);
    set(0, 0);
    CHECK(change(3) == 0 && f.mem.r32(dst + 8) == 0);
    CHECK(change(1) == 0 && f.mem.r(dst, 2) == 1);
    set(3, 1);
    CHECK(change(9) == 0x80020005u && change(1) == 0x80020005u);
    CHECK(f.call(dll, "VariantChangeType", {0, src, 0, 3}) == kInvalidArg);
}

// VariantChangeTypeEx: the VariantChangeType conversions with lcid at argument 2, flags at 3 and vt at 4.
void test_variant_change_type_ex(Fixture& f) {
    const char* dll = "oleaut32.dll";
    const uint32_t src = kData + 0x80, dst = kData + 0xc0, lcid = 0x0409, other_lcid = 0x0c09;
    auto bstr = [&](const char16_t* s) { return qtmisc::new_bstr(f.guest, s); };
    auto set = [&](uint32_t vt, uint64_t value) {
        for (uint32_t i = 0; i < 32; i += 4) { f.mem.w32(src + i, 0); f.mem.w32(dst + i, 0); }
        f.mem.w(src, vt, 2); f.mem.w64(src + 8, value);
    };
    auto ex = [&](uint32_t d, uint32_t s, uint32_t locale, uint32_t flags, uint32_t to) {
        return f.call(dll, "VariantChangeTypeEx", {d, s, locale, flags, to});
    };
    // Ordinal 147 reaches the same routine as the name.
    auto by_ordinal = [&](std::initializer_list<uint32_t> args) {
        f.cpu.reg[ESP] = kStack;
        unsigned i = 0; for (uint32_t v : args) f.mem.w32(kStack + 4 + 4 * i++, v);
        return f.reg.map.at({dll, f.reg.ordinals.at({dll, 147})}).fn(f.cpu);
    };

    set(3, uint32_t(-42));
    CHECK(ex(dst, src, lcid, 0, 8) == 0 && f.mem.r(dst, 2) == 8 && f.read(f.mem.r32(dst + 8)) == u"-42");
    set(3, uint32_t(-42));
    CHECK(by_ordinal({dst, src, lcid, 0, 8}) == 0 && f.read(f.mem.r32(dst + 8)) == u"-42");
    CHECK(ex(dst, src, other_lcid, 0, 8) == 0 && f.read(f.mem.r32(dst + 8)) == u"-42");

    // A non-zero lcid does not change the parse: an I4 read from a BSTR with a different locale is the same value.
    set(8, bstr(u" 2.5 "));
    CHECK(ex(dst, src, other_lcid, 0, 3) == 0 && f.mem.r32(dst + 8) == 2);
    set(8, bstr(u" 2.5 "));
    CHECK(ex(dst, src, lcid, 0, 3) == 0 && f.mem.r32(dst + 8) == 2);

    // flags reach the BSTR conversion (VARIANT_ALPHABOOL) and to reaches the target type.
    set(11, 0xffff);
    CHECK(ex(dst, src, lcid, 2, 8) == 0 && f.read(f.mem.r32(dst + 8)) == u"True");
    set(11, 0xffff);
    CHECK(ex(dst, src, lcid, 0, 8) == 0 && f.read(f.mem.r32(dst + 8)) == u"-1");
    set(3, 70000);
    CHECK(ex(dst, src, lcid, 0, 2) == 0x8002000Au && ex(dst, src, lcid, 0, 19) == 0 && f.mem.r32(dst + 8) == 70000);

    // VT_EMPTY converts to zero; an unlisted target is a type mismatch.
    set(0, 0);
    CHECK(ex(dst, src, lcid, 0, 3) == 0 && f.mem.r32(dst + 8) == 0);
    set(3, 1);
    CHECK(ex(dst, src, lcid, 0, 14) == 0x80020005u);

    // Null arguments are rejected before any conversion.
    CHECK(ex(0, src, lcid, 0, 3) == kInvalidArg && ex(dst, 0, lcid, 0, 3) == kInvalidArg);

    // stdcall: five dwords are popped on return, so ESP after the call equals ESP before the pushes.
    set(3, uint32_t(-42));
    const uint32_t stub = f.stub(dll, "VariantChangeTypeEx"), esp_before = kData + 0x300, esp_after = kData + 0x304;
    Asm b;
    b.op({0x89, 0x25}).imm(esp_before);                                 // mov [esp_before], esp
    for (uint32_t v : {8u, 0u, lcid, src, dst}) b.op({0x68}).imm(v);   // push vt, flags, lcid, src, dst
    b.op({0xB8}).imm(stub).op({0xFF, 0xD0})                             // mov eax, stub; call eax
     .op({0x89, 0x25}).imm(esp_after).op({0xC3});                       // mov [esp_after], esp; ret
    f.mem.write_bytes(kCode + 0x200, b.b.data(), uint32_t(b.b.size()));
    f.mem.w32(esp_before, 0); f.mem.w32(esp_after, 0xdeadbeefu);
    f.cpu.reg[ESP] = kStack;
    CHECK(f.cpu.call(kCode + 0x200, {}) == 0 && f.mem.r32(esp_before) != 0 && f.mem.r32(esp_after) == f.mem.r32(esp_before));
    CHECK(f.read(f.mem.r32(dst + 8)) == u"-42");
}

void test_shell(Fixture& f) {
    const char* dll = "shlwapi.dll";
    const uint32_t in = kData, out = kData + 0x400, len = kData + 0x3f0;
    auto unc = [&](const std::u16string& s) { f.text(in, s); return f.call(dll, "PathIsUNCW", {in}); };
    CHECK(unc(u"\\\\server\\share") == 1 && unc(u"\\\\?\\UNC\\server") == 1);
    CHECK(unc(u"C:\\x") == 0 && unc(u"\\\\?\\C:\\x") == 0);
    auto strip = [&](const std::u16string& s, const std::u16string& want, uint32_t ok) {
        f.text(in, s);
        CHECK(f.call(dll, "PathStripToRootW", {in}) == ok && f.read(in) == want);
    };
    strip(u"X:\\a\\b", u"X:\\", 1);
    strip(u"\\\\server\\share\\a\\b", u"\\\\server\\share", 1);
    strip(u"relative\\a", u"", 0);
    f.text(in, u"a%20b%zz%");
    f.mem.w32(len, 2);
    CHECK(f.call(dll, "UrlUnescapeW", {in, out, len, 0}) == kPointer && f.mem.r32(len) == 8);
    CHECK(f.call(dll, "UrlUnescapeW", {in, out, len, 0}) == 0 && f.read(out) == u"a b%zz%" && f.mem.r32(len) == 7);
    CHECK(f.call(dll, "UrlUnescapeW", {in, 0, 0, 0x00100000u}) == 0 && f.read(in) == u"a b%zz%");
    f.text(in, u"%C3%A9?%20");
    CHECK(f.call(dll, "UrlUnescapeW", {in, 0, 0, 0x02140000u}) == 0 && f.read(in) == u"\u00e9?%20");
    CHECK(f.call(dll, "UrlUnescapeW", {in, 0, 0, 0}) == kInvalidArg);
}

void test_openmp_pmr(Fixture& f) {
    const char* omp = "vcomp140.dll";
    f.call(omp, "_vcomp_for_static_simple_init", {3, 90, 1, 1, kData, kData + 4});
    CHECK(f.mem.r32(kData) == 3 && f.mem.r32(kData + 4) == 90);
    f.call(omp, "_vcomp_for_static_simple_init", {3, 90, 0, 1, kData, kData + 4});
    CHECK(f.mem.r32(kData) == 3 && f.mem.r32(kData + 4) == 90);
    CHECK(f.call(omp, "_vcomp_for_static_end", {}) == 0);

    // wrapper(a, b): [kData] += a * 1000 + b
    Asm w;
    w.op({0x69, 0x44, 0x24, 0x04}).imm(1000).op({0x03, 0x44, 0x24, 0x08, 0x01, 0x05}).imm(kData).op({0xC3});
    f.mem.write_bytes(kCode + 0x200, w.b.data(), uint32_t(w.b.size()));
    const uint32_t fork = f.stub(omp, "_vcomp_fork");
    f.mem.w32(kData, 0);
    f.cpu.reg[ESP] = kStack;
    f.cpu.call(fork, {1, 2, kCode + 0x200, 7, 9});
    CHECK(f.mem.r32(kData) == 7009 && f.cpu.reg[ESP] == kStack);

    // A thunk page that fills up halfway through the vtable leaves no stubs or heap block behind.
    const size_t stubs = f.table.entries.size();
    auto used = [&] { size_t n = 0; for (const auto& b : f.guest.heap.blocks) n += !b.free; return n; };
    const size_t live = used();
    f.table.capacity = uint32_t(stubs + 2);
    bool full = false;
    try { f.call("msvcp140_1.dll", "_Aligned_get_default_resource", {}); } catch (const std::runtime_error&) { full = true; }
    CHECK(full && f.table.entries.size() == stubs && used() == live);
    f.table.capacity = 512;

    const uint32_t res = f.call("msvcp140_1.dll", "_Aligned_get_default_resource", {});
    CHECK(res && f.call("msvcp140_1.dll", "_Aligned_get_default_resource", {}) == res);
    const uint32_t vtable = f.mem.r32(res);
    CHECK(vtable == res + 8 && f.mem.r32(vtable - 4) == 0);
    auto method = [&](uint32_t slot, std::initializer_list<uint32_t> args) {
        f.cpu.reg[ESP] = kStack; f.cpu.reg[ECX] = res;
        return f.cpu.call(f.mem.r32(vtable + slot * 4), args);
    };
    const uint32_t p = method(1, {48, 32});
    CHECK(p && p % 32 == 0);
    method(2, {p, 48, 32});
    CHECK(method(1, {48, 32}) == p);
    CHECK(method(3, {res}) == 1 && method(3, {res + 4}) == 0);
    CHECK(method(0, {0}) == res);
}
}  // namespace

int main() {
    Fixture f;
    test_table(f);
    test_compile_com_media(f);
    test_ldap(f);
    test_wininet(f);
    test_crt(f);
    test_longjmp_unwind(f);
    test_oleaut(f);
    test_shell(f);
    test_openmp_pmr(f);
    // Last: its heap allocations and frees would otherwise shift the first-fit placement test_openmp_pmr relies on.
    test_variant_change_type_ex(f);
    for (const Export& e : kExports) {
        const bool used = f.called.count(std::string(e.dll) + "!" + e.name) != 0;
        if (!used) std::printf("not exercised: %s!%s\n", e.dll, e.name);
        CHECK(used);
    }
    std::printf("x86 qt/misc routes: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
