// SPDX-License-Identifier: GPL-3.0-or-later
// Pure download-queue coordination and detail/cloud/delete action rules
// No Win32, WinRT or Winsock headers: main.cpp runs every lock and side effect
#pragma once

#include "detail_input.h"

#include <algorithm>
#include <cstdint>
#include <deque>
#include <set>

namespace action_state {

constexpr uint64_t kMinInstallFreeBytes = 64ull << 20;

// Pure state behind main.cpp's g_dq / g_fsDownloading / g_fsDeleting / g_dqCancel
struct QueueState {
    std::deque<uint32_t> dq;
    bool fsDownloading = false;
    bool fsDeleting = false;
    std::set<uint32_t> cancelTokens;

    bool enqueue(uint32_t appid) {
        if (std::find(dq.begin(), dq.end(), appid) != dq.end()) return false;
        dq.push_back(appid);
        return true;
    }

    bool is_queued(uint32_t appid) const {
        return std::find(dq.begin(), dq.end(), appid) != dq.end();
    }

    bool is_busy() const {
        return fsDownloading || fsDeleting || !dq.empty();
    }

    bool try_begin_delete() {
        if (is_busy()) return false;
        fsDeleting = true;
        return true;
    }

    void end_delete() { fsDeleting = false; }
    void end_download() { fsDownloading = false; }

    bool pop_next(uint32_t& appidOut) {
        if (dq.empty() || fsDeleting) return false;
        appidOut = dq.front();
        dq.pop_front();
        fsDownloading = true;
        return true;
    }

    // Drop a queued job, or leave a cancel token for one already popped before it starts
    bool cancel_queued(uint32_t appid, uint32_t runningAppid, int runningState) {
        auto it = std::find(dq.begin(), dq.end(), appid);
        if (it != dq.end()) {
            dq.erase(it);
            return true;
        }
        if (fsDownloading && !(runningAppid == appid && runningState == 1)) {
            cancelTokens.insert(appid);
        }
        return false;
    }

    bool take_queued_cancel(uint32_t appid) {
        return cancelTokens.erase(appid) != 0;
    }
};

enum class DetailActionKind {
    ignore_launch,
    ignore_delete,
    ignore_guard,
    cancel_running,
    cancel_queued,
    play,
    install,
    reinstall,
};

// First decision on A inside the game detail page, before probing storage roots
inline DetailActionKind classify_detail_action(bool launchActive, bool deletingMine,
                                               bool installed, bool healthOk,
                                               bool dlRunning, bool dlQueued,
                                               double sinceStart) {
    if (launchActive) return DetailActionKind::ignore_launch;
    if (deletingMine) return DetailActionKind::ignore_delete;

    if (dlRunning || dlQueued) {
        detail_input::State st;
        st.installed = installed;
        st.download = dlRunning ? detail_input::Download::running : detail_input::Download::queued;
        st.sinceStart = sinceStart;
        if (detail_input::press_a(st) == detail_input::Action::ignore) {
            return DetailActionKind::ignore_guard;
        }
        return dlRunning ? DetailActionKind::cancel_running : DetailActionKind::cancel_queued;
    }

    if (installed && !healthOk) return DetailActionKind::reinstall;

    detail_input::State st;
    st.installed = installed;
    st.download = detail_input::Download::none;
    st.sinceStart = sinceStart;
    return detail_input::press_a(st) == detail_input::Action::play
        ? DetailActionKind::play
        : DetailActionKind::install;
}

enum class InstallRefusal { ok, demo, deleting, root_unavailable, low_space };

inline InstallRefusal preflight_install(bool demo, bool deletingNow) {
    if (demo) return InstallRefusal::demo;
    if (deletingNow) return InstallRefusal::deleting;
    return InstallRefusal::ok;
}

inline InstallRefusal preflight_root(bool rootUnavailable, uint64_t freeBytes) {
    if (rootUnavailable) return InstallRefusal::root_unavailable;
    if (freeBytes < kMinInstallFreeBytes) return InstallRefusal::low_space;
    return InstallRefusal::ok;
}

inline const char* install_refusal_note(InstallRefusal r) {
    switch (r) {
    case InstallRefusal::demo: return "Demo list: installing is disabled.";
    case InstallRefusal::deleting: return "Wait for the delete to finish.";
    case InstallRefusal::root_unavailable: return "The selected install drive is not connected.";
    default: return "";
    }
}

inline const char* detail_delete_refusal(bool installed, bool deletingMine,
                                         bool launchActive, bool retained) {
    if (!installed || deletingMine) return "";
    if (launchActive || retained) return "A game was started: reopen the app to delete.";
    return "";
}

inline const char* detail_cloud_refusal(bool installed, bool demo,
                                        bool cloudBlocked, bool cloudBusy) {
    if (!installed || demo || cloudBusy) return "";
    if (cloudBlocked) return "A game was started: reopen the app to sync cloud saves.";
    return "";
}

enum class CloudSheetChoice { none, sync, use_cloud, keep_local };

inline CloudSheetChoice cloud_sheet_choice(int focus, bool conflict) {
    if (focus == 0) return CloudSheetChoice::sync;
    if (focus == 1 && conflict) return CloudSheetChoice::use_cloud;
    if (focus == 2 && conflict) return CloudSheetChoice::keep_local;
    return CloudSheetChoice::none;
}

}  // namespace action_state
