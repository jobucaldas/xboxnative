// SPDX-License-Identifier: GPL-3.0-or-later
// Offline check of PE32 delay imports in VA form (grAttrs bit 0 clear): the mapper on preferred and
// rebased, relocated images, rejection of VAs outside the image, resolve_delay_loaded on guest memory
// in both forms, and the VC++ 2005 (msvcr80, msvcp80) donor routing policy.
#include <cstdio>
#include <cstring>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>
#include "../host/wxl_pe32.h"
#include "../host/x86/x86_guest.h"
#include "../host/x86/x86_pe.h"
using namespace x86;

static int failures = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #cond); ++failures; } } while (0)

namespace {
const uint32_t kBase = 0x00400000;   // preferred ImageBase
const uint32_t kRebase = 0x10000000; // loaded at a different base, so the loader relocates
const uint32_t kImage = 0x2000;      // SizeOfImage
const uint32_t kDesc = 0x1100, kInt = 0x1200, kIat = 0x1240, kHint = 0x1300, kName = 0x1400, kHmod = 0x1500;
const uint32_t kRelocBlock = 0x1600;

struct PeDelay { uint32_t attrs, name, hmod, iat, ints, bound, unload; };

void setField(std::vector<uint8_t>& f, size_t p, uint32_t v, unsigned n = 4) {
    for (unsigned i = 0; i < n; ++i) f[p + i] = uint8_t(v >> (8 * i));
}
// File offset of an RVA in the single section (VA 0x1000, raw 0x200, 0x1000 bytes).
size_t fileOffset(uint32_t rva) { return 0x200 + (rva - 0x1000); }

// Minimal PE32 as stored on disk: one section, one delay descriptor, a by-name thunk holding `thunk`
// and a by-ordinal thunk, in both INT and IAT. With `relocs`, a base-relocation block lists the six
// descriptor addresses and the by-name thunks, as a linker emits for VA-form delay imports.
std::vector<uint8_t> makePe(const PeDelay& d, uint32_t thunk, bool relocs) {
    std::vector<uint8_t> f(0x1200, 0);
    setField(f, 0, 0x5a4d, 2); setField(f, 0x3c, 0x80);
    setField(f, 0x80, 0x4550); setField(f, 0x84, 0x14c, 2); setField(f, 0x86, 1, 2); setField(f, 0x94, 0xe0, 2);
    setField(f, 0x98, 0x10b, 2); setField(f, 0xb4, kBase); setField(f, 0xb8, 0x1000); setField(f, 0xbc, 0x200);
    setField(f, 0xd0, kImage); setField(f, 0xd4, 0x200); setField(f, 0xf4, 16);
    setField(f, 0x160, kDesc); setField(f, 0x164, 64);                          // DataDirectory[13]
    if (relocs) { setField(f, 0x120, kRelocBlock); setField(f, 0x124, 24); }   // DataDirectory[5]
    setField(f, 0x180, 0x1000); setField(f, 0x184, 0x1000); setField(f, 0x188, 0x1000); setField(f, 0x18c, 0x200);
    const size_t desc = fileOffset(kDesc);
    setField(f, desc + 0, d.attrs); setField(f, desc + 4, d.name);  setField(f, desc + 8, d.hmod);
    setField(f, desc + 12, d.iat);  setField(f, desc + 16, d.ints); setField(f, desc + 20, d.bound);
    setField(f, desc + 24, d.unload);
    for (uint32_t t : {kInt, kIat}) { setField(f, fileOffset(t), thunk); setField(f, fileOffset(t) + 4, 0x80000005u); }
    memcpy(&f[fileOffset(kHint) + 2], "msvcr80_fn", 10);
    memcpy(&f[fileOffset(kName)], "MSVCR80.dll", 11);
    if (relocs) {
        // A linker relocates only the addresses it wrote: non-zero descriptor fields and the by-name thunks.
        std::vector<uint32_t> slots;
        const uint32_t values[] = {d.name, d.hmod, d.iat, d.ints, d.bound, d.unload};
        for (unsigned i = 0; i < 6; ++i) if (values[i]) slots.push_back(kDesc + 4 + 4 * i);
        slots.push_back(kInt); slots.push_back(kIat);
        const size_t block = fileOffset(kRelocBlock);
        setField(f, block, 0x1000); setField(f, block + 4, uint32_t(8 + 2 * slots.size()));
        for (size_t i = 0; i < slots.size(); ++i) setField(f, block + 8 + 2 * i, (3u << 12) | (slots[i] & 0xfff), 2);
    }
    return f;
}

bool mapImage(const std::vector<uint8_t>& file, wxl::Pe32& pe, std::string& error, uint32_t base = 0) {
    try { pe.map(file, base); return true; } catch (const std::runtime_error& e) { error = e.what(); return false; }
}

// Guest-side owner image at kGuest: descriptor +0x100, INT +0x200, IAT +0x300, dll name +0x400,
// hint/name +0x500. The same bytes are placed in either form; VA fields are guest addresses.
const uint32_t kGuest = 0x40000000;
void pokeLE(Memory& mem, uint32_t addr, uint32_t v) {
    uint8_t b[4]; for (unsigned i = 0; i < 4; ++i) b[i] = uint8_t(v >> (8 * i));
    mem.write_bytes(addr, b, 4);
}
void pokeStr(Memory& mem, uint32_t addr, const char* s) { mem.write_bytes(addr, reinterpret_cast<const uint8_t*>(s), strlen(s) + 1); }
void buildOwner(Memory& mem, bool va) {
    auto F = [&](uint32_t rva) { return va ? kGuest + rva : rva; };
    pokeLE(mem, kGuest + 0x100, va ? 0 : 1);
    pokeLE(mem, kGuest + 0x104, F(0x400)); pokeLE(mem, kGuest + 0x108, 0);
    pokeLE(mem, kGuest + 0x10c, F(0x300)); pokeLE(mem, kGuest + 0x110, F(0x200));
    pokeLE(mem, kGuest + 0x114, 0);        pokeLE(mem, kGuest + 0x118, 0);
    pokeLE(mem, kGuest + 0x200, F(0x500)); pokeLE(mem, kGuest + 0x204, 0);
    pokeLE(mem, kGuest + 0x300, F(0x500)); pokeLE(mem, kGuest + 0x304, 0);
    pokeLE(mem, kGuest + 0x500, 0);        pokeStr(mem, kGuest + 0x502, "ExitProcess");
    pokeStr(mem, kGuest + 0x400, "KERNEL32.dll");
}
}  // namespace

int main() {
    const uint32_t kVa = kBase;
    const PeDelay rvaForm{1, kName, kHmod, kIat, kInt, 0, 0};
    const PeDelay vaForm{0, kVa + kName, kVa + kHmod, kVa + kIat, kVa + kInt, 0, 0};
    const std::set<std::pair<std::string, std::string>> expected{
        {"msvcr80.dll", "msvcr80_fn"}, {"msvcr80.dll", "#5"}};

    // A VA-form descriptor resolves to the same imports as its RVA-form twin.
    wxl::Pe32 rva, va, rebased; std::string error;
    CHECK(mapImage(makePe(rvaForm, kHint, false), rva, error));
    CHECK(mapImage(makePe(vaForm, kVa + kHint, false), va, error));
    CHECK(rva.imports == expected);
    CHECK(va.imports == expected);

    // Rebased to another base, the loader relocates the VA fields and by-name thunks: they read as
    // logical + RVA, and the mapper must convert against the logical base to resolve the same imports.
    const PeDelay vaFull{0, kVa + kName, kVa + kHmod, kVa + kIat, kVa + kInt, kVa + kIat, kVa + kHmod};
    CHECK(mapImage(makePe(vaFull, kVa + kHint, true), rebased, error, kRebase));
    CHECK(rebased.imports == expected);
    CHECK(rebased.relocations == 8);  // six descriptor addresses and two by-name thunks

    // Zero pINT falls back to the IAT; in-image pBoundIAT and pUnloadIAT are accepted.
    wxl::Pe32 fallback, bounds;
    CHECK(mapImage(makePe({0, kVa + kName, 0, kVa + kIat, 0, 0, 0}, kVa + kHint, false), fallback, error));
    CHECK(fallback.imports == expected);
    CHECK(mapImage(makePe({0, kVa + kName, kVa + kHmod, kVa + kIat, kVa + kInt, kVa + kIat, kVa + kHmod}, kVa + kHint, false),
                   bounds, error));
    CHECK(bounds.imports == expected);

    // Out-of-image or underflowing VAs are rejected cleanly, with the delay message.
    auto rejects = [&](const PeDelay& d, uint32_t thunk, const char* why) {
        wxl::Pe32 pe; std::string msg;
        bool ok = mapImage(makePe(d, thunk, false), pe, msg);
        if (ok || msg.find(why) == std::string::npos) {
            std::printf("FAIL reject '%s': %s\n", why, ok ? "accepted" : msg.c_str());
            ++failures;
        }
    };
    const char* outside = "PE32 delay VA outside image";
    rejects({0, kVa + kName, kVa + kHmod, kBase - 4, kVa + kInt, 0, 0}, kVa + kHint, outside);   // pIAT underflow
    rejects({0, 0x1000, kVa + kHmod, kVa + kIat, kVa + kInt, 0, 0}, kVa + kHint, outside);       // szName below base
    rejects({0, kVa + kName, kVa + kImage, kVa + kIat, kVa + kInt, 0, 0}, kVa + kHint, outside); // phmod at end
    rejects({0, kVa + kName, kVa + kHmod, kVa + kIat, kVa + kInt, kVa + kImage, 0}, kVa + kHint, outside); // pBoundIAT
    rejects({0, kVa + kName, kVa + kHmod, kVa + kIat, kVa + kInt, 0, 0xFFFFFFF0u}, kVa + kHint, outside);  // pUnloadIAT wraps
    rejects({0, kVa + kName, kVa + kHmod, kVa + kIat, kImage + kVa + 0x100, 0, 0}, kVa + kHint, outside);  // pINT past end
    rejects(vaForm, kVa + kImage + 0x100, outside);                                              // by-name thunk past end
    rejects(vaForm, kVa - 0x10, outside);                                                        // by-name thunk below base
    rejects({0, kVa + kName, kVa + kHmod, 0, kVa + kInt, 0, 0}, kVa + kHint, "PE32 missing IAT");  // zero pIAT
    rejects({2, kVa + kName, kVa + kHmod, kVa + kIat, kVa + kInt, 0, 0}, kVa + kHint, "PE32 delay descriptor attributes unsupported");

    // resolve_delay_loaded on guest memory: RVA form and VA form resolve the same export; a descriptor
    // or addresses outside the owner image are refused without being read.
    Memory mem; mem.map(0x1000, 0x30000, PROT_R | PROT_W); mem.map(kGuest, 0x4000, PROT_R | PROT_W);
    ThunkTable th; Host host; Registry reg;
    Guest guest(mem, host, reg); guest.cur_teb = 0x1000; guest.register_all();
    Dll owner; owner.image.base = kGuest; owner.image.size = kImage; guest.dlls["owner.dll"] = owner;
    Cpu cpu(mem, th); cpu.reg[ESP] = 0x2f000;
    auto resolve = [&](uint32_t descriptor, uint32_t thunkAddr) {
        pokeLE(mem, 0x2f004, kGuest); pokeLE(mem, 0x2f008, descriptor); pokeLE(mem, 0x2f00c, 0);
        pokeLE(mem, 0x2f010, 0);      pokeLE(mem, 0x2f014, thunkAddr);
        return guest.resolve_delay_loaded(cpu);
    };
    buildOwner(mem, false);
    const uint32_t rvaResult = resolve(kGuest + 0x100, kGuest + 0x300);
    CHECK(rvaResult != 0);
    buildOwner(mem, true);
    CHECK(resolve(kGuest + 0x100, kGuest + 0x300) == rvaResult);

    // A descriptor past the image end (RVA form, otherwise valid) must be refused.
    pokeLE(mem, kGuest + 0x2100, 1); pokeLE(mem, kGuest + 0x2104, 0x400);
    pokeLE(mem, kGuest + 0x210c, 0x300); pokeLE(mem, kGuest + 0x2110, 0x200);
    CHECK(resolve(kGuest + 0x2100, kGuest + 0x300) == 0);

    // VA-form addresses outside the owner image: name past the end, IAT below the base, thunk past the end,
    // and a hint/name entry past the end.
    buildOwner(mem, true); pokeLE(mem, kGuest + 0x104, kGuest + 0x2000);
    CHECK(resolve(kGuest + 0x100, kGuest + 0x300) == 0);
    buildOwner(mem, true); pokeLE(mem, kGuest + 0x10c, kGuest - 0x10);
    CHECK(resolve(kGuest + 0x100, kGuest + 0x300) == 0);
    buildOwner(mem, true);
    CHECK(resolve(kGuest + 0x100, kGuest + 0x2300) == 0);
    buildOwner(mem, true); pokeLE(mem, kGuest + 0x200, kGuest + 0x2000);
    CHECK(resolve(kGuest + 0x100, kGuest + 0x300) == 0);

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
    DllReader gameDir = [&](const std::string& name) {
        return name == "msvcr80.dll" ? gameBytes : std::vector<uint8_t>{};
    };
    DllReader runtime = [&](const std::string& name) {
        return name == "msvcr80.dll" || name == "msvcp80.dll" ? runtimeBytes : std::vector<uint8_t>{};
    };
    DllSource source = make_vc110_vc120_source(gameDir, runtime, log);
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
