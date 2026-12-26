// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// steam_settings/steam_interfaces.txt for a gbe_fork provider (issue #532).
//
// Without this file gbe_fork answers the flat SteamUtils() and friends with the
// newest interface version. Older games were built against an earlier one whose
// vtable layout and stdcall arity differ, so the guest drifts and jumps.
//
// The game's own steam_api(64).dll names every interface version it asks for as
// a plain ASCII string. The list is read from those bytes: a name must be a whole
// run of identifier characters, bounded by anything else (NUL, quote, space).
// Only the families below are accepted, each followed by exactly three digits.
//
// The file is written only when the DLL names at least one version and no
// steam_interfaces.txt exists yet, so a user or game override always wins.
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace steam_interfaces_txt {

constexpr std::size_t kMaxImageBytes = std::size_t(64) << 20;  // Steamworks DLLs are a few MB
constexpr std::size_t kMaxNameBytes = 64;                      // longest family plus its digits, with room to spare
constexpr std::size_t kVersionDigits = 3;

// Interface families, spelled as the pinned gbe_fork release spells them.
constexpr std::string_view kFamilies[] = {
    "SteamAppDisableUpdate", "SteamApps", "SteamBilling", "SteamClient", "SteamController",
    "SteamFriends", "SteamGameCoordinator", "SteamGameServer", "SteamGameServerStats",
    "SteamGameStats", "SteamInput", "SteamMasterServerUpdater", "SteamMatchGameSearch",
    "SteamMatchMaking", "SteamMatchMakingServers", "SteamNetworking", "SteamNetworkingMessages",
    "SteamNetworkingSockets", "SteamNetworkingSocketsSerialized", "SteamNetworkingUtils",
    "SteamParties", "SteamStreamLauncher", "SteamUser", "SteamUtils",
    "STEAMAPPLIST_INTERFACE_VERSION", "STEAMAPPS_INTERFACE_VERSION", "STEAMAPPTICKET_INTERFACE_VERSION",
    "STEAMCHAT_INTERFACE_VERSION", "STEAMCONTROLLER_INTERFACE_VERSION", "STEAMGAMESERVERITEMS_INTERFACE_VERSION",
    "STEAMHTMLSURFACE_INTERFACE_VERSION_", "STEAMHTTP_INTERFACE_VERSION", "STEAMINVENTORY_INTERFACE_V",
    "STEAMINVENTORY_INTERFACE_VERSION", "STEAMMUSIC_INTERFACE_VERSION", "STEAMMUSICREMOTE_INTERFACE_VERSION",
    "STEAMNETWORKINGMESSAGES_INTERFACE_VERSION", "STEAMNETWORKINGSOCKETS_INTERFACE_VERSION",
    "STEAMNETWORKINGUTILS_INTERFACE_VERSION", "STEAMPARENTALSETTINGS_INTERFACE_VERSION",
    "STEAMREMOTEPLAY_INTERFACE_VERSION", "STEAMREMOTESTORAGE_INTERFACE_VERSION",
    "STEAMSCREENSHOTS_INTERFACE_VERSION", "STEAMTIMELINE_INTERFACE_V", "STEAMTV_INTERFACE_V",
    "STEAMUGC_INTERFACE_VERSION", "STEAMUNIFIEDMESSAGES_INTERFACE_VERSION", "STEAMUSERITEMS_INTERFACE_VERSION",
    "STEAMUSERSTATS_INTERFACE_VERSION", "STEAMVIDEO_INTERFACE_V", "STEAMVIDEO_INTERFACE_VERSION",
};

inline bool is_name_byte(char c) {
    const unsigned char u = static_cast<unsigned char>(c);
    return (u >= '0' && u <= '9') || (u >= 'A' && u <= 'Z') || (u >= 'a' && u <= 'z') || u == '_';
}

// A whole token: a known family followed by exactly kVersionDigits digits.
inline bool is_interface_name(std::string_view token) {
    if (token.size() <= kVersionDigits || token.size() > kMaxNameBytes) return false;
    for (char d : token.substr(token.size() - kVersionDigits))
        if (d < '0' || d > '9') return false;
    const std::string_view family = token.substr(0, token.size() - kVersionDigits);
    for (std::string_view known : kFamilies)
        if (family == known) return true;
    return false;
}

// Every interface name in the image, unique and in byte order.
inline std::vector<std::string> find_in_image(std::string_view image) {
    std::set<std::string> found;
    std::size_t i = 0;
    while (i < image.size()) {
        if (!is_name_byte(image[i])) { ++i; continue; }
        std::size_t end = i;
        while (end < image.size() && is_name_byte(image[end])) ++end;
        const std::string_view token = image.substr(i, end - i);
        if (is_interface_name(token)) found.emplace(token);
        i = end;
    }
    return {found.begin(), found.end()};
}

// The file body: one name per line.
inline std::string render(const std::vector<std::string>& names) {
    std::string out;
    for (const std::string& name : names) {
        out += name;
        out += '\n';
    }
    return out;
}

// The settings folder beside a provider DLL, or an empty path when the provider
// has no parent folder. A relative provider path must not send the file to the
// working directory, so an empty result means "write nothing".
inline std::filesystem::path settings_beside(const std::filesystem::path& provider) {
    const std::filesystem::path parent = provider.parent_path();
    if (parent.empty()) return {};
    return parent / "steam_settings";
}

// Writes <settingsDir>/steam_interfaces.txt from the names in `dll` when that
// file does not exist yet. Returns the number of names written, 0 when nothing
// was written: an empty settings folder, no readable DLL, no names, a file
// already present (or one whose existence cannot be checked), or an I/O error.
// The file is built beside its final name and renamed into place, so a crash
// mid-write never leaves a truncated steam_interfaces.txt.
inline std::size_t write_from_dll_if_missing(const std::filesystem::path& dll,
                                             const std::filesystem::path& settingsDir) {
    if (settingsDir.empty()) return 0;
    std::error_code ec;
    const std::filesystem::path target = settingsDir / "steam_interfaces.txt";
    const bool present = std::filesystem::exists(target, ec);
    if (ec || present) return 0;
    std::ifstream in(dll, std::ios::binary);
    if (!in) return 0;
    in.seekg(0, std::ios::end);
    const std::streamoff size = in.tellg();
    if (size <= 0 || static_cast<std::size_t>(size) > kMaxImageBytes) return 0;
    in.seekg(0, std::ios::beg);
    std::string image(static_cast<std::size_t>(size), '\0');
    if (!in.read(&image[0], size)) return 0;
    const std::vector<std::string> names = find_in_image(image);
    if (names.empty()) return 0;
    std::filesystem::create_directories(settingsDir, ec);
    if (ec || !std::filesystem::is_directory(settingsDir, ec)) return 0;
    const std::filesystem::path temp = settingsDir / "steam_interfaces.txt.tmp";
    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        if (!out) return 0;
        out << render(names);
        out.close();
        if (out.fail()) {
            std::filesystem::remove(temp, ec);
            return 0;
        }
    }
    std::filesystem::rename(temp, target, ec);
    if (ec) {
        std::error_code removeEc;
        std::filesystem::remove(temp, removeEc);
        return 0;
    }
    return names.size();
}

// Tries `dllName` in each folder in order and writes from the first one that
// names interfaces. Callers list the DLL's own folder before the game root.
// Returns the count written, as write_from_dll_if_missing.
inline std::size_t write_from_folders_if_missing(std::initializer_list<std::filesystem::path> folders,
                                                const std::filesystem::path& dllName,
                                                const std::filesystem::path& settingsDir) {
    for (const std::filesystem::path& folder : folders) {
        if (folder.empty()) continue;  // a bare name would open the DLL from the working directory
        if (std::size_t written = write_from_dll_if_missing(folder / dllName, settingsDir)) return written;
    }
    return 0;
}

}  // namespace steam_interfaces_txt
