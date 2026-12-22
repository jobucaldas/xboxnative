// SPDX-License-Identifier: GPL-3.0-or-later
// Portable rules for the installed-games view: parsing the downloader's
// dl_<appid>.done marker, deciding which install folder a Delete may remove,
// and filtering the library grid to installed games. No Win32 here so the
// rules are unit-tested natively (tests/game_library_test.cpp).
#pragma once
#include <cstdint>
#include <cstdlib>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace game_library {

// "app <id> build <b> files <n> bytes <n> [root <path>] installdir <dir>\n"
// installdir absent before 0.5.0.0; root absent for an install under LocalState (see valid_root).
struct Marker { uint64_t bytes = 0; std::string installdir, root; };
inline Marker parse_marker(const std::string& s) {
    Marker m;
    size_t r = s.find(" root "), e = s.find(" installdir ");
    if (r != std::string::npos && (e == std::string::npos || r < e)) m.root = s.substr(r + 6, (e == std::string::npos ? s.size() : e) - (r + 6));
    while (!m.root.empty() && (m.root.back() == '\n' || m.root.back() == '\r' || m.root.back() == ' ')) m.root.pop_back();
    size_t p = s.find(" bytes ");
    if (p != std::string::npos) m.bytes = std::strtoull(s.c_str() + p + 7, nullptr, 10);
    p = s.find(" installdir ");
    if (p != std::string::npos) {
        m.installdir = s.substr(p + 12);
        while (!m.installdir.empty() && (m.installdir.back() == '\n' || m.installdir.back() == '\r' || m.installdir.back() == ' ')) m.installdir.pop_back();
    }
    return m;
}

// "dl_<digits><suffix>" -> appid; anything else (dl_x.done, dl_1.done.bak, ...) is not a marker.
inline bool marker_appid(const std::string& name, uint32_t& appid, const std::string& suf = ".done") {
    const std::string pre = "dl_";
    if (name.size() <= pre.size() + suf.size() || name.compare(0, pre.size(), pre) || name.compare(name.size() - suf.size(), suf.size(), suf)) return false;
    std::string digits = name.substr(pre.size(), name.size() - pre.size() - suf.size());
    if (digits.size() > 10) return false;
    for (char c : digits) if (c < '0' || c > '9') return false;
    unsigned long long v = std::strtoull(digits.c_str(), nullptr, 10);
    if (v == 0 || v > 0xFFFFFFFFull) return false;
    appid = (uint32_t)v; return true;
}

// Extra install roots (USB drives) are "<drive>:\\<folder>[\\<folder>...]": ASCII, no spaces, no
// dot-leading/trailing or empty components, no trailing backslash, so the marker line stays
// parseable and the path means one thing to Win32. "" is the default root (LocalState).
inline bool valid_root(const std::string& r) {
    if (r.size() < 4 || r.size() > 120 || !((r[0] >= 'A' && r[0] <= 'Z') || (r[0] >= 'a' && r[0] <= 'z')) || r[1] != ':' || r[2] != '\\') return false;
    size_t start = 3;
    for (size_t i = 3; i <= r.size(); i++) {
        if (i < r.size() && r[i] != '\\') { char c = r[i]; if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-')) return false; continue; }
        if (i == start || r[start] == '.' || r[i - 1] == '.') return false;
        start = i + 1;
    }
    return true;
}
// Folder holding the game: root (or the default root when empty) + one installdir component.
inline std::string join_root(const std::string& defaultRoot, const std::string& root, const std::string& dir) {
    return (root.empty() ? defaultRoot : root) + "\\" + dir;
}
// Identity used to decide whether two installs share a folder: the installdir alone under the
// default root, "<root>\\<installdir>" elsewhere (same name on two drives is not shared).
inline std::string share_key(const std::string& root, const std::string& dir) { return dir.empty() || root.empty() ? dir : root + "\\" + dir; }

// Win32 path normalization drops trailing dots and spaces from a component, so
// "steam." names the same folder as "steam". Compare and protect folders in this form.
inline std::string canonical_dir(std::string d) {
    for (auto& c : d) if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
    while (!d.empty() && (d.back() == '.' || d.back() == ' ')) d.pop_back();
    return d;
}

// The downloader writes installdir as one lower-case [a-z0-9._-] component under
// LocalState. Delete only removes a folder of exactly that shape that Win32 does
// not rewrite: no leading/trailing dot, no "..", no DOS device name (con, nul,
// com1, ...), and never the launcher-owned steam\ (provider settings and saves).
inline bool deletable_installdir(const std::string& d) {
    if (d.empty() || d.size() > 128 || d.front() == '.' || d.back() == '.' || d.find("..") != std::string::npos) return false;
    for (char ch : d) { const unsigned char c = static_cast<unsigned char>(ch); if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-')) return false; }
    std::string base = d.substr(0, d.find('.'));
    static const char* devices[] = {"con", "prn", "aux", "nul", "conin$", "conout$"};
    for (const char* dev : devices) if (base == dev) return false;
    if (base.size() == 4 && (base.compare(0, 3, "com") == 0 || base.compare(0, 3, "lpt") == 0) && base[3] >= '0' && base[3] <= '9') return false;
    return canonical_dir(d) != "steam";
}

// Another installed app on the same folder keeps the files; only this app's marker goes.
// An empty installdir (marker from before 0.5.0.0) names no folder and matches nothing.
inline bool installdir_shared(uint32_t appid, const std::string& dir, const std::vector<std::pair<uint32_t, std::string>>& installs) {
    if (canonical_dir(dir).empty()) return false;
    for (auto& i : installs) if (i.first != appid && !canonical_dir(i.second).empty() && canonical_dir(i.second) == canonical_dir(dir)) return true;
    return false;
}

// What Delete does for one install: remove its folder, or only drop its marker
// because the folder is shared or unknown (files stay on disk).
enum class DeleteKind { folder, shared, unknown_folder };
inline DeleteKind delete_kind(uint32_t appid, const std::string& dir, const std::vector<std::pair<uint32_t, std::string>>& installs) {
    if (canonical_dir(dir).empty()) return DeleteKind::unknown_folder;
    return installdir_shared(appid, dir, installs) ? DeleteKind::shared : DeleteKind::folder;
}

// Library grid filter: all games, or only those with an install marker (original order kept).
template <class Ptr> std::vector<Ptr> shown(const std::vector<Ptr>& all, bool installedOnly, const std::set<uint32_t>& installed) {
    if (!installedOnly) return all;
    std::vector<Ptr> out;
    for (auto& g : all) if (installed.count(g->appid)) out.push_back(g);
    return out;
}

// Item D7: the live search filter — a case-insensitive substring match on the
// game name, in library order. An empty query returns the list unchanged.
inline std::string lower_ascii(std::string s) {
    for (char& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}
template <class Ptr> std::vector<Ptr> search(const std::vector<Ptr>& all, const std::string& query) {
    if (query.empty()) return all;
    const std::string q = lower_ascii(query);
    std::vector<Ptr> out;
    for (auto& g : all) if (lower_ascii(g->name).find(q) != std::string::npos) out.push_back(g);
    return out;
}

// Item D7: the header count. With a query it says how much of the library is
// showing ("12 of 772 games"), so a filtered grid is never mistaken for the
// whole library; without one it is the plain total.
inline std::string count_label(size_t shown_count, size_t total, bool searching) {
    if (searching) return std::to_string(shown_count) + " of " + std::to_string(total) + " games";
    return std::to_string(shown_count) + " games";
}

inline int clamp_selection(int sel, size_t n) { return n == 0 ? 0 : sel < 0 ? 0 : sel >= (int)n ? (int)n - 1 : sel; }

}  // namespace game_library
