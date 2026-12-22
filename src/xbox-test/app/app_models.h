// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Pure platform-free UI view-model builders and library/storage presentation
// helpers extracted from main.cpp (zero WinRT/UWP/Win32/global dependencies)
#include "app_helpers.h"
#include "game_library.h"
#include "playtime.h"
#include "storage_roots.h"
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace app_models {

namespace detail {

inline std::string ascii_lower(const std::string& s) {
    std::string out = s;
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return out;
}

}  // namespace detail

// ---- Title and fallback naming ------------------------------------------------

inline std::string known_app_name(uint32_t appid) {
    if (appid == 480) return "Spacewar";
    if (appid == 3405340) return "Megabonk";
    if (appid == 1007) return "Steamworks SDK Redist";
    return {};
}

inline std::string display_title(uint32_t appid, const std::string& name) {
    return !name.empty() ? name : "App " + std::to_string(appid);
}

inline std::string clipped_title(uint32_t appid, const std::string& name, size_t maxBytes) {
    return app_helpers::clip(display_title(appid, name), maxBytes);
}

// ---- Library sorting, filtering, counts, and empty states ---------------------

constexpr int kSortAlphabetical = 0;
constexpr int kSortMostPlayed = 1;
constexpr int kSortRecentlyPlayed = 2;

inline const char* sort_name(int mode) {
    switch (mode) {
    case kSortMostPlayed: return "Most played";
    case kSortRecentlyPlayed: return "Recently played";
    default: return "Alphabetical";
    }
}

inline std::string sort_button_label(int mode) {
    return std::string("Sort by ") + sort_name(mode);
}

template <class Ptr>
inline void sort_games(std::vector<Ptr>& games, int mode) {
    std::stable_sort(games.begin(), games.end(), [mode](const Ptr& a, const Ptr& b) {
        if (mode == kSortMostPlayed) return a->playtime > b->playtime;
        if (mode == kSortRecentlyPlayed) return a->lastPlayed > b->lastPlayed;
        return detail::ascii_lower(a->name) < detail::ascii_lower(b->name);
    });
}

template <class Ptr, class PlayableFn>
inline std::vector<Ptr> filter_games(const std::vector<Ptr>& games,
                                     bool onlyInstalled,
                                     const std::set<uint32_t>& installed,
                                     int storeViewIndex,
                                     bool filterPlayable,
                                     PlayableFn&& isPlayable,
                                     bool filterFavorites,
                                     const std::set<uint32_t>& favorites,
                                     const std::string& searchQuery) {
    auto base = game_library::shown(games, onlyInstalled, installed);
    const std::string lowerQuery = searchQuery.empty() ? std::string() : detail::ascii_lower(searchQuery);
    std::vector<Ptr> out;
    for (const auto& g : base) {
        if (storeViewIndex >= 0 && static_cast<int>(g->store) != storeViewIndex) continue;
        if (filterPlayable && !isPlayable(g->appid)) continue;
        if (filterFavorites && favorites.count(g->appid) == 0) continue;
        if (!lowerQuery.empty() && detail::ascii_lower(g->name).find(lowerQuery) == std::string::npos) continue;
        out.push_back(g);
    }
    return out;
}

inline std::string store_failure_text(const std::string& err) {
    return err.find(": HTTP ") != std::string::npos ? "Session expired" : "Offline";
}

inline std::string store_status_text(bool signedIn, int state,
                                     const std::string& displayName, const std::string& error) {
    if (signedIn) return displayName.empty() ? "Signed in" : displayName;
    if (state == 1) return "Connecting...";
    if (state == 3) return error.empty() ? "Not signed in" : error;
    return "Not signed in";
}

inline int store_sidebar_count(bool isSteam, bool signedIn, int steamRestore,
                               int storeState, int gameCount) {
    if (isSteam) {
        if (signedIn) return gameCount;
        return steamRestore <= 1 ? -2 : -1;
    }
    if (storeState == 1) return -2;
    if (!signedIn) return -1;
    return gameCount < 0 ? 0 : gameCount;
}

inline bool library_loading(bool isStoreView, bool isSteamStore, size_t storeGameCount,
                            size_t allGameCount, int steamRestore, int storeState) {
    if (isStoreView) {
        return storeGameCount == 0 && (isSteamStore ? steamRestore == 1 : storeState == 1);
    }
    return allGameCount == 0 && steamRestore == 1;
}

inline std::string library_count_label(bool loading, bool onlyInstalled, size_t listed,
                                       int ownedCount, size_t allGamesCount, size_t steamGamesCount,
                                       bool isStoreView, bool isSteamStore, size_t storeGamesCount,
                                       bool searching) {
    if (loading) return {};
    if (onlyInstalled) {
        return std::to_string(listed) + " installed of " + std::to_string(ownedCount) + " games";
    }
    size_t total = static_cast<size_t>(ownedCount);
    if (!isStoreView) {
        total += allGamesCount >= steamGamesCount ? allGamesCount - steamGamesCount : 0;
    } else if (!isSteamStore) {
        total = storeGamesCount;
    }
    return game_library::count_label(listed, total, searching);
}

enum class EmptyAction { none, sign_in, retry };

inline EmptyAction store_empty_action(bool isStoreView, bool isSteamStore,
                                      bool steamSignedIn, int steamRestore,
                                      bool storeSignedIn, int storeState,
                                      const std::string& storeError) {
    if (!isStoreView) return EmptyAction::none;
    if (isSteamStore) {
        return !steamSignedIn && steamRestore == 4 ? EmptyAction::sign_in : EmptyAction::none;
    }
    if (storeState == 1) return EmptyAction::none;
    if (!storeSignedIn) {
        if (storeState != 3) return EmptyAction::sign_in;
        return storeError == "Offline" ? EmptyAction::retry : EmptyAction::sign_in;
    }
    return storeState == 3 ? EmptyAction::retry : EmptyAction::none;
}

struct EmptyStateView {
    std::string title;
    std::string detail;
    std::string actionLabel;
    EmptyAction action = EmptyAction::none;
};

inline EmptyStateView library_empty_state(size_t listed, bool searching, bool onlyInstalled,
                                          bool isStoreView, bool isSteamStore, const char* storeLabel,
                                          bool steamSignedIn, int steamRestore,
                                          bool storeSignedIn, int storeState,
                                          const std::string& storeError) {
    EmptyStateView out;
    if (listed != 0 || searching) return out;
    const char* nm = storeLabel ? storeLabel : "";
    if (isStoreView && !isSteamStore) {
        if (storeState == 1) {
            out.title = std::string("Connecting to ") + nm + "...";
            out.detail = "Your library appears here when the session is ready";
        } else if (!storeSignedIn) {
            if (storeState == 3 && storeError == "Offline") {
                out.title = std::string(nm) + " is offline";
                out.detail = "Check the network, then press A to retry";
            } else {
                out.title = std::string("Sign in to ") + nm + " with QR code";
                out.detail = storeState == 3 ? "Your session expired. Press A to sign in again"
                                             : "Press A to sign in";
            }
        } else if (storeState == 3) {
            out.title = std::string("Could not load your ") + nm + " games";
            out.detail = storeError + ". Press A to retry";
        } else {
            out.title = std::string("No ") + nm + " games found";
            out.detail = "Only owned Windows games are listed";
        }
    } else if (!onlyInstalled && !steamSignedIn) {
        if (steamRestore == 0 || steamRestore == 1) {
            out.title = "Connecting to Steam...";
            out.detail = "Your library appears here when the session is ready";
        } else if (steamRestore == 3) {
            out.title = "Steam is offline";
            out.detail = "Check the network, then sign in from the profile row";
        } else {
            out.title = "No Steam account";
            out.detail = "A on the profile row, then Sign in to Steam";
        }
    }
    out.action = store_empty_action(isStoreView, isSteamStore, steamSignedIn, steamRestore,
                                    storeSignedIn, storeState, storeError);
    out.actionLabel = out.action == EmptyAction::sign_in ? "SIGN IN WITH QR"
                    : out.action == EmptyAction::retry ? "RETRY"
                    : "";
    if (out.action == EmptyAction::sign_in && isSteamStore) {
        out.detail = "Press A to sign in";
    }
    return out;
}

// ---- Storage drive summary, action sheets, and delete confirmation ----------

inline std::string find_root_name(const std::vector<storage_roots::Choice>& roots,
                                  const std::string& root, const std::string& fallback) {
    for (const auto& rc : roots) {
        if (rc.root == root) return rc.name;
    }
    return fallback;
}

struct StorageDriveView {
    std::string title;
    std::string detail;
    int usedPct = -1;
    bool installTarget = false;
    bool focused = false;
};

inline StorageDriveView build_storage_drive_view(const storage_roots::Choice& r,
                                                 bool installTarget, bool focused) {
    StorageDriveView d;
    d.title = r.name;
    if (r.space.ok && r.space.total) {
        d.usedPct = static_cast<int>(100 - 100.0 * static_cast<double>(r.space.freeTotal) / static_cast<double>(r.space.total));
    }
    d.detail = d.usedPct >= 0
        ? std::to_string(d.usedPct) + "% used of " + storage_roots::size_text(r.space.total)
        : std::string("free ") + storage_roots::size_text(r.space.freeTotal);
    d.installTarget = installTarget;
    d.focused = focused;
    return d;
}

inline std::string options_sheet_subtitle(bool installed, uint64_t bytes, const std::string& root,
                                          const std::vector<storage_roots::Choice>& roots) {
    if (!installed) return "Not installed";
    const std::string where = find_root_name(roots, root, "Internal");
    return (bytes ? storage_roots::size_text(bytes) : std::string("Installed")) + " \xC2\xB7 " + where;
}

inline std::string storage_sheet_subtitle(uint64_t bytes, size_t selectedRootIdx,
                                          const std::vector<storage_roots::Choice>& roots) {
    const std::string where = selectedRootIdx < roots.size() ? roots[selectedRootIdx].name : std::string("Drive");
    return storage_roots::size_text(bytes) + " \xC2\xB7 " + where;
}

struct MoveTarget {
    int dstIndex = -1;
    std::string driveName;
    std::string refusalReason;
};

enum OptKind {
    kOptFavorite = 0,
    kOptMove = 1,
    kOptCloud = 2,
    kOptDelete = 3,
    kOptLocation = 4,
    kOptCancel = 5,
};

struct ActionSheetModel {
    std::vector<std::string> labels;
    std::vector<std::string> reasons;
    std::vector<int> kinds;
    std::vector<int> dstIndices;
    int defaultSel = 0;
};

inline ActionSheetModel build_storage_action_sheet(const std::vector<MoveTarget>& moves) {
    ActionSheetModel m;
    for (const auto& mt : moves) {
        m.labels.push_back("Move to " + mt.driveName);
        m.reasons.push_back(mt.refusalReason);
        m.kinds.push_back(kOptMove);
        m.dstIndices.push_back(mt.dstIndex);
    }
    m.labels.push_back("Delete");
    m.reasons.emplace_back();
    m.kinds.push_back(kOptDelete);
    m.dstIndices.push_back(-1);
    m.labels.push_back("Cancel");
    m.reasons.emplace_back();
    m.kinds.push_back(kOptCancel);
    m.dstIndices.push_back(-1);
    m.defaultSel = static_cast<int>(m.labels.size()) - 1;
    return m;
}

inline ActionSheetModel build_game_options_sheet(bool isFavorite, bool installed,
                                                 const std::vector<MoveTarget>& moves) {
    ActionSheetModel m;
    m.labels.push_back(isFavorite ? "Remove from favorites" : "Add to favorites");
    m.reasons.emplace_back();
    m.kinds.push_back(kOptFavorite);
    m.dstIndices.push_back(-1);
    if (installed) {
        for (const auto& mt : moves) {
            m.labels.push_back("Move to " + mt.driveName);
            m.reasons.push_back(mt.refusalReason);
            m.kinds.push_back(kOptMove);
            m.dstIndices.push_back(mt.dstIndex);
        }
        m.labels.push_back("Sync cloud saves");
        m.reasons.emplace_back();
        m.kinds.push_back(kOptCloud);
        m.dstIndices.push_back(-1);
        m.labels.push_back("Delete");
        m.reasons.emplace_back();
        m.kinds.push_back(kOptDelete);
        m.dstIndices.push_back(-1);
    } else {
        m.labels.push_back("Change install location");
        m.reasons.emplace_back();
        m.kinds.push_back(kOptLocation);
        m.dstIndices.push_back(-1);
    }
    m.labels.push_back("Cancel");
    m.reasons.emplace_back();
    m.kinds.push_back(kOptCancel);
    m.dstIndices.push_back(-1);
    m.defaultSel = static_cast<int>(m.labels.size()) - 1;
    return m;
}

struct DeleteSheetText {
    std::string title;
    std::string body;
};

inline DeleteSheetText build_delete_sheet_text(uint32_t appid, const std::string& name,
                                               game_library::DeleteKind kind, uint64_t bytes) {
    DeleteSheetText out;
    out.title = "Delete " + clipped_title(appid, name, 30) + "?";
    if (kind == game_library::DeleteKind::shared) {
        out.body = "Its files are shared with another installed game and stay.";
    } else if (kind == game_library::DeleteKind::unknown_folder) {
        out.body = "Leaves the installed list. Its folder is unknown, so files stay.";
    } else if (bytes > 0) {
        out.body = "Frees " + storage_roots::size_text(bytes) + " on this console. Saves are kept.";
    } else {
        out.body = "Removes the game files from this console. Saves are kept.";
    }
    return out;
}

// ---- Startup, sign-in, accounts, logout, sidebar, queue, launch, crash ------

struct StartupViewText {
    std::string status;
    std::string detail;
    std::string persona;
    bool failed = false;
};

inline StartupViewText build_startup_view(const std::string& err, const std::string& netStatus,
                                          bool steamSignedIn, const char* sessionHint,
                                          const std::string& firstXboxUser) {
    StartupViewText v;
    v.failed = !err.empty();
    if (v.failed) {
        v.status = err;
        v.detail = "Press A to retry, or check boot.log";
    } else if (!steamSignedIn) {
        v.status = sessionHint ? sessionHint : "";
        v.detail = "The library is ready - this only fills in your games";
    } else {
        v.status = netStatus;
        v.detail = "This can take a few seconds";
    }
    v.persona = firstXboxUser.empty() ? "Not signed in" : firstXboxUser;
    return v;
}

struct SigninViewText {
    std::string title;
    std::string storeName;
    std::string status;
    std::string timer;
    std::string userCode;
    std::string altHint;
};

inline SigninViewText build_signin_view(bool otherStore, const char* storeLabel,
                                        const std::string& storeStatus,
                                        const std::string& storeUserCode,
                                        const std::string& storeAltHint,
                                        double storeExpiry, double nowSec,
                                        bool steamScanned, const std::string& steamStatus,
                                        double steamQrStartSec) {
    SigninViewText v;
    if (otherStore) {
        const std::string label = storeLabel ? storeLabel : "";
        v.status = storeStatus;
        v.userCode = storeUserCode;
        v.altHint = storeAltHint;
        v.timer = storeExpiry > 0.0
            ? app_helpers::format_refresh_countdown(storeExpiry - nowSec)
            : "Waiting for your phone";
        v.title = "Sign in to " + label;
        v.storeName = label;
    } else {
        v.status = steamScanned ? "Scanned - approve the sign-in on your phone" : steamStatus;
        v.timer = app_helpers::format_refresh_countdown(270.0 - (nowSec - steamQrStartSec));
        v.title = "Sign in to Steam";
        v.storeName = "Steam";
    }
    return v;
}

struct LogoutSheetText {
    std::string title;
    std::string note;
};

inline LogoutSheetText build_logout_sheet(bool isSteam, const char* storeLabel, bool isAmazon) {
    LogoutSheetText out;
    if (isSteam) {
        out.title = "Log out of Steam?";
    } else {
        out.title = std::string("Log out of ") + (storeLabel ? storeLabel : "") + "?";
        if (isAmazon) out.note = "This console's registration is removed from your Amazon account too.";
    }
    return out;
}

struct AccountRowText {
    std::string name;
    std::string source;
    bool isSteam = false;
};

inline std::vector<AccountRowText> build_accounts_rows(const std::vector<std::string>& xboxNames,
                                                       bool steamSignedIn,
                                                       const std::string& steamPersona) {
    std::vector<AccountRowText> rows;
    rows.reserve(xboxNames.size() + 1);
    for (const std::string& n : xboxNames) {
        rows.push_back({n, "Xbox", false});
    }
    rows.push_back({
        steamSignedIn ? (steamPersona.empty() ? std::string("Steam") : steamPersona) : std::string("Sign in to Steam"),
        steamSignedIn ? std::string("Steam") : std::string("Not signed in"),
        true,
    });
    return rows;
}

struct SidebarIdentity {
    std::string persona;
    std::string source;
};

inline SidebarIdentity build_sidebar_identity(const std::string& firstXboxName,
                                              const std::string& steamPersona) {
    if (!firstXboxName.empty()) return {firstXboxName, "Xbox"};
    if (!steamPersona.empty()) return {steamPersona, "Steam"};
    return {};
}

inline float download_progress(uint64_t done, uint64_t total) {
    if (!total) return 0.0f;
    const double ratio = static_cast<double>(done) / static_cast<double>(total);
    return ratio > 1.0 ? 1.0f : ratio < 0.0 ? 0.0f : static_cast<float>(ratio);
}

inline std::string format_mb_per_sec(double bytesPerSec) {
    char b[48];
    std::snprintf(b, sizeof b, "%.1f MB/s", bytesPerSec / 1048576.0);
    return b;
}

inline std::string format_queue_active_status(int dlState, double dlPct, double bytesPerSec,
                                              const char* dlStatusText) {
    if (dlState == 1) {
        char b[96];
        std::snprintf(b, sizeof b, "Downloading  \xC2\xB7  %.0f%%  \xC2\xB7  %.1f MB/s",
                      dlPct * 100.0, bytesPerSec / 1048576.0);
        return b;
    }
    return dlStatusText ? dlStatusText : "";
}

inline std::string format_launch_banner_status(int phase, double elapsedSec) {
    char b[96];
    std::snprintf(b, sizeof b, phase == 3 ? "Starting the game...  (%.0f s)" : "Launching...  (%.0f s)",
                  elapsedSec);
    return b;
}

inline std::string build_guest_crash_message(const std::string& result, bool hasGuestSurface) {
    std::string message;
    if (result.find("real client prerequisite item 36") != std::string::npos) {
        message = "This game needs the genuine Steam client. This runtime cannot start that client yet.";
    } else if (!hasGuestSurface) {
        message = "The game failed while starting. The launcher restarts to unload it; then you can play another game.";
    } else {
        message = "The game stopped unexpectedly. Saves and achievements were uploaded if Steam was reachable.";
    }
    message += "\n\n" + app_helpers::clip(result, 500);
    return message;
}

// ---- Game detail and store-detail view-model formatting ---------------------

inline std::string detail_subtitle(uint32_t appid, bool hasStoreInfo,
                                   const std::string& dev, const std::string& genres,
                                   const std::string& gfxDesc, bool gfxReady) {
    std::string sub = hasStoreInfo
        ? (dev.empty() ? genres : dev + "  \xC2\xB7  " + genres)
        : ("App " + std::to_string(appid));
    if (gfxReady && !gfxDesc.empty()) sub += "  \xC2\xB7  " + gfxDesc;
    return sub;
}

inline std::string detail_playtime(uint32_t playtimeMinutes) {
    return playtimeMinutes > 0 ? playtime::format_minutes(playtimeMinutes) : std::string("Not played yet");
}

struct DetailInstallStatus {
    std::string text;
    bool broken = false;
};

inline DetailInstallStatus detail_install_status(bool deleting, bool downloading, double dlPct,
                                                 bool queued, bool installed,
                                                 bool payloadOk, bool payloadEmpty) {
    if (deleting) return {"Deleting...", false};
    if (downloading) {
        char b[48];
        std::snprintf(b, sizeof b, "Downloading %.0f%%", dlPct * 100.0);
        return {b, false};
    }
    if (queued) return {"Queued...", false};
    if (installed) {
        if (payloadOk) return {"Installed", false};
        return {payloadEmpty ? "Install broken: files missing" : "Install broken: folder missing", true};
    }
    return {"Not installed", false};
}

inline std::string detail_size_text(bool installed, uint64_t instBytes,
                                    bool downloading, uint64_t dlDone, uint64_t dlTotal,
                                    bool hasStore, int storeState, bool wantDepot,
                                    int depotState, uint64_t depotBytes,
                                    const std::string& storeDownloadSize) {
    if (installed) return instBytes ? storage_roots::size_text(instBytes) : std::string("Unknown");
    if (downloading) {
        return storage_roots::size_text(dlDone) + " of " +
               (dlTotal ? storage_roots::size_text(dlTotal) : std::string("?"));
    }
    if (hasStore && depotState == 1) return storage_roots::size_text(depotBytes);
    if (hasStore && depotState == 2) {
        return (storeState == 1 && !storeDownloadSize.empty()) ? storeDownloadSize : std::string("Unknown");
    }
    if (hasStore && storeState == 2 && !wantDepot) return "Unknown";
    return "Calculating...";
}

inline std::string detail_location(bool installed, const std::string& root,
                                   const std::vector<storage_roots::Choice>& roots) {
    if (!installed || root.empty()) return "Internal storage";
    return find_root_name(roots, root, root);
}

inline std::string detail_cloud_text(bool installed, int cloudPhase, const std::string& cloudText) {
    if (!installed) return "Not installed";
    return (cloudPhase != 0 && !cloudText.empty()) ? cloudText : std::string("Checking...");
}

struct CloudSheetModel {
    std::string synced;
    bool conflict = false;
};

inline CloudSheetModel detail_cloud_sheet(int cloudPhase, const std::string& cloudText) {
    CloudSheetModel m;
    m.synced = (cloudPhase != 0 && !cloudText.empty()) ? cloudText : std::string("Never synced");
    m.conflict = cloudText.find("LB: use cloud") != std::string::npos;
    return m;
}

inline std::string detail_note_text(const std::string& note, bool broken, bool installed,
                                    bool launching, int launchPhase, double launchElapsedSec,
                                    bool retained, bool delDone, int delState,
                                    bool deleting, uint64_t delRemoved,
                                    bool mine, int dlState, const std::string& dlMsg) {
    if (!note.empty()) {
        std::string out = note;
        for (char& ch : out) {
            if (ch == '\n') ch = ' ';
        }
        return out;
    }
    if (broken && installed) return "The files behind the install are gone. Press A to reinstall.";
    if (launching) {
        if (launchPhase == 3) return "Guest running (playability unverified)";
        char b[64];
        std::snprintf(b, sizeof b, "Launching... (%.0f s)", launchElapsedSec);
        return b;
    }
    if (retained) return "Launch failed - restarting the launcher to unload it";
    if (delDone && !installed) {
        return delState == 2 ? "Deleted. Saves were kept." : "Deleted with items left behind; see boot.log";
    }
    if (deleting) {
        char b[64];
        std::snprintf(b, sizeof b, "%llu files removed", static_cast<unsigned long long>(delRemoved));
        return b;
    }
    if (mine && (dlState == 3 || dlState == 4) && !installed) {
        return (dlState == 4 ? "Cancelled: " : "Failed: ") + dlMsg;
    }
    return {};
}

struct StoreDetailText {
    std::string subtitle;
    std::string about;
};

inline StoreDetailText build_store_detail_text(const char* storeLabel, const std::string& developer) {
    const std::string label = storeLabel ? storeLabel : "";
    StoreDetailText out;
    out.subtitle = developer.empty() ? label : (label + "  \xC2\xB7  " + developer);
    out.about = "Owned on " + label + ". Installing and playing " + label +
                " games is not available in this launcher yet.";
    return out;
}

}  // namespace app_models
