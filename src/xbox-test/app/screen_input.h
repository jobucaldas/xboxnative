// SPDX-License-Identifier: GPL-3.0-or-later
// Pure button-edge transitions for launcher screens, popups and lists
// No Win32, WinRT or Winsock headers: main.cpp applies every side effect
#pragma once

#include "action_state.h"
#include "detail_view.h"
#include "list_nav.h"

#include <cstddef>

namespace screen_input {

struct Edges {
    bool up = false;
    bool down = false;
    bool left = false;
    bool right = false;
    bool a = false;
    bool b = false;
    bool x = false;
    bool y = false;
    bool lb = false;
    bool rb = false;
    bool l3 = false;
    bool menu = false;
};

// ---- library popups ------------------------------------------------------------

enum class ListPopupAct { none, move_up, move_down, activate, close };

inline ListPopupAct step_list_popup(const Edges& e) {
    if (e.up) return ListPopupAct::move_up;
    if (e.down) return ListPopupAct::move_down;
    if (e.a) return ListPopupAct::activate;
    if (e.b) return ListPopupAct::close;
    return ListPopupAct::none;
}

enum class SearchAct {
    none,
    up,
    down,
    left,
    right,
    activate,
    backspace,
    caret_left,
    caret_right,
    apply,
    caps,
    close,
};

inline SearchAct step_search(const Edges& e) {
    if (e.up) return SearchAct::up;
    if (e.down) return SearchAct::down;
    if (e.left) return SearchAct::left;
    if (e.right) return SearchAct::right;
    if (e.a) return SearchAct::activate;
    if (e.x) return SearchAct::backspace;
    if (e.lb) return SearchAct::caret_left;
    if (e.rb) return SearchAct::caret_right;
    if (e.y) return SearchAct::apply;
    if (e.l3) return SearchAct::caps;
    if (e.b) return SearchAct::close;
    return SearchAct::none;
}

// ---- shared sidebar and library header -----------------------------------------

enum class SidebarAct { none, back, up, down, right, activate, clear_search };

inline SidebarAct step_sidebar(const Edges& e, bool allowBack, bool allowClearSearch) {
    if (allowBack && e.b) return SidebarAct::back;
    if (e.up) return SidebarAct::up;
    if (e.down) return SidebarAct::down;
    if (e.right) return SidebarAct::right;
    if (e.a) return SidebarAct::activate;
    if (allowClearSearch && e.x) return SidebarAct::clear_search;
    return SidebarAct::none;
}

enum class HeaderAct { none, move_right, move_left, to_sidebar, to_grid, open, back };

inline HeaderAct step_header(const Edges& e, int hdrFocus) {
    if (e.right) return HeaderAct::move_right;
    if (e.left) return hdrFocus == 0 ? HeaderAct::to_sidebar : HeaderAct::move_left;
    if (e.down) return HeaderAct::to_grid;
    if (e.a) return HeaderAct::open;
    if (e.b) return HeaderAct::back;
    return HeaderAct::none;
}

// ---- detail screen -------------------------------------------------------------

enum class StoreDetailAct { none, back, focus_right, focus_left, unsupported };

inline StoreDetailAct step_store_detail(const Edges& e, int& focus) {
    if (e.b) return StoreDetailAct::back;
    if (e.right) { focus = detail_view::focus_right(focus, detail_view::kStoreSlots); return StoreDetailAct::focus_right; }
    if (e.left) { focus = detail_view::focus_left(focus); return StoreDetailAct::focus_left; }
    if (e.a || e.menu) return StoreDetailAct::unsupported;
    return StoreDetailAct::none;
}

enum class PickerAct { none, up, down, confirm, close };

inline PickerAct step_picker(const Edges& e) {
    if (e.up) return PickerAct::up;
    if (e.down) return PickerAct::down;
    if (e.a) return PickerAct::confirm;
    if (e.b) return PickerAct::close;
    return PickerAct::none;
}

enum class CloudSheetAct { none, move, close, sync, use_cloud, keep_local, noop_activate };

inline CloudSheetAct step_cloud_sheet(const Edges& e, int& focus, bool conflict) {
    if (e.up) { focus = detail_view::cloud_focus_move(focus, false); return CloudSheetAct::move; }
    if (e.down) { focus = detail_view::cloud_focus_move(focus, true); return CloudSheetAct::move; }
    if (e.b) return CloudSheetAct::close;
    if (!e.a) return CloudSheetAct::none;
    switch (action_state::cloud_sheet_choice(focus, conflict)) {
    case action_state::CloudSheetChoice::sync: return CloudSheetAct::sync;
    case action_state::CloudSheetChoice::use_cloud: return CloudSheetAct::use_cloud;
    case action_state::CloudSheetChoice::keep_local: return CloudSheetAct::keep_local;
    default: return CloudSheetAct::noop_activate;
    }
}

struct DetailRingStep {
    int focus = 0;
    int scroll = 0;
    bool focusMoved = false;
    bool lbCloud = false;
    bool rbLocal = false;
    bool activate = false;
    bool back = false;
    bool openOptions = false;
};

inline DetailRingStep step_detail_ring(const Edges& e, int focus, int slots, int scroll, bool cloudConflict) {
    DetailRingStep s;
    s.focus = focus;
    s.scroll = scroll;
    if (e.right) { s.focus = detail_view::focus_right(s.focus, slots); s.focusMoved = true; }
    if (e.left) { s.focus = detail_view::focus_left(s.focus); s.focusMoved = true; }
    if (e.down) s.scroll = detail_view::scroll_down(s.scroll);
    if (e.up) s.scroll = detail_view::scroll_up(s.scroll);
    if (cloudConflict && e.lb) { s.lbCloud = true; return s; }
    if (cloudConflict && e.rb) { s.rbLocal = true; return s; }
    s.activate = e.a;
    s.back = e.b;
    s.openOptions = e.menu;
    return s;
}

// ---- queue screen --------------------------------------------------------------

enum class QueueAct {
    none,
    back,
    focus_sidebar,
    row_down,
    row_up,
    toggle_auto_update,
    cancel_active,
    cancel_queued,
};

struct QueueStep {
    QueueAct act = QueueAct::none;
    int sel = 0;
    int queuedIndex = -1;
};

inline QueueStep step_queue_rows(const Edges& e, int sel, int nrows, bool activeRow) {
    QueueStep s;
    s.sel = nrows <= 0 ? 0 : (sel < 0 ? 0 : (sel >= nrows ? nrows - 1 : sel));
    if (e.b) { s.act = QueueAct::back; return s; }
    if (e.left) { s.act = QueueAct::focus_sidebar; return s; }
    if (e.down) {
        if (nrows > 0) s.sel = (s.sel + 1) % nrows;
        s.act = QueueAct::row_down;
        return s;
    }
    if (e.up) {
        if (nrows > 0) s.sel = (s.sel + nrows - 1) % nrows;
        s.act = QueueAct::row_up;
        return s;
    }
    if (!e.a) return s;
    if (s.sel == 0) { s.act = QueueAct::toggle_auto_update; return s; }
    if (activeRow && s.sel == 1) { s.act = QueueAct::cancel_active; return s; }
    s.queuedIndex = s.sel - (activeRow ? 2 : 1);
    s.act = QueueAct::cancel_queued;
    return s;
}

// ---- storage screen ------------------------------------------------------------

enum class StorageGameAct { none, back, move, set_install_root, open_action };

struct StorageGameStep {
    StorageGameAct act = StorageGameAct::none;
    int sel = 0;
};

inline StorageGameStep step_storage_games(const Edges& e, int sel, size_t ngames) {
    StorageGameStep s;
    s.sel = list_nav::clamp_game_sel(sel, ngames);
    if (e.b) { s.act = StorageGameAct::back; s.sel = 0; return s; }
    if (e.down && ngames) { s.sel = list_nav::step_game_sel(s.sel, ngames, true); s.act = StorageGameAct::move; return s; }
    if (e.up && ngames) { s.sel = list_nav::step_game_sel(s.sel, ngames, false); s.act = StorageGameAct::move; return s; }
    if (e.a) s.act = s.sel == 0 ? StorageGameAct::set_install_root : StorageGameAct::open_action;
    return s;
}

enum class StorageDriveAct { none, back, to_sidebar, move_down, move_up, open_drive };

struct StorageDriveStep {
    StorageDriveAct act = StorageDriveAct::none;
    int sel = 0;
};

inline StorageDriveStep step_storage_drives(const Edges& e, int sel, int nroots) {
    StorageDriveStep s;
    s.sel = list_nav::clamp_drive_sel(sel, nroots);
    if (e.b) { s.act = StorageDriveAct::back; return s; }
    if (e.left) { s.act = StorageDriveAct::to_sidebar; return s; }
    if (e.down && nroots > 0) { s.sel = (s.sel + 1) % nroots; s.act = StorageDriveAct::move_down; return s; }
    if (e.up && nroots > 0) { s.sel = (s.sel + nroots - 1) % nroots; s.act = StorageDriveAct::move_up; return s; }
    if (e.a && nroots > 0) { s.act = StorageDriveAct::open_drive; return s; }
    return s;
}

inline bool storage_move_sheet_cancels(const Edges& e) {
    return e.a || e.b;
}

}  // namespace screen_input
