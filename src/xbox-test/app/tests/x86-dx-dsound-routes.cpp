// SPDX-License-Identifier: GPL-3.0-or-later
// Offline contract test for the PE32 dsound.dll ordinal table and the d3d9.dll PIX markers:
//  1. every dsound.dll export binds by name and by ordinal through ImportRoutes::binds, and each
//     ordinal resolves to the name the real dsound.dll gives it;
//  2. the capture and full-duplex routes are honest: DSERR_NODRIVER, every out pointer cleared,
//     aggregation refused, null pointers and callbacks rejected;
//  3. the D3DPERF_* routes have the right calling convention and arity and answer 0.
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <string>
#include "../host/x86/x86_guest.h"
#include "../x86_host.h"
using namespace x86;

static int checks, failures;
#define CHECK(value) do { ++checks; if (!(value)) { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #value); } } while (0)

namespace {
constexpr uint32_t kNoDriver = 0x88780078u, kNoAggregation = 0x80040110u, kPointer = 0x80004003u, kInvalidArg = 0x80070057u;
constexpr uint32_t kSentinel = 0xDEADBEEFu;

struct Export { uint16_t ordinal; const char* name; unsigned argc; };
// Ordinals and names as the real dsound.dll exports them (4 and 5 are DllCanUnloadNow/DllGetClassObject).
constexpr Export kDsound[] = {
    {1, "DirectSoundCreate", 3}, {2, "DirectSoundEnumerateA", 2}, {3, "DirectSoundEnumerateW", 2},
    {6, "DirectSoundCaptureCreate", 3}, {7, "DirectSoundCaptureEnumerateA", 2}, {8, "DirectSoundCaptureEnumerateW", 2},
    {9, "GetDeviceID", 2}, {10, "DirectSoundFullDuplexCreate", 10}, {11, "DirectSoundCreate8", 3},
    {12, "DirectSoundCaptureCreate8", 3}};
struct Perf { const char* name; unsigned argc; };
constexpr Perf kPerf[] = {{"D3DPERF_BeginEvent", 2}, {"D3DPERF_EndEvent", 0}, {"D3DPERF_SetMarker", 2}, {"D3DPERF_SetRegion", 2},
                          {"D3DPERF_QueryRepeatFrame", 0}, {"D3DPERF_SetOptions", 1}, {"D3DPERF_GetStatus", 0}};

void test_binds() {
    x86_host::ImportRoutes routes;
    for (const Export& e : kDsound) {
        CHECK(routes.binds("dsound.dll", e.name));
        CHECK(routes.binds("dsound.dll", "#" + std::to_string(e.ordinal)));
    }
    for (unsigned missing : {0u, 4u, 5u, 13u}) CHECK(!routes.binds("dsound.dll", "#" + std::to_string(missing)));
    for (const Perf& p : kPerf) CHECK(routes.binds("d3d9.dll", p.name));
    CHECK(!routes.binds("d3d9.dll", "D3DPERF_Unknown"));
}

void test_registry() {
    Memory mem; mem.map(0x1000, 0x30000, PROT_R | PROT_W); mem.map(TEB_ADDR, 0x1000, PROT_R | PROT_W);
    ThunkTable table; Host host; Registry reg; Guest guest(mem, host, reg); guest.cur_teb = 0x1000; guest.register_all();
    Cpu cpu(mem, table); cpu.reg[ESP] = 0x2f000;
    auto call = [&](const char* dll, const char* name, std::initializer_list<uint32_t> args) -> uint32_t {
        unsigned index = 0; for (uint32_t value : args) mem.w32(cpu.reg[ESP] + 4 + 4 * index++, value);
        return reg.map.at({dll, Registry::key_sym(name)}).fn(cpu);
    };
    auto fill = [&](uint32_t address) { mem.w32(address, kSentinel); };

    for (const Export& e : kDsound) {
        auto it = reg.map.find({"dsound.dll", Registry::key_sym(e.name)});
        CHECK(it != reg.map.end());
        if (it == reg.map.end()) continue;
        CHECK(it->second.conv == Conv::Stdcall);
        CHECK(it->second.argc == e.argc);
        CHECK(it->second.name == e.name);
        auto ordinal = reg.ordinals.find({"dsound.dll", e.ordinal});
        CHECK(ordinal != reg.ordinals.end());
        if (ordinal != reg.ordinals.end()) CHECK(ordinal->second == Registry::key_sym(e.name));
    }
    CHECK(reg.ordinals.count({"dsound.dll", 4}) == 0);
    CHECK(reg.ordinals.count({"dsound.dll", 5}) == 0);

    // Capture create (both flavours): NODRIVER, out cleared, E_POINTER on null out, no aggregation.
    for (const char* name : {"DirectSoundCaptureCreate", "DirectSoundCaptureCreate8"}) {
        fill(0x4000);
        CHECK(call("dsound.dll", name, {0, 0x4000, 0}) == kNoDriver);
        CHECK(mem.r32(0x4000) == 0);
        fill(0x4000);
        CHECK(call("dsound.dll", name, {0, 0x4000, 0x5000}) == kNoAggregation);
        CHECK(mem.r32(0x4000) == 0);
        CHECK(call("dsound.dll", name, {0, 0, 0}) == kPointer);
    }

    // Capture enumerate: NODRIVER for a callback, INVALIDPARAM for none; the callback is never run.
    for (const char* name : {"DirectSoundCaptureEnumerateA", "DirectSoundCaptureEnumerateW"}) {
        CHECK(call("dsound.dll", name, {0x1234, 0}) == kNoDriver);
        CHECK(call("dsound.dll", name, {0, 0}) == kInvalidArg);
    }

    // Full duplex: args are (capture guid, render guid, capture desc, render desc, hwnd, level, &fd, &capture, &render, outer).
    const uint32_t fd = 0x4100, capture = 0x4104, render = 0x4108;
    fill(fd); fill(capture); fill(render);
    CHECK(call("dsound.dll", "DirectSoundFullDuplexCreate", {0, 0, 0, 0, 0, 0, fd, capture, render, 0}) == kNoDriver);
    CHECK(mem.r32(fd) == 0 && mem.r32(capture) == 0 && mem.r32(render) == 0);
    fill(fd); fill(capture); fill(render);
    CHECK(call("dsound.dll", "DirectSoundFullDuplexCreate", {0, 0, 0, 0, 0, 0, fd, capture, render, 0x5000}) == kNoAggregation);
    CHECK(mem.r32(fd) == 0 && mem.r32(capture) == 0 && mem.r32(render) == 0);
    fill(capture); fill(render);
    CHECK(call("dsound.dll", "DirectSoundFullDuplexCreate", {0, 0, 0, 0, 0, 0, 0, capture, render, 0}) == kPointer);
    CHECK(mem.r32(capture) == 0 && mem.r32(render) == 0);
    fill(fd);
    CHECK(call("dsound.dll", "DirectSoundFullDuplexCreate", {0, 0, 0, 0, 0, 0, fd, 0, 0, 0}) == kNoDriver);
    CHECK(mem.r32(fd) == 0);

    // Off Windows there is no host device: the playback exports answer NODRIVER the same honest way.
    for (const char* name : {"DirectSoundCreate", "DirectSoundCreate8"}) {
        fill(0x4000);
        CHECK(call("dsound.dll", name, {0, 0x4000, 0}) == kNoDriver);
        CHECK(mem.r32(0x4000) == 0);
        CHECK(call("dsound.dll", name, {0, 0, 0}) == kPointer);
    }
    for (const char* name : {"DirectSoundEnumerateA", "DirectSoundEnumerateW"}) {
        CHECK(call("dsound.dll", name, {0x1234, 0}) == kNoDriver);
        CHECK(call("dsound.dll", name, {0, 0}) == kInvalidArg);
    }
    CHECK(call("dsound.dll", "GetDeviceID", {0, 0x4000}) == kPointer);
    CHECK(call("dsound.dll", "GetDeviceID", {0x4000, 0}) == kPointer);
    CHECK(call("dsound.dll", "GetDeviceID", {0x4000, 0x4010}) == kNoDriver);

    // PIX markers: stdcall, the argument count Windows pops, and a zero answer.
    for (const Perf& p : kPerf) {
        auto it = reg.map.find({"d3d9.dll", Registry::key_sym(p.name)});
        CHECK(it != reg.map.end());
        if (it == reg.map.end()) continue;
        CHECK(it->second.conv == Conv::Stdcall);
        CHECK(it->second.argc == p.argc);
        CHECK(it->second.name == p.name);
        CHECK(call("d3d9.dll", p.name, {0xFFFF0000u, 0x6000, 0, 0}) == 0);
    }
}
}  // namespace

int main() {
    test_binds();
    test_registry();
    if (failures) { std::printf("X86-DX-DSOUND-ROUTES FAIL: %d of %d checks\n", failures, checks); return 1; }
    std::printf("X86-DX-DSOUND-ROUTES PASS: %d checks\n", checks);
    return 0;
}
