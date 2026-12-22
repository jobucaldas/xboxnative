// SPDX-License-Identifier: GPL-3.0-or-later
// Pure index and focus math for the library grid, the storage lists and the
// queue screen. No WinRT or Win32 types: main.cpp passes plain values, applies
// the returned selection and performs every side effect (focus changes, logs).
#pragma once

#include "app_models.h"
#include "storage_roots.h"

#include <algorithm>
#include <cstddef>
#include <string>
#include <utility>
#include <vector>

namespace list_nav {

// ---- library grid -----------------------------------------------------------

// The edge buttons of one input frame, in the order the grid applies them.
struct GridPress {
    bool up = false;
    bool down = false;
    bool left = false;
    bool right = false;
};

struct GridStep {
    int sel = 0;
    int top = 0;
    bool toSidebar = false;   // Left on column 0: the focus leaves for the sidebar
    bool toHeader = false;    // Up on the first row: the focus moves to the header controls
};

// Smooth row scroll easing toward target row (dt clamped to 0.1 s by caller)
inline double ease_scroll(double current, double target, double dt) {
    const double clampedDt = dt > 0.1 ? 0.1 : (dt < 0.0 ? 0.0 : dt);
    const double d = target - current;
    if (d < 0.004 && d > -0.004) return target;
    const double alpha = clampedDt * 14.0;
    return current + d * (alpha > 1.0 ? 1.0 : alpha);
}

// First visible row after the selection moved: the selected row stays in view,
// two rows are shown at a time.
inline int scroll_top(int sel, int top, int cols) {
    const int row = sel / cols;
    if (row < top) top = row;
    if (row > top + 1) top = row - 1;
    return top;
}

// One frame of grid movement over `count` tiles in `cols` columns. Right, Left,
// Down and Up apply in that order, so a combined edge behaves as before.
inline GridStep step_grid(int sel, int top, size_t count, int cols, const GridPress& p) {
    const int n = static_cast<int>(count);
    GridStep s;
    if (p.right && sel + 1 < n) sel++;
    if (p.left) {
        if (sel % cols == 0) s.toSidebar = true;
        else if (sel > 0) sel--;
    }
    if (p.down && (sel / cols + 1) * cols < n) sel = std::min(n - 1, sel + cols);
    if (p.up) {
        if (sel - cols >= 0) sel -= cols;
        else s.toHeader = true;
    }
    if (n == 0) sel = 0;
    sel = std::max(0, std::min(sel, n - 1));
    s.sel = sel;
    s.top = scroll_top(sel, top, cols);
    return s;
}

// The tiles whose covers stay loaded: one row above the visible rows and one
// below, [lo, hi). Every other cover is released.
struct CoverWindow {
    int lo = 0;
    int hi = 0;
};

inline CoverWindow cover_window(int top, int cols, size_t count) {
    CoverWindow w;
    w.lo = std::max(0, (top - 1) * cols);
    w.hi = static_cast<int>(std::min<size_t>(count, static_cast<size_t>(top + 3) * static_cast<size_t>(cols)));
    return w;
}

inline bool in_window(const CoverWindow& w, int index) { return index >= w.lo && index < w.hi; }

// Cover state: 0 not loaded, 1 ready, 2 failed, 3 loading. Only a settled cover
// (ready or failed) is released; a loading one is left to finish.
inline bool cover_evictable(int state) { return state == 1 || state == 2; }

// ---- storage lists and sheets -------------------------------------------------

// One wrapping step over `count` rows. The caller guarantees count > 0.
inline int wrap_step(int sel, int count, bool down) {
    return down ? (sel + 1) % count : (sel + count - 1) % count;
}

// The drive's games list has one extra row on top ("Use for new installs"), so
// the focus runs 0..ngames. A delete may have shrunk the list under the focus.
inline int clamp_game_sel(int sel, size_t ngames) {
    return static_cast<size_t>(sel) > ngames ? static_cast<int>(ngames) : sel;
}

inline int step_game_sel(int sel, size_t ngames, bool down) {
    return wrap_step(sel, static_cast<int>(ngames) + 1, down);
}

// The focused drive, kept inside the root list after a refresh.
inline int clamp_drive_sel(int sel, int nroots) {
    return sel >= nroots ? (nroots ? nroots - 1 : 0) : sel;
}

// What A does on a row of the storage action sheet. A row with a refusal
// reason is disabled; a Move row carries its target drive; the rest are the
// "Delete" and "Cancel" rows. The caller guarantees 0 <= sel < labels.size().
enum class SheetPick { refused, move, remove, cancel };

struct SheetChoice {
    SheetPick pick = SheetPick::cancel;
    int dst = -1;   // target drive index of a Move row
};

inline SheetChoice storage_sheet_choice(const std::vector<std::string>& labels,
                                        const std::vector<std::string>& reasons,
                                        const std::vector<int>& dstIndices, int sel) {
    SheetChoice c;
    if (sel < 0) return c;
    const size_t i = static_cast<size_t>(sel);
    if (i < reasons.size() && !reasons[i].empty()) {
        c.pick = SheetPick::refused;
    } else if (i < dstIndices.size() && dstIndices[i] >= 0) {
        c.pick = SheetPick::move;
        c.dst = dstIndices[i];
    } else if (i < labels.size() && labels[i] == "Delete") {
        c.pick = SheetPick::remove;
    }
    return c;
}

// One Move row per usable target drive. skipIndex >= 0 skips that drive;
// otherwise the drive named srcRoot is skipped. `dstExists(drive)` says whether
// the game's folder already sits on a drive, `refusal(drive, dstExists)` returns
// the move plan's refusal text (empty when the move may run). Both callbacks
// are the caller's, so the Win32 file probe and the plan stay in main.cpp.
template <class DstExists, class Refusal>
inline std::vector<app_models::MoveTarget> move_targets(const std::vector<storage_roots::Choice>& roots,
                                                        int skipIndex, const std::string& srcRoot,
                                                        const std::string& dirName,
                                                        DstExists&& dstExists, Refusal&& refusal) {
    std::vector<app_models::MoveTarget> moves;
    for (size_t i = 0; i < roots.size(); ++i) {
        if (skipIndex >= 0 && i == static_cast<size_t>(skipIndex)) continue;
        const storage_roots::Choice& dst = roots[i];
        if (skipIndex < 0 && dst.root == srcRoot) continue;
        app_models::MoveTarget mt;
        mt.dstIndex = static_cast<int>(i);
        mt.driveName = dst.name;
        mt.refusalReason = refusal(dst, !dirName.empty() && dstExists(dst));
        moves.push_back(std::move(mt));
    }
    return moves;
}

// Title of the opened drive's games list.
inline std::string drive_title(bool open, int sel, const std::vector<storage_roots::Choice>& roots) {
    return open && sel >= 0 && sel < static_cast<int>(roots.size()) ? roots[static_cast<size_t>(sel)].name : std::string("Drive");
}

}  // namespace list_nav
