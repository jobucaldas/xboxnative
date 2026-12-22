// SPDX-License-Identifier: GPL-3.0-or-later
// Pure in-game guide menu state machine, XInput mask mapping and frame summary
// No Win32, WinRT or Winsock headers: main.cpp applies every side effect
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>

namespace overlay_menu {

constexpr int kForceQuitRow = 2;

enum class MenuAction {
    none,
    unavailable,
    toggle_open,
    toggle_close,
    resume,
    quit_game,
    force_quit,
    toggle_fps,
    toggle_graph,
};

struct MenuState {
    bool open = false;
    int tab = 0;
    int sel = 0;
    bool fpsOn = false;
    bool graphOn = false;
};

struct MenuDecision {
    MenuAction action = MenuAction::none;
    MenuState next{};
    const char* logName = "";
    bool openForSynthetic = false;
};

// Turning the FPS counter off hides Settings row 1 (frame-time graph)
inline int reclamp_settings_sel(bool fpsOn, int tab, int sel) {
    return (!fpsOn && tab == 2 && sel > 0) ? 0 : sel;
}

inline MenuDecision plan_menu_command(const std::string& c, const MenuState& st,
                                      bool drawable, bool dead, bool busy) {
    MenuDecision out;
    out.next = st;

    if (c == "toggle") {
        if (!st.open && !drawable && !dead) {
            out.action = MenuAction::unavailable;
            return out;
        }
        if (busy) return out;
        out.next.open = !st.open;
        out.next.tab = 0;
        out.next.sel = (out.next.open && dead) ? kForceQuitRow : 0;
        out.action = out.next.open ? MenuAction::toggle_open : MenuAction::toggle_close;
        return out;
    }

    if (busy) return out;

    if (c == "quit") {
        out.openForSynthetic = true;
        out.next.open = true;
        out.action = MenuAction::quit_game;
        return out;
    }
    if (c == "force") {
        out.openForSynthetic = true;
        out.next.open = true;
        out.action = MenuAction::force_quit;
        return out;
    }
    if (c == "fps") {
        out.next.fpsOn = !st.fpsOn;
        out.next.sel = reclamp_settings_sel(out.next.fpsOn, st.tab, st.sel);
        out.action = MenuAction::toggle_fps;
        return out;
    }

    if (c != "select") return out;

    if (st.tab == 0) {
        if (st.sel == 0) {
            out.next.open = false;
            out.logName = "Resume";
            out.action = MenuAction::resume;
            return out;
        }
        if (st.sel == 1) {
            out.logName = "Quit game";
            out.action = MenuAction::quit_game;
            return out;
        }
        out.action = MenuAction::force_quit;
        return out;
    }

    if (st.tab == 2) {
        if (st.sel == 0) {
            out.next.fpsOn = !st.fpsOn;
            out.next.sel = reclamp_settings_sel(out.next.fpsOn, st.tab, st.sel);
            out.logName = "FPS counter";
            out.action = MenuAction::toggle_fps;
            return out;
        }
        if (st.sel == 1 && st.fpsOn) {
            out.next.graphOn = !st.graphOn;
            out.logName = "Frame-time graph";
            out.action = MenuAction::toggle_graph;
            return out;
        }
    }
    return out;
}

struct PadMaskEntry {
    uint16_t xinput = 0;
    uint32_t target = 0;
};

inline uint32_t xinput_to_mask(uint16_t xinput, const PadMaskEntry* entries, size_t count) {
    uint32_t out = 0;
    for (size_t i = 0; i < count; ++i) {
        if ((xinput & entries[i].xinput) != 0) out |= entries[i].target;
    }
    return out;
}

struct FrameSummaryArgs {
    unsigned n = 0;
    double avg = 0.0;
    double p50 = 0.0;
    double p99 = 0.0;
    double max = 0.0;
    unsigned over25 = 0;
    unsigned over50 = 0;
    double presentAvg = 0.0;
    unsigned piN = 0;
    double piAvg = 0.0;
    double piP50 = 0.0;
    double piP99 = 0.0;
    unsigned piOver25 = 0;
    unsigned resizes = 0;
    unsigned resizeW = 0;
    unsigned resizeH = 0;
    unsigned resizeCount = 0;
    unsigned long resizeHr = 0;
};

// Keep dead-guest Home guide state on tab 0 and within [0, homeRows)
struct DeadGuidePrep {
    bool resetTab = false;
    int row = 0;
};

inline DeadGuidePrep prepare_dead_home_row(bool open, int tab, int row,
                                           int homeRows, int forceQuitRow) {
    DeadGuidePrep p;
    p.row = row;
    if (open && tab != 0) {
        p.resetTab = true;
        p.row = forceQuitRow;
    }
    if (p.row < 0 || p.row >= homeRows) p.row = 0;
    return p;
}

// Composite an ARGB card over dst using a caller-supplied pixel blender
template <class BlendFn>
inline void composite_argb_rect(uint32_t* dst, int dstW, int dstH,
                                const uint32_t* src, int srcW, int srcH,
                                int dstX, int dstY, BlendFn&& blend) {
    if (!dst || !src || dstW <= 0 || dstH <= 0 || srcW <= 0 || srcH <= 0) return;
    for (int y = 0; y < srcH; ++y) {
        const int gy = dstY + y;
        if (gy < 0 || gy >= dstH) continue;
        uint32_t* drow = dst + static_cast<size_t>(gy) * static_cast<size_t>(dstW) + dstX;
        const uint32_t* srow = src + static_cast<size_t>(y) * static_cast<size_t>(srcW);
        for (int x = 0; x < srcW; ++x) {
            const int gx = dstX + x;
            if (gx < 0 || gx >= dstW) continue;
            const unsigned a = (srow[x] >> 24) & 0xFFu;
            if (a == 0) continue;
            drow[x] = blend(drow[x], srow[x], a);
        }
    }
}

inline std::string format_frame_summary(const FrameSummaryArgs& a) {
    char buf[384]{};
    std::snprintf(
        buf, sizeof buf,
        "frames: n=%u avg=%.1fms p50=%.1f p99=%.1f max=%.1f >25ms=%u >50ms=%u "
        "present_avg=%.1fms present_int n=%u avg=%.1fms p50=%.1f p99=%.1f >25ms=%u "
        "resizes=%u (last %ux%u count=%u hr=0x%08lx)",
        a.n, a.avg, a.p50, a.p99, a.max, a.over25, a.over50, a.presentAvg,
        a.piN, a.piAvg, a.piP50, a.piP99, a.piOver25,
        a.resizes, a.resizeW, a.resizeH, a.resizeCount, a.resizeHr);
    return buf;
}

}  // namespace overlay_menu
