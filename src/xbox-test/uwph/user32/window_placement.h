#pragma once
// SPDX-License-Identifier: GPL-3.0-or-later
// Win64 ABI mirrors and pure state transitions for WindowPlacement, WindowInfo, and MsgBoxParamsA
#include <algorithm>
#include <cstdint>

namespace u32c_placement {

struct Point {
    std::int32_t x;
    std::int32_t y;
};

struct Rect {
    std::int32_t left;
    std::int32_t top;
    std::int32_t right;
    std::int32_t bottom;
};

struct WindowPlacement {
    std::uint32_t length;
    std::uint32_t flags;
    std::uint32_t showCmd;
    Point ptMinPosition;
    Point ptMaxPosition;
    Rect rcNormalPosition;
};

struct WindowInfo {
    std::uint32_t cbSize;
    Rect rcWindow;
    Rect rcClient;
    std::uint32_t dwStyle;
    std::uint32_t dwExStyle;
    std::uint32_t dwWindowStatus;
    std::uint32_t cxWindowBorders;
    std::uint32_t cyWindowBorders;
    std::uint16_t atomWindowType;
    std::uint16_t wCreatorVersion;
};

struct MsgBoxParamsA {
    std::uint32_t cbSize;
    std::uintptr_t hwndOwner;
    std::uintptr_t hInstance;
    std::uintptr_t lpszText;
    std::uintptr_t lpszCaption;
    std::uint32_t dwStyle;
    std::uintptr_t lpszIcon;
    std::uintptr_t dwContextHelpId;
    std::uintptr_t lpfnMsgBoxCallback;
    std::uint32_t dwLanguageId;
};

static_assert(sizeof(Point) == 8, "Win64 POINT layout");
static_assert(sizeof(Rect) == 16, "Win64 RECT layout");
static_assert(sizeof(WindowPlacement) == 44, "Win64 WINDOWPLACEMENT layout");
static_assert(sizeof(WindowInfo) == 60, "Win64 WINDOWINFO layout");
static_assert(sizeof(MsgBoxParamsA) == 80, "Win64 MSGBOXPARAMSA layout");

constexpr std::uint32_t sw_hide = 0u;
constexpr std::uint32_t sw_shownormal = 1u;
constexpr std::uint32_t sw_showminimized = 2u;
constexpr std::uint32_t sw_showmaximized = 3u;
constexpr std::uint32_t sw_shownoactivate = 4u;
constexpr std::uint32_t sw_show = 5u;
constexpr std::uint32_t sw_minimize = 6u;
constexpr std::uint32_t sw_showminnoactive = 7u;
constexpr std::uint32_t sw_showna = 8u;
constexpr std::uint32_t sw_restore = 9u;
constexpr std::uint32_t sw_showdefault = 10u;
constexpr std::uint32_t sw_forceminimize = 11u;

constexpr std::uint32_t ws_visible = 0x10000000u;
constexpr std::uint32_t ws_minimize = 0x20000000u;
constexpr std::uint32_t ws_maximize = 0x01000000u;
constexpr std::uint32_t wpf_setminposition = 0x0001u;
constexpr std::uint32_t wpf_restoretomaximized = 0x0002u;

inline bool is_rect_empty(const Rect& r) {
    return r.left >= r.right || r.top >= r.bottom;
}

inline bool intersect_rect(Rect& dst, const Rect& a, const Rect& b) {
    if (is_rect_empty(a) || is_rect_empty(b) ||
        a.left >= b.right || b.left >= a.right ||
        a.top >= b.bottom || b.top >= a.bottom) {
        dst = {};
        return false;
    }
    dst = {(std::max)(a.left, b.left), (std::max)(a.top, b.top),
           (std::min)(a.right, b.right), (std::min)(a.bottom, b.bottom)};
    return true;
}

inline std::int32_t clamp_i32(std::int64_t v) {
    constexpr std::int64_t lo = -2147483647LL - 1LL;
    constexpr std::int64_t hi = 2147483647LL;
    if (v < lo) return static_cast<std::int32_t>(lo);
    if (v > hi) return static_cast<std::int32_t>(hi);
    return static_cast<std::int32_t>(v);
}

inline std::int32_t extent_to_right(std::int32_t origin, std::int32_t extent) {
    return clamp_i32(static_cast<std::int64_t>(origin) + static_cast<std::int64_t>(extent));
}

inline std::int32_t rect_extent(std::int32_t lo, std::int32_t hi) {
    const std::int64_t diff = static_cast<std::int64_t>(hi) - static_cast<std::int64_t>(lo);
    if (diff <= 0) return 0;
    return clamp_i32(diff);
}

struct PlacementState {
    Rect normalRect{0, 0, 0, 0};
    Point minPos{0, 0};
    Point maxPos{-1, -1};
    std::uint32_t flags = 0;

    void init(std::int32_t x, std::int32_t y, std::int32_t cx, std::int32_t cy) {
        normalRect = {x, y, extent_to_right(x, cx), extent_to_right(y, cy)};
    }

    void note_rect(std::int32_t x, std::int32_t y, std::int32_t cx, std::int32_t cy, std::uint32_t style) {
        if (!(style & (ws_minimize | ws_maximize))) {
            normalRect = {x, y, extent_to_right(x, cx), extent_to_right(y, cy)};
        }
    }

    std::uint32_t show_cmd(std::uint32_t style) const {
        if (style & ws_minimize) return sw_showminimized;
        if (style & ws_maximize) return sw_showmaximized;
        return (style & ws_visible) ? sw_shownormal : sw_hide;
    }

    void fill(WindowPlacement& out, std::uint32_t style) const {
        out.flags = flags;
        out.showCmd = show_cmd(style);
        out.ptMinPosition = minPos;
        out.ptMaxPosition = maxPos;
        out.rcNormalPosition = normalRect;
    }

    void apply(const WindowPlacement& wp, std::int32_t desktopW, std::int32_t desktopH,
               std::int32_t& x, std::int32_t& y, std::int32_t& cx, std::int32_t& cy,
               std::uint32_t& style) {
        normalRect = wp.rcNormalPosition;
        flags = wp.flags & wpf_restoretomaximized;
        if (wp.flags & wpf_setminposition) minPos = wp.ptMinPosition;
        maxPos = wp.ptMaxPosition;

        const std::uint32_t cmd = wp.showCmd;
        const std::int32_t normW = rect_extent(normalRect.left, normalRect.right);
        const std::int32_t normH = rect_extent(normalRect.top, normalRect.bottom);
        if (cmd == sw_showminimized || cmd == sw_minimize || cmd == sw_showminnoactive || cmd == sw_forceminimize) {
            style = (style & ~ws_maximize) | ws_minimize | ws_visible;
            return;
        }
        if (cmd == sw_showmaximized) {
            style = (style & ~ws_minimize) | ws_maximize | ws_visible;
            x = 0;
            y = 0;
            cx = desktopW;
            cy = desktopH;
            return;
        }
        style &= ~(ws_minimize | ws_maximize);
        if (cmd == sw_hide) style &= ~ws_visible;
        else style |= ws_visible;
        x = normalRect.left;
        y = normalRect.top;
        cx = normW;
        cy = normH;
    }
};

} // namespace u32c_placement
