// SPDX-License-Identifier: GPL-3.0-or-later
// PE32 x86 routes for Castle Crashers, GTA IV, and the Qt5 launcher cluster
// Covers winhttp, setupapi, hid, wtsapi32, shell32, normaliz, dwmapi, uxtheme,
// crypt32, wintrust, psapi, rpcrt4, netapi32, mpr, and userenv
#pragma once
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <memory>
#include <set>
#include <string>
#include <vector>
#include "x86_win32.h"

namespace x86 {
namespace castle_sys {

// Win32 / HRESULT / CryptoAPI status constants
inline constexpr uint32_t kErrSuccess = 0;
inline constexpr uint32_t kErrInvalidHandle = 6;
inline constexpr uint32_t kErrNotEnoughMemory = 8;
inline constexpr uint32_t kErrInvalidData = 13;
inline constexpr uint32_t kErrNotSupported = 50;
inline constexpr uint32_t kErrInvalidParameter = 87;
inline constexpr uint32_t kErrInsufficientBuffer = 122;
inline constexpr uint32_t kErrMoreData = 234;
inline constexpr uint32_t kErrNoMoreItems = 259;
inline constexpr uint32_t kErrInvalidWindowHandle = 1400;
inline constexpr uint32_t kErrInvalidUserBuffer = 1784;
inline constexpr uint32_t kErrResourceTypeNotFound = 1813;
inline constexpr uint32_t kRpcUuidLocalOnly = 1824;
inline constexpr uint32_t kErrNotConnected = 2250;

inline constexpr uint32_t kInvalidHandleValue = 0xFFFFFFFFu;
inline constexpr uint32_t kWinHttpInvalidCallback = 0xFFFFFFFFu;
inline constexpr uint32_t kSOk = 0;
inline constexpr uint32_t kENotImpl = 0x80004001u;
inline constexpr uint32_t kEPointer = 0x80004003u;
inline constexpr uint32_t kEHandle = 0x80070006u;
inline constexpr uint32_t kEInvalidArg = 0x80070057u;
inline constexpr uint32_t kCryptENotFound = 0x80092004u;
inline constexpr uint32_t kTrustEProviderUnknown = 0x800B0001u;

// Per-Guest state owned by registered lambdas so nothing leaks across instances
struct State {
    std::set<uint32_t> setup_sets;
    uint32_t setup_serial = 0;
    uint64_t uuid_seq = 0x01DB000000000000ull;
    uint8_t uuid_node[6] = {0x03, 0x58, 0x4E, 0x00, 0x00, 0x01};
    bool uuid_seeded = false;
};

inline bool valid_span(uint32_t addr, uint32_t size) {
    return addr != 0 && size != 0 && uint64_t(addr) + size <= 0x100000000ull;
}

inline bool can_read(const Memory& mem, uint32_t addr, uint32_t size) {
    return valid_span(addr, size) && mem.range_accessible(addr, size, PROT_R);
}

inline bool can_write(const Memory& mem, uint32_t addr, uint32_t size) {
    return valid_span(addr, size) && mem.range_accessible(addr, size, PROT_W);
}

inline void write_zero(Memory& mem, uint32_t addr, uint32_t size) {
    if (!can_write(mem, addr, size)) return;
    std::vector<uint8_t> zeros(size, 0);
    mem.write_bytes(addr, zeros.data(), size);
}

inline bool write_u32_if(Memory& mem, uint32_t addr, uint32_t value) {
    if (!can_write(mem, addr, 4)) return false;
    mem.w32(addr, value);
    return true;
}

inline bool read_cstr_checked(Memory& mem, uint32_t addr, std::string& out, uint32_t max_len = 65536) {
    out.clear();
    if (!addr) return false;
    for (uint32_t i = 0; i < max_len; ++i) {
        if (!can_read(mem, addr + i, 1)) return false;
        uint8_t ch = mem.r8(addr + i);
        if (!ch) return true;
        out.push_back(char(ch));
    }
    return false;
}

inline bool read_wstr_checked(Memory& mem, uint32_t addr, std::u16string& out, uint32_t max_chars = 32768) {
    out.clear();
    if (!addr) return false;
    for (uint32_t i = 0; i < max_chars; ++i) {
        uint32_t at = uint32_t(uint64_t(addr) + uint64_t(i) * 2);
        if (uint64_t(addr) + uint64_t(i) * 2 + 2 > 0x100000000ull || !can_read(mem, at, 2)) return false;
        uint16_t ch = uint16_t(mem.r(at, 2));
        if (!ch) return true;
        out.push_back(char16_t(ch));
    }
    return false;
}

inline bool read_wstr_len(Memory& mem, uint32_t addr, uint32_t count, std::u16string& out) {
    out.clear();
    if (!addr || !count) return false;
    uint64_t bytes = uint64_t(count) * 2;
    if (bytes > 0x100000u || uint64_t(addr) + bytes > 0x100000000ull) return false;
    if (!can_read(mem, addr, uint32_t(bytes))) return false;
    out.reserve(count);
    for (uint32_t i = 0; i < count; ++i) out.push_back(char16_t(mem.r(addr + i * 2, 2)));
    return true;
}

inline bool write_wstr(Memory& mem, uint32_t addr, const std::u16string& text, bool with_nul) {
    size_t units = text.size() + (with_nul ? 1 : 0);
    uint64_t bytes = uint64_t(units) * 2;
    if (!units) return true;
    if (bytes > 0x100000u || !can_write(mem, addr, uint32_t(bytes))) return false;
    for (size_t i = 0; i < text.size(); ++i) mem.w(addr + uint32_t(i * 2), text[i], 2);
    if (with_nul) mem.w(addr + uint32_t(text.size() * 2), 0, 2);
    return true;
}

// ASCII case-insensitive equality for filenames and env keys
inline std::string to_lower_ascii(std::string s) {
    for (char& ch : s) ch = char(std::tolower(static_cast<unsigned char>(ch)));
    return s;
}

inline std::string basename_lower(std::string path) {
    size_t slash = path.find_last_of("\\/");
    if (slash != std::string::npos) path = path.substr(slash + 1);
    return to_lower_ascii(std::move(path));
}

inline std::string narrow_lossy(const std::u16string& text) {
    std::string out;
    out.reserve(text.size());
    for (char16_t ch : text) out.push_back(ch < 0x100 ? char(ch) : '?');
    return out;
}

// Reads an XNPD single-item PIDL matching SHGetSpecialFolderLocation in x86_guest.h
inline bool read_xnpd_pidl(Memory& mem, uint32_t pidl, uint32_t heap_size, std::u16string& out) {
    out.clear();
    if (!pidl || !can_read(mem, pidl, 8)) return false;
    uint32_t item = uint32_t(mem.r(pidl, 2));
    if (item < 8 || item > 530 || (item & 1u)) return false;
    if (heap_size && item + 2 > heap_size) return false;
    if (uint64_t(pidl) + item + 2 > 0x100000000ull || !can_read(mem, pidl, item + 2)) return false;
    if (mem.r32(pidl + 2) != 0x44504E58u) return false;  // "XNPD"
    if (mem.r(pidl + item, 2) != 0) return false;
    for (uint32_t at = pidl + 6; at + 1 < pidl + item; at += 2) {
        uint16_t ch = uint16_t(mem.r(at, 2));
        if (!ch) break;
        out.push_back(char16_t(ch));
    }
    return !out.empty() && out.size() < 260;
}

inline uint32_t make_xnpd_pidl(Memory& mem, uint32_t alloc_addr, const std::u16string& path) {
    uint32_t item = uint32_t(6 + (path.size() + 1) * 2);
    mem.w(alloc_addr, item, 2);
    mem.write_bytes(alloc_addr + 2, "XNPD", 4);
    for (size_t i = 0; i <= path.size(); ++i) {
        mem.w(alloc_addr + 6 + uint32_t(i * 2), i < path.size() ? path[i] : 0, 2);
    }
    mem.w(alloc_addr + item, 0, 2);
    return alloc_addr;
}

// RFC 3492 Punycode encoder for normaliz.dll!IdnToAscii
inline uint32_t puny_adapt(uint32_t delta, uint32_t num_points, bool first_time) {
    delta = first_time ? delta / 700u : delta >> 1;
    delta += delta / num_points;
    uint32_t k = 0;
    while (delta > ((36u - 1u) * 26u) / 2u) {
        delta /= 35u;
        k += 36u;
    }
    return k + (36u * delta) / (delta + 38u);
}

inline char puny_digit(uint32_t d) {
    return d < 26 ? char('a' + d) : char('0' + (d - 26));
}

inline bool encode_idn_label(const std::vector<uint32_t>& label, bool std3, std::string& out) {
    if (label.empty()) return true;
    bool all_ascii = true;
    for (uint32_t cp : label) {
        if (cp >= 0x80) { all_ascii = false; continue; }
        if (std3 && !((cp >= 'a' && cp <= 'z') || (cp >= 'A' && cp <= 'Z') ||
                      (cp >= '0' && cp <= '9') || cp == '-')) {
            return false;
        }
    }
    if (std3 && (label.front() == '-' || label.back() == '-')) return false;
    if (all_ascii) {
        if (label.size() > 63) return false;
        for (uint32_t cp : label) out.push_back(char(cp));
        return true;
    }

    // Lowercase ASCII code points before Punycode encoding
    std::vector<uint32_t> points;
    points.reserve(label.size());
    std::string encoded = "xn--";
    uint32_t basic = 0;
    for (uint32_t cp : label) {
        if (cp >= 'A' && cp <= 'Z') cp = cp - 'A' + 'a';
        if (cp < 0x80) {
            encoded.push_back(char(cp));
            ++basic;
        }
        points.push_back(cp);
    }
    if (basic) encoded.push_back('-');

    uint32_t n = 0x80, delta = 0, bias = 72, h = basic;
    const uint32_t total = uint32_t(points.size());
    while (h < total) {
        uint32_t m = 0x110000u;
        for (uint32_t cp : points) {
            if (cp >= n && cp < m) m = cp;
        }
        if (m - n > (0xFFFFFFFFu - delta) / (h + 1)) return false;
        delta += (m - n) * (h + 1);
        n = m;
        for (uint32_t cp : points) {
            if (cp < n) {
                if (++delta == 0) return false;
            } else if (cp == n) {
                uint32_t q = delta;
                for (uint32_t k = 36;; k += 36) {
                    uint32_t t = k <= bias ? 1u : (k >= bias + 26u ? 26u : k - bias);
                    if (q < t) break;
                    encoded.push_back(puny_digit(t + (q - t) % (36u - t)));
                    q = (q - t) / (36u - t);
                }
                encoded.push_back(puny_digit(q));
                bias = puny_adapt(delta, h + 1, h == basic);
                delta = 0;
                ++h;
            }
        }
        ++delta;
        ++n;
    }
    if (encoded.size() > 63) return false;
    out += encoded;
    return true;
}

inline bool is_idn_separator(uint32_t cp) {
    return cp == '.' || cp == 0x3002u || cp == 0xFF0Eu || cp == 0xFF61u;
}

inline bool idn_to_ascii_pure(const std::u16string& input, uint32_t flags, std::u16string& out) {
    out.clear();
    if (input.empty()) return false;
    // Decode UTF-16 to scalar values and reject unpaired surrogates
    std::vector<uint32_t> cps;
    cps.reserve(input.size());
    for (size_t i = 0; i < input.size(); ++i) {
        uint16_t u = uint16_t(input[i]);
        if (u >= 0xD800 && u <= 0xDBFF) {
            if (i + 1 >= input.size()) return false;
            uint16_t lo = uint16_t(input[i + 1]);
            if (lo < 0xDC00 || lo > 0xDFFF) return false;
            cps.push_back(0x10000u + ((uint32_t(u - 0xD800) << 10) | uint32_t(lo - 0xDC00)));
            ++i;
        } else if (u >= 0xDC00 && u <= 0xDFFF) {
            return false;
        } else {
            cps.push_back(u);
        }
    }

    const bool std3 = (flags & 0x00000002u) != 0;  // IDN_USE_STD3_ASCII_RULES
    std::string ascii;
    std::vector<uint32_t> label;
    for (size_t i = 0; i <= cps.size(); ++i) {
        bool end = (i == cps.size());
        if (end || is_idn_separator(cps[i])) {
            if (label.empty() && !end) return false;  // empty interior label
            std::string encoded_label;
            if (!encode_idn_label(label, std3, encoded_label)) return false;
            ascii += encoded_label;
            if (!end) ascii.push_back('.');
            label.clear();
        } else {
            label.push_back(cps[i]);
        }
    }
    if (ascii.size() > 255) return false;
    out.reserve(ascii.size());
    for (char ch : ascii) out.push_back(char16_t(static_cast<unsigned char>(ch)));
    return true;
}

// Base64 and Hex decoding for crypt32.dll!CryptStringToBinaryA
inline int b64_val(unsigned char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

inline int hex_val(unsigned char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

inline bool is_ascii_ws(unsigned char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

inline bool decode_base64(const std::string& src, size_t start, size_t end, bool strict, std::vector<uint8_t>& out) {
    out.clear();
    int vals[4]{};
    int count = 0;
    bool saw_pad = false;
    for (size_t i = start; i < end; ++i) {
        unsigned char c = static_cast<unsigned char>(src[i]);
        if (is_ascii_ws(c)) {
            continue;
        }
        if (c == '=') {
            if (count < 2) return false;
            saw_pad = true;
            vals[count++] = -2;
        } else {
            if (saw_pad) return false;
            int v = b64_val(c);
            if (v < 0) return false;
            vals[count++] = v;
        }
        if (count == 4) {
            out.push_back(uint8_t((vals[0] << 2) | (vals[1] >> 4)));
            if (vals[2] >= 0) {
                out.push_back(uint8_t(((vals[1] & 0x0F) << 4) | (vals[2] >> 2)));
                if (vals[3] >= 0) out.push_back(uint8_t(((vals[2] & 0x03) << 6) | vals[3]));
            } else if (vals[3] >= 0) {
                return false;
            }
            count = 0;
        }
    }
    if (count != 0) {
        if (saw_pad || count == 1 || strict) return false;
        out.push_back(uint8_t((vals[0] << 2) | (vals[1] >> 4)));
        if (count == 3) out.push_back(uint8_t(((vals[1] & 0x0F) << 4) | (vals[2] >> 2)));
    }
    return true;
}

inline bool decode_hex(const std::string& src, bool allow_ws, std::vector<uint8_t>& out) {
    out.clear();
    int hi = -1;
    for (char ch : src) {
        unsigned char c = static_cast<unsigned char>(ch);
        if (is_ascii_ws(c)) {
            if (!allow_ws) return false;
            if (hi >= 0) return false;
            continue;
        }
        int v = hex_val(c);
        if (v < 0) return false;
        if (hi < 0) hi = v;
        else {
            out.push_back(uint8_t((hi << 4) | v));
            hi = -1;
        }
    }
    return hi < 0;
}

inline bool decode_base64_header(const std::string& src, bool strict, std::vector<uint8_t>& out, uint32_t& skip) {
    size_t begin = src.find("-----BEGIN ");
    if (begin == std::string::npos) return false;
    size_t hdr_end = src.find("-----", begin + 11);
    if (hdr_end == std::string::npos) return false;
    size_t body = hdr_end + 5;
    while (body < src.size() && (src[body] == '\r' || src[body] == '\n')) ++body;
    size_t footer = src.find("-----END ", body);
    if (footer == std::string::npos) return false;
    if (!decode_base64(src, body, footer, strict, out)) return false;
    skip = uint32_t(begin);
    return true;
}

// Counts RT_GROUP_ICON (14) resource entries inside a loaded PE32 module
inline uint32_t count_group_icons(Memory& mem, uint32_t base) {
    PeResources res(mem, base);
    if (!res.ok) return 0;
    uint64_t type_entry = res.find(0, false, 14, {});
    if (!type_entry) return 0;
    uint32_t sub = 0;
    if (!res.get32(type_entry + 4, sub) || !(sub & 0x80000000u)) return 0;
    uint32_t named = 0, ids = 0;
    if (!res.table(sub & 0x7fffffffu, named, ids)) return 0;
    return named + ids;
}

template <class GuestT>
inline bool valid_process_handle(const GuestT& g, uint32_t h) {
    return h == 0xFFFFFFFFu || g.process_handles.count(h) != 0;
}

// Collects unique loaded module bases with the executable first
template <class GuestT>
inline std::vector<uint32_t> collect_modules(const GuestT& g) {
    std::vector<uint32_t> bases;
    std::set<uint32_t> seen;
    auto push = [&](uint32_t b) {
        if (b && seen.insert(b).second) bases.push_back(b);
    };
    push(g.image_base);
    for (const auto& name : g.dll_order) {
        auto it = g.dlls.find(name);
        if (it != g.dlls.end()) push(it->second.image.base);
    }
    for (const auto& kv : g.dlls) push(kv.second.image.base);
    for (const auto& kv : g.os_modules) push(kv.second);
    for (const auto& kv : g.modules) push(kv.second);
    return bases;
}

template <class GuestT>
inline uint32_t find_module_base(const GuestT& g, const std::u16string& path_w) {
    std::string target = basename_lower(narrow_lossy(path_w));
    if (target.empty()) return 0;
    if (!g.exe_path.empty() && basename_lower(g.exe_path) == target) return g.image_base;
    auto it = g.modules.find(target);
    if (it != g.modules.end()) return it->second;
    auto dit = g.dlls.find(target);
    if (dit != g.dlls.end()) return dit->second.image.base;
    return 0;
}

}  // namespace castle_sys

template <class GuestT>
inline void register_castle_and_sys(GuestT& g) {
    auto& reg = g.reg;
    auto& mem = g.mem;
    auto state = std::make_shared<castle_sys::State>();
    using namespace castle_sys;

    // ---- winhttp.dll (12 exports: no HTTP client backend in this host) ----
    reg.add("winhttp.dll", "WinHttpOpen", Conv::Stdcall, 5, [&g](Cpu&) -> uint32_t {
        g.set_last_error(kErrNotSupported);
        return 0;
    });
    reg.add("winhttp.dll", "WinHttpCloseHandle", Conv::Stdcall, 1, [&g](Cpu& c) -> uint32_t {
        g.set_last_error(c.arg(0) ? kErrInvalidHandle : kErrInvalidParameter);
        return 0;
    });
    reg.add("winhttp.dll", "WinHttpConnect", Conv::Stdcall, 4, [&g](Cpu& c) -> uint32_t {
        g.set_last_error(c.arg(0) ? kErrInvalidHandle : kErrInvalidParameter);
        return 0;
    });
    reg.add("winhttp.dll", "WinHttpOpenRequest", Conv::Stdcall, 7, [&g](Cpu& c) -> uint32_t {
        g.set_last_error(c.arg(0) ? kErrInvalidHandle : kErrInvalidParameter);
        return 0;
    });
    reg.add("winhttp.dll", "WinHttpAddRequestHeaders", Conv::Stdcall, 4, [&g](Cpu& c) -> uint32_t {
        g.set_last_error(c.arg(0) ? kErrInvalidHandle : kErrInvalidParameter);
        return 0;
    });
    reg.add("winhttp.dll", "WinHttpSendRequest", Conv::Stdcall, 7, [&g](Cpu& c) -> uint32_t {
        g.set_last_error(c.arg(0) ? kErrInvalidHandle : kErrInvalidParameter);
        return 0;
    });
    reg.add("winhttp.dll", "WinHttpReceiveResponse", Conv::Stdcall, 2, [&g](Cpu& c) -> uint32_t {
        g.set_last_error(c.arg(0) ? kErrInvalidHandle : kErrInvalidParameter);
        return 0;
    });
    reg.add("winhttp.dll", "WinHttpQueryDataAvailable", Conv::Stdcall, 2, [&g, &mem](Cpu& c) -> uint32_t {
        write_u32_if(mem, c.arg(1), 0);
        g.set_last_error(c.arg(0) ? kErrInvalidHandle : kErrInvalidParameter);
        return 0;
    });
    reg.add("winhttp.dll", "WinHttpQueryHeaders", Conv::Stdcall, 6, [&g, &mem](Cpu& c) -> uint32_t {
        write_u32_if(mem, c.arg(4), 0);
        g.set_last_error(c.arg(0) ? kErrInvalidHandle : kErrInvalidParameter);
        return 0;
    });
    reg.add("winhttp.dll", "WinHttpReadData", Conv::Stdcall, 4, [&g, &mem](Cpu& c) -> uint32_t {
        write_u32_if(mem, c.arg(3), 0);
        g.set_last_error(c.arg(0) ? kErrInvalidHandle : kErrInvalidParameter);
        return 0;
    });
    reg.add("winhttp.dll", "WinHttpSetStatusCallback", Conv::Stdcall, 4, [&g](Cpu& c) -> uint32_t {
        g.set_last_error(c.arg(0) ? kErrInvalidHandle : kErrInvalidParameter);
        return kWinHttpInvalidCallback;
    });
    reg.add("winhttp.dll", "WinHttpSetTimeouts", Conv::Stdcall, 5, [&g](Cpu& c) -> uint32_t {
        g.set_last_error(c.arg(0) ? kErrInvalidHandle : kErrInvalidParameter);
        return 0;
    });

    // ---- setupapi.dll (7 exports: empty device info sets matching uwph/hid) ----
    reg.add("setupapi.dll", "SetupDiGetClassDevsA", Conv::Stdcall, 4, [&g, state](Cpu&) -> uint32_t {
        if (state->setup_sets.size() >= 64) {
            g.set_last_error(kErrNotEnoughMemory);
            return kInvalidHandleValue;
        }
        uint32_t h = 0x7A000000u + (++state->setup_serial);
        state->setup_sets.insert(h);
        g.set_last_error(kErrSuccess);
        return h;
    });
    reg.add("setupapi.dll", "SetupDiDestroyDeviceInfoList", Conv::Stdcall, 1, [&g, state](Cpu& c) -> uint32_t {
        if (!state->setup_sets.erase(c.arg(0))) {
            g.set_last_error(kErrInvalidHandle);
            return 0;
        }
        g.set_last_error(kErrSuccess);
        return 1;
    });
    reg.add("setupapi.dll", "SetupDiEnumDeviceInfo", Conv::Stdcall, 3, [&g, &mem, state](Cpu& c) -> uint32_t {
        if (!state->setup_sets.count(c.arg(0))) {
            g.set_last_error(kErrInvalidHandle);
            return 0;
        }
        uint32_t data = c.arg(2);
        if (!can_read(mem, data, 4) || !can_write(mem, data, 28) || mem.r32(data) != 28) {
            g.set_last_error(kErrInvalidUserBuffer);
            return 0;
        }
        g.set_last_error(kErrNoMoreItems);
        return 0;
    });
    reg.add("setupapi.dll", "SetupDiEnumDeviceInterfaces", Conv::Stdcall, 5, [&g, &mem, state](Cpu& c) -> uint32_t {
        if (!state->setup_sets.count(c.arg(0))) {
            g.set_last_error(kErrInvalidHandle);
            return 0;
        }
        uint32_t guid = c.arg(2), data = c.arg(4);
        if (!can_read(mem, guid, 16) || !can_read(mem, data, 4) ||
            !can_write(mem, data, 28) || mem.r32(data) != 28) {
            g.set_last_error(kErrInvalidUserBuffer);
            return 0;
        }
        g.set_last_error(kErrNoMoreItems);
        return 0;
    });
    reg.add("setupapi.dll", "SetupDiGetDeviceInstanceIdA", Conv::Stdcall, 5, [&g, &mem, state](Cpu& c) -> uint32_t {
        write_u32_if(mem, c.arg(4), 0);
        g.set_last_error(state->setup_sets.count(c.arg(0)) ? kErrInvalidParameter : kErrInvalidHandle);
        return 0;
    });
    reg.add("setupapi.dll", "SetupDiGetDeviceInterfaceDetailA", Conv::Stdcall, 6, [&g, &mem, state](Cpu& c) -> uint32_t {
        write_u32_if(mem, c.arg(4), 0);
        g.set_last_error(state->setup_sets.count(c.arg(0)) ? kErrInvalidParameter : kErrInvalidHandle);
        return 0;
    });
    reg.add("setupapi.dll", "SetupDiGetDeviceRegistryPropertyA", Conv::Stdcall, 7, [&g, &mem, state](Cpu& c) -> uint32_t {
        write_u32_if(mem, c.arg(3), 0);
        write_u32_if(mem, c.arg(6), 0);
        g.set_last_error(state->setup_sets.count(c.arg(0)) ? kErrInvalidParameter : kErrInvalidHandle);
        return 0;
    });

    // ---- hid.dll (2 exports: standard HID GUID and no-device answers matching uwph/hid) ----
    reg.add("hid.dll", "HidD_GetHidGuid", Conv::Stdcall, 1, [&g, &mem](Cpu& c) -> uint32_t {
        static constexpr uint8_t kHidGuid[16] = {
            0xB2, 0x55, 0x1E, 0x4D, 0x6F, 0xF1, 0xCF, 0x11,
            0x88, 0xCB, 0x00, 0x11, 0x11, 0x00, 0x00, 0x30
        };
        if (!can_write(mem, c.arg(0), 16)) {
            g.set_last_error(kErrInvalidParameter);
            return 0;
        }
        mem.write_bytes(c.arg(0), kHidGuid, 16);
        return 0;
    });
    reg.add("hid.dll", "HidD_GetSerialNumberString", Conv::Stdcall, 3, [&g](Cpu&) -> uint32_t {
        g.set_last_error(kErrInvalidHandle);
        return 0;
    });

    // ---- wtsapi32.dll (2 exports: no session notification service) ----
    reg.add("wtsapi32.dll", "WTSRegisterSessionNotification", Conv::Stdcall, 2, [&g](Cpu& c) -> uint32_t {
        g.set_last_error(c.arg(0) ? kErrNotSupported : kErrInvalidWindowHandle);
        return 0;
    });
    reg.add("wtsapi32.dll", "WTSUnRegisterSessionNotification", Conv::Stdcall, 1, [&g](Cpu& c) -> uint32_t {
        g.set_last_error(c.arg(0) ? kErrNotSupported : kErrInvalidWindowHandle);
        return 0;
    });

    // ---- shell32.dll (7 named exports + 4 ordinals) ----
    reg.add("shell32.dll", "SHGetPathFromIDListW", Conv::Stdcall, 2, [&g, &mem](Cpu& c) -> uint32_t {
        uint32_t pidl = c.arg(0), out = c.arg(1);
        if (!can_write(mem, out, 2)) return 0;
        mem.w(out, 0, 2);
        std::u16string path;
        if (!read_xnpd_pidl(mem, pidl, g.heap.size_of(pidl), path)) return 0;
        if (!write_wstr(mem, out, path, true)) {
            mem.w(out, 0, 2);
            return 0;
        }
        return 1;
    });
    reg.add("shell32.dll", "SHParseDisplayName", Conv::Stdcall, 5, [&g, &mem](Cpu& c) -> uint32_t {
        uint32_t name_ptr = c.arg(0), ppidl = c.arg(2), out_attr = c.arg(4);
        write_u32_if(mem, out_attr, 0);
        if (!can_write(mem, ppidl, 4)) return kEPointer;
        mem.w32(ppidl, 0);
        std::u16string path;
        if (!read_wstr_checked(mem, name_ptr, path, 260) || path.empty() || path.size() >= 260) {
            return kEInvalidArg;
        }
        uint32_t item = uint32_t(6 + (path.size() + 1) * 2);
        uint32_t pidl = g.heap.alloc(item + 2);
        make_xnpd_pidl(mem, pidl, path);
        mem.w32(ppidl, pidl);
        return kSOk;
    });
    reg.add("shell32.dll", "SHCreateItemFromIDList", Conv::Stdcall, 3, [&mem](Cpu& c) -> uint32_t {
        uint32_t pidl = c.arg(0), riid = c.arg(1), ppv = c.arg(2);
        if (!can_write(mem, ppv, 4)) return kEPointer;
        mem.w32(ppv, 0);
        if (!can_read(mem, pidl, 2) || !can_read(mem, riid, 16)) return kEInvalidArg;
        return kENotImpl;
    });
    reg.add("shell32.dll", "SHCreateItemFromParsingName", Conv::Stdcall, 4, [&mem](Cpu& c) -> uint32_t {
        uint32_t path_ptr = c.arg(0), riid = c.arg(2), ppv = c.arg(3);
        if (!can_write(mem, ppv, 4)) return kEPointer;
        mem.w32(ppv, 0);
        if (!can_read(mem, path_ptr, 2) || !can_read(mem, riid, 16)) return kEInvalidArg;
        return kENotImpl;
    });
    reg.add("shell32.dll", "SHBrowseForFolderW", Conv::Stdcall, 1, [](Cpu&) -> uint32_t {
        return 0;  // no modal folder-picker dialog
    });
    reg.add("shell32.dll", "Shell_NotifyIconW", Conv::Stdcall, 2, [&g, &mem](Cpu& c) -> uint32_t {
        if (!can_read(mem, c.arg(1), 4)) {
            g.set_last_error(kErrInvalidParameter);
            return 0;
        }
        g.set_last_error(kErrNotSupported);
        return 0;
    });
    reg.add("shell32.dll", "ExtractIconW", Conv::Stdcall, 3, [&g, &mem](Cpu& c) -> uint32_t {
        std::u16string path;
        if (!read_wstr_checked(mem, c.arg(1), path, 260) || path.empty()) {
            g.set_last_error(kErrInvalidParameter);
            return 0;
        }
        uint32_t base = find_module_base(g, path);
        if (!base) {
            g.set_last_error(kErrResourceTypeNotFound);
            return 0;
        }
        uint32_t count = count_group_icons(mem, base);
        if (c.arg(2) == 0xFFFFFFFFu) {
            g.set_last_error(kErrSuccess);
            return count;
        }
        // No HICON handle store or rasterizer exists yet
        g.set_last_error(count ? kErrNotSupported : kErrResourceTypeNotFound);
        return 0;
    });

    reg.add("shell32.dll", "SHChangeNotifyRegister", Conv::Stdcall, 6, [&g](Cpu&) -> uint32_t {
        g.set_last_error(kErrNotSupported);
        return 0;
    });
    reg.add_ordinal("shell32.dll", 2, "SHChangeNotifyRegister");
    reg.add("shell32.dll", "SHChangeNotifyDeregister", Conv::Stdcall, 1, [&g](Cpu&) -> uint32_t {
        g.set_last_error(kErrInvalidHandle);
        return 0;
    });
    reg.add_ordinal("shell32.dll", 4, "SHChangeNotifyDeregister");
    reg.add("shell32.dll", "SHChangeNotification_Lock", Conv::Stdcall, 4, [&g, &mem](Cpu& c) -> uint32_t {
        write_u32_if(mem, c.arg(2), 0);
        write_u32_if(mem, c.arg(3), 0);
        g.set_last_error(kErrInvalidHandle);
        return 0;
    });
    reg.add_ordinal("shell32.dll", 644, "SHChangeNotification_Lock");
    reg.add("shell32.dll", "SHChangeNotification_Unlock", Conv::Stdcall, 1, [&g](Cpu&) -> uint32_t {
        g.set_last_error(kErrInvalidHandle);
        return 0;
    });
    reg.add_ordinal("shell32.dll", 645, "SHChangeNotification_Unlock");

    // ---- normaliz.dll (1 export: RFC 3492 Punycode off-device, system export on _WIN32) ----
    reg.add("normaliz.dll", "IdnToAscii", Conv::Stdcall, 5, [&g, &mem](Cpu& c) -> uint32_t {
        uint32_t flags = c.arg(0), src_ptr = c.arg(1), out_ptr = c.arg(3);
        int32_t src_len = int32_t(c.arg(2)), out_cap = int32_t(c.arg(4));
        if (!src_ptr || src_len == 0 || src_len < -1 || out_cap < 0 || (out_cap > 0 && !out_ptr)) {
            g.set_last_error(kErrInvalidParameter);
            return 0;
        }
        std::u16string input;
        bool include_nul = (src_len == -1);
        bool read_ok = include_nul
            ? read_wstr_checked(mem, src_ptr, input, 4096)
            : read_wstr_len(mem, src_ptr, uint32_t(src_len), input);
        if (!read_ok || input.empty()) {
            g.set_last_error(kErrInvalidParameter);
            return 0;
        }
#if defined(_WIN32)
        using Fn = int (WINAPI*)(DWORD, LPCWSTR, int, LPWSTR, int);
        static HMODULE mod = LoadLibraryExW(L"normaliz.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        auto fn = mod ? reinterpret_cast<Fn>(GetProcAddress(mod, "IdnToAscii")) : nullptr;
        if (fn) {
            std::vector<wchar_t> wsrc(input.size() + (include_nul ? 1 : 0), 0);
            for (size_t i = 0; i < input.size(); ++i) wsrc[i] = static_cast<wchar_t>(input[i]);
            int pass_len = include_nul ? -1 : int(input.size());
            int need = fn(flags, wsrc.data(), pass_len, nullptr, 0);
            if (need <= 0) {
                g.set_last_error(GetLastError());
                return 0;
            }
            if (out_cap == 0) {
                g.set_last_error(kErrSuccess);
                return uint32_t(need);
            }
            if (out_cap < need || !can_write(mem, out_ptr, uint32_t(need) * 2)) {
                g.set_last_error(out_cap < need ? kErrInsufficientBuffer : kErrInvalidParameter);
                return 0;
            }
            std::vector<wchar_t> wdst(size_t(need), 0);
            int wrote = fn(flags, wsrc.data(), pass_len, wdst.data(), need);
            if (wrote <= 0) {
                g.set_last_error(GetLastError());
                return 0;
            }
            for (int i = 0; i < wrote; ++i) mem.w(out_ptr + uint32_t(i * 2), uint16_t(wdst[size_t(i)]), 2);
            g.set_last_error(kErrSuccess);
            return uint32_t(wrote);
        }
#endif
        if (!include_nul && !input.empty() && input.back() == 0) {
            input.pop_back();
            include_nul = true;
        }
        std::u16string ascii;
        if (!idn_to_ascii_pure(input, flags, ascii)) {
            g.set_last_error(kErrInvalidData);
            return 0;
        }
        uint32_t need = uint32_t(ascii.size() + (include_nul ? 1 : 0));
        if (out_cap == 0) {
            g.set_last_error(kErrSuccess);
            return need;
        }
        if (uint32_t(out_cap) < need) {
            g.set_last_error(kErrInsufficientBuffer);
            return 0;
        }
        if (!write_wstr(mem, out_ptr, ascii, include_nul)) {
            g.set_last_error(kErrInvalidParameter);
            return 0;
        }
        g.set_last_error(kErrSuccess);
        return need;
    });

    // ---- dwmapi.dll (3 exports: composition enabled to match Windows 8+ and uwph/dwmapi) ----
    reg.add("dwmapi.dll", "DwmIsCompositionEnabled", Conv::Stdcall, 1, [&mem](Cpu& c) -> uint32_t {
        if (!can_write(mem, c.arg(0), 4)) return kEInvalidArg;
        mem.w32(c.arg(0), 1);
        return kSOk;
    });
    reg.add("dwmapi.dll", "DwmExtendFrameIntoClientArea", Conv::Stdcall, 2, [&mem](Cpu& c) -> uint32_t {
        if (!c.arg(0)) return kEHandle;
        if (!can_read(mem, c.arg(1), 16)) return kEInvalidArg;
        return kENotImpl;
    });
    reg.add("dwmapi.dll", "DwmDefWindowProc", Conv::Stdcall, 5, [&mem](Cpu& c) -> uint32_t {
        write_u32_if(mem, c.arg(4), 0);
        return 0;
    });

    // ---- uxtheme.dll (7 exports: no visual styles engine) ----
    reg.add("uxtheme.dll", "IsThemeActive", Conv::Stdcall, 0, [](Cpu&) -> uint32_t {
        return 0;
    });
    reg.add("uxtheme.dll", "OpenThemeData", Conv::Stdcall, 2, [](Cpu&) -> uint32_t {
        return 0;
    });
    reg.add("uxtheme.dll", "DrawThemeBackground", Conv::Stdcall, 6, [](Cpu&) -> uint32_t {
        return kEHandle;
    });
    reg.add("uxtheme.dll", "DrawThemeTextEx", Conv::Stdcall, 9, [](Cpu&) -> uint32_t {
        return kEHandle;
    });
    reg.add("uxtheme.dll", "GetThemeColor", Conv::Stdcall, 5, [&mem](Cpu& c) -> uint32_t {
        write_u32_if(mem, c.arg(4), 0);
        return kEHandle;
    });
    reg.add("uxtheme.dll", "GetThemeSysFont", Conv::Stdcall, 3, [&mem](Cpu& c) -> uint32_t {
        if (!can_write(mem, c.arg(2), 92)) return kEPointer;
        write_zero(mem, c.arg(2), 92);
        return kENotImpl;
    });
    reg.add("uxtheme.dll", "SetWindowThemeAttribute", Conv::Stdcall, 4, [](Cpu& c) -> uint32_t {
        if (!c.arg(0)) return kEHandle;
        if (!c.arg(2)) return kEInvalidArg;
        return kENotImpl;
    });

    // ---- crypt32.dll (16 exports: real CryptStringToBinaryA, honest errors for cert store/DPAPI) ----
    reg.add("crypt32.dll", "CertOpenStore", Conv::Stdcall, 5, [&g](Cpu&) -> uint32_t {
        g.set_last_error(kErrNotSupported);
        return 0;
    });
    reg.add("crypt32.dll", "CertCloseStore", Conv::Stdcall, 2, [&g](Cpu& c) -> uint32_t {
        g.set_last_error(c.arg(0) ? kErrInvalidHandle : kErrInvalidParameter);
        return 0;
    });
    reg.add("crypt32.dll", "CertAddCertificateContextToStore", Conv::Stdcall, 4, [&g, &mem](Cpu& c) -> uint32_t {
        write_u32_if(mem, c.arg(3), 0);
        g.set_last_error(kErrInvalidHandle);
        return 0;
    });
    reg.add("crypt32.dll", "CertEnumCertificatesInStore", Conv::Stdcall, 2, [&g](Cpu& c) -> uint32_t {
        g.set_last_error(c.arg(0) ? kCryptENotFound : kErrInvalidHandle);
        return 0;
    });
    reg.add("crypt32.dll", "CertFindCertificateInStore", Conv::Stdcall, 6, [&g](Cpu& c) -> uint32_t {
        g.set_last_error(c.arg(0) ? kCryptENotFound : kErrInvalidHandle);
        return 0;
    });
    reg.add("crypt32.dll", "CertFreeCertificateContext", Conv::Stdcall, 1, [&g](Cpu& c) -> uint32_t {
        g.set_last_error(c.arg(0) ? kErrInvalidHandle : kErrInvalidParameter);
        return 0;
    });
    reg.add("crypt32.dll", "CertCreateCertificateChainEngine", Conv::Stdcall, 2, [&g, &mem](Cpu& c) -> uint32_t {
        if (!can_write(mem, c.arg(1), 4)) {
            g.set_last_error(kErrInvalidParameter);
            return 0;
        }
        mem.w32(c.arg(1), 0);
        g.set_last_error(kErrNotSupported);
        return 0;
    });
    reg.add("crypt32.dll", "CertFreeCertificateChainEngine", Conv::Stdcall, 1, [](Cpu&) -> uint32_t {
        return 0;
    });
    reg.add("crypt32.dll", "CertGetCertificateChain", Conv::Stdcall, 8, [&g, &mem](Cpu& c) -> uint32_t {
        if (!can_write(mem, c.arg(7), 4)) {
            g.set_last_error(kErrInvalidParameter);
            return 0;
        }
        mem.w32(c.arg(7), 0);
        g.set_last_error(kErrNotSupported);
        return 0;
    });
    reg.add("crypt32.dll", "CertFreeCertificateChain", Conv::Stdcall, 1, [](Cpu&) -> uint32_t {
        return 0;
    });
    reg.add("crypt32.dll", "CertGetNameStringA", Conv::Stdcall, 6, [&g, &mem](Cpu& c) -> uint32_t {
        if (c.arg(5) && can_write(mem, c.arg(4), 1)) mem.w8(c.arg(4), 0);
        g.set_last_error(kErrInvalidHandle);
        return 0;
    });
    reg.add("crypt32.dll", "CryptMsgGetParam", Conv::Stdcall, 5, [&g, &mem](Cpu& c) -> uint32_t {
        write_u32_if(mem, c.arg(4), 0);
        g.set_last_error(c.arg(0) ? kErrInvalidHandle : kErrInvalidParameter);
        return 0;
    });
    reg.add("crypt32.dll", "CryptQueryObject", Conv::Stdcall, 11, [&g, &mem](Cpu& c) -> uint32_t {
        for (unsigned i = 5; i <= 10; ++i) write_u32_if(mem, c.arg(i), 0);
        g.set_last_error(kErrNotSupported);
        return 0;
    });
    reg.add("crypt32.dll", "CryptProtectData", Conv::Stdcall, 7, [&g, &mem](Cpu& c) -> uint32_t {
        write_zero(mem, c.arg(6), 8);
        g.set_last_error(kErrNotSupported);
        return 0;
    });
    reg.add("crypt32.dll", "CryptUnprotectData", Conv::Stdcall, 7, [&g, &mem](Cpu& c) -> uint32_t {
        write_u32_if(mem, c.arg(1), 0);
        write_zero(mem, c.arg(6), 8);
        g.set_last_error(kErrNotSupported);
        return 0;
    });
    reg.add("crypt32.dll", "CryptStringToBinaryA", Conv::Stdcall, 7, [&g, &mem](Cpu& c) -> uint32_t {
        uint32_t str_ptr = c.arg(0), cch = c.arg(1), flags = c.arg(2);
        uint32_t out_ptr = c.arg(3), pcb_ptr = c.arg(4), skip_ptr = c.arg(5), used_flags_ptr = c.arg(6);
        if (!str_ptr || !can_write(mem, pcb_ptr, 4)) {
            g.set_last_error(kErrInvalidParameter);
            return 0;
        }
        std::string input;
        if (cch == 0) {
            if (!read_cstr_checked(mem, str_ptr, input, 1u << 20)) {
                g.set_last_error(kErrInvalidParameter);
                return 0;
            }
        } else {
            if (cch > (1u << 20) || !can_read(mem, str_ptr, cch)) {
                g.set_last_error(kErrInvalidParameter);
                return 0;
            }
            auto bytes = mem.read_bytes(str_ptr, cch);
            input.assign(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        }
        const uint32_t fmt = flags & 0x0FFFFFFFu;
        const bool strict = (flags & 0x20000000u) != 0;
        std::vector<uint8_t> decoded;
        uint32_t skip = 0, used_fmt = fmt;
        bool ok = false;
        switch (fmt) {
        case 0:  // CRYPT_STRING_BASE64HEADER
        case 3:  // CRYPT_STRING_BASE64REQUESTHEADER
        case 9:  // CRYPT_STRING_BASE64X509CRLHEADER
            ok = decode_base64_header(input, strict, decoded, skip);
            break;
        case 1:  // CRYPT_STRING_BASE64
            ok = decode_base64(input, 0, input.size(), strict, decoded);
            break;
        case 2:  // CRYPT_STRING_BINARY
            decoded.assign(input.begin(), input.end());
            ok = true;
            break;
        case 4:   // CRYPT_STRING_HEX
        case 12:  // CRYPT_STRING_HEXRAW
            ok = decode_hex(input, fmt == 4 && !strict, decoded);
            break;
        case 6:  // CRYPT_STRING_BASE64_ANY
            if (decode_base64_header(input, strict, decoded, skip)) { ok = true; used_fmt = 0; }
            else if (decode_base64(input, 0, input.size(), strict, decoded)) { ok = true; used_fmt = 1; }
            break;
        case 7:  // CRYPT_STRING_ANY
            if (decode_base64_header(input, strict, decoded, skip)) { ok = true; used_fmt = 0; }
            else if (decode_base64(input, 0, input.size(), strict, decoded)) { ok = true; used_fmt = 1; }
            else { decoded.assign(input.begin(), input.end()); ok = true; used_fmt = 2; }
            break;
        case 8:  // CRYPT_STRING_HEX_ANY
            if (decode_hex(input, false, decoded)) { ok = true; used_fmt = 12; }
            else if (decode_hex(input, !strict, decoded)) { ok = true; used_fmt = 4; }
            break;
        default:
            ok = false;
            break;
        }
        if (!ok) {
            g.set_last_error(kErrInvalidData);
            return 0;
        }
        uint32_t need = uint32_t(decoded.size());
        if (!out_ptr) {
            mem.w32(pcb_ptr, need);
            write_u32_if(mem, skip_ptr, skip);
            write_u32_if(mem, used_flags_ptr, used_fmt);
            g.set_last_error(kErrSuccess);
            return 1;
        }
        uint32_t cap = mem.r32(pcb_ptr);
        mem.w32(pcb_ptr, need);
        if (cap < need) {
            g.set_last_error(kErrMoreData);
            return 0;
        }
        if (need && !can_write(mem, out_ptr, need)) {
            g.set_last_error(kErrInvalidParameter);
            return 0;
        }
        if (need) mem.write_bytes(out_ptr, decoded.data(), need);
        write_u32_if(mem, skip_ptr, skip);
        write_u32_if(mem, used_flags_ptr, used_fmt);
        g.set_last_error(kErrSuccess);
        return 1;
    });

    // ---- wintrust.dll (4 exports: no Authenticode trust provider) ----
    // Only WINTRUST_ACTION_GENERIC_VERIFY_V2 on a WTD_CHOICE_FILE naming a module the guest loader has mapped (or a staged
    // Steam provider module, or steam.dll when a staged Steam client serves it) is trusted. Everything else has no trust provider.
    reg.add("wintrust.dll", "WinVerifyTrust", Conv::Stdcall, 3, [&g, &mem](Cpu& c) -> uint32_t {
        if (!can_read(mem, c.arg(1), 16) || !c.arg(2)) return kEInvalidArg;
        static const uint8_t generic_verify_v2[16] = {0x6b, 0xc5, 0xaa, 0x00, 0x44, 0xcd, 0xd0, 0x11, 0x8c, 0xc2, 0x00, 0xc0, 0x4f, 0xc2, 0x95, 0xee};
        for (uint32_t i = 0; i < 16; ++i) if (mem.r8(c.arg(1) + i) != generic_verify_v2[i]) return kTrustEProviderUnknown;
        const uint32_t data = c.arg(2);
        // 32-bit WINTRUST_DATA: dwUnionChoice at +20, the pFile union member at +24.
        if (!can_read(mem, data, 40) || mem.r32(data) < 40 || mem.r32(data + 20) != 1u) return kTrustEProviderUnknown;
        const uint32_t file = mem.r32(data + 24);
        if (!can_read(mem, file, 16) || mem.r32(file) < 16) return kTrustEProviderUnknown;
        std::u16string wide;
        if (!read_wstr_checked(mem, mem.r32(file + 4), wide)) return kTrustEProviderUnknown;
        auto normal = [](std::string s) { for (auto& ch : s) ch = ch == '\\' ? '/' : char(std::tolower((unsigned char)ch)); return s; };
        std::string path;
        for (char16_t ch : wide) path.push_back(ch < 0x80 ? char(ch) : '?');
        path = normal(path);
        if (path.empty()) return kTrustEProviderUnknown;
        const std::string root = normal(g.host.app_root);
        // The legacy steam.dll is trusted by its file name, and only when this launch staged a Steam client that serves it.
        if (path.substr(path.rfind('/') + 1) == "steam.dll" && g.os_served("steam.dll")) return 0;
        if (path == normal(g.exe_path)) return 0;
        for (const auto& module : g.module_paths) if (path == normal(module.second)) return 0;  // includes staged Steam provider modules
        for (const auto& dll : g.dlls) {
            const std::string key = normal(dll.first);
            if (path == key || (!root.empty() && path == root + "/" + key)) return 0;
        }
        return kTrustEProviderUnknown;
    });
    reg.add("wintrust.dll", "WTHelperProvDataFromStateData", Conv::Stdcall, 1, [](Cpu&) -> uint32_t {
        return 0;
    });
    reg.add("wintrust.dll", "WTHelperGetProvSignerFromChain", Conv::Stdcall, 4, [](Cpu&) -> uint32_t {
        return 0;
    });
    reg.add("wintrust.dll", "WTHelperGetProvCertFromChain", Conv::Stdcall, 2, [](Cpu&) -> uint32_t {
        return 0;
    });

    // ---- psapi.dll (2 exports: backed by Guest loaded module tables) ----
    reg.add("psapi.dll", "EnumProcessModules", Conv::Stdcall, 4, [&g, &mem](Cpu& c) -> uint32_t {
        if (!valid_process_handle(g, c.arg(0))) {
            g.set_last_error(kErrInvalidHandle);
            return 0;
        }
        uint32_t out = c.arg(1), cb = c.arg(2), needed_ptr = c.arg(3);
        if (!can_write(mem, needed_ptr, 4)) {
            g.set_last_error(kErrInvalidParameter);
            return 0;
        }
        auto bases = collect_modules(g);
        uint32_t needed = uint32_t(bases.size() * 4);
        mem.w32(needed_ptr, needed);
        uint32_t slots = std::min<uint32_t>(cb / 4, uint32_t(bases.size()));
        if (slots) {
            if (!can_write(mem, out, slots * 4)) {
                g.set_last_error(kErrInvalidParameter);
                return 0;
            }
            for (uint32_t i = 0; i < slots; ++i) mem.w32(out + i * 4, bases[i]);
        }
        g.set_last_error(kErrSuccess);
        return 1;
    });
    reg.add("psapi.dll", "GetModuleInformation", Conv::Stdcall, 4, [&g, &mem](Cpu& c) -> uint32_t {
        if (!valid_process_handle(g, c.arg(0))) {
            g.set_last_error(kErrInvalidHandle);
            return 0;
        }
        uint32_t mod = c.arg(1), out = c.arg(2), cb = c.arg(3);
        if (cb < 12) {
            g.set_last_error(kErrInsufficientBuffer);
            return 0;
        }
        if (!can_write(mem, out, 12)) {
            g.set_last_error(kErrInvalidParameter);
            return 0;
        }
        uint32_t base = 0, size = 0, entry = 0;
        if (mod == 0 || mod == g.image_base) {
            if (!g.image_base) {
                g.set_last_error(kErrInvalidHandle);
                return 0;
            }
            base = g.image_base;
            size = g.image_size;
            entry = g.image_entry;
        } else {
            bool found = false;
            for (const auto& kv : g.dlls) {
                if (kv.second.image.base == mod) {
                    base = kv.second.image.base;
                    size = kv.second.image.size;
                    entry = (kv.second.image.entry == kv.second.image.base) ? 0u : kv.second.image.entry;
                    found = true;
                    break;
                }
            }
            if (!found) {
                for (const auto& kv : g.os_modules) {
                    if (kv.second == mod) {
                        base = kv.second;
                        size = GuestT::kOsModuleStride;
                        entry = 0;
                        found = true;
                        break;
                    }
                }
            }
            if (!found) {
                for (const auto& kv : g.modules) {
                    if (kv.second == mod) {
                        base = kv.second;
                        size = GuestT::kOsModuleStride;
                        entry = 0;
                        found = true;
                        break;
                    }
                }
            }
            if (!found) {
                g.set_last_error(kErrInvalidHandle);
                return 0;
            }
        }
        mem.w32(out, base);
        mem.w32(out + 4, size);
        mem.w32(out + 8, entry);
        g.set_last_error(kErrSuccess);
        return 1;
    });

    // ---- rpcrt4.dll (1 export: local sequential v1-shaped UUID) ----
    reg.add("rpcrt4.dll", "UuidCreateSequential", Conv::Stdcall, 1, [&g, &mem, state](Cpu& c) -> uint32_t {
        uint32_t out = c.arg(0);
        if (!can_write(mem, out, 16)) return kErrInvalidParameter;
        if (!state->uuid_seeded) {
            state->uuid_seeded = true;
            uint8_t seed[6]{};
            if (g.host.random_bytes && g.host.random_bytes(seed, 6)) {
                std::memcpy(state->uuid_node, seed, 6);
                state->uuid_node[0] |= 0x03;  // multicast + locally administered bit
            }
        }
        uint64_t ts = ++state->uuid_seq;
        uint32_t time_low = uint32_t(ts);
        uint16_t time_mid = uint16_t(ts >> 32);
        uint16_t time_hi = uint16_t(((ts >> 48) & 0x0FFFu) | 0x1000u);  // version 1
        uint8_t uuid[16]{};
        std::memcpy(uuid, &time_low, 4);
        std::memcpy(uuid + 4, &time_mid, 2);
        std::memcpy(uuid + 6, &time_hi, 2);
        uuid[8] = 0x80;  // RFC 4122 variant 10
        uuid[9] = 0x01;
        std::memcpy(uuid + 10, state->uuid_node, 6);
        mem.write_bytes(out, uuid, 16);
        return kRpcUuidLocalOnly;
    });

    // ---- netapi32.dll (2 exports: no share enumeration backend) ----
    reg.add("netapi32.dll", "NetShareEnum", Conv::Stdcall, 7, [&mem](Cpu& c) -> uint32_t {
        write_u32_if(mem, c.arg(2), 0);
        write_u32_if(mem, c.arg(4), 0);
        write_u32_if(mem, c.arg(5), 0);
        return kErrNotSupported;
    });
    reg.add("netapi32.dll", "NetApiBufferFree", Conv::Stdcall, 1, [](Cpu& c) -> uint32_t {
        return c.arg(0) ? kErrInvalidParameter : kErrSuccess;
    });

    // ---- mpr.dll (1 export: no mapped network drives) ----
    reg.add("mpr.dll", "WNetGetUniversalNameW", Conv::Stdcall, 4, [&mem](Cpu& c) -> uint32_t {
        if (!can_read(mem, c.arg(0), 2) || !can_write(mem, c.arg(3), 4)) return kErrInvalidParameter;
        return kErrNotConnected;
    });

    // ---- userenv.dll (1 export: reads guest USERPROFILE). The harness seeds USERPROFILE to C:\Users\Player,
    //      so this fails with ERROR_NOT_SUPPORTED only when the guest has unset it. ----
    reg.add("userenv.dll", "GetUserProfileDirectoryW", Conv::Stdcall, 3, [&g, &mem](Cpu& c) -> uint32_t {
        uint32_t out = c.arg(1), size_ptr = c.arg(2);
        if (!can_write(mem, size_ptr, 4)) {
            g.set_last_error(kErrInvalidParameter);
            return 0;
        }
        auto it = g.guest_environment.find("userprofile");
        if (it == g.guest_environment.end() || it->second.empty()) {
            g.set_last_error(kErrNotSupported);
            return 0;
        }
        std::u16string path;
        path.reserve(it->second.size());
        for (unsigned char ch : it->second) path.push_back(char16_t(ch));
        uint32_t need = uint32_t(path.size() + 1);
        uint32_t cap = mem.r32(size_ptr);
        if (!out || cap < need) {
            mem.w32(size_ptr, need);
            g.set_last_error(kErrInsufficientBuffer);
            return 0;
        }
        if (!write_wstr(mem, out, path, true)) {
            g.set_last_error(kErrInvalidParameter);
            return 0;
        }
        mem.w32(size_ptr, need);
        g.set_last_error(kErrSuccess);
        return 1;
    });
}

}  // namespace x86
