// SPDX-License-Identifier: GPL-3.0-or-later
// Off-device tests for the DirectInput8 COM surface (host/x86/x86_dinput8.h): the registered DirectInput8Create and the
// CoCreateInstance path, CreateDevice for the system keyboard and mouse only, the IDirectInputDevice8 results, rejection
// of a `this` from another interface family, guest pointer checks (NULL, 4 GiB wrap, read-only page), the 256-device cap
// with reclaim on Release, and stdcall stack balance for every registered slot. Deterministic, console-free, no Wine.
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <string>
#include <vector>
#include "../host/x86/x86_win32.h"
#include "../host/x86/x86_pe.h"
#include "../host/x86/x86_dinput8.h"
using namespace x86;

static int failures = 0;
#define EXPECT(c, msg) do { if (!(c)) { ++failures; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, msg); } } while (0)

// Stack-dword counts from Wine 10.0 dinput.h, written out here so the test does not read the header's table.
static constexpr unsigned kWineDevice8[32] = {3,1,1,2,4,3,3,1,1,3,5,2,2,3,4,2,3,4,5,4,3,2,2,4,2,1,5,5,5,4,4,2};
static constexpr unsigned kWineDInput8[11] = {3,1,1,4,5,2,3,3,4,6,5};

// Offsets inside the data page. Each scratch area is sized for the largest structure stored there.
namespace dl {
constexpr uint32_t IID_A = 0x000, IID_W = 0x010, IID_DEV_A = 0x020, IID_DEV_W = 0x030, IID_UNK = 0x040, CLSID = 0x050;
constexpr uint32_t SYS_KBD = 0x060, SYS_MOUSE = 0x070, JOYSTICK = 0x080, OUT = 0x100, OUT2 = 0x104, CAPS = 0x200;
constexpr uint32_t STATE = 0x300, PROP = 0x400, INFO = 0x500, FORMAT = 0x960, FORMAT_BAD = 0x990, COUNT = 0x9C0, FIND = 0x9E0;
}

// A flat guest machine: code, data and stack pages plus the thunk page. The COM regions are mapped by the space itself.
struct Machine {
    Memory mem;
    ThunkTable thunks;
    ComSpace com;
    Cpu cpu{mem, thunks};
    static constexpr uint32_t CODE = 0x10000, DATA = 0x20000, STACK = 0x30000;
    Machine() {
        thunks.base = 0x7FFC0000;
        map_thunk_page(mem, thunks);
        mem.map(CODE, 4096, PROT_R | PROT_W);
        mem.map(DATA, 0x10000, PROT_R | PROT_W);
        mem.map(STACK, 4096, PROT_R | PROT_W);
        cpu.reg[ESP] = STACK + 4096 - 64;
        register_dinput8_com(com);
    }
    uint32_t at(uint32_t offset) const { return DATA + offset; }
    // Places `code` at CODE, runs it to the hlt stop, and reports whether the hlt was reached.
    bool run_code(const std::vector<uint8_t>& code) {
        mem.write_bytes(CODE, code.data(), uint32_t(code.size()));
        mem.protect(CODE, 4096, PROT_R | PROT_X);
        cpu.eip = CODE; cpu.reg[ESP] = STACK + 4096 - 64; cpu.exited = false; cpu.depth = 0;
        bool reached = false;
        try { cpu.run(0); } catch (const Fault& f) { reached = f.kind == FaultKind::Unsupported; }
        mem.protect(CODE, 4096, PROT_R | PROT_W);
        return reached;
    }
};

static void put32(Machine& m, uint32_t at, uint32_t value) { m.mem.w32(at, value); }
static void put_guid(Machine& m, uint32_t at, const DInput8Guid& guid) { m.mem.write_bytes(at, &guid, 16); }
static uint32_t get32(Machine& m, uint32_t at) { return m.mem.r32(at); }
// Guest stub address of vtable entry `index` of the proxy at `proxy`.
static uint32_t stub(Machine& m, uint32_t proxy, unsigned index) { return m.mem.r32(m.mem.r32(proxy) + 4 * index); }
static bool all_zero(Machine& m, uint32_t at, uint32_t size) {
    for (uint8_t b : m.mem.read_bytes(at, size)) if (b) return false;
    return true;
}

// Calls one vtable slot through guest code with `arity` stdcall dwords (this first, zeros after). Returns true when ESP is
// unchanged afterwards, which holds only if the stub pops exactly the dwords it was registered with.
static bool balanced(Machine& m, uint32_t proxy, unsigned index, unsigned arity) {
    std::vector<uint8_t> code;
    auto dword = [&code](uint32_t v) { for (int i = 0; i < 4; ++i) code.push_back(uint8_t(v >> (8 * i))); };
    code.insert(code.end(), {0x89, 0xE3});                // mov ebx, esp
    for (unsigned i = 1; i < arity; ++i) { code.push_back(0x68); dword(0); }
    code.push_back(0x68); dword(proxy);                  // push this
    code.push_back(0xB8); dword(stub(m, proxy, index));  // mov eax, stub
    code.insert(code.end(), {0xFF, 0xD0});                // call eax
    code.insert(code.end(), {0x89, 0xE2, 0xF4});          // mov edx, esp; hlt
    if (!m.run_code(code)) return false;
    return m.cpu.reg[EDX] == m.cpu.reg[EBX];
}

// Creates the factory through the C++ entry point; the guest sees the IDirectInput8A proxy it returns.
static uint32_t make_factory(Machine& m) {
    put_guid(m, m.at(dl::IID_A), dinput8_iid::input8a);
    put32(m, m.at(dl::OUT), 0);
    EXPECT(dinput8_create(m.com, m.cpu, m.at(dl::IID_A), m.at(dl::OUT), 0) == kDiOk, "DirectInput8Create A succeeds");
    return get32(m, m.at(dl::OUT));
}
// CreateDevice on the factory. Returns the HRESULT and leaves the new proxy in OUT2.
static uint32_t create_device(Machine& m, uint32_t factory, uint32_t guid_at, uint32_t punk = 0) {
    put32(m, m.at(dl::OUT2), 0);
    return m.cpu.call(stub(m, factory, 3), {factory, guid_at, m.at(dl::OUT2), punk});
}
static void put_format(Machine& m, uint32_t at, uint32_t size, uint32_t data_size = 256) {
    const uint32_t words[6] = {size, 16, 0, data_size, 0, 0};  // dwSize, dwObjSize, dwFlags, dwDataSize, dwNumObjs, rgodf
    m.mem.write_bytes(at, words, 24);
}
static void fill(Machine& m, uint32_t at, uint8_t value, uint32_t n) {
    const std::vector<uint8_t> bytes(n, value);
    m.mem.write_bytes(at, bytes.data(), n);
}

static void test_factory_paths() {
    Machine m;
    Host host;
    Registry registry;
    register_dinput8(registry, host);
    const auto entry = registry.map.find({std::string("dinput8.dll"), std::string("directinput8create")});
    EXPECT(entry != registry.map.end(), "DirectInput8Create is registered");
    if (entry == registry.map.end()) return;
    EXPECT(entry->second.argc == 5, "DirectInput8Create pops 5 dwords");
    const uint32_t create = m.thunks.add(entry->second);
    put_guid(m, m.at(dl::IID_A), dinput8_iid::input8a);
    put_guid(m, m.at(dl::IID_W), dinput8_iid::input8w);
    put_guid(m, m.at(dl::IID_UNK), dinput8_iid::unknown);
    put_guid(m, m.at(dl::IID_DEV_A), dinput8_iid::device8a);
    for (uint32_t iid : {dl::IID_A, dl::IID_W, dl::IID_UNK}) {
        put32(m, m.at(dl::OUT), 0);
        EXPECT(m.cpu.call(create, {0, 0x0800, m.at(iid), m.at(dl::OUT), 0}) == kDiOk, "DirectInput8Create A, W and IUnknown succeed");
        EXPECT(get32(m, m.at(dl::OUT)) != 0, "DirectInput8Create wrote a proxy");
    }
    put32(m, m.at(dl::OUT), 0xFFFFFFFFu);
    EXPECT(m.cpu.call(create, {0, 0x0800, m.at(dl::IID_DEV_A), m.at(dl::OUT), 0}) == kDiNoInterface, "factory refuses the device IID");
    EXPECT(get32(m, m.at(dl::OUT)) == 0, "refused query zeroes the out pointer");
    EXPECT(m.cpu.call(create, {0, 0x0800, m.at(dl::IID_A), m.at(dl::OUT), 1}) == kDiNoAggregation, "pUnkOuter is refused");
    EXPECT(m.cpu.call(create, {0, 0x0800, m.at(dl::IID_A), 0, 0}) == kDiPointer, "NULL out is E_POINTER");

    // CoCreateInstance on the CLSID returns the factory; a different CLSID falls to DEVICENOTREG.
    const uint32_t cocreate = m.thunks.add(Thunk{"ole32.dll", "CoCreateInstance", Conv::Stdcall, 5,
        [&host](Cpu& c) -> uint32_t { return dinput8_cocreate(host.com, c); }});
    put_guid(m, m.at(dl::CLSID), dinput8_iid::clsid);
    put32(m, m.at(dl::OUT2), 0);
    EXPECT(m.cpu.call(cocreate, {m.at(dl::CLSID), 0, 1, m.at(dl::IID_W), m.at(dl::OUT2)}) == kDiOk, "CoCreateInstance DirectInput8W succeeds");
    EXPECT(get32(m, m.at(dl::OUT2)) != 0, "CoCreateInstance wrote a proxy");
    put32(m, m.at(dl::OUT2), 0xFFFFFFFFu);
    EXPECT(m.cpu.call(cocreate, {m.at(dl::IID_W), 0, 1, m.at(dl::IID_W), m.at(dl::OUT2)}) == kDiDeviceNotReg, "other CLSID is DEVICENOTREG");
    EXPECT(get32(m, m.at(dl::OUT2)) == 0, "DEVICENOTREG zeroes the out pointer");
    EXPECT(m.cpu.call(cocreate, {m.at(dl::CLSID), 1, 1, m.at(dl::IID_W), m.at(dl::OUT2)}) == kDiNoAggregation, "CoCreateInstance refuses an outer");
    // Another class with an outer must still fall through to the caller's next class, as before the DirectInput path.
    EXPECT(m.cpu.call(cocreate, {m.at(dl::IID_W), 1, 1, m.at(dl::IID_W), m.at(dl::OUT2)}) == kDiDeviceNotReg, "other CLSID with an outer falls through");
}

static void test_create_device() {
    Machine m;
    const uint32_t factory = make_factory(m);
    put_guid(m, m.at(dl::SYS_KBD), dinput8_iid::sys_keyboard);
    put_guid(m, m.at(dl::SYS_MOUSE), dinput8_iid::sys_mouse);
    put_guid(m, m.at(dl::JOYSTICK), DInput8Guid{0x6F1D2B70, 0xD5A0, 0x11CF, {0xBF, 0xC7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00}});
    EXPECT(create_device(m, factory, m.at(dl::SYS_KBD)) == kDiOk, "CreateDevice keyboard succeeds");
    EXPECT(get32(m, m.at(dl::OUT2)) != 0, "keyboard proxy written");
    EXPECT(create_device(m, factory, m.at(dl::SYS_MOUSE)) == kDiOk, "CreateDevice mouse succeeds");
    EXPECT(create_device(m, factory, m.at(dl::JOYSTICK)) == kDiDeviceNotReg, "joystick GUID is DEVICENOTREG");
    EXPECT(get32(m, m.at(dl::OUT2)) == 0, "joystick leaves the out pointer zero");
    EXPECT(create_device(m, factory, m.at(dl::SYS_KBD), m.at(dl::IID_W)) == kDiNoAggregation, "CreateDevice refuses an outer");
    EXPECT(create_device(m, factory, m.at(dl::JOYSTICK), m.at(dl::IID_W)) == kDiDeviceNotReg, "unknown GUID with an outer is DEVICENOTREG");
    EXPECT(m.cpu.call(stub(m, factory, 3), {factory, m.at(dl::SYS_KBD), 0, 0}) == kDiPointer, "CreateDevice NULL out is E_POINTER");
    EXPECT(m.cpu.call(stub(m, factory, 3), {factory, 0, m.at(dl::OUT2), 0}) == kDiPointer, "CreateDevice NULL guid is E_POINTER");
    EXPECT(m.cpu.call(stub(m, factory, 3), {factory, 0xFFFFFFF8u, m.at(dl::OUT2), 0}) == kDiPointer, "CreateDevice guid wrapping past 4 GiB is E_POINTER");
    EXPECT(dinput8_shared().live_devices == 2, "two devices alive");
    // FindDevice: pguidInstance is zeroed in full on the not-found path, and an unwritable pointer is E_POINTER.
    fill(m, m.at(dl::FIND), 0xAA, 16);
    EXPECT(m.cpu.call(stub(m, factory, 8), {factory, 0, 0, m.at(dl::FIND)}) == kDiDeviceNotReg, "FindDevice is DEVICENOTREG");
    EXPECT(all_zero(m, m.at(dl::FIND), 16), "FindDevice zeroes all 16 bytes of pguidInstance");
    const uint32_t read_only = 0x42000;
    m.mem.map(read_only, 4096, PROT_R | PROT_W);
    fill(m, read_only, 0xAA, 16);
    m.mem.protect(read_only, 4096, PROT_R);
    EXPECT(m.cpu.call(stub(m, factory, 8), {factory, 0, 0, read_only}) == kDiPointer, "FindDevice on a read-only pguidInstance is E_POINTER");
    EXPECT(!all_zero(m, read_only, 16), "a read-only pguidInstance is untouched");
    m.mem.protect(read_only, 4096, PROT_R | PROT_W);
    EXPECT(m.cpu.call(stub(m, factory, 8), {factory, 0, 0, 0}) == kDiDeviceNotReg, "FindDevice with a NULL pguidInstance is DEVICENOTREG");
}

static void test_device_methods() {
    Machine m;
    const uint32_t factory = make_factory(m);
    put_guid(m, m.at(dl::SYS_KBD), dinput8_iid::sys_keyboard);
    EXPECT(create_device(m, factory, m.at(dl::SYS_KBD)) == kDiOk, "keyboard created");
    const uint32_t dev = get32(m, m.at(dl::OUT2));
    put_format(m, m.at(dl::FORMAT), 24, 40);  // dwDataSize 40
    put_format(m, m.at(dl::FORMAT_BAD), 20);

    EXPECT(m.cpu.call(stub(m, dev, 7), {dev}) == kDiInvalidArg, "Acquire before SetDataFormat is E_INVALIDARG");
    std::vector<uint8_t> aa(64, 0xAA);
    m.mem.write_bytes(m.at(dl::STATE), aa.data(), 64);
    EXPECT(m.cpu.call(stub(m, dev, 9), {dev, 40, m.at(dl::STATE)}) == kDiNotAcquired, "GetDeviceState before Acquire is NOTACQUIRED");
    EXPECT(!all_zero(m, m.at(dl::STATE), 40), "NOTACQUIRED leaves the buffer alone");
    EXPECT(m.cpu.call(stub(m, dev, 11), {dev, m.at(dl::FORMAT_BAD)}) == kDiInvalidArg, "SetDataFormat with dwSize 20 is E_INVALIDARG");
    EXPECT(m.cpu.call(stub(m, dev, 11), {dev, m.at(dl::FORMAT)}) == kDiOk, "SetDataFormat succeeds");
    EXPECT(m.cpu.call(stub(m, dev, 12), {dev, 0}) == kDiOk, "SetEventNotification succeeds");
    EXPECT(m.cpu.call(stub(m, dev, 13), {dev, 0, 0}) == kDiOk, "SetCooperativeLevel succeeds");
    EXPECT(m.cpu.call(stub(m, dev, 7), {dev}) == kDiOk, "Acquire succeeds");
    EXPECT(m.cpu.call(stub(m, dev, 7), {dev}) == kDiNoEffect, "second Acquire is S_FALSE");
    EXPECT(m.cpu.call(stub(m, dev, 9), {dev, 0, m.at(dl::STATE)}) == kDiInvalidArg, "GetDeviceState with cbData 0 is E_INVALIDARG");
    EXPECT(m.cpu.call(stub(m, dev, 9), {dev, 32, m.at(dl::STATE)}) == kDiInvalidArg, "GetDeviceState with cbData other than dwDataSize is E_INVALIDARG");
    EXPECT(!all_zero(m, m.at(dl::STATE), 40), "a rejected size leaves the buffer alone");
    EXPECT(m.cpu.call(stub(m, dev, 9), {dev, 40, m.at(dl::STATE)}) == kDiOk, "GetDeviceState with cbData equal to dwDataSize succeeds");
    EXPECT(all_zero(m, m.at(dl::STATE), 40), "GetDeviceState zero-fills exactly dwDataSize bytes");
    EXPECT(m.mem.read_bytes(m.at(dl::STATE) + 40, 1)[0] == 0xAA, "the byte past dwDataSize is untouched");
    EXPECT(m.cpu.call(stub(m, dev, 9), {dev, 40, 0xFFFFFFF0u}) == kDiPointer, "GetDeviceState wrapping past 4 GiB is E_POINTER");
    EXPECT(m.cpu.call(stub(m, dev, 9), {dev, 40, 0}) == kDiPointer, "GetDeviceState NULL buffer is E_POINTER");
    EXPECT(m.cpu.call(stub(m, dev, 9), {dev, 40, 0x40000}) == kDiPointer, "GetDeviceState unmapped buffer is E_POINTER");
    // A data format above 64 KiB is refused even when cbData matches it.
    EXPECT(create_device(m, factory, m.at(dl::SYS_KBD)) == kDiOk, "second keyboard created");
    const uint32_t big = get32(m, m.at(dl::OUT2));
    put_format(m, m.at(dl::FORMAT_BAD), 24, 70000);
    EXPECT(m.cpu.call(stub(m, big, 11), {big, m.at(dl::FORMAT_BAD)}) == kDiOk, "SetDataFormat with 70000 bytes succeeds");
    EXPECT(m.cpu.call(stub(m, big, 7), {big}) == kDiOk, "the 70000-byte keyboard acquires");
    EXPECT(m.cpu.call(stub(m, big, 9), {big, 70000, m.at(dl::STATE)}) == kDiInvalidArg, "GetDeviceState above 64 KiB is E_INVALIDARG");
    put32(m, m.at(dl::COUNT), 0xFFu);
    EXPECT(m.cpu.call(stub(m, dev, 10), {dev, 16, 0, m.at(dl::COUNT), 0}) == kDiOk, "GetDeviceData succeeds");
    EXPECT(get32(m, m.at(dl::COUNT)) == 0, "GetDeviceData returns zero items");
    EXPECT(m.cpu.call(stub(m, dev, 10), {dev, 8, 0, m.at(dl::COUNT), 0}) == kDiInvalidArg, "GetDeviceData with cbObjectData 8 is E_INVALIDARG");
    EXPECT(m.cpu.call(stub(m, dev, 10), {dev, 16, 0, 0, 0}) == kDiPointer, "GetDeviceData NULL count is E_POINTER");
    EXPECT(m.cpu.call(stub(m, dev, 25), {dev}) == kDiNoEffect, "Poll while acquired is DI_NOEFFECT");
    EXPECT(m.cpu.call(stub(m, dev, 8), {dev}) == kDiOk, "Unacquire succeeds");
    EXPECT(m.cpu.call(stub(m, dev, 8), {dev}) == kDiNoEffect, "second Unacquire is DI_NOEFFECT");
    EXPECT(m.cpu.call(stub(m, dev, 25), {dev}) == kDiNotAcquired, "Poll while unacquired is NOTACQUIRED");
    EXPECT(m.cpu.call(stub(m, dev, 10), {dev, 16, 0, m.at(dl::COUNT), 0}) == kDiNotAcquired, "GetDeviceData while unacquired is NOTACQUIRED");
    EXPECT(m.cpu.call(stub(m, dev, 14), {dev, 0, 0, 0}) == kDiNotImpl, "GetObjectInfo is DIERR_UNSUPPORTED");
    EXPECT(m.cpu.call(stub(m, dev, 16), {dev, 0, 0}) == kDiNotImpl, "RunControlPanel is DIERR_UNSUPPORTED");
    EXPECT(m.cpu.call(stub(m, dev, 4), {dev, 0, 0, 0}) == kDiOk, "EnumObjects reports no objects");

    // Capabilities: 24-byte and 44-byte forms, plus the bad sizes and the NULL pointer.
    put32(m, m.at(dl::CAPS), 24);
    EXPECT(m.cpu.call(stub(m, dev, 3), {dev, m.at(dl::CAPS)}) == kDiOk, "GetCapabilities 24 succeeds");
    EXPECT(get32(m, m.at(dl::CAPS) + 4) == kDidcAttached, "keyboard reports DIDC_ATTACHED");
    EXPECT(get32(m, m.at(dl::CAPS) + 8) == kDi8DevTypeKeyboard, "keyboard dwDevType is 0x413");
    EXPECT(get32(m, m.at(dl::CAPS) + 12) == 0 && get32(m, m.at(dl::CAPS) + 16) == 128, "keyboard has 0 axes and 128 buttons");
    put32(m, m.at(dl::CAPS), 44);
    EXPECT(m.cpu.call(stub(m, dev, 3), {dev, m.at(dl::CAPS)}) == kDiOk, "GetCapabilities 44 succeeds");
    put32(m, m.at(dl::CAPS), 20);
    EXPECT(m.cpu.call(stub(m, dev, 3), {dev, m.at(dl::CAPS)}) == kDiInvalidArg, "GetCapabilities with dwSize 20 is E_INVALIDARG");
    EXPECT(m.cpu.call(stub(m, dev, 3), {dev, 0}) == kDiPointer, "GetCapabilities NULL is E_POINTER");
    EXPECT(m.cpu.call(stub(m, dev, 3), {dev, 0xFFFFFFFCu}) == kDiPointer, "GetCapabilities wrapping past 4 GiB is E_POINTER");
    // Read-only page: dwSize reads fine, the write back must fail with E_POINTER and leave the page as it was.
    const uint32_t read_only = 0x40000;
    m.mem.map(read_only, 4096, PROT_R | PROT_W);
    put32(m, read_only, 24);
    m.mem.protect(read_only, 4096, PROT_R);
    EXPECT(m.cpu.call(stub(m, dev, 3), {dev, read_only}) == kDiPointer, "GetCapabilities on a read-only page is E_POINTER");
    EXPECT(get32(m, read_only) == 24, "read-only page is untouched");
    m.mem.protect(read_only, 4096, PROT_R | PROT_W);

    // Mouse: dwDevType 0x212, 3 axes, 3 buttons.
    put_guid(m, m.at(dl::SYS_MOUSE), dinput8_iid::sys_mouse);
    EXPECT(create_device(m, factory, m.at(dl::SYS_MOUSE)) == kDiOk, "mouse created");
    const uint32_t mouse = get32(m, m.at(dl::OUT2));
    put32(m, m.at(dl::CAPS), 44);
    EXPECT(m.cpu.call(stub(m, mouse, 3), {mouse, m.at(dl::CAPS)}) == kDiOk, "mouse GetCapabilities succeeds");
    EXPECT(get32(m, m.at(dl::CAPS) + 8) == kDi8DevTypeMouse, "mouse dwDevType is 0x212");
    EXPECT(get32(m, m.at(dl::CAPS) + 12) == 3 && get32(m, m.at(dl::CAPS) + 16) == 3, "mouse has 3 axes and 3 buttons");
    EXPECT(m.cpu.call(stub(m, mouse, 9), {mouse, 16, m.at(dl::STATE)}) == kDiNotAcquired, "mouse GetDeviceState before Acquire is NOTACQUIRED");
}

static void test_properties_and_info() {
    Machine m;
    const uint32_t factory = make_factory(m);
    put_guid(m, m.at(dl::SYS_KBD), dinput8_iid::sys_keyboard);
    EXPECT(create_device(m, factory, m.at(dl::SYS_KBD)) == kDiOk, "keyboard created");
    const uint32_t dev = get32(m, m.at(dl::OUT2));
    const uint32_t prop = m.at(dl::PROP);
    auto header = [&](uint32_t size, uint32_t header_size, uint32_t data) {
        put32(m, prop, size); put32(m, prop + 4, header_size); put32(m, prop + 8, 0); put32(m, prop + 12, 0); put32(m, prop + 16, data);
    };
    header(20, 16, 0);
    EXPECT(m.cpu.call(stub(m, dev, 5), {dev, 1, prop}) == kDiOk, "GetProperty BUFFERSIZE succeeds");
    EXPECT(get32(m, prop + 16) == 0, "default buffer size is 0");
    header(20, 16, 64);
    EXPECT(m.cpu.call(stub(m, dev, 6), {dev, 1, prop}) == kDiOk, "SetProperty BUFFERSIZE succeeds");
    header(20, 16, 0);
    EXPECT(m.cpu.call(stub(m, dev, 5), {dev, 1, prop}) == kDiOk && get32(m, prop + 16) == 64, "buffer size reads back 64");
    EXPECT(m.cpu.call(stub(m, dev, 5), {dev, 2, prop}) == kDiOk && get32(m, prop + 16) == kDiPropAxisModeRel, "default axis mode is REL");
    header(20, 16, 0);
    EXPECT(m.cpu.call(stub(m, dev, 6), {dev, 2, prop}) == kDiOk, "SetProperty AXISMODE succeeds");
    header(20, 16, 0);
    EXPECT(m.cpu.call(stub(m, dev, 5), {dev, 2, prop}) == kDiOk && get32(m, prop + 16) == 0, "axis mode reads back 0");
    header(20, 16, 0);
    EXPECT(m.cpu.call(stub(m, dev, 5), {dev, 99, prop}) == kDiNotImpl, "unknown property is DIERR_UNSUPPORTED");
    header(16, 16, 0);
    EXPECT(m.cpu.call(stub(m, dev, 5), {dev, 1, prop}) == kDiInvalidArg, "DIPROPDWORD with dwSize 16 is E_INVALIDARG");
    header(20, 20, 0);
    EXPECT(m.cpu.call(stub(m, dev, 5), {dev, 1, prop}) == kDiInvalidArg, "dwHeaderSize other than 16 is E_INVALIDARG");
    EXPECT(m.cpu.call(stub(m, dev, 5), {dev, 1, 0}) == kDiPointer, "NULL header is E_POINTER");
    // A read-only header: SetProperty only reads it, GetProperty must also write dwData back.
    const uint32_t read_only = 0x41000;
    m.mem.map(read_only, 4096, PROT_R | PROT_W);
    put32(m, read_only, 20); put32(m, read_only + 4, 16); put32(m, read_only + 16, 32);
    m.mem.protect(read_only, 4096, PROT_R);
    EXPECT(m.cpu.call(stub(m, dev, 6), {dev, 1, read_only}) == kDiOk, "SetProperty reads a read-only header");
    EXPECT(m.cpu.call(stub(m, dev, 5), {dev, 1, read_only}) == kDiPointer, "GetProperty on a read-only header is E_POINTER");

    // DIDEVICEINSTANCE: the A form is 580 bytes (560 for DX3), the W form 1100 (1080 for DX3).
    put32(m, m.at(dl::INFO), 580);
    EXPECT(m.cpu.call(stub(m, dev, 15), {dev, m.at(dl::INFO)}) == kDiOk, "GetDeviceInfo A succeeds");
    const uint32_t info = m.at(dl::INFO);
    EXPECT(get32(m, info) == 580, "GetDeviceInfo leaves dwSize alone");
    EXPECT(get32(m, info + 36) == kDi8DevTypeKeyboard, "GetDeviceInfo reports the keyboard dwDevType");
    const auto guid = m.mem.read_bytes(info + 4, 16);
    EXPECT(std::memcmp(guid.data(), &dinput8_iid::sys_keyboard, 16) == 0, "guidInstance is GUID_SysKeyboard");
    const auto name = m.mem.read_bytes(info + 40, 9);
    EXPECT(std::string(name.begin(), name.begin() + 8) == "Keyboard" && name[8] == 0, "tszInstanceName is Keyboard");
    const auto product = m.mem.read_bytes(info + 300, 9);
    EXPECT(std::string(product.begin(), product.begin() + 8) == "Keyboard", "tszProductName is Keyboard");
    EXPECT(get32(m, info + 576) == 0x00060001u, "DX8 HID usage page 1 and usage 6 for the keyboard");
    put32(m, info, 560);
    EXPECT(m.cpu.call(stub(m, dev, 15), {dev, info}) == kDiOk, "GetDeviceInfo A with the DX3 size succeeds");
    put32(m, info, 1100);
    EXPECT(m.cpu.call(stub(m, dev, 15), {dev, info}) == kDiInvalidArg, "GetDeviceInfo A with the W size is E_INVALIDARG");
    put32(m, info, 0);
    EXPECT(m.cpu.call(stub(m, dev, 15), {dev, info}) == kDiInvalidArg, "GetDeviceInfo with dwSize 0 is E_INVALIDARG");

    // QueryInterface to the W interface gives a second proxy for the same device, which reports W strings.
    put_guid(m, m.at(dl::IID_DEV_W), dinput8_iid::device8w);
    put32(m, m.at(dl::OUT2), 0);
    EXPECT(m.cpu.call(stub(m, dev, 0), {dev, m.at(dl::IID_DEV_W), m.at(dl::OUT2)}) == kDiOk, "QueryInterface to IDirectInputDevice8W succeeds");
    const uint32_t wide = get32(m, m.at(dl::OUT2));
    EXPECT(wide != 0 && wide != dev, "IDirectInputDevice8W is a separate proxy");
    put32(m, info, 1100);
    EXPECT(m.cpu.call(stub(m, wide, 15), {wide, info}) == kDiOk, "GetDeviceInfo W succeeds");
    EXPECT(m.cpu.call(stub(m, dev, 15), {dev, info}) == kDiInvalidArg, "the A proxy still refuses the W size");
    const auto wname = m.mem.read_bytes(info + 40, 16);
    EXPECT(wname[0] == 'K' && wname[1] == 0 && wname[2] == 'e' && wname[3] == 0 && wname[14] == 'd' && wname[15] == 0, "tszInstanceName is UTF-16 Keyboard");
    put_guid(m, m.at(dl::IID_UNK), dinput8_iid::unknown);
    EXPECT(m.cpu.call(stub(m, wide, 0), {wide, m.at(dl::IID_UNK), m.at(dl::OUT2)}) == kDiOk, "QueryInterface IUnknown from W succeeds");
    EXPECT(get32(m, m.at(dl::OUT2)) == wide, "IUnknown query on a W proxy returns the same proxy");
    EXPECT(m.cpu.call(stub(m, dev, 0), {dev, m.at(dl::IID_A), m.at(dl::OUT2)}) == kDiNoInterface, "device refuses the factory IID");
    put32(m, m.at(dl::OUT2), 0xFFFFFFFFu);
    EXPECT(m.cpu.call(stub(m, dev, 0), {dev, m.at(dl::IID_A), m.at(dl::OUT2)}) == kDiNoInterface && get32(m, m.at(dl::OUT2)) == 0, "refused device query zeroes the out pointer");
}

static void test_cross_family_this() {
    Machine m;
    const uint32_t factory = make_factory(m);
    put_guid(m, m.at(dl::SYS_KBD), dinput8_iid::sys_keyboard);
    EXPECT(create_device(m, factory, m.at(dl::SYS_KBD)) == kDiOk, "keyboard created");
    const uint32_t dev = get32(m, m.at(dl::OUT2));
    // A factory stub handed a device `this` (and the reverse) must fail with E_INVALIDARG, not touch the other host object.
    put32(m, m.at(dl::OUT2), 0);
    EXPECT(m.cpu.call(stub(m, factory, 3), {dev, m.at(dl::SYS_KBD), m.at(dl::OUT2), 0}) == kDiInvalidArg, "factory CreateDevice on a device this is E_INVALIDARG");
    EXPECT(get32(m, m.at(dl::OUT2)) == 0, "mismatched call leaves the out pointer alone");
    EXPECT(m.cpu.call(stub(m, dev, 3), {factory, m.at(dl::CAPS)}) == kDiInvalidArg, "device GetCapabilities on a factory this is E_INVALIDARG");
    EXPECT(m.cpu.call(stub(m, dev, 9), {factory, 16, m.at(dl::STATE)}) == kDiInvalidArg, "device GetDeviceState on a factory this is E_INVALIDARG");
    EXPECT(m.cpu.call(stub(m, factory, 0), {dev, m.at(dl::IID_UNK), m.at(dl::OUT2)}) == kDiInvalidArg, "factory QueryInterface on a device this is E_INVALIDARG");
    EXPECT(m.cpu.call(stub(m, dev, 25), {factory}) == kDiInvalidArg, "device Poll on a factory this is E_INVALIDARG");
}

static void test_device_cap() {
    {
        Machine m;
        const uint32_t factory = make_factory(m);
        put_guid(m, m.at(dl::SYS_KBD), dinput8_iid::sys_keyboard);
        std::vector<uint32_t> devices;
        bool all_created = true;
        for (uint32_t i = 0; i < kMaxDInput8Devices; ++i) {
            all_created = all_created && create_device(m, factory, m.at(dl::SYS_KBD)) == kDiOk;
            devices.push_back(get32(m, m.at(dl::OUT2)));
        }
        EXPECT(all_created, "256 devices can be created");
        EXPECT(dinput8_shared().live_devices == kMaxDInput8Devices, "256 devices are live");
        EXPECT(create_device(m, factory, m.at(dl::SYS_KBD)) == kDiOutOfMemory, "the 257th device is E_OUTOFMEMORY");
        EXPECT(get32(m, m.at(dl::OUT2)) == 0, "a capped create leaves the out pointer zero");
        EXPECT(m.cpu.call(stub(m, devices[0], 2), {devices[0]}) == 0, "releasing the last reference returns 0");
        EXPECT(dinput8_shared().live_devices == kMaxDInput8Devices - 1, "release frees a slot");
        EXPECT(create_device(m, factory, m.at(dl::SYS_KBD)) == kDiOk, "a freed slot can be used again");
    }
    EXPECT(dinput8_shared().live_devices == 0, "machine teardown frees every device");
}

// Each registered slot is called once through guest code: the callee must pop exactly the dwords it was registered with.
static void test_arity_and_balance() {
    Machine m;
    const uint32_t factory = make_factory(m);
    put_guid(m, m.at(dl::SYS_KBD), dinput8_iid::sys_keyboard);
    EXPECT(create_device(m, factory, m.at(dl::SYS_KBD)) == kDiOk, "keyboard created");
    const uint32_t dev = get32(m, m.at(dl::OUT2));
    EXPECT(m.com.by_name("IDirectInputDevice8A").slots == 32, "IDirectInputDevice8A has 32 slots");
    EXPECT(m.com.by_name("IDirectInputDevice8W").slots == 32, "IDirectInputDevice8W has 32 slots");
    EXPECT(m.com.by_name("IDirectInput8A").slots == 11, "IDirectInput8A has 11 slots");
    for (unsigned index = 3; index < 32; ++index) {
        const auto& method = m.com.by_name("IDirectInputDevice8A").methods.at(index);
        EXPECT(method.argc == kWineDevice8[index], "IDirectInputDevice8A argc matches Wine");
    }
    for (unsigned index = 0; index < 32; ++index) {
        if (index == 1 || index == 2) continue;  // IUnknown defaults: AddRef and Release, run as a pair below
        EXPECT(balanced(m, dev, index, kWineDevice8[index]), "device slot leaves ESP balanced");
    }
    EXPECT(balanced(m, dev, 1, 1), "AddRef leaves ESP balanced");
    EXPECT(balanced(m, dev, 2, 1), "Release leaves ESP balanced");
    for (unsigned index = 0; index < 11; ++index) {
        EXPECT(balanced(m, factory, index, kWineDInput8[index]), "factory slot leaves ESP balanced");
    }
}

// EnumDevices. The guest callback is a host thunk that copies each DIDEVICEINSTANCE it is handed and returns `keep_going`.
struct EnumSeen { uint32_t size = 0, pv = 0; std::vector<uint8_t> bytes; };
static uint32_t make_enum_callback(Machine& m, std::vector<EnumSeen>& seen, uint32_t keep_going) {
    return m.thunks.add(Thunk{"test.dll", "EnumDevicesCallback", Conv::Stdcall, 2, [&m, &seen, keep_going](Cpu& c) -> uint32_t {
        EnumSeen s;
        s.pv = c.arg(1);
        s.size = m.mem.r32(c.arg(0));
        s.bytes = m.mem.read_bytes(c.arg(0), s.size < 1100u ? s.size : 1100u);
        seen.push_back(s);
        return keep_going;
    }});
}
// IDirectInput8::EnumDevices through the vtable (slot 4): this, dwDevType, lpCallback, pvRef, dwFlags.
static uint32_t enum_devices(Machine& m, uint32_t factory, uint32_t dev_type, uint32_t callback, uint32_t pv_ref, uint32_t flags) {
    return m.cpu.call(stub(m, factory, 4), {factory, dev_type, callback, pv_ref, flags});
}
static uint32_t make_wide_factory(Machine& m) {
    put_guid(m, m.at(dl::IID_W), dinput8_iid::input8w);
    put32(m, m.at(dl::OUT), 0);
    EXPECT(dinput8_create(m.com, m.cpu, m.at(dl::IID_W), m.at(dl::OUT), 0) == kDiOk, "DirectInput8Create W succeeds");
    return get32(m, m.at(dl::OUT));
}
static uint32_t word32(const std::vector<uint8_t>& b, size_t at) {
    uint32_t v = 0;
    if (b.size() >= at + 4) std::memcpy(&v, b.data() + at, 4);
    return v;
}
static bool guid_at(const std::vector<uint8_t>& b, size_t at, const DInput8Guid& guid) {
    return b.size() >= at + 16 && std::memcmp(b.data() + at, &guid, 16) == 0;
}
// True when `at` holds `name` as ASCII, or as UTF-16LE when `wide`, followed by a NUL unit.
static bool name_at(const std::vector<uint8_t>& b, size_t at, const char* name, bool wide) {
    const size_t len = std::strlen(name), unit = wide ? 2 : 1;
    if (b.size() < at + (len + 1) * unit) return false;
    for (size_t i = 0; i <= len; ++i) {
        if (b[at + i * unit] != (i < len ? uint8_t(name[i]) : 0)) return false;
        if (wide && b[at + i * unit + 1] != 0) return false;
    }
    return true;
}
// Checks one DIDEVICEINSTANCE handed out by EnumDevices: the system mouse or keyboard in the A or W form.
static void expect_instance(const EnumSeen& s, bool wide, bool keyboard, uint32_t pv_ref) {
    const uint32_t full_size = wide ? 1100u : 580u, name_bytes = wide ? 520u : 260u;
    const DInput8Guid& guid = keyboard ? dinput8_iid::sys_keyboard : dinput8_iid::sys_mouse;
    const char* name = keyboard ? "Keyboard" : "Mouse";
    const auto& b = s.bytes;
    EXPECT(s.pv == pv_ref, "EnumDevices passes pvRef unchanged");
    EXPECT(s.size == full_size && word32(b, 0) == full_size, "EnumDevices passes the DX8 dwSize");
    EXPECT(guid_at(b, 4, guid), "guidInstance is the system device");
    EXPECT(guid_at(b, 20, guid), "guidProduct is the system device");
    EXPECT(word32(b, 36) == (keyboard ? kDi8DevTypeKeyboard : kDi8DevTypeMouse), "dwDevType is the system device type");
    EXPECT(name_at(b, 40, name, wide), "tszInstanceName is the device name");
    EXPECT(name_at(b, 40 + name_bytes, name, wide), "tszProductName is the device name");
    EXPECT(word32(b, full_size - 4) == (keyboard ? 0x00060001u : 0x00020001u), "HID page 1 with usage 6 (keyboard) or 2 (mouse)");
}

static void test_enum_devices() {
    constexpr uint32_t pv_ref = 0x5A5A1234u;
    for (const bool wide : {false, true}) {
        Machine m;
        const uint32_t factory = wide ? make_wide_factory(m) : make_factory(m);
        std::vector<EnumSeen> seen;
        const uint32_t callback = make_enum_callback(m, seen, 1);
        const uint32_t esp = m.cpu.reg[ESP];
        EXPECT(enum_devices(m, factory, 0, callback, pv_ref, 0) == kDiOk, "EnumDevices with ALL succeeds");
        EXPECT(m.cpu.reg[ESP] == esp, "EnumDevices leaves ESP balanced");
        EXPECT(seen.size() == 2, "ALL reports the mouse and the keyboard");
        if (seen.size() != 2) continue;
        expect_instance(seen[0], wide, false, pv_ref);
        expect_instance(seen[1], wide, true, pv_ref);
    }
}

static void test_enum_device_filters() {
    Machine m;
    const uint32_t factory = make_factory(m);
    std::vector<EnumSeen> seen;
    const uint32_t callback = make_enum_callback(m, seen, 1);
    // POINTER (2) and MOUSE (0x12) select the mouse. KEYBOARD (3) and 0x13 select the keyboard. DEVICE (1), GAMECTRL (4)
    // and other classes select neither.
    struct Case { uint32_t dev_type; size_t calls; bool keyboard; };
    for (const Case k : {Case{2, 1, false}, Case{3, 1, true}, Case{0x12, 1, false}, Case{0x13, 1, true}, Case{1, 0, false}, Case{4, 0, false}, Case{0x99, 0, false}}) {
        seen.clear();
        EXPECT(enum_devices(m, factory, k.dev_type, callback, 0, 0) == kDiOk, "EnumDevices with a class filter succeeds");
        EXPECT(seen.size() == k.calls, "the class filter selects the expected number of devices");
        if (k.calls == 1 && seen.size() == 1) expect_instance(seen[0], false, k.keyboard, 0);
    }
}

static void test_enum_flags_and_stop() {
    Machine m;
    const uint32_t factory = make_factory(m);
    std::vector<EnumSeen> seen;
    const uint32_t callback = make_enum_callback(m, seen, 1);
    EXPECT(enum_devices(m, factory, 0, callback, 0, 0x100u) == kDiOk, "DIEDFL_FORCEFEEDBACK with ALL succeeds");
    EXPECT(seen.empty(), "DIEDFL_FORCEFEEDBACK reports no devices");
    EXPECT(enum_devices(m, factory, 0, 0, 0, 0) == kDiInvalidArg, "EnumDevices with a NULL callback is E_INVALIDARG");
    // A callback that returns DIENUM_STOP (0) ends the walk after the mouse.
    const uint32_t stop = make_enum_callback(m, seen, 0);
    EXPECT(enum_devices(m, factory, 0, stop, 0, 0) == kDiOk, "EnumDevices stopped by the callback succeeds");
    EXPECT(seen.size() == 1, "DIENUM_STOP skips the keyboard");
    if (seen.size() == 1) expect_instance(seen[0], false, false, 0);
    // A device `this` is not a factory, so the factory's EnumDevices refuses it without a callback.
    put_guid(m, m.at(dl::SYS_KBD), dinput8_iid::sys_keyboard);
    EXPECT(create_device(m, factory, m.at(dl::SYS_KBD)) == kDiOk, "keyboard created");
    const uint32_t dev = get32(m, m.at(dl::OUT2));
    seen.clear();
    EXPECT(m.cpu.call(stub(m, factory, 4), {dev, 0, callback, 0, 0}) == kDiInvalidArg, "EnumDevices on a device this is E_INVALIDARG");
    EXPECT(seen.empty(), "a refused EnumDevices calls no callback");
}

// The expected DIDEVICEINSTANCE for the system mouse or keyboard: every byte is zero except the fields EnumDevices sets.
static std::vector<uint8_t> reference_instance(bool wide, bool keyboard) {
    const size_t full_size = wide ? 1100 : 580, name_bytes = wide ? 520 : 260;
    std::vector<uint8_t> r(full_size, 0);
    auto put = [&r](size_t at, const void* src, size_t n) { std::memcpy(r.data() + at, src, n); };
    const DInput8Guid& guid = keyboard ? dinput8_iid::sys_keyboard : dinput8_iid::sys_mouse;
    const uint32_t size32 = uint32_t(full_size), dev_type = keyboard ? kDi8DevTypeKeyboard : kDi8DevTypeMouse;
    const uint16_t page = 1, usage = keyboard ? 6 : 2;
    const char* name = keyboard ? "Keyboard" : "Mouse";
    put(0, &size32, 4);
    put(4, &guid, 16);
    put(20, &guid, 16);
    put(36, &dev_type, 4);
    for (size_t at : {size_t(40), size_t(40) + name_bytes}) {
        for (size_t i = 0; name[i]; ++i) r[at + (wide ? 2 * i : i)] = uint8_t(name[i]);
    }
    put(full_size - 4, &page, 2);
    put(full_size - 2, &usage, 2);
    return r;
}

// A callback that overwrites the whole structure it was handed must not change the device that follows: EnumDevices
// rewrites the structure before every call.
static void test_enum_callback_mutation() {
    for (const bool wide : {false, true}) {
        Machine m;
        const uint32_t factory = wide ? make_wide_factory(m) : make_factory(m);
        std::vector<EnumSeen> seen;
        const uint32_t callback = m.thunks.add(Thunk{"test.dll", "EnumDevicesClobber", Conv::Stdcall, 2, [&m, &seen](Cpu& c) -> uint32_t {
            EnumSeen s;
            s.pv = c.arg(1);
            s.size = m.mem.r32(c.arg(0));
            s.bytes = m.mem.read_bytes(c.arg(0), s.size < 1100u ? s.size : 1100u);
            seen.push_back(s);
            // Overwrite dwSize, dwDevType, both GUIDs, the names and the HID fields, then continue.
            const std::vector<uint8_t> junk(s.bytes.size(), uint8_t(0xEE));
            m.mem.write_bytes(c.arg(0), junk.data(), uint32_t(junk.size()));
            return 1u;  // DIENUM_CONTINUE
        }});
        EXPECT(enum_devices(m, factory, 0, callback, 0x77u, 0) == kDiOk, "EnumDevices with a clobbering callback succeeds");
        EXPECT(seen.size() == 2, "a DIENUM_CONTINUE callback is called for the keyboard too");
        if (seen.size() != 2) continue;
        EXPECT(seen[0].bytes == reference_instance(wide, false), "the mouse structure is clean when the callback runs");
        EXPECT(seen[1].pv == 0x77u, "pvRef reaches the keyboard call unchanged");
        EXPECT(seen[1].bytes == reference_instance(wide, true), "the keyboard structure is rewritten clean after a clobbering callback");
    }
}

// A callback that throws must not leave ESP inside the EnumDevices frame. The stub's guard restores ESP to its entry
// value while the Fault unwinds: 24 bytes below the caller's ESP (five stdcall dwords plus the return address).
static void test_enum_callback_fault() {
    Machine m;
    const uint32_t factory = make_factory(m);
    const uint32_t callback = m.thunks.add(Thunk{"test.dll", "EnumDevicesFault", Conv::Stdcall, 2, [](Cpu& c) -> uint32_t {
        throw Fault(FaultKind::Unsupported, c.eip, 0, "test callback fault");
    }});
    const uint32_t esp = m.cpu.reg[ESP];
    bool faulted = false;
    try {
        enum_devices(m, factory, 0, callback, 0, 0);
    } catch (const Fault&) {
        faulted = true;
    }
    EXPECT(faulted, "a fault thrown by the callback reaches the caller");
    EXPECT(m.cpu.reg[ESP] == esp - 24, "ESP is restored to the EnumDevices entry value after a callback fault");
}

int main() {
    test_factory_paths();
    test_create_device();
    test_device_methods();
    test_properties_and_info();
    test_enum_devices();
    test_enum_device_filters();
    test_enum_flags_and_stop();
    test_enum_callback_mutation();
    test_enum_callback_fault();
    test_cross_family_this();
    test_device_cap();
    test_arity_and_balance();
    if (failures) {
        std::printf("X86-DINPUT8-COM FAIL: %d checks\n", failures);
        return 1;
    }
    std::puts("X86-DINPUT8-COM PASS: DirectInput8 factory, system keyboard and mouse proxies, guest pointer checks, 256-device cap, and stdcall balance for every slot");
    return 0;
}
