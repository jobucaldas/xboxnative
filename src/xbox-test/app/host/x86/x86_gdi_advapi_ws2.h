// SPDX-License-Identifier: GPL-3.0-or-later
// Wave 4D PE32 x86 tail routes for gdi32.dll, advapi32.dll, and ws2_32.dll
#pragma once
#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <limits>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>
#include "x86_win32.h"

namespace x86 {

namespace gdi_advapi_ws2_detail {

// Checked guest range validator matching x86_win32.h
inline bool check_range(Cpu& c, uint32_t ptr, uint32_t size, uint32_t prot) {
    if (!size) return ptr != 0;
    if (!ptr || uint64_t(ptr) + size > 0x100000000ull) return false;
    if ((prot & PROT_R) && !c.mem.range_accessible(ptr, size, PROT_R)) return false;
    if ((prot & PROT_W) && !c.mem.range_accessible(ptr, size, PROT_W)) return false;
    return true;
}

inline bool read_cstr_checked(Cpu& c, uint32_t ptr, std::string& out, uint32_t limit = 4096) {
    out.clear();
    if (!ptr) return false;
    for (uint32_t i = 0; i < limit; ++i) {
        if (uint64_t(ptr) + i + 1 > 0x100000000ull || !c.mem.range_accessible(ptr + i, 1, PROT_R)) return false;
        const uint8_t ch = c.mem.r8(ptr + i);
        if (!ch) return true;
        out.push_back(char(ch));
    }
    return false;
}

inline bool read_wstr_checked(Cpu& c, uint32_t ptr, std::u16string& out, uint32_t limit = 4096) {
    out.clear();
    if (!ptr) return false;
    for (uint32_t i = 0; i < limit; ++i) {
        if (uint64_t(ptr) + uint64_t(i + 1) * 2 > 0x100000000ull || !c.mem.range_accessible(ptr + i * 2, 2, PROT_R)) return false;
        const uint16_t ch = uint16_t(c.mem.r(ptr + i * 2, 2));
        if (!ch) return true;
        out.push_back(char16_t(ch));
    }
    return false;
}

inline bool iequals_ascii(const std::string& a, const char* b) {
    size_t i = 0;
    for (; i < a.size() && b[i]; ++i)
        if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i]))) return false;
    return i == a.size() && b[i] == '\0';
}

inline bool iequals_u16_ascii(const std::u16string& a, const char* b) {
    size_t i = 0;
    for (; i < a.size() && b[i]; ++i) {
        const char16_t ch = a[i];
        const char16_t lo = (ch >= u'A' && ch <= u'Z') ? char16_t(ch + 32) : ch;
        const char16_t tb = char16_t(std::tolower(static_cast<unsigned char>(b[i])));
        if (lo != tb) return false;
    }
    return i == a.size() && b[i] == '\0';
}

// 8x8 printable ASCII glyphs (0x20..0x7e) for ExtTextOutW
inline constexpr uint8_t kAscii8x8[95][8] = {
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00},{0x18,0x3C,0x3C,0x18,0x18,0x00,0x18,0x00},{0x36,0x36,0x00,0x00,0x00,0x00,0x00,0x00},
    {0x36,0x36,0x7F,0x36,0x7F,0x36,0x36,0x00},{0x0C,0x3E,0x03,0x1E,0x30,0x1F,0x0C,0x00},{0x00,0x63,0x33,0x18,0x0C,0x66,0x63,0x00},
    {0x1C,0x36,0x1C,0x6E,0x3B,0x33,0x6E,0x00},{0x06,0x06,0x03,0x00,0x00,0x00,0x00,0x00},{0x18,0x0C,0x06,0x06,0x06,0x0C,0x18,0x00},
    {0x06,0x0C,0x18,0x18,0x18,0x0C,0x06,0x00},{0x00,0x66,0x3C,0xFF,0x3C,0x66,0x00,0x00},{0x00,0x0C,0x0C,0x3F,0x0C,0x0C,0x00,0x00},
    {0x00,0x00,0x00,0x00,0x00,0x0C,0x0C,0x06},{0x00,0x00,0x00,0x3F,0x00,0x00,0x00,0x00},{0x00,0x00,0x00,0x00,0x00,0x0C,0x0C,0x00},
    {0x60,0x30,0x18,0x0C,0x06,0x03,0x01,0x00},{0x3E,0x63,0x73,0x7B,0x6F,0x67,0x3E,0x00},{0x0C,0x0E,0x0C,0x0C,0x0C,0x0C,0x3F,0x00},
    {0x1E,0x33,0x30,0x1C,0x06,0x33,0x3F,0x00},{0x1E,0x33,0x30,0x1C,0x30,0x33,0x1E,0x00},{0x38,0x3C,0x36,0x33,0x7F,0x30,0x78,0x00},
    {0x3F,0x03,0x1F,0x30,0x30,0x33,0x1E,0x00},{0x1C,0x06,0x03,0x1F,0x33,0x33,0x1E,0x00},{0x3F,0x33,0x30,0x18,0x0C,0x0C,0x0C,0x00},
    {0x1E,0x33,0x33,0x1E,0x33,0x33,0x1E,0x00},{0x1E,0x33,0x33,0x3E,0x30,0x18,0x0E,0x00},{0x00,0x0C,0x0C,0x00,0x00,0x0C,0x0C,0x00},
    {0x00,0x0C,0x0C,0x00,0x00,0x0C,0x0C,0x06},{0x18,0x0C,0x06,0x03,0x06,0x0C,0x18,0x00},{0x00,0x00,0x3F,0x00,0x00,0x3F,0x00,0x00},
    {0x06,0x0C,0x18,0x30,0x18,0x0C,0x06,0x00},{0x1E,0x33,0x30,0x18,0x0C,0x00,0x0C,0x00},{0x3E,0x63,0x7B,0x7B,0x7B,0x03,0x1E,0x00},
    {0x0C,0x1E,0x33,0x33,0x3F,0x33,0x33,0x00},{0x3F,0x66,0x66,0x3E,0x66,0x66,0x3F,0x00},{0x3C,0x66,0x03,0x03,0x03,0x66,0x3C,0x00},
    {0x1F,0x36,0x66,0x66,0x66,0x36,0x1F,0x00},{0x7F,0x46,0x16,0x1E,0x16,0x46,0x7F,0x00},{0x7F,0x46,0x16,0x1E,0x16,0x06,0x0F,0x00},
    {0x3C,0x66,0x03,0x03,0x73,0x66,0x7C,0x00},{0x33,0x33,0x33,0x3F,0x33,0x33,0x33,0x00},{0x1E,0x0C,0x0C,0x0C,0x0C,0x0C,0x1E,0x00},
    {0x78,0x30,0x30,0x30,0x33,0x33,0x1E,0x00},{0x67,0x66,0x36,0x1E,0x36,0x66,0x67,0x00},{0x0F,0x06,0x06,0x06,0x46,0x66,0x7F,0x00},
    {0x63,0x77,0x7F,0x7F,0x6B,0x63,0x63,0x00},{0x63,0x67,0x6F,0x7B,0x73,0x63,0x63,0x00},{0x1C,0x36,0x63,0x63,0x63,0x36,0x1C,0x00},
    {0x3F,0x66,0x66,0x3E,0x06,0x06,0x0F,0x00},{0x1E,0x33,0x33,0x33,0x3B,0x1E,0x38,0x00},{0x3F,0x66,0x66,0x3E,0x36,0x66,0x67,0x00},
    {0x1E,0x33,0x07,0x0E,0x38,0x33,0x1E,0x00},{0x3F,0x2D,0x0C,0x0C,0x0C,0x0C,0x1E,0x00},{0x33,0x33,0x33,0x33,0x33,0x33,0x3F,0x00},
    {0x33,0x33,0x33,0x33,0x33,0x1E,0x0C,0x00},{0x63,0x63,0x63,0x6B,0x7F,0x77,0x63,0x00},{0x63,0x63,0x36,0x1C,0x1C,0x36,0x63,0x00},
    {0x33,0x33,0x33,0x1E,0x0C,0x0C,0x1E,0x00},{0x7F,0x63,0x31,0x18,0x4C,0x66,0x7F,0x00},{0x1E,0x06,0x06,0x06,0x06,0x06,0x1E,0x00},
    {0x03,0x06,0x0C,0x18,0x30,0x60,0x40,0x00},{0x1E,0x18,0x18,0x18,0x18,0x18,0x1E,0x00},{0x08,0x1C,0x36,0x63,0x00,0x00,0x00,0x00},
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0xFF},{0x0C,0x0C,0x18,0x00,0x00,0x00,0x00,0x00},{0x00,0x00,0x1E,0x30,0x3E,0x33,0x6E,0x00},
    {0x07,0x06,0x06,0x3E,0x66,0x66,0x3B,0x00},{0x00,0x00,0x1E,0x33,0x03,0x33,0x1E,0x00},{0x38,0x30,0x30,0x3E,0x33,0x33,0x6E,0x00},
    {0x00,0x00,0x1E,0x33,0x3F,0x03,0x1E,0x00},{0x1C,0x36,0x06,0x0F,0x06,0x06,0x0F,0x00},{0x00,0x00,0x6E,0x33,0x33,0x3E,0x30,0x1F},
    {0x07,0x06,0x36,0x6E,0x66,0x66,0x67,0x00},{0x0C,0x00,0x0E,0x0C,0x0C,0x0C,0x1E,0x00},{0x30,0x00,0x30,0x30,0x30,0x33,0x33,0x1E},
    {0x07,0x06,0x66,0x36,0x1E,0x36,0x67,0x00},{0x0E,0x0C,0x0C,0x0C,0x0C,0x0C,0x1E,0x00},{0x00,0x00,0x33,0x7F,0x7F,0x6B,0x63,0x00},
    {0x00,0x00,0x1F,0x33,0x33,0x33,0x33,0x00},{0x00,0x00,0x1E,0x33,0x33,0x33,0x1E,0x00},{0x00,0x00,0x3B,0x66,0x66,0x3E,0x06,0x0F},
    {0x00,0x00,0x6E,0x33,0x33,0x3E,0x30,0x78},{0x00,0x00,0x3B,0x6E,0x66,0x06,0x0F,0x00},{0x00,0x00,0x3E,0x03,0x1E,0x30,0x1F,0x00},
    {0x08,0x0C,0x3E,0x0C,0x0C,0x2C,0x18,0x00},{0x00,0x00,0x33,0x33,0x33,0x33,0x6E,0x00},{0x00,0x00,0x33,0x33,0x33,0x1E,0x0C,0x00},
    {0x00,0x00,0x63,0x6B,0x7F,0x7F,0x36,0x00},{0x00,0x00,0x63,0x36,0x1C,0x36,0x63,0x00},{0x00,0x00,0x33,0x33,0x33,0x3E,0x30,0x1F},
    {0x00,0x00,0x3F,0x19,0x0C,0x26,0x3F,0x00},{0x38,0x0C,0x0C,0x07,0x0C,0x0C,0x38,0x00},{0x18,0x18,0x18,0x00,0x18,0x18,0x18,0x00},
    {0x07,0x0C,0x0C,0x38,0x0C,0x0C,0x07,0x00},{0x6E,0x3B,0x00,0x00,0x00,0x00,0x00,0x00},
};

struct Rect { int32_t left = 0, top = 0, right = 0, bottom = 0; };

inline bool rect_empty(const Rect& r) { return r.left >= r.right || r.top >= r.bottom; }

inline void rect_subtract(const Rect& a, const Rect& b, std::vector<Rect>& out) {
    const Rect i{std::max(a.left, b.left), std::max(a.top, b.top), std::min(a.right, b.right), std::min(a.bottom, b.bottom)};
    if (rect_empty(i)) { out.push_back(a); return; }
    if (a.top < i.top) out.push_back({a.left, a.top, a.right, i.top});
    if (i.bottom < a.bottom) out.push_back({a.left, i.bottom, a.right, a.bottom});
    if (a.left < i.left) out.push_back({a.left, i.top, i.left, i.bottom});
    if (i.right < a.right) out.push_back({i.right, i.top, a.right, i.bottom});
}

struct CharsetEntry {
    uint32_t charset;
    uint32_t acp;
    uint32_t csb0;
    uint32_t csb1;
};

inline constexpr CharsetEntry kCharsetTable[] = {
    {0,   1252, 0x00000001u, 0x00000000u}, // ANSI_CHARSET
    {238, 1250, 0x00000002u, 0x00000000u}, // EASTEUROPE_CHARSET
    {204, 1251, 0x00000004u, 0x00000000u}, // RUSSIAN_CHARSET
    {161, 1253, 0x00000008u, 0x00000000u}, // GREEK_CHARSET
    {162, 1254, 0x00000010u, 0x00000000u}, // TURKISH_CHARSET
    {177, 1255, 0x00000020u, 0x00000000u}, // HEBREW_CHARSET
    {178, 1256, 0x00000040u, 0x00000000u}, // ARABIC_CHARSET
    {186, 1257, 0x00000080u, 0x00000000u}, // BALTIC_CHARSET
    {163, 1258, 0x00000100u, 0x00000000u}, // VIETNAMESE_CHARSET
    {222,  874, 0x00010000u, 0x00000000u}, // THAI_CHARSET
    {128,  932, 0x00020000u, 0x00000000u}, // SHIFTJIS_CHARSET
    {134,  936, 0x00040000u, 0x00000000u}, // GB2312_CHARSET
    {129,  949, 0x00080000u, 0x00000000u}, // HANGEUL_CHARSET
    {136,  950, 0x00100000u, 0x00000000u}, // CHINESEBIG5_CHARSET
    {130, 1361, 0x00200000u, 0x00000000u}, // JOHAB_CHARSET
    {2,     42, 0x80000000u, 0x00000000u}, // SYMBOL_CHARSET
    {255,  437, 0x00000000u, 0x80000000u}, // OEM_CHARSET
};

inline uint32_t rotl32(uint32_t v, unsigned s) { return (v << s) | (v >> (32u - s)); }
inline uint32_t rotr32(uint32_t v, unsigned s) { return (v >> s) | (v << (32u - s)); }

inline std::vector<uint8_t> hash_md5(const std::vector<uint8_t>& msg) {
    static constexpr uint32_t k[64] = {
        0xd76aa478u,0xe8c7b756u,0x242070dbu,0xc1bdceeeu,0xf57c0fafu,0x4787c62au,0xa8304613u,0xfd469501u,
        0x698098d8u,0x8b44f7afu,0xffff5bb1u,0x895cd7beu,0x6b901122u,0xfd987193u,0xa679438eu,0x49b40821u,
        0xf61e2562u,0xc040b340u,0x265e5a51u,0xe9b6c7aau,0xd62f105du,0x02441453u,0xd8a1e681u,0xe7d3fbc8u,
        0x21e1cde6u,0xc33707d6u,0xf4d50d87u,0x455a14edu,0xa9e3e905u,0xfcefa3f8u,0x676f02d9u,0x8d2a4c8au,
        0xfffa3942u,0x8771f681u,0x6d9d6122u,0xfde5380cu,0xa4beea44u,0x4bdecfa9u,0xf6bb4b60u,0xbebfbc70u,
        0x289b7ec6u,0xeaa127fau,0xd4ef3085u,0x04881d05u,0xd9d4d039u,0xe6db99e5u,0x1fa27cf8u,0xc4ac5665u,
        0xf4292244u,0x432aff97u,0xab9423a7u,0xfc93a039u,0x655b59c3u,0x8f0ccc92u,0xffeff47du,0x85845dd1u,
        0x6fa87e4fu,0xfe2ce6e0u,0xa3014314u,0x4e0811a1u,0xf7537e82u,0xbd3af235u,0x2ad7d2bbu,0xeb86d391u,
    };
    static constexpr unsigned r[64] = {
        7,12,17,22,7,12,17,22,7,12,17,22,7,12,17,22,
        5,9,14,20,5,9,14,20,5,9,14,20,5,9,14,20,
        4,11,16,23,4,11,16,23,4,11,16,23,4,11,16,23,
        6,10,15,21,6,10,15,21,6,10,15,21,6,10,15,21,
    };
    std::vector<uint8_t> data = msg;
    const uint64_t bit_len = uint64_t(msg.size()) * 8u;
    data.push_back(0x80u);
    while ((data.size() % 64u) != 56u) data.push_back(0);
    for (int i = 0; i < 8; ++i) data.push_back(uint8_t(bit_len >> (i * 8)));

    uint32_t h0 = 0x67452301u, h1 = 0xefcdab89u, h2 = 0x98badcfeu, h3 = 0x10325476u;
    for (size_t off = 0; off < data.size(); off += 64) {
        uint32_t w[16]{};
        for (int i = 0; i < 16; ++i)
            w[i] = uint32_t(data[off + i * 4]) | (uint32_t(data[off + i * 4 + 1]) << 8) |
                   (uint32_t(data[off + i * 4 + 2]) << 16) | (uint32_t(data[off + i * 4 + 3]) << 24);
        uint32_t a = h0, b = h1, c = h2, d = h3;
        for (unsigned i = 0; i < 64; ++i) {
            uint32_t f = 0, g = 0;
            if (i < 16) { f = (b & c) | ((~b) & d); g = i; }
            else if (i < 32) { f = (d & b) | ((~d) & c); g = (5u * i + 1u) % 16u; }
            else if (i < 48) { f = b ^ c ^ d; g = (3u * i + 5u) % 16u; }
            else { f = c ^ (b | (~d)); g = (7u * i) % 16u; }
            const uint32_t tmp = d;
            d = c;
            c = b;
            b = b + rotl32(a + f + k[i] + w[g], r[i]);
            a = tmp;
        }
        h0 += a; h1 += b; h2 += c; h3 += d;
    }

    std::vector<uint8_t> out(16);
    const uint32_t hs[4] = {h0, h1, h2, h3};
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j) out[size_t(i * 4 + j)] = uint8_t(hs[i] >> (j * 8));
    return out;
}

inline std::vector<uint8_t> hash_sha1(const std::vector<uint8_t>& msg) {
    std::vector<uint8_t> data = msg;
    const uint64_t bit_len = uint64_t(msg.size()) * 8u;
    data.push_back(0x80u);
    while ((data.size() % 64u) != 56u) data.push_back(0);
    for (int i = 7; i >= 0; --i) data.push_back(uint8_t(bit_len >> (i * 8)));

    uint32_t h0 = 0x67452301u, h1 = 0xefcdab89u, h2 = 0x98badcfeu, h3 = 0x10325476u, h4 = 0xc3d2e1f0u;
    for (size_t off = 0; off < data.size(); off += 64) {
        uint32_t w[80]{};
        for (int i = 0; i < 16; ++i)
            w[i] = (uint32_t(data[off + i * 4]) << 24) | (uint32_t(data[off + i * 4 + 1]) << 16) |
                   (uint32_t(data[off + i * 4 + 2]) << 8) | uint32_t(data[off + i * 4 + 3]);
        for (int i = 16; i < 80; ++i) w[i] = rotl32(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
        uint32_t a = h0, b = h1, c = h2, d = h3, e = h4;
        for (int i = 0; i < 80; ++i) {
            uint32_t f = 0, k = 0;
            if (i < 20) { f = (b & c) | ((~b) & d); k = 0x5a827999u; }
            else if (i < 40) { f = b ^ c ^ d; k = 0x6ed9eba1u; }
            else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8f1bbcdcu; }
            else { f = b ^ c ^ d; k = 0xca62c1d6u; }
            const uint32_t tmp = rotl32(a, 5) + f + e + k + w[i];
            e = d; d = c; c = rotl32(b, 30); b = a; a = tmp;
        }
        h0 += a; h1 += b; h2 += c; h3 += d; h4 += e;
    }

    std::vector<uint8_t> out(20);
    const uint32_t hs[5] = {h0, h1, h2, h3, h4};
    for (int i = 0; i < 5; ++i)
        for (int j = 0; j < 4; ++j) out[size_t(i * 4 + j)] = uint8_t(hs[i] >> ((3 - j) * 8));
    return out;
}

inline std::vector<uint8_t> hash_sha256(const std::vector<uint8_t>& msg) {
    static constexpr uint32_t k[64] = {
        0x428a2f98u,0x71374491u,0xb5c0fbcfu,0xe9b5dba5u,0x3956c25bu,0x59f111f1u,0x923f82a4u,0xab1c5ed5u,
        0xd807aa98u,0x12835b01u,0x243185beu,0x550c7dc3u,0x72be5d74u,0x80deb1feu,0x9bdc06a7u,0xc19bf174u,
        0xe49b69c1u,0xefbe4786u,0x0fc19dc6u,0x240ca1ccu,0x2de92c6fu,0x4a7484aau,0x5cb0a9dcu,0x76f988dau,
        0x983e5152u,0xa831c66du,0xb00327c8u,0xbf597fc7u,0xc6e00bf3u,0xd5a79147u,0x06ca6351u,0x14292967u,
        0x27b70a85u,0x2e1b2138u,0x4d2c6dfcu,0x53380d13u,0x650a7354u,0x766a0abbu,0x81c2c92eu,0x92722c85u,
        0xa2bfe8a1u,0xa81a664bu,0xc24b8b70u,0xc76c51a3u,0xd192e819u,0xd6990624u,0xf40e3585u,0x106aa070u,
        0x19a4c116u,0x1e376c08u,0x2748774cu,0x34b0bcb5u,0x391c0cb3u,0x4ed8aa4au,0x5b9cca4fu,0x682e6ff3u,
        0x748f82eeu,0x78a5636fu,0x84c87814u,0x8cc70208u,0x90befffau,0xa4506cebu,0xbef9a3f7u,0xc67178f2u,
    };
    std::vector<uint8_t> data = msg;
    const uint64_t bit_len = uint64_t(msg.size()) * 8u;
    data.push_back(0x80u);
    while ((data.size() % 64u) != 56u) data.push_back(0);
    for (int i = 7; i >= 0; --i) data.push_back(uint8_t(bit_len >> (i * 8)));

    uint32_t h[8] = {
        0x6a09e667u,0xbb67ae85u,0x3c6ef372u,0xa54ff53au,
        0x510e527fu,0x9b05688cu,0x1f83d9abu,0x5be0cd19u,
    };
    for (size_t off = 0; off < data.size(); off += 64) {
        uint32_t w[64]{};
        for (int i = 0; i < 16; ++i)
            w[i] = (uint32_t(data[off + i * 4]) << 24) | (uint32_t(data[off + i * 4 + 1]) << 16) |
                   (uint32_t(data[off + i * 4 + 2]) << 8) | uint32_t(data[off + i * 4 + 3]);
        for (int i = 16; i < 64; ++i) {
            const uint32_t s0 = rotr32(w[i - 15], 7) ^ rotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
            const uint32_t s1 = rotr32(w[i - 2], 17) ^ rotr32(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
        for (int i = 0; i < 64; ++i) {
            const uint32_t s1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
            const uint32_t ch = (e & f) ^ ((~e) & g);
            const uint32_t t1 = hh + s1 + ch + k[i] + w[i];
            const uint32_t s0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
            const uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            const uint32_t t2 = s0 + maj;
            hh = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
    }

    std::vector<uint8_t> out(32);
    for (int i = 0; i < 8; ++i)
        for (int j = 0; j < 4; ++j) out[size_t(i * 4 + j)] = uint8_t(h[i] >> ((3 - j) * 8));
    return out;
}

struct Rc4Key {
    std::vector<uint8_t> raw;
    uint8_t s[256]{};
    uint8_t i = 0, j = 0;

    void reset() {
        for (int k = 0; k < 256; ++k) s[k] = uint8_t(k);
        uint8_t acc = 0;
        for (int k = 0; k < 256; ++k) {
            acc = uint8_t(acc + s[k] + raw[size_t(k) % raw.size()]);
            std::swap(s[k], s[acc]);
        }
        i = 0;
        j = 0;
    }

    void crypt(std::vector<uint8_t>& buf) {
        for (uint8_t& b : buf) {
            i = uint8_t(i + 1u);
            j = uint8_t(j + s[i]);
            std::swap(s[i], s[j]);
            b ^= s[uint8_t(s[i] + s[j])];
        }
    }
};

struct PathPoint { int32_t x = 0, y = 0; uint8_t type = 0; };

struct PatternBrush {
    uint32_t width = 0, height = 0;
    std::vector<uint32_t> pixels; // top-down 0x00RRGGBB
};

struct SavedDc {
    uint32_t bitmap = 0, brush = 0, pen = 0, font = 0, bk_color = 0x00ffffffu, text_color = 0;
    int bk_mode = 2;
    int32_t map_mode = 1, stretch_mode = 1;
    int32_t viewport_org_x = 0, viewport_org_y = 0;
    int32_t viewport_ext_x = 1, viewport_ext_y = 1;
    int32_t window_ext_x = 1, window_ext_y = 1;
    bool has_clip = false;
    std::vector<Rect> clip_rects;
    bool path_open = false, path_closed = false;
    std::vector<PathPoint> path;
};

struct DcExtra {
    bool display = false;
    int32_t map_mode = 1, stretch_mode = 1;
    int32_t viewport_org_x = 0, viewport_org_y = 0;
    int32_t viewport_ext_x = 1, viewport_ext_y = 1;
    int32_t window_ext_x = 1, window_ext_y = 1;
    bool has_clip = false;
    std::vector<Rect> clip_rects;
    bool path_open = false, path_closed = false;
    std::vector<PathPoint> path;
    std::vector<SavedDc> saved;
};

struct HashObj {
    uint32_t prov = 0;
    uint32_t algid = 0;
    bool finalized = false;
    std::vector<uint8_t> data;
    std::vector<uint8_t> digest;
};

struct KeyObj {
    uint32_t prov = 0;
    uint32_t algid = 0;
    Rc4Key rc4;
};

struct TokenObj {
    bool primary = true;
    uint32_t impersonation_level = 0;
    uint32_t access = 0;
};

struct EventSelectBinding {
    uint32_t event_handle = 0;
    uint32_t mask = 0;
};

struct OverlappedResult {
    uint32_t socket = 0;
    uint32_t bytes = 0;
    uint32_t flags = 0;
    uint32_t error = 0;
};

struct State {
    std::map<uint32_t, DcExtra> dc_extra;
    std::map<uint32_t, PatternBrush> pattern_brushes;
    std::map<uint32_t, HashObj> hashes;
    std::map<uint32_t, KeyObj> keys;
    uint32_t crypto_obj_serial = 0;
    std::set<uint32_t> allocated_sids;
    uint64_t luid_serial = 0x1000u;
    std::map<uint32_t, TokenObj> tokens;
    uint32_t token_serial = 0;
    std::map<uint32_t, EventSelectBinding> event_select;
    std::map<uint32_t, OverlappedResult> overlapped_results;
};

// Binary Win32 SID layout: Revision (1), SubAuthorityCount (0..15), Authority (6), SubAuthorities (4*n)
inline bool parse_sid(Cpu& c, uint32_t ptr, uint8_t& count, uint32_t& total_len) {
    if (!check_range(c, ptr, 8, PROT_R)) return false;
    const uint8_t rev = c.mem.r8(ptr);
    count = c.mem.r8(ptr + 1);
    if (rev != 1 || count > 15) return false;
    total_len = 8u + 4u * uint32_t(count);
    return check_range(c, ptr, total_len, PROT_R);
}

inline std::vector<uint8_t> make_sid_bytes(uint8_t auth5, std::initializer_list<uint32_t> subs) {
    std::vector<uint8_t> out(8u + subs.size() * 4u, 0);
    out[0] = 1;
    out[1] = uint8_t(subs.size());
    out[7] = auth5;
    size_t idx = 0;
    for (uint32_t sub : subs) {
        std::memcpy(out.data() + 8u + idx * 4u, &sub, 4);
        ++idx;
    }
    return out;
}

inline bool dib_parse(Cpu& c, uint32_t info, uint32_t usage,
                      uint32_t& w, uint32_t& h, uint32_t& bpp, uint32_t& stride,
                      bool& top_down, bool& bitfields, uint32_t masks[3],
                      uint32_t& colors, uint32_t& palette, uint32_t& err) {
    err = 87;
    if (!info || usage > 1 || !check_range(c, info, 40, PROT_R)) return false;
    const uint32_t size = c.mem.r32(info);
    const uint32_t comp = c.mem.r32(info + 16);
    const uint32_t used = c.mem.r32(info + 32);
    bpp = c.mem.r(info + 14, 2);
    const int64_t sw = int32_t(c.mem.r32(info + 4));
    const int64_t sh = int32_t(c.mem.r32(info + 8));
    if (size < 40 || size > 0x10000u || c.mem.r(info + 12, 2) != 1 || (comp != 0 && comp != 3) ||
        sw <= 0 || sw > 16384 || sh == 0 || sh > 16384 || sh < -16384 ||
        !(bpp == 8 || bpp == 16 || bpp == 24 || bpp == 32) || (comp == 3 && bpp != 16 && bpp != 32) ||
        !check_range(c, info, size, PROT_R)) return false;

    w = uint32_t(sw);
    h = uint32_t(sh < 0 ? -sh : sh);
    top_down = sh < 0;
    bitfields = comp == 3;
    stride = uint32_t(((uint64_t(w) * bpp + 31u) / 32u) * 4u);
    colors = 0;
    palette = 0;

    if (bitfields) {
        if (!check_range(c, info + 40, 12, PROT_R)) return false;
        const uint32_t depth_mask = bpp == 16 ? 0xffffu : 0xffffffffu;
        for (uint32_t k = 0; k < 3; ++k) masks[k] = c.mem.r32(info + 40 + 4 * k);
        auto valid_mask = [&](uint32_t m) -> bool {
            if (!m) return true;
            if (m & ~depth_mask) return false;
            uint64_t shifted = m;
            while (!(shifted & 1u)) shifted >>= 1;
            return (shifted & (shifted + 1u)) == 0;
        };
        if (!(masks[0] | masks[1] | masks[2]) || (masks[0] & masks[1]) || (masks[0] & masks[2]) || (masks[1] & masks[2]) ||
            !valid_mask(masks[0]) || !valid_mask(masks[1]) || !valid_mask(masks[2])) return false;
    } else {
        const uint32_t plain16[3] = {0x7c00u, 0x03e0u, 0x001fu};
        const uint32_t plain32[3] = {0x00ff0000u, 0x0000ff00u, 0x000000ffu};
        for (uint32_t k = 0; k < 3; ++k) masks[k] = bpp == 16 ? plain16[k] : plain32[k];
    }

    if (bpp == 8) {
        if (usage != 0) { err = 120; return false; }
        colors = used ? used : 256u;
        const uint64_t pal_start = uint64_t(info) + size;
        const uint64_t pal_bytes = uint64_t(colors) * 4u;
        if (colors > 256 || pal_start + pal_bytes > 0x100000000ull ||
            !check_range(c, uint32_t(pal_start), uint32_t(pal_bytes), PROT_R)) return false;
        palette = uint32_t(pal_start);
    }
    return true;
}

inline uint32_t dib_read_pixel(Cpu& c, uint32_t bpp, bool bitfields, const uint32_t masks[3],
                               uint32_t colors, uint32_t palette, uint32_t row, uint32_t x) {
    if (bpp == 8) {
        const uint32_t idx = c.mem.r8(row + x);
        return idx < colors ? (c.mem.r32(palette + idx * 4u) & 0x00ffffffu) : 0u;
    }
    if (bpp == 24) {
        const uint32_t a = row + x * 3u;
        return (uint32_t(c.mem.r8(a + 2)) << 16) | (uint32_t(c.mem.r8(a + 1)) << 8) | c.mem.r8(a);
    }
    const uint32_t px = bpp == 16 ? c.mem.r(row + x * 2u, 2) : c.mem.r32(row + x * 4u);
    if (bpp == 32 && !bitfields) return px & 0x00ffffffu;
    auto chan = [](uint32_t v, uint32_t mask) -> uint32_t {
        if (!mask) return 0;
        unsigned s = 0;
        while (!((mask >> s) & 1u)) ++s;
        const uint64_t top = mask >> s;
        return uint32_t((uint64_t((v & mask) >> s) * 255u + top / 2u) / top);
    };
    return (chan(px, masks[0]) << 16) | (chan(px, masks[1]) << 8) | chan(px, masks[2]);
}

inline uint32_t colorref_to_bgra(uint32_t ref) {
    return ((ref & 0xffu) << 16) | (ref & 0xff00u) | ((ref >> 16) & 0xffu);
}

inline uint32_t bgra_to_colorref(uint32_t px) {
    return ((px >> 16) & 0xffu) | (px & 0xff00u) | ((px & 0xffu) << 16);
}

inline bool lookup_privilege_luid(const std::u16string& name, uint32_t& low) {
    static const struct { const char* name; uint32_t low; } table[] = {
        {"SeCreateTokenPrivilege", 2},
        {"SeAssignPrimaryTokenPrivilege", 3},
        {"SeLockMemoryPrivilege", 4},
        {"SeIncreaseQuotaPrivilege", 5},
        {"SeMachineAccountPrivilege", 6},
        {"SeTcbPrivilege", 7},
        {"SeSecurityPrivilege", 8},
        {"SeTakeOwnershipPrivilege", 9},
        {"SeLoadDriverPrivilege", 10},
        {"SeSystemProfilePrivilege", 11},
        {"SeSystemtimePrivilege", 12},
        {"SeProfileSingleProcessPrivilege", 13},
        {"SeIncreaseBasePriorityPrivilege", 14},
        {"SeCreatePagefilePrivilege", 15},
        {"SeCreatePermanentPrivilege", 16},
        {"SeBackupPrivilege", 17},
        {"SeRestorePrivilege", 18},
        {"SeShutdownPrivilege", 19},
        {"SeDebugPrivilege", 20},
        {"SeAuditPrivilege", 21},
        {"SeSystemEnvironmentPrivilege", 22},
        {"SeChangeNotifyPrivilege", 23},
        {"SeRemoteShutdownPrivilege", 24},
        {"SeUndockPrivilege", 25},
        {"SeSyncAgentPrivilege", 26},
        {"SeEnableDelegationPrivilege", 27},
        {"SeManageVolumePrivilege", 28},
        {"SeImpersonatePrivilege", 29},
        {"SeCreateGlobalPrivilege", 30},
        {"SeTrustedCredManAccessPrivilege", 31},
        {"SeRelabelPrivilege", 32},
        {"SeIncreaseWorkingSetPrivilege", 33},
        {"SeTimeZonePrivilege", 34},
        {"SeCreateSymbolicLinkPrivilege", 35},
    };
    for (const auto& entry : table) {
        if (iequals_u16_ascii(name, entry.name)) {
            low = entry.low;
            return true;
        }
    }
    return false;
}

} // namespace gdi_advapi_ws2_detail

// Registers Wave 4D tail routes for gdi32.dll (40), advapi32.dll (35), and ws2_32.dll (13) on Guest
template <class GuestT>
inline void register_gdi_advapi_ws2(GuestT& g) {
    using namespace gdi_advapi_ws2_detail;
    auto st = std::make_shared<State>();

    auto set_err = [&g](Cpu& c, uint32_t err) {
        const uint32_t teb = c.fs_base ? c.fs_base : g.cur_teb;
        c.mem.w32(teb + 0x34, err);
    };
    auto fail_err = [set_err](Cpu& c, uint32_t err, uint32_t ret = 0u) -> uint32_t {
        set_err(c, err);
        return ret;
    };
    auto call_route = [&g](Cpu& c, const char* dll, const char* name, std::initializer_list<uint32_t> args) -> uint32_t {
        struct EspScope { Cpu& cpu; uint32_t saved; ~EspScope() { cpu.reg[ESP] = saved; } } scope{c, c.reg[ESP]};
        c.reg[ESP] -= uint32_t(4u + 4u * args.size());
        uint32_t i = 0;
        for (uint32_t a : args) c.mem.w32(c.reg[ESP] + 4u + 4u * i++, a);
        return g.reg.map.at({dll, Registry::key_sym(name)}).fn(c);
    };

    // Lifecycle hooks keep extended state in sync with existing Guest/Win32 teardown routes
    if (auto it = g.reg.map.find({"gdi32.dll", "deletedc"}); it != g.reg.map.end()) {
        it->second.fn = [st, inner = it->second.fn](Cpu& c) -> uint32_t {
            const uint32_t dc = c.arg(0);
            const uint32_t ok = inner(c);
            if (ok) st->dc_extra.erase(dc);
            return ok;
        };
    }
    if (auto it = g.reg.map.find({"gdi32.dll", "deleteobject"}); it != g.reg.map.end()) {
        it->second.fn = [st, inner = it->second.fn](Cpu& c) -> uint32_t {
            const uint32_t obj = c.arg(0);
            const uint32_t ok = inner(c);
            if (ok) st->pattern_brushes.erase(obj);
            return ok;
        };
    }
    if (auto it = g.reg.map.find({"gdi32.dll", "selectobject"}); it != g.reg.map.end()) {
        it->second.fn = [&g, st, fail_err, inner = it->second.fn](Cpu& c) -> uint32_t {
            const uint32_t dc = c.arg(0), obj = c.arg(1);
            auto ex = st->dc_extra.find(dc);
            auto oi = g.gdi_objects.find(obj);
            if (ex != st->dc_extra.end() && ex->second.display && oi != g.gdi_objects.end() && oi->second.kind == 1)
                return fail_err(c, 6);
            return inner(c);
        };
    }
    if (auto it = g.reg.map.find({"kernel32.dll", "closehandle"}); it != g.reg.map.end()) {
        it->second.fn = [st, inner = it->second.fn](Cpu& c) -> uint32_t {
            if (st->tokens.erase(c.arg(0))) return 1;
            return inner(c);
        };
    }
    if (auto it = g.reg.map.find({"advapi32.dll", "cryptreleasecontext"}); it != g.reg.map.end()) {
        it->second.fn = [st, inner = it->second.fn](Cpu& c) -> uint32_t {
            const uint32_t prov = c.arg(0);
            const uint32_t ok = inner(c);
            if (ok) {
                for (auto hi = st->hashes.begin(); hi != st->hashes.end();)
                    hi = (hi->second.prov == prov) ? st->hashes.erase(hi) : std::next(hi);
                for (auto ki = st->keys.begin(); ki != st->keys.end();)
                    ki = (ki->second.prov == prov) ? st->keys.erase(ki) : std::next(ki);
            }
            return ok;
        };
    }
    if (auto it = g.reg.map.find({"ws2_32.dll", "closesocket"}); it != g.reg.map.end()) {
        it->second.fn = [st, inner = it->second.fn](Cpu& c) -> uint32_t {
            const uint32_t sock = c.arg(0);
            const uint32_t res = inner(c);
            if (res == 0) {
                st->event_select.erase(sock);
                for (auto oi = st->overlapped_results.begin(); oi != st->overlapped_results.end();)
                    oi = (oi->second.socket == sock) ? st->overlapped_results.erase(oi) : std::next(oi);
            }
            return res;
        };
    }
    if (auto it = g.reg.map.find({"ws2_32.dll", "wsacleanup"}); it != g.reg.map.end()) {
        it->second.fn = [&g, st, inner = it->second.fn](Cpu& c) -> uint32_t {
            const bool last = g.host.wsa_startup_count == 1;
            const uint32_t res = inner(c);
            if (res == 0 && last) {
                st->event_select.clear();
                st->overlapped_results.clear();
            }
            return res;
        };
    }

    // ---- GDI32 helpers ----
    auto ensure_stock_gdi = [&g]() {
        using GdiObj = typename GuestT::GdiObject;
        if (!g.gdi_objects.count(0x73000001u)) {
            uint32_t bits = g.heap.alloc(4);
            g.mem.w32(bits, 0);
            g.gdi_objects[0x73000001u] = GdiObj{1, 1, 1, bits, 32, 0, true, true};
        }
        if (!g.gdi_objects.count(0x73001000u)) g.gdi_objects[0x73001000u] = GdiObj{2, 0, 0, 0, 0, 0x00ffffffu, true, true};
        if (!g.gdi_objects.count(0x7300100du)) g.gdi_objects[0x7300100du] = GdiObj{3, 0, 0, 0, 0, 0, true, true};
        if (!g.gdi_objects.count(0x73001007u)) g.gdi_objects[0x73001007u] = GdiObj{4, 0, 0, 0, 0, 0, true, true};
    };
    auto is_dc_handle = [&g](uint32_t dc) -> bool {
        return dc && (g.gdi_dcs.count(dc) || g.host.dc_handles.count(dc));
    };
    auto dc_default_bounds = [&g](uint32_t dc) -> Rect {
        auto it = g.gdi_dcs.find(dc);
        if (it != g.gdi_dcs.end() && it->second.bitmap) {
            auto bi = g.gdi_objects.find(it->second.bitmap);
            if (bi != g.gdi_objects.end() && bi->second.kind == 1)
                return Rect{0, 0, int32_t(bi->second.width), int32_t(bi->second.height)};
        }
        int w = 1280, h = 720;
        if (g.host.system_metrics) {
            g.host.system_metrics(0, w);
            g.host.system_metrics(1, h);
        }
        return Rect{0, 0, w > 0 ? w : 1280, h > 0 ? h : 720};
    };
    auto dc_clip_rects = [st, dc_default_bounds](uint32_t dc) -> std::vector<Rect> {
        auto it = st->dc_extra.find(dc);
        if (it != st->dc_extra.end() && it->second.has_clip) return it->second.clip_rects;
        const Rect b = dc_default_bounds(dc);
        if (rect_empty(b)) return {};
        return {b};
    };
    auto point_in_rects = [](const std::vector<Rect>& rects, int32_t x, int32_t y) -> bool {
        for (const Rect& r : rects)
            if (x >= r.left && x < r.right && y >= r.top && y < r.bottom) return true;
        return false;
    };
    auto dc_bitmap32 = [&g](uint32_t dc) -> typename GuestT::GdiObject* {
        auto d = g.gdi_dcs.find(dc);
        if (d == g.gdi_dcs.end() || !d->second.bitmap) return nullptr;
        auto o = g.gdi_objects.find(d->second.bitmap);
        if (o == g.gdi_objects.end() || o->second.kind != 1 || !o->second.bits || o->second.bpp != 32) return nullptr;
        return &o->second;
    };
    auto put_pixel = [](Cpu& c, const typename GuestT::GdiObject& o, int64_t x, int64_t y, uint32_t px) {
        const uint32_t row = o.top_down ? uint32_t(y) : (o.height - 1u - uint32_t(y));
        const uint32_t pitch = o.pitch ? o.pitch : o.width * 4u;
        c.mem.w32(o.bits + row * pitch + uint32_t(x) * 4u, px);
    };
    auto get_pixel_raw = [](Cpu& c, const typename GuestT::GdiObject& o, int64_t x, int64_t y) -> uint32_t {
        const uint32_t row = o.top_down ? uint32_t(y) : (o.height - 1u - uint32_t(y));
        const uint32_t pitch = o.pitch ? o.pitch : o.width * 4u;
        return c.mem.r32(o.bits + row * pitch + uint32_t(x) * 4u);
    };

    // ---- GDI32 routes (40) ----

    // CreateDCA: matches uwph/gdi32 CreateDCA/CreateDCW display-only contract
    g.reg.add("gdi32.dll", "CreateDCA", Conv::Stdcall, 4, [&g, st, fail_err, ensure_stock_gdi](Cpu& c) -> uint32_t {
        std::string drv, dev;
        const bool has_drv = c.arg(0) != 0;
        const bool has_dev = c.arg(1) != 0;
        if ((has_drv && !read_cstr_checked(c, c.arg(0), drv)) || (has_dev && !read_cstr_checked(c, c.arg(1), dev)))
            return fail_err(c, 87);
        auto is_display = [](const std::string& s) {
            return iequals_ascii(s, "DISPLAY") || iequals_ascii(s, "\\\\.\\DISPLAY1");
        };
        if (!(has_drv && is_display(drv)) && !(has_dev && is_display(dev))) return fail_err(c, 87);
        ensure_stock_gdi();
        const uint32_t h = 0x72000000u + (++g.gdi_serial);
        typename GuestT::GdiDc dc{};
        dc.brush = 0x73001000u;
        dc.pen = 0x73001007u;
        dc.font = 0x7300100du;
        g.gdi_dcs[h] = dc;
        st->dc_extra[h].display = true;
        return h;
    });

    // CreateDCW: the wide twin of CreateDCA, same display-only contract.
    g.reg.add("gdi32.dll", "CreateDCW", Conv::Stdcall, 4, [&g, st, fail_err, ensure_stock_gdi](Cpu& c) -> uint32_t {
        std::u16string drv_w, dev_w;
        const bool has_drv = c.arg(0) != 0;
        const bool has_dev = c.arg(1) != 0;
        if ((has_drv && !read_wstr_checked(c, c.arg(0), drv_w)) || (has_dev && !read_wstr_checked(c, c.arg(1), dev_w)))
            return fail_err(c, 87);
        // Non-ASCII units become DEL, which never matches a display name.
        auto narrow = [](const std::u16string& s) {
            std::string out;
            for (char16_t ch : s) out.push_back(ch < 0x80 ? char(ch) : '\x7f');
            return out;
        };
        auto is_display = [](const std::string& s) {
            return iequals_ascii(s, "DISPLAY") || iequals_ascii(s, "\\\\.\\DISPLAY1");
        };
        const std::string drv = narrow(drv_w), dev = narrow(dev_w);
        if (!(has_drv && is_display(drv)) && !(has_dev && is_display(dev))) return fail_err(c, 87);
        ensure_stock_gdi();
        const uint32_t h = 0x72000000u + (++g.gdi_serial);
        typename GuestT::GdiDc dc{};
        dc.brush = 0x73001000u;
        dc.pen = 0x73001007u;
        dc.font = 0x7300100du;
        g.gdi_dcs[h] = dc;
        st->dc_extra[h].display = true;
        return h;
    });

    g.reg.add("gdi32.dll", "GetCurrentObject", Conv::Stdcall, 2, [&g, fail_err](Cpu& c) -> uint32_t {
        auto d = g.gdi_dcs.find(c.arg(0));
        if (d == g.gdi_dcs.end()) return fail_err(c, 6);
        switch (c.arg(1)) {
        case 1: return d->second.pen;
        case 2: return d->second.brush;
        case 6: return d->second.font;
        case 7: return d->second.bitmap;
        case 5:
        case 14: return 0; // OBJ_PAL / OBJ_COLORSPACE not tracked
        default: return fail_err(c, 87);
        }
    });

    g.reg.add("gdi32.dll", "GetPixel", Conv::Stdcall, 3, [dc_bitmap32, get_pixel_raw](Cpu& c) -> uint32_t {
        constexpr uint32_t kClrInvalid = 0xffffffffu;
        auto* b = dc_bitmap32(c.arg(0));
        const int32_t x = int32_t(c.arg(1)), y = int32_t(c.arg(2));
        if (!b || x < 0 || y < 0 || uint32_t(x) >= b->width || uint32_t(y) >= b->height) return kClrInvalid;
        return bgra_to_colorref(get_pixel_raw(c, *b, x, y));
    });

    g.reg.add("gdi32.dll", "SetPixel", Conv::Stdcall, 4, [dc_bitmap32, dc_clip_rects, point_in_rects, put_pixel](Cpu& c) -> uint32_t {
        constexpr uint32_t kClrInvalid = 0xffffffffu;
        const uint32_t dc = c.arg(0);
        auto* b = dc_bitmap32(dc);
        const int32_t x = int32_t(c.arg(1)), y = int32_t(c.arg(2));
        if (!b || x < 0 || y < 0 || uint32_t(x) >= b->width || uint32_t(y) >= b->height) return kClrInvalid;
        if (!point_in_rects(dc_clip_rects(dc), x, y)) return kClrInvalid;
        const uint32_t color = c.arg(3) & 0x00ffffffu;
        put_pixel(c, *b, x, y, colorref_to_bgra(color));
        return color;
    });

    // Matches Wine/uwph: mode range checked before DC lookup
    g.reg.add("gdi32.dll", "SetStretchBltMode", Conv::Stdcall, 2, [&g, st, fail_err](Cpu& c) -> uint32_t {
        const int32_t mode = int32_t(c.arg(1));
        if (mode < 1 || mode > 4) return fail_err(c, 87);
        if (!g.gdi_dcs.count(c.arg(0))) return 0;
        int32_t& cur = st->dc_extra[c.arg(0)].stretch_mode;
        const int32_t old = cur;
        cur = mode;
        return uint32_t(old);
    });

    g.reg.add("gdi32.dll", "GetDeviceGammaRamp", Conv::Stdcall, 2, [is_dc_handle, fail_err](Cpu& c) -> uint32_t {
        const uint32_t dc = c.arg(0), ramp = c.arg(1);
        if (!is_dc_handle(dc) || !check_range(c, ramp, 3u * 256u * 2u, PROT_W)) return fail_err(c, 87);
        uint8_t buf[3 * 256 * 2]{};
        for (uint32_t ch = 0; ch < 3; ++ch) {
            for (uint32_t i = 0; i < 256; ++i) {
                const uint16_t v = uint16_t(i * 257u);
                const size_t at = size_t(ch * 256u + i) * 2u;
                buf[at] = uint8_t(v);
                buf[at + 1] = uint8_t(v >> 8);
            }
        }
        c.mem.write_bytes(ramp, buf, sizeof(buf));
        return 1;
    });

    g.reg.add("gdi32.dll", "SetDeviceGammaRamp", Conv::Stdcall, 2, [is_dc_handle, fail_err](Cpu& c) -> uint32_t {
        const uint32_t dc = c.arg(0), ramp = c.arg(1);
        if (!is_dc_handle(dc) || !check_range(c, ramp, 3u * 256u * 2u, PROT_R)) return fail_err(c, 87);
        return fail_err(c, 50); // ERROR_NOT_SUPPORTED
    });

    g.reg.add("gdi32.dll", "ExtEscape", Conv::Stdcall, 6, [is_dc_handle, set_err](Cpu& c) -> uint32_t {
        if (!is_dc_handle(c.arg(0))) set_err(c, 6);
        return 0;
    });

    g.reg.add("gdi32.dll", "Escape", Conv::Stdcall, 5, [is_dc_handle, set_err](Cpu& c) -> uint32_t {
        if (!is_dc_handle(c.arg(0))) set_err(c, 6);
        return 0;
    });

    g.reg.add("gdi32.dll", "SaveDC", Conv::Stdcall, 1, [&g, st, fail_err](Cpu& c) -> uint32_t {
        const uint32_t dc = c.arg(0);
        auto d = g.gdi_dcs.find(dc);
        if (d == g.gdi_dcs.end()) return fail_err(c, 6);
        DcExtra& ex = st->dc_extra[dc];
        SavedDc s{};
        s.bitmap = d->second.bitmap;
        s.brush = d->second.brush;
        s.pen = d->second.pen;
        s.font = d->second.font;
        s.bk_color = d->second.bk_color;
        s.text_color = d->second.text_color;
        s.bk_mode = d->second.bk_mode;
        s.map_mode = ex.map_mode;
        s.stretch_mode = ex.stretch_mode;
        s.viewport_org_x = ex.viewport_org_x;
        s.viewport_org_y = ex.viewport_org_y;
        s.viewport_ext_x = ex.viewport_ext_x;
        s.viewport_ext_y = ex.viewport_ext_y;
        s.window_ext_x = ex.window_ext_x;
        s.window_ext_y = ex.window_ext_y;
        s.has_clip = ex.has_clip;
        s.clip_rects = ex.clip_rects;
        s.path_open = ex.path_open;
        s.path_closed = ex.path_closed;
        s.path = ex.path;
        ex.saved.push_back(std::move(s));
        return uint32_t(ex.saved.size());
    });

    g.reg.add("gdi32.dll", "RestoreDC", Conv::Stdcall, 2, [&g, st, fail_err](Cpu& c) -> uint32_t {
        const uint32_t dc = c.arg(0);
        const int32_t n = int32_t(c.arg(1));
        auto d = g.gdi_dcs.find(dc);
        if (d == g.gdi_dcs.end()) return fail_err(c, 6);
        DcExtra& ex = st->dc_extra[dc];
        if (n == 0) return fail_err(c, 87);
        const int64_t idx = n < 0 ? int64_t(ex.saved.size()) + int64_t(n) + 1 : int64_t(n);
        if (idx < 1 || idx > int64_t(ex.saved.size())) return fail_err(c, 87);
        const SavedDc s = ex.saved[size_t(idx - 1)];
        ex.saved.resize(size_t(idx - 1));
        d->second.bitmap = (!s.bitmap || g.gdi_objects.count(s.bitmap)) ? s.bitmap : 0x73000001u;
        d->second.brush = g.gdi_objects.count(s.brush) ? s.brush : 0x73001000u;
        d->second.pen = g.gdi_objects.count(s.pen) ? s.pen : 0x73001007u;
        d->second.font = g.gdi_objects.count(s.font) ? s.font : 0x7300100du;
        d->second.bk_color = s.bk_color;
        d->second.text_color = s.text_color;
        d->second.bk_mode = s.bk_mode;
        ex.map_mode = s.map_mode;
        ex.stretch_mode = s.stretch_mode;
        ex.viewport_org_x = s.viewport_org_x;
        ex.viewport_org_y = s.viewport_org_y;
        ex.viewport_ext_x = s.viewport_ext_x;
        ex.viewport_ext_y = s.viewport_ext_y;
        ex.window_ext_x = s.window_ext_x;
        ex.window_ext_y = s.window_ext_y;
        ex.has_clip = s.has_clip;
        ex.clip_rects = s.clip_rects;
        ex.path_open = s.path_open;
        ex.path_closed = s.path_closed;
        ex.path = s.path;
        return 1;
    });

    g.reg.add("gdi32.dll", "SetMapMode", Conv::Stdcall, 2, [&g, st, fail_err](Cpu& c) -> uint32_t {
        if (!g.gdi_dcs.count(c.arg(0))) return fail_err(c, 6);
        const int32_t mode = int32_t(c.arg(1));
        if (mode < 1 || mode > 8) return fail_err(c, 87);
        int32_t& cur = st->dc_extra[c.arg(0)].map_mode;
        const int32_t old = cur;
        cur = mode;
        return uint32_t(old);
    });

    g.reg.add("gdi32.dll", "SetViewportOrgEx", Conv::Stdcall, 4, [&g, st, fail_err](Cpu& c) -> uint32_t {
        if (!g.gdi_dcs.count(c.arg(0))) return fail_err(c, 6);
        const uint32_t lppt = c.arg(3);
        if (lppt && !check_range(c, lppt, 8, PROT_W)) return fail_err(c, 87);
        DcExtra& ex = st->dc_extra[c.arg(0)];
        if (lppt) {
            c.mem.w32(lppt, uint32_t(ex.viewport_org_x));
            c.mem.w32(lppt + 4, uint32_t(ex.viewport_org_y));
        }
        ex.viewport_org_x = int32_t(c.arg(1));
        ex.viewport_org_y = int32_t(c.arg(2));
        return 1;
    });

    g.reg.add("gdi32.dll", "OffsetViewportOrgEx", Conv::Stdcall, 4, [&g, st, fail_err](Cpu& c) -> uint32_t {
        if (!g.gdi_dcs.count(c.arg(0))) return fail_err(c, 6);
        const uint32_t lppt = c.arg(3);
        if (lppt && !check_range(c, lppt, 8, PROT_W)) return fail_err(c, 87);
        DcExtra& ex = st->dc_extra[c.arg(0)];
        if (lppt) {
            c.mem.w32(lppt, uint32_t(ex.viewport_org_x));
            c.mem.w32(lppt + 4, uint32_t(ex.viewport_org_y));
        }
        ex.viewport_org_x = int32_t(uint32_t(ex.viewport_org_x) + c.arg(1));
        ex.viewport_org_y = int32_t(uint32_t(ex.viewport_org_y) + c.arg(2));
        return 1;
    });

    auto set_ext_ex = [&g, st, fail_err](Cpu& c, bool viewport) -> uint32_t {
        if (!g.gdi_dcs.count(c.arg(0))) return fail_err(c, 6);
        const uint32_t lpsz = c.arg(3);
        if (lpsz && !check_range(c, lpsz, 8, PROT_W)) return fail_err(c, 87);
        DcExtra& ex = st->dc_extra[c.arg(0)];
        int32_t& ex_x = viewport ? ex.viewport_ext_x : ex.window_ext_x;
        int32_t& ex_y = viewport ? ex.viewport_ext_y : ex.window_ext_y;
        if (lpsz) {
            c.mem.w32(lpsz, uint32_t(ex_x));
            c.mem.w32(lpsz + 4, uint32_t(ex_y));
        }
        if (ex.map_mode == 7 || ex.map_mode == 8) {
            const int32_t nx = int32_t(c.arg(1)), ny = int32_t(c.arg(2));
            if (nx == 0 || ny == 0) return fail_err(c, 87);
            ex_x = nx;
            ex_y = ny;
        }
        return 1;
    };
    g.reg.add("gdi32.dll", "SetViewportExtEx", Conv::Stdcall, 4, [set_ext_ex](Cpu& c) { return set_ext_ex(c, true); });
    g.reg.add("gdi32.dll", "SetWindowExtEx", Conv::Stdcall, 4, [set_ext_ex](Cpu& c) { return set_ext_ex(c, false); });

    auto scale_ext_ex = [&g, st, fail_err](Cpu& c, bool viewport) -> uint32_t {
        if (!g.gdi_dcs.count(c.arg(0))) return fail_err(c, 6);
        const uint32_t lpsz = c.arg(5);
        if (lpsz && !check_range(c, lpsz, 8, PROT_W)) return fail_err(c, 87);
        DcExtra& ex = st->dc_extra[c.arg(0)];
        int32_t& ex_x = viewport ? ex.viewport_ext_x : ex.window_ext_x;
        int32_t& ex_y = viewport ? ex.viewport_ext_y : ex.window_ext_y;
        if (lpsz) {
            c.mem.w32(lpsz, uint32_t(ex_x));
            c.mem.w32(lpsz + 4, uint32_t(ex_y));
        }
        if (ex.map_mode != 7 && ex.map_mode != 8) return 1;
        const int64_t xn = int32_t(c.arg(1)), xd = int32_t(c.arg(2));
        const int64_t yn = int32_t(c.arg(3)), yd = int32_t(c.arg(4));
        if (xd == 0 || yd == 0) return fail_err(c, 87);
        const int64_t nx = (int64_t(ex_x) * xn) / xd;
        const int64_t ny = (int64_t(ex_y) * yn) / yd;
        if (nx == 0 || ny == 0 ||
            nx < std::numeric_limits<int32_t>::min() || nx > std::numeric_limits<int32_t>::max() ||
            ny < std::numeric_limits<int32_t>::min() || ny > std::numeric_limits<int32_t>::max())
            return fail_err(c, 87);
        ex_x = int32_t(nx);
        ex_y = int32_t(ny);
        return 1;
    };
    g.reg.add("gdi32.dll", "ScaleViewportExtEx", Conv::Stdcall, 6, [scale_ext_ex](Cpu& c) { return scale_ext_ex(c, true); });
    g.reg.add("gdi32.dll", "ScaleWindowExtEx", Conv::Stdcall, 6, [scale_ext_ex](Cpu& c) { return scale_ext_ex(c, false); });

    g.reg.add("gdi32.dll", "ExcludeClipRect", Conv::Stdcall, 5, [&g, st, fail_err, dc_default_bounds](Cpu& c) -> uint32_t {
        const uint32_t dc = c.arg(0);
        if (!g.gdi_dcs.count(dc)) return fail_err(c, 6);
        DcExtra& ex = st->dc_extra[dc];
        if (!ex.has_clip) {
            ex.has_clip = true;
            const Rect base = dc_default_bounds(dc);
            if (!rect_empty(base)) ex.clip_rects = {base};
        }
        const int32_t l = int32_t(c.arg(1)), t = int32_t(c.arg(2));
        const int32_t r = int32_t(c.arg(3)), b = int32_t(c.arg(4));
        const Rect sub{std::min(l, r), std::min(t, b), std::max(l, r), std::max(t, b)};
        if (!rect_empty(sub)) {
            std::vector<Rect> next;
            for (const Rect& cur : ex.clip_rects) rect_subtract(cur, sub, next);
            ex.clip_rects.swap(next);
        }
        return ex.clip_rects.empty() ? 1u : (ex.clip_rects.size() == 1 ? 2u : 3u);
    });

    g.reg.add("gdi32.dll", "GetClipBox", Conv::Stdcall, 2, [&g, fail_err, dc_clip_rects](Cpu& c) -> uint32_t {
        const uint32_t dc = c.arg(0), lprect = c.arg(1);
        if (!g.gdi_dcs.count(dc)) return fail_err(c, 6);
        if (!check_range(c, lprect, 16, PROT_W)) return fail_err(c, 87);
        const auto rects = dc_clip_rects(dc);
        if (rects.empty()) {
            for (uint32_t i = 0; i < 16; i += 4) c.mem.w32(lprect + i, 0);
            return 1u; // NULLREGION
        }
        Rect box = rects[0];
        for (size_t i = 1; i < rects.size(); ++i) {
            box.left = std::min(box.left, rects[i].left);
            box.top = std::min(box.top, rects[i].top);
            box.right = std::max(box.right, rects[i].right);
            box.bottom = std::max(box.bottom, rects[i].bottom);
        }
        c.mem.w32(lprect, uint32_t(box.left));
        c.mem.w32(lprect + 4, uint32_t(box.top));
        c.mem.w32(lprect + 8, uint32_t(box.right));
        c.mem.w32(lprect + 12, uint32_t(box.bottom));
        return rects.size() == 1 ? 2u : 3u;
    });

    g.reg.add("gdi32.dll", "PtVisible", Conv::Stdcall, 3, [&g, fail_err, dc_clip_rects, point_in_rects](Cpu& c) -> uint32_t {
        const uint32_t dc = c.arg(0);
        if (!g.gdi_dcs.count(dc)) return fail_err(c, 6, 0xffffffffu);
        return point_in_rects(dc_clip_rects(dc), int32_t(c.arg(1)), int32_t(c.arg(2))) ? 1u : 0u;
    });

    g.reg.add("gdi32.dll", "RectVisible", Conv::Stdcall, 2, [&g, fail_err, dc_clip_rects](Cpu& c) -> uint32_t {
        const uint32_t dc = c.arg(0), lprect = c.arg(1);
        if (!g.gdi_dcs.count(dc)) return fail_err(c, 6);
        if (!check_range(c, lprect, 16, PROT_R)) return fail_err(c, 87);
        const int32_t l = int32_t(c.mem.r32(lprect)), t = int32_t(c.mem.r32(lprect + 4));
        const int32_t r = int32_t(c.mem.r32(lprect + 8)), b = int32_t(c.mem.r32(lprect + 12));
        const Rect q{std::min(l, r), std::min(t, b), std::max(l, r), std::max(t, b)};
        if (rect_empty(q)) return 0;
        for (const Rect& cr : dc_clip_rects(dc)) {
            const Rect inter{std::max(q.left, cr.left), std::max(q.top, cr.top), std::min(q.right, cr.right), std::min(q.bottom, cr.bottom)};
            if (!rect_empty(inter)) return 1;
        }
        return 0;
    });

    g.reg.add("gdi32.dll", "BeginPath", Conv::Stdcall, 1, [&g, st, fail_err](Cpu& c) -> uint32_t {
        if (!g.gdi_dcs.count(c.arg(0))) return fail_err(c, 6);
        DcExtra& ex = st->dc_extra[c.arg(0)];
        ex.path.clear();
        ex.path_open = true;
        ex.path_closed = false;
        return 1;
    });

    g.reg.add("gdi32.dll", "EndPath", Conv::Stdcall, 1, [&g, st, fail_err](Cpu& c) -> uint32_t {
        if (!g.gdi_dcs.count(c.arg(0))) return fail_err(c, 6);
        DcExtra& ex = st->dc_extra[c.arg(0)];
        if (!ex.path_open) return fail_err(c, 1003); // ERROR_CAN_NOT_COMPLETE
        ex.path_open = false;
        ex.path_closed = true;
        return 1;
    });

    g.reg.add("gdi32.dll", "AbortPath", Conv::Stdcall, 1, [&g, st, fail_err](Cpu& c) -> uint32_t {
        if (!g.gdi_dcs.count(c.arg(0))) return fail_err(c, 6);
        DcExtra& ex = st->dc_extra[c.arg(0)];
        ex.path.clear();
        ex.path_open = false;
        ex.path_closed = false;
        return 1;
    });

    g.reg.add("gdi32.dll", "CloseFigure", Conv::Stdcall, 1, [&g, st, fail_err](Cpu& c) -> uint32_t {
        if (!g.gdi_dcs.count(c.arg(0))) return fail_err(c, 6);
        DcExtra& ex = st->dc_extra[c.arg(0)];
        if (!ex.path_open) return fail_err(c, 1003);
        if (!ex.path.empty()) ex.path.back().type |= 1u; // PT_CLOSEFIGURE
        return 1;
    });

    g.reg.add("gdi32.dll", "GetPath", Conv::Stdcall, 4, [&g, st, fail_err](Cpu& c) -> uint32_t {
        const uint32_t dc = c.arg(0), apt = c.arg(1), aj = c.arg(2);
        const int32_t cpt = int32_t(c.arg(3));
        if (!g.gdi_dcs.count(dc)) return fail_err(c, 6, 0xffffffffu);
        const DcExtra& ex = st->dc_extra[dc];
        if (!ex.path_closed) return fail_err(c, 1003, 0xffffffffu);
        if (cpt < 0) return fail_err(c, 87, 0xffffffffu);
        const uint32_t n = uint32_t(ex.path.size());
        if (cpt == 0) return n;
        if (uint32_t(cpt) < n) return fail_err(c, 122, 0xffffffffu);
        if (n > 0) {
            if (!check_range(c, apt, n * 8u, PROT_W) || !check_range(c, aj, n, PROT_W)) return fail_err(c, 87, 0xffffffffu);
            for (uint32_t i = 0; i < n; ++i) {
                c.mem.w32(apt + i * 8u, uint32_t(ex.path[i].x));
                c.mem.w32(apt + i * 8u + 4u, uint32_t(ex.path[i].y));
                c.mem.w8(aj + i, ex.path[i].type);
            }
        }
        return n;
    });

    g.reg.add("gdi32.dll", "CreatePatternBrush", Conv::Stdcall, 1, [&g, st, fail_err, get_pixel_raw](Cpu& c) -> uint32_t {
        auto bi = g.gdi_objects.find(c.arg(0));
        if (bi == g.gdi_objects.end() || bi->second.kind != 1 || !bi->second.width || !bi->second.height || !bi->second.bits)
            return fail_err(c, 6);
        // Non-32bpp DIBs can be allocated and queried, but blit and render paths read 32bpp pixels only,
        // so a pattern from one fails cleanly rather than becoming a color-0 brush.
        if (bi->second.bpp != 32) return fail_err(c, 120);
        const auto& bm = bi->second;
        PatternBrush pb{};
        pb.width = bm.width;
        pb.height = bm.height;
        uint32_t fallback_color = 0;
        if (bm.bpp == 32 && uint64_t(bm.width) * bm.height <= (1u << 20)) {
            pb.pixels.resize(size_t(bm.width) * bm.height);
            for (uint32_t y = 0; y < bm.height; ++y)
                for (uint32_t x = 0; x < bm.width; ++x)
                    pb.pixels[size_t(y) * bm.width + x] = get_pixel_raw(c, bm, x, y);
            fallback_color = bgra_to_colorref(pb.pixels[0]);
        }
        const uint32_t h = 0x72000000u + (++g.gdi_serial);
        g.gdi_objects[h] = typename GuestT::GdiObject{2, 0, 0, 0, 0, fallback_color, true, false};
        st->pattern_brushes[h] = std::move(pb);
        return h;
    });

    g.reg.add("gdi32.dll", "PatBlt", Conv::Stdcall, 6, [&g, st, fail_err, dc_bitmap32, dc_clip_rects, point_in_rects, put_pixel, get_pixel_raw](Cpu& c) -> uint32_t {
        const uint32_t dc = c.arg(0);
        auto di = g.gdi_dcs.find(dc);
        if (di == g.gdi_dcs.end()) return fail_err(c, 6);
        auto* b = dc_bitmap32(dc);
        if (!b) return fail_err(c, 120);
        const uint32_t rop = c.arg(5);
        if (rop != 0x00f00021u && rop != 0x005a0049u && rop != 0x00550009u && rop != 0x00000042u && rop != 0x00ff0062u)
            return fail_err(c, 50);

        int64_t x = int32_t(c.arg(1)), y = int32_t(c.arg(2));
        int64_t w = int32_t(c.arg(3)), h = int32_t(c.arg(4));
        if (w < 0) { x += w; w = -w; }
        if (h < 0) { y += h; h = -h; }
        const int64_t x0 = std::max<int64_t>(0, x), x1 = std::min<int64_t>(b->width, x + w);
        const int64_t y0 = std::max<int64_t>(0, y), y1 = std::min<int64_t>(b->height, y + h);
        if (x0 >= x1 || y0 >= y1) return 1;

        const auto clips = dc_clip_rects(dc);
        uint32_t solid = 0;
        const PatternBrush* pat = nullptr;
        if (auto pbi = st->pattern_brushes.find(di->second.brush); pbi != st->pattern_brushes.end() && !pbi->second.pixels.empty())
            pat = &pbi->second;
        else if (auto bi = g.gdi_objects.find(di->second.brush); bi != g.gdi_objects.end() && bi->second.kind == 2)
            solid = colorref_to_bgra(bi->second.color);

        for (int64_t py = y0; py < y1; ++py) {
            for (int64_t px = x0; px < x1; ++px) {
                if (!point_in_rects(clips, int32_t(px), int32_t(py))) continue;
                uint32_t val = 0;
                if (rop == 0x00000042u) val = 0u;
                else if (rop == 0x00ff0062u) val = 0x00ffffffu;
                else if (rop == 0x00550009u) val = (~get_pixel_raw(c, *b, px, py)) & 0x00ffffffu;
                else {
                    const uint32_t src = pat
                        ? pat->pixels[size_t(uint64_t(py) % pat->height) * pat->width + size_t(uint64_t(px) % pat->width)]
                        : solid;
                    val = (rop == 0x005a0049u) ? ((get_pixel_raw(c, *b, px, py) ^ src) & 0x00ffffffu) : src;
                }
                put_pixel(c, *b, px, py, val);
            }
        }
        return 1;
    });

    auto write_dib_rows = [put_pixel](Cpu& c, typename GuestT::GdiObject& bm, uint32_t start, uint32_t lines,
                                      uint32_t bits, uint32_t info, uint32_t usage, uint32_t& err) -> uint32_t {
        uint32_t w = 0, h = 0, bpp = 0, stride = 0, colors = 0, palette = 0, masks[3]{};
        bool top_down = false, bitfields = false;
        if (!dib_parse(c, info, usage, w, h, bpp, stride, top_down, bitfields, masks, colors, palette, err)) return 0;
        if (start >= h || lines == 0) return 0;
        const uint32_t take = std::min(lines, h - start);
        const uint64_t bits_bytes = uint64_t(take) * stride;
        if (!bits || bits_bytes > 0x4000000ull || !check_range(c, bits, uint32_t(bits_bytes), PROT_R)) {
            err = 87;
            return 0;
        }
        const uint32_t copy_w = std::min(w, bm.width);
        uint32_t copied = 0;
        for (uint32_t i = 0; i < take; ++i) {
            const uint32_t scan = start + i;
            if (scan >= bm.height) break;
            const int64_t dst_y = top_down ? int64_t(scan) : int64_t(bm.height - 1u - scan);
            const uint32_t row = bits + i * stride;
            for (uint32_t x = 0; x < copy_w; ++x)
                put_pixel(c, bm, x, dst_y, dib_read_pixel(c, bpp, bitfields, masks, colors, palette, row, x));
            ++copied;
        }
        return copied;
    };

    g.reg.add("gdi32.dll", "SetDIBits", Conv::Stdcall, 7, [&g, fail_err, write_dib_rows](Cpu& c) -> uint32_t {
        auto bi = g.gdi_objects.find(c.arg(1));
        if (bi == g.gdi_objects.end() || bi->second.kind != 1 || !bi->second.bits || bi->second.bpp != 32)
            return fail_err(c, 87);
        uint32_t err = 0;
        const uint32_t copied = write_dib_rows(c, bi->second, c.arg(2), c.arg(3), c.arg(4), c.arg(5), c.arg(6), err);
        if (!copied && err) return fail_err(c, err);
        return copied;
    });

    g.reg.add("gdi32.dll", "CreateDIBitmap", Conv::Stdcall, 6, [&g, fail_err, write_dib_rows](Cpu& c) -> uint32_t {
        const uint32_t hdr = c.arg(1), init_flags = c.arg(2), pj_bits = c.arg(3), pbmi = c.arg(4), usage = c.arg(5);
        if (!check_range(c, hdr, 40, PROT_R)) return fail_err(c, 87);
        const uint32_t hdr_size = c.mem.r32(hdr);
        const int64_t sw = int32_t(c.mem.r32(hdr + 4));
        const int64_t sh = int32_t(c.mem.r32(hdr + 8));
        if (hdr_size < 40 || sw <= 0 || sw > 16384 || sh == 0 || sh > 16384 || sh < -16384)
            return fail_err(c, 87);
        const uint32_t w = uint32_t(sw);
        const uint32_t h = uint32_t(sh < 0 ? -sh : sh);
        if (uint64_t(w) * h * 4u > 0x4000000u) return fail_err(c, 87);

        const uint32_t bits = g.heap.alloc(w * h * 4u);
        std::vector<uint8_t> zeros(size_t(w) * h * 4u, 0);
        g.mem.write_bytes(bits, zeros.data(), uint32_t(zeros.size()));
        const uint32_t handle = 0x72000000u + (++g.gdi_serial);
        g.gdi_objects[handle] = typename GuestT::GdiObject{1, w, h, bits, 32, 0, true, false, w * 4u};

        if ((init_flags & 4u) && pj_bits) {
            uint32_t err = 0;
            const uint32_t copied = write_dib_rows(c, g.gdi_objects[handle], 0, h, pj_bits, pbmi ? pbmi : hdr, usage, err);
            if (!copied && err) {
                g.heap.release(bits);
                g.gdi_objects.erase(handle);
                return fail_err(c, err);
            }
        }
        return handle;
    });

    g.reg.add("gdi32.dll", "GetBitmapBits", Conv::Stdcall, 3, [&g, fail_err](Cpu& c) -> uint32_t {
        auto bi = g.gdi_objects.find(c.arg(0));
        if (bi == g.gdi_objects.end() || bi->second.kind != 1 || !bi->second.bits) return fail_err(c, 6);
        const int32_t cb = int32_t(c.arg(1));
        const uint32_t out = c.arg(2);
        if (cb < 0) return fail_err(c, 87);
        if (!cb || !out) return 0;
        const auto& bm = bi->second;
        const uint32_t pitch = bm.pitch ? bm.pitch : bm.width * 4u;
        const uint64_t total = uint64_t(pitch) * bm.height;
        const uint32_t copy_n = uint32_t(std::min<uint64_t>(uint32_t(cb), total));
        if (!check_range(c, out, copy_n, PROT_W)) return fail_err(c, 87);
        if (bm.top_down) {
            const auto bytes = c.mem.read_bytes(bm.bits, copy_n);
            c.mem.write_bytes(out, bytes.data(), copy_n);
        } else {
            uint32_t rem = copy_n, dst = out;
            for (uint32_t y = 0; y < bm.height && rem > 0; ++y) {
                const uint32_t take = std::min(rem, pitch);
                const uint32_t src = bm.bits + (bm.height - 1u - y) * pitch;
                const auto row = c.mem.read_bytes(src, take);
                c.mem.write_bytes(dst, row.data(), take);
                dst += take;
                rem -= take;
            }
        }
        return copy_n;
    });

    g.reg.add("gdi32.dll", "ExtTextOutW", Conv::Stdcall, 8, [&g, fail_err, dc_bitmap32, dc_clip_rects, point_in_rects, put_pixel](Cpu& c) -> uint32_t {
        const uint32_t dc = c.arg(0), options = c.arg(3), lprect = c.arg(4), text = c.arg(5), lpdx = c.arg(7);
        const int64_t x = int32_t(c.arg(1)), y = int32_t(c.arg(2));
        const int32_t count = int32_t(c.arg(6));
        auto di = g.gdi_dcs.find(dc);
        if (di == g.gdi_dcs.end()) return fail_err(c, 6);
        auto* b = dc_bitmap32(dc);
        if (!b) return fail_err(c, 120);
        if (count < 0 || (count > 0 && (!text || uint64_t(count) * 2u > 0x1000000u || !check_range(c, text, uint32_t(count) * 2u, PROT_R))))
            return fail_err(c, 87);
        if (lprect && !check_range(c, lprect, 16, PROT_R)) return fail_err(c, 87);
        if (lpdx && count > 0 && !check_range(c, lpdx, uint32_t(count) * 4u, PROT_R)) return fail_err(c, 87);

        Rect opt_rect{0, 0, int32_t(b->width), int32_t(b->height)};
        if (lprect) {
            opt_rect = Rect{
                int32_t(c.mem.r32(lprect)), int32_t(c.mem.r32(lprect + 4)),
                int32_t(c.mem.r32(lprect + 8)), int32_t(c.mem.r32(lprect + 12))
            };
        }
        const auto clips = dc_clip_rects(dc);
        const bool eto_clipped = (options & 4u) && lprect != 0;
        const uint32_t fg = colorref_to_bgra(di->second.text_color);
        const uint32_t bg = colorref_to_bgra(di->second.bk_color);

        if ((options & 2u) && lprect) {
            const int64_t rx0 = std::max<int64_t>(0, opt_rect.left);
            const int64_t rx1 = std::min<int64_t>(b->width, opt_rect.right);
            const int64_t ry0 = std::max<int64_t>(0, opt_rect.top);
            const int64_t ry1 = std::min<int64_t>(b->height, opt_rect.bottom);
            for (int64_t py = ry0; py < ry1; ++py)
                for (int64_t px = rx0; px < rx1; ++px)
                    if (point_in_rects(clips, int32_t(px), int32_t(py))) put_pixel(c, *b, px, py, bg);
        }

        uint32_t fh = 16, fw = 8;
        if (auto fi = g.gdi_objects.find(di->second.font); fi != g.gdi_objects.end() && fi->second.kind == 3) {
            fh = fi->second.height ? fi->second.height : 16u;
            fw = fi->second.width ? fi->second.width : std::max(1u, fh / 2u);
        }
        fh = std::min<uint32_t>(fh, 256u);
        fw = std::min<uint32_t>(fw, 256u);
        const int64_t clip_y0 = eto_clipped ? std::max<int64_t>(0, opt_rect.top) : 0;
        const int64_t clip_y1 = eto_clipped ? std::min<int64_t>(b->height, opt_rect.bottom) : int64_t(b->height);
        const int64_t clip_x0 = eto_clipped ? std::max<int64_t>(0, opt_rect.left) : 0;
        const int64_t clip_x1 = eto_clipped ? std::min<int64_t>(b->width, opt_rect.right) : int64_t(b->width);
        const bool opaque = di->second.bk_mode == 2;
        int64_t cur_x = x;
        for (int32_t i = 0; i < count; ++i) {
            const uint16_t ch = uint16_t(c.mem.r(text + uint32_t(i) * 2u, 2));
            const int glyph = ch < 0x20 ? -1 : (ch <= 0x7e ? int(ch - 0x20) : int('?' - 0x20));
            const int64_t adv = lpdx ? int32_t(c.mem.r32(lpdx + uint32_t(i) * 4u)) : int64_t(fw);
            const int64_t py0 = std::max<int64_t>(y, clip_y0);
            const int64_t py1 = std::min<int64_t>(int64_t(y) + int64_t(fh), clip_y1);
            const int64_t px0 = std::max<int64_t>(cur_x, clip_x0);
            const int64_t px1 = std::min<int64_t>(cur_x + int64_t(fw), clip_x1);
            for (int64_t py = py0; py < py1; ++py) {
                const uint64_t cy = uint64_t(py - y);
                for (int64_t px = px0; px < px1; ++px) {
                    const uint64_t cx = uint64_t(px - cur_x);
                    if (!point_in_rects(clips, int32_t(px), int32_t(py))) continue;
                    if (glyph >= 0 && ((kAscii8x8[glyph][cy * 8u / fh] >> (cx * 8u / fw)) & 1u))
                        put_pixel(c, *b, px, py, fg);
                    else if (opaque)
                        put_pixel(c, *b, px, py, bg);
                }
            }
            cur_x += adv;
        }
        return 1;
    });

    g.reg.add("gdi32.dll", "AddFontResourceW", Conv::Stdcall, 1, [fail_err](Cpu& c) -> uint32_t {
        std::u16string path;
        if (!read_wstr_checked(c, c.arg(0), path) || path.empty()) return fail_err(c, 87);
        return fail_err(c, 50); // ERROR_NOT_SUPPORTED: no host font loader
    });

    g.reg.add("gdi32.dll", "AddFontResourceExA", Conv::Stdcall, 3, [fail_err](Cpu& c) -> uint32_t {
        std::string path;
        if (!read_cstr_checked(c, c.arg(0), path) || path.empty() || c.arg(2) != 0) return fail_err(c, 87);
        return fail_err(c, 50); // ERROR_NOT_SUPPORTED: no host font loader
    });

    g.reg.add("gdi32.dll", "EnumFontFamiliesW", Conv::Stdcall, 4, [is_dc_handle, fail_err](Cpu& c) -> uint32_t {
        const uint32_t dc = c.arg(0), family_ptr = c.arg(1), proc = c.arg(2), lparam = c.arg(3);
        if (!is_dc_handle(dc)) return fail_err(c, 6);
        if (!proc) return fail_err(c, 87);
        std::u16string req;
        if (family_ptr) {
            if (!read_wstr_checked(c, family_ptr, req)) return fail_err(c, 87);
            if (!req.empty() && !iequals_u16_ascii(req, "System")) return 1;
        }
        // ENUMLOGFONTW (284 bytes) + NEWTEXTMETRICW (76 bytes) = 360 bytes on guest stack
        struct EspScope { Cpu& cpu; uint32_t saved; ~EspScope() { cpu.reg[ESP] = saved; } } scope{c, c.reg[ESP]};
        c.reg[ESP] -= 368u;
        const uint32_t elf = c.reg[ESP];
        const uint32_t ntm = elf + 284u;
        std::vector<uint8_t> zeros(360, 0);
        c.mem.write_bytes(elf, zeros.data(), 360);
        c.mem.w32(elf + 0, 16); // lfHeight
        c.mem.w32(elf + 4, 8);  // lfWidth
        c.mem.w32(elf + 16, 400); // lfWeight
        const char16_t face[] = u"System";
        for (size_t i = 0; i < 6; ++i) {
            c.mem.w(elf + 28u + uint32_t(i * 2), uint16_t(face[i]), 2);
            c.mem.w(elf + 92u + uint32_t(i * 2), uint16_t(face[i]), 2);
        }
        c.mem.w32(ntm + 0, 16); // tmHeight
        c.mem.w32(ntm + 4, 12); // tmAscent
        c.mem.w32(ntm + 8, 4);  // tmDescent
        c.mem.w32(ntm + 20, 8); // tmAveCharWidth
        c.mem.w32(ntm + 24, 8); // tmMaxCharWidth
        c.mem.w32(ntm + 28, 400); // tmWeight
        c.mem.w32(ntm + 36, 96); // tmDigitizedAspectX
        c.mem.w32(ntm + 40, 96); // tmDigitizedAspectY
        c.mem.w(ntm + 44, 0x20, 2);
        c.mem.w(ntm + 46, 0x7e, 2);
        c.mem.w(ntm + 48, '?', 2);
        c.mem.w(ntm + 50, 0x20, 2);
        c.mem.w32(ntm + 64, 16); // ntmSizeEM
        c.mem.w32(ntm + 68, 16); // ntmCellHeight
        c.mem.w32(ntm + 72, 8);  // ntmAvgWidth
        return c.call(proc, {elf, ntm, 1u, lparam});
    });

    g.reg.add("gdi32.dll", "GetKerningPairsW", Conv::Stdcall, 3, [&g, fail_err](Cpu& c) -> uint32_t {
        if (!g.gdi_dcs.count(c.arg(0))) return fail_err(c, 6);
        if (c.arg(1) > 0 && !c.arg(2)) return fail_err(c, 87);
        return 0; // Fixed-cell font has zero kerning pairs
    });

    g.reg.add("gdi32.dll", "GetTextCharsetInfo", Conv::Stdcall, 3, [&g, fail_err](Cpu& c) -> uint32_t {
        auto di = g.gdi_dcs.find(c.arg(0));
        if (di == g.gdi_dcs.end()) return fail_err(c, 6, 1u); // DEFAULT_CHARSET on failure
        const uint32_t sig = c.arg(1);
        if (sig && !check_range(c, sig, 24, PROT_W)) return fail_err(c, 87, 1u);
        uint32_t charset = 0;
        if (auto fi = g.gdi_objects.find(di->second.font); fi != g.gdi_objects.end() && fi->second.kind == 3)
            charset = fi->second.charset;
        if (sig) {
            for (uint32_t i = 0; i < 24; i += 4) c.mem.w32(sig + i, 0);
            c.mem.w32(sig, 1u); // Basic Latin USB bit
            for (const auto& entry : kCharsetTable) {
                if (entry.charset == charset || (charset == 1 && entry.charset == 0)) {
                    c.mem.w32(sig + 16, entry.csb0);
                    c.mem.w32(sig + 20, entry.csb1);
                    break;
                }
            }
        }
        return charset;
    });

    g.reg.add("gdi32.dll", "TranslateCharsetInfo", Conv::Stdcall, 3, [fail_err](Cpu& c) -> uint32_t {
        const uint32_t src = c.arg(0), cs = c.arg(1), flags = c.arg(2);
        if (!check_range(c, cs, 32, PROT_W)) return fail_err(c, 87);
        const CharsetEntry* match = nullptr;
        if (flags == 1u) { // TCI_SRCCHARSET
            const uint32_t want = (src == 1u) ? 0u : src;
            for (const auto& e : kCharsetTable) if (e.charset == want) { match = &e; break; }
        } else if (flags == 2u) { // TCI_SRCCODEPAGE
            for (const auto& e : kCharsetTable) if (e.acp == src) { match = &e; break; }
        } else if (flags == 3u) { // TCI_SRCFONTSIG (DWORD[2] fsCsb)
            if (!check_range(c, src, 8, PROT_R)) return fail_err(c, 87);
            const uint32_t b0 = c.mem.r32(src), b1 = c.mem.r32(src + 4);
            for (const auto& e : kCharsetTable)
                if ((e.csb0 && (b0 & e.csb0)) || (e.csb1 && (b1 & e.csb1))) { match = &e; break; }
        } else {
            return fail_err(c, 87);
        }
        if (!match) return fail_err(c, 87);
        for (uint32_t i = 0; i < 32; i += 4) c.mem.w32(cs + i, 0);
        c.mem.w32(cs + 0, match->charset);
        c.mem.w32(cs + 4, match->acp);
        c.mem.w32(cs + 8, 1u); // Basic Latin USB bit
        c.mem.w32(cs + 24, match->csb0);
        c.mem.w32(cs + 28, match->csb1);
        return 1;
    });

    g.reg.add("gdi32.dll", "GetPaletteEntries", Conv::Stdcall, 4, [fail_err](Cpu& c) -> uint32_t {
        return fail_err(c, 6); // No palette objects exist in this 32bpp surface
    });

    // ---- ADVAPI32 routes (35) ----

    auto is_valid_reg_key = [&g](uint32_t h) -> bool {
        return (h >= 0x80000000u && h <= 0x80000003u) || g.registry_handles.count(h) || g.steam_registry_keys.count(h);
    };

    g.reg.add("advapi32.dll", "RegCreateKeyW", Conv::Stdcall, 3, [is_valid_reg_key, call_route](Cpu& c) -> uint32_t {
        const uint32_t key = c.arg(0), subkey = c.arg(1), out = c.arg(2);
        if (!check_range(c, out, 4, PROT_W)) return 87;
        std::u16string sub;
        if (subkey) {
            if (!read_wstr_checked(c, subkey, sub)) return 87;
            if (!sub.empty()) return call_route(c, "advapi32.dll", "RegCreateKeyExW", {key, subkey, 0, 0, 0, 0x02000000u, 0, out, 0});
        }
        if (!is_valid_reg_key(key)) return 6;
        c.mem.w32(out, key);
        return 0;
    });

    g.reg.add("advapi32.dll", "RegEnumKeyW", Conv::Stdcall, 4, [&g, call_route](Cpu& c) -> uint32_t {
        const uint32_t key = c.arg(0), idx = c.arg(1), name = c.arg(2), cch = c.arg(3);
        if (cch && (cch > 0x7fffffffu || !check_range(c, name, uint64_t(cch) * 2u, PROT_W))) return 87;
        const uint32_t slot = g.heap.alloc(4);
        c.mem.w32(slot, cch);
        const uint32_t status = call_route(c, "advapi32.dll", "RegEnumKeyExW", {key, idx, name, slot, 0, 0, 0, 0});
        g.heap.release(slot);
        return status;
    });

    g.reg.add("advapi32.dll", "RegFlushKey", Conv::Stdcall, 1, [is_valid_reg_key](Cpu& c) -> uint32_t {
        return is_valid_reg_key(c.arg(0)) ? 0u : 6u;
    });

    g.reg.add("advapi32.dll", "RegQueryValueW", Conv::Stdcall, 4, [&g, call_route](Cpu& c) -> uint32_t {
        const uint32_t key = c.arg(0), subkey = c.arg(1), out = c.arg(2), cb_ptr = c.arg(3);
        if (out && !cb_ptr) return 87;
        if (cb_ptr && !check_range(c, cb_ptr, 4, PROT_R | PROT_W)) return 87;
        if (out) {
            const int32_t cap = int32_t(c.mem.r32(cb_ptr));
            if (cap < 0 || (cap > 0 && !check_range(c, out, uint32_t(cap), PROT_W))) return 87;
        }
        uint32_t target = key;
        bool close_target = false;
        if (subkey) {
            std::u16string sub;
            if (!read_wstr_checked(c, subkey, sub)) return 87;
            if (!sub.empty()) {
                const uint32_t hslot = g.heap.alloc(4);
                const uint32_t st_open = call_route(c, "advapi32.dll", "RegOpenKeyExW", {key, subkey, 0, 1u, hslot});
                target = c.mem.r32(hslot);
                g.heap.release(hslot);
                if (st_open) return st_open;
                close_target = true;
            }
        }
        const uint32_t empty_w = g.put_wstr(u"");
        const uint32_t cap_slot = cb_ptr ? cb_ptr : g.heap.alloc(4);
        if (!cb_ptr) c.mem.w32(cap_slot, 0);
        const uint32_t status = call_route(c, "advapi32.dll", "RegQueryValueExW", {target, empty_w, 0, 0, out, cap_slot});
        if (!cb_ptr) g.heap.release(cap_slot);
        g.heap.release(empty_w);
        if (close_target) call_route(c, "advapi32.dll", "RegCloseKey", {target});
        return status;
    });

    g.reg.add("advapi32.dll", "RegSetValueW", Conv::Stdcall, 5, [&g, call_route](Cpu& c) -> uint32_t {
        const uint32_t key = c.arg(0), subkey = c.arg(1), type = c.arg(2), data = c.arg(3);
        if (type != 1u) return 87; // RegSetValueW only accepts REG_SZ
        std::u16string text;
        if (!read_wstr_checked(c, data, text, 65536)) return 87;
        uint32_t target = key;
        bool close_target = false;
        if (subkey) {
            std::u16string sub;
            if (!read_wstr_checked(c, subkey, sub)) return 87;
            if (!sub.empty()) {
                const uint32_t hslot = g.heap.alloc(4);
                const uint32_t st_create = call_route(c, "advapi32.dll", "RegCreateKeyExW", {key, subkey, 0, 0, 0, 2u, 0, hslot, 0});
                target = c.mem.r32(hslot);
                g.heap.release(hslot);
                if (st_create) return st_create;
                close_target = true;
            }
        }
        const uint32_t empty_w = g.put_wstr(u"");
        const uint32_t bytes = uint32_t((text.size() + 1u) * 2u);
        const uint32_t status = call_route(c, "advapi32.dll", "RegSetValueExW", {target, empty_w, 0, 1u, data, bytes});
        g.heap.release(empty_w);
        if (close_target) call_route(c, "advapi32.dll", "RegCloseKey", {target});
        return status;
    });

    g.reg.add("advapi32.dll", "RegGetValueW", Conv::Stdcall, 7, [&g, call_route](Cpu& c) -> uint32_t {
        const uint32_t key = c.arg(0), subkey = c.arg(1), value = c.arg(2), flags = c.arg(3);
        const uint32_t type_ptr = c.arg(4), out = c.arg(5), cb_ptr = c.arg(6);
        if (out && !cb_ptr) return 87;
        if (type_ptr && !check_range(c, type_ptr, 4, PROT_W)) return 87;
        if (cb_ptr && !check_range(c, cb_ptr, 4, PROT_R | PROT_W)) return 87;
        const uint32_t caller_cap = cb_ptr ? c.mem.r32(cb_ptr) : 0u;
        if (out && caller_cap && !check_range(c, out, caller_cap, PROT_W)) return 87;

        auto zero_on_fail = [&]() {
            if ((flags & 0x20000000u) && out && caller_cap) {
                std::vector<uint8_t> z(caller_cap, 0);
                c.mem.write_bytes(out, z.data(), caller_cap);
            }
        };

        uint32_t target = key;
        bool close_target = false;
        if (subkey) {
            std::u16string sub;
            if (!read_wstr_checked(c, subkey, sub)) { zero_on_fail(); return 87; }
            if (!sub.empty()) {
                const uint32_t hslot = g.heap.alloc(4);
                const uint32_t st_open = call_route(c, "advapi32.dll", "RegOpenKeyExW", {key, subkey, 0, 1u, hslot});
                target = c.mem.r32(hslot);
                g.heap.release(hslot);
                if (st_open) { zero_on_fail(); return st_open; }
                close_target = true;
            }
        }

        const uint32_t tslot = g.heap.alloc(4);
        const uint32_t sslot = g.heap.alloc(4);
        c.mem.w32(tslot, 0);
        c.mem.w32(sslot, 0);
        uint32_t status = call_route(c, "advapi32.dll", "RegQueryValueExW", {target, value, 0, tslot, 0, sslot});
        const uint32_t rtype = c.mem.r32(tslot);
        const uint32_t raw_size = c.mem.r32(sslot);
        std::vector<uint8_t> payload;
        if (!status && raw_size) {
            if (raw_size > (1u << 24)) status = 87;
            else {
                const uint32_t tmp = g.heap.alloc(raw_size);
                c.mem.w32(sslot, raw_size);
                status = call_route(c, "advapi32.dll", "RegQueryValueExW", {target, value, 0, tslot, tmp, sslot});
                if (!status) payload = c.mem.read_bytes(tmp, raw_size);
                g.heap.release(tmp);
            }
        }
        g.heap.release(tslot);
        g.heap.release(sslot);
        if (close_target) call_route(c, "advapi32.dll", "RegCloseKey", {target});
        if (status) { zero_on_fail(); return status; }

        const uint32_t allowed = flags & 0xffffu;
        if (allowed && allowed != 0xffffu) {
            bool ok = false;
            if (rtype == 0 && (allowed & 0x01u)) ok = true;
            else if (rtype == 1 && (allowed & 0x02u)) ok = true;
            else if (rtype == 2 && (allowed & 0x04u)) ok = true;
            else if (rtype == 3 && (allowed & 0x08u)) ok = true;
            else if (rtype == 4 && (allowed & 0x10u)) ok = true;
            else if (rtype == 7 && (allowed & 0x20u)) ok = true;
            else if (rtype == 11 && (allowed & 0x40u)) ok = true;
            if (!ok) { zero_on_fail(); return 1630; } // ERROR_UNSUPPORTED_TYPE
        }

        // RegGetValueW ensures NUL termination on wide string types
        if (rtype == 1 || rtype == 2) {
            if (payload.size() & 1u) payload.push_back(0);
            if (payload.size() < 2 || payload[payload.size() - 2] != 0 || payload[payload.size() - 1] != 0) {
                payload.push_back(0);
                payload.push_back(0);
            }
        }

        if (type_ptr) c.mem.w32(type_ptr, rtype);
        if (cb_ptr) c.mem.w32(cb_ptr, uint32_t(payload.size()));
        if (!out) return 0;
        if (caller_cap < payload.size()) { zero_on_fail(); return 234; }
        if (!payload.empty()) c.mem.write_bytes(out, payload.data(), uint32_t(payload.size()));
        return 0;
    });

    g.reg.add("advapi32.dll", "RegQueryInfoKeyW", Conv::Stdcall, 12, [&g](Cpu& c) -> uint32_t {
        const uint32_t key = c.arg(0), cls = c.arg(1), cls_len = c.arg(2), reserved = c.arg(3);
        const uint32_t subkeys_p = c.arg(4), max_sub_p = c.arg(5), max_cls_p = c.arg(6);
        const uint32_t values_p = c.arg(7), max_vname_p = c.arg(8), max_vdata_p = c.arg(9);
        const uint32_t sec_p = c.arg(10), time_p = c.arg(11);
        if (reserved != 0 || (cls && !cls_len)) return 87;
        for (uint32_t p : {cls_len, subkeys_p, max_sub_p, max_cls_p, values_p, max_vname_p, max_vdata_p, sec_p})
            if (p && !check_range(c, p, 4, PROT_W)) return 87;
        if (time_p && !check_range(c, time_p, 8, PROT_W)) return 87;

        uint32_t n_subkeys = 0, max_sub = 0, n_values = 0, max_vname = 0, max_vdata = 0;
        if (g.steam_registry_keys.count(key)) {
            n_values = 4;
            max_vname = 14; // "steamclientdll"
            max_vdata = uint32_t((g.steam_registry.client.size() + 1u) * 2u);
            if (max_vdata < 14u) max_vdata = 14u;
        } else {
            auto it = g.registry_handles.find(key);
            if (it == g.registry_handles.end()) return 6;
            if (!g.host.registry_call) return 120;
            for (uint32_t idx = 0; idx < 65536; ++idx) {
                Host::RegistryCall q{};
                q.kind = Host::RegistryCall::Kind::EnumKey;
                q.handle = it->second;
                q.index = idx;
                g.host.registry_call(q);
                if (q.status == 259u) break;
                if (q.status) return q.status;
                ++n_subkeys;
                max_sub = std::max<uint32_t>(max_sub, uint32_t(q.name.size()));
            }
            for (uint32_t idx = 0; idx < 65536; ++idx) {
                Host::RegistryCall q{};
                q.kind = Host::RegistryCall::Kind::EnumValue;
                q.handle = it->second;
                q.index = idx;
                g.host.registry_call(q);
                if (q.status == 259u) break;
                if (q.status) return q.status;
                ++n_values;
                max_vname = std::max<uint32_t>(max_vname, uint32_t(q.name.size()));
                max_vdata = std::max<uint32_t>(max_vdata, uint32_t(q.data.size()));
            }
        }

        if (cls) {
            const uint32_t cap = c.mem.r32(cls_len);
            if (cap == 0) return 234;
            if (!check_range(c, cls, 2, PROT_W)) return 87;
            c.mem.w(cls, 0, 2);
        }
        if (cls_len) c.mem.w32(cls_len, 0);
        if (subkeys_p) c.mem.w32(subkeys_p, n_subkeys);
        if (max_sub_p) c.mem.w32(max_sub_p, max_sub);
        if (max_cls_p) c.mem.w32(max_cls_p, 0);
        if (values_p) c.mem.w32(values_p, n_values);
        if (max_vname_p) c.mem.w32(max_vname_p, max_vname);
        if (max_vdata_p) c.mem.w32(max_vdata_p, max_vdata);
        if (sec_p) c.mem.w32(sec_p, 0);
        if (time_p) { c.mem.w32(time_p, 0); c.mem.w32(time_p + 4, 0); }
        return 0;
    });

    g.reg.add("advapi32.dll", "RegNotifyChangeKeyValue", Conv::Stdcall, 5, [&g, is_valid_reg_key](Cpu& c) -> uint32_t {
        if (!is_valid_reg_key(c.arg(0))) return 6;
        if (c.arg(4) && !g.sync_handles.count(c.arg(3))) return 87;
        return 50; // ERROR_NOT_SUPPORTED
    });

    // Crypto and RNG routes
    g.reg.add("advapi32.dll", "SystemFunction036", Conv::Stdcall, 2, [&g, fail_err](Cpu& c) -> uint32_t {
        const uint32_t buf = c.arg(0), len = c.arg(1);
        if (len == 0) return 1;
        if (len > (1u << 24) || !check_range(c, buf, len, PROT_W)) return fail_err(c, 87);
        if (!g.host.random_bytes) return fail_err(c, 120);
        std::vector<uint8_t> bytes(len);
        if (!g.host.random_bytes(bytes.data(), len)) return fail_err(c, 31);
        c.mem.write_bytes(buf, bytes.data(), len);
        return 1;
    });

    g.reg.add("advapi32.dll", "CryptCreateHash", Conv::Stdcall, 5, [&g, st, fail_err](Cpu& c) -> uint32_t {
        const uint32_t prov = c.arg(0), algid = c.arg(1), key = c.arg(2), flags = c.arg(3), out = c.arg(4);
        if (!g.crypto_contexts.count(prov)) return fail_err(c, 0x80090001u); // NTE_BAD_UID
        if (flags != 0) return fail_err(c, 0x80090009u); // NTE_BAD_FLAGS
        if (!check_range(c, out, 4, PROT_W)) return fail_err(c, 87);
        if (key != 0) return fail_err(c, 0x80090003u); // NTE_BAD_KEY
        if (algid != 0x8003u && algid != 0x8004u && algid != 0x800cu) return fail_err(c, 0x80090008u); // NTE_BAD_ALGID
        const uint32_t h = 0x73400000u + (++st->crypto_obj_serial);
        st->hashes[h] = HashObj{prov, algid, false, {}, {}};
        c.mem.w32(out, h);
        return 1;
    });

    g.reg.add("advapi32.dll", "CryptHashData", Conv::Stdcall, 4, [st, fail_err](Cpu& c) -> uint32_t {
        auto it = st->hashes.find(c.arg(0));
        if (it == st->hashes.end()) return fail_err(c, 0x80090002u); // NTE_BAD_HASH
        if (c.arg(3) != 0) return fail_err(c, 0x80090009u);
        if (it->second.finalized) return fail_err(c, 0x8009000bu); // NTE_BAD_HASH_STATE
        const uint32_t ptr = c.arg(1), len = c.arg(2);
        if (len > 0) {
            if (len > (1u << 24) || !check_range(c, ptr, len, PROT_R)) return fail_err(c, 87);
            if (it->second.data.size() + len > (64u << 20)) return fail_err(c, 8); // ERROR_NOT_ENOUGH_MEMORY
            const auto bytes = c.mem.read_bytes(ptr, len);
            it->second.data.insert(it->second.data.end(), bytes.begin(), bytes.end());
        }
        return 1;
    });

    g.reg.add("advapi32.dll", "CryptGetHashParam", Conv::Stdcall, 5, [st, fail_err](Cpu& c) -> uint32_t {
        auto it = st->hashes.find(c.arg(0));
        if (it == st->hashes.end()) return fail_err(c, 0x80090002u);
        if (c.arg(4) != 0) return fail_err(c, 0x80090009u);
        const uint32_t param = c.arg(1), out = c.arg(2), len_ptr = c.arg(3);
        if (!check_range(c, len_ptr, 4, PROT_R | PROT_W)) return fail_err(c, 87);

        auto& h = it->second;
        const uint32_t digest_len = h.algid == 0x8003u ? 16u : (h.algid == 0x8004u ? 20u : 32u);
        std::vector<uint8_t> payload;
        if (param == 1u) { // HP_ALGID
            payload.resize(4);
            std::memcpy(payload.data(), &h.algid, 4);
        } else if (param == 4u) { // HP_HASHSIZE
            payload.resize(4);
            std::memcpy(payload.data(), &digest_len, 4);
        } else if (param == 2u) { // HP_HASHVAL
            if (!h.finalized) {
                if (h.algid == 0x8003u) h.digest = hash_md5(h.data);
                else if (h.algid == 0x8004u) h.digest = hash_sha1(h.data);
                else h.digest = hash_sha256(h.data);
                h.finalized = true;
            }
            payload = h.digest;
        } else {
            return fail_err(c, 0x8009000au); // NTE_BAD_TYPE
        }

        const uint32_t cap = c.mem.r32(len_ptr);
        c.mem.w32(len_ptr, uint32_t(payload.size()));
        if (!out) return 1;
        if (cap < payload.size()) return fail_err(c, 234); // ERROR_MORE_DATA
        if (!check_range(c, out, uint32_t(payload.size()), PROT_W)) return fail_err(c, 87);
        c.mem.write_bytes(out, payload.data(), uint32_t(payload.size()));
        return 1;
    });

    g.reg.add("advapi32.dll", "CryptDestroyHash", Conv::Stdcall, 1, [st, fail_err](Cpu& c) -> uint32_t {
        if (!st->hashes.erase(c.arg(0))) return fail_err(c, 0x80090002u);
        return 1;
    });

    g.reg.add("advapi32.dll", "CryptImportKey", Conv::Stdcall, 6, [&g, st, fail_err](Cpu& c) -> uint32_t {
        const uint32_t prov = c.arg(0), data = c.arg(1), len = c.arg(2), pub = c.arg(3), out = c.arg(5);
        if (!g.crypto_contexts.count(prov)) return fail_err(c, 0x80090001u);
        if (!check_range(c, out, 4, PROT_W)) return fail_err(c, 87);
        if (pub != 0) return fail_err(c, 0x80090003u);
        if (len < 8 || len > 4096 || !check_range(c, data, len, PROT_R)) return fail_err(c, 87);
        const uint8_t btype = c.mem.r8(data);
        const uint8_t bver = c.mem.r8(data + 1);
        const uint32_t algid = c.mem.r32(data + 4);
        if (btype != 8u || bver != 2u) return fail_err(c, 0x8009000au); // NTE_BAD_TYPE
        if (algid != 0x6801u) return fail_err(c, 0x80090008u); // Only CALG_RC4 plaintext key blob supported
        if (len < 12) return fail_err(c, 87);
        const uint32_t klen = c.mem.r32(data + 8);
        if (klen == 0 || klen > 256 || 12u + klen > len) return fail_err(c, 87);
        KeyObj ko{};
        ko.prov = prov;
        ko.algid = algid;
        ko.rc4.raw = c.mem.read_bytes(data + 12, klen);
        ko.rc4.reset();
        const uint32_t h = 0x73800000u + (++st->crypto_obj_serial);
        st->keys[h] = std::move(ko);
        c.mem.w32(out, h);
        return 1;
    });

    g.reg.add("advapi32.dll", "CryptEncrypt", Conv::Stdcall, 7, [st, fail_err](Cpu& c) -> uint32_t {
        auto ki = st->keys.find(c.arg(0));
        if (ki == st->keys.end()) return fail_err(c, 0x80090003u); // NTE_BAD_KEY
        const uint32_t hhash = c.arg(1), final_blk = c.arg(2), flags = c.arg(3);
        const uint32_t data = c.arg(4), len_ptr = c.arg(5), buf_len = c.arg(6);
        if (flags != 0) return fail_err(c, 0x80090009u);
        if (!check_range(c, len_ptr, 4, PROT_R | PROT_W)) return fail_err(c, 87);
        HashObj* hash = nullptr;
        if (hhash != 0) {
            auto hi = st->hashes.find(hhash);
            if (hi == st->hashes.end()) return fail_err(c, 0x80090002u);
            if (hi->second.finalized) return fail_err(c, 0x8009000bu);
            hash = &hi->second;
        }
        const uint32_t data_len = c.mem.r32(len_ptr);
        if (!data) {
            c.mem.w32(len_ptr, data_len);
            return 1;
        }
        if (buf_len < data_len) {
            c.mem.w32(len_ptr, data_len);
            return fail_err(c, 234);
        }
        if (data_len > (1u << 24) || (data_len && !check_range(c, data, data_len, PROT_R | PROT_W)))
            return fail_err(c, 87);
        if (data_len) {
            std::vector<uint8_t> buf = c.mem.read_bytes(data, data_len);
            if (hash) hash->data.insert(hash->data.end(), buf.begin(), buf.end());
            ki->second.rc4.crypt(buf);
            c.mem.write_bytes(data, buf.data(), data_len);
        }
        if (final_blk) ki->second.rc4.reset();
        c.mem.w32(len_ptr, data_len);
        return 1;
    });

    g.reg.add("advapi32.dll", "CryptDestroyKey", Conv::Stdcall, 1, [st, fail_err](Cpu& c) -> uint32_t {
        if (!st->keys.erase(c.arg(0))) return fail_err(c, 0x80090003u);
        return 1;
    });

    // SID routes
    g.reg.add("advapi32.dll", "AllocateAndInitializeSid", Conv::Stdcall, 11, [&g, st, fail_err](Cpu& c) -> uint32_t {
        const uint32_t auth_ptr = c.arg(0), count = c.arg(1) & 0xffu, out = c.arg(10);
        if (!check_range(c, auth_ptr, 6, PROT_R) || !check_range(c, out, 4, PROT_W) || count > 8)
            return fail_err(c, 87);
        const uint32_t total = 8u + 4u * count;
        const uint32_t sid = g.heap.alloc(total);
        const auto auth = c.mem.read_bytes(auth_ptr, 6);
        c.mem.w8(sid, 1);
        c.mem.w8(sid + 1, uint8_t(count));
        c.mem.write_bytes(sid + 2, auth.data(), 6);
        for (uint32_t i = 0; i < count; ++i) c.mem.w32(sid + 8u + i * 4u, c.arg(2u + i));
        st->allocated_sids.insert(sid);
        c.mem.w32(out, sid);
        return 1;
    });

    g.reg.add("advapi32.dll", "FreeSid", Conv::Stdcall, 1, [&g, st](Cpu& c) -> uint32_t {
        const uint32_t sid = c.arg(0);
        if (!sid) return 0;
        if (st->allocated_sids.erase(sid)) {
            g.heap.release(sid);
            return 0;
        }
        return sid; // FreeSid returns pSid on failure, NULL on success
    });

    g.reg.add("advapi32.dll", "GetLengthSid", Conv::Stdcall, 1, [fail_err](Cpu& c) -> uint32_t {
        uint8_t count = 0;
        uint32_t total = 0;
        if (!parse_sid(c, c.arg(0), count, total)) return fail_err(c, 1337); // ERROR_INVALID_SID
        return total;
    });

    g.reg.add("advapi32.dll", "CopySid", Conv::Stdcall, 3, [fail_err](Cpu& c) -> uint32_t {
        const uint32_t dst_len = c.arg(0), dst = c.arg(1), src = c.arg(2);
        uint8_t count = 0;
        uint32_t total = 0;
        if (!parse_sid(c, src, count, total)) return fail_err(c, 1337);
        if (!dst) return fail_err(c, 87);
        if (dst_len < total) return fail_err(c, 122);
        if (!check_range(c, dst, total, PROT_W)) return fail_err(c, 87);
        const auto bytes = c.mem.read_bytes(src, total);
        c.mem.write_bytes(dst, bytes.data(), total);
        return 1;
    });

    g.reg.add("advapi32.dll", "GetSidSubAuthorityCount", Conv::Stdcall, 1, [fail_err](Cpu& c) -> uint32_t {
        uint8_t count = 0;
        uint32_t total = 0;
        if (!parse_sid(c, c.arg(0), count, total)) return fail_err(c, 1337);
        return c.arg(0) + 1u;
    });

    g.reg.add("advapi32.dll", "GetSidSubAuthority", Conv::Stdcall, 2, [fail_err](Cpu& c) -> uint32_t {
        uint8_t count = 0;
        uint32_t total = 0;
        if (!parse_sid(c, c.arg(0), count, total)) return fail_err(c, 1337);
        const uint32_t idx = c.arg(1);
        if (idx >= count) return fail_err(c, 87);
        return c.arg(0) + 8u + 4u * idx;
    });

    // Token, LUID, privilege, and security routes
    g.reg.add("advapi32.dll", "AllocateLocallyUniqueId", Conv::Stdcall, 1, [st, fail_err](Cpu& c) -> uint32_t {
        const uint32_t luid = c.arg(0);
        if (!check_range(c, luid, 8, PROT_W)) return fail_err(c, 87);
        const uint64_t val = ++st->luid_serial;
        c.mem.w32(luid, uint32_t(val));
        c.mem.w32(luid + 4, uint32_t(val >> 32));
        return 1;
    });

    g.reg.add("advapi32.dll", "MapGenericMask", Conv::Stdcall, 2, [](Cpu& c) -> uint32_t {
        const uint32_t mask_p = c.arg(0), gm = c.arg(1);
        if (!check_range(c, mask_p, 4, PROT_R | PROT_W) || !check_range(c, gm, 16, PROT_R)) return 0;
        uint32_t m = c.mem.r32(mask_p);
        if (m & 0x80000000u) m |= c.mem.r32(gm + 0);
        if (m & 0x40000000u) m |= c.mem.r32(gm + 4);
        if (m & 0x20000000u) m |= c.mem.r32(gm + 8);
        if (m & 0x10000000u) m |= c.mem.r32(gm + 12);
        m &= ~0xf0000000u;
        c.mem.w32(mask_p, m);
        return 0;
    });

    g.reg.add("advapi32.dll", "BuildTrusteeWithSidW", Conv::Stdcall, 2, [](Cpu& c) -> uint32_t {
        const uint32_t trustee = c.arg(0), sid = c.arg(1);
        if (!check_range(c, trustee, 20, PROT_W)) return 0;
        c.mem.w32(trustee + 0, 0);
        c.mem.w32(trustee + 4, 0);
        c.mem.w32(trustee + 8, 0);  // TRUSTEE_IS_SID
        c.mem.w32(trustee + 12, 0); // TRUSTEE_IS_UNKNOWN
        c.mem.w32(trustee + 16, sid);
        return 0;
    });

    g.reg.add("advapi32.dll", "OpenProcessToken", Conv::Stdcall, 3, [&g, st, fail_err](Cpu& c) -> uint32_t {
        const uint32_t proc = c.arg(0), access = c.arg(1), out = c.arg(2);
        if (!check_range(c, out, 4, PROT_W)) return fail_err(c, 87);
        if (proc != 0xffffffffu && !g.process_handles.count(proc)) return fail_err(c, 6);
        if (!access) return fail_err(c, 5); // ERROR_ACCESS_DENIED
        const uint32_t h = 0x75800000u + (++st->token_serial);
        st->tokens[h] = TokenObj{true, 0, access};
        c.mem.w32(out, h);
        return 1;
    });

    g.reg.add("advapi32.dll", "DuplicateToken", Conv::Stdcall, 3, [st, fail_err](Cpu& c) -> uint32_t {
        const uint32_t src = c.arg(0), level = c.arg(1), out = c.arg(2);
        if (!check_range(c, out, 4, PROT_W)) return fail_err(c, 87);
        auto it = st->tokens.find(src);
        if (it == st->tokens.end()) return fail_err(c, 6);
        if (level > 3u) return fail_err(c, 87);
        const uint32_t h = 0x75800000u + (++st->token_serial);
        st->tokens[h] = TokenObj{false, level, it->second.access};
        c.mem.w32(out, h);
        return 1;
    });

    g.reg.add("advapi32.dll", "GetTokenInformation", Conv::Stdcall, 5, [st, fail_err](Cpu& c) -> uint32_t {
        const uint32_t h = c.arg(0), cls = c.arg(1), buf = c.arg(2), cap = c.arg(3), ret_len = c.arg(4);
        if (!check_range(c, ret_len, 4, PROT_W)) return fail_err(c, 87);
        auto it = st->tokens.find(h);
        if (it == st->tokens.end()) return fail_err(c, 6);

        const std::vector<uint8_t> user_sid = make_sid_bytes(5, {21, 0, 0, 0, 1000});
        const std::vector<uint8_t> group_sid = make_sid_bytes(5, {21, 0, 0, 0, 513});
        auto write_sid_struct = [&](uint32_t header_bytes, const std::vector<uint8_t>& sid) -> uint32_t {
            const uint32_t need = header_bytes + uint32_t(sid.size());
            c.mem.w32(ret_len, need);
            if (!buf || cap < need) return fail_err(c, 122);
            if (!check_range(c, buf, need, PROT_W)) return fail_err(c, 87);
            c.mem.w32(buf, buf + header_bytes);
            if (header_bytes >= 8) c.mem.w32(buf + 4, 0);
            c.mem.write_bytes(buf + header_bytes, sid.data(), uint32_t(sid.size()));
            return 1;
        };
        auto write_u32 = [&](uint32_t val) -> uint32_t {
            c.mem.w32(ret_len, 4);
            if (!buf || cap < 4) return fail_err(c, 122);
            if (!check_range(c, buf, 4, PROT_W)) return fail_err(c, 87);
            c.mem.w32(buf, val);
            return 1;
        };

        switch (cls) {
        case 1: return write_sid_struct(8, user_sid);   // TokenUser
        case 2: return write_u32(0);                    // TokenGroups (GroupCount = 0)
        case 3: return write_u32(0);                    // TokenPrivileges (PrivilegeCount = 0)
        case 4: return write_sid_struct(4, user_sid);   // TokenOwner
        case 5: return write_sid_struct(4, group_sid);  // TokenPrimaryGroup
        case 8: return write_u32(it->second.primary ? 1u : 2u); // TokenType
        case 9:                                         // TokenImpersonationLevel
            if (it->second.primary) return fail_err(c, 87);
            return write_u32(it->second.impersonation_level);
        case 18: return write_u32(1);                   // TokenElevationTypeDefault
        case 20: return write_u32(0);                   // TokenElevation (not elevated)
        default: return fail_err(c, 50);                // ERROR_NOT_SUPPORTED
        }
    });

    g.reg.add("advapi32.dll", "LookupAccountSidW", Conv::Stdcall, 7, [fail_err](Cpu& c) -> uint32_t {
        const uint32_t sys_ptr = c.arg(0), sid_ptr = c.arg(1), name_ptr = c.arg(2), name_len_p = c.arg(3);
        const uint32_t dom_ptr = c.arg(4), dom_len_p = c.arg(5), use_ptr = c.arg(6);
        if (!check_range(c, name_len_p, 4, PROT_R | PROT_W) ||
            !check_range(c, dom_len_p, 4, PROT_R | PROT_W) ||
            !check_range(c, use_ptr, 4, PROT_W)) return fail_err(c, 87);
        if (sys_ptr) {
            std::u16string sys;
            if (!read_wstr_checked(c, sys_ptr, sys)) return fail_err(c, 87);
            if (!sys.empty()) return fail_err(c, 50);
        }
        uint8_t count = 0;
        uint32_t total = 0;
        if (!parse_sid(c, sid_ptr, count, total)) return fail_err(c, 1337);
        const std::vector<uint8_t> sid = c.mem.read_bytes(sid_ptr, total);

        std::u16string name, dom;
        uint32_t use = 0;
        if (sid == make_sid_bytes(5, {21, 0, 0, 0, 1000})) {
            name = u"Player"; dom = u"XBOXNATIVE"; use = 1; // SidTypeUser
        } else if (sid == make_sid_bytes(1, {0})) {
            name = u"Everyone"; dom = u""; use = 5; // SidTypeWellKnownGroup
        } else if (sid == make_sid_bytes(5, {18})) {
            name = u"SYSTEM"; dom = u"NT AUTHORITY"; use = 5;
        } else {
            return fail_err(c, 1332); // ERROR_NONE_MAPPED
        }

        const uint32_t cap_name = c.mem.r32(name_len_p);
        const uint32_t cap_dom = c.mem.r32(dom_len_p);
        const uint32_t need_name = uint32_t(name.size() + 1u);
        const uint32_t need_dom = uint32_t(dom.size() + 1u);
        if (!name_ptr || !dom_ptr || cap_name < need_name || cap_dom < need_dom) {
            c.mem.w32(name_len_p, need_name);
            c.mem.w32(dom_len_p, need_dom);
            return fail_err(c, 122); // ERROR_INSUFFICIENT_BUFFER
        }
        if (!check_range(c, name_ptr, need_name * 2u, PROT_W) || !check_range(c, dom_ptr, need_dom * 2u, PROT_W))
            return fail_err(c, 87);
        for (size_t i = 0; i <= name.size(); ++i) c.mem.w(name_ptr + uint32_t(i * 2), i < name.size() ? name[i] : 0, 2);
        for (size_t i = 0; i <= dom.size(); ++i) c.mem.w(dom_ptr + uint32_t(i * 2), i < dom.size() ? dom[i] : 0, 2);
        c.mem.w32(name_len_p, uint32_t(name.size()));
        c.mem.w32(dom_len_p, uint32_t(dom.size()));
        c.mem.w32(use_ptr, use);
        return 1;
    });

    g.reg.add("advapi32.dll", "LookupPrivilegeValueW", Conv::Stdcall, 3, [fail_err](Cpu& c) -> uint32_t {
        const uint32_t sys_ptr = c.arg(0), name_ptr = c.arg(1), luid_ptr = c.arg(2);
        if (!check_range(c, luid_ptr, 8, PROT_W)) return fail_err(c, 87);
        if (sys_ptr) {
            std::u16string sys;
            if (!read_wstr_checked(c, sys_ptr, sys)) return fail_err(c, 87);
            if (!sys.empty()) return fail_err(c, 50);
        }
        std::u16string name;
        if (!read_wstr_checked(c, name_ptr, name) || name.empty()) return fail_err(c, 87);
        uint32_t low = 0;
        if (!lookup_privilege_luid(name, low)) return fail_err(c, 1313); // ERROR_NO_SUCH_PRIVILEGE
        c.mem.w32(luid_ptr, low);
        c.mem.w32(luid_ptr + 4, 0);
        return 1;
    });

    g.reg.add("advapi32.dll", "AdjustTokenPrivileges", Conv::Stdcall, 6, [st, fail_err](Cpu& c) -> uint32_t {
        if (!st->tokens.count(c.arg(0))) return fail_err(c, 6);
        if (!c.arg(1) && !c.arg(2)) return fail_err(c, 87);
        return fail_err(c, 5); // ERROR_ACCESS_DENIED: guest token cannot elevate privileges
    });

    g.reg.add("advapi32.dll", "GetNamedSecurityInfoW", Conv::Stdcall, 8, [](Cpu& c) -> uint32_t {
        std::u16string name;
        if (!read_wstr_checked(c, c.arg(0), name) || name.empty()) return 87;
        for (uint32_t idx = 3; idx <= 7; ++idx) {
            const uint32_t p = c.arg(idx);
            if (p) {
                if (!check_range(c, p, 4, PROT_W)) return 87;
                c.mem.w32(p, 0);
            }
        }
        return 50; // ERROR_NOT_SUPPORTED
    });

    g.reg.add("advapi32.dll", "GetEffectiveRightsFromAclW", Conv::Stdcall, 3, [](Cpu& c) -> uint32_t {
        const uint32_t trustee = c.arg(1), out = c.arg(2);
        if (!check_range(c, trustee, 20, PROT_R) || !check_range(c, out, 4, PROT_W)) return 87;
        c.mem.w32(out, 0);
        return 50; // ERROR_NOT_SUPPORTED
    });

    g.reg.add("advapi32.dll", "AccessCheck", Conv::Stdcall, 8, [st, fail_err](Cpu& c) -> uint32_t {
        const uint32_t sd = c.arg(0), tok_h = c.arg(1), gm = c.arg(3);
        const uint32_t priv_len = c.arg(5), granted = c.arg(6), status = c.arg(7);
        if (!check_range(c, sd, 20, PROT_R) || !check_range(c, gm, 16, PROT_R) ||
            !check_range(c, priv_len, 4, PROT_R | PROT_W) ||
            !check_range(c, granted, 4, PROT_W) || !check_range(c, status, 4, PROT_W)) return fail_err(c, 87);
        auto it = st->tokens.find(tok_h);
        if (it == st->tokens.end()) return fail_err(c, 6);
        if (it->second.primary) return fail_err(c, 1309); // ERROR_NO_IMPERSONATION_TOKEN
        c.mem.w32(granted, 0);
        c.mem.w32(status, 0);
        return fail_err(c, 50); // ERROR_NOT_SUPPORTED
    });

    g.reg.add("advapi32.dll", "SetFileSecurityW", Conv::Stdcall, 3, [fail_err](Cpu& c) -> uint32_t {
        std::u16string name;
        if (!read_wstr_checked(c, c.arg(0), name) || name.empty() || !check_range(c, c.arg(2), 20, PROT_R))
            return fail_err(c, 87);
        return fail_err(c, 50); // ERROR_NOT_SUPPORTED
    });

    // ---- WS2_32 routes (13) ----
    static constexpr uint32_t kMaxSockIo = 16u << 20;
    static constexpr uint32_t kMaxSockMeta = 4096u;
    static constexpr uint32_t kMaxWsaBufs = 1024u;

    auto ws_fail = [set_err](Cpu& c, uint32_t err, uint32_t ret = 0xffffffffu) -> uint32_t {
        set_err(c, err);
        return ret;
    };
    auto ws_host = [&g, ws_fail](Cpu& c, Host::SocketCall& q, uint32_t fail_ret = 0xffffffffu) -> bool {
        if (!g.host.socket_call) { ws_fail(c, 10045, fail_ret); return false; }
        g.host.socket_call(q);
        if (!q.supported) { ws_fail(c, 10045, fail_ret); return false; }
        if (q.result < 0 && q.last_error) ws_fail(c, q.last_error, fail_ret);
        return true;
    };
    auto is_event_handle = [&g](uint32_t h) -> bool {
        auto it = g.sync_handles.find(h);
        return it != g.sync_handles.end() && g.sync_objects[it->second].kind == GuestT::SyncKind::Event;
    };
    auto signal_event = [&g](uint32_t h, bool state) {
        auto it = g.sync_handles.find(h);
        if (it == g.sync_handles.end()) return;
        auto& o = g.sync_objects[it->second];
        if (o.kind != GuestT::SyncKind::Event) return;
        o.signaled = state;
        if (o.native_event) {
            if (state) g.native_event_set(o.native_event);
            else g.native_event_reset(o.native_event);
        }
    };

    g.reg.add("ws2_32.dll", "WSACreateEvent", Conv::Stdcall, 0, [&g](Cpu&) -> uint32_t {
        return g.create_sync(GuestT::SyncKind::Event, 0, false, true, false, 0, 0, 0);
    });

    g.reg.add("ws2_32.dll", "WSACloseEvent", Conv::Stdcall, 1, [&g, st, is_event_handle, ws_fail](Cpu& c) -> uint32_t {
        const uint32_t h = c.arg(0);
        if (!is_event_handle(h)) return ws_fail(c, 6, 0);
        for (auto it = st->event_select.begin(); it != st->event_select.end();)
            it = (it->second.event_handle == h) ? st->event_select.erase(it) : std::next(it);
        g.close_sync(h);
        return 1;
    });

    g.reg.add("ws2_32.dll", "WSASetEvent", Conv::Stdcall, 1, [is_event_handle, signal_event, ws_fail](Cpu& c) -> uint32_t {
        if (!is_event_handle(c.arg(0))) return ws_fail(c, 6, 0);
        signal_event(c.arg(0), true);
        return 1;
    });

    g.reg.add("ws2_32.dll", "WSAResetEvent", Conv::Stdcall, 1, [is_event_handle, signal_event, ws_fail](Cpu& c) -> uint32_t {
        if (!is_event_handle(c.arg(0))) return ws_fail(c, 6, 0);
        signal_event(c.arg(0), false);
        return 1;
    });

    g.reg.add("ws2_32.dll", "WSAEventSelect", Conv::Stdcall, 3, [&g, st, is_event_handle, ws_fail](Cpu& c) -> uint32_t {
        if (!g.host.wsa_startup_count) return ws_fail(c, 10093);
        const uint32_t sock = c.arg(0), ev = c.arg(1), mask = c.arg(2);
        uintptr_t native = ~uintptr_t(0);
        if (!g.host.lookup_socket(sock, native)) return ws_fail(c, 10038);
        if (mask == 0) {
            st->event_select.erase(sock);
            return 0;
        }
        if ((mask & ~0x3ffu) || !is_event_handle(ev)) return ws_fail(c, 10022);
        if (g.host.socket_call) {
            Host::SocketCall q{};
            q.kind = Host::SocketCall::Kind::IoctlSocket;
            q.socket = native;
            q.args[0] = 0x8004667eu; // FIONBIO
            q.args[1] = 1;
            g.host.socket_call(q);
        }
        st->event_select[sock] = EventSelectBinding{ev, mask};
        return 0;
    });

    g.reg.add("ws2_32.dll", "WSAWaitForMultipleEvents", Conv::Stdcall, 5, [&g, st, is_event_handle, signal_event, ws_fail](Cpu& c) -> uint32_t {
        const uint32_t count = c.arg(0), events_ptr = c.arg(1), wait_all = c.arg(2), timeout = c.arg(3);
        if (count == 0 || count > 64 || !check_range(c, events_ptr, count * 4u, PROT_R))
            return ws_fail(c, 87, 0xffffffffu);
        std::set<uint32_t> watched;
        for (uint32_t i = 0; i < count; ++i) {
            const uint32_t h = c.mem.r32(events_ptr + i * 4u);
            if (!is_event_handle(h)) return ws_fail(c, 6, 0xffffffffu);
            watched.insert(h);
        }
        // Poll sockets associated with any waited event before delegating to kernel wait
        if (g.host.socket_call && !st->event_select.empty()) {
            Host::SocketCall q{};
            q.kind = Host::SocketCall::Kind::Select;
            q.has_timeout = true;
            q.timeout_sec = 0;
            q.timeout_usec = 0;
            std::map<uintptr_t, uint32_t> native_to_ev;
            for (const auto& kv : st->event_select) {
                if (!watched.count(kv.second.event_handle)) continue;
                uintptr_t native = ~uintptr_t(0);
                if (!g.host.lookup_socket(kv.first, native)) continue;
                native_to_ev[native] = kv.second.event_handle;
                if (kv.second.mask & (1u | 8u | 32u)) q.read_fds.push_back(native);
                if (kv.second.mask & (2u | 16u)) q.write_fds.push_back(native);
                if (kv.second.mask & 4u) q.except_fds.push_back(native);
            }
            if (!q.read_fds.empty() || !q.write_fds.empty() || !q.except_fds.empty()) {
                g.host.socket_call(q);
                if (q.supported && q.result > 0) {
                    for (uintptr_t fd : q.read_fds) if (native_to_ev.count(fd)) signal_event(native_to_ev[fd], true);
                    for (uintptr_t fd : q.write_fds) if (native_to_ev.count(fd)) signal_event(native_to_ev[fd], true);
                    for (uintptr_t fd : q.except_fds) if (native_to_ev.count(fd)) signal_event(native_to_ev[fd], true);
                }
            }
        }
        return g.sync_wait_multiple(c, count, events_ptr, wait_all != 0, timeout, false);
    });

    auto complete_overlapped = [st, signal_event](Cpu& c, uint32_t sock, uint32_t ov, uint32_t bytes, uint32_t flags, uint32_t err) {
        if (!ov) return;
        c.mem.w32(ov + 0, err);
        c.mem.w32(ov + 4, bytes);
        st->overlapped_results[ov] = OverlappedResult{sock, bytes, flags, err};
        const uint32_t ev = c.mem.r32(ov + 16);
        if (ev) signal_event(ev, true);
    };

    g.reg.add("ws2_32.dll", "WSAGetOverlappedResult", Conv::Stdcall, 5, [&g, st, ws_fail](Cpu& c) -> uint32_t {
        if (!g.host.wsa_startup_count) return ws_fail(c, 10093, 0);
        const uint32_t sock = c.arg(0), ov = c.arg(1), xfer_p = c.arg(2), wait = c.arg(3), flags_p = c.arg(4);
        uintptr_t native = ~uintptr_t(0);
        if (!g.host.lookup_socket(sock, native)) return ws_fail(c, 10038, 0);
        if (!check_range(c, ov, 20, PROT_R) || !check_range(c, xfer_p, 4, PROT_W) || !check_range(c, flags_p, 4, PROT_W))
            return ws_fail(c, 10014, 0);
        auto it = st->overlapped_results.find(ov);
        if (it == st->overlapped_results.end() || it->second.socket != sock)
            return ws_fail(c, wait ? 10045u : 996u, 0); // WSAEOPNOTSUPP or WSA_IO_INCOMPLETE
        c.mem.w32(xfer_p, it->second.bytes);
        c.mem.w32(flags_p, it->second.flags);
        if (it->second.error) return ws_fail(c, it->second.error, 0);
        return 1;
    });

    auto wsa_send_common = [&g, ws_fail, ws_host, complete_overlapped](Cpu& c, bool has_to) -> uint32_t {
        if (!g.host.wsa_startup_count) return ws_fail(c, 10093);
        const uint32_t sock = c.arg(0), bufs = c.arg(1), count = c.arg(2), sent_p = c.arg(3), flags = c.arg(4);
        const uint32_t to = has_to ? c.arg(5) : 0u;
        const int32_t tolen = has_to ? int32_t(c.arg(6)) : 0;
        const uint32_t ov = has_to ? c.arg(7) : c.arg(5);
        const uint32_t comp = has_to ? c.arg(8) : c.arg(6);
        uintptr_t native = ~uintptr_t(0);
        if (!g.host.lookup_socket(sock, native)) return ws_fail(c, 10038);
        if (comp) return ws_fail(c, 10045);
        if (!ov && !sent_p) return ws_fail(c, 10014);
        if (sent_p && !check_range(c, sent_p, 4, PROT_W)) return ws_fail(c, 10014);
        if (ov && !check_range(c, ov, 20, PROT_R | PROT_W)) return ws_fail(c, 10014);
        if (count > kMaxWsaBufs) return ws_fail(c, 10022);
        if (count && !check_range(c, bufs, count * 8u, PROT_R)) return ws_fail(c, 10014);

        Host::SocketCall q{};
        q.kind = has_to ? Host::SocketCall::Kind::SendTo : Host::SocketCall::Kind::Send;
        q.socket = native;
        q.args[0] = flags;
        if (has_to && to) {
            if (tolen < 0 || uint32_t(tolen) > kMaxSockMeta || (tolen > 0 && !check_range(c, to, uint32_t(tolen), PROT_R)))
                return ws_fail(c, tolen > int32_t(kMaxSockMeta) ? 10022u : 10014u);
            q.has_addr = true;
            if (tolen > 0) q.addr = c.mem.read_bytes(to, uint32_t(tolen));
        }

        for (uint32_t i = 0; i < count; ++i) {
            const uint32_t blen = c.mem.r32(bufs + i * 8u);
            const uint32_t bptr = c.mem.r32(bufs + i * 8u + 4u);
            if (!blen) continue;
            if (q.data.size() >= kMaxSockIo) break;
            const uint32_t take = uint32_t(std::min<uint64_t>(blen, kMaxSockIo - q.data.size()));
            if (!check_range(c, bptr, take, PROT_R)) return ws_fail(c, 10014);
            const auto chunk = c.mem.read_bytes(bptr, take);
            q.data.insert(q.data.end(), chunk.begin(), chunk.end());
        }

        if (!ws_host(c, q) || q.result < 0) return 0xffffffffu;
        if (sent_p) c.mem.w32(sent_p, uint32_t(q.result));
        complete_overlapped(c, sock, ov, uint32_t(q.result), 0, 0);
        return 0;
    };
    g.reg.add("ws2_32.dll", "WSASend", Conv::Stdcall, 7, [wsa_send_common](Cpu& c) { return wsa_send_common(c, false); });
    g.reg.add("ws2_32.dll", "WSASendTo", Conv::Stdcall, 9, [wsa_send_common](Cpu& c) { return wsa_send_common(c, true); });

    auto wsa_recv_common = [&g, ws_fail, ws_host, complete_overlapped](Cpu& c, bool has_from) -> uint32_t {
        if (!g.host.wsa_startup_count) return ws_fail(c, 10093);
        const uint32_t sock = c.arg(0), bufs = c.arg(1), count = c.arg(2), recvd_p = c.arg(3), flags_p = c.arg(4);
        const uint32_t from = has_from ? c.arg(5) : 0u;
        const uint32_t fromlen = has_from ? c.arg(6) : 0u;
        const uint32_t ov = has_from ? c.arg(7) : c.arg(5);
        const uint32_t comp = has_from ? c.arg(8) : c.arg(6);
        uintptr_t native = ~uintptr_t(0);
        if (!g.host.lookup_socket(sock, native)) return ws_fail(c, 10038);
        if (comp) return ws_fail(c, 10045);
        if (!check_range(c, flags_p, 4, PROT_R | PROT_W)) return ws_fail(c, 10014);
        if (!ov && !recvd_p) return ws_fail(c, 10014);
        if (recvd_p && !check_range(c, recvd_p, 4, PROT_W)) return ws_fail(c, 10014);
        if (ov && !check_range(c, ov, 20, PROT_R | PROT_W)) return ws_fail(c, 10014);
        if (count > kMaxWsaBufs) return ws_fail(c, 10022);
        if (count && !check_range(c, bufs, count * 8u, PROT_R)) return ws_fail(c, 10014);

        struct Slice { uint32_t ptr, len; };
        std::vector<Slice> slices;
        slices.reserve(count);
        uint32_t total_cap = 0;
        for (uint32_t i = 0; i < count; ++i) {
            const uint32_t blen = c.mem.r32(bufs + i * 8u);
            const uint32_t bptr = c.mem.r32(bufs + i * 8u + 4u);
            if (!blen) continue;
            if (total_cap >= kMaxSockIo) break;
            const uint32_t take = uint32_t(std::min<uint64_t>(blen, kMaxSockIo - total_cap));
            if (!check_range(c, bptr, take, PROT_W)) return ws_fail(c, 10014);
            slices.push_back({bptr, take});
            total_cap += take;
        }

        Host::SocketCall q{};
        q.kind = has_from ? Host::SocketCall::Kind::RecvFrom : Host::SocketCall::Kind::Recv;
        q.socket = native;
        q.args[0] = total_cap;
        q.args[1] = c.mem.r32(flags_p);
        int32_t addr_cap = 0;
        if (has_from && from) {
            if (!check_range(c, fromlen, 4, PROT_R | PROT_W)) return ws_fail(c, 10014);
            addr_cap = int32_t(c.mem.r32(fromlen));
            if (addr_cap < 0) return ws_fail(c, 10014);
            addr_cap = std::min<int32_t>(addr_cap, int32_t(kMaxSockMeta));
            if (addr_cap > 0 && !check_range(c, from, uint32_t(addr_cap), PROT_W)) return ws_fail(c, 10014);
            q.has_addr = true;
            q.args[2] = uint32_t(addr_cap);
        }

        auto scatter = [&](uint32_t n) {
            uint32_t off = 0;
            for (const Slice& sl : slices) {
                if (off >= n) break;
                const uint32_t take = std::min(sl.len, n - off);
                c.mem.write_bytes(sl.ptr, q.data.data() + off, take);
                off += take;
            }
        };

        if (!ws_host(c, q)) return 0xffffffffu;
        if (q.result < 0) {
            if (q.last_error == 10040) {
                const uint32_t prefix = uint32_t(std::min<size_t>(q.data.size(), total_cap));
                scatter(prefix);
                if (has_from && from) {
                    c.mem.w32(fromlen, q.args[2]);
                    const uint32_t an = uint32_t(std::min<size_t>(q.addr.size(), size_t(addr_cap)));
                    if (an) c.mem.write_bytes(from, q.addr.data(), an);
                }
            }
            return 0xffffffffu;
        }
        const uint32_t copy_n = uint32_t(std::min<size_t>(size_t(q.result), std::min<size_t>(q.data.size(), total_cap)));
        scatter(copy_n);
        if (has_from && from) {
            c.mem.w32(fromlen, q.args[2]);
            const uint32_t an = uint32_t(std::min<size_t>(q.addr.size(), size_t(addr_cap)));
            if (an) c.mem.write_bytes(from, q.addr.data(), an);
        }
        if (recvd_p) c.mem.w32(recvd_p, copy_n);
        complete_overlapped(c, sock, ov, copy_n, c.mem.r32(flags_p), 0);
        return 0;
    };
    g.reg.add("ws2_32.dll", "WSARecv", Conv::Stdcall, 7, [wsa_recv_common](Cpu& c) { return wsa_recv_common(c, false); });
    g.reg.add("ws2_32.dll", "WSARecvFrom", Conv::Stdcall, 9, [wsa_recv_common](Cpu& c) { return wsa_recv_common(c, true); });

    g.reg.add("ws2_32.dll", "WSAIoctl", Conv::Stdcall, 9, [&g, ws_fail, ws_host, complete_overlapped](Cpu& c) -> uint32_t {
        if (!g.host.wsa_startup_count) return ws_fail(c, 10093);
        const uint32_t sock = c.arg(0), code = c.arg(1), in_buf = c.arg(2), in_len = c.arg(3);
        const uint32_t out_buf = c.arg(4), out_len = c.arg(5), ret_p = c.arg(6), ov = c.arg(7), comp = c.arg(8);
        uintptr_t native = ~uintptr_t(0);
        if (!g.host.lookup_socket(sock, native)) return ws_fail(c, 10038);
        if (comp) return ws_fail(c, 10045);
        if (!check_range(c, ret_p, 4, PROT_W)) return ws_fail(c, 10014);
        if (ov && !check_range(c, ov, 20, PROT_R | PROT_W)) return ws_fail(c, 10014);

        if (code == 0x8004667eu) { // FIONBIO
            if (in_len < 4 || !check_range(c, in_buf, 4, PROT_R)) return ws_fail(c, 10014);
            Host::SocketCall q{};
            q.kind = Host::SocketCall::Kind::IoctlSocket;
            q.socket = native;
            q.args[0] = code;
            q.args[1] = c.mem.r32(in_buf);
            if (!ws_host(c, q) || q.result < 0) return 0xffffffffu;
            c.mem.w32(ret_p, 0);
            complete_overlapped(c, sock, ov, 0, 0, 0);
            return 0;
        }
        if (code == 0x4004667fu || code == 0x40047307u) { // FIONREAD / SIOCATMARK
            if (out_len < 4 || !check_range(c, out_buf, 4, PROT_W)) return ws_fail(c, 10014);
            Host::SocketCall q{};
            q.kind = Host::SocketCall::Kind::IoctlSocket;
            q.socket = native;
            q.args[0] = code;
            q.args[1] = 0;
            if (!ws_host(c, q) || q.result < 0) return 0xffffffffu;
            c.mem.w32(out_buf, q.args[1]);
            c.mem.w32(ret_p, 4);
            complete_overlapped(c, sock, ov, 4, 0, 0);
            return 0;
        }
        return ws_fail(c, 10045); // WSAEOPNOTSUPP for extension function pointers and unsupported SIO_* codes
    });

    g.reg.add("ws2_32.dll", "getnameinfo", Conv::Stdcall, 7, [&g, ws_fail](Cpu& c) -> uint32_t {
        if (!g.host.wsa_startup_count) return ws_fail(c, 10093, 10093);
        const uint32_t sa = c.arg(0), salen = c.arg(1);
        const uint32_t node = c.arg(2), nodelen = c.arg(3);
        const uint32_t serv = c.arg(4), servlen = c.arg(5), flags = c.arg(6);
        if (!sa || salen < 16 || !check_range(c, sa, 16, PROT_R)) return ws_fail(c, 10014, 10014);
        const uint16_t family = uint16_t(c.mem.r(sa, 2));
        if (family != 2u) return ws_fail(c, 10047, 10047); // WSAEAFNOSUPPORT: IPv4 only

        const uint16_t port = uint16_t((uint16_t(c.mem.r8(sa + 2)) << 8) | c.mem.r8(sa + 3));
        const uint8_t ip[4] = {c.mem.r8(sa + 4), c.mem.r8(sa + 5), c.mem.r8(sa + 6), c.mem.r8(sa + 7)};

        if (node) {
            if (!nodelen || !check_range(c, node, nodelen, PROT_W)) return ws_fail(c, 10014, 10014);
            std::string host_str;
            bool resolved = false;
            if (!(flags & 2u) && g.host.socket_call) { // Not NI_NUMERICHOST
                Host::SocketCall q{};
                q.kind = Host::SocketCall::Kind::GetHostByAddr;
                q.args[0] = 2u;
                q.has_addr = true;
                q.addr.assign(ip, ip + 4);
                g.host.socket_call(q);
                if (q.supported && q.result >= 0 && !q.name.empty()) {
                    host_str = q.name;
                    if (flags & 1u) { // NI_NOFQDN
                        const size_t dot = host_str.find('.');
                        if (dot != std::string::npos) host_str.resize(dot);
                    }
                    resolved = true;
                }
            }
            if (!resolved) {
                if (flags & 4u) return ws_fail(c, 11001, 11001); // NI_NAMEREQD -> WSAHOST_NOT_FOUND
                char quad[32]{};
                std::snprintf(quad, sizeof(quad), "%u.%u.%u.%u", ip[0], ip[1], ip[2], ip[3]);
                host_str = quad;
            }
            if (host_str.size() + 1u > nodelen) return ws_fail(c, 10014, 10014);
            c.mem.write_bytes(node, host_str.c_str(), uint32_t(host_str.size() + 1u));
        }

        if (serv) {
            if (!servlen || !check_range(c, serv, servlen, PROT_W)) return ws_fail(c, 10014, 10014);
            char pbuf[16]{};
            std::snprintf(pbuf, sizeof(pbuf), "%u", unsigned(port));
            const size_t plen = std::strlen(pbuf);
            if (plen + 1u > servlen) return ws_fail(c, 10014, 10014);
            c.mem.write_bytes(serv, pbuf, uint32_t(plen + 1u));
        }
        return 0;
    });
}

} // namespace x86
