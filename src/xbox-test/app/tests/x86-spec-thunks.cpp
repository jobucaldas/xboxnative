// SPDX-License-Identifier: GPL-3.0-or-later
// Wine .spec thunk signatures (x86_spec_generated.h, from src/tools/gen-x86-spec-thunks.py):
//  1. every allowlisted signature agrees with the hand-written route registered for it
//     (same calling convention, same stack-slot count), so a route whose arity drifts from
//     Wine's declaration fails here instead of unbalancing a guest's stack;
//  2. the generated typed binders decode every argument from the right stack slot and
//     return in EAX / EDX:EAX, against a recording handler.
#include <cctype>
#include <cstdio>
#include <string>
#include "../host/x86/x86_guest.h"
#include "../host/x86/x86_spec_generated.h"
using namespace x86;
using namespace x86::spec;
static int checks, failures;
#define CHECK(x) do { ++checks; if (!(x)) { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #x); } } while (0)

static std::string lower(std::string s) { for (auto& ch : s) ch = char(std::tolower((unsigned char)ch)); return s; }

static void test_table_against_registry() {
    Memory mem; Host host; Registry reg; Guest guest(mem, host, reg);
    guest.register_all();
    CHECK(kSignatureCount >= 80);  // a vacuous table must not pass
    std::string previous;
    unsigned routed = 0;
    for (const Signature& sig : kSignatures) {
        const std::string key = std::string(sig.dll) + "!" + lower(sig.name);
        CHECK(previous < key);  // sorted by (dll, lowercase name), no duplicates
        previous = key;
        auto route = reg.map.find({sig.dll, Registry::key_sym(sig.name)});
        if (route == reg.map.end()) { std::printf("FAIL no route registered for %s!%s\n", sig.dll, sig.name); ++failures; ++checks; continue; }
        ++routed;
        const Thunk& thunk = route->second;
        if (thunk.conv != sig.conv || thunk.argc != sig.slots) {
            std::printf("FAIL %s!%s: route is %s/%u slots, Wine's spec says %s/%u slots\n", sig.dll, sig.name,
                        thunk.conv == Conv::Stdcall ? "stdcall" : "cdecl", thunk.argc,
                        sig.conv == Conv::Stdcall ? "stdcall" : "cdecl", unsigned(sig.slots));
            ++failures;
        }
        ++checks;
        CHECK(thunk.name == sig.name);  // the canonical casing a fault label shows
    }
    CHECK(routed == kSignatureCount);
}

struct Recorder {
    int32_t i[12] = {}; uint32_t p[4] = {}; int64_t wide = 0; bool flag = true; uint32_t calls = 0;
    void Sleep(Cpu&, int32_t ms) { i[0] = ms; ++calls; }
    uint64_t GetTickCount64(Cpu&) { return 0x1122334455667788ull; }
    bool QueryPerformanceCounter(Cpu&, GuestPtr out) { p[0] = out.addr; return flag; }
    GuestPtr VirtualAlloc(Cpu&, GuestPtr address, int32_t size, int32_t type, int32_t protect) {
        p[0] = address.addr; i[0] = size; i[1] = type; i[2] = protect; return GuestPtr{0x60000000u};
    }
    int64_t _lseeki64(Cpu&, int32_t fd, int64_t offset, int32_t origin) { i[0] = fd; wide = offset; i[1] = origin; return -1; }
    GuestPtr memcpy(Cpu&, GuestPtr dst, GuestPtr src, int32_t count) { p[0] = dst.addr; p[1] = src.addr; i[0] = count; return dst; }
    uint32_t CallWindowProcW(Cpu&, GuestPtr proc, int32_t hwnd, int32_t message, int32_t wp, int32_t lp) {
        p[0] = proc.addr; i[0] = hwnd; i[1] = message; i[2] = wp; i[3] = lp; return 0xCAFEF00Du;
    }
    uint32_t wsprintfA(Cpu&, GuestStr buffer, GuestStr format) { p[0] = buffer.addr; p[1] = format.addr; return 17; }
    bool BitBlt(Cpu&, int32_t a, int32_t b, int32_t c, int32_t d, int32_t e, int32_t f, int32_t g, int32_t h, int32_t k) {
        i[0] = a; i[1] = b; i[2] = c; i[3] = d; i[4] = e; i[5] = f; i[6] = g; i[7] = h; i[8] = k; return true;
    }
    uint32_t CreateWindowExW(Cpu&, int32_t ex, GuestWStr cls, GuestWStr name, int32_t style, int32_t x, int32_t y, int32_t w,
                             int32_t h, int32_t parent, int32_t menu, int32_t instance, GuestPtr param) {
        i[0] = ex; p[0] = cls.addr; p[1] = name.addr; i[1] = style; i[2] = x; i[3] = y; i[4] = w; i[5] = h;
        i[6] = parent; i[7] = menu; i[8] = instance; p[2] = param.addr; return 0xD0000001u;
    }
};
static void test_binders() {
    Memory mem; mem.map(0x1000, 0x10000, PROT_R | PROT_W);
    ThunkTable table; Registry reg; Recorder rec;
    bind_kernel32_Sleep(reg, rec); bind_kernel32_GetTickCount64(reg, rec); bind_kernel32_QueryPerformanceCounter(reg, rec);
    bind_kernel32_VirtualAlloc(reg, rec); bind_msvcrt__lseeki64(reg, rec); bind_msvcrt_memcpy(reg, rec);
    bind_user32_CallWindowProcW(reg, rec); bind_user32_wsprintfA(reg, rec); bind_gdi32_BitBlt(reg, rec); bind_user32_CreateWindowExW(reg, rec);
    Cpu cpu(mem, table); cpu.reg[ESP] = 0x8000; cpu.reg[EDX] = 0xAAAAAAAAu;
    auto call = [&](const char* dll, const char* name, std::initializer_list<uint32_t> args) {
        unsigned n = 0; for (uint32_t v : args) mem.w32(cpu.reg[ESP] + 4 + 4 * n++, v);
        const Thunk& t = reg.map.at({dll, Registry::key_sym(name)});
        for (const Signature& sig : kSignatures)  // the binder registered exactly what the table says
            if (std::string(sig.dll) == dll && std::string(sig.name) == name) { CHECK(t.conv == sig.conv && t.argc == sig.slots); }
        return t.fn(cpu);
    };
    CHECK(call("kernel32.dll", "Sleep", {uint32_t(-5)}) == 0 && rec.i[0] == -5 && rec.calls == 1);  // long is signed
    CHECK(call("kernel32.dll", "GetTickCount64", {}) == 0x55667788u && cpu.reg[EDX] == 0x11223344u);  // EDX:EAX
    CHECK(call("kernel32.dll", "QueryPerformanceCounter", {0x7000}) == 1 && rec.p[0] == 0x7000);
    rec.flag = false; CHECK(call("kernel32.dll", "QueryPerformanceCounter", {0x7008}) == 0); rec.flag = true;  // bool -> 0/1
    CHECK(call("kernel32.dll", "VirtualAlloc", {0x1234, 0x5000, 0x3000, 4}) == 0x60000000u && rec.p[0] == 0x1234 && rec.i[0] == 0x5000 && rec.i[1] == 0x3000 && rec.i[2] == 4);
    // int64 argument: low dword in the first slot, high dword in the next; the status after it is slot 3.
    CHECK(call("msvcrt.dll", "_lseeki64", {3, 0xFFFFFFF0u, 1, 2}) == 0xFFFFFFFFu && cpu.reg[EDX] == 0xFFFFFFFFu);
    CHECK(rec.i[0] == 3 && rec.wide == 0x1FFFFFFF0ll && rec.i[1] == 2);
    CHECK(call("msvcrt.dll", "memcpy", {0x7100, 0x7200, 64}) == 0x7100 && rec.p[0] == 0x7100 && rec.p[1] == 0x7200 && rec.i[0] == 64);
    CHECK(call("user32.dll", "CallWindowProcW", {0x401000, 0xD0000001u, 0x0401, 5, 100}) == 0xCAFEF00Du);
    CHECK(rec.p[0] == 0x401000 && rec.i[0] == int32_t(0xD0000001u) && rec.i[1] == 0x401 && rec.i[2] == 5 && rec.i[3] == 100);
    CHECK(call("user32.dll", "wsprintfA", {0x7300, 0x7400, 0xDEAD, 0xBEEF}) == 17 && rec.p[0] == 0x7300 && rec.p[1] == 0x7400);  // varargs: declared slots only
    CHECK(call("gdi32.dll", "BitBlt", {1, 2, 3, 4, 5, 6, 7, 8, 0xCC0020}) == 1);
    for (int32_t n = 0; n < 8; ++n) CHECK(rec.i[n] == n + 1);
    CHECK(rec.i[8] == 0xCC0020);
    CHECK(call("user32.dll", "CreateWindowExW", {0x40000, 0x7500, 0x7600, 0xCF0000, 10, 20, 300, 200, 0, 0, 0x400000, 0xC0FFEE}) == 0xD0000001u);
    CHECK(rec.i[0] == 0x40000 && rec.p[0] == 0x7500 && rec.p[1] == 0x7600 && rec.i[1] == 0xCF0000 && rec.i[2] == 10 && rec.i[3] == 20 && rec.i[4] == 300 && rec.i[5] == 200);
    CHECK(rec.i[6] == 0 && rec.i[7] == 0 && rec.i[8] == 0x400000 && rec.p[2] == 0xC0FFEE);
}
int main() {
    test_table_against_registry();
    test_binders();
    std::printf("x86-spec-thunks: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
