// SPDX-License-Identifier: GPL-3.0-or-later
// Native unit tests for list_nav.h (grid, storage list and sheet navigation),
// detail_view.h (game page state and text) and queue_view::has_active_row.
#include "../detail_view.h"
#include "../list_nav.h"
#include "../queue_view.h"

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <string>
#include <vector>

namespace {

constexpr int kCols = 7;

list_nav::GridStep grid(int sel, int top, size_t n, bool up, bool down, bool left, bool right) {
    return list_nav::step_grid(sel, top, n, kCols, {up, down, left, right});
}

// ---- list_nav: grid ------------------------------------------------------------

void scroll_top() {
    assert(list_nav::scroll_top(0, 0, kCols) == 0);
    assert(list_nav::scroll_top(13, 0, kCols) == 0);    // row 1 fits in the two shown rows
    assert(list_nav::scroll_top(14, 0, kCols) == 1);    // row 2 scrolls one row
    assert(list_nav::scroll_top(70, 0, kCols) == 9);
    assert(list_nav::scroll_top(0, 5, kCols) == 0);     // selection above the window pulls it up
    assert(list_nav::scroll_top(21, 3, kCols) == 3);    // row 3 is already the first shown row
    assert(list_nav::scroll_top(35, 3, kCols) == 4);    // row 5 is one past the window
}

void grid_moves() {
    auto s = grid(0, 0, 20, false, false, false, true);
    assert(s.sel == 1 && !s.toSidebar && !s.toHeader);
    s = grid(19, 0, 20, false, false, false, true);          // right at the last tile stays
    assert(s.sel == 19);
    s = grid(10, 0, 20, false, false, true, false);
    assert(s.sel == 9 && !s.toSidebar);
    s = grid(7, 0, 20, false, false, true, false);           // column 0: the focus leaves, sel stays
    assert(s.sel == 7 && s.toSidebar);
    s = grid(0, 0, 20, false, false, true, false);
    assert(s.sel == 0 && s.toSidebar);

    s = grid(2, 0, 20, false, true, false, false);
    assert(s.sel == 9 && s.top == 0);
    s = grid(16, 1, 20, false, true, false, false);          // no full row below: stays
    assert(s.sel == 16);
    s = grid(8, 0, 12, false, true, false, false);           // already on the last row: stays
    assert(s.sel == 8);
    s = grid(3, 0, 12, false, true, false, false);           // a short last row keeps the column when it can
    assert(s.sel == 10);
    s = grid(5, 0, 12, false, true, false, false);           // ... and clamps to the final tile when it cannot
    assert(s.sel == 11);
    s = grid(9, 0, 20, false, false, false, false);
    assert(s.sel == 9 && s.top == 0 && !s.toSidebar && !s.toHeader);

    s = grid(9, 0, 20, true, false, false, false);
    assert(s.sel == 2 && !s.toHeader);
    s = grid(3, 0, 20, true, false, false, false);           // first row: up goes to the header
    assert(s.sel == 3 && s.toHeader);

    // combined edges apply right, left, down, up in that order
    s = grid(0, 0, 20, false, true, false, true);
    assert(s.sel == 8);
    s = grid(8, 0, 20, true, false, true, false);            // left to 7, then up to 0
    assert(s.sel == 0 && !s.toSidebar && !s.toHeader);
    s = grid(3, 0, 20, true, false, true, false);            // left to 2, then up leaves for the header
    assert(s.sel == 2 && !s.toSidebar && s.toHeader);
    s = grid(7, 0, 20, true, false, true, false);            // column 0: both focus exits fire, sel stays
    assert(s.sel == 0 && s.toSidebar && !s.toHeader);
    s = grid(14, 1, 30, false, true, false, false);
    assert(s.sel == 21 && s.top == 2);                       // scrolls with the selection
}

void grid_edge_cases() {
    auto s = grid(5, 3, 0, false, false, false, false);      // empty list
    assert(s.sel == 0 && s.top == 0);
    s = grid(5, 3, 0, true, true, true, true);               // column 5: left only steps, up leaves
    assert(s.sel == 0 && !s.toSidebar && s.toHeader);
    s = grid(0, 3, 0, true, true, true, true);               // column 0: both exits fire
    assert(s.sel == 0 && s.toSidebar && s.toHeader);
    s = grid(30, 0, 10, false, false, false, false);         // selection past a shrunk list
    assert(s.sel == 9 && s.top == 0);
    s = grid(-4, 0, 10, false, false, false, false);
    assert(s.sel == 0);
    s = grid(0, 0, 1, false, true, false, true);
    assert(s.sel == 0);
}

void cover_window() {
    auto w = list_nav::cover_window(0, kCols, 100);
    assert(w.lo == 0 && w.hi == 21);
    w = list_nav::cover_window(4, kCols, 100);
    assert(w.lo == 21 && w.hi == 49);
    w = list_nav::cover_window(4, kCols, 30);                // hi never passes the list
    assert(w.lo == 21 && w.hi == 30);
    w = list_nav::cover_window(2, kCols, 0);
    assert(w.lo == 7 && w.hi == 0);
    assert(!list_nav::in_window(w, 7));
    w = list_nav::cover_window(1, kCols, 100);
    assert(list_nav::in_window(w, 0) && list_nav::in_window(w, 27) && !list_nav::in_window(w, 28));
    assert(!list_nav::in_window(w, -1));

    assert(!list_nav::cover_evictable(0));
    assert(list_nav::cover_evictable(1));
    assert(list_nav::cover_evictable(2));
    assert(!list_nav::cover_evictable(3));                   // loading: left to finish
}

// ---- list_nav: storage ---------------------------------------------------------

void storage_lists() {
    assert(list_nav::wrap_step(0, 3, false) == 2);
    assert(list_nav::wrap_step(2, 3, true) == 0);
    assert(list_nav::wrap_step(1, 3, true) == 2);
    assert(list_nav::wrap_step(1, 3, false) == 0);
    assert(list_nav::wrap_step(0, 1, true) == 0 && list_nav::wrap_step(0, 1, false) == 0);

    assert(list_nav::clamp_game_sel(0, 0) == 0);
    assert(list_nav::clamp_game_sel(2, 2) == 2);             // the action row plus two games
    assert(list_nav::clamp_game_sel(3, 2) == 2);             // a delete shrank the list
    assert(list_nav::clamp_game_sel(1, 5) == 1);

    assert(list_nav::step_game_sel(0, 2, true) == 1);
    assert(list_nav::step_game_sel(2, 2, true) == 0);        // wraps back to the action row
    assert(list_nav::step_game_sel(0, 2, false) == 2);
    assert(list_nav::step_game_sel(1, 2, false) == 0);
    assert(list_nav::step_game_sel(0, 1, true) == 1);

    assert(list_nav::clamp_drive_sel(0, 0) == 0);
    assert(list_nav::clamp_drive_sel(3, 0) == 0);
    assert(list_nav::clamp_drive_sel(2, 3) == 2);
    assert(list_nav::clamp_drive_sel(3, 3) == 2);
    assert(list_nav::clamp_drive_sel(0, 1) == 0);

    std::vector<storage_roots::Choice> roots(2);
    roots[0].name = "Internal";
    roots[1].name = "USB E:";
    assert(list_nav::drive_title(true, 1, roots) == "USB E:");
    assert(list_nav::drive_title(true, 0, roots) == "Internal");
    assert(list_nav::drive_title(false, 0, roots) == "Drive");
    assert(list_nav::drive_title(true, 2, roots) == "Drive");
    assert(list_nav::drive_title(true, -1, roots) == "Drive");
    assert(list_nav::drive_title(true, 0, {}) == "Drive");
}

void sheet_choice() {
    const std::vector<std::string> labels{"Move to USB", "Move to SD", "Delete", "Cancel"};
    const std::vector<std::string> reasons{"", "Not enough space", "", ""};
    const std::vector<int> dst{1, 2, -1, -1};

    auto c = list_nav::storage_sheet_choice(labels, reasons, dst, 0);
    assert(c.pick == list_nav::SheetPick::move && c.dst == 1);
    c = list_nav::storage_sheet_choice(labels, reasons, dst, 1);    // disabled rows stay refused
    assert(c.pick == list_nav::SheetPick::refused && c.dst == -1);
    c = list_nav::storage_sheet_choice(labels, reasons, dst, 2);
    assert(c.pick == list_nav::SheetPick::remove);
    c = list_nav::storage_sheet_choice(labels, reasons, dst, 3);
    assert(c.pick == list_nav::SheetPick::cancel && c.dst == -1);

    // a dst list shorter than the labels never reads past its end
    c = list_nav::storage_sheet_choice(labels, reasons, {0}, 3);
    assert(c.pick == list_nav::SheetPick::cancel);
    c = list_nav::storage_sheet_choice(labels, reasons, {}, 0);
    assert(c.pick == list_nav::SheetPick::cancel);

    // a refusal on the Delete row wins over its label
    c = list_nav::storage_sheet_choice(labels, {"", "", "Game is busy", ""}, dst, 2);
    assert(c.pick == list_nav::SheetPick::refused);
}

void move_targets() {
    std::vector<storage_roots::Choice> roots(3);
    roots[0].root = "";
    roots[0].name = "Internal";
    roots[1].root = "E:\\Games";
    roots[1].name = "USB E:";
    roots[2].root = "F:\\Games";
    roots[2].name = "USB F:";

    int existsCalls = 0;
    auto exists = [&](const storage_roots::Choice& d) { ++existsCalls; return d.root == "F:\\Games"; };
    auto refusal = [](const storage_roots::Choice& d, bool dstExists) {
        return dstExists ? std::string("Already there") : (d.root == "E:\\Games" ? std::string() : std::string("No room"));
    };

    // from the storage screen: skip the focused drive by index
    auto moves = list_nav::move_targets(roots, 1, "E:\\Games", "game", exists, refusal);
    assert(moves.size() == 2);
    assert(moves[0].dstIndex == 0 && moves[0].driveName == "Internal" && moves[0].refusalReason == "No room");
    assert(moves[1].dstIndex == 2 && moves[1].driveName == "USB F:" && moves[1].refusalReason == "Already there");

    // from the options sheet: skip the drive the game's root names
    moves = list_nav::move_targets(roots, -1, "E:\\Games", "game", exists, refusal);
    assert(moves.size() == 2 && moves[0].dstIndex == 0 && moves[1].dstIndex == 2);
    moves = list_nav::move_targets(roots, -1, "", "game", exists, refusal);   // default root: Internal skipped
    assert(moves.size() == 2 && moves[0].dstIndex == 1 && moves[1].dstIndex == 2);

    // an unknown install folder is never probed and never "exists"
    existsCalls = 0;
    moves = list_nav::move_targets(roots, -1, "E:\\Games", "", exists, refusal);
    assert(existsCalls == 0 && moves.size() == 2 && moves[1].refusalReason == "No room");

    assert(list_nav::move_targets({}, -1, "", "game", exists, refusal).empty());
    assert(list_nav::move_targets(roots, 9, "", "game", exists, refusal).size() == 3);   // skip index past the list
}

// ---- detail_view ---------------------------------------------------------------

void page_title() {
    assert(detail_view::page_title(true, "Store Name", "Opened As") == "Store Name");
    assert(detail_view::page_title(true, "", "Opened As") == "Opened As");
    assert(detail_view::page_title(false, "Store Name", "Opened As") == "Opened As");
    assert(detail_view::page_title(false, "", "") == "");
}

void install_fraction() {
    assert(detail_view::install_fraction(false, 50, 100) == 0.0);
    assert(detail_view::install_fraction(true, 50, 0) == 0.0);
    assert(detail_view::install_fraction(true, 50, 100) == 0.5);
    assert(detail_view::install_fraction(true, 0, 100) == 0.0);
    assert(detail_view::install_fraction(true, 300, 100) == 1.0);   // clamped
    assert(detail_view::install_fraction(true, 100, 100) == 1.0);

    assert(detail_view::download_state(true, true) == detail_input::Download::running);
    assert(detail_view::download_state(true, false) == detail_input::Download::running);
    assert(detail_view::download_state(false, true) == detail_input::Download::queued);
    assert(detail_view::download_state(false, false) == detail_input::Download::none);
}

void jobs_here() {
    assert(!detail_view::launch_active(0));
    assert(detail_view::launch_active(1));
    assert(!detail_view::launch_active(2));
    assert(detail_view::launch_active(3));

    assert(detail_view::launching_here(1, 9, 9));
    assert(detail_view::launching_here(3, 9, 9));
    assert(!detail_view::launching_here(2, 9, 9));
    assert(!detail_view::launching_here(1, 9, 8));

    assert(detail_view::job_running_here(9, 1, 9));
    assert(!detail_view::job_running_here(9, 2, 9));
    assert(!detail_view::job_running_here(8, 1, 9));
    assert(detail_view::job_running_here(0, 1, 0));                 // appid 0 matches an idle job: the state decides

    assert(detail_view::delete_finished_here(9, 2, 9));
    assert(detail_view::delete_finished_here(9, 3, 9));
    assert(!detail_view::delete_finished_here(9, 1, 9));
    assert(!detail_view::delete_finished_here(9, 0, 9));
    assert(!detail_view::delete_finished_here(8, 2, 9));

    assert(detail_view::download_ended_here(true, 3, false));
    assert(detail_view::download_ended_here(true, 4, false));
    assert(!detail_view::download_ended_here(true, 2, false));
    assert(!detail_view::download_ended_here(true, 3, true));       // installed anyway: no message
    assert(!detail_view::download_ended_here(false, 3, false));

    assert(detail_view::cloud_conflict("Conflict. LB: use cloud, RB: keep Xbox"));
    assert(!detail_view::cloud_conflict("Synced 10 Nov"));
    assert(!detail_view::cloud_conflict(""));
}

void rows() {
    assert(detail_view::achievements_text("") == "Not tracked yet");
    assert(detail_view::achievements_text("12 of 40") == "12 of 40");

    int calls = 0;
    auto utc = [&](std::time_t t, std::tm& out) { ++calls; gmtime_r(&t, &out); };
    assert(detail_view::last_played_text(0, utc) == "Never" && calls == 0);   // never converts a zero stamp
    assert(detail_view::last_played_text(1700000000ull, utc) == "14 Nov 2023");
    assert(detail_view::last_played_text(86400ull, utc) == "02 Jan 1970");
    assert(calls == 2);
}

void focus_and_scroll() {
    assert(detail_view::focus_right(0, 4) == 1);
    assert(detail_view::focus_right(3, 4) == 3);                    // clamps at the last slot
    assert(detail_view::focus_right(2, 3) == 2);
    assert(detail_view::focus_right(0, detail_view::kStoreSlots) == 1);
    assert(detail_view::focus_right(2, detail_view::kStoreSlots) == 2);
    assert(detail_view::focus_left(2) == 1);
    assert(detail_view::focus_left(0) == 0);

    assert(detail_view::scroll_down(0) == 3);
    assert(detail_view::scroll_down(9) == 12);
    assert(detail_view::scroll_up(12) == 9);
    assert(detail_view::scroll_up(2) == 0);                         // never negative
    assert(detail_view::scroll_up(0) == 0);

    assert(detail_view::cloud_focus_move(0, false) == 0);
    assert(detail_view::cloud_focus_move(0, true) == 1);
    assert(detail_view::cloud_focus_move(1, true) == 2);
    assert(detail_view::cloud_focus_move(2, true) == 2);            // stops at the last row
    assert(detail_view::cloud_focus_move(2, false) == 1);
}

// ---- queue_view ------------------------------------------------------------------

void active_row() {
    assert(!queue_view::has_active_row(0, 0));
    assert(!queue_view::has_active_row(0, 9));
    assert(queue_view::has_active_row(1, 0));                        // running even without an app id
    assert(queue_view::has_active_row(1, 9));
    assert(queue_view::has_active_row(3, 9));                        // finished job with a known app
    assert(!queue_view::has_active_row(3, 0));                       // finished without an app is hidden
    assert(queue_view::has_active_row(2, 7) && !queue_view::has_active_row(4, 0));
}

}  // namespace

int main() {
    scroll_top();
    grid_moves();
    grid_edge_cases();
    cover_window();
    storage_lists();
    sheet_choice();
    move_targets();
    page_title();
    install_fraction();
    jobs_here();
    rows();
    focus_and_scroll();
    active_row();
    std::puts("view-state-test: ok");
    return 0;
}
