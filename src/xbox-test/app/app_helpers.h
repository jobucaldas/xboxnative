// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Pure non-WinRT helpers shared by the launcher and its native unit tests:
// UTF-8 clipping, base64url/JWT sub parsing, aspect-fit image sizing,
// countdown formatting, path sanitization, config/token parsing, scan codes,
// and QR run encoding
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

namespace app_helpers {

// Truncates `s` to at most `n` bytes at a UTF-8 character boundary with U+2026 ellipsis when cut
inline std::string clip(const std::string& s, size_t n) {
    if (s.size() <= n) return s;
    size_t cut = n >= 3 ? n - 3 : 0;   // room for the 3-byte ellipsis
    while (cut > 0 && (static_cast<unsigned char>(s[cut]) & 0xC0) == 0x80) --cut;
    return s.substr(0, cut) + "\xE2\x80\xA6";
}

// Decodes a base64 or base64url string, ignoring padding and unknown characters
inline std::string unb64url(const std::string& s) {
    std::string o;
    uint32_t acc = 0;
    int bits = 0;
    for (char c : s) {
        const int v = (c >= 'A' && c <= 'Z') ? c - 'A'
                    : (c >= 'a' && c <= 'z') ? c - 'a' + 26
                    : (c >= '0' && c <= '9') ? c - '0' + 52
                    : (c == '+' || c == '-') ? 62
                    : (c == '/' || c == '_') ? 63
                    : -1;
        if (v < 0) continue;
        acc = (acc << 6) | static_cast<uint32_t>(v);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            o += static_cast<char>((acc >> bits) & 255);
        }
    }
    return o;
}

// Extracts the string "sub" claim from a JWT's base64url payload segment
inline std::string jwt_sub(const std::string& jwt) {
    const size_t a = jwt.find('.');
    if (a == std::string::npos) return {};
    const size_t b = jwt.find('.', a + 1);
    if (b == std::string::npos) return {};
    const std::string p = unb64url(jwt.substr(a + 1, b - a - 1));
    const size_t k = p.find("\"sub\"");
    if (k == std::string::npos) return {};
    const size_t q1 = p.find('"', k + 5);
    const size_t q2 = q1 == std::string::npos ? q1 : p.find('"', q1 + 1);
    if (q2 == std::string::npos) return {};
    return p.substr(q1 + 1, q2 - q1 - 1);
}

// Computes aspect-preserving target dimensions clamped inside [1..maxW] x [1..maxH]; returns false if non-positive
inline bool fit_dimensions(uint32_t srcW, uint32_t srcH, int maxW, int maxH,
                           uint32_t& outW, uint32_t& outH) {
    if (srcW == 0 || srcH == 0 || maxW <= 0 || maxH <= 0) return false;
    const double sx = static_cast<double>(maxW) / static_cast<double>(srcW);
    const double sy = static_cast<double>(maxH) / static_cast<double>(srcH);
    const double s = sx < sy ? sx : sy;
    const int w = static_cast<int>(srcW * s);
    const int h = static_cast<int>(srcH * s);
    outW = static_cast<uint32_t>(w > 1 ? w : 1);
    outH = static_cast<uint32_t>(h > 1 ? h : 1);
    return true;
}

// Formats the QR code expiry countdown as "The code refreshes in M:SS"
inline std::string format_refresh_countdown(double secondsLeft) {
    const int secs = (secondsLeft > 0.0 && secondsLeft < 1e9) ? static_cast<int>(secondsLeft) : 0;
    char buf[48];
    std::snprintf(buf, sizeof buf, "The code refreshes in %d:%02d", secs / 60, secs % 60);
    return buf;
}

enum class RelPathStatus { empty, ok, rejected };

// Validates and normalizes a relative mkdirs.txt path (converting '/' to '\')
inline RelPathStatus sanitize_rel_path(std::string line, std::string& out) {
    while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) line.pop_back();
    size_t st = 0;
    while (st < line.size() && (line[st] == ' ' || line[st] == '\t')) ++st;
    line = line.substr(st);
    if (line.empty()) { out.clear(); return RelPathStatus::empty; }
    for (char& c : line) if (c == '/') c = '\\';
    bool bad = line.size() > 240 || line[0] == '\\' ||
               line.find(':') != std::string::npos || line.find("..") != std::string::npos;
    for (char ch : line) {
        const unsigned char c = static_cast<unsigned char>(ch);
        if (c < 32 || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|') {
            bad = true;
            break;
        }
    }
    if (bad) { out.clear(); return RelPathStatus::rejected; }
    out = std::move(line);
    return RelPathStatus::ok;
}

// Parses "refresh[\naccess]" token file contents; returns true when refresh looks valid (> 20 chars)
inline bool parse_token_pair(const std::string& text, std::string& refresh, std::string& access) {
    const size_t nl = text.find('\n');
    refresh = text.substr(0, nl);
    access = nl == std::string::npos ? std::string() : text.substr(nl + 1);
    while (!access.empty() && (access.back() == '\n' || access.back() == '\r')) access.pop_back();
    return refresh.size() > 20;
}

// Extracts unsigned decimal appids separated by any non-digit characters (autodownload.txt)
inline std::vector<uint32_t> parse_autodownload_ids(const std::string& text) {
    std::vector<uint32_t> ids;
    size_t i = 0;
    while (i < text.size()) {
        while (i < text.size() && (text[i] < '0' || text[i] > '9')) ++i;
        size_t j = i;
        while (j < text.size() && text[j] >= '0' && text[j] <= '9') ++j;
        if (j > i) ids.push_back(static_cast<uint32_t>(std::strtoul(text.substr(i, j - i).c_str(), nullptr, 10)));
        i = j;
    }
    return ids;
}

inline bool is_ascii_space(char ch) {
    return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n' || ch == '\v' || ch == '\f';
}

// Splits and trims synthetic cmd.txt lines (up to `maxCommands`, capping normal lines at 40 bytes and authcode at 2048)
inline std::vector<std::string> parse_cmd_lines(const std::string& text, size_t maxCommands = 64) {
    std::vector<std::string> out;
    size_t pos = 0;
    while (pos <= text.size() && out.size() < maxCommands) {
        size_t e = text.find('\n', pos);
        if (e == std::string::npos) e = text.size();
        std::string line = text.substr(pos, e - pos);
        pos = e + 1;
        while (!line.empty() && is_ascii_space(line.back())) line.pop_back();
        size_t st = 0;
        while (st < line.size() && is_ascii_space(line[st])) ++st;
        if (st > 0) line.erase(0, st);
        const size_t limit = line.rfind("authcode ", 0) == 0 ? 2048u : 40u;
        if (line.empty() || line.size() > limit) continue;
        out.push_back(std::move(line));
    }
    return out;
}

// Set-1 PS/2 scan code table used when MapVirtualKeyW is unavailable at runtime
inline unsigned fallback_scan_code(unsigned vk) {
    static const char row1[] = "1234567890";
    static const char qwerty[] = "QWERTYUIOPASDFGHJKLZXCVBNM";
    static const unsigned char qscan[] = {
        0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x18, 0x19,
        0x1E, 0x1F, 0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26,
        0x2C, 0x2D, 0x2E, 0x2F, 0x30, 0x31, 0x32,
    };
    for (unsigned i = 0; i < 10; ++i) if (vk == static_cast<unsigned>(row1[i])) return 0x02u + i;
    for (unsigned i = 0; i < 26; ++i) if (vk == static_cast<unsigned>(qwerty[i])) return qscan[i];
    switch (vk) {
    case 0x1Bu: return 0x01u;     // VK_ESCAPE
    case 0x08u: return 0x0Eu;     // VK_BACK
    case 0x09u: return 0x0Fu;     // VK_TAB
    case 0x0Du: return 0x1Cu;     // VK_RETURN
    case 0x11u: return 0x1Du;     // VK_CONTROL
    case 0x10u: return 0x2Au;     // VK_SHIFT
    case 0x12u: return 0x38u;     // VK_MENU
    case 0x20u: return 0x39u;     // VK_SPACE
    case 0x26u: return 0xE048u;   // VK_UP
    case 0x28u: return 0xE050u;   // VK_DOWN
    case 0x25u: return 0xE04Bu;   // VK_LEFT
    case 0x27u: return 0xE04Du;   // VK_RIGHT
    default: return (vk >= 0x70u && vk <= 0x79u) ? 0x3Bu + (vk - 0x70u) : 0u;   // VK_F1..VK_F10
    }
}

// Run-length encodes dark QR modules row-by-row into `{row, col, width}` spans
template <class QrRunOut, class GetModule>
inline int encode_qr_runs(int size, GetModule&& getModule, QrRunOut* out, int maxRuns) {
    if (size <= 0 || size > 255 || !out || maxRuns <= 0) return 0;
    int count = 0;
    for (int y = 0; y < size && count < maxRuns; ++y) {
        for (int x = 0; x < size && count < maxRuns;) {
            if (!getModule(x, y)) {
                ++x;
                continue;
            }
            int w = 0;
            while (x + w < size && getModule(x + w, y)) ++w;
            out[count++] = {
                static_cast<uint8_t>(y),
                static_cast<uint8_t>(x),
                static_cast<uint8_t>(w > 255 ? 255 : w),
            };
            x += w;
        }
    }
    return count;
}

// Parses optional "shaderdump=N" limit (clamped to 32) from LocalState\d3d11deep.txt
inline unsigned parse_deep_draw_shader_limit(const std::string& text) {
    const size_t at = text.find("shaderdump=");
    if (at == std::string::npos) return 0;
    const char* start = text.c_str() + at + 11;
    char* end = nullptr;
    const unsigned long parsed = std::strtoul(start, &end, 10);
    if (end == start) return 0;
    return static_cast<unsigned>(parsed < 32ul ? parsed : 32ul);
}

inline bool parse_overlay_fps(const std::string& text) {
    return text.find("fps=1") != std::string::npos;
}

inline bool parse_resize_elide_enabled(const std::string& text) {
    return text.find("off") == std::string::npos;
}

struct SwapchainOverrides {
    bool hasBuffers = false;
    uint32_t buffers = 0;
    bool noModeSwitch = false;
    bool sequential = false;
    bool stretch = false;
};

// Parses diagnostic overrides from LocalState\swapchain.txt
inline SwapchainOverrides parse_swapchain_overrides(const std::string& text) {
    SwapchainOverrides o;
    const size_t at = text.find("buffers=");
    if (at != std::string::npos) {
        o.hasBuffers = true;
        o.buffers = static_cast<uint32_t>(std::atoi(text.c_str() + at + 8));
    }
    o.noModeSwitch = text.find("nomodeswitch") != std::string::npos;
    o.sequential = text.find("sequential") != std::string::npos;
    o.stretch = text.find("stretch") != std::string::npos;
    return o;
}

}  // namespace app_helpers
