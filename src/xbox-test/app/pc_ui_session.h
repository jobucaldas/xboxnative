// SPDX-License-Identifier: GPL-3.0-or-later
// Portable interactive PC UI session driving the real launcher screens
// (ui_launcher.h, ui_guide.h, ui_nav.h, ui_canvas.h, ui_font.h, ui_unlocks.h,
// detail_input.h, game_library.h, store_http.h), with zero SDL or Win32 headers
#pragma once

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "detail_input.h"
#include "favorites.h"
#include "game_library.h"
#include "host/redact.h"
#include "launch_picker.h"
#include "launch_target.h"
#include "playable.h"
#include "playtime.h"
#include "steam_wire.h"
#include "storage_roots.h"
#include "store_http.h"
#include "store_size.h"
#include "ui_canvas.h"
#include "ui_font.h"
#include "ui_glyphs.h"
#include "ui_guide.h"
#include "ui_launcher.h"
#include "ui_nav.h"
#include "ui_theme.h"
#include "ui_unlocks.h"

namespace pc_ui {

constexpr int kWidth = ui::theme::width;
constexpr int kHeight = ui::theme::height;

enum class Screen { Library, Detail, Queue, Storage, SignIn };

struct GameEntry {
    uint32_t appid = 0;
    store::StoreKind store = store::StoreKind::Steam;
    std::string store_game_id;
    std::string name;
    std::string name_lower;
    std::string developer;
    std::string genres;
    std::string about;
    std::string install_dir;
    std::string root;
    std::string cover_path;
    std::string hero_path;
    uint64_t size_bytes = 0;
    uint64_t playtime_minutes = 0;
    int64_t last_played_ts = 0;
    std::string last_played_text = "Never";
    std::string last_updated_text = "Not tracked";
    std::string cloud_saves_text = "Synced 10 Nov";
    bool installed = false;
    bool broken = false;
    bool favorite = false;
    bool playable = false;
    bool no_cover = true;
    std::vector<uint32_t> cover_px;
    int cover_w = 0;
    int cover_h = 0;
    std::vector<uint32_t> hero_px;
    int hero_w = 0;
    int hero_h = 0;
    std::vector<launch_target::Choice> launch_options;
    mutable float name_w = 0.0f;
};

struct DriveEntry {
    std::string name;
    std::string root;
    uint64_t total_bytes = 0;
    uint64_t free_bytes = 0;
};

struct DownloadEntry {
    uint32_t appid = 0;
    std::string name;
    float pct = 0.0f;
    float speed_mb_s = 12.4f;
    bool active = false;
    bool paused = false;
};

namespace detail {

// Valid 29x29 QR module runs generated from placeholder URLs with no secrets
static constexpr int kQrSize = 29;
static constexpr ui_launcher::QrRun kQrSteam[] = {
    {0,0,7},{0,8,2},{0,11,1},{0,15,4},{0,22,7},{1,0,1},{1,6,1},{1,9,6},{1,16,1},{1,18,1},{1,20,1},{1,22,1},
    {1,28,1},{2,0,1},{2,2,3},{2,6,1},{2,8,2},{2,11,2},{2,14,7},{2,22,1},{2,24,3},{2,28,1},{3,0,1},{3,2,3},
    {3,6,1},{3,11,1},{3,14,1},{3,17,1},{3,19,1},{3,22,1},{3,24,3},{3,28,1},{4,0,1},{4,2,3},{4,6,1},{4,9,1},
    {4,12,4},{4,18,1},{4,22,1},{4,24,3},{4,28,1},{5,0,1},{5,6,1},{5,8,1},{5,11,1},{5,15,1},{5,17,2},{5,22,1},
    {5,28,1},{6,0,7},{6,8,1},{6,10,1},{6,12,1},{6,14,1},{6,16,1},{6,18,1},{6,20,1},{6,22,7},{7,9,4},{7,14,3},
    {7,18,1},{7,20,1},{8,0,1},{8,2,1},{8,6,2},{8,9,2},{8,12,3},{8,16,1},{8,20,1},{8,23,1},{8,26,1},{8,28,1},
    {9,2,1},{9,4,1},{9,10,1},{9,12,3},{9,18,6},{9,27,2},{10,2,2},{10,5,2},{10,8,1},{10,11,2},{10,15,1},{10,17,3},
    {10,21,2},{10,24,3},{10,28,1},{11,3,3},{11,7,2},{11,10,2},{11,13,1},{11,16,1},{11,23,3},{12,0,1},{12,4,1},{12,6,1},
    {12,11,1},{12,13,1},{12,16,1},{12,19,2},{12,22,2},{12,28,1},{13,2,1},{13,5,1},{13,9,2},{13,15,2},{13,19,2},{13,22,2},
    {13,27,2},{14,4,1},{14,6,4},{14,11,5},{14,17,4},{14,24,1},{14,28,1},{15,0,1},{15,7,1},{15,9,3},{15,14,1},{15,18,3},
    {16,1,1},{16,3,1},{16,5,3},{16,12,5},{16,19,1},{16,22,2},{16,28,1},{17,1,1},{17,4,2},{17,7,1},{17,9,1},{17,11,7},
    {17,19,2},{17,22,2},{17,26,3},{18,0,2},{18,3,4},{18,9,1},{18,12,1},{18,15,1},{18,17,4},{18,22,4},{18,28,1},{19,2,1},
    {19,8,3},{19,12,2},{19,16,1},{19,18,4},{19,24,1},{20,0,4},{20,5,3},{20,9,2},{20,13,1},{20,15,2},{20,20,6},{20,27,1},
    {21,8,1},{21,10,2},{21,15,2},{21,18,1},{21,20,1},{21,24,3},{21,28,1},{22,0,7},{22,8,1},{22,10,1},{22,12,5},{22,18,1},
    {22,20,1},{22,22,1},{22,24,1},{22,28,1},{23,0,1},{23,6,1},{23,10,3},{23,14,1},{23,16,1},{23,19,2},{23,24,1},{23,28,1},
    {24,0,1},{24,2,3},{24,6,1},{24,10,1},{24,12,4},{24,18,8},{24,27,2},{25,0,1},{25,2,3},{25,6,1},{25,10,1},{25,12,6},
    {25,19,1},{25,23,4},{25,28,1},{26,0,1},{26,2,3},{26,6,1},{26,8,1},{26,12,1},{26,15,1},{26,19,1},{26,21,1},{26,24,1},
    {26,27,2},{27,0,1},{27,6,1},{27,9,3},{27,13,3},{27,18,1},{27,20,4},{27,25,1},{28,0,7},{28,8,1},{28,10,1},{28,13,3},
    {28,20,2},{28,24,2},{28,28,1},
};
static constexpr ui_launcher::QrRun kQrEpic[] = {
    {0,0,7},{0,9,1},{0,14,1},{0,18,2},{0,22,7},{1,0,1},{1,6,1},{1,8,1},{1,10,4},{1,17,4},{1,22,1},{1,28,1},
    {2,0,1},{2,2,3},{2,6,1},{2,10,1},{2,12,1},{2,15,1},{2,18,1},{2,20,1},{2,22,1},{2,24,3},{2,28,1},{3,0,1},
    {3,2,3},{3,6,1},{3,10,1},{3,12,2},{3,16,1},{3,22,1},{3,24,3},{3,28,1},{4,0,1},{4,2,3},{4,6,1},{4,8,2},
    {4,13,1},{4,16,4},{4,22,1},{4,24,3},{4,28,1},{5,0,1},{5,6,1},{5,11,2},{5,14,3},{5,18,2},{5,22,1},{5,28,1},
    {6,0,7},{6,8,1},{6,10,1},{6,12,1},{6,14,1},{6,16,1},{6,18,1},{6,20,1},{6,22,7},{7,9,1},{7,12,1},{7,15,1},
    {7,17,4},{8,0,1},{8,2,1},{8,4,1},{8,6,1},{8,9,4},{8,16,2},{8,19,2},{8,24,1},{8,27,1},{9,0,2},{9,3,3},
    {9,7,2},{9,13,1},{9,15,4},{9,20,1},{9,22,1},{9,25,1},{9,28,1},{10,0,1},{10,3,2},{10,6,5},{10,12,1},{10,14,3},
    {10,18,1},{10,22,3},{10,26,3},{11,1,3},{11,7,3},{11,12,3},{11,16,2},{11,19,1},{11,21,1},{11,24,1},{11,27,1},{12,2,5},
    {12,8,3},{12,14,4},{12,20,3},{12,25,1},{12,27,2},{13,1,1},{13,5,1},{13,8,1},{13,12,1},{13,14,2},{13,17,1},{13,20,3},
    {13,25,1},{13,28,1},{14,2,1},{14,5,3},{14,9,5},{14,18,1},{14,20,2},{14,23,3},{14,27,2},{15,0,3},{15,7,4},{15,12,1},
    {15,17,2},{15,20,2},{15,23,1},{15,25,1},{15,27,1},{16,3,6},{16,12,1},{16,16,2},{16,21,2},{16,25,1},{16,27,2},{17,3,2},
    {17,7,2},{17,12,2},{17,16,1},{17,20,3},{17,25,2},{17,28,1},{18,0,1},{18,2,1},{18,6,1},{18,8,1},{18,11,2},{18,14,1},
    {18,18,1},{18,20,3},{18,24,1},{18,27,2},{19,1,1},{19,3,1},{19,5,1},{19,9,2},{19,12,4},{19,17,2},{19,20,1},{19,23,3},
    {19,27,1},{20,0,1},{20,2,1},{20,4,1},{20,6,3},{20,10,2},{20,14,4},{20,19,6},{21,8,1},{21,10,1},{21,12,1},{21,14,1},
    {21,16,5},{21,24,1},{21,26,3},{22,0,7},{22,10,4},{22,16,5},{22,22,1},{22,24,2},{22,27,2},{23,0,1},{23,6,1},{23,10,3},
    {23,15,1},{23,17,1},{23,20,1},{23,24,2},{24,0,1},{24,2,3},{24,6,1},{24,8,2},{24,17,2},{24,20,5},{24,28,1},{25,0,1},
    {25,2,3},{25,6,1},{25,9,1},{25,11,1},{25,16,1},{25,21,1},{25,24,1},{25,26,3},{26,0,1},{26,2,3},{26,6,1},{26,8,3},
    {26,12,2},{26,17,1},{26,23,3},{26,28,1},{27,0,1},{27,6,1},{27,10,2},{27,13,1},{27,15,6},{27,22,1},{27,27,1},{28,0,7},
    {28,8,5},{28,14,1},{28,16,2},{28,19,2},{28,23,2},{28,27,2},
};
static constexpr ui_launcher::QrRun kQrGog[] = {
    {0,0,7},{0,10,1},{0,12,2},{0,16,1},{0,22,7},{1,0,1},{1,6,1},{1,9,2},{1,12,2},{1,18,2},{1,22,1},{1,28,1},
    {2,0,1},{2,2,3},{2,6,1},{2,8,1},{2,10,2},{2,13,6},{2,22,1},{2,24,3},{2,28,1},{3,0,1},{3,2,3},{3,6,1},
    {3,9,2},{3,12,2},{3,15,2},{3,18,2},{3,22,1},{3,24,3},{3,28,1},{4,0,1},{4,2,3},{4,6,1},{4,8,1},{4,11,1},
    {4,13,1},{4,15,1},{4,18,1},{4,22,1},{4,24,3},{4,28,1},{5,0,1},{5,6,1},{5,8,1},{5,11,1},{5,13,2},{5,16,5},
    {5,22,1},{5,28,1},{6,0,7},{6,8,1},{6,10,1},{6,12,1},{6,14,1},{6,16,1},{6,18,1},{6,20,1},{6,22,7},{7,10,4},
    {7,17,1},{8,1,1},{8,4,1},{8,6,1},{8,8,1},{8,10,1},{8,12,1},{8,14,1},{8,17,2},{8,20,2},{8,23,2},{8,26,1},
    {9,4,2},{9,7,2},{9,10,9},{9,22,3},{9,27,2},{10,0,1},{10,2,2},{10,6,1},{10,8,1},{10,10,1},{10,13,1},{10,15,1},
    {10,17,2},{10,20,2},{10,26,1},{10,28,1},{11,1,1},{11,3,1},{11,5,1},{11,11,1},{11,16,3},{11,21,1},{11,23,3},{11,27,2},
    {12,3,1},{12,6,2},{12,11,2},{12,14,1},{12,16,2},{12,19,1},{12,23,1},{12,28,1},{13,2,1},{13,5,1},{13,7,3},{13,11,1},
    {13,14,2},{13,17,1},{13,22,1},{13,24,1},{13,26,1},{13,28,1},{14,0,4},{14,5,2},{14,8,1},{14,10,1},{14,12,2},{14,16,1},
    {14,18,1},{14,20,1},{14,22,1},{14,24,1},{14,28,1},{15,1,1},{15,3,3},{15,8,2},{15,11,3},{15,15,4},{15,20,4},{15,25,1},
    {15,28,1},{16,0,2},{16,3,2},{16,6,2},{16,9,1},{16,11,1},{16,13,1},{16,17,1},{16,19,2},{16,28,1},{17,0,1},{17,3,3},
    {17,7,1},{17,10,3},{17,14,1},{17,18,1},{17,22,3},{17,26,1},{17,28,1},{18,2,2},{18,5,6},{18,12,2},{18,15,1},{18,17,1},
    {18,23,1},{18,26,1},{18,28,1},{19,3,2},{19,8,2},{19,14,1},{19,17,1},{19,24,2},{19,27,2},{20,0,4},{20,6,1},{20,10,2},
    {20,14,1},{20,17,1},{20,19,7},{21,8,2},{21,13,1},{21,15,1},{21,18,3},{21,24,1},{21,26,1},{21,28,1},{22,0,7},{22,9,1},
    {22,12,2},{22,15,1},{22,18,3},{22,22,1},{22,24,1},{22,28,1},{23,0,1},{23,6,1},{23,9,2},{23,12,1},{23,14,2},{23,17,4},
    {23,24,2},{23,27,1},{24,0,1},{24,2,3},{24,6,1},{24,8,1},{24,10,3},{24,17,1},{24,19,6},{24,27,2},{25,0,1},{25,2,3},
    {25,6,1},{25,9,1},{25,11,2},{25,14,5},{25,23,1},{25,25,2},{25,28,1},{26,0,1},{26,2,3},{26,6,1},{26,11,2},{26,15,1},
    {26,17,5},{26,25,1},{26,27,2},{27,0,1},{27,6,1},{27,8,1},{27,10,3},{27,17,1},{27,19,2},{27,23,1},{27,25,1},{27,27,2},
    {28,0,7},{28,10,1},{28,12,1},{28,14,2},{28,17,1},{28,20,3},{28,24,2},{28,27,1},
};
static constexpr ui_launcher::QrRun kQrAmazon[] = {
    {0,0,7},{0,8,2},{0,11,1},{0,13,2},{0,16,1},{0,18,1},{0,22,7},{1,0,1},{1,6,1},{1,9,2},{1,12,4},{1,19,1},
    {1,22,1},{1,28,1},{2,0,1},{2,2,3},{2,6,1},{2,9,1},{2,11,1},{2,14,1},{2,17,1},{2,22,1},{2,24,3},{2,28,1},
    {3,0,1},{3,2,3},{3,6,1},{3,8,3},{3,16,1},{3,19,1},{3,22,1},{3,24,3},{3,28,1},{4,0,1},{4,2,3},{4,6,1},
    {4,8,1},{4,11,2},{4,17,2},{4,22,1},{4,24,3},{4,28,1},{5,0,1},{5,6,1},{5,8,2},{5,11,1},{5,17,1},{5,19,2},
    {5,22,1},{5,28,1},{6,0,7},{6,8,1},{6,10,1},{6,12,1},{6,14,1},{6,16,1},{6,18,1},{6,20,1},{6,22,7},{7,8,1},
    {7,13,1},{7,17,2},{7,20,1},{8,0,1},{8,4,1},{8,6,4},{8,11,1},{8,13,1},{8,15,1},{8,17,1},{8,20,6},{8,28,1},
    {9,0,1},{9,2,1},{9,4,2},{9,9,1},{9,13,4},{9,21,8},{10,1,1},{10,5,6},{10,15,1},{10,17,1},{10,20,3},{10,28,1},
    {11,0,4},{11,9,1},{11,11,2},{11,14,1},{11,17,1},{11,21,2},{11,24,2},{11,27,2},{12,0,1},{12,3,1},{12,6,4},{12,11,1},
    {12,13,3},{12,17,1},{12,19,3},{12,27,1},{13,0,1},{13,2,3},{13,7,2},{13,10,2},{13,15,2},{13,18,1},{13,22,7},{14,1,3},
    {14,5,3},{14,11,7},{14,25,2},{14,28,1},{15,2,1},{15,4,2},{15,7,2},{15,12,2},{15,16,8},{15,27,2},{16,2,2},{16,5,3},
    {16,9,1},{16,11,1},{16,13,1},{16,15,3},{16,19,1},{16,21,1},{16,27,1},{17,0,2},{17,3,2},{17,9,1},{17,11,8},{17,22,4},
    {17,27,2},{18,2,2},{18,5,3},{18,10,3},{18,15,1},{18,17,1},{18,22,2},{18,26,1},{18,28,1},{19,3,2},{19,11,1},{19,14,7},
    {19,22,3},{19,27,2},{20,0,2},{20,4,1},{20,6,2},{20,10,1},{20,13,2},{20,17,1},{20,20,6},{20,28,1},{21,8,2},{21,11,2},
    {21,15,2},{21,19,2},{21,24,1},{21,28,1},{22,0,7},{22,8,1},{22,10,2},{22,13,3},{22,19,2},{22,22,1},{22,24,3},{22,28,1},
    {23,0,1},{23,6,1},{23,10,1},{23,13,1},{23,15,1},{23,17,1},{23,19,2},{23,24,1},{24,0,1},{24,2,3},{24,6,1},{24,8,6},
    {24,15,1},{24,17,9},{25,0,1},{25,2,3},{25,6,1},{25,9,1},{25,12,7},{25,20,1},{25,23,1},{25,28,1},{26,0,1},{26,2,3},
    {26,6,1},{26,10,2},{26,13,3},{26,18,1},{26,20,2},{26,25,4},{27,0,1},{27,6,1},{27,9,3},{27,13,6},{27,20,1},{27,25,1},
    {27,27,2},{28,0,7},{28,8,1},{28,10,1},{28,12,3},{28,17,1},{28,20,1},{28,22,4},{28,27,1},
};

inline bool iequals(const std::string& a, const std::string& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i])))
            return false;
    return true;
}

inline const Vdf* vdf_get_ci(const Vdf& v, const char* key) {
    for (size_t i = 0; i < v.keys.size(); ++i)
        if (iequals(v.keys[i], key)) return &v.kids[i];
    return nullptr;
}

inline std::string vdf_str_ci(const Vdf& v, const char* key, const std::string& def = "") {
    const Vdf* c = vdf_get_ci(v, key);
    return (c && !c->obj) ? c->val : def;
}

inline bool is_digits(const std::string& s) {
    if (s.empty()) return false;
    for (unsigned char c : s)
        if (!std::isdigit(c)) return false;
    return true;
}

inline bool parse_u64(const std::string& s, uint64_t& out) {
    if (!is_digits(s)) return false;
    errno = 0;
    char* end = nullptr;
    unsigned long long v = std::strtoull(s.c_str(), &end, 10);
    if (errno == ERANGE || !end || *end) return false;
    out = static_cast<uint64_t>(v);
    return true;
}

inline bool parse_u32(const std::string& s, uint32_t& out) {
    uint64_t v = 0;
    if (!parse_u64(s, v) || v == 0 || v > 0xFFFFFFFFull) return false;
    out = static_cast<uint32_t>(v);
    return true;
}

inline bool has_move_space(uint64_t free_bytes, uint64_t game_bytes) {
    constexpr uint64_t kHeadroom = 1024ull << 20;
    if (game_bytes > (std::numeric_limits<uint64_t>::max)() - kHeadroom) return false;
    return free_bytes >= game_bytes + kHeadroom;
}

inline uint32_t crc32_compute(const uint8_t* p, size_t n) {
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; ++i) {
        c ^= p[i];
        for (int k = 0; k < 8; ++k) c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
    }
    return c ^ 0xFFFFFFFFu;
}

inline void put32be(std::vector<uint8_t>& v, uint32_t x) {
    v.push_back(uint8_t(x >> 24));
    v.push_back(uint8_t(x >> 16));
    v.push_back(uint8_t(x >> 8));
    v.push_back(uint8_t(x));
}

inline void png_chunk(std::vector<uint8_t>& out, const char* type, const std::vector<uint8_t>& data) {
    put32be(out, uint32_t(data.size()));
    std::vector<uint8_t> body(type, type + 4);
    body.insert(body.end(), data.begin(), data.end());
    out.insert(out.end(), body.begin(), body.end());
    put32be(out, crc32_compute(body.data(), body.size()));
}

inline std::string find_existing_file(const std::vector<std::filesystem::path>& candidates) {
    std::error_code ec;
    for (const auto& p : candidates) {
        if (std::filesystem::is_regular_file(p, ec)) return p.string();
    }
    return std::string();
}

}  // namespace detail

inline bool read_file_bytes(const std::string& path, std::vector<uint8_t>& out) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in) return false;
    const std::streamsize sz = in.tellg();
    if (sz <= 0) return false;
    out.resize(static_cast<size_t>(sz));
    in.seekg(0, std::ios::beg);
    return static_cast<bool>(in.read(reinterpret_cast<char*>(out.data()), sz));
}

inline bool read_file_text(const std::string& path, std::string& out) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    out.assign((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return true;
}

// Writes an ARGB32 (0xAARRGGBB) framebuffer as a valid RGBA stored-deflate PNG
inline bool write_png(const std::string& path, const uint32_t* px, int w, int h) {
    if (!px || w <= 0 || h <= 0) return false;
    std::vector<uint8_t> raw;
    raw.reserve(static_cast<size_t>(w) * static_cast<size_t>(h) * 4 + static_cast<size_t>(h));
    for (int y = 0; y < h; ++y) {
        raw.push_back(0);
        for (int x = 0; x < w; ++x) {
            const uint32_t p = px[static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)];
            raw.push_back(uint8_t(p >> 16));
            raw.push_back(uint8_t(p >> 8));
            raw.push_back(uint8_t(p));
            raw.push_back(uint8_t(p >> 24));
        }
    }
    std::vector<uint8_t> z{0x78, 0x01};
    size_t pos = 0;
    while (pos < raw.size()) {
        const size_t n = std::min<size_t>(65535, raw.size() - pos);
        const bool last = (pos + n == raw.size());
        z.push_back(last ? 1 : 0);
        z.push_back(uint8_t(n));
        z.push_back(uint8_t(n >> 8));
        const uint16_t inv = uint16_t(~n);
        z.push_back(uint8_t(inv));
        z.push_back(uint8_t(inv >> 8));
        z.insert(z.end(), raw.begin() + static_cast<std::ptrdiff_t>(pos),
                 raw.begin() + static_cast<std::ptrdiff_t>(pos + n));
        pos += n;
    }
    uint32_t a = 1, b = 0;
    for (uint8_t v : raw) {
        a = (a + v) % 65521u;
        b = (b + a) % 65521u;
    }
    detail::put32be(z, (b << 16) | a);

    std::vector<uint8_t> out{0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    std::vector<uint8_t> ihdr;
    detail::put32be(ihdr, uint32_t(w));
    detail::put32be(ihdr, uint32_t(h));
    ihdr.insert(ihdr.end(), {8, 6, 0, 0, 0});
    detail::png_chunk(out, "IHDR", ihdr);
    detail::png_chunk(out, "IDAT", z);
    detail::png_chunk(out, "IEND", {});

    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if (!f) return false;
    f.write(reinterpret_cast<const char*>(out.data()), static_cast<std::streamsize>(out.size()));
    return static_cast<bool>(f);
}

// Finds the first existing local Steam root directory without reading any account files
inline std::string find_default_steam_root() {
    namespace fs = std::filesystem;
    std::vector<fs::path> candidates;
    if (const char* xdg = std::getenv("XDG_DATA_HOME"); xdg && *xdg) {
        candidates.push_back(fs::path(xdg) / "Steam");
    }
    if (const char* home = std::getenv("HOME"); home && *home) {
        candidates.push_back(fs::path(home) / ".local" / "share" / "Steam");
        candidates.push_back(fs::path(home) / ".steam" / "steam");
        candidates.push_back(fs::path(home) / ".steam" / "debian-installation");
    }
    std::error_code ec;
    for (const auto& c : candidates) {
        if (fs::is_directory(c / "steamapps", ec) || fs::is_directory(c / "SteamApps", ec)) {
            return c.string();
        }
    }
    return std::string();
}

class Session {
public:
    Session() {
        init_guide_achievements();
        load_demo_catalog();
    }
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;

    // Loads Regular, Semibold, and Bold Selawik TTF fonts from `assets_dir`
    bool load_fonts(const std::string& assets_dir) {
        if (!read_file_bytes(assets_dir + "/selawk.ttf", reg_ttf_) ||
            !read_file_bytes(assets_dir + "/selawksb.ttf", semi_ttf_) ||
            !read_file_bytes(assets_dir + "/selawkb.ttf", bold_ttf_)) {
            return false;
        }
        font_.clear_cache();
        const bool ok = font_.load(ui::Face::Regular, reg_ttf_.data(), reg_ttf_.size()) &&
                        font_.load(ui::Face::Semibold, semi_ttf_.data(), semi_ttf_.size()) &&
                        font_.load(ui::Face::Bold, bold_ttf_.data(), bold_ttf_.size());
        if (ok) {
            for (auto& g : games_) g.name_w = 0.0f;
        }
        return ok && font_.ready();
    }

    bool font_ready() const { return font_.ready(); }

    // Populates the session with the built-in multi-store demo catalog
    void load_demo_catalog() {
        reset_ui_state();
        steam_local_mode_ = false;
        persona_ = "Player One";
        persona_source_ = "Local";
        for (bool& s : store_signed_in_) s = true;
        store_signed_in_[static_cast<size_t>(store::StoreKind::Amazon)] = false;

        games_.clear();
        struct Spec {
            uint32_t appid;
            store::StoreKind store;
            const char* name;
            const char* dev;
            const char* genres;
            const char* about;
            bool installed;
            bool favorite;
            uint64_t size_gb_tenths;
            uint64_t play_min;
            int64_t last_ts;
            const char* last_text;
        };
        static const Spec kSpecs[] = {
            {3405340, store::StoreKind::Steam, "Megabonk", "Vedinad", "Action, Roguelite",
             "Fast, chaotic 3D roguelite. Pick a character, survive the waves, and build an absurd loadout.",
             true, true, 482, 1574, 1794225600, "2 days ago"},
            {1145360, store::StoreKind::Steam, "Hades", "Supergiant Games", "Action, Roguelike",
             "Defy the god of the dead as you hack and slash out of the Underworld.",
             true, true, 147, 2410, 1794300000, "Yesterday"},
            {504230, store::StoreKind::Steam, "Celeste", "Maddy Makes Games", "Platformer, Indie",
             "Help Madeline survive her inner demons on her journey to the top of Celeste Mountain.",
             true, false, 19, 491, 1793800000, "6 days ago"},
            {1259790, store::StoreKind::Steam, "Puyo Puyo Tetris 2", "Sonic Team", "Puzzle, Arcade",
             "Two puzzle legends collide in fast-paced head-to-head and co-op modes.",
             false, false, 45, 95, 1792000000, "Last month"},
            {367520, store::StoreKind::Steam, "Hollow Knight", "Team Cherry", "Metroidvania, Action",
             "Forge your own path through a vast ruined kingdom of insects and heroes.",
             false, true, 92, 1820, 1794000000, "4 days ago"},
            {413150, store::StoreKind::Steam, "Stardew Valley", "ConcernedApe", "Simulation, RPG",
             "Turn your overgrown field into a lively farm, raise animals, and explore the valley.",
             false, false, 6, 320, 1791000000, "Last month"},
            {105600, store::StoreKind::Steam, "Terraria", "Re-Logic", "Sandbox, Adventure",
             "Dig, fight, explore, build in a procedurally generated 2D sandbox world.",
             false, false, 7, 840, 1790500000, "2 months ago"},
            {588650, store::StoreKind::Steam, "Dead Cells", "Motion Twin", "Roguelite, Action",
             "Explore a sprawling, ever-changing castle in roguevania combat.",
             false, false, 24, 610, 1793500000, "1 week ago"},
            {268910, store::StoreKind::Steam, "Cuphead", "Studio MDHR", "Run and Gun, Indie",
             "Classic run and gun action game heavily focused on boss battles and hand-drawn animation.",
             true, false, 53, 215, 1793000000, "2 weeks ago"},
            {264710, store::StoreKind::Steam, "Subnautica", "Unknown Worlds", "Survival, Open World",
             "Descend into the depths of an alien underwater world filled with wonder and peril.",
             false, false, 204, 0, 0, "Never"},
            {620, store::StoreKind::Steam, "Portal 2", "Valve", "Puzzle, First-Person",
             "Solve mind-bending physics puzzles with portals across Aperture Science.",
             false, false, 121, 510, 1790000000, "2 months ago"},
            {2379780, store::StoreKind::Steam, "Balatro", "LocalThunk", "Deckbuilder, Roguelike",
             "Combine valid poker hands with unique Joker cards in a hypnotic roguelike deckbuilder.",
             false, true, 2, 1140, 1794250000, "Yesterday"},
            {1092790, store::StoreKind::Steam, "Inscryption", "Daniel Mullins", "Card Battler, Mystery",
             "An inky black card-based odyssey blending deckbuilding, escape-room puzzles, and horror.",
             false, false, 35, 190, 1789000000, "3 months ago"},
            {632360, store::StoreKind::Steam, "Risk of Rain 2", "Hopoo Games", "Roguelike, Third-Person",
             "Escape a chaotic alien planet by fighting through hordes of frenzied monsters.",
             false, false, 41, 0, 0, "Never"},
            {460950, store::StoreKind::Steam, "Katana ZERO", "Askiisoft", "Action, Noir",
             "Stylish neo-noir action-platformer featuring breakneck action and instant-death combat.",
             false, false, 5, 145, 1788000000, "3 months ago"},
            {753640, store::StoreKind::Steam, "Outer Wilds", "Mobius Digital", "Exploration, Mystery",
             "An open world mystery about a solar system trapped in an endless time loop.",
             false, false, 108, 430, 1791500000, "1 month ago"},
            {0, store::StoreKind::Epic, "Alan Wake 2", "Remedy Entertainment", "Survival Horror",
             "A string of ritualistic murders threatens Bright Falls.",
             false, false, 860, 0, 0, "Never"},
            {0, store::StoreKind::Epic, "Control Ultimate Edition", "Remedy Entertainment", "Action, Adventure",
             "Wield supernatural abilities and transformable weaponry inside the Oldest House.",
             false, false, 420, 0, 0, "Never"},
            {0, store::StoreKind::Gog, "Cyberpunk 2077", "CD PROJEKT RED", "Open World, RPG",
             "An open-world action-adventure RPG set in the megalopolis of Night City.",
             false, false, 700, 0, 0, "Never"},
            {0, store::StoreKind::Gog, "Disco Elysium", "ZA/UM", "RPG, Detective",
             "A groundbreaking role playing game where you are a detective in a sprawling city.",
             false, false, 94, 0, 0, "Never"},
            {0, store::StoreKind::Amazon, "Tomb Raider", "Crystal Dynamics", "Action, Adventure",
             "Explore the intense origin story of Lara Croft on a forgotten island.",
             false, false, 120, 0, 0, "Never"},
        };

        uint64_t next_store_id = 1000;
        for (const auto& sp : kSpecs) {
            GameEntry g;
            g.appid = sp.appid;
            g.store = sp.store;
            if (sp.store != store::StoreKind::Steam) {
                g.store_game_id = std::string(store::store_id(sp.store)) + "-" + std::to_string(next_store_id++);
            }
            g.name = sp.name;
            g.name_lower = game_library::lower_ascii(g.name);
            g.developer = sp.dev;
            g.genres = sp.genres;
            g.about = sp.about;
            g.installed = sp.installed;
            g.favorite = sp.favorite;
            g.playable = playable::is_builtin(sp.appid);
            g.size_bytes = sp.size_gb_tenths * (1073741824ull / 10ull);
            g.playtime_minutes = sp.play_min;
            g.last_played_ts = sp.last_ts;
            g.last_played_text = sp.last_text;
            g.install_dir = sp.installed ? g.name_lower : std::string();
            g.root = (sp.appid == 268910) ? "E:\\Games" : "";
            g.no_cover = g.cover_px.empty();
            if (sp.appid == 1145360) {
                launch_target::Choice c1;
                c1.entry.executable = "x64\\Hades.exe";
                c1.entry.description = "Play Hades (64-bit DirectX)";
                c1.arch = launch_target::arch64;
                c1.label = c1.entry.description;
                c1.selectable = true;
                launch_target::Choice c2;
                c2.entry.executable = "x86\\Hades.exe";
                c2.entry.description = "Play Hades (32-bit x86)";
                c2.arch = launch_target::arch32;
                c2.label = c2.entry.description;
                c2.selectable = true;
                g.launch_options = {c1, c2};
            }
            games_.push_back(std::move(g));
        }

        drives_.clear();
        drives_.push_back({"Internal", "", 476ull << 30, 4126ull * (1073741824ull / 10ull)});
        drives_.push_back({"Drive E:", "E:\\Games", 931ull << 30, 620ull << 30});
        target_drive_ = 0;

        active_dl_ = {367520, "Hollow Knight", 0.62f, 12.4f, true, false};
        queued_dls_ = {{2379780, "Balatro", 0.0f, 0.0f, false, false}};
    }

    // Safe read-only loader for local Steam library folders and manifests
    // Reads only steamapps/libraryfolders.vdf, steamapps/appmanifest_*.acf, and
    // optional cover paths under appcache/librarycache; skips account files
    // (loginusers.vdf, config.vdf, steam_session.bin) and retains zero SteamIDs
    bool load_steam_library(const std::string& steam_root, std::string* error_out = nullptr) {
        namespace fs = std::filesystem;
        std::error_code ec;
        if (steam_root.empty() || !fs::is_directory(steam_root, ec)) {
            if (error_out) *error_out = "Steam root directory not found";
            return false;
        }
        const fs::path root_path(steam_root);
        auto find_steamapps = [&](const fs::path& base) -> fs::path {
            if (fs::is_directory(base / "steamapps", ec)) return base / "steamapps";
            if (fs::is_directory(base / "SteamApps", ec)) return base / "SteamApps";
            return {};
        };

        std::vector<fs::path> library_roots;
        std::set<std::string> seen_roots;
        auto add_root = [&](const fs::path& p) {
            if (p.empty() || find_steamapps(p).empty()) return;
            fs::path canon = fs::weakly_canonical(p, ec);
            std::string key = (ec ? p.lexically_normal() : canon).string();
            if (seen_roots.insert(key).second) library_roots.push_back(p);
        };

        // Parse libraryfolders.vdf (both nested and legacy flat shapes) if present
        const fs::path primary_apps = find_steamapps(root_path);
        if (!primary_apps.empty()) {
            std::string vdf_text;
            fs::path vdf_path = primary_apps / "libraryfolders.vdf";
            if (!fs::is_regular_file(vdf_path, ec)) vdf_path = primary_apps / "LibraryFolders.vdf";
            if (fs::is_regular_file(vdf_path, ec) && read_file_text(vdf_path.string(), vdf_text)) {
                Vdf root;
                if (vdf_parse(vdf_text, root)) {
                    const Vdf* lf = detail::vdf_get_ci(root, "libraryfolders");
                    if (!lf) lf = &root;
                    for (size_t i = 0; i < lf->keys.size(); ++i) {
                        const Vdf& entry = lf->kids[i];
                        if (entry.obj) {
                            std::string p = detail::vdf_str_ci(entry, "path");
                            if (!p.empty()) add_root(fs::path(p));
                        } else if (detail::is_digits(lf->keys[i]) && !entry.val.empty()) {
                            add_root(fs::path(entry.val));
                        }
                    }
                }
            }
        }
        add_root(root_path);
        if (library_roots.empty()) {
            if (error_out) *error_out = "No steamapps directory found under Steam root";
            return false;
        }

        const fs::path cache_dir = fs::is_directory(root_path / "appcache" / "librarycache", ec)
                                       ? (root_path / "appcache" / "librarycache")
                                       : fs::path();

        std::vector<GameEntry> loaded_games;
        std::map<uint32_t, size_t> by_appid;
        std::vector<DriveEntry> loaded_drives;

        for (size_t di = 0; di < library_roots.size(); ++di) {
            const fs::path& lib = library_roots[di];
            DriveEntry drv;
            drv.name = di == 0 ? "Internal Steam" : ("Steam Library " + std::to_string(di + 1));
            drv.root = redact::steam_ids(lib.string());
            const fs::space_info sp = fs::space(lib, ec);
            if (!ec && sp.capacity > 0) {
                drv.total_bytes = sp.capacity;
                drv.free_bytes = sp.available;
            } else {
                drv.total_bytes = 500ull << 30;
                drv.free_bytes = 250ull << 30;
            }
            loaded_drives.push_back(std::move(drv));

            const fs::path apps_dir = find_steamapps(lib);
            for (fs::directory_iterator it(apps_dir, ec), end; !ec && it != end; it.increment(ec)) {
                std::error_code entry_ec;
                if (!it->is_regular_file(entry_ec) || entry_ec) continue;
                const std::string fname = it->path().filename().string();
                if (fname.rfind("appmanifest_", 0) != 0 || fname.size() <= 16 ||
                    fname.compare(fname.size() - 4, 4, ".acf") != 0) {
                    continue;
                }
                std::string acf_text;
                if (!read_file_text(it->path().string(), acf_text)) continue;
                Vdf root;
                if (!vdf_parse(acf_text, root)) continue;
                const Vdf* app = detail::vdf_get_ci(root, "AppState");
                if (!app) app = &root;

                uint32_t appid = 0;
                if (!detail::parse_u32(detail::vdf_str_ci(*app, "appid"), appid)) continue;
                std::string name = redact::steam_ids(detail::vdf_str_ci(*app, "name"));
                if (name.empty()) name = "App " + std::to_string(appid);

                uint64_t state_flags = 4;
                const std::string sf_str = detail::vdf_str_ci(*app, "StateFlags");
                if (!sf_str.empty()) detail::parse_u64(sf_str, state_flags);

                uint64_t size_bytes = 0;
                const std::string sz_str = detail::vdf_str_ci(*app, "SizeOnDisk");
                if (!sz_str.empty()) detail::parse_u64(sz_str, size_bytes);

                std::string install_dir = redact::steam_ids(detail::vdf_str_ci(*app, "installdir"));

                uint64_t last_upd = 0;
                const std::string upd_str = detail::vdf_str_ci(*app, "LastUpdated");
                detail::parse_u64(upd_str, last_upd);

                GameEntry g;
                g.appid = appid;
                g.store = store::StoreKind::Steam;
                g.name = std::move(name);
                g.name_lower = game_library::lower_ascii(g.name);
                g.developer = "Steam";
                g.genres = "Local Steam Library";
                g.about = "Installed or staged in a local Steam library folder.";
                g.install_dir = std::move(install_dir);
                g.root = redact::steam_ids(lib.string());
                g.installed = (state_flags & 4u) != 0;
                g.size_bytes = size_bytes;
                g.playable = playable::is_builtin(appid);
                g.last_updated_text = last_upd > 0 ? ui_guide::format_date(static_cast<long long>(last_upd)) : "Tracked";
                g.cloud_saves_text = "Local only";

                if (!cache_dir.empty()) {
                    const std::string id_s = std::to_string(appid);
                    g.cover_path = detail::find_existing_file({
                        cache_dir / (id_s + "_library_600x900.png"),
                        cache_dir / (id_s + "_library_600x900.jpg"),
                        cache_dir / id_s / "library_600x900.png",
                        cache_dir / id_s / "library_600x900.jpg",
                        cache_dir / (id_s + "_header.png"),
                        cache_dir / (id_s + "_header.jpg"),
                    });
                    g.hero_path = detail::find_existing_file({
                        cache_dir / (id_s + "_library_hero.png"),
                        cache_dir / (id_s + "_library_hero.jpg"),
                        cache_dir / id_s / "library_hero.png",
                        cache_dir / id_s / "library_hero.jpg",
                    });
                }
                g.no_cover = g.cover_px.empty();

                auto found = by_appid.find(appid);
                if (found == by_appid.end()) {
                    by_appid[appid] = loaded_games.size();
                    loaded_games.push_back(std::move(g));
                } else if (g.installed && !loaded_games[found->second].installed) {
                    loaded_games[found->second] = std::move(g);
                }
            }
        }

        reset_ui_state();
        steam_local_mode_ = true;
        persona_ = "Local Steam";
        persona_source_ = "Read-only";
        store_signed_in_[0] = true;
        store_signed_in_[1] = false;
        store_signed_in_[2] = false;
        store_signed_in_[3] = false;
        games_ = std::move(loaded_games);
        drives_ = std::move(loaded_drives);
        target_drive_ = 0;
        active_dl_ = {};
        queued_dls_.clear();
        return true;
    }

    // Splits a comma/whitespace-separated script into actions, honoring quotes
    static std::vector<std::string> parse_script(const std::string& script) {
        std::vector<std::string> out;
        size_t i = 0;
        const size_t n = script.size();
        auto is_sep = [](unsigned char c) { return c == ',' || c == ';' || std::isspace(c) != 0; };
        while (i < n) {
            while (i < n && is_sep(static_cast<unsigned char>(script[i]))) ++i;
            if (i >= n) break;
            std::string tok;
            char quote = 0;
            while (i < n) {
                const char c = script[i];
                if (quote) {
                    if (c == quote) {
                        quote = 0;
                        ++i;
                    } else {
                        tok += c;
                        ++i;
                    }
                } else if (c == '"' || c == '\'') {
                    quote = c;
                    ++i;
                } else if (is_sep(static_cast<unsigned char>(c))) {
                    break;
                } else {
                    tok += c;
                    ++i;
                }
            }
            if (!tok.empty()) out.push_back(std::move(tok));
        }
        return out;
    }

    bool run_script(const std::string& script) {
        bool all_ok = true;
        for (const std::string& step : parse_script(script)) {
            if (!dispatch(step)) all_ok = false;
        }
        return all_ok;
    }

    // Executes one abstract action (up, down, left, right, a, b, x, y, lb, rb,
    // l3, menu, view, guide/g, text:<str>, backspace, quit)
    bool dispatch(const std::string& raw_action) {
        if (raw_action.empty()) return false;
        if (raw_action.rfind("text:", 0) == 0) {
            return handle_text_input(raw_action.substr(5));
        }
        const std::string act = game_library::lower_ascii(raw_action);
        if (act == "quit") {
            quit_requested_ = true;
            return true;
        }
        if (act == "guide" || act == "g") {
            toggle_guide();
            return true;
        }
        if (act == "toast") {
            push_toast("First Steps");
            return true;
        }
        if (act.rfind("toast:", 0) == 0) {
            push_toast(raw_action.substr(6));
            return true;
        }
        if (guide_open_) {
            return handle_guide_action(act);
        }
        if (act == "view") {
            return true;
        }
        switch (screen_) {
        case Screen::Library: return handle_library_action(act);
        case Screen::Detail: return handle_detail_action(act);
        case Screen::Queue: return handle_queue_action(act);
        case Screen::Storage: return handle_storage_action(act);
        case Screen::SignIn: return handle_signin_action(act);
        }
        return false;
    }

    void tick(double dt_seconds) {
        if (dt_seconds <= 0.0) return;
        time_s_ += dt_seconds;
        detail_dl_since_start_ += dt_seconds;
        if (!active_toast_.title.empty() && ui_guide::toast_expired(active_toast_, time_s_, 5.0)) {
            active_toast_ = {};
        }
        if (guide_model_.fpsOn) {
            const float frame_ms = static_cast<float>(std::min(50.0, dt_seconds * 1000.0));
            fps_history_[fps_hist_head_ % fps_history_.size()] = frame_ms;
            ++fps_hist_head_;
            fps_value_ = dt_seconds > 0.001 ? static_cast<float>(1.0 / dt_seconds) : 60.0f;
        }
        if (active_dl_.active && !active_dl_.paused) {
            active_dl_.pct += static_cast<float>(dt_seconds * 0.05);
            if (active_dl_.pct >= 1.0f) {
                complete_active_download();
            }
        }
        if (move_sheet_open_) {
            move_pct_ = std::min(100, move_pct_ + std::max(1, int(dt_seconds * 30.0)));
            if (move_pct_ >= 100 && move_game_idx_ >= 0 && move_game_idx_ < int(games_.size()) &&
                move_dst_drive_ >= 0 && move_dst_drive_ < int(drives_.size())) {
                games_[size_t(move_game_idx_)].root = drives_[size_t(move_dst_drive_)].root;
                move_sheet_open_ = false;
            }
        }
    }

    void push_toast(const std::string& title) {
        if (title.empty()) return;
        active_toast_ = ui_guide::Toast{title, nullptr, 0, 0, time_s_ > 0.0 ? time_s_ : 1.0};
    }

    bool render(std::vector<uint32_t>& fb) {
        fb.resize(size_t(kWidth) * size_t(kHeight));
        return render(fb.data(), kWidth, kHeight, kWidth);
    }

    bool render(uint32_t* fb, int w, int h, int stride) {
        if (!fb || w != kWidth || h != kHeight || stride < kWidth) return false;
        ui::Canvas c(fb, w, h, stride);
        c.fill(ui::theme::page);

        if (launch_banner_open_) {
            render_launch_banner(c);
        } else {
            switch (screen_) {
            case Screen::Library: render_library(c); break;
            case Screen::Detail: render_detail(c); break;
            case Screen::Queue: render_queue(c); break;
            case Screen::Storage: render_storage(c); break;
            case Screen::SignIn: render_signin(c); break;
            }
        }

        if (guide_open_) {
            render_guide_overlay(c, fb, stride);
        }
        if (guide_model_.fpsOn) {
            render_fps_overlay(fb, stride);
        }
        if (!active_toast_.title.empty()) {
            ui_guide::draw_toast(c, font_, active_toast_);
        }
        return true;
    }

    // ---- read-only state accessors
    Screen screen() const { return screen_; }
    int view() const { return view_; }
    ui_nav::Focus focus() const { return focus_; }
    int sidebar_index() const { return sidebar_; }
    int grid_sel() const { return grid_sel_; }
    int grid_top() const { return grid_top_; }
    int header_focus() const { return hdr_focus_; }
    bool sort_open() const { return sort_open_; }
    int sort_mode() const { return sort_mode_; }
    bool filters_open() const { return filters_open_; }
    bool filter_playable() const { return filter_playable_; }
    bool filter_favorites() const { return filter_favorites_; }
    bool search_open() const { return search_open_; }
    const std::string& search_query() const { return search_.query; }
    bool accounts_open() const { return accounts_open_; }
    int accounts_sel() const { return accounts_sel_; }
    bool logout_confirm_open() const { return logout_confirm_open_; }
    bool logout_yes() const { return logout_yes_; }
    bool options_open() const { return options_open_; }
    int options_sel() const { return options_sel_; }
    bool picker_open() const { return picker_.open; }
    int picker_sel() const { return picker_.sel; }
    bool delete_confirm_open() const { return delete_confirm_open_; }
    bool delete_yes() const { return delete_yes_; }
    bool cloud_open() const { return cloud_open_; }
    bool launch_banner_open() const { return launch_banner_open_; }
    bool queue_auto_update() const { return auto_update_; }
    int queue_sel() const { return queue_sel_; }
    size_t queue_count() const { return (active_dl_.active ? 1u : 0u) + queued_dls_.size(); }
    bool storage_drive_open() const { return st_open_; }
    int storage_drive_sel() const { return st_sel_; }
    int storage_target_drive() const { return target_drive_; }
    bool storage_action_open() const { return st_action_open_; }
    bool storage_move_open() const { return move_sheet_open_; }
    bool storage_delete_open() const { return st_delete_open_; }
    store::StoreKind signin_store() const { return signin_store_; }
    int signin_gen() const { return signin_gen_; }
    bool guide_open() const { return guide_open_; }
    int guide_tab() const { return guide_model_.tab; }
    int guide_sel() const { return guide_model_.sel; }
    bool guide_fps_on() const { return guide_model_.fpsOn; }
    bool guide_graph_on() const { return guide_model_.graphOn; }
    bool has_active_toast() const { return !active_toast_.title.empty(); }
    const std::vector<GameEntry>& all_games() const { return games_; }
    const std::vector<DriveEntry>& drives() const { return drives_; }
    const std::string& persona() const { return persona_; }
    bool store_signed_in(store::StoreKind k) const { return store_signed_in_[static_cast<size_t>(k)]; }
    bool steam_local_mode() const { return steam_local_mode_; }
    bool should_quit() const { return quit_requested_; }

    std::vector<const GameEntry*> visible_games() const {
        std::vector<const GameEntry*> filtered;
        std::vector<uint32_t> playable_ids;
        filtered.reserve(games_.size());
        if (filter_playable_) playable_ids.reserve(games_.size());
        for (const auto& g : games_) {
            const size_t si = static_cast<size_t>(g.store);
            if (!store_signed_in_[si]) continue;
            if (view_ == 3 && !g.installed) continue;
            if (ui_nav::is_store_view(view_) &&
                static_cast<int>(g.store) != ui_nav::view_store_index(view_)) {
                continue;
            }
            if (filter_favorites_ && !g.favorite) continue;
            filtered.push_back(&g);
            if (filter_playable_ && g.playable && g.appid != 0) {
                playable_ids.push_back(g.appid);
            }
        }
        if (filter_playable_) {
            std::sort(playable_ids.begin(), playable_ids.end());
            filtered = ui_nav::tab_games(filtered, true, [&](uint32_t appid) {
                return appid != 0 && std::binary_search(playable_ids.begin(), playable_ids.end(), appid);
            });
        }
        filtered = game_library::search(filtered, search_.query);
        std::stable_sort(filtered.begin(), filtered.end(), [&](const GameEntry* a, const GameEntry* b) {
            if (sort_mode_ == ui_nav::kSortMostPlayed && a->playtime_minutes != b->playtime_minutes) {
                return a->playtime_minutes > b->playtime_minutes;
            }
            if (sort_mode_ == ui_nav::kSortRecentlyPlayed && a->last_played_ts != b->last_played_ts) {
                return a->last_played_ts > b->last_played_ts;
            }
            const std::string& la = a->name_lower;
            const std::string& lb = b->name_lower;
            if (la != lb) return la < lb;
            return a->appid < b->appid;
        });
        return filtered;
    }

private:
    void reset_ui_state() {
        screen_ = Screen::Library;
        view_ = ui_nav::kViewFirst;
        focus_ = ui_nav::Focus::grid;
        sidebar_ = ui_nav::kViewFirst;
        grid_sel_ = 0;
        grid_top_ = 0;
        hdr_focus_ = -1;
        sort_open_ = false;
        sort_focus_ = 0;
        sort_mode_ = ui_nav::kSortAlphabetical;
        filters_open_ = false;
        filters_focus_ = 0;
        filter_playable_ = false;
        filter_favorites_ = false;
        search_open_ = false;
        search_key_ = 0;
        search_ = {};
        accounts_open_ = false;
        accounts_sel_ = 0;
        logout_confirm_open_ = false;
        logout_yes_ = false;
        logout_store_ = store::StoreKind::Steam;
        options_open_ = false;
        options_sel_ = 0;
        options_game_idx_ = -1;
        detail_game_idx_ = -1;
        detail_focus_ = 0;
        delete_confirm_open_ = false;
        delete_yes_ = false;
        cloud_open_ = false;
        cloud_focus_ = 0;
        launch_picker::close(picker_);
        launch_banner_open_ = false;
        launch_phase_ = 0;
        detail_note_.clear();
        detail_dl_since_start_ = 1e9;
        auto_update_ = true;
        queue_sel_ = 0;
        st_sel_ = 0;
        st_open_ = false;
        st_game_sel_ = 0;
        st_game_scroll_ = 0;
        st_action_open_ = false;
        move_sheet_open_ = false;
        st_delete_open_ = false;
        signin_store_ = store::StoreKind::Steam;
        signin_gen_ = 0;
        epic_pair_fallback_ = false;
        guide_open_ = false;
        guide_model_.tab = 0;
        guide_model_.sel = 0;
        guide_model_.achSel = 0;
        guide_model_.achTop = 0;
        guide_model_.status.clear();
        active_toast_ = {};
        quit_requested_ = false;
    }

    void init_guide_achievements() {
        auto make_ach = [](const char* name, const char* disp, const char* desc, bool hidden) {
            steam_achievements::Achievement a;
            a.name = name;
            a.display = disp;
            a.description = desc;
            a.hidden = hidden;
            return a;
        };
        steam_achievements::Schema s;
        s.achievements = {
            make_ach("ACH_FIRST", "First Steps", "Finish the tutorial level", false),
            make_ach("ACH_TREASURE", "Treasure Hunter", "Open 10 hidden chests", false),
            make_ach("ACH_QUICK", "Quick Learner", "Win your first match", false),
            make_ach("ACH_NO_HIT", "Untouchable", "Beat a boss without taking damage", false),
            make_ach("ACH_SECRET", "Hidden Victory", "Discover the secret ending", true),
            make_ach("ACH_MARATHON", "Marathon", "Play for ten hours in total", false),
            make_ach("ACH_PERFECT", "Perfect Round", "Clear a round with no misses", false),
            make_ach("ACH_COLLECTOR", "Collector", "Find every collectible", false),
            make_ach("ACH_SPEED", "Speedrunner", "Finish a run under 20 minutes", false),
        };
        std::map<std::string, steam_achievements::Earned> earned{
            {"ACH_FIRST", {true, 1794225600u, {}}},
            {"ACH_TREASURE", {true, 1793620800u, {}}},
            {"ACH_QUICK", {true, 1793188800u, {}}},
        };
        auto views = ui_unlocks::build_views(s, earned);
        static const ui_guide::Mark kMarks[5] = {
            ui_guide::Mark::Ring, ui_guide::Mark::Square, ui_guide::Mark::Badge,
            ui_guide::Mark::Triangle, ui_guide::Mark::Bars};
        for (size_t i = 0; i < views.size(); ++i) {
            views[i].mark = kMarks[i % 5];
            if (views[i].unlocked) {
                views[i].tileColor = (i == 2) ? 0xFF5A4A6B : 0xFF3F5B73;
            }
        }
        ach_store_.set_achievements(std::move(views));
        sync_ach_snapshot();
    }

    void sync_ach_snapshot() {
        const unsigned gen = ach_store_.generation();
        if (gen != ach_gen_ || ach_snapshot_.empty()) {
            ach_gen_ = gen;
            ach_snapshot_ = ach_store_.snapshot();
            guide_model_.achievements = &ach_snapshot_;
        }
    }

    int find_game_by_appid(uint32_t appid) const {
        if (!appid) return -1;
        for (size_t i = 0; i < games_.size(); ++i)
            if (games_[i].appid == appid) return int(i);
        return -1;
    }

    int count_store_games(store::StoreKind k) const {
        if (!store_signed_in_[static_cast<size_t>(k)]) return -1;
        int n = 0;
        for (const auto& g : games_)
            if (g.store == k) ++n;
        return n;
    }

    int count_installed_games() const {
        int n = 0;
        for (const auto& g : games_)
            if (store_signed_in_[static_cast<size_t>(g.store)] && g.installed) ++n;
        return n;
    }

    int count_all_games() const {
        int n = 0;
        for (const auto& g : games_)
            if (store_signed_in_[static_cast<size_t>(g.store)]) ++n;
        return n;
    }

    bool is_queued_appid(uint32_t appid) const {
        if (!appid) return false;
        for (const auto& d : queued_dls_)
            if (d.appid == appid) return true;
        return false;
    }

    void start_install_for(int game_idx) {
        if (game_idx < 0 || game_idx >= int(games_.size())) return;
        GameEntry& g = games_[size_t(game_idx)];
        if (g.appid == 0) return;
        if (active_dl_.active && active_dl_.appid == g.appid) return;
        if (is_queued_appid(g.appid)) return;
        DownloadEntry d;
        d.appid = g.appid;
        d.name = g.name;
        d.pct = 0.0f;
        d.speed_mb_s = 14.2f;
        if (!active_dl_.active) {
            d.active = true;
            active_dl_ = std::move(d);
        } else {
            queued_dls_.push_back(std::move(d));
        }
        detail_dl_since_start_ = 0.0;
    }

    void promote_queued_download() {
        active_dl_ = {};
        if (!queued_dls_.empty()) {
            active_dl_ = queued_dls_.front();
            active_dl_.active = true;
            active_dl_.speed_mb_s = 12.4f;
            queued_dls_.erase(queued_dls_.begin());
        }
    }

    void cancel_download_for(uint32_t appid) {
        if (active_dl_.active && active_dl_.appid == appid) {
            promote_queued_download();
            return;
        }
        for (size_t i = 0; i < queued_dls_.size(); ++i) {
            if (queued_dls_[i].appid == appid) {
                queued_dls_.erase(queued_dls_.begin() + static_cast<std::ptrdiff_t>(i));
                return;
            }
        }
    }

    void complete_active_download() {
        const uint32_t done_id = active_dl_.appid;
        const int gi = find_game_by_appid(done_id);
        if (gi >= 0) {
            games_[size_t(gi)].installed = true;
            games_[size_t(gi)].broken = false;
            if (!drives_.empty() && target_drive_ >= 0 && target_drive_ < int(drives_.size())) {
                games_[size_t(gi)].root = drives_[size_t(target_drive_)].root;
            }
        }
        promote_queued_download();
        clamp_grid();
    }

    void set_view(int entry) {
        if (!ui_nav::is_view_entry(entry)) return;
        view_ = entry;
        sidebar_ = entry;
        grid_sel_ = 0;
        grid_top_ = 0;
    }

    void clamp_grid() {
        const auto vis = visible_games();
        grid_sel_ = game_library::clamp_selection(grid_sel_, vis.size());
        const int r = grid_sel_ / ui_launcher::kGridCols;
        if (r < grid_top_) grid_top_ = r;
        if (r > grid_top_ + 1) grid_top_ = r - 1;
        if (grid_top_ < 0) grid_top_ = 0;
    }

    void open_detail(int game_idx) {
        if (game_idx < 0 || game_idx >= int(games_.size())) return;
        sort_open_ = false;
        filters_open_ = false;
        search_open_ = false;
        accounts_open_ = false;
        logout_confirm_open_ = false;
        options_open_ = false;
        hdr_focus_ = -1;
        detail_game_idx_ = game_idx;
        detail_focus_ = 0;
        delete_confirm_open_ = false;
        delete_yes_ = false;
        cloud_open_ = false;
        cloud_focus_ = 0;
        launch_picker::close(picker_);
        launch_banner_open_ = false;
        launch_phase_ = 0;
        detail_note_.clear();
        detail_dl_since_start_ = 1e9;
        screen_ = Screen::Detail;
    }

    void open_signin(store::StoreKind k) {
        signin_store_ = k;
        ++signin_gen_;
        signin_timer_sec_ = 255;
        epic_pair_fallback_ = false;
        signin_status_ = k == store::StoreKind::Epic
                             ? "Sign in on your phone with code ABCD-1234"
                             : std::string("Scan with the ") + store::store_label(k) + " app, then approve";
        accounts_open_ = false;
        logout_confirm_open_ = false;
        options_open_ = false;
        sort_open_ = false;
        filters_open_ = false;
        search_open_ = false;
        screen_ = Screen::SignIn;
    }

    void open_options_for_game(int game_idx) {
        if (game_idx < 0 || game_idx >= int(games_.size())) return;
        const GameEntry& g = games_[size_t(game_idx)];
        options_game_idx_ = game_idx;
        options_labels_.clear();
        options_reasons_.clear();
        options_kinds_.clear();
        options_dst_.clear();

        options_labels_.push_back(g.favorite ? "Remove from favorites" : "Add to favorites");
        options_reasons_.push_back("");
        options_kinds_.push_back(OptKind::Favorite);
        options_dst_.push_back(-1);

        if (g.installed && g.store == store::StoreKind::Steam) {
            for (size_t i = 0; i < drives_.size(); ++i) {
                if (drives_[i].root == g.root) continue;
                options_labels_.push_back("Move to " + drives_[i].name);
                const bool enough = detail::has_move_space(drives_[i].free_bytes, g.size_bytes);
                options_reasons_.push_back(enough ? "" : "Not enough free space");
                options_kinds_.push_back(OptKind::Move);
                options_dst_.push_back(int(i));
            }
            options_labels_.push_back("Sync cloud saves");
            options_reasons_.push_back("");
            options_kinds_.push_back(OptKind::Cloud);
            options_dst_.push_back(-1);

            options_labels_.push_back("Delete");
            options_reasons_.push_back("");
            options_kinds_.push_back(OptKind::Delete);
            options_dst_.push_back(-1);
        } else if (g.store == store::StoreKind::Steam) {
            options_labels_.push_back("Change install location");
            options_reasons_.push_back("");
            options_kinds_.push_back(OptKind::Location);
            options_dst_.push_back(-1);
        }

        options_labels_.push_back("Cancel");
        options_reasons_.push_back("");
        options_kinds_.push_back(OptKind::Cancel);
        options_dst_.push_back(-1);

        options_sel_ = ui_nav::options_open_sel(int(options_labels_.size()));
        options_open_ = true;
    }

    void sidebar_activate() {
        const int target = ui_nav::sidebar_target(sidebar_);
        if (target == ui_nav::kSidebarProfile) {
            screen_ = Screen::Library;
            accounts_open_ = true;
            accounts_sel_ = ui_nav::accounts_open_sel(ui_nav::account_rows(1), ui_nav::kAccountStoreRows);
        } else if (target == ui_nav::kSidebarSearch) {
            screen_ = Screen::Library;
            hdr_focus_ = -1;
            focus_ = ui_nav::Focus::grid;
            ui_nav::popup_exclusive(sort_open_, filters_open_, search_open_, 2);
            search_key_ = 0;
            ui_nav::search_clamp_caret(search_);
        } else if (ui_nav::is_view_entry(target)) {
            if (screen_ == Screen::Library && ui_nav::is_store_view(target) && view_ == target) {
                const store::StoreKind sk = static_cast<store::StoreKind>(ui_nav::view_store_index(target));
                if (!store_signed_in_[static_cast<size_t>(sk)]) {
                    open_signin(sk);
                    return;
                }
            }
            screen_ = Screen::Library;
            set_view(target);
            focus_ = ui_nav::Focus::grid;
        } else if (target == ui_nav::kSidebarQueue) {
            queue_sel_ = 0;
            focus_ = ui_nav::Focus::grid;
            screen_ = Screen::Queue;
        } else if (target == ui_nav::kSidebarStorage) {
            st_sel_ = target_drive_ < int(drives_.size()) ? target_drive_ : 0;
            st_open_ = false;
            st_game_sel_ = 0;
            st_game_scroll_ = 0;
            st_action_open_ = false;
            move_sheet_open_ = false;
            st_delete_open_ = false;
            focus_ = ui_nav::Focus::grid;
            screen_ = Screen::Storage;
        }
    }

    void toggle_guide() {
        guide_open_ = !guide_open_;
        if (guide_open_) {
            guide_model_.status.clear();
            sync_ach_snapshot();
        }
    }

    void toggle_guide_setting() {
        if (guide_model_.sel == 0) {
            guide_model_.fpsOn = !guide_model_.fpsOn;
            if (!guide_model_.fpsOn) guide_model_.sel = 0;
        } else if (guide_model_.sel == 1 && guide_model_.fpsOn) {
            guide_model_.graphOn = !guide_model_.graphOn;
        }
    }

    bool handle_guide_action(const std::string& act) {
        using ui_guide::Action;
        using ui_guide::Button;
        sync_ach_snapshot();
        auto step_btn = [&](Button b) {
            const bool row_lr = (guide_model_.tab == 2);
            const Action ga = ui_guide::press(b, row_lr);
            ui_guide::move(guide_model_, ga);
            if ((ga == Action::Left || ga == Action::Right) && guide_model_.tab == 2) {
                toggle_guide_setting();
            }
            return ga;
        };
        if (act == "up") { step_btn(Button::Up); return true; }
        if (act == "down") { step_btn(Button::Down); return true; }
        if (act == "left") { step_btn(Button::Left); return true; }
        if (act == "right") { step_btn(Button::Right); return true; }
        if (act == "lb") { step_btn(Button::LB); return true; }
        if (act == "rb") { step_btn(Button::RB); return true; }
        if (act == "b") { guide_open_ = false; return true; }
        if (act == "a") {
            if (guide_model_.tab == 0) {
                if (guide_model_.sel == 0) {
                    guide_open_ = false;
                } else {
                    guide_open_ = false;
                    launch_banner_open_ = false;
                    launch_phase_ = 0;
                }
            } else if (guide_model_.tab == 1) {
                const int idx = guide_model_.achSel;
                if (idx >= 0 && idx < ach_store_.total()) {
                    auto snap = ach_store_.snapshot();
                    if (!snap[size_t(idx)].unlocked) {
                        const std::string rname = snap[size_t(idx)].hidden ? "Hidden Victory" : snap[size_t(idx)].name;
                        const std::string rdesc = snap[size_t(idx)].hidden ? "Discovered the secret ending"
                                                                           : snap[size_t(idx)].description;
                        ui_guide::Toast t = ach_store_.unlock(size_t(idx), rname, rdesc, "Dec 14, 2026", time_s_);
                        t.born = time_s_;
                        active_toast_ = t;
                    } else {
                        active_toast_ = ui_guide::Toast{snap[size_t(idx)].name, nullptr, 0, 0, time_s_};
                    }
                    sync_ach_snapshot();
                }
            } else if (guide_model_.tab == 2) {
                toggle_guide_setting();
            }
            return true;
        }
        return act == "x" || act == "y" || act == "menu" || act == "view" || act == "l3" || act == "backspace";
    }

    bool handle_text_input(const std::string& text) {
        if (guide_open_ || screen_ != Screen::Library || !search_open_) return false;
        bool changed = false;
        for (unsigned char ch : text) {
            if (ch >= 32 && ch < 127) {
                changed = ui_nav::search_insert(search_, static_cast<char>(ch)) || changed;
            }
        }
        if (changed) clamp_grid();
        return true;
    }

    int find_game_index(const GameEntry* target) const {
        if (!target) return -1;
        for (size_t i = 0; i < games_.size(); ++i) {
            if (&games_[i] == target) return int(i);
        }
        return -1;
    }

    bool handle_sidebar_action(const std::string& act) {
        if (act == "up") { ui_nav::sidebar_move(sidebar_, false); return true; }
        if (act == "down") { ui_nav::sidebar_move(sidebar_, true); return true; }
        if (act == "right") {
            ui_nav::lateral(focus_, 0, false);
            if (screen_ == Screen::Queue) queue_sel_ = 0;
            return true;
        }
        if (act == "a") { sidebar_activate(); return true; }
        if (act == "x" && screen_ == Screen::Library && sidebar_ == ui_nav::kSidebarSearch && !search_.query.empty()) {
            search_.query.clear();
            search_.caret = 0;
            grid_sel_ = 0;
            grid_top_ = 0;
            clamp_grid();
            return true;
        }
        if (act == "b") {
            if (screen_ == Screen::Library) ui_nav::back_at_root(focus_, true);
            else screen_ = Screen::Library;
            return true;
        }
        if (screen_ != Screen::Library && (act == "lb" || act == "rb")) return true;
        return act == "left" || act == "x" || act == "y" || act == "menu" || act == "l3" || act == "backspace";
    }

    bool handle_options_action(const std::string& act) {
        const int n = int(options_labels_.size());
        if (n <= 0) { options_open_ = false; return true; }
        if (act == "up") { ui_nav::options_move(options_sel_, n, false); return true; }
        if (act == "down") { ui_nav::options_move(options_sel_, n, true); return true; }
        if (act == "b" || act == "menu") { options_open_ = false; return true; }
        if (act == "a") {
            if (options_sel_ < 0 || options_sel_ >= n) return true;
            if (ui_nav::options_refused(options_reasons_[size_t(options_sel_)].c_str())) return true;
            const OptKind kind = options_kinds_[size_t(options_sel_)];
            const int dst = options_dst_[size_t(options_sel_)];
            const int gi = options_game_idx_;
            options_open_ = false;
            if (kind == OptKind::Cancel || gi < 0 || gi >= int(games_.size())) return true;
            if (kind == OptKind::Favorite) {
                games_[size_t(gi)].favorite = !games_[size_t(gi)].favorite;
                clamp_grid();
            } else if (kind == OptKind::Location) {
                st_sel_ = target_drive_ < int(drives_.size()) ? target_drive_ : 0;
                st_open_ = false;
                screen_ = Screen::Storage;
            } else if (kind == OptKind::Move && dst >= 0 && dst < int(drives_.size())) {
                games_[size_t(gi)].root = drives_[size_t(dst)].root;
            } else if (kind == OptKind::Cloud) {
                open_detail(gi);
                cloud_open_ = true;
                cloud_focus_ = 0;
            } else if (kind == OptKind::Delete) {
                open_detail(gi);
                delete_confirm_open_ = true;
                delete_yes_ = false;
            }
            return true;
        }
        return true;
    }

    bool handle_accounts_action(const std::string& act) {
        const int n_acc = ui_nav::account_rows(1);
        const int extra = ui_nav::kAccountStoreRows;
        if (act == "up") { ui_nav::accounts_move(accounts_sel_, n_acc, false, extra); return true; }
        if (act == "down") { ui_nav::accounts_move(accounts_sel_, n_acc, true, extra); return true; }
        if (act == "b" || act == "menu") { accounts_open_ = false; return true; }
        if (act == "a") {
            const auto res = ui_nav::accounts_activate(accounts_sel_, n_acc, extra);
            if (res == ui_nav::AccountAction::cancel) {
                accounts_open_ = false;
            } else if (res != ui_nav::AccountAction::none) {
                const store::StoreKind sk =
                    res == ui_nav::AccountAction::steam ? store::StoreKind::Steam :
                    res == ui_nav::AccountAction::epic  ? store::StoreKind::Epic :
                    res == ui_nav::AccountAction::gog   ? store::StoreKind::Gog :
                                                          store::StoreKind::Amazon;
                accounts_open_ = false;
                if (store_signed_in_[static_cast<size_t>(sk)]) {
                    logout_confirm_open_ = true;
                    logout_yes_ = false;
                    logout_store_ = sk;
                } else {
                    open_signin(sk);
                }
            }
            return true;
        }
        return true;
    }

    bool handle_library_action(const std::string& act) {
        if (options_open_) return handle_options_action(act);
        if (accounts_open_) return handle_accounts_action(act);
        if (logout_confirm_open_) {
            if (act == "left" || act == "right") { logout_yes_ = !logout_yes_; return true; }
            if (act == "b") { logout_confirm_open_ = false; return true; }
            if (act == "a") {
                if (logout_yes_) {
                    store_signed_in_[static_cast<size_t>(logout_store_)] = false;
                    grid_sel_ = 0;
                    grid_top_ = 0;
                    clamp_grid();
                }
                logout_confirm_open_ = false;
                return true;
            }
            return true;
        }
        if (sort_open_) {
            if (act == "up") { ui_nav::sort_open_move(sort_focus_, ui_nav::kSortOptionCount, false); return true; }
            if (act == "down") { ui_nav::sort_open_move(sort_focus_, ui_nav::kSortOptionCount, true); return true; }
            if (act == "b") { ui_nav::sort_close(sort_open_); return true; }
            if (act == "a") {
                if (ui_nav::sort_confirm(sort_focus_, sort_mode_, sort_open_)) {
                    grid_sel_ = 0;
                    grid_top_ = 0;
                    clamp_grid();
                }
                return true;
            }
            return true;
        }
        if (filters_open_) {
            bool on[2] = {filter_playable_, filter_favorites_};
            if (act == "up") { ui_nav::filters_move(filters_focus_, 2, false); return true; }
            if (act == "down") { ui_nav::filters_move(filters_focus_, 2, true); return true; }
            if (act == "b") { filters_open_ = false; return true; }
            if (act == "a") {
                if (ui_nav::filters_toggle(on, 2, filters_focus_)) {
                    filter_playable_ = on[0];
                    filter_favorites_ = on[1];
                    grid_sel_ = 0;
                    grid_top_ = 0;
                    clamp_grid();
                }
                return true;
            }
            return true;
        }
        if (search_open_) {
            if (act == "up") { ui_nav::search_move(search_key_, 0, -1); return true; }
            if (act == "down") { ui_nav::search_move(search_key_, 0, 1); return true; }
            if (act == "left") { ui_nav::search_move(search_key_, -1, 0); return true; }
            if (act == "right") { ui_nav::search_move(search_key_, 1, 0); return true; }
            if (act == "a") {
                if (ui_nav::search_activate(search_key_, search_, search_open_)) {
                    grid_sel_ = 0;
                    grid_top_ = 0;
                    clamp_grid();
                }
                return true;
            }
            if (act == "x" || act == "backspace") {
                if (ui_nav::search_backspace(search_)) {
                    grid_sel_ = 0;
                    grid_top_ = 0;
                    clamp_grid();
                }
                return true;
            }
            if (act == "lb") { ui_nav::search_caret_move(search_, -1); return true; }
            if (act == "rb") { ui_nav::search_caret_move(search_, 1); return true; }
            if (act == "y" || act == "b") { search_open_ = false; return true; }
            if (act == "l3") { ui_nav::search_toggle_caps(search_); return true; }
            return act == "menu";
        }

        if (act == "lb" || act == "rb") {
            set_view(ui_nav::view_cycle(view_, act == "rb"));
            return true;
        }
        if (focus_ == ui_nav::Focus::sidebar) {
            return handle_sidebar_action(act);
        }

        if (hdr_focus_ >= 0) {
            if (act == "right") { hdr_focus_ = ui_nav::header_move(hdr_focus_, true); return true; }
            if (act == "left") {
                if (hdr_focus_ == 0) {
                    hdr_focus_ = -1;
                    focus_ = ui_nav::Focus::sidebar;
                } else {
                    hdr_focus_ = ui_nav::header_move(hdr_focus_, false);
                }
                return true;
            }
            if (act == "down") { hdr_focus_ = -1; return true; }
            if (act == "a") {
                if (hdr_focus_ == 0) {
                    ui_nav::popup_exclusive(sort_open_, filters_open_, search_open_, 0);
                    sort_focus_ = sort_mode_;
                } else if (hdr_focus_ == 1) {
                    ui_nav::popup_exclusive(sort_open_, filters_open_, search_open_, 1);
                    filters_focus_ = 0;
                }
                return true;
            }
            if (act == "b") { ui_nav::header_back(hdr_focus_, focus_); return true; }
            return act == "up" || act == "x" || act == "y" || act == "menu" || act == "l3" || act == "backspace";
        }

        const auto vis = visible_games();
        const int n = int(vis.size());
        const int cols = ui_launcher::kGridCols;
        if (act == "right") {
            if (grid_sel_ + 1 < n) ++grid_sel_;
            clamp_grid();
            return true;
        }
        if (act == "left") {
            if (!ui_nav::lateral(focus_, grid_sel_ % cols, true)) {
                if (grid_sel_ > 0) --grid_sel_;
                clamp_grid();
            }
            return true;
        }
        if (act == "down") {
            if ((grid_sel_ / cols + 1) * cols < n) grid_sel_ = std::min(n - 1, grid_sel_ + cols);
            clamp_grid();
            return true;
        }
        if (act == "up") {
            if (grid_sel_ - cols >= 0) {
                grid_sel_ -= cols;
                clamp_grid();
            } else {
                hdr_focus_ = 0;
            }
            return true;
        }
        if (act == "a") {
            if (n == 0 && ui_nav::is_store_view(view_)) {
                const store::StoreKind sk = static_cast<store::StoreKind>(ui_nav::view_store_index(view_));
                if (!store_signed_in_[static_cast<size_t>(sk)]) {
                    open_signin(sk);
                }
                return true;
            }
            if (n > 0 && grid_sel_ >= 0 && grid_sel_ < n) {
                const int gi = find_game_index(vis[size_t(grid_sel_)]);
                if (gi >= 0) open_detail(gi);
            }
            return true;
        }
        if (act == "menu" && n > 0 && grid_sel_ >= 0 && grid_sel_ < n) {
            const int gi = find_game_index(vis[size_t(grid_sel_)]);
            if (gi >= 0) open_options_for_game(gi);
            return true;
        }
        if (act == "b") {
            ui_nav::back_at_root(focus_, true);
            return true;
        }
        return act == "x" || act == "y" || act == "menu" || act == "l3" || act == "backspace";
    }

    bool handle_detail_action(const std::string& act) {
        if (detail_game_idx_ < 0 || detail_game_idx_ >= int(games_.size())) {
            screen_ = Screen::Library;
            return true;
        }
        if (launch_banner_open_) {
            if (act == "b" && ui_nav::launch_cancel_allowed(launch_phase_)) {
                launch_banner_open_ = false;
                launch_phase_ = 0;
            }
            return true;
        }
        if (options_open_) return handle_options_action(act);
        if (picker_.open) {
            if (act == "up") { launch_picker::move(picker_, -1); return true; }
            if (act == "down") { launch_picker::move(picker_, 1); return true; }
            if (act == "b") { launch_picker::close(picker_); return true; }
            if (act == "a") {
                if (launch_picker::press_a(picker_) == launch_picker::Press::start) {
                    launch_picker::close(picker_);
                    launch_banner_open_ = true;
                    launch_phase_ = 1;
                }
                return true;
            }
            return true;
        }
        if (delete_confirm_open_) {
            if (act == "left" || act == "right") { delete_yes_ = !delete_yes_; return true; }
            if (act == "b") { delete_confirm_open_ = false; return true; }
            if (act == "a") {
                if (delete_yes_) {
                    games_[size_t(detail_game_idx_)].installed = false;
                    detail_focus_ = 0;
                    detail_note_ = "Deleted. Saves were kept.";
                    clamp_grid();
                }
                delete_confirm_open_ = false;
                return true;
            }
            return true;
        }
        if (cloud_open_) {
            if (act == "up") { if (cloud_focus_ > 0) --cloud_focus_; return true; }
            if (act == "down") { if (cloud_focus_ < 2) ++cloud_focus_; return true; }
            if (act == "b") { cloud_open_ = false; return true; }
            if (act == "a") {
                games_[size_t(detail_game_idx_)].cloud_saves_text = "Synced 14 Dec";
                cloud_open_ = false;
                detail_note_ = "Cloud saves synced.";
                return true;
            }
            return true;
        }

        GameEntry& g = games_[size_t(detail_game_idx_)];
        if (g.store != store::StoreKind::Steam) {
            if (act == "b") { screen_ = Screen::Library; return true; }
            if (act == "right") { detail_focus_ = std::min(2, detail_focus_ + 1); return true; }
            if (act == "left") { detail_focus_ = std::max(0, detail_focus_ - 1); return true; }
            if (act == "a" || act == "menu") {
                detail_note_ = std::string("Install support for ") + store::store_label(g.store) + " games is coming next";
                return true;
            }
            return act == "up" || act == "down" || act == "x" || act == "y" || act == "lb" || act == "rb" || act == "l3" || act == "backspace";
        }

        const int slots = ui_nav::focus_count(g.installed);
        if (act == "right") { detail_focus_ = std::min(slots - 1, detail_focus_ + 1); return true; }
        if (act == "left") { detail_focus_ = std::max(0, detail_focus_ - 1); return true; }
        if (act == "b") {
            if (detail_input::press_b(detail_input::State{}) == detail_input::Action::back) {
                screen_ = Screen::Library;
            }
            return true;
        }
        if (act == "menu") {
            open_options_for_game(detail_game_idx_);
            return true;
        }
        if (act == "a") {
            const int icon = ui_nav::icon_for_slot(g.installed, detail_focus_);
            if (icon == 0) {
                detail_input::State st;
                st.installed = g.installed;
                const bool down = active_dl_.active && active_dl_.appid == g.appid;
                const bool queued = !down && is_queued_appid(g.appid);
                st.download = down ? detail_input::Download::running
                            : queued ? detail_input::Download::queued
                                     : detail_input::Download::none;
                st.sinceStart = detail_dl_since_start_;
                const detail_input::Action da = detail_input::press_a(st);
                if (da == detail_input::Action::install) {
                    start_install_for(detail_game_idx_);
                    detail_note_.clear();
                } else if (da == detail_input::Action::cancel) {
                    cancel_download_for(g.appid);
                    detail_note_ = "Download cancelled.";
                } else if (da == detail_input::Action::play) {
                    if (launch_picker::needed(g.launch_options)) {
                        launch_picker::open(picker_, g.launch_options, "");
                    } else {
                        launch_banner_open_ = true;
                        launch_phase_ = 1;
                    }
                }
            } else if (icon == 1) {
                delete_confirm_open_ = true;
                delete_yes_ = false;
            } else if (icon == 2) {
                cloud_open_ = true;
                cloud_focus_ = 0;
            } else if (icon == 3) {
                open_options_for_game(detail_game_idx_);
            }
            return true;
        }
        return act == "up" || act == "down" || act == "x" || act == "y" || act == "lb" || act == "rb" || act == "l3" || act == "backspace";
    }

    bool handle_queue_action(const std::string& act) {
        const bool active_row = active_dl_.active;
        const int nrows = ui_nav::queue_row_total((active_row ? 1 : 0) + int(queued_dls_.size()), 0);
        if (focus_ == ui_nav::Focus::sidebar) {
            return handle_sidebar_action(act);
        }
        if (act == "b") {
            screen_ = Screen::Library;
            return true;
        }
        queue_sel_ = ui_nav::queue_row_clamp(queue_sel_, nrows);
        if (act == "left") { ui_nav::lateral(focus_, 0, true); return true; }
        if (act == "down") { ui_nav::queue_row_move(queue_sel_, nrows, true); return true; }
        if (act == "up") { ui_nav::queue_row_move(queue_sel_, nrows, false); return true; }
        if (act == "a") {
            if (queue_sel_ == 0) {
                auto_update_ = !auto_update_;
            } else if (active_row && queue_sel_ == 1) {
                cancel_download_for(active_dl_.appid);
            } else {
                const int qi = ui_nav::queue_row_index(queue_sel_, active_row);
                if (qi >= 0 && qi < int(queued_dls_.size())) {
                    cancel_download_for(queued_dls_[size_t(qi)].appid);
                }
            }
            const int new_rows = ui_nav::queue_row_total((active_dl_.active ? 1 : 0) + int(queued_dls_.size()), 0);
            queue_sel_ = ui_nav::queue_row_clamp(queue_sel_, new_rows);
            return true;
        }
        return act == "right" || act == "x" || act == "y" || act == "lb" || act == "rb" || act == "menu" || act == "l3" || act == "backspace";
    }

    std::vector<int> storage_drive_game_indices(int drive_idx) const {
        std::vector<int> out;
        if (drive_idx < 0 || drive_idx >= int(drives_.size())) return out;
        const std::string& root = drives_[size_t(drive_idx)].root;
        for (size_t i = 0; i < games_.size(); ++i) {
            if (games_[i].installed && games_[i].root == root) out.push_back(int(i));
        }
        std::stable_sort(out.begin(), out.end(), [&](int a, int b) {
            return games_[size_t(a)].name_lower < games_[size_t(b)].name_lower;
        });
        return out;
    }

    void open_storage_action_sheet(int game_idx) {
        if (game_idx < 0 || game_idx >= int(games_.size())) return;
        st_action_game_idx_ = game_idx;
        st_action_labels_.clear();
        st_action_reasons_.clear();
        st_action_dst_.clear();
        const GameEntry& g = games_[size_t(game_idx)];
        for (size_t i = 0; i < drives_.size(); ++i) {
            if (int(i) == st_sel_) continue;
            st_action_labels_.push_back("Move to " + drives_[i].name);
            const bool enough = detail::has_move_space(drives_[i].free_bytes, g.size_bytes);
            st_action_reasons_.push_back(enough ? "" : "Not enough free space");
            st_action_dst_.push_back(int(i));
        }
        st_action_labels_.push_back("Delete");
        st_action_reasons_.push_back("");
        st_action_dst_.push_back(-1);
        st_action_labels_.push_back("Cancel");
        st_action_reasons_.push_back("");
        st_action_dst_.push_back(-2);
        st_action_sel_ = int(st_action_labels_.size()) - 1;
        st_action_open_ = true;
    }

    bool handle_storage_action(const std::string& act) {
        if (move_sheet_open_) {
            if (act == "a" || act == "b") move_sheet_open_ = false;
            return true;
        }
        if (st_action_open_) {
            const int n = int(st_action_labels_.size());
            if (n <= 0) { st_action_open_ = false; return true; }
            if (act == "up") { st_action_sel_ = (st_action_sel_ + n - 1) % n; return true; }
            if (act == "down") { st_action_sel_ = (st_action_sel_ + 1) % n; return true; }
            if (act == "b") { st_action_open_ = false; return true; }
            if (act == "a") {
                if (!st_action_reasons_[size_t(st_action_sel_)].empty()) return true;
                const int dst = st_action_dst_[size_t(st_action_sel_)];
                st_action_open_ = false;
                if (dst >= 0 && dst < int(drives_.size()) && st_action_game_idx_ >= 0 &&
                    st_action_game_idx_ < int(games_.size())) {
                    move_game_idx_ = st_action_game_idx_;
                    move_dst_drive_ = dst;
                    move_title_ = games_[size_t(move_game_idx_)].name;
                    move_dst_name_ = drives_[size_t(dst)].name;
                    move_pct_ = 45;
                    move_sheet_open_ = true;
                } else if (dst == -1) {
                    st_delete_game_idx_ = st_action_game_idx_;
                    st_delete_yes_ = false;
                    st_delete_open_ = true;
                }
                return true;
            }
            return true;
        }
        if (st_delete_open_) {
            if (act == "left" || act == "right") { st_delete_yes_ = !st_delete_yes_; return true; }
            if (act == "b") { st_delete_open_ = false; return true; }
            if (act == "a") {
                if (st_delete_yes_ && st_delete_game_idx_ >= 0 && st_delete_game_idx_ < int(games_.size())) {
                    games_[size_t(st_delete_game_idx_)].installed = false;
                    st_game_sel_ = 0;
                    st_game_scroll_ = 0;
                    clamp_grid();
                }
                st_delete_open_ = false;
                return true;
            }
            return true;
        }
        if (focus_ == ui_nav::Focus::sidebar) {
            return handle_sidebar_action(act);
        }
        if (st_open_) {
            const auto rows = storage_drive_game_indices(st_sel_);
            const int total = 1 + int(rows.size());
            if (st_game_sel_ >= total) st_game_sel_ = 0;
            if (act == "b") { st_open_ = false; st_game_sel_ = 0; return true; }
            if (act == "down") { st_game_sel_ = (st_game_sel_ + 1) % total; st_game_scroll_ = st_game_sel_; return true; }
            if (act == "up") { st_game_sel_ = (st_game_sel_ + total - 1) % total; st_game_scroll_ = st_game_sel_; return true; }
            if (act == "a") {
                if (st_game_sel_ == 0) {
                    target_drive_ = st_sel_;
                    st_open_ = false;
                } else if (st_game_sel_ - 1 < int(rows.size())) {
                    open_storage_action_sheet(rows[size_t(st_game_sel_ - 1)]);
                }
                return true;
            }
            return act == "left" || act == "right" || act == "x" || act == "y" || act == "lb" || act == "rb" || act == "menu" || act == "l3" || act == "backspace";
        }

        const int nroots = int(drives_.size());
        st_sel_ = ui_nav::storage_drive_clamp(st_sel_, nroots);
        if (act == "b") { screen_ = Screen::Library; return true; }
        if (act == "left") { ui_nav::lateral(focus_, 0, true); return true; }
        if (act == "down") { ui_nav::storage_drive_move(st_sel_, nroots, true); return true; }
        if (act == "up") { ui_nav::storage_drive_move(st_sel_, nroots, false); return true; }
        if (act == "a" && nroots > 0) {
            st_open_ = true;
            st_game_sel_ = 0;
            st_game_scroll_ = 0;
            return true;
        }
        return act == "right" || act == "x" || act == "y" || act == "lb" || act == "rb" || act == "menu" || act == "l3" || act == "backspace";
    }

    bool handle_signin_action(const std::string& act) {
        if (act == "b") {
            screen_ = Screen::Library;
            return true;
        }
        if (act == "a") {
            ++signin_gen_;
            signin_timer_sec_ = 270;
            signin_status_ = "Code refreshed - scan with your phone";
            return true;
        }
        if (act == "x" && signin_store_ == store::StoreKind::Epic) {
            epic_pair_fallback_ = !epic_pair_fallback_;
            ++signin_gen_;
            return true;
        }
        return act == "up" || act == "down" || act == "left" || act == "right" || act == "y" || act == "lb" ||
               act == "rb" || act == "menu" || act == "l3" || act == "backspace";
    }

    ui_launcher::SidebarVM build_sidebar_vm(std::string& dl_name_buf, std::string& dl_status_buf) const {
        ui_launcher::SidebarVM sb;
        sb.persona = persona_.c_str();
        sb.persona_source = persona_source_.c_str();
        sb.session_hint = store_signed_in_[0] ? "" : "Sign in required";
        sb.all_count = count_all_games();
        sb.installed_count = count_installed_games();
        sb.queue_count = int(queued_dls_.size());
        if (!drives_.empty() && target_drive_ >= 0 && target_drive_ < int(drives_.size())) {
            const DriveEntry& d = drives_[size_t(target_drive_)];
            sb.free_gb_x10 = int((double(d.free_bytes) * 10.0 / 1073741824.0) + 0.5);
            sb.used_pct = d.total_bytes
                              ? std::max(0, std::min(100, int(100.0 - 100.0 * double(d.free_bytes) / double(d.total_bytes))))
                              : 0;
        }
        sb.active = screen_ == Screen::Queue   ? ui_nav::kSidebarQueue :
                    screen_ == Screen::Storage ? -1 :
                                                 view_;
        sb.focus = focus_ == ui_nav::Focus::sidebar ? sidebar_ : -1;
        sb.search_query = search_.query.c_str();
        sb.profile_focus = (sb.focus == ui_nav::kSidebarProfile);
        sb.disk_focus = (sb.focus == ui_nav::kSidebarStorage);
        sb.disk_active = (screen_ == Screen::Storage);

        dl_name_buf.clear();
        dl_status_buf.clear();
        if (active_dl_.active) {
            dl_name_buf = active_dl_.name;
            sb.dl_pct = active_dl_.pct;
            char b[48];
            std::snprintf(b, sizeof b, "%.1f MB/s", active_dl_.speed_mb_s);
            dl_status_buf = b;
        }
        sb.dl_name = dl_name_buf.c_str();
        sb.dl_status = dl_status_buf.c_str();
        for (int i = 0; i < ui_nav::kSidebarStoreCount; ++i) {
            sb.store_counts[i] = count_store_games(static_cast<store::StoreKind>(i));
        }
        return sb;
    }

    void render_options_sheet(ui::Canvas& c) const {
        if (options_game_idx_ < 0 || options_game_idx_ >= int(games_.size())) return;
        const GameEntry& g = games_[size_t(options_game_idx_)];
        std::string sub;
        if (g.installed) {
            std::string where = "Internal";
            for (const auto& d : drives_)
                if (d.root == g.root) { where = d.name; break; }
            sub = storage_roots::size_text(g.size_bytes) + " \xC2\xB7 " + where;
        } else {
            sub = "Not installed";
        }
        std::vector<const char*> labels, reasons;
        for (const auto& s : options_labels_) labels.push_back(s.c_str());
        for (const auto& s : options_reasons_) reasons.push_back(s.c_str());
        ui_launcher::ActionSheetVM a;
        a.title = g.name.c_str();
        a.subtitle = sub.c_str();
        a.labels = labels.data();
        a.reasons = reasons.data();
        a.n = int(labels.size());
        a.sel = options_sel_;
        ui_launcher::draw_action_sheet(c, font_, a, !guide_open_);
    }

    void render_accounts_sheet(ui::Canvas& c) const {
        const std::string steam_name = store_signed_in_[0] ? (steam_local_mode_ ? "Local Steam" : "Steam Demo") : "Sign in to Steam";
        const std::string steam_src = store_signed_in_[0] ? "Steam" : "Not signed in";
        const char* names[2] = {persona_.c_str(), steam_name.c_str()};
        const char* sources[2] = {persona_source_.c_str(), steam_src.c_str()};
        const ui::Image avatars[2] = {};

        std::string extra_labels_s[ui_nav::kAccountStoreRows];
        std::string extra_status_s[ui_nav::kAccountStoreRows];
        const char* extra_labels[ui_nav::kAccountStoreRows];
        const char* extra_status[ui_nav::kAccountStoreRows];
        const store::StoreKind others[ui_nav::kAccountStoreRows] = {
            store::StoreKind::Epic, store::StoreKind::Gog, store::StoreKind::Amazon};
        for (int i = 0; i < ui_nav::kAccountStoreRows; ++i) {
            const char* lbl = store::store_label(others[i]);
            const bool on = store_signed_in_[static_cast<size_t>(others[i])];
            extra_labels_s[i] = ui_nav::account_store_label(lbl, on);
            extra_status_s[i] = on ? "Demo Account" : "Not signed in";
            extra_labels[i] = extra_labels_s[i].c_str();
            extra_status[i] = extra_status_s[i].c_str();
        }

        ui_launcher::AccountVM v;
        v.names = names;
        v.sources = sources;
        v.avatars = avatars;
        v.n = 2;
        v.action_label = ui_nav::account_steam_label(store_signed_in_[0]);
        v.extra_labels = extra_labels;
        v.extra_status = extra_status;
        v.extra = ui_nav::kAccountStoreRows;
        v.sel = accounts_sel_;
        ui_launcher::draw_accounts_sheet(c, font_, v, !guide_open_);
    }

    void render_library(ui::Canvas& c) const {
        std::string dl_name, dl_status;
        const ui_launcher::SidebarVM sb = build_sidebar_vm(dl_name, dl_status);

        const auto vis = visible_games();
        std::vector<std::string> store_tags(vis.size());
        std::vector<ui_launcher::TileVM> tiles(vis.size());
        for (size_t i = 0; i < vis.size(); ++i) {
            const GameEntry& g = *vis[i];
            if (font_.ready() && g.name_w <= 0.0f) {
                g.name_w = font_.measure(ui::Face::Semibold, 22, g.name);
            }
            ui_launcher::TileVM& tv = tiles[i];
            tv.name = g.name.c_str();
            tv.installed = g.installed;
            tv.favorite = g.favorite;
            tv.no_cover = g.no_cover || g.cover_px.empty();
            tv.name_w = g.name_w;
            if (!tv.no_cover) {
                tv.art = ui::Image{g.cover_px.data(), g.cover_w, g.cover_h, g.cover_w};
            }
            if (view_ == ui_nav::kViewFirst && g.store != store::StoreKind::Steam) {
                store_tags[i] = store::store_label(g.store);
                tv.store_tag = store_tags[i].c_str();
            }
        }

        ui_launcher::LibraryVM lib;
        lib.tiles = tiles.empty() ? nullptr : tiles.data();
        lib.tile_count = int(tiles.size());
        lib.sel = game_library::clamp_selection(grid_sel_, tiles.size());
        lib.top_row = grid_top_;
        lib.focus_tile = (focus_ == ui_nav::Focus::grid);
        lib.cols = ui_launcher::kGridCols;
        const std::string sort_label = std::string("Sort by ") + ui_launcher::kSortOptions[sort_mode_];
        lib.sort_label = sort_label.c_str();
        const bool searching = !search_.query.empty();
        const size_t total = size_t(std::max(0, count_all_games()));
        const std::string count_label = game_library::count_label(vis.size(), total, searching);
        lib.count_label = count_label.c_str();
        lib.header_focus = hdr_focus_;
        lib.sort_open = sort_open_;
        lib.sort_focus = sort_focus_;
        lib.filters_open = filters_open_;
        lib.filters_focus = filters_focus_;
        lib.filter_playable = filter_playable_;
        lib.filter_favorites = filter_favorites_;
        bool filter_on[2] = {filter_playable_, filter_favorites_};
        lib.filters_active = ui_nav::filters_active(filter_on, 2);
        lib.search_open = search_open_;
        lib.search_key = search_key_;
        lib.query = search_.query.c_str();
        lib.search_caret = search_.caret;
        lib.search_caps = search_.caps;
        lib.t = float(time_s_);

        std::string empty_title, empty_detail, empty_action;
        if (vis.empty()) {
            if (searching) {
                empty_title = "No matching games";
                empty_detail = "Edit or clear the search filter";
            } else if (ui_nav::is_store_view(view_)) {
                const store::StoreKind sk = static_cast<store::StoreKind>(ui_nav::view_store_index(view_));
                const char* nm = store::store_label(sk);
                if (!store_signed_in_[static_cast<size_t>(sk)]) {
                    empty_title = std::string("Sign in to ") + nm + " with QR code";
                    empty_detail = "Press A to sign in";
                    empty_action = "SIGN IN WITH QR";
                } else {
                    empty_title = std::string("No ") + nm + " games found";
                    empty_detail = "Try switching tabs or clearing filters";
                }
            } else if (!store_signed_in_[0]) {
                empty_title = "No Steam account";
                empty_detail = "Open Profile in the sidebar to sign in";
            } else {
                empty_title = "No games in this view";
                empty_detail = "Try another sidebar view or clear filters";
            }
        }
        lib.empty_title = empty_title.c_str();
        lib.empty_detail = empty_detail.c_str();
        lib.empty_action = empty_action.c_str();

        const bool base_hints = !guide_open_ && !(options_open_ || accounts_open_ || logout_confirm_open_);
        ui_launcher::draw_library(c, font_, sb, lib, base_hints);

        if (options_open_) render_options_sheet(c);
        if (accounts_open_) render_accounts_sheet(c);
        if (logout_confirm_open_) {
            ui_launcher::LogoutVM lo;
            lo.focus_yes = logout_yes_;
            const std::string title = std::string("Log out of ") + store::store_label(logout_store_) + "?";
            lo.title = title.c_str();
            if (logout_store_ == store::StoreKind::Amazon) {
                lo.note = "This console's registration is removed from your Amazon account too.";
            }
            ui_launcher::draw_logout_sheet(c, font_, lo);
        }
    }

    void render_detail(ui::Canvas& c) const {
        if (detail_game_idx_ < 0 || detail_game_idx_ >= int(games_.size())) return;
        const GameEntry& gm = games_[size_t(detail_game_idx_)];
        const bool is_steam = gm.store == store::StoreKind::Steam;
        const bool down = is_steam && active_dl_.active && active_dl_.appid == gm.appid;
        const bool queued = is_steam && !down && is_queued_appid(gm.appid);
        const float pct = down ? active_dl_.pct : 0.0f;

        const std::string sub = gm.developer.empty() ? gm.genres : (gm.developer + "  \xC2\xB7  " + gm.genres);
        const std::string played = gm.playtime_minutes > 0 ? playtime::format_minutes(gm.playtime_minutes) : "Not played yet";
        const std::string ach_str = std::to_string(ach_store_.unlocked()) + " / " + std::to_string(ach_store_.total());
        std::string status_str;
        if (!is_steam) {
            status_str = "Install support coming next";
        } else if (down) {
            char b[48];
            std::snprintf(b, sizeof b, "Downloading %.0f%%", pct * 100.0f);
            status_str = b;
        } else if (queued) {
            status_str = "Queued...";
        } else {
            status_str = gm.installed ? "Installed" : "Not installed";
        }

        const std::string size_str = gm.size_bytes > 0 ? storage_roots::size_text(gm.size_bytes) : "Unknown";
        std::string loc_str = "Not installed";
        if (gm.installed) {
            loc_str = "Internal storage";
            for (const auto& d : drives_)
                if (d.root == gm.root) { loc_str = d.name; break; }
        }
        char cloud_short[64];
        ui_launcher::cloud_saves_short(cloud_short, sizeof cloud_short,
                                       gm.installed ? gm.cloud_saves_text.c_str() : "Not installed");

        ui_launcher::GameVM g;
        g.title = gm.name.c_str();
        g.subtitle = sub.c_str();
        g.time_played = played.c_str();
        g.achievements = is_steam ? ach_str.c_str() : "Not tracked yet";
        g.last_played = gm.last_played_text.c_str();
        g.install_status = status_str.c_str();
        g.install_ok = gm.installed;
        g.favorite = gm.favorite;
        g.game_size = size_str.c_str();
        g.location = loc_str.c_str();
        g.last_updated = gm.last_updated_text.c_str();
        g.cloud_saves = cloud_short;
        g.about = gm.about.c_str();
        g.players = "1";
        g.language = "English";
        g.primary.installed = gm.installed;
        g.primary.broken = gm.broken;
        g.primary.download = down ? detail_input::Download::running
                           : queued ? detail_input::Download::queued
                                    : detail_input::Download::none;
        g.primary.install_pct = pct;
        g.install_pct = pct;
        if (!is_steam) {
            g.primary_text = "COMING SOON";
            g.primary_hint_text = "Not available yet";
        }
        g.focus = detail_focus_;
        g.primary_focus = (detail_focus_ == 0);
        g.no_cover = gm.no_cover || gm.cover_px.empty();
        if (!g.no_cover && !gm.cover_px.empty()) {
            g.has_art = true;
            g.art = ui::Image{gm.cover_px.data(), gm.cover_w, gm.cover_h, gm.cover_w};
        }
        if (!g.no_cover && !gm.hero_px.empty()) {
            g.has_hero = true;
            g.hero = ui::Image{gm.hero_px.data(), gm.hero_w, gm.hero_h, gm.hero_w};
        }
        std::string ach_sub_buf;
        if (is_steam && !ach_snapshot_.empty()) {
            g.achievement = ach_snapshot_[0].name.c_str();
            ach_sub_buf = ach_snapshot_[0].unlocked ? ("Unlocked " + ach_snapshot_[0].earned) : "Locked";
            g.achievement_sub = ach_sub_buf.c_str();
            g.progress_pct = ach_store_.total() > 0 ? float(ach_store_.unlocked()) / float(ach_store_.total()) : 0.0f;
        }

        const bool base_hints = !guide_open_ && !(options_open_ || picker_.open || delete_confirm_open_ || cloud_open_);
        ui_launcher::draw_game(c, font_, g, base_hints);
        if (!detail_note_.empty()) {
            ui_launcher::draw_game_note(c, font_, g, detail_note_.c_str());
        }

        if (picker_.open) {
            std::vector<const char*> labels, notes;
            std::vector<char> selectable;
            for (const auto& opt : picker_.rows) {
                labels.push_back(opt.label.c_str());
                const char* note = launch_target::arch_note(opt.arch);
                notes.push_back(note ? note : (opt.arch == launch_target::arch64 ? "64-bit" : ""));
                selectable.push_back(opt.selectable ? 1 : 0);
            }
            const std::string psub = gm.name + " offers more than one run option";
            ui_launcher::PickerVM pv;
            pv.subtitle = psub.c_str();
            pv.labels = labels.data();
            pv.notes = notes.data();
            pv.selectable = selectable.data();
            pv.n = int(labels.size());
            pv.sel = picker_.sel;
            pv.note = picker_.note.c_str();
            ui_launcher::draw_picker_sheet(c, font_, pv);
        }
        if (options_open_) render_options_sheet(c);
        if (delete_confirm_open_) {
            const std::string title = "Delete " + gm.name + "?";
            const std::string body = "Frees " + size_str + " on this console. Saves are kept.";
            ui_launcher::DeleteVM dv;
            dv.title = title.c_str();
            dv.body = body.c_str();
            dv.focus_delete = delete_yes_;
            ui_launcher::draw_delete_sheet(c, font_, dv);
        }
        if (cloud_open_) {
            const std::string synced = "Last synced \xC2\xB7 " + gm.cloud_saves_text + " \xC2\xB7 No conflicts";
            ui_launcher::CloudSlotVM slots[2] = {
                {"Slot 1 \xC2\xB7 Autosave", gm.cloud_saves_text.c_str()},
                {"Slot 2 \xC2\xB7 Manual save", "10 Nov 2026 \xC2\xB7 1.1 MB"},
            };
            ui_launcher::CloudOptVM opts[3] = {
                {"Sync now", "", true},
                {"Use the cloud copy", "", false},
                {"Keep this console's copy", "", false},
            };
            ui_launcher::CloudVM cv;
            cv.synced = synced.c_str();
            cv.slots = slots;
            cv.slot_count = 2;
            cv.opts = opts;
            cv.opt_count = 3;
            cv.focus_opt = cloud_focus_;
            ui_launcher::draw_cloud_sheet(c, font_, cv);
        }
    }

    void render_launch_banner(ui::Canvas& c) const {
        if (detail_game_idx_ < 0 || detail_game_idx_ >= int(games_.size())) return;
        const GameEntry& gm = games_[size_t(detail_game_idx_)];
        ui_launcher::LaunchBannerVM lv;
        lv.title = gm.name.c_str();
        lv.status = "Launching...";
        if (!gm.no_cover && !gm.hero_px.empty()) lv.art = ui::Image{gm.hero_px.data(), gm.hero_w, gm.hero_h, gm.hero_w};
        lv.phase = float(std::fmod(time_s_ * 0.5, 1.0));
        lv.cancellable = ui_nav::launch_cancel_allowed(launch_phase_) && !guide_open_;
        ui_launcher::draw_launch_banner(c, font_, lv);
    }

    void render_queue(ui::Canvas& c) const {
        std::string dl_name, dl_status;
        const ui_launcher::SidebarVM sb = build_sidebar_vm(dl_name, dl_status);

        std::vector<std::string> row_statuses;
        std::vector<ui_launcher::QueueRowVM> rows;
        auto push_entry = [&](const DownloadEntry& d, bool busy) {
            char st[96];
            if (busy) {
                std::snprintf(st, sizeof st, "Downloading  \xC2\xB7  %.0f%%  \xC2\xB7  %.1f MB/s",
                              d.pct * 100.0f, d.speed_mb_s);
            } else {
                std::snprintf(st, sizeof st, "Queued");
            }
            row_statuses.emplace_back(st);
            ui_launcher::QueueRowVM qr;
            qr.name = d.name.c_str();
            qr.status = row_statuses.back().c_str();
            qr.pct = busy ? d.pct : 0.0f;
            qr.busy = busy;
            qr.paused = d.paused;
            const int gi = find_game_by_appid(d.appid);
            if (gi >= 0 && !games_[size_t(gi)].no_cover && !games_[size_t(gi)].cover_px.empty()) {
                const GameEntry& g = games_[size_t(gi)];
                qr.cover = ui::Image{g.cover_px.data(), g.cover_w, g.cover_h, g.cover_w};
            }
            rows.push_back(qr);
        };
        // Reserve first so row_statuses pointers remain valid
        row_statuses.reserve((active_dl_.active ? 1u : 0u) + queued_dls_.size());
        if (active_dl_.active) push_entry(active_dl_, true);
        for (const auto& qd : queued_dls_) push_entry(qd, false);

        ui_launcher::QueueVM qvm;
        qvm.auto_update = auto_update_;
        qvm.rows = rows.empty() ? nullptr : rows.data();
        qvm.row_count = int(rows.size());
        qvm.updates = nullptr;
        qvm.update_count = 0;
        qvm.focus = (focus_ == ui_nav::Focus::grid) ? queue_sel_ : -1;
        ui_launcher::draw_download_queue(c, font_, sb, qvm, !guide_open_);
        if (rows.empty()) {
            ui_launcher::text(c, font_, ui::Face::Regular, 24, 524, 340, "No downloads.", ui::theme::textDim);
            ui_launcher::text(c, font_, ui::Face::Regular, 22, 524, 748, "No updates available.", ui::theme::textDim);
        }
    }

    void render_storage(ui::Canvas& c) const {
        std::string dl_name, dl_status;
        const ui_launcher::SidebarVM sb = build_sidebar_vm(dl_name, dl_status);

        std::vector<std::string> drive_details(drives_.size());
        std::vector<ui_launcher::StorageDriveVM> drive_vms(drives_.size());
        for (size_t i = 0; i < drives_.size(); ++i) {
            const DriveEntry& d = drives_[i];
            const int pct = d.total_bytes
                                ? std::max(0, std::min(100, int(100.0 - 100.0 * double(d.free_bytes) / double(d.total_bytes))))
                                : 0;
            drive_details[i] = std::to_string(pct) + "% used of " + storage_roots::size_text(d.total_bytes);
            drive_vms[i].title = d.name.c_str();
            drive_vms[i].detail = drive_details[i].c_str();
            drive_vms[i].used_pct = pct;
            drive_vms[i].install_target = (int(i) == target_drive_);
            drive_vms[i].focused = (focus_ == ui_nav::Focus::grid && int(i) == st_sel_);
        }

        std::vector<std::string> game_sizes;
        std::vector<ui_launcher::StorageGameVM> game_vms;
        if (st_open_) {
            const auto idxs = storage_drive_game_indices(st_sel_);
            game_sizes.reserve(1 + idxs.size());
            game_vms.reserve(1 + idxs.size());
            game_sizes.emplace_back("");
            game_vms.push_back({"Use for new installs", "", focus_ == ui_nav::Focus::grid && st_game_sel_ == 0});
            for (size_t i = 0; i < idxs.size(); ++i) {
                const GameEntry& gm = games_[size_t(idxs[i])];
                game_sizes.push_back(storage_roots::size_text(gm.size_bytes));
                game_vms.push_back({gm.name.c_str(), game_sizes.back().c_str(),
                                    focus_ == ui_nav::Focus::grid && st_game_sel_ == int(i + 1)});
            }
        }

        ui_launcher::StorageVM st;
        st.drives = drive_vms.empty() ? nullptr : drive_vms.data();
        st.n_drives = int(drive_vms.size());
        st.open_drive = st_open_ ? st_sel_ : -1;
        st.drive_title = (st_open_ && st_sel_ >= 0 && st_sel_ < int(drives_.size())) ? drives_[size_t(st_sel_)].name.c_str() : "Drive";
        st.games = game_vms.empty() ? nullptr : game_vms.data();
        st.n_games = int(game_vms.size());
        st.game_scroll = st_game_scroll_;

        const bool base_hints = !guide_open_ && !(st_action_open_ || move_sheet_open_ || st_delete_open_);
        ui_launcher::draw_storage(c, font_, sb, st, base_hints);

        if (st_action_open_ && st_action_game_idx_ >= 0 && st_action_game_idx_ < int(games_.size())) {
            const GameEntry& gm = games_[size_t(st_action_game_idx_)];
            const std::string sub = storage_roots::size_text(gm.size_bytes) + " \xC2\xB7 " +
                                    (st_sel_ >= 0 && st_sel_ < int(drives_.size()) ? drives_[size_t(st_sel_)].name : "Drive");
            std::vector<const char*> labels, reasons;
            for (const auto& s : st_action_labels_) labels.push_back(s.c_str());
            for (const auto& s : st_action_reasons_) reasons.push_back(s.c_str());
            ui_launcher::ActionSheetVM a;
            a.title = gm.name.c_str();
            a.subtitle = sub.c_str();
            a.labels = labels.data();
            a.reasons = reasons.data();
            a.n = int(labels.size());
            a.sel = st_action_sel_;
            ui_launcher::draw_action_sheet(c, font_, a, !guide_open_);
        } else if (move_sheet_open_) {
            const std::string det = "Moving to " + move_dst_name_;
            ui_launcher::ProgressSheetVM ps;
            ps.title = move_title_.c_str();
            ps.detail = det.c_str();
            ps.pct = move_pct_;
            ps.cancel_focus = true;
            ui_launcher::draw_progress_sheet(c, font_, ps, !guide_open_);
        } else if (st_delete_open_ && st_delete_game_idx_ >= 0 && st_delete_game_idx_ < int(games_.size())) {
            const GameEntry& gm = games_[size_t(st_delete_game_idx_)];
            const std::string title = "Delete " + gm.name + "?";
            ui_launcher::DeleteVM dv;
            dv.title = title.c_str();
            dv.body = "Removes the game files from this console. Saves are kept.";
            dv.focus_delete = st_delete_yes_;
            ui_launcher::draw_delete_sheet(c, font_, dv);
        }
    }

    void render_signin(ui::Canvas& c) const {
        const char* store_name = store::store_label(signin_store_);
        const std::string title = std::string("Sign in to ") + store_name;
        char timer[64];
        std::snprintf(timer, sizeof timer, "The code refreshes in %d:%02d",
                      signin_timer_sec_ / 60, signin_timer_sec_ % 60);

        ui_launcher::SignVM s;
        s.qr_size = detail::kQrSize;
        if (signin_store_ == store::StoreKind::Epic) {
            s.qr = detail::kQrEpic;
            s.qr_count = int(sizeof(detail::kQrEpic) / sizeof(detail::kQrEpic[0]));
            s.user_code = epic_pair_fallback_ ? "" : "ABCD-1234";
            s.alt_hint = epic_pair_fallback_ ? "LAN pairing active - enter code on phone" : "X  Browser code fallback";
        } else if (signin_store_ == store::StoreKind::Gog) {
            s.qr = detail::kQrGog;
            s.qr_count = int(sizeof(detail::kQrGog) / sizeof(detail::kQrGog[0]));
            s.alt_hint = "Phone and PC must be on the same network";
        } else if (signin_store_ == store::StoreKind::Amazon) {
            s.qr = detail::kQrAmazon;
            s.qr_count = int(sizeof(detail::kQrAmazon) / sizeof(detail::kQrAmazon[0]));
            s.alt_hint = "Phone and PC must be on the same network";
        } else {
            s.qr = detail::kQrSteam;
            s.qr_count = int(sizeof(detail::kQrSteam) / sizeof(detail::kQrSteam[0]));
            s.alt_hint = "";
        }
        s.store_name = store_name;
        s.title = title.c_str();
        s.status = signin_status_.c_str();
        s.timer = timer;
        s.persona = "Not signed in";
        s.avatar_letter = "P";
        s.clock = "04:55 pm";
        s.refresh_focused = true;
        ui_launcher::draw_signin(c, font_, s);
    }

    void render_guide_overlay(ui::Canvas& c, uint32_t* fb, int stride) {
        sync_ach_snapshot();
        for (int y = 0; y < kHeight; ++y) {
            ui_guide::dim_row(reinterpret_cast<uint8_t*>(fb + size_t(y) * size_t(stride)), kWidth, 45);
        }
        const int cw = int(ui_guide::kCardW);
        const int ch = int(ui_guide::kCardH);
        const int cx0 = int(ui_guide::kCardX);
        const int cy0 = int(ui_guide::kCardY);
        std::vector<uint32_t> dimmed(size_t(cw) * size_t(ch), ui::theme::page);
        for (int y = 0; y < ch; ++y) {
            std::copy_n(fb + size_t(cy0 + y) * size_t(stride) + cx0, cw, dimmed.data() + size_t(y) * size_t(cw));
        }
        ui_guide::draw_guide(c, font_, guide_model_, dimmed.data());
    }

    void render_fps_overlay(uint32_t* fb, int stride) const {
        const int fw = 240;
        const int fh = guide_model_.graphOn ? 108 : 44;
        std::vector<uint32_t> fbuf(size_t(fw) * size_t(fh), 0);
        ui::Canvas fc(fbuf.data(), fw, fh, fw);
        ui_guide::draw_fps_counter(fc, font_, fps_value_, guide_model_.graphOn, 1.0f,
                                   fps_history_.data(), unsigned(fps_history_.size()), fps_hist_head_);
        const int fx0 = kWidth - fw - 32;
        const int fy0 = 24;
        for (int y = 0; y < fh; ++y) {
            uint32_t* drow = fb + size_t(fy0 + y) * size_t(stride) + fx0;
            const uint32_t* srow = fbuf.data() + size_t(y) * size_t(fw);
            for (int x = 0; x < fw; ++x) {
                const unsigned a = (srow[x] >> 24) & 0xFFu;
                if (a) drow[x] = ui::Canvas::blend(drow[x], srow[x], a);
            }
        }
    }

    enum class OptKind { Favorite, Move, Cloud, Delete, Location, Cancel };

    std::vector<uint8_t> reg_ttf_;
    std::vector<uint8_t> semi_ttf_;
    std::vector<uint8_t> bold_ttf_;
    ui::Font font_;

    std::vector<GameEntry> games_;
    std::vector<DriveEntry> drives_;
    bool store_signed_in_[4] = {true, true, true, false};
    bool steam_local_mode_ = false;
    std::string persona_ = "Player One";
    std::string persona_source_ = "Local";

    Screen screen_ = Screen::Library;
    int view_ = ui_nav::kViewFirst;
    ui_nav::Focus focus_ = ui_nav::Focus::grid;
    int sidebar_ = ui_nav::kViewFirst;
    int grid_sel_ = 0;
    int grid_top_ = 0;
    int hdr_focus_ = -1;
    bool sort_open_ = false;
    int sort_focus_ = 0;
    int sort_mode_ = ui_nav::kSortAlphabetical;
    bool filters_open_ = false;
    int filters_focus_ = 0;
    bool filter_playable_ = false;
    bool filter_favorites_ = false;
    bool search_open_ = false;
    int search_key_ = 0;
    ui_nav::SearchState search_;

    bool accounts_open_ = false;
    int accounts_sel_ = 0;
    bool logout_confirm_open_ = false;
    bool logout_yes_ = false;
    store::StoreKind logout_store_ = store::StoreKind::Steam;

    bool options_open_ = false;
    int options_sel_ = 0;
    int options_game_idx_ = -1;
    std::vector<std::string> options_labels_;
    std::vector<std::string> options_reasons_;
    std::vector<OptKind> options_kinds_;
    std::vector<int> options_dst_;

    int detail_game_idx_ = -1;
    int detail_focus_ = 0;
    bool delete_confirm_open_ = false;
    bool delete_yes_ = false;
    bool cloud_open_ = false;
    int cloud_focus_ = 0;
    launch_picker::State picker_;
    bool launch_banner_open_ = false;
    int launch_phase_ = 0;
    std::string detail_note_;
    double detail_dl_since_start_ = 1e9;

    DownloadEntry active_dl_;
    std::vector<DownloadEntry> queued_dls_;
    bool auto_update_ = true;
    int queue_sel_ = 0;

    int target_drive_ = 0;
    int st_sel_ = 0;
    bool st_open_ = false;
    int st_game_sel_ = 0;
    int st_game_scroll_ = 0;
    bool st_action_open_ = false;
    int st_action_sel_ = 0;
    int st_action_game_idx_ = -1;
    std::vector<std::string> st_action_labels_;
    std::vector<std::string> st_action_reasons_;
    std::vector<int> st_action_dst_;
    bool move_sheet_open_ = false;
    int move_pct_ = 0;
    std::string move_title_;
    std::string move_dst_name_;
    int move_game_idx_ = -1;
    int move_dst_drive_ = -1;
    bool st_delete_open_ = false;
    bool st_delete_yes_ = false;
    int st_delete_game_idx_ = -1;

    store::StoreKind signin_store_ = store::StoreKind::Steam;
    int signin_timer_sec_ = 255;
    int signin_gen_ = 0;
    bool epic_pair_fallback_ = false;
    std::string signin_status_ = "Waiting for approval";

    bool guide_open_ = false;
    ui_guide::Model guide_model_;
    ui_guide::AchievementStore ach_store_;
    std::vector<ui_guide::AchievementView> ach_snapshot_;
    unsigned ach_gen_ = 0;
    ui_guide::Toast active_toast_;
    std::vector<float> fps_history_ = std::vector<float>(120, 16.67f);
    unsigned fps_hist_head_ = 0;
    float fps_value_ = 60.0f;

    double time_s_ = 1.0;
    bool quit_requested_ = false;
};

}  // namespace pc_ui
