// SPDX-License-Identifier: GPL-3.0-or-later
// Minimal DirectDraw COM query shim for PE32 guests (issue #552).
//
// There is no DirectDraw device behind this. It gives a guest the objects it probes before it picks a renderer, and
// every call that would need a surface, palette, clipper or display mode reports DDERR_UNSUPPORTED:
//  - ddraw.dll!DirectDrawCreate hands out an IDirectDraw and DirectDrawCreateEx an IDirectDraw7 (the only IID it accepts,
//    as in Wine). Both reject aggregation with CLASS_E_NOAGGREGATION and zero the out pointer on every failure.
//  - ddraw.dll!DirectDrawEnumerateExA reports one primary display driver and nothing else. The callback gets the
//    monitor handle that user32 and the D3D9 adapter monitor use (0xCE000001).
//  - QueryInterface answers IUnknown, IDirectDraw and IDirectDraw7 for the same object. IUnknown always returns the
//    interface the object was created with. Each interface keeps its own count, as in Wine, and the object dies with
//    the last of them.
//  - IDirectDraw7::GetAvailableVidMem reports 512 MiB total and free.
//  - Every other slot of both interfaces is bound with the exact stdcall stack-dword count (this included) from Wine's
//    ddraw.h, so a refused call never leaves ESP wrong. IDirectDraw has 23 slots and IDirectDraw7 has 30.
//
// register_ddraw_routes() overrides earlier ddraw.dll stubs (it uses Registry::add), so call it after the route sets.
// lpGUID of DirectDrawCreate/DirectDrawCreateEx is accepted and ignored. dwFlags of DirectDrawEnumerateExA may only use
// the three DDENUM_* bits (0x7), which do not change the answer. GetAvailableVidMem needs at least one output pointer.
// At most 64 objects are alive at once: DirectDrawCreate and DirectDrawCreateEx return E_OUTOFMEMORY past that.
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include "x86_guest.h"

namespace x86 {
namespace ddraw {

// GUIDs as stored in memory (Data1..Data3 little endian), checked against Wine's ddraw.h.
inline constexpr uint8_t iid_unknown[16] = {0, 0, 0, 0, 0, 0, 0, 0, 0xc0, 0, 0, 0, 0, 0, 0, 0x46};
// {6C14DB80-A733-11CE-A521-0020AF0BE560}
inline constexpr uint8_t iid_ddraw[16] = {0x80, 0xdb, 0x14, 0x6c, 0x33, 0xa7, 0xce, 0x11, 0xa5, 0x21, 0x00, 0x20, 0xaf, 0x0b, 0xe5, 0x60};
// {15E65EC0-3B9C-11D2-B92F-00609797EA5B}
inline constexpr uint8_t iid_ddraw7[16] = {0xc0, 0x5e, 0xe6, 0x15, 0x9c, 0x3b, 0xd2, 0x11, 0xb9, 0x2f, 0x00, 0x60, 0x97, 0x97, 0xea, 0x5b};

inline constexpr uint32_t dd_ok = 0u;
inline constexpr uint32_t dderr_unsupported = 0x80004001u;    // E_NOTIMPL
inline constexpr uint32_t dderr_invalid_params = 0x80070057u; // E_INVALIDARG
inline constexpr uint32_t e_nointerface = 0x80004002u;
inline constexpr uint32_t e_pointer = 0x80004003u;
inline constexpr uint32_t e_outofmemory = 0x8007000Eu;
inline constexpr uint32_t class_e_noaggregation = 0x80040110u;

inline constexpr uint32_t enum_flags_mask = 0x7u;  // DDENUM_ATTACHEDSECONDARYDEVICES | DETACHEDSECONDARYDEVICES | NONDISPLAYDEVICES
inline constexpr unsigned max_objects = 64;
inline constexpr uint32_t video_memory = 0x20000000u;         // 512 MiB, total and free
inline constexpr uint32_t primary_monitor = 0xCE000001u;      // same handle as kD3d9PrimaryMonitor
inline constexpr char driver_description[] = "Primary Display Driver";
inline constexpr char driver_name[] = "display";

struct SlotDef { const char* name; uint8_t argc; };  // stack dwords, this included

// Slots 3 and up, in vtable order, from IDirectDraw in Wine's ddraw.h.
inline constexpr SlotDef ddraw_slots[] = {
    {"Compact", 1}, {"CreateClipper", 4}, {"CreatePalette", 5}, {"CreateSurface", 4}, {"DuplicateSurface", 3},
    {"EnumDisplayModes", 5}, {"EnumSurfaces", 5}, {"FlipToGDISurface", 1}, {"GetCaps", 3}, {"GetDisplayMode", 2},
    {"GetFourCCCodes", 3}, {"GetGDISurface", 2}, {"GetMonitorFrequency", 2}, {"GetScanLine", 2},
    {"GetVerticalBlankStatus", 2}, {"Initialize", 2}, {"RestoreDisplayMode", 1}, {"SetCooperativeLevel", 3},
    {"SetDisplayMode", 4}, {"WaitForVerticalBlank", 3},
};
// Slots 3 and up, in vtable order, from IDirectDraw7 in Wine's ddraw.h. GetAvailableVidMem is slot 23.
inline constexpr SlotDef ddraw7_slots[] = {
    {"Compact", 1}, {"CreateClipper", 4}, {"CreatePalette", 5}, {"CreateSurface", 4}, {"DuplicateSurface", 3},
    {"EnumDisplayModes", 5}, {"EnumSurfaces", 5}, {"FlipToGDISurface", 1}, {"GetCaps", 3}, {"GetDisplayMode", 2},
    {"GetFourCCCodes", 3}, {"GetGDISurface", 2}, {"GetMonitorFrequency", 2}, {"GetScanLine", 2},
    {"GetVerticalBlankStatus", 2}, {"Initialize", 2}, {"RestoreDisplayMode", 1}, {"SetCooperativeLevel", 3},
    {"SetDisplayMode", 6}, {"WaitForVerticalBlank", 3}, {"GetAvailableVidMem", 4}, {"GetSurfaceFromDC", 3},
    {"RestoreAllSurfaces", 1}, {"TestCooperativeLevel", 1}, {"GetDeviceIdentifier", 3}, {"StartModeTest", 4},
    {"EvaluateMode", 3},
};
inline constexpr unsigned ddraw_slot_count = 3u + static_cast<unsigned>(sizeof ddraw_slots / sizeof ddraw_slots[0]);
inline constexpr unsigned ddraw7_slot_count = 3u + static_cast<unsigned>(sizeof ddraw7_slots / sizeof ddraw7_slots[0]);
static_assert(ddraw_slot_count == 23 && ddraw7_slot_count == 30, "IDirectDraw and IDirectDraw7 slot counts");
inline constexpr unsigned vid_mem_slot = 23;

// Guest pointers are checked before use. A range that ends past 4 GiB is refused.
inline bool readable(const Memory& mem, uint32_t addr, uint32_t size) {
    return addr != 0 && size != 0 && uint64_t(addr) + size <= 0x100000000ull && mem.range_accessible(addr, size, PROT_R);
}
inline bool writable(const Memory& mem, uint32_t addr, uint32_t size) {
    return addr != 0 && size != 0 && uint64_t(addr) + size <= 0x100000000ull && mem.range_accessible(addr, size, PROT_W);
}
inline bool read_guid(Memory& mem, uint32_t addr, uint8_t* out) {
    if (!readable(mem, addr, 16)) return false;
    const auto bytes = mem.read_bytes(addr, 16);
    std::memcpy(out, bytes.data(), 16);
    return true;
}
inline bool guid_is(const uint8_t* value, const uint8_t* expected) { return std::memcmp(value, expected, 16) == 0; }

// One live-object counter per register_ddraw_routes() call, shared by the routes and the objects they create.
struct State { unsigned live = 0; };
// The host side of one DirectDraw object: it lives while any of its interface proxies does.
struct Object {
    std::shared_ptr<State> state;
    const char* primary = "IDirectDraw";  // the interface IUnknown identity maps to
    unsigned proxies = 0;
};

inline uint32_t wrap(ComSpace& space, Cpu& cpu, Object* object, const char* iface) {
    return space.create(cpu, iface, object, [object] { ++object->proxies; }, [object] {
        if (--object->proxies != 0) return;
        --object->state->live;
        delete object;
    });
}
// A new object with one reference on `iface`, or 0 when 64 objects are already alive.
inline uint32_t make_object(const std::shared_ptr<State>& state, ComSpace& space, Cpu& cpu, const char* iface) {
    if (state->live >= max_objects) return 0;
    auto object = std::make_unique<Object>();
    object->state = state;
    object->primary = iface;
    const uint32_t guest = wrap(space, cpu, object.get(), iface);
    object.release();  // the proxy owns it now and deletes it with the last Release
    ++state->live;
    return guest;
}

inline uint32_t query_interface(Proxy& proxy, Cpu& cpu) {
    const uint32_t out = cpu.arg(2);
    if (!writable(cpu.mem, out, 4)) return e_pointer;
    cpu.mem.w32(out, 0);
    uint8_t iid[16];
    if (!read_guid(cpu.mem, cpu.arg(1), iid)) return e_pointer;
    auto* object = static_cast<Object*>(proxy.host);
    const char* iface = nullptr;
    if (guid_is(iid, iid_unknown)) iface = object->primary;
    else if (guid_is(iid, iid_ddraw)) iface = "IDirectDraw";
    else if (guid_is(iid, iid_ddraw7)) iface = "IDirectDraw7";
    else return e_nointerface;
    // create() dedupes on (host, iface): an existing proxy is the same pointer with one more reference
    cpu.mem.w32(out, wrap(*proxy.space, cpu, object, iface));
    return dd_ok;
}

inline uint32_t get_available_vid_mem(Proxy&, Cpu& cpu) {
    const uint32_t total = cpu.arg(2), avail = cpu.arg(3);
    if (!total && !avail) return dderr_invalid_params;  // Wine refuses a query with nowhere to answer
    if ((total && !writable(cpu.mem, total, 4)) || (avail && !writable(cpu.mem, avail, 4))) return dderr_invalid_params;
    if (total) cpu.mem.w32(total, video_memory);
    if (avail) cpu.mem.w32(avail, video_memory);
    return dd_ok;
}

inline void register_interface(ComSpace& space, const char* iface, unsigned slots, const SlotDef* defs, unsigned count) {
    if (!space.ifaces.count(iface)) space.interface_(iface, slots);  // keeps an already built vtable on a second call
    space.method(iface, 0, 3, [](Proxy& p, Cpu& c) { return query_interface(p, c); });
    space.method(iface, 1, 1, [](Proxy& p, Cpu&) -> uint32_t { return ++p.guest_refs; });
    space.method(iface, 2, 1, [](Proxy& p, Cpu&) -> uint32_t { return p.space->guest_release(p); });
    for (unsigned i = 0; i < count; ++i)
        space.method(iface, 3u + i, defs[i].argc, [](Proxy&, Cpu&) -> uint32_t { return dderr_unsupported; });
}
inline void register_interfaces(ComSpace& space) {
    register_interface(space, "IDirectDraw", ddraw_slot_count, ddraw_slots, ddraw_slot_count - 3u);
    register_interface(space, "IDirectDraw7", ddraw7_slot_count, ddraw7_slots, ddraw7_slot_count - 3u);
    space.method("IDirectDraw7", vid_mem_slot, 4, [](Proxy& p, Cpu& c) { return get_available_vid_mem(p, c); });
}

// DirectDrawCreate(lpGUID, lplpDD, pUnkOuter)
inline uint32_t direct_draw_create(Guest& g, const std::shared_ptr<State>& state, Cpu& c) {
    const uint32_t out = c.arg(1);
    const bool can_write = writable(g.mem, out, 4);
    if (can_write) g.mem.w32(out, 0);
    if (c.arg(2)) return class_e_noaggregation;
    if (!can_write) return dderr_invalid_params;
    const uint32_t guest = make_object(state, g.host.com, c, "IDirectDraw");
    if (!guest) return e_outofmemory;
    g.mem.w32(out, guest);
    return dd_ok;
}

// DirectDrawCreateEx(lpGuid, lplpDD, iid, pUnkOuter): only IID_IDirectDraw7 is served, as in Wine
inline uint32_t direct_draw_create_ex(Guest& g, const std::shared_ptr<State>& state, Cpu& c) {
    const uint32_t out = c.arg(1);
    const bool can_write = writable(g.mem, out, 4);
    if (can_write) g.mem.w32(out, 0);
    uint8_t iid[16];
    if (!read_guid(g.mem, c.arg(2), iid) || !guid_is(iid, iid_ddraw7)) return dderr_invalid_params;  // checked before pUnkOuter, as in Wine
    if (c.arg(3)) return class_e_noaggregation;
    if (!can_write) return dderr_invalid_params;
    const uint32_t guest = make_object(state, g.host.com, c, "IDirectDraw7");
    if (!guest) return e_outofmemory;
    g.mem.w32(out, guest);
    return dd_ok;
}

// The two driver strings live in guest heap blocks that are freed even when the callback throws.
struct DriverStrings {
    GuestHeap& heap;
    uint32_t description = 0, name = 0;
    explicit DriverStrings(GuestHeap& h) : heap(h) {}
    DriverStrings(const DriverStrings&) = delete;
    DriverStrings& operator=(const DriverStrings&) = delete;
    ~DriverStrings() {
        if (description) heap.release(description);
        if (name) heap.release(name);
    }
};

// DirectDrawEnumerateExA(lpCallback, lpContext, dwFlags): one primary display driver, then done
inline uint32_t direct_draw_enumerate_ex_a(Guest& g, Cpu& c) {
    const uint32_t callback = c.arg(0), context = c.arg(1), flags = c.arg(2);
    if (!callback || !g.mem.range_accessible(callback, 1, PROT_X)) return dderr_invalid_params;
    if (flags & ~enum_flags_mask) return dderr_invalid_params;  // only the three DDENUM_* bits exist
    DriverStrings strings(g.heap);
    strings.description = g.heap.try_alloc(static_cast<uint32_t>(sizeof driver_description));
    strings.name = g.heap.try_alloc(static_cast<uint32_t>(sizeof driver_name));
    if (!strings.description || !strings.name) return e_outofmemory;
    g.mem.write_bytes(strings.description, driver_description, static_cast<uint32_t>(sizeof driver_description));
    g.mem.write_bytes(strings.name, driver_name, static_cast<uint32_t>(sizeof driver_name));
    // BOOL CALLBACK (GUID* lpGUID, char* description, char* name, void* context, HMONITOR); NULL GUID is the primary
    c.call(callback, {0u, strings.description, strings.name, context, primary_monitor});
    return dd_ok;
}

}  // namespace ddraw

inline void register_ddraw_routes(Guest& g) {
    auto state = std::make_shared<ddraw::State>();
    ddraw::register_interfaces(g.host.com);
    g.reg.add("ddraw.dll", "DirectDrawCreate", Conv::Stdcall, 3, [&g, state](Cpu& c) -> uint32_t { return ddraw::direct_draw_create(g, state, c); });
    g.reg.add("ddraw.dll", "DirectDrawCreateEx", Conv::Stdcall, 4, [&g, state](Cpu& c) -> uint32_t { return ddraw::direct_draw_create_ex(g, state, c); });
    g.reg.add("ddraw.dll", "DirectDrawEnumerateExA", Conv::Stdcall, 3, [&g](Cpu& c) -> uint32_t { return ddraw::direct_draw_enumerate_ex_a(g, c); });
}

}  // namespace x86
