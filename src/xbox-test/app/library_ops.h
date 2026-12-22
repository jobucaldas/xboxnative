// SPDX-License-Identifier: GPL-3.0-or-later
// Pure library collection helpers, CM Player.GetOwnedGames#1 protobuf codecs,
// demo catalog, library.txt export and drive-filtered storage game rows
// No Win32, WinRT or Winsock headers: main.cpp runs every lock and file write
#pragma once

#include "session_store.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace library_ops {

struct OwnedGame {
    uint32_t appid = 0;
    std::string name;
    uint32_t playtime = 0;
    uint64_t lastPlayed = 0;
};

inline std::string build_owned_games_cm_request(uint64_t steamid) {
    std::string body;
    session_store::pb::u(body, 1, steamid);
    session_store::pb::u(body, 2, 1u);   // include_appinfo
    session_store::pb::u(body, 3, 1u);   // include_played_free_games
    session_store::pb::u(body, 5, 1u);   // include_free_sub
    session_store::pb::s(body, 7, "english");
    return body;
}

inline void parse_owned_games_cm_response(const std::string& body,
                                          uint32_t& ownedCountOut,
                                          std::vector<OwnedGame>& gamesOut) {
    ownedCountOut = 0;
    gamesOut.clear();
    for (const auto& field : session_store::pb::parse(body)) {
        if (field.f == 1) {
            ownedCountOut = static_cast<uint32_t>(field.u);
        } else if (field.f == 2) {
            OwnedGame game;
            std::string rawName;
            for (const auto& sub : session_store::pb::parse(field.s)) {
                if (sub.f == 1) game.appid = static_cast<uint32_t>(sub.u);
                else if (sub.f == 2) rawName = sub.s;
                else if (sub.f == 4) game.playtime = static_cast<uint32_t>(sub.u);
                else if (sub.f == 11) game.lastPlayed = sub.u;
            }
            game.name = rawName.empty() ? "App " + std::to_string(game.appid) : std::move(rawName);
            gamesOut.push_back(std::move(game));
        }
    }
}

struct DemoEntry {
    uint32_t appid;
    const char* name;
};

inline const std::array<DemoEntry, 14>& demo_catalog() {
    static const std::array<DemoEntry, 14> kDemo{{
        {3405340u, "Megabonk"},
        {1145360u, "Hades"},
        {367520u, "Hollow Knight"},
        {504230u, "Celeste"},
        {413150u, "Stardew Valley"},
        {1794680u, "Vampire Survivors"},
        {2379780u, "Balatro"},
        {588650u, "Dead Cells"},
        {105600u, "Terraria"},
        {620u, "Portal 2"},
        {70u, "Half-Life"},
        {440u, "Team Fortress 2"},
        {1091500u, "Cyberpunk 2077"},
        {892970u, "Valheim"},
    }};
    return kDemo;
}

template <class GameT>
inline std::vector<std::shared_ptr<GameT>> build_demo_games() {
    const auto& demo = demo_catalog();
    std::vector<std::shared_ptr<GameT>> out;
    out.reserve(demo.size());
    for (const auto& entry : demo) {
        auto g = std::make_shared<GameT>();
        g->appid = entry.appid;
        g->name = entry.name;
        out.push_back(std::move(g));
    }
    return out;
}

template <class GameT>
inline std::vector<std::shared_ptr<GameT>> from_owned_games(const std::vector<OwnedGame>& src) {
    std::vector<std::shared_ptr<GameT>> out;
    out.reserve(src.size());
    for (const auto& rec : src) {
        auto g = std::make_shared<GameT>();
        g->appid = rec.appid;
        g->name = rec.name;
        g->playtime = rec.playtime;
        g->lastPlayed = rec.lastPlayed;
        out.push_back(std::move(g));
    }
    return out;
}

template <class GameT, class StoreGameT>
inline std::vector<std::shared_ptr<GameT>> from_store_games(const std::vector<StoreGameT>& src) {
    std::vector<std::shared_ptr<GameT>> out;
    out.reserve(src.size());
    for (const auto& sg : src) {
        auto g = std::make_shared<GameT>();
        g->store = sg.store;
        g->storeId = sg.id;
        g->name = sg.title.empty() ? sg.id : sg.title;
        g->coverUrl = sg.coverUrl;
        g->heroUrl = sg.heroUrl;
        g->developer = sg.developer;
        out.push_back(std::move(g));
    }
    return out;
}

// Replaces only the entries belonging to `kind`, then invokes `sortFn`
template <class GamePtr, class StoreKindT, class SortFn>
inline void replace_store_games(std::vector<GamePtr>& games, StoreKindT kind,
                                std::vector<GamePtr> incoming, SortFn&& sortFn) {
    games.erase(
        std::remove_if(games.begin(), games.end(),
                       [kind](const GamePtr& g) { return g->store == kind; }),
        games.end());
    for (auto& g : incoming) games.push_back(std::move(g));
    sortFn();
}

template <class GamePtr, class StoreKindT>
inline int count_store_games(const std::vector<GamePtr>& games, StoreKindT kind) {
    int count = 0;
    for (const auto& g : games) {
        if (g->store == kind) ++count;
    }
    return count;
}

template <class GamePtr, class StoreKindT>
inline bool has_steam_game(const std::vector<GamePtr>& games, StoreKindT steamKind, uint32_t appid) {
    for (const auto& g : games) {
        if (g->appid == appid && g->store == steamKind) return true;
    }
    return false;
}

template <class GamePtr, class StoreKindT, class FallbackNameFn>
inline std::string find_steam_game_name(const std::vector<GamePtr>& games, StoreKindT steamKind,
                                        uint32_t appid, FallbackNameFn&& fallbackName) {
    for (const auto& g : games) {
        if (g->appid == appid && g->store == steamKind) return g->name;
    }
    return fallbackName(appid);
}

template <class GamePtr, class StoreKindT>
inline std::string format_library_txt(const std::vector<GamePtr>& games, StoreKindT steamKind) {
    std::string out;
    for (const auto& g : games) {
        if (g->store == steamKind) {
            out += std::to_string(g->appid);
            out.push_back('\t');
            out += g->name;
            out.push_back('\n');
        }
    }
    return out;
}

inline std::string ascii_lower(const std::string& input) {
    std::string out = input;
    for (char& ch : out) {
        if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
    }
    return out;
}

// Case-insensitively sorts storage game rows in place by name
template <class RowT>
inline void sort_storage_game_rows(std::vector<RowT>& rows) {
    std::stable_sort(rows.begin(), rows.end(), [](const RowT& a, const RowT& b) {
        return ascii_lower(a.name) < ascii_lower(b.name);
    });
}

}  // namespace library_ops
