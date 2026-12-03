// SPDX-License-Identifier: GPL-3.0-or-later
// Hardware keyboard/mouse totals for the GameInput bridge.
//
// GameInput reports devices and their state, not window messages. The
// launcher's CoreWindow keyboard and pointer events reach the guest through
// the uwph-u32c record feed (user32/input_feed.h), which turns each one into a
// raw key or raw mouse packet. The record notes those packets here while the
// launcher's feed is running, so GameInput sees exactly the hardware input the
// launcher delivered and nothing a guest synthesized with SendInput.
//
// A device is reported only after the feed delivered input from it: the
// console tells the launcher nothing about an idle keyboard or mouse, so
// before the first event there is no evidence one is attached.
//
// No Windows headers: the record DLL, the launcher and a native unit test all
// include this file.
#pragma once
#include <cstdint>

namespace uwph_input {

// RI_MOUSE_* button flags (winuser.h values).
enum : uint16_t {
    mouse_left_down = 0x0001, mouse_left_up = 0x0002,
    mouse_right_down = 0x0004, mouse_right_up = 0x0008,
    mouse_middle_down = 0x0010, mouse_middle_up = 0x0020,
    mouse_x1_down = 0x0040, mouse_x1_up = 0x0080,
    mouse_x2_down = 0x0100, mouse_x2_up = 0x0200,
    mouse_wheel = 0x0400, mouse_hwheel = 0x0800,
};

// GameInputMouseButtons bits, in RI_MOUSE pair order.
enum : uint32_t {
    button_left = 0x1, button_right = 0x2, button_middle = 0x4,
    button_4 = 0x8, button_5 = 0x10,
};

constexpr unsigned transition_capacity = 64;
enum : uint8_t { transition_key = 1, transition_mouse = 2 };
struct Transition {
    uint64_t sequence = 0;
    uint8_t kind = 0, virtualKey = 0, previousVirtualKey = 0;
    uint16_t scanCode = 0, buttonFlags = 0, buttonData = 0;
    bool pressed = false, extended = false;
    int32_t dx = 0, dy = 0;
};
struct Totals {
    uint32_t keyboard_events = 0;   // raw key packets from the hardware feed
    uint32_t mouse_events = 0;      // raw mouse packets from the hardware feed
    uint64_t input_sequence = 0;
    Transition transitions[transition_capacity]{};
    uint32_t buttons = 0;           // GameInputMouseButtons held
    int64_t x = 0, y = 0;           // accumulated relative motion
    int64_t wheel_x = 0, wheel_y = 0; // accumulated wheel deltas (WHEEL_DELTA units)
    // Held keys by scan code: index is the low scan byte, plus 0x100 for an
    // E0-extended key. The value is the side-specific virtual key, 0 when up.
    uint8_t keys[512] = {};
};

// Side-specific virtual key for a generic modifier, as GameInput reports it.
inline uint8_t side_key(unsigned vk, unsigned scan, bool extended) {
    if (vk == 0x10) return uint8_t((scan & 0xff) == 0x36 ? 0xA1 : 0xA0); // VK_SHIFT
    if (vk == 0x11) return uint8_t(extended ? 0xA3 : 0xA2);              // VK_CONTROL
    if (vk == 0x12) return uint8_t(extended ? 0xA5 : 0xA4);              // VK_MENU
    return uint8_t(vk);
}

inline void record(Totals& t, Transition event) {
    event.sequence = ++t.input_sequence;
    t.transitions[(event.sequence - 1) % transition_capacity] = event;
}

inline void note_key(Totals& t, unsigned vk, unsigned scan, bool extended, bool pressed) {
    ++t.keyboard_events;
    const unsigned index = (scan & 0xff) | (extended ? 0x100u : 0u);
    if (!(scan & 0xff) || vk == 0 || vk > 0xff) return; // no scan code: nothing to report
    const uint8_t previous = t.keys[index];
    const uint8_t key = pressed ? side_key(vk, scan, extended) : 0;
    t.keys[index] = key;
    Transition event{};
    event.kind = transition_key; event.virtualKey = key; event.previousVirtualKey = previous;
    event.scanCode = uint16_t(scan & 0xff); event.pressed = pressed; event.extended = extended;
    record(t, event);
}

inline void note_mouse(Totals& t, long dx, long dy, uint16_t flags, uint16_t data) {
    ++t.mouse_events;
    t.x += dx; t.y += dy;
    static const uint16_t downs[] = {mouse_left_down, mouse_right_down, mouse_middle_down, mouse_x1_down, mouse_x2_down};
    static const uint16_t ups[] = {mouse_left_up, mouse_right_up, mouse_middle_up, mouse_x1_up, mouse_x2_up};
    for (unsigned i = 0; i < 5; ++i) {
        if (flags & downs[i]) t.buttons |= 1u << i;
        if (flags & ups[i]) t.buttons &= ~(1u << i);
    }
    if (flags & mouse_wheel) t.wheel_y += int16_t(data);
    if (flags & mouse_hwheel) t.wheel_x += int16_t(data);
    Transition event{};
    event.kind = transition_mouse; event.buttonFlags = flags; event.buttonData = data;
    event.dx = int32_t(dx); event.dy = int32_t(dy);
    record(t, event);
}

} // namespace uwph_input
