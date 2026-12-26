// SPDX-License-Identifier: GPL-3.0-or-later
// Legacy Steam2 steam.dll routes (issue #563). A guest that loads steam.dll gets three CDECL exports: SteamStartup,
// SteamIsAppSubscribed and SteamCleanup. They are bound only when the launcher staged a Steam client for this launch
// (steam_registry.client is set). An unstaged launch binds nothing, so LoadLibraryA("steam.dll") fails with
// ERROR_MOD_NOT_FOUND. register_steam2_routes() skips a name that is already bound, so a second call changes nothing.
//
// Every output pointer is checked before it is written. A range that ends past 4 GiB is refused, so a wrapped pointer fails.
// SteamIsAppSubscribed answers subscribed only when the launch was staged with a nonzero matching appid. An appid of 0
// fails closed.
#pragma once
#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>
#include "x86_guest.h"

namespace x86 {
namespace steam2 {

// TSteamError is 16 bytes: eSteamError, eDetailedErrorType, nDetailedErrorCode, then szDesc.
constexpr uint32_t kTSteamErrorBytes = 16u, kBoolBytes = 4u;
constexpr uint32_t kSubscribeError = 1u;
constexpr const char* kSteamDll = "steam.dll";

// A guest range the caller can write. Zero, a range past 4 GiB, and an unmapped or read-only range are refused.
inline bool writable(const Memory& mem, uint32_t addr, uint32_t size) {
    return addr != 0 && size != 0 && uint64_t(addr) + size <= 0x100000000ull && mem.range_accessible(addr, size, PROT_W);
}

// Clears a TSteamError the caller has already verified as writable.
inline void clear_error(Memory& mem, uint32_t addr) {
    const std::vector<uint8_t> zero(kTSteamErrorBytes, 0u);
    mem.write_bytes(addr, zero.data(), kTSteamErrorBytes);
}

// Binds `name` in steam.dll unless it is already bound. A bound name is left as it is.
inline void bind_steam_route(Guest& g, const char* name, unsigned argc, std::function<uint32_t(Cpu&)> fn) {
    if (g.reg.map.count({std::string(kSteamDll), Registry::key_sym(name)})) return;
    g.reg.add(kSteamDll, name, Conv::Cdecl, argc, std::move(fn));
}

// SteamStartup(uUsingMask, pError). A null pError is allowed; a non-null one must be writable.
inline uint32_t steam_startup(Guest& g, Cpu& c) {
    const uint32_t err_out = c.arg(1);
    if (err_out) {
        if (!writable(g.mem, err_out, kTSteamErrorBytes)) return 0u;
        clear_error(g.mem, err_out);
    }
    return 1u;
}

// SteamIsAppSubscribed(uAppId, pbIsSubscribed, pbIsSubscriptionPending, pError). Both BOOL outputs are required.
inline uint32_t steam_is_app_subscribed(Guest& g, Cpu& c) {
    const uint32_t app_id = c.arg(0), subscribed_out = c.arg(1), pending_out = c.arg(2), err_out = c.arg(3);
    const bool outputs_ok = writable(g.mem, subscribed_out, kBoolBytes) && writable(g.mem, pending_out, kBoolBytes) &&
                            (err_out == 0u || writable(g.mem, err_out, kTSteamErrorBytes));
    if (!outputs_ok) {
        if (writable(g.mem, err_out, kTSteamErrorBytes)) {
            clear_error(g.mem, err_out);
            g.mem.w32(err_out, kSubscribeError);
        }
        return 0u;
    }
    if (err_out) clear_error(g.mem, err_out);
    const bool subscribed = g.steam_registry.appid != 0u && app_id == g.steam_registry.appid;
    g.mem.w32(subscribed_out, subscribed ? 1u : 0u);
    g.mem.w32(pending_out, 0u);
    return 1u;
}

// SteamCleanup(pError). A null pError is allowed; a non-null one must be writable.
inline uint32_t steam_cleanup(Guest& g, Cpu& c) {
    const uint32_t err_out = c.arg(0);
    if (err_out) {
        if (!writable(g.mem, err_out, kTSteamErrorBytes)) return 0u;
        clear_error(g.mem, err_out);
    }
    return 1u;
}

} // namespace steam2

// Registers the three steam.dll exports, only when a Steam client is staged for this launch.
inline void register_steam2_routes(Guest& g) {
    if (g.steam_registry.client.empty()) return;
    steam2::bind_steam_route(g, "SteamStartup", 2u, [&g](Cpu& c) -> uint32_t { return steam2::steam_startup(g, c); });
    steam2::bind_steam_route(g, "SteamIsAppSubscribed", 4u, [&g](Cpu& c) -> uint32_t { return steam2::steam_is_app_subscribed(g, c); });
    steam2::bind_steam_route(g, "SteamCleanup", 1u, [&g](Cpu& c) -> uint32_t { return steam2::steam_cleanup(g, c); });
}
} // namespace x86
