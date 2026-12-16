// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Portable gamepad button-edge, thumbstick-threshold, and directional repeat
// state machine for the launcher UI (zero WinRT dependencies)
#include <cstdint>

namespace ui_pad {

constexpr double kRepeatDelaySec = 0.4;
constexpr double kRepeatIntervalSec = 0.12;
constexpr double kStickThreshold = 0.6;

// Explicit uint32_t bit masks for directional navigation; defaults match
// Windows.Gaming.Input.GamepadButtons and main.cpp supplies them explicitly
struct NavMasks {
    uint32_t up = 0x040u;
    uint32_t down = 0x080u;
    uint32_t left = 0x100u;
    uint32_t right = 0x200u;

    constexpr uint32_t all() const { return up | down | left | right; }
};

inline constexpr bool has(uint32_t buttons, uint32_t mask) {
    return (buttons & mask) != 0;
}

// Converts left thumbstick deflection beyond +/- kStickThreshold into D-pad bits
inline constexpr uint32_t stick_directions(bool connected, double stickX, double stickY,
                                           const NavMasks& masks = {}) {
    if (!connected) return 0u;
    uint32_t dir = 0u;
    if (stickX > kStickThreshold) dir |= masks.right;
    if (stickX < -kStickThreshold) dir |= masks.left;
    if (stickY > kStickThreshold) dir |= masks.up;
    if (stickY < -kStickThreshold) dir |= masks.down;
    return dir;
}

// Tracks held buttons, stick threshold edges, and directional auto-repeat
struct Repeat {
    uint32_t prev = 0;
    double heldSince = 0.0;
    double lastRep = 0.0;
    uint32_t held = 0;
    uint32_t prevStick = 0;
    bool stickEdge[4] = {};   // rising stick-threshold edges: up, down, left, right

    // Advances edge and repeat state for one poll at time `t` (seconds) and returns the edge mask
    uint32_t step(double t, uint32_t buttons, double stickX, double stickY,
                  bool connected, const NavMasks& masks = {}) {
        const uint32_t dir = stick_directions(connected, stickX, stickY, masks);
        const uint32_t risingStick = dir & ~prevStick;
        stickEdge[0] = (risingStick & masks.up) != 0;
        stickEdge[1] = (risingStick & masks.down) != 0;
        stickEdge[2] = (risingStick & masks.left) != 0;
        stickEdge[3] = (risingStick & masks.right) != 0;
        prevStick = dir;

        const uint32_t b = (connected ? buttons : 0u) | dir;
        const uint32_t nav = b & masks.all();
        uint32_t edge = b & ~prev;
        if (nav != held) {
            held = nav;
            heldSince = t;
            lastRep = t;
        } else if (nav != 0 && (t - heldSince) > kRepeatDelaySec &&
                   (t - lastRep) > kRepeatIntervalSec) {
            edge |= nav;
            lastRep = t;
        }
        prev = b;
        return edge;
    }
};

}  // namespace ui_pad
