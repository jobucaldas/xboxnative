// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// RawInput (WM_INPUT, RegisterRawInputDevices, GetRawInputData, GetRawInputBuffer)
// state machine, packet ring and Win64 ABI layouts for u32c. Kept free of
// <windows.h> so host C++ tests exercise the exact same code without Wine.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <deque>
#include <vector>

namespace u32c_raw_input {

inline constexpr std::uint32_t wm_input = 0x00ff;
inline constexpr std::uint32_t wm_keydown = 0x0100;
inline constexpr std::uint32_t wm_keyup = 0x0101;
inline constexpr std::uint32_t wm_syskeydown = 0x0104;
inline constexpr std::uint32_t wm_syskeyup = 0x0105;

inline constexpr std::uintptr_t rim_input = 0;
inline constexpr std::uintptr_t rim_inputsink = 1;

inline constexpr std::uint32_t rim_type_mouse = 0;
inline constexpr std::uint32_t rim_type_keyboard = 1;
inline constexpr std::uint32_t rim_type_hid = 2;

inline constexpr std::uint32_t rid_input = 0x10000003u;
inline constexpr std::uint32_t rid_header = 0x10000005u;

inline constexpr std::uint32_t ridi_preparsed_data = 0x20000005u;
inline constexpr std::uint32_t ridi_device_name = 0x20000007u;
inline constexpr std::uint32_t ridi_device_info = 0x2000000bu;

inline constexpr std::uint32_t ridev_remove = 0x00000001u;
inline constexpr std::uint32_t ridev_exclude = 0x00000010u;
inline constexpr std::uint32_t ridev_pageonly = 0x00000020u;
inline constexpr std::uint32_t ridev_nolegacy = 0x00000030u;
inline constexpr std::uint32_t ridev_exmodemask = 0x000000f0u;
inline constexpr std::uint32_t ridev_inputsink = 0x00000100u;

inline constexpr std::uint16_t ri_key_make = 0;
inline constexpr std::uint16_t ri_key_break = 1;
inline constexpr std::uint16_t ri_key_e0 = 2;
inline constexpr std::uint16_t ri_key_e1 = 4;

inline constexpr std::uint16_t ri_mouse_left_down = 0x0001u;
inline constexpr std::uint16_t ri_mouse_left_up = 0x0002u;
inline constexpr std::uint16_t ri_mouse_right_down = 0x0004u;
inline constexpr std::uint16_t ri_mouse_right_up = 0x0008u;
inline constexpr std::uint16_t ri_mouse_middle_down = 0x0010u;
inline constexpr std::uint16_t ri_mouse_middle_up = 0x0020u;
inline constexpr std::uint16_t ri_mouse_button4_down = 0x0040u;
inline constexpr std::uint16_t ri_mouse_button4_up = 0x0080u;
inline constexpr std::uint16_t ri_mouse_button5_down = 0x0100u;
inline constexpr std::uint16_t ri_mouse_button5_up = 0x0200u;
inline constexpr std::uint16_t ri_mouse_wheel = 0x0400u;
inline constexpr std::uint16_t ri_mouse_hwheel = 0x0800u;

inline constexpr std::uint16_t mouse_move_relative = 0;

inline constexpr std::uint16_t usage_page_generic = 1;
inline constexpr std::uint16_t usage_mouse = 2;
inline constexpr std::uint16_t usage_keyboard = 6;

inline constexpr std::uint32_t err_invalid_handle = 6;
inline constexpr std::uint32_t err_invalid_parameter = 87;
inline constexpr std::uint32_t err_insufficient_buffer = 122;
inline constexpr std::uint32_t err_invalid_window_handle = 1400;

struct RawInputDevice {
    std::uint16_t usUsagePage;
    std::uint16_t usUsage;
    std::uint32_t dwFlags;
    std::uintptr_t hwndTarget;
};
static_assert(sizeof(RawInputDevice) == 16, "RAWINPUTDEVICE Win64 layout");

struct RawInputDeviceList {
    std::uintptr_t hDevice;
    std::uint32_t dwType;
};
static_assert(sizeof(RawInputDeviceList) == 16, "RAWINPUTDEVICELIST Win64 layout");

struct RawInputHeader {
    std::uint32_t dwType;
    std::uint32_t dwSize;
    std::uintptr_t hDevice;
    std::uintptr_t wParam;
};
static_assert(sizeof(RawInputHeader) == 24, "RAWINPUTHEADER Win64 layout");
static_assert(offsetof(RawInputHeader, dwType) == 0 && offsetof(RawInputHeader, dwSize) == 4 &&
    offsetof(RawInputHeader, hDevice) == 8 && offsetof(RawInputHeader, wParam) == 16,
    "RAWINPUTHEADER Win64 offsets");

struct RawMouse {
    std::uint16_t usFlags;
    std::uint16_t reserved;
    std::uint16_t usButtonFlags;
    std::uint16_t usButtonData;
    std::uint32_t ulRawButtons;
    std::int32_t lLastX;
    std::int32_t lLastY;
    std::uint32_t ulExtraInformation;
};
static_assert(sizeof(RawMouse) == 24, "RAWMOUSE Win64 layout");
static_assert(offsetof(RawMouse, usFlags) == 0 && offsetof(RawMouse, usButtonFlags) == 4 &&
    offsetof(RawMouse, usButtonData) == 6 && offsetof(RawMouse, ulRawButtons) == 8 &&
    offsetof(RawMouse, lLastX) == 12 && offsetof(RawMouse, lLastY) == 16 &&
    offsetof(RawMouse, ulExtraInformation) == 20, "RAWMOUSE Win64 offsets");

struct RawKeyboard {
    std::uint16_t MakeCode;
    std::uint16_t Flags;
    std::uint16_t Reserved;
    std::uint16_t VKey;
    std::uint32_t Message;
    std::uint32_t ExtraInformation;
};
static_assert(sizeof(RawKeyboard) == 16, "RAWKEYBOARD Win64 layout");
static_assert(offsetof(RawKeyboard, MakeCode) == 0 && offsetof(RawKeyboard, Flags) == 2 &&
    offsetof(RawKeyboard, Reserved) == 4 && offsetof(RawKeyboard, VKey) == 6 &&
    offsetof(RawKeyboard, Message) == 8 && offsetof(RawKeyboard, ExtraInformation) == 12,
    "RAWKEYBOARD Win64 offsets");

struct RawInput {
    RawInputHeader header;
    union {
        RawMouse mouse;
        RawKeyboard keyboard;
    } data;
};
static_assert(sizeof(RawInput) == 48, "RAWINPUT Win64 layout");
static_assert(offsetof(RawInput, header) == 0 && offsetof(RawInput, data) == 24, "RAWINPUT Win64 offsets");

inline constexpr std::uint32_t raw_mouse_packet_size = sizeof(RawInputHeader) + sizeof(RawMouse);
inline constexpr std::uint32_t raw_keyboard_packet_size = sizeof(RawInputHeader) + sizeof(RawKeyboard);
static_assert(raw_mouse_packet_size == 48 && raw_keyboard_packet_size == 40, "RAWINPUT packet sizes");

struct RidDeviceInfoMouse {
    std::uint32_t dwId;
    std::uint32_t dwNumberOfButtons;
    std::uint32_t dwSampleRate;
    std::uint32_t fHasHorizontalWheel;
};
static_assert(sizeof(RidDeviceInfoMouse) == 16, "RID_DEVICE_INFO_MOUSE Win64 layout");

struct RidDeviceInfoKeyboard {
    std::uint32_t dwType;
    std::uint32_t dwSubType;
    std::uint32_t dwKeyboardMode;
    std::uint32_t dwNumberOfFunctionKeys;
    std::uint32_t dwNumberOfIndicators;
    std::uint32_t dwNumberOfKeysTotal;
};
static_assert(sizeof(RidDeviceInfoKeyboard) == 24, "RID_DEVICE_INFO_KEYBOARD Win64 layout");

struct RidDeviceInfo {
    std::uint32_t cbSize;
    std::uint32_t dwType;
    union {
        RidDeviceInfoMouse mouse;
        RidDeviceInfoKeyboard keyboard;
    };
};
static_assert(sizeof(RidDeviceInfo) == 32, "RID_DEVICE_INFO Win64 layout");

inline constexpr char16_t keyboard_device_name[] =
    u"\\\\?\\HID#VID_045E&PID_0001&KBD#{884b96c3-56ef-11d1-bc8c-00a0c91405dd}";
inline constexpr char16_t mouse_device_name[] =
    u"\\\\?\\HID#VID_045E&PID_0002&MOU#{378de44c-56ef-11d1-bc8c-00a0c91405dd}";

struct TargetResolution {
    bool deliver = false;
    bool noLegacy = false;
    std::uintptr_t target = 0;
    std::uintptr_t rimCode = rim_input;
};

struct State {
    static constexpr std::size_t ring_capacity = 256;

    std::vector<RawInputDevice> devices;

    struct Packet {
        std::uintptr_t handle = 0;
        std::uintptr_t hwnd = 0;
        std::uint32_t thread = 0;
        bool inBuffer = false;
        RawInput data{};
    };
    std::deque<Packet> ring;
    std::uintptr_t nextHandle = 1;

    template <class IsWindowFn>
    bool register_devices(const RawInputDevice* devs, std::uint32_t count, std::uint32_t size,
                          IsWindowFn isWindow, std::uint32_t& outError) {
        if (!devs || size != sizeof(RawInputDevice)) {
            outError = err_invalid_parameter;
            return false;
        }
        for (std::uint32_t i = 0; i < count; ++i) {
            const auto& d = devs[i];
            if (d.dwFlags & ridev_remove) {
                if (d.hwndTarget != 0) {
                    outError = err_invalid_parameter;
                    return false;
                }
                continue;
            }
            if ((d.dwFlags & ridev_exmodemask) == ridev_pageonly && d.usUsage != 0) {
                outError = err_invalid_parameter;
                return false;
            }
            if ((d.dwFlags & ridev_nolegacy) == ridev_nolegacy &&
                (d.usUsagePage != usage_page_generic ||
                 (d.usUsage != usage_keyboard && d.usUsage != usage_mouse))) {
                outError = err_invalid_parameter;
                return false;
            }
            if ((d.dwFlags & ridev_inputsink) && d.hwndTarget == 0) {
                outError = err_invalid_parameter;
                return false;
            }
            if (d.hwndTarget != 0 && !isWindow(d.hwndTarget)) {
                outError = err_invalid_window_handle;
                return false;
            }
        }
        for (std::uint32_t i = 0; i < count; ++i) {
            const auto& d = devs[i];
            devices.erase(std::remove_if(devices.begin(), devices.end(),
                [&](const RawInputDevice& r) {
                    return r.usUsagePage == d.usUsagePage && r.usUsage == d.usUsage;
                }),
                devices.end());
            if (!(d.dwFlags & ridev_remove)) {
                devices.push_back(d);
            }
        }
        return true;
    }

    std::uint32_t get_registered_devices(RawInputDevice* outDevices, std::uint32_t* count,
                                         std::uint32_t size, std::uint32_t& outError) const {
        if (size != sizeof(RawInputDevice) || !count || (outDevices && !*count)) {
            outError = err_invalid_parameter;
            return ~0u;
        }
        const std::size_t capacity = std::size_t(*count) * size;
        *count = std::uint32_t(devices.size());
        const std::size_t needed = std::size_t(size) * devices.size();
        if (!outDevices) return 0;
        if (capacity < needed) {
            outError = err_insufficient_buffer;
            return ~0u;
        }
        if (needed) std::memcpy(outDevices, devices.data(), needed);
        return *count;
    }

    template <class IsWindowFn, class GetRootFn>
    TargetResolution resolve_target(std::uint16_t usage, std::uintptr_t fallback,
                                    std::uintptr_t focus, std::uintptr_t fg,
                                    IsWindowFn isWindow, GetRootFn getRoot) const {
        TargetResolution res;
        const RawInputDevice* matched = nullptr;
        for (const auto& d : devices) {
            if (d.usUsagePage == usage_page_generic && d.usUsage == usage) {
                matched = &d;
                break;
            }
        }
        if (matched) {
            if ((matched->dwFlags & ridev_exmodemask) == ridev_exclude) {
                return res;
            }
        } else {
            for (const auto& d : devices) {
                if (d.usUsagePage == usage_page_generic && d.usUsage == 0 &&
                    (d.dwFlags & ridev_exmodemask) == ridev_pageonly) {
                    matched = &d;
                    break;
                }
            }
            if (!matched) return res;
        }

        const bool wantNoLegacy = (matched->dwFlags & ridev_nolegacy) == ridev_nolegacy;
        const bool wantInputSink = (matched->dwFlags & ridev_inputsink) != 0;

        if (matched->hwndTarget != 0) {
            if (!isWindow(matched->hwndTarget)) return res;
            res.target = matched->hwndTarget;
            const bool isFg = (fg != 0 && (res.target == fg || getRoot(res.target) == fg)) ||
                              (fg == 0 && res.target == fallback);
            if (isFg) {
                res.rimCode = rim_input;
                res.deliver = true;
            } else if (wantInputSink) {
                res.rimCode = rim_inputsink;
                res.deliver = true;
            }
        } else {
            std::uintptr_t target = 0;
            if (focus && isWindow(focus)) target = focus;
            else if (fg && isWindow(fg)) target = fg;
            else if (fallback && isWindow(fallback)) target = fallback;
            if (target) {
                res.target = target;
                res.rimCode = rim_input;
                res.deliver = true;
            }
        }
        res.noLegacy = wantNoLegacy && (res.deliver || matched->hwndTarget == 0);
        return res;
    }

    std::uintptr_t push_packet(std::uint32_t thread, std::uintptr_t hwnd, const RawInput& pkt) {
        if (nextHandle == 0) nextHandle = 1;
        const std::uintptr_t h = nextHandle++;
        if (ring.size() >= ring_capacity) ring.pop_front();
        ring.push_back(Packet{h, hwnd, thread, true, pkt});
        return h;
    }

    void on_destroy_window(std::uintptr_t hwnd) {
        if (!hwnd) return;
        // Registrations stay listed (resolve_target skips dead windows), as on Windows.
        for (auto& p : ring) {
            if (p.hwnd == hwnd) p.inBuffer = false;
        }
    }

    // The WM_INPUT message left the queue (PeekMessage/GetMessage removal or
    // DefWindowProc): GetRawInputBuffer no longer returns it, while
    // GetRawInputData still reads it until the ring evicts it.
    void retire(std::uintptr_t handle) {
        for (auto& p : ring) {
            if (p.handle == handle) {
                p.inBuffer = false;
                return;
            }
        }
    }

    std::uint32_t get_data(std::uintptr_t handle, std::uint32_t command, void* data,
                           std::uint32_t* size, std::uint32_t headerSize, std::uint32_t& outError) {
        if (!size || headerSize != sizeof(RawInputHeader)) {
            outError = err_invalid_parameter;
            return ~0u;
        }
        if (command != rid_input && command != rid_header) {
            outError = err_invalid_parameter;
            return ~0u;
        }
        Packet* found = nullptr;
        for (auto& p : ring) {
            if (p.handle == handle) {
                found = &p;
                break;
            }
        }
        if (!found) {
            outError = err_invalid_handle;
            return ~0u;
        }
        const std::uint32_t needed =
            (command == rid_header) ? std::uint32_t(sizeof(RawInputHeader)) : found->data.header.dwSize;
        if (!data) {
            *size = needed;
            return 0;
        }
        if (*size < needed) {
            *size = needed;
            outError = err_insufficient_buffer;
            return ~0u;
        }
        std::memcpy(data, &found->data, needed);
        *size = needed;
        if (command == rid_input) found->inBuffer = false;
        return needed;
    }

    std::uint32_t get_buffer(std::uint32_t thread, void* data, std::uint32_t* size,
                             std::uint32_t headerSize, std::uint32_t& outError,
                             std::vector<std::uintptr_t>& consumed) {
        if (!size || headerSize != sizeof(RawInputHeader)) {
            outError = err_invalid_parameter;
            return ~0u;
        }
        const Packet* first = nullptr;
        for (const auto& p : ring) {
            if (p.inBuffer && p.thread == thread) {
                first = &p;
                break;
            }
        }
        if (!data) {
            *size = first ? first->data.header.dwSize : std::uint32_t(sizeof(RawInput));
            return 0;
        }
        if (!first) return 0;
        const std::uint32_t capacity = *size;
        if (capacity < first->data.header.dwSize) {
            *size = first->data.header.dwSize;
            outError = err_insufficient_buffer;
            return ~0u;
        }
        std::uint32_t offset = 0;
        std::uint32_t count = 0;
        auto* outBytes = static_cast<std::uint8_t*>(data);
        for (auto& p : ring) {
            if (!p.inBuffer || p.thread != thread) continue;
            const std::uint32_t pktSize = p.data.header.dwSize;
            const std::uint32_t aligned = (pktSize + 7u) & ~7u;
            if (offset + pktSize > capacity) break;
            std::memcpy(outBytes + offset, &p.data, pktSize);
            if (offset + aligned <= capacity) {
                for (std::uint32_t z = pktSize; z < aligned; ++z) outBytes[offset + z] = 0;
            }
            p.inBuffer = false;
            consumed.push_back(p.handle);
            offset += aligned;
            ++count;
        }
        return count;
    }

    static std::uint32_t device_info(bool isKeyboard, std::uint32_t command, void* data,
                                     std::uint32_t* size, std::uint32_t& outError) {
        if (!size) {
            outError = err_invalid_parameter;
            return ~0u;
        }
        if (command == ridi_device_info) {
            const std::uint32_t needed = sizeof(RidDeviceInfo);
            if (!data) {
                *size = needed;
                return 0;
            }
            if (*size < needed) {
                *size = needed;
                outError = err_insufficient_buffer;
                return ~0u;
            }
            RidDeviceInfo info{};
            info.cbSize = sizeof(RidDeviceInfo);
            if (isKeyboard) {
                info.dwType = rim_type_keyboard;
                info.keyboard.dwType = 4;
                info.keyboard.dwSubType = 0;
                info.keyboard.dwKeyboardMode = 1;
                info.keyboard.dwNumberOfFunctionKeys = 12;
                info.keyboard.dwNumberOfIndicators = 3;
                info.keyboard.dwNumberOfKeysTotal = 101;
            } else {
                info.dwType = rim_type_mouse;
                info.mouse.dwId = 256;
                info.mouse.dwNumberOfButtons = 5;
                info.mouse.dwSampleRate = 100;
                info.mouse.fHasHorizontalWheel = 1;
            }
            std::memcpy(data, &info, needed);
            *size = needed;
            return needed;
        }
        if (command == ridi_device_name) {
            const char16_t* name = isKeyboard ? keyboard_device_name : mouse_device_name;
            const std::uint32_t chars = isKeyboard
                ? std::uint32_t(sizeof(keyboard_device_name) / sizeof(char16_t))
                : std::uint32_t(sizeof(mouse_device_name) / sizeof(char16_t));
            const std::uint32_t needed = chars * std::uint32_t(sizeof(char16_t));
            if (!data) {
                *size = needed;
                return 0;
            }
            if (*size < needed) {
                *size = needed;
                outError = err_insufficient_buffer;
                return ~0u;
            }
            std::memcpy(data, name, needed);
            *size = needed;
            return needed;
        }
        if (command == ridi_preparsed_data) {
            *size = 0;
            return 0;
        }
        outError = err_invalid_parameter;
        return ~0u;
    }
};

} // namespace u32c_raw_input
