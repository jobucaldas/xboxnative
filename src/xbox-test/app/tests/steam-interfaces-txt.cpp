// SPDX-License-Identifier: GPL-3.0-or-later
// Scanner for steam_settings/steam_interfaces.txt (steam_interfaces_txt.h, issue #532).
// usage: steam-interfaces-txt <scratch-dir>   (the directory must exist and be empty)
#include "../steam_interfaces_txt.h"

#include <cstdio>
#include <fstream>
#include <initializer_list>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using steam_interfaces_txt::find_in_image;
using steam_interfaces_txt::write_from_dll_if_missing;
using steam_interfaces_txt::write_from_folders_if_missing;

static int failures = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #cond); ++failures; } } while (0)

static std::string bytes_of(std::initializer_list<std::string> parts) {
    std::string out;
    for (const std::string& p : parts) { out += p; out.push_back('\0'); }
    return out;
}

static std::string slurp(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    std::ostringstream all;
    all << in.rdbuf();
    return all.str();
}

static void spit(const fs::path& p, const std::string& body) {
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    out << body;
}

static void scan_rules() {
    // Real names, noise around them, and a repeat: only the valid names come back, once, in byte order.
    const std::string image = bytes_of({
        "SteamUtils006", "SteamClient017", "SteamClient017", "STEAMUSERSTATS_INTERFACE_VERSION012",
        "xSteamUtils006", "SteamUtils0066", "SteamUtils06", "SteamUtils", "SteamFoo001",
        "STEAMAPPS_INTERFACE_VERSION", "SteamUser023x", "Steam User023", "/SteamFoo023/",
    });
    const std::vector<std::string> names = find_in_image(image);
    // Byte order: 'T' sorts before 't', so the upper-case family comes first.
    const std::vector<std::string> want = {"STEAMUSERSTATS_INTERFACE_VERSION012", "SteamClient017", "SteamUtils006"};
    CHECK(names == want);

    // The longest family in the pinned gbe_fork release, with its digits, is accepted.
    CHECK(find_in_image(bytes_of({"STEAMNETWORKINGMESSAGES_INTERFACE_VERSION001"})).size() == 1);

    // A name at the very end of the image, with no trailing NUL, is still found.
    CHECK(find_in_image(std::string("\0SteamApps001", 13)) == std::vector<std::string>{"SteamApps001"});

    // UTF-16 text is not an ASCII interface name and is ignored.
    std::string wide;
    for (char c : std::string("SteamUtils006")) { wide.push_back(c); wide.push_back('\0'); }
    CHECK(find_in_image(wide).empty());

    CHECK(find_in_image(std::string()).empty());
    CHECK(find_in_image(std::string(4096, '\0')).empty());
}

static void write_rules(const fs::path& scratch) {
    const fs::path dll = scratch / "game.dll";
    const fs::path settings = scratch / "out" / "steam_settings";

    // An image that names nothing writes nothing and creates no folder.
    spit(dll, bytes_of({"nothing", "SteamUtils06"}));
    CHECK(write_from_dll_if_missing(dll, settings) == 0);
    CHECK(!fs::exists(settings));

    // A missing DLL writes nothing.
    CHECK(write_from_dll_if_missing(scratch / "absent.dll", settings) == 0);

    // Real names: one per line, folder created, count returned.
    spit(dll, bytes_of({"SteamUtils006", "SteamClient017", "SteamUser023"}));
    CHECK(write_from_dll_if_missing(dll, settings) == 3);
    CHECK(slurp(settings / "steam_interfaces.txt") == "SteamClient017\nSteamUser023\nSteamUtils006\n");

    // An existing file is a user or game override: it is kept as it is.
    spit(settings / "steam_interfaces.txt", "SteamUtils005\n");
    CHECK(write_from_dll_if_missing(dll, settings) == 0);
    CHECK(slurp(settings / "steam_interfaces.txt") == "SteamUtils005\n");

    // Folder fallback: the first folder without names is skipped, the next one is used.
    const fs::path empty = scratch / "empty";
    const fs::path named = scratch / "named";
    fs::create_directories(empty);
    fs::create_directories(named);
    spit(named / "steam_api.dll", bytes_of({"SteamUtils006"}));
    const fs::path fallback = scratch / "fallback" / "steam_settings";
    CHECK(write_from_folders_if_missing({empty, named}, "steam_api.dll", fallback) == 1);
    CHECK(slurp(fallback / "steam_interfaces.txt") == "SteamUtils006\n");
}

static void atomic_rules(const fs::path& scratch) {
    // A stale temp file from an earlier crash is replaced, and no temp file is left behind.
    const fs::path settings = scratch / "atomic" / "steam_settings";
    fs::create_directories(settings);
    spit(settings / "steam_interfaces.txt.tmp", "TRUNCATED GARBAGE\n");
    spit(scratch / "atomic.dll", bytes_of({"SteamUtils006", "SteamUser023"}));
    CHECK(write_from_dll_if_missing(scratch / "atomic.dll", settings) == 2);
    CHECK(slurp(settings / "steam_interfaces.txt") == "SteamUser023\nSteamUtils006\n");
    CHECK(!fs::exists(settings / "steam_interfaces.txt.tmp"));

    // A settings folder that cannot be created is a clean no-op: nothing written, no error escapes.
    spit(scratch / "plainfile", "not a folder");
    CHECK(write_from_dll_if_missing(scratch / "atomic.dll", scratch / "plainfile" / "steam_settings") == 0);
    CHECK(!fs::exists(scratch / "plainfile" / "steam_settings" / "steam_interfaces.txt"));
}

static void precedence_rules(const fs::path& scratch) {
    const fs::path exeDir = scratch / "prec" / "exe";
    const fs::path root = scratch / "prec" / "root";
    fs::create_directories(exeDir);
    fs::create_directories(root);
    spit(exeDir / "steam_api64.dll", bytes_of({"SteamUtils006"}));
    spit(root / "steam_api64.dll", bytes_of({"SteamUser023", "SteamClient017"}));

    // The DLL beside the exe wins over the one in the game root.
    const fs::path both = scratch / "prec" / "both";
    CHECK(write_from_folders_if_missing({exeDir, root}, "steam_api64.dll", both) == 1);
    CHECK(slurp(both / "steam_interfaces.txt") == "SteamUtils006\n");

    // No DLL beside the exe: the game root is used.
    const fs::path bare = scratch / "prec" / "bare";
    fs::create_directories(bare);
    const fs::path rootOnly = scratch / "prec" / "rootonly";
    CHECK(write_from_folders_if_missing({bare, root}, "steam_api64.dll", rootOnly) == 2);
    CHECK(slurp(rootOnly / "steam_interfaces.txt") == "SteamClient017\nSteamUser023\n");

    // An empty folder entry is skipped, never opened as a bare name in the working directory.
    const fs::path emptyEntry = scratch / "prec" / "emptyentry";
    CHECK(write_from_folders_if_missing({fs::path(), root}, "steam_api64.dll", emptyEntry) == 2);
}

static void settings_rules(const fs::path& scratch) {
    // The settings folder sits beside the provider DLL.
    CHECK(steam_interfaces_txt::settings_beside(fs::path("dir") / "steam_api64.dll") == fs::path("dir") / "steam_settings");

    // A provider with no parent folder must not send the file to the working directory.
    const fs::path bareProvider("steam_api64.dll");
    CHECK(steam_interfaces_txt::settings_beside(bareProvider).empty());
    const fs::path dll = scratch / "prec" / "root" / "steam_api64.dll";
    CHECK(write_from_dll_if_missing(dll, steam_interfaces_txt::settings_beside(bareProvider)) == 0);
    CHECK(!fs::exists("steam_interfaces.txt"));
    CHECK(write_from_folders_if_missing({fs::path("."), scratch / "prec" / "root"}, "steam_api64.dll",
                                        steam_interfaces_txt::settings_beside(bareProvider)) == 0);
}

int main(int argc, char** argv) {
    if (argc != 2) { std::puts("usage: steam-interfaces-txt <scratch-dir>"); return 2; }
    scan_rules();
    write_rules(argv[1]);
    atomic_rules(argv[1]);
    precedence_rules(argv[1]);
    settings_rules(argv[1]);
    if (failures) { std::printf("STEAM-INTERFACES-TXT FAIL: %d check(s)\n", failures); return 1; }
    std::puts("STEAM-INTERFACES-TXT PASS: names are whole, versioned, deduplicated and sorted; output is written only when missing");
    return 0;
}
