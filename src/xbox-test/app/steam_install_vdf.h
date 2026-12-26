// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Registry seeding from a game's Steam install script (issue #553).
//
// Steam games ship a Valve KeyValues file (installscript.vdf, <appid>_install.vdf)
// that lists registry values Steam writes on first launch. Some games read them back
// and refuse to start without them.
//
// Only the "Registry" block is read: "InstallScript" -> "Registry" (or a top level
// "Registry"), one block per key path, with "string" and "dword" blocks inside.
// "Run Process", "Firewall", "HasRunKey" and every other block are ignored: nothing
// here starts a process, opens a port or touches the disk besides reading the file.
//
// Values are written with seed_if_missing semantics, so a value the guest has already
// written is never overwritten. The file is size and nesting bounded, and malformed
// input is rejected whole.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <system_error>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#include "../uwph/host/reg_builtin.h"
#endif

namespace steam_install_vdf {

constexpr std::size_t kMaxFileBytes = std::size_t(1) << 20;  // install scripts are a few KiB
constexpr int kMaxDepth = 32;
constexpr std::size_t kMaxEntries = 4096;

enum class Hive { LocalMachine, CurrentUser };

struct Entry {
    Hive hive = Hive::LocalMachine;
    std::string key;     // UTF-8, backslash separated, below the hive
    std::string name;    // UTF-8
    bool is_dword = false;
    std::string text;    // string value, %INSTALLDIR% already expanded
    std::uint32_t number = 0;
};

struct Node {
    std::string key;
    std::string value;
    bool is_block = false;
    std::vector<Node> children;
};

inline char lower_ascii(char c) { return (c >= 'A' && c <= 'Z') ? char(c + 32) : c; }

inline bool iequals(const std::string& a, const char* b) {
    std::size_t i = 0;
    for (; i < a.size() && b[i]; ++i) if (lower_ascii(a[i]) != lower_ascii(b[i])) return false;
    return i == a.size() && !b[i];
}

inline bool iends_with(const std::string& s, const char* suffix) {
    const std::size_t n = std::char_traits<char>::length(suffix);
    if (s.size() < n) return false;
    for (std::size_t i = 0; i < n; ++i) if (lower_ascii(s[s.size() - n + i]) != lower_ascii(suffix[i])) return false;
    return true;
}

inline void append_utf8(std::string& out, std::uint32_t cp) {
    if (cp < 0x80) out.push_back(char(cp));
    else if (cp < 0x800) { out.push_back(char(0xC0 | (cp >> 6))); out.push_back(char(0x80 | (cp & 0x3F))); }
    else if (cp < 0x10000) { out.push_back(char(0xE0 | (cp >> 12))); out.push_back(char(0x80 | ((cp >> 6) & 0x3F))); out.push_back(char(0x80 | (cp & 0x3F))); }
    else { out.push_back(char(0xF0 | (cp >> 18))); out.push_back(char(0x80 | ((cp >> 12) & 0x3F))); out.push_back(char(0x80 | ((cp >> 6) & 0x3F))); out.push_back(char(0x80 | (cp & 0x3F))); }
}

// Raw file bytes to UTF-8. Accepts UTF-8 (with or without BOM) and UTF-16LE with BOM.
// A UTF-16 file with an odd byte count or a broken surrogate pair is rejected.
inline bool decode_text(const std::string& raw, std::string& out) {
    out.clear();
    if (raw.size() >= 2 && (unsigned char)raw[0] == 0xFF && (unsigned char)raw[1] == 0xFE) {
        if ((raw.size() - 2) % 2) return false;
        for (std::size_t i = 2; i < raw.size(); i += 2) {
            std::uint32_t u = std::uint32_t((unsigned char)raw[i]) | (std::uint32_t((unsigned char)raw[i + 1]) << 8);
            if (u >= 0xD800 && u <= 0xDBFF) {
                if (i + 3 >= raw.size()) return false;
                const std::uint32_t lo = std::uint32_t((unsigned char)raw[i + 2]) | (std::uint32_t((unsigned char)raw[i + 3]) << 8);
                if (lo < 0xDC00 || lo > 0xDFFF) return false;
                u = 0x10000 + ((u - 0xD800) << 10) + (lo - 0xDC00);
                i += 2;
            } else if (u >= 0xDC00 && u <= 0xDFFF) return false;
            append_utf8(out, u);
        }
        return true;
    }
    std::size_t start = (raw.size() >= 3 && (unsigned char)raw[0] == 0xEF && (unsigned char)raw[1] == 0xBB && (unsigned char)raw[2] == 0xBF) ? 3 : 0;
    out.assign(raw, start, std::string::npos);
    return true;
}

namespace detail {

struct Reader {
    const std::string& s;
    std::size_t i = 0;
    explicit Reader(const std::string& text) : s(text) {}

    void skip() {
        for (;;) {
            while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\r' || s[i] == '\n' || s[i] == '\0')) ++i;
            if (i + 1 < s.size() && s[i] == '/' && s[i + 1] == '/') { while (i < s.size() && s[i] != '\n') ++i; continue; }
            return;
        }
    }
    bool at_end() { skip(); return i >= s.size(); }
    bool peek(char c) { skip(); return i < s.size() && s[i] == c; }

    // A quoted string, or a bare run of characters. false on an unterminated quote.
    bool token(std::string& out) {
        skip();
        out.clear();
        if (i >= s.size()) return false;
        if (s[i] == '"') {
            ++i;
            while (i < s.size() && s[i] != '"') {
                char c = s[i++];
                if (c == '\\' && i < s.size()) {
                    const char e = s[i];
                    if (e == '"' || e == '\\') { out.push_back(e); ++i; }
                    else if (e == 'n') { out.push_back('\n'); ++i; }
                    else if (e == 't') { out.push_back('\t'); ++i; }
                    else out.push_back('\\');
                } else out.push_back(c);
            }
            if (i >= s.size()) return false;
            ++i;
            return true;
        }
        if (s[i] == '{' || s[i] == '}') return false;
        while (i < s.size() && s[i] != ' ' && s[i] != '\t' && s[i] != '\r' && s[i] != '\n' && s[i] != '{' && s[i] != '}' && s[i] != '"') out.push_back(s[i++]);
        return !out.empty();
    }
};

// Members of a block, up to its closing brace (or the end of input at depth 0).
inline bool read_block(Reader& r, Node& into, int depth) {
    if (depth > kMaxDepth) return false;
    for (;;) {
        if (r.at_end()) return depth == 0;
        if (r.peek('}')) { if (depth == 0) return false; ++r.i; return true; }
        Node n;
        if (!r.token(n.key)) return false;
        if (r.peek('{')) {
            ++r.i;
            n.is_block = true;
            if (!read_block(r, n, depth + 1)) return false;
        } else if (!r.token(n.value)) return false;
        into.children.push_back(std::move(n));
    }
}

inline const Node* find_block(const Node& parent, const char* name) {
    for (const Node& c : parent.children) if (c.is_block && iequals(c.key, name)) return &c;
    return nullptr;
}

inline std::string expand_installdir(const std::string& value, const std::string& dir) {
    static const char tag[] = "%installdir%";
    constexpr std::size_t n = sizeof tag - 1;
    std::string out;
    for (std::size_t i = 0; i < value.size();) {
        bool hit = i + n <= value.size();
        for (std::size_t k = 0; hit && k < n; ++k) hit = lower_ascii(value[i + k]) == tag[k];
        if (hit) {
            out += dir; i += n;
            // A drive root already ends in a separator: "C:\" + "\data" stays "C:\data".
            if (!dir.empty() && dir.back() == '\\' && i < value.size() && (value[i] == '\\' || value[i] == '/')) ++i;
        } else out.push_back(value[i++]);
    }
    return out;
}

inline std::string normalize_dir(std::string dir) {
    std::replace(dir.begin(), dir.end(), '/', '\\');
    while (dir.size() > 1 && dir.back() == '\\' && !(dir.size() == 3 && dir[1] == ':')) dir.pop_back();  // keep "C:\"
    return dir;
}

inline bool parse_dword(const std::string& text, std::uint32_t& out) {
    // Decimal digits, or 0x/0X and hex digits. No sign, no spaces, "010" is ten.
    std::size_t i = 0;
    unsigned base = 10;
    if (text.size() > 2 && text[0] == '0' && (text[1] == 'x' || text[1] == 'X')) { base = 16; i = 2; }
    if (i >= text.size()) return false;
    unsigned long long v = 0;
    for (; i < text.size(); ++i) {
        const char c = text[i];
        unsigned d;
        if (c >= '0' && c <= '9') d = unsigned(c - '0');
        else if (base == 16 && c >= 'a' && c <= 'f') d = unsigned(c - 'a') + 10;
        else if (base == 16 && c >= 'A' && c <= 'F') d = unsigned(c - 'A') + 10;
        else return false;
        v = v * base + d;
        if (v > 0xFFFFFFFFull) return false;
    }
    out = std::uint32_t(v);
    return true;
}

// "HKEY_LOCAL_MACHINE\Software\X" -> hive + "Software\X".
inline bool split_key(const std::string& path, Hive& hive, std::string& key) {
    const std::size_t cut = path.find('\\');
    const std::string root = path.substr(0, cut);
    if (iequals(root, "HKEY_LOCAL_MACHINE") || iequals(root, "HKLM")) hive = Hive::LocalMachine;
    else if (iequals(root, "HKEY_CURRENT_USER") || iequals(root, "HKCU")) hive = Hive::CurrentUser;
    else return false;
    key = cut == std::string::npos ? std::string() : path.substr(cut + 1);
    while (!key.empty() && key.back() == '\\') key.pop_back();
    while (!key.empty() && key.front() == '\\') key.erase(key.begin());
    return !key.empty();
}

inline bool has_nul(const std::string& s) { return s.find('\0') != std::string::npos; }

inline void collect_registry(const Node& registry, const std::string& dir, std::vector<Entry>& out) {
    for (const Node& keyBlock : registry.children) {
        if (!keyBlock.is_block) continue;
        Hive hive; std::string key;
        if (!split_key(keyBlock.key, hive, key)) continue;
        for (const Node& typed : keyBlock.children) {
            if (!typed.is_block) continue;
            const bool dword = iequals(typed.key, "dword");
            if (!dword && !iequals(typed.key, "string")) continue;
            for (const Node& v : typed.children) {
                if (v.is_block || out.size() >= kMaxEntries) continue;
                if (has_nul(v.key) || has_nul(v.value) || has_nul(key)) continue;
                Entry e;
                e.hive = hive; e.key = key; e.name = iequals(v.key, "(Default)") ? std::string() : v.key; e.is_dword = dword;
                if (dword) { if (!parse_dword(v.value, e.number)) continue; }
                else e.text = expand_installdir(v.value, dir);
                out.push_back(std::move(e));
            }
        }
    }
}

}  // namespace detail

// Registry entries of one install script. false when the text is malformed, too large
// or nested too deep; entries is then left empty. installDir is the Windows path of the
// game's install folder (UTF-8), used for %INSTALLDIR%.
inline bool parse_entries(const std::string& raw, const std::string& installDir, std::vector<Entry>& entries) {
    entries.clear();
    if (raw.size() > kMaxFileBytes) return false;
    std::string text;
    if (!decode_text(raw, text)) return false;
    detail::Reader reader(text);
    Node root;
    if (!detail::read_block(reader, root, 0)) return false;
    const std::string dir = detail::normalize_dir(installDir);
    std::vector<Entry> found;
    for (const Node& top : root.children) {
        if (!top.is_block) continue;
        if (iequals(top.key, "InstallScript")) {
            if (const Node* reg = detail::find_block(top, "Registry")) detail::collect_registry(*reg, dir, found);
        } else if (iequals(top.key, "Registry")) detail::collect_registry(top, dir, found);
    }
    entries = std::move(found);
    return true;
}

// installscript.vdf, *_install.vdf and *_installscript.vdf directly inside the game root, sorted.
inline std::vector<std::filesystem::path> discover(const std::filesystem::path& gameRoot) {
    std::vector<std::filesystem::path> found;
    std::error_code ec;
    std::filesystem::directory_iterator it(gameRoot, ec), end;
    for (; !ec && it != end; it.increment(ec)) {
        std::error_code fileEc;
        if (!it->is_regular_file(fileEc) || fileEc) continue;
        const std::string name = it->path().filename().string();
        if (iequals(name, "installscript.vdf") || iends_with(name, "_install.vdf") || iends_with(name, "_installscript.vdf")) found.push_back(it->path());
    }
    std::sort(found.begin(), found.end());
    return found;
}

// A registry: seed_if_missing(entry) writes the value unless one already exists and
// returns true only when it wrote.
template <class Registry>
inline std::size_t seed_into(Registry& registry, const std::vector<Entry>& entries) {
    std::size_t seeded = 0;
    for (const Entry& e : entries) if (registry.seed_if_missing(e)) ++seeded;
    return seeded;
}

// Entries of every install script in the game root. A file that cannot be read or parsed is skipped.
inline std::vector<Entry> read_game_root(const std::filesystem::path& gameRoot, const std::string& installDir) {
    std::vector<Entry> all;
    for (const auto& file : discover(gameRoot)) {
        std::error_code ec;
        const auto size = std::filesystem::file_size(file, ec);
        if (ec || size > kMaxFileBytes) continue;
        std::ifstream in(file, std::ios::binary);
        std::string raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        std::vector<Entry> part;
        if (parse_entries(raw, installDir, part)) all.insert(all.end(), part.begin(), part.end());
    }
    return all;
}

#ifdef _WIN32
// The guest registry (regb, reg_builtin.h) as a seeding target. Include reg_builtin.h first.
struct RegbRegistry {
    static std::wstring wide(const std::string& s) {
        if (s.empty()) return {};
        const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
        std::wstring w(n > 0 ? n : 0, L'\0');
        if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &w[0], n);
        return w;
    }
    bool seed_if_missing(const Entry& e) {
        HKEY key = nullptr;
        const std::wstring sub = wide(e.key), name = wide(e.name);
        const HKEY root = e.hive == Hive::CurrentUser ? HKEY_CURRENT_USER : HKEY_LOCAL_MACHINE;
        if (regb::RegCreateKeyExW(root, sub.c_str(), 0, nullptr, 0, 0, nullptr, &key, nullptr) != ERROR_SUCCESS) return false;
        DWORD type = 0, size = 0;
        bool wrote = false;
        if (regb::RegQueryValueExW(key, name.c_str(), nullptr, &type, nullptr, &size) == ERROR_FILE_NOT_FOUND) {
            if (e.is_dword) {
                const DWORD v = e.number;
                wrote = regb::RegSetValueExW(key, name.c_str(), 0, REG_DWORD, (const BYTE*)&v, sizeof v) == ERROR_SUCCESS;
            } else {
                const std::wstring v = wide(e.text);
                wrote = regb::RegSetValueExW(key, name.c_str(), 0, REG_SZ, (const BYTE*)v.c_str(), DWORD((v.size() + 1) * sizeof(wchar_t))) == ERROR_SUCCESS;
            }
        }
        regb::RegCloseKey(key);
        return wrote;
    }
};

// Call right after regb::init. gameRoot holds the install scripts and doubles as %INSTALLDIR%.
// Logs only how many values were seeded. Returns that count.
inline std::size_t seed_from_game_root(const std::wstring& gameRoot, void (*log)(const char*)) {
    std::string utf8;
    if (!gameRoot.empty()) {
        const int n = WideCharToMultiByte(CP_UTF8, 0, gameRoot.data(), (int)gameRoot.size(), nullptr, 0, nullptr, nullptr);
        if (n > 0) { utf8.assign(std::size_t(n), '\0'); WideCharToMultiByte(CP_UTF8, 0, gameRoot.data(), (int)gameRoot.size(), &utf8[0], n, nullptr, nullptr); }
    }
    const std::vector<Entry> entries = read_game_root(std::filesystem::path(gameRoot), utf8);
    RegbRegistry registry;
    const std::size_t seeded = seed_into(registry, entries);
    if (log && seeded) {
        char line[64];
        std::snprintf(line, sizeof line, "STEAM install script: seeded %zu registry values", seeded);
        log(line);
    }
    return seeded;
}
#endif

}  // namespace steam_install_vdf
