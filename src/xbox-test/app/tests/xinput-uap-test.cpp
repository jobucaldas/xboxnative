// SPDX-License-Identifier: GPL-3.0-or-later
// Off-device verification of the xinputuap.dll UAP XInput alias in xinput_core::resolve and modules
#include "../../uwph/xinput/modules.h"
#include <cstdio>
#include <cstring>

#define CHECK(expr)                                                               \
    do {                                                                          \
        if (!(expr)) {                                                            \
            std::printf("FAIL line %d: %s\n", __LINE__, #expr);                   \
            return 1;                                                             \
        }                                                                         \
    } while (0)

int main() {
    using namespace xinput_core;

    CHECK(handles("xinputuap.dll"));
    CHECK(handles("XINPUTUAP.DLL"));
    CHECK(handles("XInputUap.dll"));
    CHECK(!handles("xinput.dll"));
    CHECK(!handles(nullptr));

    // xinputuap.dll is named-export only (unlike xinput1_3 and xinput1_4 ordinals)
    CHECK(ordinal_name("xinputuap.dll", 2) == nullptr);
    CHECK(ordinal_name("XINPUTUAP.DLL", 3) == nullptr);
    CHECK(ordinal_name("xinput9_1_0.dll", 2) == nullptr);
    CHECK(ordinal_name("xinput1_4.dll", 2) != nullptr);

    const uintptr_t p_get = resolve("xinputuap.dll", "XInputGetState");
    const uintptr_t p_set = resolve("XINPUTUAP.DLL", "XInputSetState");
    const uintptr_t p_caps = resolve("xinputuap.dll", "XInputGetCapabilities");
    const uintptr_t p_en = resolve("xinputuap.dll", "XInputEnable");
    const uintptr_t p_bat = resolve("xinputuap.dll", "XInputGetBatteryInformation");
    CHECK(p_get && p_get == resolve("xinput1_4.dll", "XInputGetState"));
    CHECK(p_set && p_set == resolve("xinput1_4.dll", "XInputSetState"));
    CHECK(p_caps && p_caps == resolve("xinput1_4.dll", "XInputGetCapabilities"));
    CHECK(p_en && p_en == resolve("xinput1_4.dll", "XInputEnable"));
    CHECK(p_bat && p_bat == resolve("xinput1_4.dll", "XInputGetBatteryInformation"));

    CHECK(!resolve("xinputuap.dll", nullptr, 2));
    CHECK(!resolve("xinputuap.dll", "XInputGetKeystroke"));

    // Preserve xinput9_1_0 export gating while keeping XInputGetState active
    CHECK(resolve("xinput9_1_0.dll", "XInputGetState") == p_get);
    CHECK(!resolve("xinput9_1_0.dll", "XInputEnable"));
    CHECK(!resolve("xinput9_1_0.dll", "XInputGetBatteryInformation"));

    // Dynamic loader module registration (LoadLibrary/GetModuleHandle/GetProcAddress route)
    CHECK(!find_module("xinputuap.dll", false));
    HMODULE uap_handle = find_module("XInputUap", true);
    CHECK(uap_handle != nullptr);
    CHECK(find_module("xinputuap.dll", false) == uap_handle);
    CHECK(find_module("XINPUTUAP.DLL", false) == uap_handle);
    CHECK(find_module("xinputuap.dll", true) == uap_handle);
    CHECK(find_module("xinput1_4.dll", false) == nullptr);
    auto* mod = module(uap_handle);
    CHECK(mod && mod->references.load() == 2);
    CHECK(module_proc(mod, "XInputGetState") == reinterpret_cast<FARPROC>(p_get));
    CHECK(module_proc(mod, "XInputSetState") == reinterpret_cast<FARPROC>(p_set));
    CHECK(module_proc(mod, "XInputGetCapabilities") == reinterpret_cast<FARPROC>(p_caps));
    CHECK(module_proc(mod, "XInputEnable") == reinterpret_cast<FARPROC>(p_en));
    CHECK(module_proc(mod, "XInputGetBatteryInformation") == reinterpret_cast<FARPROC>(p_bat));
    SetLastError(0);
    CHECK(!module_proc(mod, "XInputGetKeystroke") && GetLastError() == ERROR_PROC_NOT_FOUND);
    SetLastError(0);
    CHECK(!module_proc(mod, MAKEINTRESOURCEA(2)) && GetLastError() == ERROR_PROC_NOT_FOUND);

    // Drive pad state and vibration through the resolved xinputuap.dll function pointers
    auto uap_get_state = reinterpret_cast<decltype(&get_state)>(p_get);
    auto uap_set_state = reinterpret_cast<decltype(&set_state)>(p_set);
    auto uap_get_caps = reinterpret_cast<decltype(&capabilities)>(p_caps);
    auto uap_enable = reinterpret_cast<decltype(&enable)>(p_en);
    auto uap_battery = reinterpret_cast<decltype(&battery)>(p_bat);

    publish(0, nullptr);
    XINPUT_STATE state{};
    CHECK(uap_get_state(0, &state) == ERROR_DEVICE_NOT_CONNECTED);
    CHECK(uap_get_state(4, &state) == ERROR_BAD_ARGUMENTS);
    CHECK(uap_get_state(0, nullptr) == ERROR_BAD_ARGUMENTS);

    XINPUT_GAMEPAD pad{};
    pad.wButtons = XINPUT_GAMEPAD_START | XINPUT_GAMEPAD_A;
    pad.bLeftTrigger = 180;
    pad.sThumbRX = 16384;
    WORD left = 0, right = 0;
    unsigned writes = 0;
    auto rumble = [&](WORD l, WORD r) -> DWORD {
        ++writes;
        left = l;
        right = r;
        return ERROR_SUCCESS;
    };
    publish(0, &pad, rumble);
    CHECK(uap_get_state(0, &state) == ERROR_SUCCESS && equal(state.Gamepad, pad));

    XINPUT_CAPABILITIES caps{};
    CHECK(uap_get_caps(0, 0, &caps) == ERROR_SUCCESS);
    CHECK((caps.Flags & XINPUT_CAPS_FFB_SUPPORTED) != 0);

    XINPUT_VIBRATION vib{4321, 54321};
    CHECK(uap_set_state(0, &vib) == ERROR_SUCCESS && writes == 1 && left == 4321 && right == 54321);

    uap_enable(FALSE);
    CHECK(writes == 2 && !left && !right);
    CHECK(uap_get_state(0, &state) == ERROR_SUCCESS && equal(state.Gamepad, XINPUT_GAMEPAD{}));
    uap_enable(TRUE);
    CHECK(writes == 3 && left == 4321 && right == 54321);
    CHECK(uap_get_state(0, &state) == ERROR_SUCCESS && equal(state.Gamepad, pad));

    CHECK(uap_battery(0, 0, nullptr) == ERROR_NOT_SUPPORTED);

    publish(0, nullptr);
    CHECK(uap_get_state(0, &state) == ERROR_DEVICE_NOT_CONNECTED);
    CHECK(uap_set_state(0, &vib) == ERROR_DEVICE_NOT_CONNECTED);

    CHECK(release_module(mod) && find_module("xinputuap.dll", false) == uap_handle);
    CHECK(release_module(mod) && !find_module("xinputuap.dll", false));
    SetLastError(0);
    CHECK(!module_proc(mod, "XInputGetState") && GetLastError() == ERROR_INVALID_HANDLE);
    SetLastError(0);
    CHECK(!release_module(mod) && GetLastError() == ERROR_INVALID_HANDLE);

    std::puts("PASS xinputuap.dll route: handle recognition, module table, named-only exports, xinput9_1_0 gating, state/vibration round-trip");
    return 0;
}
