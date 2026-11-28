// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Interface inventory for flat-C-API Steam games (issue #180).
//
// Games built against the flat C API (PPT2, Neptunia) never name an interface
// in their import table: they ask the Steam API provider for each one by version
// string through SteamInternal_FindOrCreateUserInterface,
// SteamInternal_FindOrCreateGameServerInterface or SteamInternal_CreateInterface.
// This tap records which versions a game really requests, so the static surface
// is checked against the runtime one instead of assumed.
//
// Observation only: every call goes to the provider with the same arguments and
// the provider's pointer is returned unchanged. Nothing here replaces an
// interface or changes what the game receives.
#include <atomic>
#include <cstdint>
#include <cstring>
#include <functional>
#include <mutex>
#include <set>
#include <string>

namespace steam_interfaces {

// A game cannot grow the set, or the log, without bound.
constexpr size_t kMaxEntries = 256;
constexpr size_t kMaxVersion = 128;

using Log = void (*)(const char*);
using Tap = std::function<void(const std::string& exportName, const std::string& version, bool nonNull)>;

struct State {
    std::mutex mutex;
    std::set<std::string> seen;   // exportName \x1f version \x1f 0|1
    bool full = false;
    Tap tap;
    Log log = nullptr;
};
inline State& state() {
    static State s;
    return s;
}
// The real provider addresses are re-read on every resolution: a released
// launch unmaps the provider, so the next one may map it at a different base.
inline std::atomic<uintptr_t>& real_user() { static std::atomic<uintptr_t> p{0}; return p; }
inline std::atomic<uintptr_t>& real_server() { static std::atomic<uintptr_t> p{0}; return p; }
inline std::atomic<uintptr_t>& real_create() { static std::atomic<uintptr_t> p{0}; return p; }

inline void set_tap(Tap tap) {
    auto& s = state();
    std::lock_guard<std::mutex> lock(s.mutex);
    s.tap = std::move(tap);
}
inline void set_log(Log log) {
    auto& s = state();
    std::lock_guard<std::mutex> lock(s.mutex);
    s.log = log;
}
// Per-launch clean slate: the dedup set, tap and log go, and the provider
// addresses with them (the image may be unloaded with the launch).
inline void reset() {
    auto& s = state();
    {
        std::lock_guard<std::mutex> lock(s.mutex);
        s.seen.clear();
        s.full = false;
        s.tap = nullptr;
        s.log = nullptr;
    }
    real_user().store(0, std::memory_order_release);
    real_server().store(0, std::memory_order_release);
    real_create().store(0, std::memory_order_release);
}
// One request. The first time an (export, version, nonNull) is seen it is
// logged and handed to the tap; repeats are free. The tap is copied out before
// it runs: it belongs to the launcher and takes its own lock. Observation
// failures never escape back into the guest or drop the provider's pointer.
inline void observe(const char* exportName, const char* version, bool nonNull) noexcept {
    try {
        const bool isNull = (version == nullptr);
        bool truncated = false;
        std::string v;
        if (isNull) {
            v = "(null)";
        } else {
            const size_t n = strnlen(version, kMaxVersion + 1);
            truncated = n > kMaxVersion;
            v.assign(version, truncated ? kMaxVersion : n);
            if (truncated) v += "...(truncated)";
        }
        std::string key = std::string(exportName) + '\x1f' + (isNull ? 'N' : (truncated ? 'T' : 'S')) +
                          '\x1f' + v + '\x1f' + (nonNull ? '1' : '0');
        Tap tap;
        Log log = nullptr;
        bool first = false, capped = false;
        {
            auto& s = state();
            std::lock_guard<std::mutex> lock(s.mutex);
            if (s.seen.count(key)) return;
            if (s.seen.size() >= kMaxEntries) {
                capped = !s.full;
                s.full = true;
                log = s.log;
            } else {
                s.seen.insert(key);
                first = true;
                tap = s.tap;
                log = s.log;
            }
        }
        if (capped && log) {
            try { log("STEAM interface: inventory full, further versions are not recorded"); } catch (...) {}
        }
        if (!first) return;
        if (tap) {
            try { tap(exportName, v, nonNull); } catch (...) {}
        }
        if (log) {
            try {
                log((std::string("STEAM interface: ") + exportName + " version=" + v +
                     (nonNull ? " result=ok" : " result=null")).c_str());
            } catch (...) {}
        }
    } catch (...) {}
}

// The provider's export `name` at `real`, wrapped; 0 when `name` is not one of
// the three lookups. Called for every provider export as it is resolved.
inline uintptr_t hook(const char* name, uintptr_t real) {
    if (!real || !name) return 0;
    if (!strcmp(name, "SteamInternal_FindOrCreateUserInterface")) {
        using Fn = void* (*)(int32_t, const char*);
        real_user().store(real, std::memory_order_release);
        static Fn h = [](int32_t user, const char* version) -> void* {
            auto inner = (Fn)real_user().load(std::memory_order_acquire);
            if (!inner) return nullptr;
            void* result = inner(user, version);
            observe("SteamInternal_FindOrCreateUserInterface", version, result != nullptr);
            return result;
        };
        return (uintptr_t)h;
    }
    if (!strcmp(name, "SteamInternal_FindOrCreateGameServerInterface")) {
        using Fn = void* (*)(int32_t, const char*);
        real_server().store(real, std::memory_order_release);
        static Fn h = [](int32_t user, const char* version) -> void* {
            auto inner = (Fn)real_server().load(std::memory_order_acquire);
            if (!inner) return nullptr;
            void* result = inner(user, version);
            observe("SteamInternal_FindOrCreateGameServerInterface", version, result != nullptr);
            return result;
        };
        return (uintptr_t)h;
    }
    if (!strcmp(name, "SteamInternal_CreateInterface")) {
        using Fn = void* (*)(const char*);
        real_create().store(real, std::memory_order_release);
        static Fn h = [](const char* version) -> void* {
            auto inner = (Fn)real_create().load(std::memory_order_acquire);
            if (!inner) return nullptr;
            void* result = inner(version);
            observe("SteamInternal_CreateInterface", version, result != nullptr);
            return result;
        };
        return (uintptr_t)h;
    }
    return 0;
}

}  // namespace steam_interfaces
