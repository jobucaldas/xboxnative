// SPDX-License-Identifier: GPL-3.0-or-later
// GameInput's Windows side: binds core.h to the launcher's real sources and
// gives the Play loader its module identities.
#pragma once
#include "core.h"
#include "../xinput/route.h"
#include <atomic>
#include <string>
#if __has_include(<GameInput.h>)
#include <GameInput.h>
#include <cstddef>
// The mirrored v0 structures must match the SDK's byte for byte.
static_assert(sizeof(gameinput_core::DeviceInfo) == sizeof(GameInputDeviceInfo), "GameInputDeviceInfo size");
static_assert(offsetof(gameinput_core::DeviceInfo, deviceId) == offsetof(GameInputDeviceInfo, deviceId), "deviceId");
static_assert(offsetof(gameinput_core::DeviceInfo, supportedInput) == offsetof(GameInputDeviceInfo, supportedInput), "supportedInput");
static_assert(offsetof(gameinput_core::DeviceInfo, keyboardInfo) == offsetof(GameInputDeviceInfo, keyboardInfo), "keyboardInfo");
static_assert(offsetof(gameinput_core::DeviceInfo, gamepadInfo) == offsetof(GameInputDeviceInfo, gamepadInfo), "gamepadInfo");
static_assert(offsetof(gameinput_core::DeviceInfo, supportedSystemButtons) == offsetof(GameInputDeviceInfo, supportedSystemButtons), "supportedSystemButtons");
static_assert(sizeof(gameinput_core::KeyState) == sizeof(GameInputKeyState), "GameInputKeyState");
static_assert(sizeof(gameinput_core::MouseState) == sizeof(GameInputMouseState), "GameInputMouseState");
static_assert(sizeof(gameinput_core::GamepadState) == sizeof(GameInputGamepadState), "GameInputGamepadState");
static_assert(sizeof(gameinput_core::BatteryState) == sizeof(GameInputBatteryState), "GameInputBatteryState");
static_assert(sizeof(gameinput_core::KeyboardInfo) == sizeof(GameInputKeyboardInfo), "GameInputKeyboardInfo");
static_assert(sizeof(gameinput_core::MouseInfo) == sizeof(GameInputMouseInfo), "GameInputMouseInfo");
static_assert(sizeof(gameinput_core::GamepadInfo) == sizeof(GameInputGamepadInfo), "GameInputGamepadInfo");
static_assert(sizeof(gameinput_core::RumbleParams) == sizeof(GameInputRumbleParams), "GameInputRumbleParams");
#endif
namespace gameinput_core {
// The XInput slot the launcher's WGI poller published, as the guest may see it
// (focus-gated, Guide masked). An empty slot is no pad.
inline bool pad_sample(unsigned slot, PadSample* out) {
    if (slot >= xinput_core::slots.size()) return false;
    std::lock_guard<std::mutex> lock(xinput_core::mutex);
    const auto& s = xinput_core::slots[slot];
    if (!s.connected) return false;
    const XINPUT_GAMEPAD& g = s.state.Gamepad;
    out->connected = true;
    out->rumble = !s.synthetic && bool(s.rumble);
    out->buttons = WORD(g.wButtons & ~WORD(0x0400));
    out->leftTrigger = g.bLeftTrigger; out->rightTrigger = g.bRightTrigger;
    out->thumbLX = g.sThumbLX; out->thumbLY = g.sThumbLY; out->thumbRX = g.sThumbRX; out->thumbRY = g.sThumbRY;
    return true;
}
// The uwph-u32c record's hardware keyboard/mouse totals (totals.h).
inline bool hardware_totals(uwph_input::Totals* out) {
    using Fn = BOOL(WINAPI*)(uwph_input::Totals*);
    static const Fn fn = [] {
        HMODULE records = LoadPackagedLibrary(L"uwph-u32c.dll", 0);
        return records ? reinterpret_cast<Fn>(GetProcAddress(records, "uwph_u32c_input_totals")) : nullptr;
    }();
    return fn && fn(out);
}
inline uint64_t now_us() {
    LARGE_INTEGER count{}, frequency{};
    QueryPerformanceCounter(&count); QueryPerformanceFrequency(&frequency);
    if (!frequency.QuadPart) return 0;
    return uint64_t(count.QuadPart / frequency.QuadPart) * 1000000u +
        uint64_t(count.QuadPart % frequency.QuadPart) * 1000000u / uint64_t(frequency.QuadPart);
}
// Called while Hub::mutex protects the identity check through XInput dispatch.
inline uint32_t pad_rumble(unsigned slot, uint32_t generation, uint16_t low, uint16_t high) {
    Hub& h = hub();
    if (slot >= pad_slots) return e_device_not_found;
    Device* current = h.current_devices[slot];
    if (!current || current->generation != generation || !current->connected || !current->rumble_available)
        return e_device_not_found;
    XINPUT_VIBRATION vibration{low, high};
    return xinput_core::set_state(slot, &vibration);
}
// Exports, with the launcher's sources bound before a guest can call them.
inline uintptr_t route(const char* dll, const char* name) {
    const uintptr_t address = resolve(dll, name);
    if (address) {
        static std::once_flag bound;
        std::call_once(bound, [] {
            Hub& h = hub();
            std::lock_guard<std::mutex> lock(h.mutex);
            h.source.pad = pad_sample; h.source.totals = hardware_totals;
            h.source.now_us = now_us; h.source.rumble = pad_rumble;
        });
    }
    return address;
}

// Loader-owned module identities, as xinput/modules.h: never passed to the OS
// loader. Even a GameInputRedist.dll shipped next to the game is answered here,
// because the real one needs the Windows GameInput service, which the console
// does not run.
struct Module { const char* name; std::atomic<unsigned> references{0}; };
inline Module modules[] = {{"gameinput.dll"}, {"gameinputredist.dll"}};
inline Module* module(HMODULE handle) {
    for (auto& value : modules) if (handle == reinterpret_cast<HMODULE>(&value)) return &value;
    return nullptr;
}
inline HMODULE find_module(const char* name, bool acquire) {
    if (!name) return nullptr;
    std::string key = name;
    if (key.find('.') == std::string::npos) key += ".dll";
    for (auto& value : modules) if (same_name(key.c_str(), value.name)) {
        if (acquire) ++value.references;
        if (value.references.load()) return reinterpret_cast<HMODULE>(&value);
    }
    return nullptr;
}
inline FARPROC module_proc(Module* value, LPCSTR name) {
    if (!value || !value->references.load()) { SetLastError(ERROR_INVALID_HANDLE); return nullptr; }
    uintptr_t address = IS_INTRESOURCE(name) ? 0 : route(value->name, name);
    if (!address) SetLastError(ERROR_PROC_NOT_FOUND);
    return reinterpret_cast<FARPROC>(address);
}
inline BOOL release_module(Module* value) {
    auto count = value->references.load();
    while (count) if (value->references.compare_exchange_weak(count, count - 1)) return TRUE;
    SetLastError(ERROR_INVALID_HANDLE); return FALSE;
}
} // namespace gameinput_core
