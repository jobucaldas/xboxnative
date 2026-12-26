// SPDX-License-Identifier: GPL-3.0-or-later
// PE32 XACT 3.7 engine activation: CLSID_XACTEngine through ole32!CoCreateInstance.
//
// Wine's xactengine3_7 cannot be built as a donor here: it imports FAudio and
// mfplat/mfreadwrite/propsys, none of which the donor build ships. This is the
// in-host stand-in. It hands the guest a real IXACT3Engine (24 vtable slots, exact
// stdcall arity) that has no audio renderer, so Initialize fails with
// XACTENGINE_E_NORENDERER and every other call reports the engine as not
// initialized. Banks and waves are never created: the out pointers are cleared and
// nothing pretends audio was loaded. Wine's xactengine3_7 serves only
// CLSID_XACTEngine, so the debug and audition classes stay unregistered here too.
#pragma once
#include <atomic>
#include <cstring>
#include <memory>
#include "x86com.h"

namespace x86 {
namespace xact {
// {bcc782bc-6492-4c22-8c35-f5d72fe73c6e}, CLSID_XACTEngine for XACT 3.7
inline constexpr uint8_t clsid_engine[16] = {0xbc,0x82,0xc7,0xbc,0x92,0x64,0x22,0x4c,0x8c,0x35,0xf5,0xd7,0x2f,0xe7,0x3c,0x6e};
// {b1ee676a-d9cd-4d2a-89a8-fa53eb9e480b}, IID_IXACT3Engine for XACT 3.7
inline constexpr uint8_t iid_engine[16] = {0x6a,0x67,0xee,0xb1,0xcd,0xd9,0x2a,0x4d,0x89,0xa8,0xfa,0x53,0xeb,0x9e,0x48,0x0b};
inline constexpr uint8_t iid_unknown[16] = {0,0,0,0,0,0,0,0,0xc0,0,0,0,0,0,0,0x46};
inline constexpr uint32_t e_pointer = 0x80004003u, e_nointerface = 0x80004002u, e_invalidarg = 0x80070057u;
inline constexpr uint32_t class_not_registered = 0x80040154u, no_aggregation = 0x80040110u;
inline constexpr uint32_t not_initialized = 0x8AC70002u;  // XACTENGINE_E_NOTINITIALIZED
inline constexpr uint32_t no_renderer = 0x8AC70017u;      // XACTENGINE_E_NORENDERER
inline constexpr uint32_t invalid_index = 0xFFFFu;        // XACTCATEGORY_INVALID, XACTVARIABLEINDEX_INVALID
inline constexpr unsigned engine_slots = 24;

struct Engine { Engine() { ++alive(); } ~Engine() { --alive(); } static std::atomic<unsigned>& alive() { static std::atomic<unsigned> n; return n; } };

inline bool guid_at(Cpu& cpu, uint32_t address, uint8_t* out) {
    if (!address) return false;
    const auto bytes = cpu.mem.read_bytes(address, 16);
    std::memcpy(out, bytes.data(), 16);
    return true;
}
inline bool guid_is(const uint8_t* value, const uint8_t* expected) { return std::memcmp(value, expected, 16) == 0; }

// Clears the guest out pointer and reports the engine as not initialized.
inline Marshaller create_failure(unsigned out_arg) {
    return [out_arg](Proxy&, Cpu& c) -> uint32_t {
        if (!c.arg(out_arg)) return e_invalidarg;
        c.mem.w32(c.arg(out_arg), 0);
        return not_initialized;
    };
}
inline Marshaller not_ready() { return [](Proxy&, Cpu&) -> uint32_t { return not_initialized; }; }
inline Marshaller pointer_not_ready() {
    return [](Proxy&, Cpu& c) -> uint32_t { return c.arg(1) ? not_initialized : e_invalidarg; };
}

inline uint32_t wrap_engine(ComSpace& space, Cpu& cpu, Engine* host) {
    return space.create(cpu, "IXACT3Engine", host, [] {}, [host] { delete host; });
}
inline uint32_t query_interface(Proxy& proxy, Cpu& cpu) {
    const uint32_t out = cpu.arg(2);
    if (!out) return e_pointer;
    cpu.mem.w32(out, 0);
    uint8_t iid[16];
    if (!guid_at(cpu, cpu.arg(1), iid)) return e_pointer;
    if (!guid_is(iid, iid_unknown) && !guid_is(iid, iid_engine)) return e_nointerface;
    // create() dedupes on (host, iface): this is the same pointer with one more reference
    cpu.mem.w32(out, wrap_engine(*proxy.space, cpu, static_cast<Engine*>(proxy.host)));
    return 0;
}

// Slot order and stack-dword counts (this included) follow IXACT3Engine in Wine's xact3.h.
// PrepareInMemoryWave takes WAVEBANKENTRY by value (6 dwords) and PrepareStreamingWave
// also takes XACT_STREAMING_PARAMETERS by value (4 dwords).
inline void register_engine_com(ComSpace& space) {
    space.interface_("IXACT3Engine", engine_slots);
    auto method = [&space](unsigned slot, unsigned argc, Marshaller fn) { space.method("IXACT3Engine", slot, argc, std::move(fn)); };
    method(0, 3, [](Proxy& p, Cpu& c) { return query_interface(p, c); });
    method(3, 2, [](Proxy&, Cpu& c) -> uint32_t {  // GetRendererCount(WORD*): no renderers
        if (!c.arg(1)) return e_invalidarg;
        c.mem.w(c.arg(1), 0, 2);
        return 0;
    });
    method(4, 3, [](Proxy&, Cpu&) -> uint32_t { return e_invalidarg; });  // GetRendererDetails: every index is out of range
    method(5, 2, pointer_not_ready());                                    // GetFinalMixFormat
    method(6, 2, [](Proxy&, Cpu& c) -> uint32_t { return c.arg(1) ? no_renderer : e_invalidarg; });  // Initialize
    method(7, 1, [](Proxy&, Cpu&) -> uint32_t { return 0; });             // Shutdown: nothing to release
    method(8, 1, not_ready());                                            // DoWork
    method(9, 6, create_failure(5));                                      // CreateSoundBank
    method(10, 6, create_failure(5));                                     // CreateInMemoryWaveBank
    method(11, 3, create_failure(2));                                     // CreateStreamingWaveBank
    method(12, 8, create_failure(7));                                     // PrepareWave
    method(13, 13, create_failure(12));                                   // PrepareInMemoryWave
    method(14, 17, create_failure(16));                                   // PrepareStreamingWave
    method(15, 2, pointer_not_ready());                                   // RegisterNotification
    method(16, 2, pointer_not_ready());                                   // UnRegisterNotification
    method(17, 2, [](Proxy&, Cpu&) -> uint32_t { return invalid_index; });  // GetCategory
    method(18, 3, not_ready());                                           // Stop
    method(19, 3, not_ready());                                           // SetVolume
    method(20, 3, not_ready());                                           // Pause
    method(21, 2, [](Proxy&, Cpu&) -> uint32_t { return invalid_index; });  // GetGlobalVariableIndex
    method(22, 3, not_ready());                                           // SetGlobalVariable
    method(23, 3, [](Proxy&, Cpu& c) -> uint32_t {                        // GetGlobalVariable
        if (!c.arg(2)) return e_invalidarg;
        c.mem.w32(c.arg(2), 0);
        return not_initialized;
    });
}

// CoCreateInstance(rclsid, pUnkOuter, dwClsContext, riid, ppv). Returns class_not_registered
// for any other class so the caller keeps routing. The engine itself is returned even though
// Initialize will fail: a caller that skips the HRESULT check still holds a callable object.
inline uint32_t cocreate(ComSpace& space, Cpu& cpu) {
    uint8_t clsid[16], iid[16];
    if (!guid_at(cpu, cpu.arg(0), clsid) || !guid_is(clsid, clsid_engine)) return class_not_registered;
    cpu.mem.w32(cpu.arg(4), 0);
    if (cpu.arg(1)) return no_aggregation;
    if (!guid_at(cpu, cpu.arg(3), iid)) return e_pointer;
    if (!guid_is(iid, iid_unknown) && !guid_is(iid, iid_engine)) return e_nointerface;
    auto engine = std::make_unique<Engine>();
    const uint32_t guest = wrap_engine(space, cpu, engine.get());
    engine.release();  // the proxy owns it now and deletes it at the last Release
    cpu.mem.w32(cpu.arg(4), guest);
    return 0;
}
}  // namespace xact
}  // namespace x86
