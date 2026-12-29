// SPDX-License-Identifier: GPL-3.0-or-later
// Focused guest OLE32 route test. It exercises guest-visible allocation,
// apartment, GUID, DirectSound class-boundary, and PROPVARIANT contracts.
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
    auto route = [&](const char* name, unsigned argc) -> Thunk* {
        auto it = reg.map.find({"ole32.dll", Registry::key_sym(name)});
        CHECK(it != reg.map.end());
        if (it == reg.map.end()) return nullptr;
        CHECK(it->second.conv == Conv::Stdcall); CHECK(it->second.argc == argc); return &it->second;
    };
    auto call = [&](const char* name, std::initializer_list<uint32_t> args) -> uint32_t {
        unsigned index = 0; for (uint32_t value : args) mem.w32(cpu.reg[ESP] + 4 + 4 * index++, value);
        return reg.map.at({"ole32.dll", Registry::key_sym(name)}).fn(cpu);
    };
    route("CoInitialize", 1); route("CoInitializeEx", 2); route("CoUninitialize", 0);
    route("CoTaskMemAlloc", 1); route("CoTaskMemFree", 1); route("CoTaskMemRealloc", 2);
    route("CoCreateGuid", 1); route("StringFromGUID2", 3); route("CLSIDFromString", 2); route("IIDFromString", 2);
    route("CoCreateInstance", 5); route("OleInitialize", 1); route("OleUninitialize", 0); route("PropVariantClear", 1);

    host.random_bytes = [](uint8_t* output, uint32_t size) { for (uint32_t i = 0; i < size; ++i) output[i] = uint8_t(i + 1); return true; };
    uint32_t allocation = call("CoTaskMemAlloc", {8}); CHECK(allocation != 0); mem.w32(allocation, 0x12345678u);
    uint32_t larger = call("CoTaskMemRealloc", {allocation, 16}); CHECK(larger != 0 && mem.r32(larger) == 0x12345678u);
    CHECK(call("CoTaskMemRealloc", {larger, 0}) == 0); CHECK(call("CoTaskMemFree", {0}) == 0);

    uint32_t guid = 0x4000, text = 0x4100, parsed = 0x4200;
    CHECK(call("CoCreateGuid", {guid}) == 0);
    CHECK(mem.r8(guid + 6) == 0x07 && mem.r8(guid + 7) == 0x48 && mem.r8(guid + 8) == 0x89);
    CHECK(call("StringFromGUID2", {guid, text, 39}) == 39);
    CHECK(guest.wstr(text) == u"{04030201-0605-4807-890A-0B0C0D0E0F10}");
    uint32_t input = guest.put_wstr(guest.wstr(text));
    CHECK(call("CLSIDFromString", {input, parsed}) == 0);
    for (unsigned i = 0; i < 16; ++i) CHECK(mem.r8(guid + i) == mem.r8(parsed + i));
    CHECK(call("IIDFromString", {guest.put_wstr(u"{not-a-guid}"), parsed}) == 0x800401f3u);
    CHECK(call("StringFromGUID2", {guid, text, 38}) == 0);

    mem.w32(guest.cur_teb + 0x24, 55);
    CHECK(call("CoInitialize", {0}) == 0); CHECK(call("CoInitialize", {0}) == 1);
    CHECK(call("OleInitialize", {0}) == 1); CHECK(call("CoInitializeEx", {0, 0}) == 0x80010106u);
    CHECK(call("CoInitializeEx", {0, 2}) == 1); CHECK(call("CoInitializeEx", {0, 0x40}) == 0x80070057u);
    call("OleUninitialize", {}); call("CoUninitialize", {}); call("CoUninitialize", {}); call("CoUninitialize", {});
    CHECK(guest.com_apartments.count(55) == 0);

    const uint8_t zero_guid[16] = {};
    mem.write_bytes(0x4300, zero_guid, 16); const uint8_t iid_unknown[16] = {0,0,0,0,0,0,0,0,0xc0,0,0,0,0,0,0,0x46};
    mem.write_bytes(0x4400, iid_unknown, 16); mem.w32(0x4500, 0xfeedbeefu);
    CHECK(call("CoCreateInstance", {0x4300, 0, 0x17, 0x4400, 0x4500}) == 0x80040154u && mem.r32(0x4500) == 0);
    const uint8_t clsid_sound8[16] = {0x3f,0xcc,0x01,0x39,0xb5,0x84,0xa4,0x4f,0xba,0x35,0xaa,0x81,0x72,0xb8,0xa0,0x9b};
    const uint8_t clsid_sound[16] = {0x46,0xd9,0xd4,0x47,0xe8,0x62,0xcf,0x11,0x93,0xbc,0x44,0x45,0x53,0x54,0x00,0x00};
    const uint8_t iid_sound[16] = {0x83,0xfa,0x9a,0x27,0x81,0x49,0xce,0x11,0xa5,0x21,0,0x20,0xaf,0x0b,0xe5,0x60};
    const uint8_t iid_sound8[16] = {0x93,0x7e,0x0a,0xc5,0x95,0xf3,0x34,0x48,0x9e,0xf6,0x7f,0xa9,0x9d,0xe5,0x09,0x66};
    const uint8_t iid_bogus[16] = {1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16};
    mem.write_bytes(0x4300, clsid_sound8, 16); uint32_t sound_hr = call("CoCreateInstance", {0x4300, 0, 0x17, 0x4400, 0x4500});
    CHECK(sound_hr == 0x80004001u); CHECK(mem.r32(0x4500) == 0);
    mem.write_bytes(0x4440, iid_sound, 16); mem.write_bytes(0x4460, iid_sound8, 16);
    mem.write_bytes(0x4300, clsid_sound, 16); mem.w32(0x4500, 0xdeadbeefu);
    CHECK(call("CoCreateInstance", {0x4300, 0, 0x17, 0x4440, 0x4500}) == 0x80004001u && mem.r32(0x4500) == 0);
    mem.write_bytes(0x4300, clsid_sound8, 16); mem.w32(0x4500, 0xdeadbeefu);
    CHECK(call("CoCreateInstance", {0x4300, 0, 0x17, 0x4460, 0x4500}) == 0x80004001u && mem.r32(0x4500) == 0);
    mem.write_bytes(0x4420, iid_bogus, 16); mem.w32(0x4500, 0xdeadbeefu);
    CHECK(call("CoCreateInstance", {0x4300, 0, 0x17, 0x4420, 0x4500}) == 0x80004002u && mem.r32(0x4500) == 0);
    mem.w32(0x4500, 0xdeadbeefu);
    CHECK(call("CoCreateInstance", {0x4300, 1, 0x17, 0x4400, 0x4500}) == 0x80040110u && mem.r32(0x4500) == 0);
    mem.w32(0x4500, 0xdeadbeefu);
    CHECK(call("CoCreateInstance", {0, 0, 0x17, 0x4400, 0x4500}) == 0x80004003u && mem.r32(0x4500) == 0);
    CHECK(call("CoCreateInstance", {0x4300, 0, 0x17, 0x4400, 0}) == 0x80004003u);

    mem.w(0x4600, 3, 2); CHECK(call("PropVariantClear", {0x4600}) == 0 && mem.r(0x4600, 2) == 0);
    mem.w(0x4600, 8, 2); CHECK(call("PropVariantClear", {0x4600}) == 0x80004001u && mem.r(0x4600, 2) == 8);
    CHECK(call("PropVariantClear", {0}) == 0x80004003u);

#if defined(_WIN32)
    struct MockDirectSound8 final : public IDirectSound8 {
        LONG refs = 1;
        unsigned* destroyed_counter = nullptr;
        unsigned set_coop_calls = 0, compact_calls = 0, get_caps_calls = 0;
        unsigned get_speaker_calls = 0, set_speaker_calls = 0, verify_cert_calls = 0;
        unsigned create_buf_calls = 0, dup_buf_calls = 0, init_calls = 0, qi_calls = 0;
        explicit MockDirectSound8(unsigned* destroyed) : destroyed_counter(destroyed) {}
        HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
            ++qi_calls;
            if (!ppv) return E_POINTER;
            *ppv = nullptr;
            if (IsEqualIID(riid, dsound_iid::unknown) || IsEqualIID(riid, dsound_iid::sound) || IsEqualIID(riid, dsound_iid::sound8)) {
                *ppv = static_cast<IDirectSound8*>(this);
                AddRef();
                return S_OK;
            }
            return E_NOINTERFACE;
        }
        ULONG STDMETHODCALLTYPE AddRef() override { return static_cast<ULONG>(++refs); }
        ULONG STDMETHODCALLTYPE Release() override {
            ULONG left = static_cast<ULONG>(--refs);
            if (left == 0) {
                if (destroyed_counter) ++(*destroyed_counter);
                delete this;
            }
            return left;
        }
        HRESULT STDMETHODCALLTYPE CreateSoundBuffer(LPCDSBUFFERDESC, LPLPDIRECTSOUNDBUFFER out, IUnknown*) override {
            ++create_buf_calls;
            if (out) *out = nullptr;
            return DSERR_UNSUPPORTED;
        }
        HRESULT STDMETHODCALLTYPE GetCaps(LPDSCAPS caps) override {
            ++get_caps_calls;
            if (!caps || caps->dwSize < sizeof(DSCAPS)) return DSERR_INVALIDPARAM;
            caps->dwFlags = 0x12345678u;
            return S_OK;
        }
        HRESULT STDMETHODCALLTYPE DuplicateSoundBuffer(LPDIRECTSOUNDBUFFER, LPLPDIRECTSOUNDBUFFER out) override {
            ++dup_buf_calls;
            if (out) *out = nullptr;
            return DSERR_UNSUPPORTED;
        }
        HRESULT STDMETHODCALLTYPE SetCooperativeLevel(HWND, DWORD) override { ++set_coop_calls; return S_OK; }
        HRESULT STDMETHODCALLTYPE Compact() override { ++compact_calls; return S_OK; }
        HRESULT STDMETHODCALLTYPE GetSpeakerConfig(LPDWORD out) override {
            ++get_speaker_calls;
            if (!out) return DSERR_INVALIDPARAM;
            *out = 0x00020004u;
            return S_OK;
        }
        HRESULT STDMETHODCALLTYPE SetSpeakerConfig(DWORD) override { ++set_speaker_calls; return S_OK; }
        HRESULT STDMETHODCALLTYPE Initialize(LPCGUID) override { ++init_calls; return DSERR_ALREADYINITIALIZED; }
        HRESULT STDMETHODCALLTYPE VerifyCertification(LPDWORD out) override {
            ++verify_cert_calls;
            if (!out) return DSERR_INVALIDPARAM;
            *out = DS_UNCERTIFIED;
            return S_OK;
        }
    };

    map_thunk_page(mem, table);
    auto com_call = [&](uint32_t proxy, unsigned slot, auto... rest) -> uint32_t {
        uint32_t vtable = mem.r32(proxy);
        uint32_t fn = mem.r32(vtable + slot * 4);
        return cpu.call(fn, {proxy, static_cast<uint32_t>(rest)...});
    };
    auto call_ds = [&](const char* name, std::initializer_list<uint32_t> args) -> uint32_t {
        unsigned index = 0; for (uint32_t value : args) mem.w32(cpu.reg[ESP] + 4 + 4 * index++, value);
        return reg.map.at({"dsound.dll", Registry::key_sym(name)}).fn(cpu);
    };

    unsigned factory_calls = 0, destroyed = 0;
    bool factory_should_fail = false, factory_return_null = false, last_had_guid = false;
    GUID last_guid{};
    MockDirectSound8* last_mock = nullptr;
    host.dsound_factory = [&](const void* id, uintptr_t* out) -> uintptr_t {
        ++factory_calls;
        last_had_guid = (id != nullptr);
        if (id) std::memcpy(&last_guid, id, sizeof(last_guid));
        else std::memset(&last_guid, 0, sizeof(last_guid));
        if (!out) return E_POINTER;
        *out = 0;
        if (factory_should_fail) return DSERR_NODRIVER_X86;
        if (factory_return_null) return S_OK;
        last_mock = new MockDirectSound8(&destroyed);
        *out = reinterpret_cast<uintptr_t>(static_cast<IDirectSound8*>(last_mock));
        return S_OK;
    };

    mem.write_bytes(0x4300, clsid_sound8, 16);
    mem.write_bytes(0x4320, clsid_sound, 16);
    mem.write_bytes(0x4440, iid_sound, 16);
    mem.write_bytes(0x4460, iid_sound8, 16);

    // 1. CoCreateInstance(CLSID_DirectSound8) returns deferred proxy without calling dsound_factory.
    mem.w32(0x4500, 0);
    CHECK(call("CoCreateInstance", {0x4300, 0, 0x17, 0x4460, 0x4500}) == 0);
    uint32_t ds8 = mem.r32(0x4500);
    CHECK(ds8 != 0 && factory_calls == 0 && host.com.live() == 1);

    // 2. Second concurrent CoCreateInstance(CLSID_DirectSound) gets a distinct proxy and releases cleanly without init.
    mem.w32(0x4504, 0);
    CHECK(call("CoCreateInstance", {0x4320, 0, 0x17, 0x4440, 0x4504}) == 0);
    uint32_t ds_uninit = mem.r32(0x4504);
    CHECK(ds_uninit != 0 && ds_uninit != ds8 && factory_calls == 0 && host.com.live() == 2);
    CHECK(com_call(ds_uninit, 1) == 2); // AddRef
    CHECK(com_call(ds_uninit, 2) == 1); // Release
    CHECK(com_call(ds_uninit, 2) == 0); // Release -> destroyed cleanly without init
    CHECK(factory_calls == 0 && destroyed == 0 && host.com.live() == 1);

    // 3. All operational IDirectSound8 methods return DSERR_UNINITIALIZED before Initialize.
    uint32_t buf_out = 0x4700, caps_addr = 0x4720, spk_out = 0x4800, cert_out = 0x4804, desc_addr = 0x4820;
    mem.w32(buf_out, 0x11111111u);
    mem.w32(desc_addr, 36);
    CHECK(com_call(ds8, 3, desc_addr, buf_out, 0) == DSERR_UNINITIALIZED_X86 && mem.r32(buf_out) == 0);
    CHECK(com_call(ds8, 4, caps_addr) == DSERR_UNINITIALIZED_X86);
    mem.w32(buf_out, 0x22222222u);
    CHECK(com_call(ds8, 5, 0, buf_out) == DSERR_UNINITIALIZED_X86 && mem.r32(buf_out) == 0);
    CHECK(com_call(ds8, 6, 1, 2) == DSERR_UNINITIALIZED_X86);
    CHECK(com_call(ds8, 7) == DSERR_UNINITIALIZED_X86);
    CHECK(com_call(ds8, 8, spk_out) == DSERR_UNINITIALIZED_X86);
    CHECK(com_call(ds8, 9, 2) == DSERR_UNINITIALIZED_X86);
    CHECK(com_call(ds8, 11, cert_out) == DSERR_UNINITIALIZED_X86);
    CHECK(factory_calls == 0);

    // 4. QueryInterface before Initialize returns the same proxy identity and shares state.
    uint32_t qi_out = 0x4840;
    CHECK(com_call(ds8, 0, 0x4400, qi_out) == 0 && mem.r32(qi_out) == ds8); // IID_IUnknown
    uint32_t unk = mem.r32(qi_out);
    CHECK(com_call(ds8, 0, 0x4440, qi_out) == 0 && mem.r32(qi_out) == ds8); // IID_IDirectSound
    uint32_t ds1 = mem.r32(qi_out);
    mem.w32(qi_out, 0x33333333u);
    CHECK(com_call(ds8, 0, 0x4420, qi_out) == 0x80004002u && mem.r32(qi_out) == 0); // bogus IID
    CHECK(factory_calls == 0);

    // 5. Initialize forwards device GUID and keeps proxy uninitialized on factory failure or null result.
    const GUID test_guid{0x11223344u, 0x5566u, 0x7788u, {1, 2, 3, 4, 5, 6, 7, 8}};
    uint32_t guid_addr = 0x4860;
    mem.write_bytes(guid_addr, &test_guid, sizeof(test_guid));
    factory_should_fail = true;
    CHECK(com_call(ds1, 10, guid_addr) == DSERR_NODRIVER_X86);
    CHECK(factory_calls == 1 && last_had_guid && std::memcmp(&last_guid, &test_guid, sizeof(test_guid)) == 0);
    CHECK(com_call(ds8, 7) == DSERR_UNINITIALIZED_X86);
    factory_should_fail = false;
    factory_return_null = true;
    CHECK(com_call(ds1, 10, guid_addr) == DSERR_NODRIVER_X86);
    CHECK(factory_calls == 2 && com_call(ds8, 7) == DSERR_UNINITIALIZED_X86);

    // 6. Initialize succeeds on retry; state is shared across QI'd pointers; second Initialize returns DSERR_ALREADYINITIALIZED.
    factory_return_null = false;
    CHECK(com_call(ds1, 10, guid_addr) == 0);
    CHECK(factory_calls == 3 && last_had_guid && std::memcmp(&last_guid, &test_guid, sizeof(test_guid)) == 0);
    CHECK(com_call(ds8, 10, 0) == DSERR_ALREADYINITIALIZED_X86);
    CHECK(com_call(unk, 10, guid_addr) == DSERR_ALREADYINITIALIZED_X86);
    CHECK(factory_calls == 3 && last_mock && last_mock->init_calls == 0);

    // 7. Post-Initialize operational methods delegate to the host IDirectSound8 and post-init QI keeps identity.
    CHECK(com_call(ds8, 6, 1, 2) == 0 && last_mock->set_coop_calls == 1);
    CHECK(com_call(ds1, 7) == 0 && last_mock->compact_calls == 1);
    CHECK(com_call(ds8, 4, caps_addr) == 0 && last_mock->get_caps_calls == 1 && mem.r32(caps_addr + 4) == 0x12345678u);
    CHECK(com_call(ds8, 8, spk_out) == 0 && last_mock->get_speaker_calls == 1 && mem.r32(spk_out) == 0x00020004u);
    CHECK(com_call(ds8, 9, 2) == 0 && last_mock->set_speaker_calls == 1);
    CHECK(com_call(ds8, 11, cert_out) == 0 && last_mock->verify_cert_calls == 1 && mem.r32(cert_out) == DS_UNCERTIFIED);
    CHECK(com_call(ds8, 0, 0x4400, qi_out) == 0 && mem.r32(qi_out) == unk);
    uint32_t unk_after = mem.r32(qi_out);
    CHECK(com_call(ds8, 0, 0x4420, qi_out) == 0x80004002u && mem.r32(qi_out) == 0);
    CHECK(com_call(unk_after, 2) == 3);
    CHECK(com_call(ds1, 2) == 2);
    CHECK(com_call(unk, 2) == 1);
    CHECK(destroyed == 0);
    CHECK(com_call(ds8, 2) == 0);
    CHECK(destroyed == 1 && host.com.live() == 0);

    // 8. Initialize(nullptr) forwards nullptr GUID to dsound_factory.
    CHECK(call("CoCreateInstance", {0x4300, 0, 0x17, 0x4400, 0x4500}) == 0);
    uint32_t ds_null_guid = mem.r32(0x4500);
    CHECK(ds_null_guid != 0 && factory_calls == 3);
    CHECK(com_call(ds_null_guid, 10, 0) == 0 && factory_calls == 4 && !last_had_guid);
    CHECK(com_call(ds_null_guid, 2) == 0 && destroyed == 2 && host.com.live() == 0);

    // 9. DirectSoundCreate8 and DirectSoundCreate initialize eagerly and reject subsequent Initialize.
    mem.w32(0x4508, 0);
    CHECK(call_ds("DirectSoundCreate8", {0, 0x4508, 0}) == 0);
    uint32_t eager8 = mem.r32(0x4508);
    CHECK(eager8 != 0 && factory_calls == 5 && !last_had_guid);
    CHECK(com_call(eager8, 7) == 0 && last_mock->compact_calls == 1);
    CHECK(com_call(eager8, 10, 0) == DSERR_ALREADYINITIALIZED_X86 && factory_calls == 5);
    CHECK(com_call(eager8, 2) == 0 && destroyed == 3 && host.com.live() == 0);

    mem.w32(0x450c, 0);
    CHECK(call_ds("DirectSoundCreate", {guid_addr, 0x450c, 0}) == 0);
    uint32_t eager1 = mem.r32(0x450c);
    CHECK(eager1 != 0 && factory_calls == 6 && last_had_guid && std::memcmp(&last_guid, &test_guid, sizeof(test_guid)) == 0);
    CHECK(com_call(eager1, 10, 0) == DSERR_ALREADYINITIALIZED_X86 && factory_calls == 6);
    CHECK(com_call(eager1, 2) == 0 && destroyed == 4 && host.com.live() == 0);

    // 10. Teardown destroys both live uninitialized and live initialized deferred proxies without leak or crash.
    {
        Memory tmem; tmem.map(0x1000, 0x30000, PROT_R | PROT_W); tmem.map(TEB_ADDR, 0x1000, PROT_R | PROT_W);
        ThunkTable ttable; map_thunk_page(tmem, ttable);
        Host thost; Registry treg; Guest tguest(tmem, thost, treg); tguest.cur_teb = 0x1000; tguest.register_all();
        Cpu tcpu(tmem, ttable); tcpu.reg[ESP] = 0x2f000;
        thost.dsound_factory = [&](const void*, uintptr_t* out) -> uintptr_t {
            *out = reinterpret_cast<uintptr_t>(static_cast<IDirectSound8*>(new MockDirectSound8(&destroyed)));
            return S_OK;
        };
        tmem.write_bytes(0x4300, clsid_sound8, 16); tmem.write_bytes(0x4460, iid_sound8, 16);
        auto tcall = [&](std::initializer_list<uint32_t> args) -> uint32_t {
            unsigned i = 0; for (uint32_t v : args) tmem.w32(tcpu.reg[ESP] + 4 + 4 * i++, v);
            return treg.map.at({"ole32.dll", Registry::key_sym("CoCreateInstance")}).fn(tcpu);
        };
        CHECK(tcall({0x4300, 0, 0x17, 0x4460, 0x4500}) == 0 && tmem.r32(0x4500) != 0);
        CHECK(tcall({0x4300, 0, 0x17, 0x4460, 0x4504}) == 0 && tmem.r32(0x4504) != 0);
        uint32_t live_init = tmem.r32(0x4504);
        CHECK(tcpu.call(tmem.r32(tmem.r32(live_init) + 10 * 4), {live_init, 0}) == 0);
        CHECK(thost.com.live() == 2);
    }
    CHECK(destroyed == 5);
#endif

    // DxDiag provider stand-in (x86_dxdiag.h) on its own guest, so the thunk page and proxy space are not shared.
    {
        Memory dmem; dmem.map(0x1000, 0x30000, PROT_R | PROT_W); dmem.map(TEB_ADDR, 0x1000, PROT_R | PROT_W);
        ThunkTable dtable; map_thunk_page(dmem, dtable);
        Host dhost; Registry dreg; Guest dguest(dmem, dhost, dreg); dguest.cur_teb = 0x1000; dguest.register_all();
        Cpu dcpu(dmem, dtable); dcpu.reg[ESP] = 0x2f000;
        auto dcall = [&](const char* dll, const char* name, std::initializer_list<uint32_t> args) -> uint32_t {
            unsigned index = 0; for (uint32_t value : args) dmem.w32(dcpu.reg[ESP] + 4 + 4 * index++, value);
            return dreg.map.at({dll, Registry::key_sym(name)}).fn(dcpu);
        };
        auto dcom = [&](uint32_t proxy, unsigned slot, std::initializer_list<uint32_t> rest = {}) -> uint32_t {
            std::vector<uint32_t> args{proxy};
            args.insert(args.end(), rest.begin(), rest.end());
            return dcpu.call_args(dmem.r32(dmem.r32(proxy) + slot * 4), args.data(), args.size());
        };
        const uint8_t dx_clsid[16] = {0x71,0x80,0x5b,0xa6,0xfe,0x3b,0x13,0x42,0x9a,0x5b,0x49,0x1d,0xa4,0x46,0x1c,0xa7};
        const uint8_t dx_iid_provider[16] = {0xb0,0x4c,0x6b,0x9c,0xf8,0x23,0xcc,0x49,0xa3,0xed,0x45,0xa5,0x50,0x00,0xa6,0xd2};
        const uint8_t dx_iid_container[16] = {0x2f,0x46,0x0f,0x7d,0x64,0x40,0x62,0x48,0xbc,0x7f,0x93,0x3e,0x50,0x58,0xc1,0x0f};
        const uint8_t dx_iid_unknown[16] = {0,0,0,0,0,0,0,0,0xc0,0,0,0,0,0,0,0x46};
        const uint8_t dx_iid_bogus[16] = {1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16};
        dmem.write_bytes(0x4300, dx_clsid, 16); dmem.write_bytes(0x4400, dx_iid_provider, 16);
        dmem.write_bytes(0x4420, dx_iid_unknown, 16); dmem.write_bytes(0x4440, dx_iid_container, 16);
        dmem.write_bytes(0x4460, dx_iid_bogus, 16);

        // CoCreateInstance: IUnknown and IDxDiagProvider are served; other IIDs, aggregation and null outs are refused.
        dmem.w32(0x4500, 0xdeadbeefu);
        CHECK(dcall("ole32.dll", "CoCreateInstance", {0x4300, 0, 0x17, 0x4460, 0x4500}) == 0x80004002u && dmem.r32(0x4500) == 0);
        CHECK(dcall("ole32.dll", "CoCreateInstance", {0x4300, 1, 0x17, 0x4400, 0x4500}) == 0x80040110u && dmem.r32(0x4500) == 0);
        CHECK(dcall("ole32.dll", "CoCreateInstance", {0x4300, 0, 0x17, 0x4400, 0}) == 0x80004003u);
        CHECK(dcall("ole32.dll", "CoCreateInstance", {0x4300, 0, 0x17, 0x4400, 0x4500}) == 0);
        const uint32_t prov = dmem.r32(0x4500);
        CHECK(prov != 0 && dxdiag::alive() == 1 && dhost.com.live() == 1);

        // QueryInterface and refcounts: IUnknown and IDxDiagProvider answer with the same proxy, IDxDiagContainer is refused.
        const uint32_t qout = 0x4520;
        CHECK(dcom(prov, 0, {0x4420, qout}) == 0 && dmem.r32(qout) == prov);
        CHECK(dcom(prov, 0, {0x4400, qout}) == 0 && dmem.r32(qout) == prov);
        dmem.w32(qout, 0);
        CHECK(dcom(prov, 0, {0x4440, qout}) == 0x80004002u && dmem.r32(qout) == 0);
        CHECK(dcom(prov, 2) == 2 && dcom(prov, 2) == 1);
        CHECK(dcom(prov, 1) == 2 && dcom(prov, 2) == 1);

        // GetRootContainer before Initialize: the out pointer is cleared and the provider reports CO_E_NOTINITIALIZED.
        CHECK(dcom(prov, 4, {0}) == 0x80070057u);
        dmem.w32(0x4510, 0xdeadbeefu);
        CHECK(dcom(prov, 4, {0x4510}) == 0x800401f0u && dmem.r32(0x4510) == 0);

        // Initialize rejects a null block, a dwSize under 16 and a foreign header version. A rejected call leaves it uninitialized.
        dmem.w32(0x4600, 16); dmem.w32(0x4604, 111);
        dmem.w32(0x4620, 8); dmem.w32(0x4624, 111);
        dmem.w32(0x4640, 16); dmem.w32(0x4644, 110);
        CHECK(dcom(prov, 3, {0}) == 0x80070057u);
        CHECK(dcom(prov, 3, {0x4620}) == 0x80070057u);
        CHECK(dcom(prov, 3, {0x4640}) == 0x80070057u);
        CHECK(dcom(prov, 4, {0x4510}) == 0x800401f0u);
        CHECK(dcom(prov, 3, {0x4600}) == 0);

        // GetRootContainer after Initialize returns the root, which is a distinct proxy.
        dmem.w32(0x4510, 0xdeadbeefu);
        CHECK(dcom(prov, 4, {0x4510}) == 0 && dmem.r32(0x4510) != 0);
        const uint32_t root = dmem.r32(0x4510);
        CHECK(root != prov && dxdiag::alive() == 2 && dhost.com.live() == 2);
        CHECK(dcom(root, 0, {0x4440, qout}) == 0 && dmem.r32(qout) == root && dcom(root, 2) == 1);
        CHECK(dcom(root, 0, {0x4400, qout}) == 0x80004002u && dmem.r32(qout) == 0);

        // Root container: one child, DxDiag_SystemInfo, and no properties.
        const uint32_t count = 0x4530, name_out = 0x4800;
        dmem.w32(count, 0xdeadbeefu);
        CHECK(dcom(root, 3, {count}) == 0 && dmem.r32(count) == 1);
        CHECK(dcom(root, 3, {0}) == 0x80070057u);
        CHECK(dcom(root, 6, {count}) == 0 && dmem.r32(count) == 0);
        CHECK(dcom(root, 4, {0, name_out, 64}) == 0 && dguest.wstr(name_out) == u"DxDiag_SystemInfo");
        CHECK(dcom(root, 4, {1, name_out, 64}) == 0x80070057u);
        CHECK(dcom(root, 4, {0, name_out, 0}) == 0x80070057u);
        // The name is 17 characters: a buffer of 5 keeps "DxDi", 17 keeps 16 characters, and 18 holds all of it.
        CHECK(dcom(root, 4, {0, name_out, 5}) == 0x8007007au && dguest.wstr(name_out) == u"DxDi");
        CHECK(dcom(root, 4, {0, name_out, 17}) == 0x8007007au && dguest.wstr(name_out) == u"DxDiag_SystemInf");
        CHECK(dcom(root, 4, {0, name_out, 18}) == 0 && dguest.wstr(name_out) == u"DxDiag_SystemInfo");

        // GetChildContainer matches the name case-insensitively; unknown, null and missing names are refused.
        const uint32_t child_out = 0x4538;
        dmem.w32(child_out, 0xdeadbeefu);
        CHECK(dcom(root, 5, {dguest.put_wstr(u"dxdiag_systeminfo"), child_out}) == 0 && dmem.r32(child_out) != 0);
        const uint32_t child = dmem.r32(child_out);
        dmem.w32(child_out, 0xdeadbeefu);
        CHECK(dcom(root, 5, {dguest.put_wstr(u"Missing"), child_out}) == 0x80070057u && dmem.r32(child_out) == 0);
        CHECK(dcom(root, 5, {0, child_out}) == 0x80070057u);
        CHECK(dcom(child, 5, {dguest.put_wstr(u"DxDiag_SystemInfo"), child_out}) == 0x80070057u && dmem.r32(child_out) == 0);

        // DxDiag_SystemInfo: no children, three properties; the enumerated names are the DirectX version fields.
        CHECK(dcom(child, 3, {count}) == 0 && dmem.r32(count) == 0);
        CHECK(dcom(child, 6, {count}) == 0 && dmem.r32(count) == 3);
        CHECK(dcom(child, 7, {0, name_out, 64}) == 0 && dguest.wstr(name_out) == u"dwDirectXVersionMajor");
        CHECK(dcom(child, 7, {1, name_out, 64}) == 0 && dguest.wstr(name_out) == u"dwDirectXVersionMinor");
        CHECK(dcom(child, 7, {2, name_out, 64}) == 0 && dguest.wstr(name_out) == u"szDirectXVersionLetter");
        CHECK(dcom(child, 7, {2, name_out, 4}) == 0x8007007au && dguest.wstr(name_out) == u"szD");
        CHECK(dcom(child, 7, {3, name_out, 64}) == 0x80070057u);
        CHECK(dcom(root, 7, {0, name_out, 64}) == 0x80070057u);

        // GetProp: the two DWORD fields are VT_UI4 (19); the letter is a VT_BSTR (8) with a 2-byte length prefix.
        const uint32_t major_var = 0x4580, letter_var = 0x45a0;
        const uint32_t major_name = dguest.put_wstr(u"dwDirectXVersionMajor");
        const uint32_t minor_name = dguest.put_wstr(u"dwDirectXVersionMinor");
        const uint32_t letter_name = dguest.put_wstr(u"szDirectXVersionLetter");
        for (uint32_t i = 0; i < 16; i += 4) { dmem.w32(major_var + i, 0xdeadbeefu); dmem.w32(letter_var + i, 0xdeadbeefu); }
        CHECK(dcom(child, 8, {major_name, major_var}) == 0 && dmem.r(major_var, 2) == 19 && dmem.r32(major_var + 8) == 9);
        CHECK(dcom(child, 8, {minor_name, major_var}) == 0 && dmem.r(major_var, 2) == 19 && dmem.r32(major_var + 8) == 0);
        CHECK(dcom(child, 8, {letter_name, letter_var}) == 0 && dmem.r(letter_var, 2) == 8);
        const uint32_t letter = dmem.r32(letter_var + 8);
        CHECK(letter != 0 && dmem.r32(letter - 4) == 2 && dguest.wstr(letter) == u"c");
        CHECK(dcom(child, 8, {dguest.put_wstr(u"dwMissing"), major_var}) == 0x80070057u && dmem.r(major_var, 2) == 0);
        CHECK(dcom(child, 8, {major_name, 0}) == 0x80070057u);
        CHECK(dcom(root, 8, {major_name, major_var}) == 0x80070057u && dmem.r(major_var, 2) == 0);

        // VariantClear: VT_UI4 is a POD scalar, VT_BSTR frees its guest string.
        CHECK(dcall("oleaut32.dll", "VariantClear", {major_var}) == 0 && dmem.r(major_var, 2) == 0 && dmem.r32(major_var + 8) == 0);
        CHECK(dcall("oleaut32.dll", "VariantClear", {letter_var}) == 0 && dmem.r(letter_var, 2) == 0);
        CHECK(dguest.heap.size_of(letter - 4) == 0);

        // Release every proxy: the last reference destroys each host object, and the alive count returns to zero.
        CHECK(dcom(child, 2) == 0 && dxdiag::alive() == 2 && dhost.com.live() == 2);
        CHECK(dcom(root, 2) == 0 && dxdiag::alive() == 1 && dhost.com.live() == 1);
        CHECK(dcom(prov, 2) == 0 && dxdiag::alive() == 0 && dhost.com.live() == 0);
    }

    std::printf("x86-ole32: %d checks, %d failures\n", checks, failures); return failures ? 1 : 0;
}
