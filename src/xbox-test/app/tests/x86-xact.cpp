// SPDX-License-Identifier: GPL-3.0-or-later
// XACT 3.7 engine activation through ole32!CoCreateInstance: CLSID/IID dispatch,
// QueryInterface/AddRef/Release lifetime, IXACT3Engine vtable arity, and clean
// failure of bank and wave creation.
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include "../host/x86/x86_guest.h"
using namespace x86;

static int checks, failures;
#define CHECK(value) do { ++checks; if (!(value)) { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #value); } } while (0)

int main() {
    Memory mem; mem.map(0x1000, 0x30000, PROT_R | PROT_W); mem.map(TEB_ADDR, 0x1000, PROT_R | PROT_W);
    ThunkTable table; Host host; Registry reg; Guest guest(mem, host, reg); guest.cur_teb = 0x1000; guest.register_all();
    Cpu cpu(mem, table); cpu.reg[ESP] = 0x2f000;
    map_thunk_page(mem, table);
    auto create = [&](uint32_t clsid, uint32_t outer, uint32_t iid, uint32_t out) -> uint32_t {
        const uint32_t args[] = {clsid, outer, 0x17, iid, out};
        for (unsigned i = 0; i < 5; ++i) mem.w32(cpu.reg[ESP] + 4 + 4 * i, args[i]);
        return reg.map.at({"ole32.dll", Registry::key_sym("CoCreateInstance")}).fn(cpu);
    };
    auto com_call = [&](uint32_t proxy, unsigned slot, auto... rest) -> uint32_t {
        return cpu.call(mem.r32(mem.r32(proxy) + slot * 4), {proxy, static_cast<uint32_t>(rest)...});
    };
    auto put = [&](uint32_t at, const uint8_t* bytes) { mem.write_bytes(at, bytes, 16); };

    constexpr uint32_t clsid_at = 0x4000, iid_at = 0x4010, out_at = 0x4020, scratch = 0x4100;
    const uint8_t clsid_debug[16] = {0x30,0x06,0x86,0x02,0x3b,0xbf,0xa8,0x42,0xb1,0x4e,0x91,0xed,0xa2,0xf5,0x1e,0xa5};
    const uint8_t clsid_audition[16] = {0x0d,0xd8,0xcd,0x9e,0x81,0x0e,0xd8,0x40,0x89,0x03,0x2b,0xf7,0xb1,0x31,0xac,0x43};
    const uint8_t iid_xact_old[16] = {0x9a,0x1b,0x2c,0xe7,0x17,0xd7,0xc0,0x41,0x81,0xa6,0x50,0xeb,0x56,0xe8,0x06,0x49};  // 3.1-3.4
    const uint8_t zero[16] = {};
    constexpr uint32_t hr_noclass = 0x80040154u, hr_noiface = 0x80004002u, hr_noagg = 0x80040110u, hr_ptr = 0x80004003u;
    constexpr uint32_t hr_notinit = 0x8AC70002u, hr_norender = 0x8AC70017u, hr_invalid = 0x80070057u;

    // Class dispatch: only CLSID_XACTEngine. Debug and audition are not served (Wine does not serve them either).
    put(iid_at, xact::iid_engine);
    for (const uint8_t* other : {clsid_debug, clsid_audition, zero}) {
        put(clsid_at, other); mem.w32(out_at, 0xdeadbeefu);
        CHECK(create(clsid_at, 0, iid_at, out_at) == hr_noclass && mem.r32(out_at) == 0);
    }
    put(clsid_at, xact::clsid_engine);
    // Interface dispatch: IUnknown and IXACT3Engine only; every refusal clears the out pointer
    put(iid_at, iid_xact_old); mem.w32(out_at, 0xdeadbeefu);
    CHECK(create(clsid_at, 0, iid_at, out_at) == hr_noiface && mem.r32(out_at) == 0);
    put(iid_at, xact::iid_engine); mem.w32(out_at, 0xdeadbeefu);
    CHECK(create(clsid_at, 0x1234, iid_at, out_at) == hr_noagg && mem.r32(out_at) == 0);
    mem.w32(out_at, 0xdeadbeefu);
    CHECK(create(clsid_at, 0, 0, out_at) == hr_ptr && mem.r32(out_at) == 0);  // null riid never reaches the object
    CHECK(create(clsid_at, 0, iid_at, 0) == hr_ptr);
    CHECK(xact::Engine::alive() == 0 && host.com.live() == 0);

    // Creation hands out distinct, callable engines
    CHECK(create(clsid_at, 0, iid_at, out_at) == 0);
    const uint32_t engine = mem.r32(out_at);
    CHECK(engine != 0 && host.com.live() == 1 && xact::Engine::alive() == 1);
    put(iid_at, xact::iid_unknown); mem.w32(out_at + 4, 0);
    CHECK(create(clsid_at, 0, iid_at, out_at + 4) == 0);
    const uint32_t second = mem.r32(out_at + 4);
    CHECK(second != 0 && second != engine && host.com.live() == 2 && xact::Engine::alive() == 2);
    CHECK(com_call(second, 2) == 0 && host.com.live() == 1 && xact::Engine::alive() == 1);

    // QueryInterface/AddRef/Release lifetime
    const ComSpace::Iface& iface = host.com.by_name("IXACT3Engine");
    CHECK(iface.slots == 24 && mem.r32(engine) == iface.vtable);
    put(iid_at, xact::iid_engine);
    mem.w32(scratch, 0xdeadbeefu);
    CHECK(com_call(engine, 0, iid_at, scratch) == 0 && mem.r32(scratch) == engine);  // same identity, one more reference
    CHECK(com_call(engine, 1) == 3);
    CHECK(com_call(engine, 2) == 2);
    put(iid_at + 0x20, xact::iid_unknown);
    CHECK(com_call(engine, 0, iid_at + 0x20, scratch) == 0 && mem.r32(scratch) == engine);
    CHECK(com_call(engine, 2) == 2);
    put(iid_at + 0x40, iid_xact_old); mem.w32(scratch, 0xdeadbeefu);
    CHECK(com_call(engine, 0, iid_at + 0x40, scratch) == hr_noiface && mem.r32(scratch) == 0);
    CHECK(com_call(engine, 0, iid_at, 0) == hr_ptr);
    CHECK(com_call(engine, 0, 0, scratch) == hr_ptr && mem.r32(scratch) == 0);
    CHECK(host.com.live() == 1 && xact::Engine::alive() == 1);

    // Methods: exact stdcall arity per slot, failing cleanly without touching audio state
    const unsigned argc[24] = {3, 1, 1, 2, 3, 2, 2, 1, 1, 6, 6, 3, 8, 13, 17, 2, 2, 2, 3, 3, 3, 2, 3, 3};
    for (unsigned slot = 3; slot < 24; ++slot) {
        const uint32_t stub = mem.r32(iface.vtable + slot * 4);
        CHECK(table.entries.at((stub - table.base) / table.stride).argc == argc[slot]);  // the stdcall pop of the stub
    }
    constexpr uint32_t sentinel = 0xdeadbeefu;
    auto sentinel_at = [&](uint32_t at) { mem.w32(at, sentinel); return at; };
    CHECK(com_call(engine, 3, sentinel_at(scratch)) == 0 && mem.r(scratch, 2) == 0 && mem.r(scratch + 2, 2) == (sentinel >> 16));  // GetRendererCount
    CHECK(com_call(engine, 3, 0) == hr_invalid);
    CHECK(com_call(engine, 4, 0, scratch) == hr_invalid);
    CHECK(com_call(engine, 5, scratch) == hr_notinit && com_call(engine, 5, 0) == hr_invalid);
    CHECK(com_call(engine, 6, scratch) == hr_norender && com_call(engine, 6, 0) == hr_invalid);  // Initialize
    CHECK(com_call(engine, 8) == hr_notinit);                                                      // DoWork
    const uint32_t bank_out = 0x4200;
    for (unsigned slot : {9u, 10u}) {  // CreateSoundBank, CreateInMemoryWaveBank: (buffer, size, flags, alloc, out)
        mem.w32(bank_out, sentinel);
        CHECK(com_call(engine, slot, scratch, 64, 0, 0, bank_out) == hr_notinit && mem.r32(bank_out) == 0);
        CHECK(com_call(engine, slot, scratch, 64, 0, 0, 0) == hr_invalid);
    }
    mem.w32(bank_out, sentinel);
    CHECK(com_call(engine, 11, scratch, bank_out) == hr_notinit && mem.r32(bank_out) == 0);  // CreateStreamingWaveBank
    mem.w32(bank_out, sentinel);
    CHECK(com_call(engine, 12, 0, scratch, 0, 0, 0, 0, bank_out) == hr_notinit && mem.r32(bank_out) == 0);  // PrepareWave
    uint32_t wave_args[16] = {};
    mem.w32(bank_out, sentinel);
    CHECK(com_call(engine, 13, 0, wave_args[0], wave_args[1], wave_args[2], wave_args[3], wave_args[4], wave_args[5],
                   0, 0, 0, 0, bank_out) == hr_notinit && mem.r32(bank_out) == 0);  // PrepareInMemoryWave: 6-dword entry by value
    mem.w32(bank_out, sentinel);
    CHECK(com_call(engine, 14, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, bank_out) == hr_notinit && mem.r32(bank_out) == 0);  // PrepareStreamingWave
    CHECK(com_call(engine, 15, scratch) == hr_notinit && com_call(engine, 15, 0) == hr_invalid);   // RegisterNotification
    CHECK(com_call(engine, 16, scratch) == hr_notinit && com_call(engine, 16, 0) == hr_invalid);   // UnRegisterNotification
    CHECK(com_call(engine, 17, scratch) == 0xFFFFu);                                               // GetCategory
    CHECK(com_call(engine, 18, 0, 0) == hr_notinit && com_call(engine, 19, 0, 0) == hr_notinit && com_call(engine, 20, 0, 1) == hr_notinit);
    CHECK(com_call(engine, 21, scratch) == 0xFFFFu);                                               // GetGlobalVariableIndex
    CHECK(com_call(engine, 22, 0, 0) == hr_notinit);
    mem.w32(scratch, sentinel);
    CHECK(com_call(engine, 23, 0, scratch) == hr_notinit && mem.r32(scratch) == 0 && com_call(engine, 23, 0, 0) == hr_invalid);
    CHECK(com_call(engine, 7) == 0 && com_call(engine, 7) == 0);                                   // Shutdown is idempotent

    // The engine dies with its last reference, and a stale pointer faults by name instead of crashing
    CHECK(com_call(engine, 2) == 1 && host.com.live() == 1);  // the creation reference and the first QueryInterface are still held
    CHECK(com_call(engine, 2) == 0 && host.com.live() == 0 && xact::Engine::alive() == 0);
    bool faulted = false;
    try { com_call(engine, 8); } catch (const Fault&) { faulted = true; }
    CHECK(faulted);

    // Engines still alive at teardown are released by the space, not leaked
    CHECK(create(clsid_at, 0, iid_at, out_at) == 0 && xact::Engine::alive() == 1);
    host.com.destroy_all();
    CHECK(xact::Engine::alive() == 0);

    std::printf("x86-xact: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
