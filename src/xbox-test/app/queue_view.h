// SPDX-License-Identifier: GPL-3.0-or-later
// Pure view-model builders for the download queue screen, the sidebar's
// Downloads block, and the storage screen's per-drive game list. No WinRT or
// Win32 types: main.cpp feeds plain values and copies the result into the
// ui_launcher view models.
#pragma once

#include "app_models.h"
#include "storage_roots.h"

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace queue_view {

// Fraction of the running download that is done, unclamped (0 when the total is unknown).
inline double download_fraction(uint64_t done, uint64_t total) {
    return total ? static_cast<double>(done) / static_cast<double>(total) : 0.0;
}

// Whether the queue screen leads with the active job's row: while it runs, or
// once finished for a known app. The input handler counts rows with this too.
inline bool has_active_row(int dlState, uint32_t dlApp) {
    return dlState == 1 || (dlState != 0 && dlApp);
}

struct QueueRow {
    uint32_t appid = 0;
    std::string name;
    std::string status;
    float pct = 0.0f;
    bool busy = false;
};

// Rows for the queue screen: the active job first (while running, or finished
// with a message for a known app), then every waiting appid as "Queued".
// `nameOf` maps an appid to the library name for the waiting rows.
template <class NameOf>
inline std::vector<QueueRow> build_queue_rows(uint32_t dlApp, int dlState, double dlPct, double bytesPerSec,
                                              const std::string& dlName, const std::string& dlStatusText,
                                              const std::vector<uint32_t>& waiting, NameOf&& nameOf) {
    std::vector<QueueRow> rows;
    rows.reserve(1 + waiting.size());
    if (has_active_row(dlState, dlApp)) {
        QueueRow r;
        r.appid = dlApp;
        r.name = app_models::display_title(dlApp, dlName);
        r.status = app_models::format_queue_active_status(dlState, dlPct, bytesPerSec, dlStatusText.c_str());
        r.busy = dlState == 1;
        r.pct = r.busy ? static_cast<float>(dlPct) : 0.0f;
        rows.push_back(std::move(r));
    }
    for (uint32_t id : waiting) {
        QueueRow r;
        r.appid = id;
        r.name = app_models::display_title(id, nameOf(id));
        r.status = "Queued";
        rows.push_back(std::move(r));
    }
    return rows;
}

struct SidebarDownload {
    std::string name;
    std::string status;
    float pct = 0.0f;
};

// The sidebar's Downloads block: filled only while a download is running.
inline SidebarDownload build_sidebar_download(int dlState, uint32_t appid, const std::string& dlName,
                                              uint64_t done, uint64_t total, double bytesPerSec) {
    SidebarDownload d;
    if (dlState == 1) {
        d.name = app_models::display_title(appid, dlName);
        d.pct = app_models::download_progress(done, total);
        d.status = app_models::format_mb_per_sec(bytesPerSec);
    }
    return d;
}

struct StorageGameRow {
    std::string name;
    std::string size;   // empty on the action row: it switches the accent styling on
    bool focused = false;
};

// Rows for an opened drive. Row 0 is the "Use for new installs" action row; the
// games follow. `Game` needs `.name` and `.bytes`.
template <class Game>
inline std::vector<StorageGameRow> build_storage_game_rows(const std::vector<Game>& games,
                                                           bool gridFocused, int selected) {
    std::vector<StorageGameRow> rows;
    rows.reserve(1 + games.size());
    StorageGameRow action;
    action.name = "Use for new installs";
    rows.push_back(std::move(action));
    for (const Game& g : games) {
        StorageGameRow r;
        r.name = g.name;
        r.size = storage_roots::size_text(g.bytes);
        rows.push_back(std::move(r));
    }
    for (size_t i = 0; i < rows.size(); ++i) rows[i].focused = gridFocused && selected == static_cast<int>(i);
    return rows;
}

}  // namespace queue_view
