// SPDX-License-Identifier: GPL-3.0-or-later
// DirectDraw COM query shim (host/x86/x86_ddraw.h, issue #552): DirectDrawCreate, DirectDrawCreateEx and
// DirectDrawEnumerateExA, IDirectDraw and IDirectDraw7 QueryInterface/AddRef/Release, GetAvailableVidMem, the 64 object
// cap, and the stdcall stack-dword count of every vtable slot. Every call goes through generated guest machine code that
// records ESP before and after the call, so a wrong argument count shows up as a changed ESP.
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <map>
#include <string>
#include <vector>
#include "../host/x86/x86_guest.h"
#include "../host/x86/x86_wave5_routes.h"
#include "../host/x86/x86_d3d9.h"
#include "../host/x86/x86_ddraw.h"
using namespace x86;

static int checks, failures;
#define CHECK(value) do { ++checks; if (!(value)) { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #value); } } while (0)

// IDirectDraw and IDirectDraw7 vtables as declared in Wine's ddraw.h: name and stack dwords (this included), in slot order.
struct WineSlot { const char* name; unsigned argc; };
static const WineSlot wine_ddraw[] = {
    {"QueryInterface", 3}, {"AddRef", 1}, {"Release", 1}, {"Compact", 1}, {"CreateClipper", 4}, {"CreatePalette", 5},
    {"CreateSurface", 4}, {"DuplicateSurface", 3}, {"EnumDisplayModes", 5}, {"EnumSurfaces", 5}, {"FlipToGDISurface", 1},
    {"GetCaps", 3}, {"GetDisplayMode", 2}, {"GetFourCCCodes", 3}, {"GetGDISurface", 2}, {"GetMonitorFrequency", 2},
    {"GetScanLine", 2}, {"GetVerticalBlankStatus", 2}, {"Initialize", 2}, {"RestoreDisplayMode", 1},
    {"SetCooperativeLevel", 3}, {"SetDisplayMode", 4}, {"WaitForVerticalBlank", 3},
};
static const WineSlot wine_ddraw7[] = {
    {"QueryInterface", 3}, {"AddRef", 1}, {"Release", 1}, {"Compact", 1}, {"CreateClipper", 4}, {"CreatePalette", 5},
    {"CreateSurface", 4}, {"DuplicateSurface", 3}, {"EnumDisplayModes", 5}, {"EnumSurfaces", 5}, {"FlipToGDISurface", 1},
    {"GetCaps", 3}, {"GetDisplayMode", 2}, {"GetFourCCCodes", 3}, {"GetGDISurface", 2}, {"GetMonitorFrequency", 2},
    {"GetScanLine", 2}, {"GetVerticalBlankStatus", 2}, {"Initialize", 2}, {"RestoreDisplayMode", 1},
    {"SetCooperativeLevel", 3}, {"SetDisplayMode", 6}, {"WaitForVerticalBlank", 3}, {"GetAvailableVidMem", 4},
    {"GetSurfaceFromDC", 3}, {"RestoreAllSurfaces", 1}, {"TestCooperativeLevel", 1}, {"GetDeviceIdentifier", 3},
    {"StartModeTest", 4}, {"EvaluateMode", 3},
};

// A GUID in memory order from the DEFINE_GUID fields of Wine's ddraw.h and guiddef.h.
static void guid_bytes(uint32_t d1, uint16_t d2, uint16_t d3, const uint8_t (&d4)[8], uint8_t* out) {
    for (unsigned i = 0; i < 4; ++i) out[i] = static_cast<uint8_t>(d1 >> (8 * i));
    out[4] = static_cast<uint8_t>(d2); out[5] = static_cast<uint8_t>(d2 >> 8);
    out[6] = static_cast<uint8_t>(d3); out[7] = static_cast<uint8_t>(d3 >> 8);
    std::memcpy(out + 8, d4, 8);
}

int main() {
    constexpr uint32_t code_at = 0x40000, enum_cb = 0x40800, fault_cb = 0x40900, data_page = 0x50000;
    constexpr uint32_t esp_before = 0x4300, esp_after = 0x4304, rec = 0x4400, desc_copy = 0x4440, name_copy = 0x4460, cb_count = 0x4480;
    constexpr uint32_t out_at = 0x4000, iid_at = 0x4200, total_at = 0x4500, free_at = 0x4504;
    constexpr uint32_t hr_noimpl = 0x80004001u, hr_noiface = 0x80004002u, hr_ptr = 0x80004003u, hr_noagg = 0x80040110u;
    constexpr uint32_t hr_invalid = 0x80070057u, hr_nomem = 0x8007000Eu, hr_nodd = 0x887600DEu, sentinel = 0xdeadbeefu;

    Memory mem; mem.map(0x1000, 0x30000, PROT_R | PROT_W); mem.map(TEB_ADDR, 0x1000, PROT_R | PROT_W);
    mem.map(code_at, 0x1000, PROT_R | PROT_W | PROT_X);
    mem.map(data_page, 0x1000, PROT_R);  // readable, not writable, not executable
    ThunkTable table; Host host; Registry reg; Guest guest(mem, host, reg); guest.cur_teb = 0x1000; guest.register_all();
    Cpu cpu(mem, table); cpu.reg[ESP] = 0x2f000;
    map_thunk_page(mem, table);
    const uint32_t stack_top = cpu.reg[ESP];

    // Calls `fn` from generated guest code: push the arguments, call, and save ESP around the call. `esp_ok` is set when
    // the callee popped exactly its return address and arguments.
    bool esp_ok = true;
    auto gcall = [&](uint32_t fn, const std::vector<uint32_t>& args) -> uint32_t {
        std::vector<uint8_t> code;
        auto emit32 = [&](uint32_t v) { for (unsigned i = 0; i < 4; ++i) code.push_back(static_cast<uint8_t>(v >> (8 * i))); };
        auto save_esp = [&](uint32_t at) { code.push_back(0x89); code.push_back(0x25); emit32(at); };  // mov [at], esp
        save_esp(esp_before);
        for (size_t i = args.size(); i-- > 0;) { code.push_back(0x68); emit32(args[i]); }               // push imm32
        code.push_back(0xB8); emit32(fn);                                                                 // mov eax, fn
        code.push_back(0xFF); code.push_back(0xD0);                                                       // call eax
        save_esp(esp_after);
        code.push_back(0xC3);                                                                             // ret
        mem.write_bytes(code_at, code.data(), static_cast<uint32_t>(code.size()));
        mem.w32(esp_before, 1); mem.w32(esp_after, 2);
        const uint32_t result = cpu.call(code_at, {});
        esp_ok = mem.r32(esp_before) == mem.r32(esp_after) && cpu.reg[ESP] == stack_top;
        return result;
    };
    auto route = [&](const char* name) { return table.add(reg.map.at({"ddraw.dll", Registry::key_sym(name)})); };
    auto vslot = [&](uint32_t obj, unsigned slot) { return mem.r32(mem.r32(obj) + slot * 4); };
    auto vcall = [&](uint32_t obj, unsigned slot, const std::vector<uint32_t>& rest) -> uint32_t {
        std::vector<uint32_t> args{obj};
        args.insert(args.end(), rest.begin(), rest.end());
        return gcall(vslot(obj, slot), args);
    };
    auto put = [&](uint32_t at, const uint8_t* bytes) { mem.write_bytes(at, bytes, 16); };
    auto heap_live = [&] { unsigned n = 0; for (const auto& block : guest.heap.blocks) if (!block.free) ++n; return n; };

    // GUIDs and constants against the DEFINE_GUID fields in Wine's ddraw.h and guiddef.h
    uint8_t expect[16];
    guid_bytes(0x6C14DB80, 0xA733, 0x11CE, {0xA5, 0x21, 0x00, 0x20, 0xAF, 0x0B, 0xE5, 0x60}, expect);
    CHECK(std::memcmp(expect, ddraw::iid_ddraw, 16) == 0);
    guid_bytes(0x15e65ec0, 0x3b9c, 0x11d2, {0xb9, 0x2f, 0x00, 0x60, 0x97, 0x97, 0xea, 0x5b}, expect);
    CHECK(std::memcmp(expect, ddraw::iid_ddraw7, 16) == 0);
    guid_bytes(0x00000000, 0x0000, 0x0000, {0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}, expect);
    CHECK(std::memcmp(expect, ddraw::iid_unknown, 16) == 0);
    CHECK(ddraw::dd_ok == 0 && ddraw::dderr_unsupported == hr_noimpl && ddraw::dderr_invalid_params == hr_invalid);
    CHECK(ddraw::e_nointerface == hr_noiface && ddraw::e_pointer == hr_ptr && ddraw::class_e_noaggregation == hr_noagg);
    CHECK(ddraw::primary_monitor == kD3d9PrimaryMonitor && ddraw::max_objects == 64);

    // Standalone override: before register_ddraw_routes(), wave5 answers DirectDrawCreate with DDERR_NODIRECTDRAWSUPPORT.
    {
        Memory m2; m2.map(0x1000, 0x30000, PROT_R | PROT_W); m2.map(TEB_ADDR, 0x1000, PROT_R | PROT_W);
        ThunkTable t2; Host h2; Registry r2; Guest g2(m2, h2, r2); g2.cur_teb = 0x1000;
        register_wave5_routes(g2);
        Cpu c2(m2, t2); c2.reg[ESP] = 0x2f000;
        map_thunk_page(m2, t2);
        const Thunk old_dd = r2.map.at({"ddraw.dll", Registry::key_sym("DirectDrawCreate")});
        m2.w32(c2.reg[ESP] + 8, out_at);
        m2.w32(out_at, sentinel);
        CHECK(old_dd.fn(c2) == hr_nodd && m2.r32(out_at) == 0);
        register_ddraw_routes(g2);
        const Thunk new_dd = r2.map.at({"ddraw.dll", Registry::key_sym("DirectDrawCreate")});
        m2.w32(out_at, sentinel);
        CHECK(new_dd.fn(c2) == 0 && m2.r32(out_at) != 0);
        h2.com.destroy_all();
    }

    // Guest::register_all() already wired the shim; calling register_ddraw_routes() again is idempotent.
    const size_t reg_names = reg.map.size();
    register_ddraw_routes(guest);
    CHECK(reg.map.size() == reg_names);
    for (const char* name : {"DirectDrawCreate", "DirectDrawCreateEx", "DirectDrawEnumerateExA"}) {
        const Thunk& thunk = reg.map.at({"ddraw.dll", Registry::key_sym(name)});
        CHECK(thunk.conv == Conv::Stdcall);
        CHECK(thunk.argc == (std::string(name) == "DirectDrawCreateEx" ? 4u : 3u));
    }
    const uint32_t create = route("DirectDrawCreate"), create_ex = route("DirectDrawCreateEx"), enumerate = route("DirectDrawEnumerateExA");

    // Both interfaces are registered with the slot counts of Wine's ddraw.h
    const ComSpace::Iface& dd = host.com.by_name("IDirectDraw");
    const ComSpace::Iface& dd7 = host.com.by_name("IDirectDraw7");
    CHECK(dd.slots == 23 && dd7.slots == 30);
    CHECK(sizeof wine_ddraw / sizeof wine_ddraw[0] == 23 && sizeof wine_ddraw7 / sizeof wine_ddraw7[0] == 30);

    // DirectDrawCreate -> QueryInterface(IID_IDirectDraw7) -> GetAvailableVidMem
    mem.w32(out_at, sentinel);
    CHECK(gcall(create, {0, out_at, 0}) == 0 && esp_ok);
    const uint32_t obj = mem.r32(out_at);
    CHECK(obj != 0 && mem.r32(obj) == dd.vtable && host.com.live() == 1);
    put(iid_at, ddraw::iid_ddraw7);
    mem.w32(out_at + 4, sentinel);
    CHECK(vcall(obj, 0, {iid_at, out_at + 4}) == 0 && esp_ok);
    const uint32_t obj7 = mem.r32(out_at + 4);
    CHECK(obj7 != 0 && obj7 != obj && mem.r32(obj7) == dd7.vtable && host.com.live() == 2);
    mem.w32(total_at, sentinel); mem.w32(free_at, sentinel);
    CHECK(vcall(obj7, 23, {0, total_at, free_at}) == 0 && esp_ok);
    CHECK(mem.r32(total_at) == 0x20000000u && mem.r32(free_at) == 0x20000000u);
    CHECK(vcall(obj7, 23, {0, total_at, 0}) == 0 && esp_ok);              // a NULL output is skipped
    mem.w32(total_at, sentinel); mem.w32(free_at, sentinel);
    CHECK(vcall(obj7, 23, {0, 0, free_at}) == 0 && esp_ok && mem.r32(total_at) == sentinel && mem.r32(free_at) == 0x20000000u);
    CHECK(vcall(obj7, 23, {0, 0, 0}) == hr_invalid && esp_ok);           // nowhere to answer
    mem.w32(total_at, sentinel); mem.w32(free_at, sentinel);
    CHECK(vcall(obj7, 23, {0, total_at, 0x70000000u}) == hr_invalid && esp_ok);   // unmapped: nothing is written
    CHECK(mem.r32(total_at) == sentinel);
    CHECK(vcall(obj7, 23, {0, data_page, free_at}) == hr_invalid && esp_ok && mem.r32(free_at) == sentinel);  // read-only page
    CHECK(vcall(obj7, 23, {0, 0x70000000u, 0}) == hr_invalid && esp_ok);
    try {  // a 4 byte output at 0xFFFFFFFE ends past 4 GiB even when its page is mapped
        mem.map(0xFFFFF000u, 0x1000, PROT_R | PROT_W);
    } catch (const std::exception&) {}
    CHECK(vcall(obj7, 23, {0, 0xFFFFFFFEu, 0}) == hr_invalid && esp_ok);
    CHECK(vcall(obj7, 23, {0, total_at, 0xFFFFFFFEu}) == hr_invalid && esp_ok && mem.r32(total_at) == sentinel);

    // QueryInterface hands out the matching interface of the same object and one more reference each
    const uint32_t refs_before = vcall(obj, 1, {});   // AddRef -> 2
    CHECK(refs_before == 2 && esp_ok && vcall(obj, 2, {}) == 1 && esp_ok);
    put(iid_at, ddraw::iid_unknown);
    mem.w32(out_at + 8, sentinel);
    CHECK(vcall(obj7, 0, {iid_at, out_at + 8}) == 0 && esp_ok && mem.r32(out_at + 8) == obj);  // IUnknown identity is the creation interface
    CHECK(vcall(obj, 1, {}) == 3 && vcall(obj, 2, {}) == 2 && esp_ok);
    put(iid_at, ddraw::iid_ddraw);
    mem.w32(out_at + 8, sentinel);
    CHECK(vcall(obj7, 0, {iid_at, out_at + 8}) == 0 && esp_ok && mem.r32(out_at + 8) == obj);
    CHECK(vcall(obj, 2, {}) == 2 && vcall(obj, 2, {}) == 1 && host.com.live() == 2);   // back to the creation reference
    put(iid_at, ddraw::iid_ddraw7);
    mem.w32(out_at + 8, sentinel);
    CHECK(vcall(obj, 0, {iid_at, out_at + 8}) == 0 && esp_ok && mem.r32(out_at + 8) == obj7);
    CHECK(vcall(obj7, 1, {}) == 3 && vcall(obj7, 2, {}) == 2 && vcall(obj7, 2, {}) == 1 && esp_ok);
    // Unknown IIDs and bad pointers
    const uint8_t iid_ddraw4[16] = {0x9a, 0x50, 0x59, 0x9c, 0xbd, 0x39, 0xd1, 0x11, 0x8c, 0x4a, 0x00, 0xc0, 0x4f, 0xd9, 0x30, 0xc5};
    put(iid_at, iid_ddraw4);
    mem.w32(out_at + 8, sentinel);
    CHECK(vcall(obj, 0, {iid_at, out_at + 8}) == hr_noiface && esp_ok && mem.r32(out_at + 8) == 0);
    mem.w32(out_at + 8, sentinel);
    CHECK(vcall(obj7, 0, {0, out_at + 8}) == hr_ptr && esp_ok && mem.r32(out_at + 8) == 0);
    CHECK(vcall(obj, 0, {iid_at, 0}) == hr_ptr && esp_ok);
    CHECK(vcall(obj, 0, {iid_at, data_page}) == hr_ptr && esp_ok);
    CHECK(vcall(obj, 0, {0x70000000u, out_at + 8}) == hr_ptr && esp_ok);
    CHECK(host.com.live() == 2);
    // The object dies with the last reference of its last interface
    CHECK(vcall(obj, 2, {}) == 0 && esp_ok && host.com.live() == 1);
    CHECK(vcall(obj7, 2, {}) == 0 && esp_ok && host.com.live() == 0);
    bool faulted = false;
    try { vcall(obj7, 2, {}); } catch (const Fault&) { faulted = true; }
    CHECK(faulted);
    cpu.reg[ESP] = stack_top;

    // DirectDrawCreate argument handling
    const uint32_t dd_before = host.com.live();
    mem.w32(out_at, sentinel);
    CHECK(gcall(create, {0, out_at, 0x1234}) == hr_noagg && esp_ok && mem.r32(out_at) == 0);
    CHECK(gcall(create, {0, 0, 0}) == hr_invalid && esp_ok);
    CHECK(gcall(create, {0, data_page, 0}) == hr_invalid && esp_ok);
    CHECK(gcall(create, {0, 0xFFFFFFFEu, 0}) == hr_invalid && esp_ok);
    CHECK(gcall(create, {0x70000000u, out_at, 0}) == 0 && esp_ok);   // lpGUID is ignored
    CHECK(gcall(vslot(mem.r32(out_at), 2), {mem.r32(out_at)}) == 0 && host.com.live() == dd_before);

    // DirectDrawCreateEx: only IID_IDirectDraw7, and every failure clears the out pointer
    put(iid_at, ddraw::iid_ddraw7);
    mem.w32(out_at, sentinel);
    CHECK(gcall(create_ex, {0, out_at, iid_at, 0}) == 0 && esp_ok);
    const uint32_t ex = mem.r32(out_at);
    CHECK(ex != 0 && mem.r32(ex) == dd7.vtable && host.com.live() == 1);
    put(iid_at + 0x20, ddraw::iid_unknown);
    mem.w32(out_at + 4, sentinel);
    CHECK(vcall(ex, 0, {iid_at + 0x20, out_at + 4}) == 0 && esp_ok && mem.r32(out_at + 4) == ex);  // created as IDirectDraw7, so IUnknown is itself
    CHECK(vcall(ex, 2, {}) == 1 && esp_ok);
    put(iid_at + 0x20, ddraw::iid_ddraw);
    CHECK(vcall(ex, 0, {iid_at + 0x20, out_at + 4}) == 0 && esp_ok && mem.r32(out_at + 4) != ex && mem.r32(out_at + 4) != 0);
    const uint32_t as_dd = mem.r32(out_at + 4);
    CHECK(mem.r32(as_dd) == dd.vtable && host.com.live() == 2);
    CHECK(vcall(as_dd, 2, {}) == 0 && esp_ok && host.com.live() == 1 && vcall(ex, 2, {}) == 0 && host.com.live() == 0);
    for (const uint8_t* wrong : {ddraw::iid_ddraw, ddraw::iid_unknown, iid_ddraw4}) {
        put(iid_at + 0x20, wrong);
        mem.w32(out_at, sentinel);
        CHECK(gcall(create_ex, {0, out_at, iid_at + 0x20, 0}) == hr_invalid && esp_ok && mem.r32(out_at) == 0);
    }
    mem.w32(out_at, sentinel);
    CHECK(gcall(create_ex, {0, out_at, 0, 0}) == hr_invalid && esp_ok && mem.r32(out_at) == 0);
    mem.w32(out_at, sentinel);
    CHECK(gcall(create_ex, {0, out_at, 0x70000000u, 0}) == hr_invalid && esp_ok && mem.r32(out_at) == 0);
    mem.w32(out_at, sentinel);
    CHECK(gcall(create_ex, {0, out_at, iid_at, 0x1234}) == hr_noagg && esp_ok && mem.r32(out_at) == 0);
    put(iid_at + 0x20, ddraw::iid_ddraw);                                 // the IID is checked before pUnkOuter
    mem.w32(out_at, sentinel);
    CHECK(gcall(create_ex, {0, out_at, iid_at + 0x20, 0x1234}) == hr_invalid && esp_ok && mem.r32(out_at) == 0);
    mem.w32(out_at, sentinel);
    CHECK(gcall(create_ex, {0, out_at, 0, 0x1234}) == hr_invalid && esp_ok && mem.r32(out_at) == 0);
    CHECK(gcall(create_ex, {0, 0, iid_at, 0}) == hr_invalid && esp_ok);
    CHECK(gcall(create_ex, {0, data_page, iid_at, 0}) == hr_invalid && esp_ok);
    CHECK(gcall(create_ex, {0, 0xFFFFFFFEu, iid_at, 0}) == hr_invalid && esp_ok);
    CHECK(host.com.live() == 0);

    // Every slot: the registered stdcall stack dwords match Wine's, and a call through the vtable leaves ESP alone.
    // Every slot but QueryInterface, AddRef, Release and IDirectDraw7::GetAvailableVidMem refuses with DDERR_UNSUPPORTED.
    struct Table { const char* iface; uint32_t type; const WineSlot* slots; unsigned count; const ComSpace::Iface* vt; };
    const Table tables[] = {
        {"IDirectDraw", 0, wine_ddraw, 23, &dd},
        {"IDirectDraw7", 1, wine_ddraw7, 30, &dd7},
    };
    for (const Table& t : tables) {
        if (t.type == 0) CHECK(gcall(create, {0, out_at, 0}) == 0);
        else CHECK(gcall(create_ex, {0, out_at, iid_at, 0}) == 0);
        const uint32_t object = mem.r32(out_at);
        CHECK(object != 0 && mem.r32(object) == t.vt->vtable);
        for (unsigned slot = 0; slot < t.count; ++slot) {
            const uint32_t stub = mem.r32(t.vt->vtable + slot * 4);
            const unsigned argc = table.entries.at((stub - table.base) / table.stride).argc;
            if (argc != t.slots[slot].argc) { std::printf("slot %s::%s: argc %u, Wine %u\n", t.iface, t.slots[slot].name, argc, t.slots[slot].argc); }
            CHECK(argc == t.slots[slot].argc);
            if (slot < 3 || (t.type == 1 && slot == 23)) continue;
            std::vector<uint32_t> junk(t.slots[slot].argc - 1u, sentinel);  // arguments the slot must never dereference
            CHECK(vcall(object, slot, junk) == hr_noimpl && esp_ok);
        }
        CHECK(vcall(object, 2, {}) == 0 && host.com.live() == 0);
    }

    // 64 live objects at most, a slot comes back with the last Release of any of its interfaces
    std::vector<uint32_t> objects;
    for (unsigned i = 0; i < 64; ++i) {
        mem.w32(out_at, sentinel);
        const uint32_t hr = (i % 2) ? gcall(create_ex, {0, out_at, iid_at, 0}) : gcall(create, {0, out_at, 0});
        CHECK(hr == 0 && esp_ok);
        objects.push_back(mem.r32(out_at));
    }
    CHECK(host.com.live() == 64);
    mem.w32(out_at, sentinel);
    CHECK(gcall(create, {0, out_at, 0}) == hr_nomem && esp_ok && mem.r32(out_at) == 0);
    mem.w32(out_at, sentinel);
    CHECK(gcall(create_ex, {0, out_at, iid_at, 0}) == hr_nomem && esp_ok && mem.r32(out_at) == 0);
    CHECK(host.com.live() == 64);
    // A second interface of a live object is not a new object
    put(iid_at + 0x20, ddraw::iid_ddraw7);
    mem.w32(out_at + 8, sentinel);
    CHECK(vcall(objects[0], 0, {iid_at + 0x20, out_at + 8}) == 0 && esp_ok);
    const uint32_t second_face = mem.r32(out_at + 8);
    CHECK(second_face != objects[0] && host.com.live() == 65);
    CHECK(gcall(create, {0, out_at, 0}) == hr_nomem && esp_ok);
    CHECK(vcall(objects[0], 2, {}) == 0 && esp_ok);                       // the creation interface goes, the object stays
    CHECK(gcall(create, {0, out_at, 0}) == hr_nomem && esp_ok);
    CHECK(vcall(second_face, 2, {}) == 0 && esp_ok);                      // the last interface frees the slot
    CHECK(host.com.live() == 63);
    mem.w32(out_at, sentinel);
    CHECK(gcall(create, {0, out_at, 0}) == 0 && esp_ok && mem.r32(out_at) != 0);
    objects[0] = mem.r32(out_at);
    CHECK(gcall(create, {0, out_at + 4, 0}) == hr_nomem && esp_ok);
    for (uint32_t o : objects) CHECK(vcall(o, 2, {}) == 0 && esp_ok);
    CHECK(host.com.live() == 0);
    CHECK(gcall(create, {0, out_at, 0}) == 0 && vcall(mem.r32(out_at), 2, {}) == 0 && host.com.live() == 0);

    // DirectDrawEnumerateExA: a real guest callback (stdcall, 5 arguments) sees every argument once
    auto emit = [&](uint32_t at, const std::vector<uint8_t>& bytes) { mem.write_bytes(at, bytes.data(), static_cast<uint32_t>(bytes.size())); };
    std::vector<uint8_t> cb;
    auto b32 = [&](uint32_t v) { for (unsigned i = 0; i < 4; ++i) cb.push_back(static_cast<uint8_t>(v >> (8 * i))); };
    for (unsigned i = 0; i < 5; ++i) {                                   // mov eax,[esp+4+4*i]; mov [rec+4*i],eax
        cb.push_back(0x8B); cb.push_back(0x44); cb.push_back(0x24); cb.push_back(static_cast<uint8_t>(4 + 4 * i));
        cb.push_back(0xA3); b32(rec + 4 * i);
    }
    auto copy_string = [&](uint8_t stack_offset, uint32_t to, uint32_t length) {   // mov esi,[esp+n]; mov edi,to; mov ecx,length; rep movsb
        cb.push_back(0x8B); cb.push_back(0x74); cb.push_back(0x24); cb.push_back(stack_offset);
        cb.push_back(0xBF); b32(to);
        cb.push_back(0xB9); b32(length);
        cb.push_back(0xF3); cb.push_back(0xA4);
    };
    copy_string(8, desc_copy, 23);
    copy_string(12, name_copy, 8);
    cb.push_back(0xFF); cb.push_back(0x05); b32(cb_count);               // inc dword [cb_count]
    cb.push_back(0xB8); b32(1);                                          // mov eax, TRUE
    cb.push_back(0xC2); cb.push_back(0x14); cb.push_back(0x00);          // ret 0x14
    emit(enum_cb, cb);
    emit(fault_cb, {0xA1, 0x00, 0x00, 0x00, 0x00, 0xC2, 0x14, 0x00});   // mov eax,[0]: faults before it returns

    for (unsigned i = 0; i < 5; ++i) mem.w32(rec + 4 * i, sentinel);
    mem.w32(cb_count, 0);
    const unsigned heap_before = heap_live();
    CHECK(gcall(enumerate, {enum_cb, 0xC0FFEE11u, 0}) == 0 && esp_ok);
    CHECK(mem.r32(cb_count) == 1);
    CHECK(mem.r32(rec) == 0 && mem.r32(rec + 12) == 0xC0FFEE11u && mem.r32(rec + 16) == kD3d9PrimaryMonitor);
    CHECK(mem.r32(rec + 4) != 0 && mem.r32(rec + 8) != 0 && mem.r32(rec + 4) != mem.r32(rec + 8));
    CHECK(std::string(reinterpret_cast<const char*>(mem.read_bytes(desc_copy, 23).data())) == "Primary Display Driver");
    CHECK(std::string(reinterpret_cast<const char*>(mem.read_bytes(name_copy, 8).data())) == "display");
    CHECK(heap_live() == heap_before);                                   // the temporary strings are gone
    CHECK(guest.heap.size_of(mem.r32(rec + 4)) == 0 && guest.heap.size_of(mem.r32(rec + 8)) == 0);
    mem.w32(cb_count, 0);
    for (uint32_t flags : {0x1u, 0x3u, 0x7u}) {                          // the DDENUM_* bits are accepted and change nothing
        mem.w32(cb_count, 0);
        CHECK(gcall(enumerate, {enum_cb, 0, flags}) == 0 && esp_ok && mem.r32(cb_count) == 1 && mem.r32(rec + 12) == 0);
        CHECK(mem.r32(rec + 16) == kD3d9PrimaryMonitor);
    }
    // Callback pointers that cannot run and unknown flag bits are refused without calling anything or allocating
    mem.w32(cb_count, 0);
    for (uint32_t flags : {0x8u, 0xFu, 0x80000000u}) CHECK(gcall(enumerate, {enum_cb, 0, flags}) == hr_invalid && esp_ok);
    for (uint32_t bad : {0u, 0x70000000u, 0x4000u, data_page}) {
        CHECK(gcall(enumerate, {bad, 0, 0}) == hr_invalid && esp_ok);
    }
    CHECK(mem.r32(cb_count) == 0 && heap_live() == heap_before);
    // A callback that faults still releases the temporary strings
    bool enum_faulted = false;
    try { gcall(enumerate, {fault_cb, 0, 0}); } catch (const Fault&) { enum_faulted = true; }
    CHECK(enum_faulted);
    cpu.reg[ESP] = stack_top;
    CHECK(heap_live() == heap_before);

    // The space releases whatever the guest still holds at teardown
    CHECK(gcall(create, {0, out_at, 0}) == 0 && host.com.live() == 1);
    host.com.destroy_all();

    std::printf("x86-ddraw: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
