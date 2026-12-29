// SPDX-License-Identifier: GPL-3.0-or-later
// PE32 DirectInput8 factory and the IDirectInput8 / IDirectInputDevice8 COM surface used by SDL and games. The factory
// reports no joysticks or gamepads. The system keyboard and mouse are exposed as IDirectInputDevice8 proxies that
// report a keyboard or mouse state. Portable C++17: the same code builds and runs on Linux and on Windows/UWP.
#pragma once
#include <cstdint>
#include <cstring>
#include <vector>
#include "x86com.h"
namespace x86 {
// A 16-byte GUID in guest layout, copied byte for byte from guest memory like the other structs in this layer.
struct DInput8Guid { uint32_t d1; uint16_t d2, d3; uint8_t d4[8]; };
static_assert(sizeof(DInput8Guid) == 16, "GUID is 16 bytes");
inline bool dinput8_guid_equal(const DInput8Guid& a, const DInput8Guid& b) {
    return std::memcmp(&a, &b, sizeof(DInput8Guid)) == 0;
}
namespace dinput8_iid {
inline constexpr DInput8Guid unknown{0x00000000u,0x0000,0x0000,{0xC0,0x00,0x00,0x00,0x00,0x00,0x00,0x46}};         // IID_IUnknown
inline constexpr DInput8Guid clsid{0x25E609E4,0xB259,0x11CF,{0xBF,0xC7,0x44,0x45,0x53,0x54,0x00,0x00}};            // CLSID_DirectInput8
inline constexpr DInput8Guid input8a{0xBF798030,0x483A,0x4DA2,{0xAA,0x99,0x5D,0x64,0xED,0x36,0x97,0x00}};          // IID_IDirectInput8A
inline constexpr DInput8Guid input8w{0xBF798031,0x483A,0x4DA2,{0xAA,0x99,0x5D,0x64,0xED,0x36,0x97,0x00}};          // IID_IDirectInput8W
inline constexpr DInput8Guid device8a{0x54D41080,0xDC15,0x4833,{0xA4,0x1B,0x74,0x8F,0x73,0xA3,0x81,0x79}};         // IID_IDirectInputDevice8A
inline constexpr DInput8Guid device8w{0x54D41081,0xDC15,0x4833,{0xA4,0x1B,0x74,0x8F,0x73,0xA3,0x81,0x79}};         // IID_IDirectInputDevice8W
inline constexpr DInput8Guid sys_mouse{0x6F1D2B60,0xD5A0,0x11CF,{0xBF,0xC7,0x44,0x45,0x53,0x54,0x00,0x00}};        // GUID_SysMouse
inline constexpr DInput8Guid sys_keyboard{0x6F1D2B61,0xD5A0,0x11CF,{0xBF,0xC7,0x44,0x45,0x53,0x54,0x00,0x00}};     // GUID_SysKeyboard
}
// HRESULT and DIERR values from Wine 10.0 winerror.h and dinput.h. The k prefix keeps them apart from the windows.h
// macros of the same names.
inline constexpr uint32_t kDiOk = 0u;                      // S_OK
inline constexpr uint32_t kDiFalse = 1u;                   // S_FALSE
inline constexpr uint32_t kDiNoEffect = kDiFalse;          // DI_NOEFFECT
inline constexpr uint32_t kDiNotImpl = 0x80004001u;        // E_NOTIMPL, DIERR_UNSUPPORTED
inline constexpr uint32_t kDiNoInterface = 0x80004002u;    // E_NOINTERFACE
inline constexpr uint32_t kDiPointer = 0x80004003u;        // E_POINTER
inline constexpr uint32_t kDiNoAggregation = 0x80040110u;  // CLASS_E_NOAGGREGATION
inline constexpr uint32_t kDiDeviceNotReg = 0x80040154u;   // DIERR_DEVICENOTREG
inline constexpr uint32_t kDiInvalidArg = 0x80070057u;     // E_INVALIDARG, DIERR_INVALIDPARAM
inline constexpr uint32_t kDiOutOfMemory = 0x8007000Eu;    // E_OUTOFMEMORY
inline constexpr uint32_t kDiNotAcquired = 0x8007000Cu;    // DIERR_NOTACQUIRED
// dwDevType is DI8DEVTYPE_x | subtype << 8. Keyboard uses DIDEVTYPEKEYBOARD_PCENH, mouse uses DIDEVTYPEMOUSE_TRADITIONAL.
inline constexpr uint32_t kDi8DevTypeKeyboard = 0x00000413u;
inline constexpr uint32_t kDi8DevTypeMouse = 0x00000212u;
inline constexpr uint32_t kDidcAttached = 0x00000001u;   // DIDC_ATTACHED
inline constexpr uint32_t kDiPropBufferSize = 1u;        // DIPROP_BUFFERSIZE, MAKEDIPROP(1): an ID, not a GUID pointer
inline constexpr uint32_t kDiPropAxisMode = 2u;          // DIPROP_AXISMODE, MAKEDIPROP(2)
inline constexpr uint32_t kDiPropAxisModeRel = 1u;       // DIPROPAXISMODE_REL
inline constexpr uint32_t kMaxDInput8Devices = 256u;     // live device objects across all spaces
// Stack-dword counts (this included) of IDirectInputDevice8A/W slots 0..31, from Wine 10.0 dinput.h.
inline constexpr unsigned kDInputDevice8Arities[32] = {3,1,1,2,4,3,3,1,1,3,5,2,2,3,4,2,3,4,5,4,3,2,2,4,2,1,5,5,5,4,4,2};

struct DInput8Object {};
inline DInput8Object& dinput8_object() {
    static DInput8Object object;
    return object;
}
// The keyboard or mouse behind IDirectInputDevice8 proxies. Each live proxy holds one reference; the last release frees it.
struct DInput8Device {
    DInput8Guid guid{};
    uint32_t dev_type = 0;
    uint32_t refs = 0;
    bool keyboard = false;
    bool acquired = false;
    bool format_set = false;
    uint32_t data_size = 0;
    uint32_t buffer_size = 0;
    uint32_t axis_mode = kDiPropAxisModeRel;
};
// Device objects alive in this process. Every space shares the cap.
struct DInput8Shared { uint32_t live_devices = 0; };
inline DInput8Shared& dinput8_shared() {
    static DInput8Shared shared;
    return shared;
}

// True when [addr, addr+size) is a non-null range that does not wrap past 4 GiB and every page allows `need`.
inline bool dinput8_guest(Cpu& c, uint32_t addr, uint32_t size, uint8_t need) {
    if (!addr || !size || uint64_t(addr) + size > 0x100000000ull) return false;
    return c.mem.range_accessible(addr, size, need);
}
inline bool dinput8_guest_rw(Cpu& c, uint32_t addr, uint32_t size) {
    return dinput8_guest(c, addr, size, PROT_R) && dinput8_guest(c, addr, size, PROT_W);
}
inline bool dinput8_guid(Cpu& c, uint32_t addr, DInput8Guid& value) {
    if (!dinput8_guest(c, addr, sizeof(value), PROT_R)) return false;
    auto bytes = c.mem.read_bytes(addr, sizeof(value));
    std::memcpy(&value, bytes.data(), sizeof(value));
    return true;
}
inline bool dinput8_store32(Cpu& c, uint32_t addr, uint32_t value) {
    if (!dinput8_guest(c, addr, 4, PROT_W)) return false;
    c.mem.w32(addr, value);
    return true;
}
// The guest proxy's interface name decides which family a method belongs to. A proxy of another family must not reach
// these methods, because its host object is a different C++ type.
inline bool dinput8_is_factory(const Proxy& p) {
    return std::strcmp(p.iface, "IDirectInput8A") == 0 || std::strcmp(p.iface, "IDirectInput8W") == 0;
}
inline bool dinput8_is_device(const Proxy& p) {
    return std::strcmp(p.iface, "IDirectInputDevice8A") == 0 || std::strcmp(p.iface, "IDirectInputDevice8W") == 0;
}
inline const char* dinput8_iface(const DInput8Guid& iid) {
    if (dinput8_guid_equal(iid, dinput8_iid::input8a)) return "IDirectInput8A";
    if (dinput8_guid_equal(iid, dinput8_iid::input8w)) return "IDirectInput8W";
    return nullptr;
}
inline const char* dinput8_device_iface(const DInput8Guid& iid) {
    if (dinput8_guid_equal(iid, dinput8_iid::device8a)) return "IDirectInputDevice8A";
    if (dinput8_guid_equal(iid, dinput8_iid::device8w)) return "IDirectInputDevice8W";
    return nullptr;
}
inline uint32_t dinput8_wrap(ComSpace& space, Cpu& cpu, const char* iface, void* object) {
    return space.create(cpu, iface, object, [] {}, [] {});
}
inline void dinput8_device_release(DInput8Device* device) {
    if (--device->refs != 0) return;
    --dinput8_shared().live_devices;
    delete device;
}
inline uint32_t dinput8_wrap_device(ComSpace& space, Cpu& cpu, const char* iface, DInput8Device* device) {
    return space.create(cpu, iface, device, [device] { ++device->refs; }, [device] { dinput8_device_release(device); });
}

inline uint32_t dinput8_query_interface(Proxy& proxy, Cpu& cpu) {
    if (!dinput8_is_factory(proxy)) return kDiInvalidArg;
    const uint32_t out = cpu.arg(2);
    if (!dinput8_store32(cpu, out, 0)) return kDiPointer;
    DInput8Guid iid{};
    if (!dinput8_guid(cpu, cpu.arg(1), iid)) return kDiPointer;
    const char* iface = dinput8_guid_equal(iid, dinput8_iid::unknown) ? proxy.iface : dinput8_iface(iid);
    if (!iface) return kDiNoInterface;
    cpu.mem.w32(out, dinput8_wrap(*proxy.space, cpu, iface, proxy.host));
    return kDiOk;
}
inline uint32_t dinput8_device_query_interface(Proxy& proxy, Cpu& cpu) {
    if (!dinput8_is_device(proxy)) return kDiInvalidArg;
    const uint32_t out = cpu.arg(2);
    if (!dinput8_store32(cpu, out, 0)) return kDiPointer;
    DInput8Guid iid{};
    if (!dinput8_guid(cpu, cpu.arg(1), iid)) return kDiPointer;
    const char* iface = dinput8_guid_equal(iid, dinput8_iid::unknown) ? proxy.iface : dinput8_device_iface(iid);
    if (!iface) return kDiNoInterface;
    // Each proxy holds one device reference. A repeat query for the same interface returns the existing proxy.
    cpu.mem.w32(out, dinput8_wrap_device(*proxy.space, cpu, iface, static_cast<DInput8Device*>(proxy.host)));
    return kDiOk;
}
// CreateDevice: only the system keyboard and mouse exist. Other GUIDs fall through to XInput in the caller.
inline uint32_t dinput8_create_device(Proxy& proxy, Cpu& cpu) {
    if (!dinput8_is_factory(proxy)) return kDiInvalidArg;
    const uint32_t out = cpu.arg(2);
    if (!dinput8_store32(cpu, out, 0)) return kDiPointer;
    DInput8Guid guid{};
    if (!dinput8_guid(cpu, cpu.arg(1), guid)) return kDiPointer;
    const bool keyboard = dinput8_guid_equal(guid, dinput8_iid::sys_keyboard);
    if (!keyboard && !dinput8_guid_equal(guid, dinput8_iid::sys_mouse)) return kDiDeviceNotReg;
    if (cpu.arg(3)) return kDiNoAggregation;
    DInput8Shared& shared = dinput8_shared();
    if (shared.live_devices >= kMaxDInput8Devices) return kDiOutOfMemory;
    auto* device = new DInput8Device();
    device->guid = guid;
    device->keyboard = keyboard;
    device->dev_type = keyboard ? kDi8DevTypeKeyboard : kDi8DevTypeMouse;
    ++shared.live_devices;
    const char* iface = std::strcmp(proxy.iface, "IDirectInput8A") == 0 ? "IDirectInputDevice8A" : "IDirectInputDevice8W";
    uint32_t guest = 0;
    try {
        guest = dinput8_wrap_device(*proxy.space, cpu, iface, device);
    } catch (...) {
        // A failed create never took the reference, so the fresh device has no owner left.
        if (device->refs == 0) {
            --shared.live_devices;
            delete device;
        }
        throw;
    }
    cpu.mem.w32(out, guest);
    return kDiOk;
}
inline uint32_t dinput8_device_caps(Proxy& p, Cpu& c) {
    if (!dinput8_is_device(p)) return kDiInvalidArg;
    const uint32_t caps = c.arg(1);
    if (!dinput8_guest_rw(c, caps, 4)) return kDiPointer;
    const uint32_t size = c.mem.r32(caps);
    if (size != 24 && size != 44) return kDiInvalidArg;
    if (!dinput8_guest(c, caps, size, PROT_W)) return kDiPointer;
    const auto& device = *static_cast<const DInput8Device*>(p.host);
    const bool keyboard = device.keyboard;
    uint32_t words[11] = {size, kDidcAttached, device.dev_type, keyboard ? 0u : 3u, keyboard ? 128u : 3u, 0u, 0u, 0u, 0u, 0u, 0u};
    c.mem.write_bytes(caps, words, size);
    return kDiOk;
}
// GetProperty and SetProperty share the DIPROPHEADER check. DIPROPDWORD adds the dwData dword after the 16-byte header.
inline uint32_t dinput8_device_property(Proxy& p, Cpu& c, bool set) {
    if (!dinput8_is_device(p)) return kDiInvalidArg;
    const uint32_t id = c.arg(1), header = c.arg(2);
    if (!dinput8_guest(c, header, 16, PROT_R)) return kDiPointer;
    const uint32_t size = c.mem.r32(header), header_size = c.mem.r32(header + 4);
    if (size < 16 || header_size != 16) return kDiInvalidArg;
    if (!dinput8_guest(c, header, size, PROT_R)) return kDiPointer;
    if (!set && !dinput8_guest(c, header, size, PROT_W)) return kDiPointer;
    if (id != kDiPropBufferSize && id != kDiPropAxisMode) return kDiNotImpl;
    if (size < 20) return kDiInvalidArg;
    auto& device = *static_cast<DInput8Device*>(p.host);
    uint32_t& value = id == kDiPropBufferSize ? device.buffer_size : device.axis_mode;
    if (set) value = c.mem.r32(header + 16);
    else c.mem.w32(header + 16, value);
    return kDiOk;
}
inline uint32_t dinput8_device_data(Proxy& p, Cpu& c) {
    if (!dinput8_is_device(p)) return kDiInvalidArg;
    if (c.arg(1) < 16) return kDiInvalidArg;  // DIDEVICEOBJECTDATA is 16 bytes
    const uint32_t count = c.arg(3);
    if (!dinput8_guest_rw(c, count, 4)) return kDiPointer;
    if (!static_cast<const DInput8Device*>(p.host)->acquired) return kDiNotAcquired;
    c.mem.w32(count, 0);
    return kDiOk;
}
inline uint32_t dinput8_set_data_format(Proxy& p, Cpu& c) {
    if (!dinput8_is_device(p)) return kDiInvalidArg;
    const uint32_t format = c.arg(1);
    if (!dinput8_guest(c, format, 24, PROT_R)) return kDiPointer;
    // DIDATAFORMAT: dwSize, dwObjSize, dwFlags, dwDataSize, dwNumObjs, rgodf.
    uint32_t words[6]{};
    auto bytes = c.mem.read_bytes(format, 24u);
    std::memcpy(words, bytes.data(), sizeof(words));
    if (words[0] != 24 || words[1] != 16 || words[3] == 0) return kDiInvalidArg;
    auto& device = *static_cast<DInput8Device*>(p.host);
    device.data_size = words[3];
    device.format_set = true;
    return kDiOk;
}
// Writes a DIDEVICEINSTANCE of `size` bytes at guest `addr`: dwSize, both GUIDs, dwDevType, the names and, for the DX8
// form, the HID generic desktop page and usage. The caller checks that the range is writable.
inline void dinput8_write_device_instance(Cpu& c, uint32_t addr, uint32_t size, bool wide, bool keyboard, const DInput8Guid& guid, uint32_t dev_type) {
    const uint32_t name_bytes = wide ? 520u : 260u;
    const uint32_t dx3_size = 40u + 2u * name_bytes, full_size = dx3_size + 20u;
    uint8_t out[1100]{};
    std::memcpy(out, &size, 4);
    std::memcpy(out + 4, &guid, 16);   // guidInstance
    std::memcpy(out + 20, &guid, 16);  // guidProduct
    std::memcpy(out + 36, &dev_type, 4);
    const char* name = keyboard ? "Keyboard" : "Mouse";
    const size_t len = std::strlen(name);
    for (size_t at : {size_t(40), size_t(40) + name_bytes}) {  // tszInstanceName, tszProductName
        for (size_t i = 0; i < len; ++i) out[at + (wide ? 2 * i : i)] = uint8_t(name[i]);
    }
    if (size == full_size) {
        const uint16_t page = 1, usage = keyboard ? 6 : 2;  // HID generic desktop: keyboard or mouse
        std::memcpy(out + dx3_size + 16, &page, 2);
        std::memcpy(out + dx3_size + 18, &usage, 2);
    }
    c.mem.write_bytes(addr, out, size);
}
inline uint32_t dinput8_device_info(Proxy& p, Cpu& c) {
    if (!dinput8_is_device(p)) return kDiInvalidArg;
    const uint32_t info = c.arg(1);
    if (!dinput8_guest_rw(c, info, 4)) return kDiPointer;
    const uint32_t size = c.mem.r32(info);
    const bool wide = std::strcmp(p.iface, "IDirectInputDevice8W") == 0;
    // DIDEVICEINSTANCE from DX3 ends after the product name. The DX8 layout adds the force-feedback GUID and HID usage.
    const uint32_t name_bytes = wide ? 520u : 260u;
    const uint32_t dx3_size = 40u + 2u * name_bytes, full_size = dx3_size + 20u;
    if (size != dx3_size && size != full_size) return kDiInvalidArg;
    if (!dinput8_guest(c, info, size, PROT_W)) return kDiPointer;
    const auto& device = *static_cast<const DInput8Device*>(p.host);
    dinput8_write_device_instance(c, info, size, wide, device.keyboard, device.guid, device.dev_type);
    return kDiOk;
}
// EnumDevices: the system mouse, then the system keyboard, each handed to the guest callback as a DIDEVICEINSTANCE.
// The structure sits in a stack frame that is rewritten before every call, so a callback cannot change the next device.
inline uint32_t dinput8_enum_devices(Proxy& p, Cpu& c) {
    if (!dinput8_is_factory(p)) return kDiInvalidArg;
    const uint32_t dev_type = c.arg(1), callback = c.arg(2), pv_ref = c.arg(3), flags = c.arg(4);
    if (!callback) return kDiInvalidArg;
    if (flags & 0x100u) return kDiOk;  // DIEDFL_FORCEFEEDBACK: neither system device has force feedback
    // DI8DEVCLASS_ALL, POINTER, MOUSE and KEYBOARD select devices. DEVICE, GAMECTRL and other classes select none.
    const bool want_mouse = dev_type == 0u || dev_type == 2u || dev_type == 0x12u;
    const bool want_keyboard = dev_type == 0u || dev_type == 3u || dev_type == 0x13u;
    if (!want_mouse && !want_keyboard) return kDiOk;
    const bool wide = std::strcmp(p.iface, "IDirectInput8W") == 0;
    const uint32_t full_size = wide ? 1100u : 580u, frame = (full_size + 15u) & ~15u;
    if (c.reg[ESP] <= frame + 64u) return kDiOutOfMemory;
    // Restores ESP on every exit, including a Fault thrown out of the callback.
    struct EspRestore {
        Cpu& cpu;
        uint32_t esp;
        ~EspRestore() { cpu.reg[ESP] = esp; }
    } restore{c, c.reg[ESP]};
    c.reg[ESP] -= frame;
    const uint32_t lpddi = c.reg[ESP];
    c.grow_stack(lpddi, frame);
    if (!dinput8_guest(c, lpddi, full_size, PROT_W)) return kDiPointer;
    for (const bool keyboard : {false, true}) {
        if (!(keyboard ? want_keyboard : want_mouse)) continue;
        dinput8_write_device_instance(c, lpddi, full_size, wide, keyboard,
            keyboard ? dinput8_iid::sys_keyboard : dinput8_iid::sys_mouse,
            keyboard ? kDi8DevTypeKeyboard : kDi8DevTypeMouse);
        if (c.call(callback, {lpddi, pv_ref}) == 0u || c.exited) break;
    }
    return kDiOk;
}
inline uint32_t dinput8_device_state(Proxy& p, Cpu& c) {
    if (!dinput8_is_device(p)) return kDiInvalidArg;
    if (!static_cast<const DInput8Device*>(p.host)->acquired) return kDiNotAcquired;
    // Wine 10.0 device.c: the size must equal the data format's dwDataSize, and a zero or oversized request is rejected.
    const uint32_t size = c.arg(1), data = c.arg(2);
    if (size == 0 || size > 65536u || size != static_cast<const DInput8Device*>(p.host)->data_size) return kDiInvalidArg;
    if (!dinput8_guest(c, data, size, PROT_W)) return kDiPointer;
    // Zero the guest buffer in fixed 256-byte chunks, so no allocation follows the guest-chosen size.
    const uint8_t zeros[256]{};
    for (uint32_t done = 0; done < size;) {
        const uint32_t chunk = size - done < 256u ? size - done : 256u;
        c.mem.write_bytes(data + done, zeros, chunk);
        done += chunk;
    }
    return kDiOk;
}
inline uint32_t dinput8_device_acquire(Proxy& p) {
    if (!dinput8_is_device(p)) return kDiInvalidArg;
    auto& device = *static_cast<DInput8Device*>(p.host);
    if (device.acquired) return kDiNoEffect;
    if (!device.format_set) return kDiInvalidArg;  // Wine: DIERR_INVALIDPARAM until SetDataFormat
    device.acquired = true;
    return kDiOk;
}
inline uint32_t dinput8_device_unacquire(Proxy& p) {
    if (!dinput8_is_device(p)) return kDiInvalidArg;
    auto& device = *static_cast<DInput8Device*>(p.host);
    if (!device.acquired) return kDiNoEffect;
    device.acquired = false;
    return kDiOk;
}
inline uint32_t dinput8_device_poll(Proxy& p) {
    if (!dinput8_is_device(p)) return kDiInvalidArg;
    return static_cast<const DInput8Device*>(p.host)->acquired ? kDiNoEffect : kDiNotAcquired;
}

inline void register_dinput8_com(ComSpace& space) {
    space.interface_("IDirectInput8A", 11);
    space.interface_("IDirectInput8W", 11);
    space.interface_("IDirectInputDevice8A", 32);
    space.interface_("IDirectInputDevice8W", 32);
    for (const char* iface : {"IDirectInput8A", "IDirectInput8W"}) {
        auto method = [&space, iface](unsigned slot, unsigned argc, Marshaller fn) { space.method(iface, slot, argc, std::move(fn)); };
        method(0, 3, [](Proxy& p, Cpu& c) -> uint32_t { return dinput8_query_interface(p, c); });
        // Slots 3-10 follow IDirectInput8A/W in dinput.h. The factory has no joystick or gamepad, so callers probe XInput.
        method(3, 4, [](Proxy& p, Cpu& c) -> uint32_t { return dinput8_create_device(p, c); });
        method(4, 5, [](Proxy& p, Cpu& c) -> uint32_t { return dinput8_enum_devices(p, c); });  // EnumDevices: system mouse and keyboard
        method(5, 2, [](Proxy& p, Cpu&) -> uint32_t { return dinput8_is_factory(p) ? kDiDeviceNotReg : kDiInvalidArg; });
        method(6, 3, [](Proxy& p, Cpu&) -> uint32_t { return dinput8_is_factory(p) ? kDiNotImpl : kDiInvalidArg; });
        method(7, 3, [](Proxy& p, Cpu&) -> uint32_t { return dinput8_is_factory(p) ? kDiOk : kDiInvalidArg; });
        method(8, 4, [](Proxy& p, Cpu& c) -> uint32_t {
            if (!dinput8_is_factory(p)) return kDiInvalidArg;
            // pguidInstance, when given, is zeroed in full even though no device matches.
            if (c.arg(3)) {
                if (!dinput8_guest(c, c.arg(3), 16, PROT_W)) return kDiPointer;
                const uint8_t zeros[16]{};
                c.mem.write_bytes(c.arg(3), zeros, 16);
            }
            return kDiDeviceNotReg;
        });
        method(9, 6, [](Proxy& p, Cpu&) -> uint32_t { return dinput8_is_factory(p) ? kDiNotImpl : kDiInvalidArg; });
        method(10, 5, [](Proxy& p, Cpu&) -> uint32_t { return dinput8_is_factory(p) ? kDiNotImpl : kDiInvalidArg; });
    }
    for (const char* iface : {"IDirectInputDevice8A", "IDirectInputDevice8W"}) {
        auto method = [&space, iface](unsigned slot, Marshaller fn) { space.method(iface, slot, kDInputDevice8Arities[slot], std::move(fn)); };
        method(0, [](Proxy& p, Cpu& c) -> uint32_t { return dinput8_device_query_interface(p, c); });
        method(3, [](Proxy& p, Cpu& c) -> uint32_t { return dinput8_device_caps(p, c); });
        method(4, [](Proxy& p, Cpu&) -> uint32_t { return dinput8_is_device(p) ? kDiOk : kDiInvalidArg; });  // EnumObjects: none
        method(5, [](Proxy& p, Cpu& c) -> uint32_t { return dinput8_device_property(p, c, false); });
        method(6, [](Proxy& p, Cpu& c) -> uint32_t { return dinput8_device_property(p, c, true); });
        method(7, [](Proxy& p, Cpu&) -> uint32_t { return dinput8_device_acquire(p); });
        method(8, [](Proxy& p, Cpu&) -> uint32_t { return dinput8_device_unacquire(p); });
        method(9, [](Proxy& p, Cpu& c) -> uint32_t { return dinput8_device_state(p, c); });
        method(10, [](Proxy& p, Cpu& c) -> uint32_t { return dinput8_device_data(p, c); });
        method(11, [](Proxy& p, Cpu& c) -> uint32_t { return dinput8_set_data_format(p, c); });
        method(12, [](Proxy& p, Cpu&) -> uint32_t { return dinput8_is_device(p) ? kDiOk : kDiInvalidArg; });  // SetEventNotification
        method(13, [](Proxy& p, Cpu&) -> uint32_t { return dinput8_is_device(p) ? kDiOk : kDiInvalidArg; });  // SetCooperativeLevel
        method(15, [](Proxy& p, Cpu& c) -> uint32_t { return dinput8_device_info(p, c); });
        method(25, [](Proxy& p, Cpu&) -> uint32_t { return dinput8_device_poll(p); });
        for (unsigned slot : {14u, 16u, 17u, 18u, 19u, 20u, 21u, 22u, 23u, 24u, 26u, 27u, 28u, 29u, 30u, 31u}) {
            method(slot, [](Proxy& p, Cpu&) -> uint32_t { return dinput8_is_device(p) ? kDiNotImpl : kDiInvalidArg; });
        }
    }
}
inline uint32_t dinput8_create(ComSpace& space, Cpu& cpu, uint32_t iid_address, uint32_t out_address, uint32_t outer) {
    if (!dinput8_store32(cpu, out_address, 0)) return kDiPointer;
    if (outer) return kDiNoAggregation;
    DInput8Guid iid{};
    if (!dinput8_guid(cpu, iid_address, iid)) return kDiPointer;
    const char* iface = dinput8_iface(iid);
    if (dinput8_guid_equal(iid, dinput8_iid::unknown)) iface = "IDirectInput8A";
    if (!iface) return kDiNoInterface;
    cpu.mem.w32(out_address, dinput8_wrap(space, cpu, iface, &dinput8_object()));
    return kDiOk;
}
// Other CLSIDs return DEVICENOTREG before the aggregation and IID checks, so the caller falls through to its next class.
inline uint32_t dinput8_cocreate(ComSpace& space, Cpu& cpu) {
    if (!dinput8_store32(cpu, cpu.arg(4), 0)) return kDiPointer;
    DInput8Guid clsid{};
    if (!dinput8_guid(cpu, cpu.arg(0), clsid)) return kDiPointer;
    if (!dinput8_guid_equal(clsid, dinput8_iid::clsid)) return kDiDeviceNotReg;
    if (cpu.arg(1)) return kDiNoAggregation;
    DInput8Guid iid{};
    if (!dinput8_guid(cpu, cpu.arg(3), iid)) return kDiPointer;
    const char* iface = dinput8_iface(iid);
    if (dinput8_guid_equal(iid, dinput8_iid::unknown)) iface = "IDirectInput8A";
    if (!iface) return kDiNoInterface;
    cpu.mem.w32(cpu.arg(4), dinput8_wrap(space, cpu, iface, &dinput8_object()));
    return kDiOk;
}
inline void register_dinput8(Registry& registry, Host& host) {
    register_dinput8_com(host.com);
    auto create = [&host](Cpu& c) -> uint32_t {
        return dinput8_create(host.com, c, c.arg(2), c.arg(3), c.arg(4));
    };
    registry.add("dinput8.dll", "DirectInput8Create", Conv::Stdcall, 5, create);
    registry.add_ordinal("dinput8.dll", 1, "DirectInput8Create");
}
}
