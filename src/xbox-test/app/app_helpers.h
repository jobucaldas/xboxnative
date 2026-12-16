// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Pure non-WinRT helpers shared by the launcher and its native unit tests:
// UTF-8 clipping, base64url/JWT sub parsing, aspect-fit image sizing,
// countdown formatting, and relative-path sanitization
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <utility>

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
    for (unsigned char c : line) {
        if (c < 32 || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|') {
            bad = true;
            break;
        }
    }
    if (bad) { out.clear(); return RelPathStatus::rejected; }
    out = std::move(line);
    return RelPathStatus::ok;
}

}  // namespace app_helpers
