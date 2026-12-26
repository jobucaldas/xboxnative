// SPDX-License-Identifier: GPL-3.0-or-later
// Offline check of PE32 delay-import descriptors in VA form (grAttrs bit 0 clear), rejection of
// VAs outside the image, and the VC++ 2005 (msvcr80, msvcp80) donor routing policy.
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>
#include "../host/wxl_pe32.h"
#include "../host/x86/x86_pe.h"
using namespace x86;

static int failures = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #cond); ++failures; } } while (0)

namespace {
const uint32_t kBase = 0x00400000;  // preferred ImageBase
const uint32_t kImage = 0x2000;     // SizeOfImage
const uint32_t kDesc = 0x1100, kInt = 0x1200, kIat = 0x1240, kHint = 0x1300, kName = 0x1400, kHmod = 0x1500;

struct Delay { uint32_t attrs, name, hmod, iat, ints, bound, unload; };

void put(std::vector<uint8_t>& f, size_t p, uint32_t v, unsigned n = 4) {
    for (unsigned i = 0; i < n; ++i) f[p + i] = uint8_t(v >> (8 * i));
}
// File offset of an RVA inside the single .idata section (VA 0x1000, raw 0x200, 0x600 bytes).
size_t at(uint32_t rva) { return 0x200 + (rva - 0x1000); }

// Minimal PE32: one section, one delay descriptor, one by-name and one by-ordinal thunk.
std::vector<uint8_t> makePe(const Delay& d) {
    std::vector<uint8_t> f(0x800, 0);
    put(f, 0, 0x5a4d, 2); put(f, 0x3c, 0x80);
    put(f, 0x80, 0x4550); put(f, 0x84, 0x14c, 2); put(f, 0x86, 1, 2); put(f, 0x94, 0xe0, 2);
    put(f, 0x98, 0x10b, 2); put(f, 0xb4, kBase); put(f, 0xb8, 0x1000); put(f, 0xbc, 0x200);
    put(f, 0xd0, kImage); put(f, 0xd4, 0x200); put(f, 0xf4, 16);
    put(f, 0x160, kDesc); put(f, 0x164, 64);                                   // DataDirectory[13]
    put(f, 0x180, 0x600); put(f, 0x184, 0x1000); put(f, 0x188, 0x600); put(f, 0x18c, 0x200);  // .idata
    size_t desc = at(kDesc);
    put(f, desc + 0, d.attrs); put(f, desc + 4, d.name);  put(f, desc + 8, d.hmod);
    put(f, desc + 12, d.iat);  put(f, desc + 16, d.ints); put(f, desc + 20, d.bound);
    put(f, desc + 24, d.unload);
    for (uint32_t t : {kInt, kIat}) { put(f, at(t), kHint); put(f, at(t) + 4, 0x80000005u); }
    memcpy(&f[at(kHint) + 2], "msvcr80_fn", 10);
    memcpy(&f[at(kName)], "MSVCR80.dll", 11);
    return f;
}

bool mapImage(const std::vector<uint8_t>& file, wxl::Pe32& pe, std::string& error) {
    try { pe.map(file); return true; } catch (const std::runtime_error& e) { error = e.what(); return false; }
}
}  // namespace

int main() {
    const uint32_t kVa = kBase;
    const Delay rvaForm{1, kName, kHmod, kIat, kInt, 0, 0};
    const Delay vaForm{0, kVa + kName, kVa + kHmod, kVa + kIat, kVa + kInt, 0, 0};
    const std::set<std::pair<std::string, std::string>> expected{
        {"msvcr80.dll", "msvcr80_fn"}, {"msvcr80.dll", "#5"}};

    // A VA-form descriptor resolves to the same imports as its RVA-form twin.
    wxl::Pe32 rva, va; std::string error;
    CHECK(mapImage(makePe(rvaForm), rva, error));
    CHECK(mapImage(makePe(vaForm), va, error));
    CHECK(rva.imports == expected);
    CHECK(va.imports == expected);

    // Zero pINT falls back to the IAT; in-image pBoundIAT and pUnloadIAT are accepted.
    wxl::Pe32 fallback, bounds;
    CHECK(mapImage(makePe({0, kVa + kName, 0, kVa + kIat, 0, 0, 0}), fallback, error));
    CHECK(fallback.imports == expected);
    CHECK(mapImage(makePe({0, kVa + kName, kVa + kHmod, kVa + kIat, kVa + kInt, kVa + kIat, kVa + kHmod}), bounds, error));
    CHECK(bounds.imports == expected);

    // Out-of-image or underflowing VAs are rejected cleanly, with the delay message.
    auto rejects = [&](const Delay& d, const char* why) {
        wxl::Pe32 pe; std::string msg;
        bool ok = mapImage(makePe(d), pe, msg);
        if (ok || msg.find(why) == std::string::npos) {
            std::printf("FAIL reject '%s': %s\n", why, ok ? "accepted" : msg.c_str());
            ++failures;
        }
    };
    rejects({0, kVa + kName, kVa + kHmod, kBase - 4, kVa + kInt, 0, 0}, "PE32 delay VA outside image");   // pIAT underflow
    rejects({0, 0x1000, kVa + kHmod, kVa + kIat, kVa + kInt, 0, 0}, "PE32 delay VA outside image");       // szName below base
    rejects({0, kVa + kName, kVa + kImage, kVa + kIat, kVa + kInt, 0, 0}, "PE32 delay VA outside image"); // phmod at end
    rejects({0, kVa + kName, kVa + kHmod, kVa + kIat, kVa + kInt, kVa + kImage, 0}, "PE32 delay VA outside image");   // pBoundIAT
    rejects({0, kVa + kName, kVa + kHmod, kVa + kIat, kVa + kInt, 0, 0xFFFFFFF0u}, "PE32 delay VA outside image");    // pUnloadIAT wraps
    rejects({0, kVa + kName, kVa + kHmod, kVa + kIat, kVa + kImage + 0x100, 0, 0}, "PE32 delay VA outside image");    // pINT past end
    rejects({0, kVa + kName, kVa + kHmod, 0, kVa + kInt, 0, 0}, "PE32 missing IAT");                                 // zero pIAT
    rejects({2, kVa + kName, kVa + kHmod, kVa + kIat, kVa + kInt, 0, 0}, "PE32 delay descriptor attributes unsupported");

    // VC++ 2005 donors follow the VC90/VC100 policy: runtime DLL names, app-local block, game dir then runtime.
    CHECK(is_vc80_dll("msvcr80.dll") && is_vc80_dll("MSVCP80.DLL"));
    CHECK(!is_vc80_dll("msvcr90.dll") && !is_vc80_dll("msvcr800.dll"));
    CHECK(is_x86_runtime_dll("msvcr80.dll") && is_x86_runtime_dll("MSVCP80.DLL"));
    CHECK(!is_x86_runtime_dll("msvcr800.dll") && !is_x86_runtime_dll("msvcrt.dll"));
    CHECK(is_app_local_dll_blocked("msvcr80.dll") && is_app_local_dll_blocked("msvcp80.dll"));

    std::vector<std::string> logged;
    DllOriginLogger log = [&logged](const std::string& name, const char* origin) {
        logged.push_back(name + "@" + origin);
    };
    const std::vector<uint8_t> gameBytes = {1}, runtimeBytes = {2, 2};
    DllReader game = [&](const std::string& name) {
        return name == "msvcr80.dll" ? gameBytes : std::vector<uint8_t>{};
    };
    DllReader runtime = [&](const std::string& name) {
        return name == "msvcr80.dll" || name == "msvcp80.dll" ? runtimeBytes : std::vector<uint8_t>{};
    };
    DllSource source = make_vc110_vc120_source(game, runtime, log);
    CHECK(source("msvcr80.dll") == gameBytes);     // game dir wins
    CHECK(source("msvcp80.dll") == runtimeBytes);  // runtime/x86 fallback
    CHECK(source("msvcrt.dll").empty());           // not a donor, never read
    CHECK(logged.size() == 2);
    if (logged.size() == 2) {
        CHECK(logged[0] == "msvcr80.dll@game dir");
        CHECK(logged[1] == "msvcp80.dll@runtime");
    }

    if (failures == 0) std::printf("X86-VA-DELAY-VC80 PASS\n");
    return failures ? 1 : 0;
}
