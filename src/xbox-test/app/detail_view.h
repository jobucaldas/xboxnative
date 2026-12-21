// SPDX-License-Identifier: GPL-3.0-or-later
// Pure state rules and text for the game detail page: which job belongs to the
// page, the title and progress it shows, the last-played line, the focus and
// scroll steps. No WinRT or Win32 types: main.cpp feeds plain values (and the
// local-time conversion) and copies the result into the ui_launcher view model.
#pragma once

#include "detail_input.h"

#include <algorithm>
#include <cstdint>
#include <ctime>
#include <string>

namespace detail_view {

// The page's name: the store's own title once its info is published, else the
// name the page was opened with.
inline std::string page_title(bool storeInfoReady, const std::string& storeName, const std::string& openedAs) {
    return (storeInfoReady && !storeName.empty()) ? storeName : openedAs;
}

// Share of the running download that is done, clamped to 1; 0 when this page's
// game is not the one downloading or the total is still unknown.
inline double install_fraction(bool downloading, uint64_t done, uint64_t total) {
    return downloading && total ? std::min(1.0, static_cast<double>(done) / static_cast<double>(total)) : 0.0;
}

inline detail_input::Download download_state(bool running, bool queued) {
    return running ? detail_input::Download::running
         : queued  ? detail_input::Download::queued
                   : detail_input::Download::none;
}

// ---- jobs that belong to the open page ----------------------------------------
// Job states are shared with the worker threads: launch phase 0 never, 1
// starting, 2 finished, 3 guest running; download and delete state 1 running.

// A launch attempt is in flight (the game is starting or running).
inline bool launch_active(int phase) { return phase == 1 || phase == 3; }

inline bool launching_here(int phase, uint32_t launchApp, uint32_t pageApp) {
    return launch_active(phase) && launchApp == pageApp;
}

inline bool job_running_here(uint32_t jobApp, int state, uint32_t pageApp) {
    return jobApp == pageApp && state == 1;
}

// A delete for this page's game just ended (2 done, 3 done with leftovers).
inline bool delete_finished_here(uint32_t delApp, int delState, uint32_t pageApp) {
    return delApp == pageApp && (delState == 2 || delState == 3);
}

// The download this page started ended in failure (3) or cancellation (4) and
// left nothing installed: its message is worth showing.
inline bool download_ended_here(bool mine, int dlState, bool installed) {
    return mine && (dlState == 3 || dlState == 4) && !installed;
}

// Cloud status text that offers the LB / RB conflict choice.
inline bool cloud_conflict(const std::string& cloudText) {
    return cloudText.find("LB: use cloud") != std::string::npos;
}

// ---- rows -----------------------------------------------------------------------

inline std::string achievements_text(const std::string& counted) {
    return counted.empty() ? std::string("Not tracked yet") : counted;
}

// "05 Nov 2026", or "Never" when the game was not played. `toLocal(time_t, tm&)`
// is the platform's local-time conversion, so this stays host-testable.
template <class ToLocal>
inline std::string last_played_text(uint64_t lastPlayed, ToLocal&& toLocal) {
    if (lastPlayed == 0) return "Never";
    const std::time_t when = static_cast<std::time_t>(lastPlayed);
    std::tm local{};
    toLocal(when, local);
    char b[32]{};
    std::strftime(b, sizeof b, "%d %b %Y", &local);
    return b;
}

// ---- focus and scroll -------------------------------------------------------------

constexpr int kScrollStep = 3;   // description lines per d-pad press
constexpr int kCloudRows = 3;    // Sync now, Use the cloud copy, Keep this console's copy
constexpr int kStoreSlots = 3;   // a store game's page has three focus slots

inline int focus_right(int focus, int slots) { return std::min(slots - 1, focus + 1); }
inline int focus_left(int focus) { return std::max(0, focus - 1); }

inline int scroll_down(int scroll) { return scroll + kScrollStep; }
inline int scroll_up(int scroll) { return std::max(0, scroll - kScrollStep); }

// Up and down inside the cloud sheet stop at both ends.
inline int cloud_focus_move(int focus, bool down) {
    if (down) {
        if (focus < kCloudRows - 1) ++focus;
    } else if (focus > 0) {
        --focus;
    }
    return focus;
}

}  // namespace detail_view
