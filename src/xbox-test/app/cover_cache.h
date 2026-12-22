// SPDX-License-Identifier: GPL-3.0-or-later
// Pure cover, hero, avatar and queue-cover URL builders, cache keys,
// thread-safe decoded pixel caches and visible-window eviction helpers
// No Win32, WinRT or Winsock headers: main.cpp runs HTTP and WIC decoding
#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace cover_cache {

inline std::array<std::string, 2> steam_cover_urls(uint32_t appid) {
    const std::string prefix = "https://cdn.cloudflare.steamstatic.com/steam/apps/" +
                               std::to_string(appid) + "/";
    return {prefix + "library_600x900.jpg", prefix + "header.jpg"};
}

inline std::array<std::string, 2> steam_hero_urls(uint32_t appid) {
    const std::string prefix = "https://cdn.fastly.steamstatic.com/steam/apps/" +
                               std::to_string(appid) + "/";
    return {prefix + "library_hero.jpg", prefix + "header.jpg"};
}

inline std::string store_cover_cache_input(const char* storeId,
                                           const std::string& gameStoreId,
                                           const std::string& coverUrl) {
    return std::string(storeId ? storeId : "") + "\n" + gameStoreId + "\n" + coverUrl;
}

inline std::string store_cover_filename(const char* storeId, const std::string& sha256Hex) {
    const std::string id = storeId ? storeId : "";
    const std::string key = sha256Hex.size() > 24u ? sha256Hex.substr(0, 24u) : sha256Hex;
    return id + "_" + key + ".img";
}

// Shared-ownership BGRA pixel buffer so draw paths stay valid across concurrent updates/evictions
struct DecodedImage {
    std::shared_ptr<std::vector<uint32_t>> pix;
    int w = 0;
    int h = 0;

    bool valid() const {
        return pix && !pix->empty() && w > 0 && h > 0;
    }

    const uint32_t* data() const {
        return valid() ? pix->data() : nullptr;
    }
};

constexpr int kStateNone = 0;
constexpr int kStateLoading = 1;
constexpr int kStateReady = 2;
constexpr int kStateFailed = 3;

// Thread-safe one-shot image cache (used for the Steam avatar and Xbox user picture)
struct SingleImageSlot {
    mutable std::mutex m;
    std::string keyValue;
    DecodedImage img;
    std::atomic<int> stateValue{kStateNone};

    int state() const {
        return stateValue.load(std::memory_order_acquire);
    }

    bool update_key(const std::string& nextKey) {
        std::lock_guard<std::mutex> lock(m);
        if (keyValue == nextKey) return false;
        keyValue = nextKey;
        return true;
    }

    std::string key() const {
        std::lock_guard<std::mutex> lock(m);
        return keyValue;
    }

    // Transitions none -> loading (and failed -> loading when retryFailed is true)
    bool try_start_fetch(bool retryFailed) {
        int cur = stateValue.load(std::memory_order_relaxed);
        while (cur == kStateNone || (retryFailed && cur == kStateFailed)) {
            if (stateValue.compare_exchange_weak(cur, kStateLoading, std::memory_order_acq_rel)) {
                return true;
            }
        }
        return false;
    }

    void mark_loading() {
        stateValue.store(kStateLoading, std::memory_order_release);
    }

    void publish(std::vector<uint32_t> pixels, int width, int height) {
        auto held = std::make_shared<std::vector<uint32_t>>(std::move(pixels));
        {
            std::lock_guard<std::mutex> lock(m);
            img.pix = std::move(held);
            img.w = width;
            img.h = height;
        }
        stateValue.store(kStateReady, std::memory_order_release);
    }

    void fail() {
        stateValue.store(kStateFailed, std::memory_order_release);
    }

    DecodedImage snapshot() const {
        if (stateValue.load(std::memory_order_acquire) != kStateReady) return {};
        std::lock_guard<std::mutex> lock(m);
        return img;
    }
};

// Thread-safe per-appid lazy image cache (used for detail heroes, launch banners and queue covers)
struct LazyImageMap {
    struct Entry {
        DecodedImage img;
        int state = kStateNone;
    };

    mutable std::mutex m;
    std::map<uint32_t, Entry> entries;

    Entry get_or_claim(uint32_t appid, bool& shouldFetch) {
        std::lock_guard<std::mutex> lock(m);
        Entry& entry = entries[appid];
        if (entry.state == kStateNone) {
            entry.state = kStateLoading;
            shouldFetch = true;
        } else {
            shouldFetch = false;
        }
        return entry;
    }

    void publish(uint32_t appid, std::vector<uint32_t> pixels, int width, int height) {
        auto held = std::make_shared<std::vector<uint32_t>>(std::move(pixels));
        std::lock_guard<std::mutex> lock(m);
        Entry& entry = entries[appid];
        entry.img.pix = std::move(held);
        entry.img.w = width;
        entry.img.h = height;
        entry.state = kStateReady;
    }

    void fail(uint32_t appid) {
        std::lock_guard<std::mutex> lock(m);
        Entry& entry = entries[appid];
        entry.img = {};
        entry.state = kStateFailed;
    }

    void release(uint32_t appid) {
        std::lock_guard<std::mutex> lock(m);
        entries.erase(appid);
    }

    void clear() {
        std::lock_guard<std::mutex> lock(m);
        entries.clear();
    }

    size_t size() const {
        std::lock_guard<std::mutex> lock(m);
        return entries.size();
    }
};

// Visible cover window calculation and eviction across filtered and full game lists
struct WindowRange {
    int lo = 0;
    int hi = 0;
};

inline WindowRange compute_window(int topRow, int cols, size_t listSize,
                                  int visibleRows = 4, int marginRows = 1) {
    if (cols <= 0 || listSize == 0u) return {0, 0};
    const int loRow = topRow > marginRows ? topRow - marginRows : 0;
    const int hiRow = topRow + visibleRows + marginRows;
    const int maxCount = static_cast<int>(listSize);
    const int lo = loRow * cols;
    const int hi = hiRow * cols < maxCount ? hiRow * cols : maxCount;
    return {lo < maxCount ? lo : maxCount, hi > 0 ? hi : 0};
}

// Queues covers inside the visible window (0 -> 3) and evicts every cover outside (1|2 -> 0)
template <class GamePtr, class EnqueueFn>
inline size_t sync_cover_window(const std::vector<GamePtr>& shown,
                                const std::vector<GamePtr>& allGames,
                                int topRow, int cols, EnqueueFn&& enqueueFn) {
    const WindowRange win = compute_window(topRow, cols, shown.size());
    auto evict = [](auto& game) {
        const int state = game.cover.load();
        if (state == 1 || state == 2) {
            game.cover.store(0);
            std::vector<uint32_t>().swap(game.pix);
        }
    };

    size_t queued = 0;
    const int count = static_cast<int>(shown.size());
    for (int i = 0; i < count; ++i) {
        auto& game = *shown[static_cast<size_t>(i)];
        if (i >= win.lo && i < win.hi) {
            int expected = 0;
            if (game.cover.compare_exchange_strong(expected, 3)) {
                enqueueFn(shown[static_cast<size_t>(i)]);
                ++queued;
            }
        } else {
            evict(game);
        }
    }

    using RawPtr = decltype(std::declval<const GamePtr&>().get());
    std::set<RawPtr> inWindow;
    for (int i = win.lo; i < win.hi; ++i) {
        inWindow.insert(shown[static_cast<size_t>(i)].get());
    }
    for (const auto& game : allGames) {
        if (inWindow.count(game.get()) == 0u) evict(*game);
    }
    return queued;
}

}  // namespace cover_cache
