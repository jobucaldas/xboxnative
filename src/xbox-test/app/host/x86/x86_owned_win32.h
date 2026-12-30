// SPDX-License-Identifier: GPL-3.0-or-later
// PE32 x86 owned-game routes for kernel32, user32, dbghelp and comdlg32. Every guest pointer is range checked before it is
// read or written; a call this surface cannot serve fails with the Win32 error Windows reports for that failure, and no
// route answers success for work it did not do. There are no host-specific blocks here: everything rides the guest memory,
// the Host callbacks and routes that are already registered
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <map>
#include <memory>
#include <string>
#include <vector>
#include "x86_guest.h"

namespace x86 {
namespace owned_win32 {

constexpr uint32_t kNoAccess = 998, kInvalidParameter = 87, kInvalidHandle = 6, kNotSupported = 50, kAccessDenied = 5;
constexpr uint32_t kNotImplemented = 120, kInvalidWindow = 1400, kInvalidHandleValue = 0xffffffffu;
constexpr uint32_t kStringLimit = 1u << 20;

inline bool readable(Guest& g, uint32_t p, uint64_t bytes) { return bytes <= 0xffffffffull && g.mem.range_accessible(p, uint32_t(bytes), PROT_R); }
inline bool writable(Guest& g, uint32_t p, uint64_t bytes) { return bytes <= 0xffffffffull && g.mem.range_accessible(p, uint32_t(bytes), PROT_W); }

// Reads UTF-16 units up to `limit` or the first NUL; false only when a unit lies outside readable memory
inline bool scan_wide(Guest& g, uint32_t p, uint32_t limit, std::u16string& out, bool& terminated) {
    out.clear(); terminated = false;
    for (uint32_t i = 0; i < limit; ++i) {
        const uint64_t at = uint64_t(p) + uint64_t(i) * 2;
        if (at + 2 > 0x100000000ull || !g.mem.range_accessible(uint32_t(at), 2, PROT_R)) return false;
        const uint16_t ch = uint16_t(g.mem.r(uint32_t(at), 2));
        if (!ch) { terminated = true; return true; }
        out.push_back(char16_t(ch));
    }
    return true;
}
inline bool read_wide(Guest& g, uint32_t p, std::u16string& out, uint32_t limit = kStringLimit) {
    bool terminated = false;
    return scan_wide(g, p, limit, out, terminated) && terminated;
}
// Length in units without storing the text, for strings of any size
inline bool wide_length(Guest& g, uint32_t p, uint32_t& length) {
    for (uint64_t i = 0; i < 0x7fffffffull; ++i) {
        const uint64_t at = uint64_t(p) + i * 2;
        if (at + 2 > 0x100000000ull || !g.mem.range_accessible(uint32_t(at), 2, PROT_R)) return false;
        if (!g.mem.r(uint32_t(at), 2)) { length = uint32_t(i); return true; }
    }
    return false;
}
// Writes `n` units and a terminator, or nothing when the destination is not fully writable
inline bool put_wide(Guest& g, uint32_t dst, const char16_t* text, size_t n) {
    const uint64_t bytes = (uint64_t(n) + 1) * 2;
    if (!writable(g, dst, bytes)) return false;
    std::vector<uint8_t> raw(size_t(bytes), 0);
    for (size_t i = 0; i < n; ++i) { raw[i * 2] = uint8_t(text[i]); raw[i * 2 + 1] = uint8_t(text[i] >> 8); }
    g.mem.write_bytes(dst, raw.data(), uint32_t(bytes));
    return true;
}
inline bool put_wide(Guest& g, uint32_t dst, const std::u16string& text) { return put_wide(g, dst, text.data(), text.size()); }

// Runs a registered route on a synthetic stdcall frame; a route that is not registered is ERROR_CALL_NOT_IMPLEMENTED
inline uint32_t call_route(Guest& g, Cpu& c, const char* dll, const char* name, std::initializer_list<uint32_t> args) {
    auto it = g.reg.map.find({dll, Registry::key_sym(name)});
    if (it == g.reg.map.end()) { g.set_last_error(kNotImplemented); return 0; }
    struct EspScope { Cpu& cpu; uint32_t saved; ~EspScope() { cpu.reg[ESP] = saved; } } scope{c, c.reg[ESP]};
    c.reg[ESP] -= uint32_t(4 + 4 * args.size());
    uint32_t i = 0;
    for (uint32_t a : args) g.mem.w32(c.reg[ESP] + 4 + 4 * i++, a);
    return it->second.fn(c);
}

// A block of guest heap released when the scope ends
struct Scratch {
    Guest& g; uint32_t p;
    Scratch(Guest& guest, uint32_t bytes) : g(guest), p(guest.heap.alloc(bytes)) {}
    ~Scratch() { g.heap.release(p); }
    Scratch(const Scratch&) = delete;
    Scratch& operator=(const Scratch&) = delete;
};

inline uint32_t current_thread(Cpu& c) { const uint32_t id = c.fs_base ? c.mem.r32(c.fs_base + 0x24) : 0u; return id ? id : 1u; }
inline bool io_handle(Guest& g, uint32_t h) { return g.file_handles.count(h) || h == Host::H_STDIN || h == Host::H_STDOUT || h == Host::H_STDERR; }
inline bool live_block(Guest& g, uint32_t p) {
    for (const auto& b : g.heap.blocks) if (b.addr == p) return !b.free;
    return false;
}

template <class F>
inline void add_route(Guest& g, const char* dll, const char* name, Conv conv, unsigned argc, F body) {
    Guest* gp = &g;
    g.reg.add(dll, name, conv, argc, [gp, body](Cpu& c) -> uint32_t { return body(*gp, c); });
}

// Simple one-to-one case mapping for ASCII, Latin-1, Latin Extended-A, Greek and Cyrillic; any other unit is unchanged
// The host NLS service is asked first where one is attached, so this table only serves the services that lack one
inline uint16_t map_lower(uint16_t ch) {
    if (ch < 0x80) return (ch >= 'A' && ch <= 'Z') ? uint16_t(ch + 32) : ch;
    if (ch >= 0xC0 && ch <= 0xDE && ch != 0xD7) return uint16_t(ch + 32);
    if (ch == 0x178) return 0xFF;
    if ((ch >= 0x100 && ch <= 0x12F) || (ch >= 0x132 && ch <= 0x137) || (ch >= 0x14A && ch <= 0x177)) return (ch & 1) ? ch : uint16_t(ch + 1);
    if ((ch >= 0x139 && ch <= 0x148) || (ch >= 0x179 && ch <= 0x17E)) return (ch & 1) ? uint16_t(ch + 1) : ch;
    if (ch == 0x386) return 0x3AC;
    if (ch >= 0x388 && ch <= 0x38A) return uint16_t(ch + 37);
    if (ch == 0x38C) return 0x3CC;
    if (ch == 0x38E || ch == 0x38F) return uint16_t(ch + 63);
    if ((ch >= 0x391 && ch <= 0x3A9 && ch != 0x3A2) || ch == 0x3AA || ch == 0x3AB) return uint16_t(ch + 32);
    if (ch >= 0x410 && ch <= 0x42F) return uint16_t(ch + 32);
    if (ch >= 0x400 && ch <= 0x40F) return uint16_t(ch + 80);
    return ch;
}
inline uint16_t map_upper(uint16_t ch) {
    if (ch < 0x80) return (ch >= 'a' && ch <= 'z') ? uint16_t(ch - 32) : ch;
    if (ch == 0xB5) return 0x39C;
    if (ch >= 0xE0 && ch <= 0xFE && ch != 0xF7) return uint16_t(ch - 32);
    if (ch == 0xFF) return 0x178;
    if ((ch >= 0x100 && ch <= 0x12F) || (ch >= 0x132 && ch <= 0x137) || (ch >= 0x14A && ch <= 0x177)) return (ch & 1) ? uint16_t(ch - 1) : ch;
    if ((ch >= 0x139 && ch <= 0x148) || (ch >= 0x179 && ch <= 0x17E)) return (ch & 1) ? ch : uint16_t(ch - 1);
    if (ch == 0x3AC) return 0x386;
    if (ch >= 0x3AD && ch <= 0x3AF) return uint16_t(ch - 37);
    if (ch == 0x3CC) return 0x38C;
    if (ch == 0x3CD || ch == 0x3CE) return uint16_t(ch - 63);
    if (ch == 0x3C2) return 0x3A3;
    if ((ch >= 0x3B1 && ch <= 0x3C9) || ch == 0x3CA || ch == 0x3CB) return uint16_t(ch - 32);
    if (ch >= 0x430 && ch <= 0x44F) return uint16_t(ch - 32);
    if (ch >= 0x450 && ch <= 0x45F) return uint16_t(ch - 80);
    return ch;
}
// Maps `text` through the invariant locale of the NLS route when it answers for the whole text, else through the table
inline std::u16string map_case_text(Guest& g, Cpu& c, bool upper, const std::u16string& text) {
    if (text.empty()) return text;
    const uint32_t saved_error = g.last_error();
    if (text.size() <= 0x10000) {
        Scratch scratch(g, uint32_t(text.size() * 2 + 2));
        put_wide(g, scratch.p, text);
        const uint32_t n = uint32_t(text.size());
        if (call_route(g, c, "kernel32.dll", "LCMapStringW", {0x7Fu, upper ? 0x200u : 0x100u, scratch.p, n, scratch.p, n}) == n) {
            std::u16string mapped; read_wide(g, scratch.p, mapped, n + 1);
            if (mapped.size() == text.size()) { g.set_last_error(saved_error); return mapped; }
        }
    }
    g.set_last_error(saved_error);
    std::u16string out = text;
    for (auto& ch : out) ch = char16_t(upper ? map_upper(uint16_t(ch)) : map_lower(uint16_t(ch)));
    return out;
}

inline std::u16string widen_ansi(Guest& g, const std::string& bytes) {
    if (bytes.empty()) return {};
    if (g.host.nls_call) {
        Host::NlsRequest req{};
        req.operation = Host::NlsOperation::MultiByteToWideChar;
        req.code_page = 0;
        req.input.assign(bytes.begin(), bytes.end());
        req.input_length = int32_t(bytes.size());
        req.input_null = false;
        req.output_null = true;
        auto probe = g.host.nls_call(req);
        if (probe.result) {
            req.output_null = false;
            req.output_capacity = probe.result;
            auto res = g.host.nls_call(req);
            if (res.result && res.output.size() >= size_t(res.result) * 2) {
                std::u16string out;
                for (uint32_t i = 0; i < res.result; ++i) out.push_back(char16_t(uint16_t(res.output[i * 2]) | uint16_t(res.output[i * 2 + 1]) << 8));
                return out;
            }
        }
    }
    std::u16string out;
    for (unsigned char ch : bytes) out.push_back(char16_t(ch));
    return out;
}

// wsprintfW: the same format language and 1024-unit limit as the registered wsprintfA, with the wide string and character
// types swapped (%s and %c are wide, %S and %C are ANSI, h and l override). Floating point types are not part of it
inline uint32_t format_wsprintf_w(Guest& g, Cpu& c) {
    const uint32_t dst = c.arg(0), fmt_ptr = c.arg(1);
    constexpr size_t limit = 1023;
    std::u16string fmt;
    bool terminated = false;
    if (!dst || !fmt_ptr || !scan_wide(g, fmt_ptr, 65536, fmt, terminated) || !terminated) { g.set_last_error(kInvalidParameter); return 0; }
    unsigned arg_idx = 2;
    bool bad_argument = false;
    auto next = [&]() -> uint32_t { return c.arg(arg_idx++); };
    auto parse_num = [&](size_t& pos) -> unsigned {
        unsigned n = 0;
        while (pos < fmt.size() && fmt[pos] >= u'0' && fmt[pos] <= u'9') n = std::min(2048u, n * 10u + unsigned(fmt[pos++] - u'0'));
        return n;
    };
    auto emit_field = [&](std::u16string& out, const std::u16string& text, unsigned width, bool left) {
        size_t pad = width > text.size() ? width - text.size() : 0;
        if (!left) while (pad-- && out.size() < limit) out.push_back(u' ');
        if (out.size() < limit) out.append(text, 0, std::min(text.size(), limit - out.size()));
        if (left) while (width-- > text.size() && out.size() < limit) out.push_back(u' ');
    };
    std::u16string out;
    size_t pos = 0;
    while (pos < fmt.size() && out.size() < limit) {
        if (fmt[pos] != u'%') { out.push_back(fmt[pos++]); continue; }
        ++pos;
        if (pos < fmt.size() && fmt[pos] == u'%') { out.push_back(fmt[pos++]); continue; }
        bool left = false, alternate = false, zero = false;
        while (pos < fmt.size() && (fmt[pos] == u'-' || fmt[pos] == u'#' || fmt[pos] == u'0')) {
            if (fmt[pos] == u'-') left = true; else if (fmt[pos] == u'#') alternate = true; else zero = true;
            ++pos;
        }
        const unsigned width = parse_num(pos);
        int precision = -1;
        if (pos < fmt.size() && fmt[pos] == u'.') { ++pos; precision = int(parse_num(pos)); }
        char length = 0;
        bool is64 = false;
        if (pos < fmt.size() && (fmt[pos] == u'h' || fmt[pos] == u'l' || fmt[pos] == u'w' || fmt[pos] == u'I')) {
            length = char(fmt[pos++]);
            if (length == 'l' && pos < fmt.size() && fmt[pos] == u'l') { ++pos; is64 = true; }
            else if (length == 'I') {
                if (pos + 1 < fmt.size() && fmt[pos] == u'6' && fmt[pos + 1] == u'4') { pos += 2; is64 = true; }
                else if (pos + 1 < fmt.size() && fmt[pos] == u'3' && fmt[pos + 1] == u'2') pos += 2;
            }
        }
        const char16_t type16 = pos < fmt.size() ? fmt[pos++] : u'\0';
        if (!type16) break;
        const char type = type16 < 0x80 ? char(type16) : '?';
        if ((length == 'h' && !std::strchr("cCdiouxXsS", type)) || (length == 'l' && !std::strchr("cCdiouxXsS", type)) ||
            (length == 'w' && !std::strchr("cCsS", type)) || (length == 'I' && !std::strchr("diuoxX", type))) continue;
        if (type == 'c' || type == 'C') {
            const uint32_t ch = next();
            if ((length == 'h' || length == 'l') && ch == 0) continue;
            const bool input_wide = length == 'l' || length == 'w' || (length != 'h' && type == 'c');
            std::u16string value;
            if (input_wide) value.push_back(char16_t(uint16_t(ch))); else value = widen_ansi(g, std::string(1, char(ch)));
            emit_field(out, value, width, left);
            continue;
        }
        if (type == 's' || type == 'S') {
            const uint32_t ptr = next();
            const bool is_wide = length == 'l' || length == 'w' || (length != 'h' && type == 's');
            std::u16string value;
            if (ptr) {
                const uint32_t cap = precision < 0 ? 2048u : std::min(2048u, uint32_t(precision));
                if (is_wide) {
                    bool done = false;
                    if (!scan_wide(g, ptr, cap, value, done)) bad_argument = true;
                } else {
                    std::string bytes;
                    for (uint32_t n = 0; n < cap; ++n) {
                        if (uint64_t(ptr) + n + 1 > 0x100000000ull || !g.mem.range_accessible(ptr + n, 1, PROT_R)) { bad_argument = true; break; }
                        const uint8_t ch = g.mem.r8(ptr + n);
                        if (!ch) break;
                        bytes.push_back(char(ch));
                    }
                    if (!bad_argument) value = widen_ansi(g, bytes);
                }
            }
            if (precision >= 0 && value.size() > size_t(precision)) value.resize(size_t(precision));
            if (bad_argument) break;
            emit_field(out, value, width, left);
            continue;
        }
        const bool signed_type = type == 'd' || type == 'i';
        const bool hex = type == 'x' || type == 'X' || type == 'p';
        if (signed_type || type == 'u' || type == 'o' || hex) {
            uint64_t value = 0;
            bool negative = false;
            const unsigned base = hex ? 16u : (type == 'o' ? 8u : 10u);
            if (type == 'p') value = next();
            else if (signed_type) {
                int64_t sv = 0;
                if (is64) { const uint32_t lo = next(), hi = next(); sv = int64_t((uint64_t(hi) << 32) | lo); }
                else if (length == 'h') sv = int16_t(uint16_t(next()));
                else sv = int32_t(next());
                negative = sv < 0;
                value = negative ? uint64_t(-(sv + 1)) + 1u : uint64_t(sv);
            } else {
                if (is64) { const uint32_t lo = next(), hi = next(); value = (uint64_t(hi) << 32) | lo; }
                else if (length == 'h') value = uint16_t(next());
                else value = next();
            }
            // Win32 x86 %p is eight zero-padded uppercase hex digits with no 0x prefix
            const int digits = precision < 0 ? (type == 'p' ? 8 : 1) : precision;
            const char* hex_digits = (type == 'X' || type == 'p') ? "0123456789ABCDEF" : "0123456789abcdef";
            std::string rev;
            do { rev.push_back(hex_digits[value % base]); value /= base; } while (value);
            while (rev.size() < size_t(std::max(digits, 1))) rev.push_back('0');
            std::string prefix;
            if (negative) prefix.push_back('-');
            if (alternate && base == 16 && type != 'p') prefix.append(type == 'X' ? "0X" : "0x");
            const std::string body(rev.rbegin(), rev.rend());
            const size_t pad = width > prefix.size() + body.size() ? width - prefix.size() - body.size() : 0;
            const bool zpad = zero && precision < 0;
            std::string field;
            if (!left && !zpad) field.append(pad, ' ');
            field.append(prefix);
            if (!left && zpad) field.append(pad, '0');
            field.append(body);
            if (left) field.append(pad, ' ');
            for (char ch : field) if (out.size() < limit) out.push_back(char16_t(uint8_t(ch)));
        }
    }
    if (bad_argument) { g.set_last_error(kNoAccess); return 0; }
    if (uint64_t(dst) + (out.size() + 1) * 2 > 0x100000000ull || !put_wide(g, dst, out)) { g.set_last_error(kInvalidParameter); return 0; }
    return uint32_t(out.size());
}

// Walks `path` one component at a time through the host find service. The long form is each component's cFileName and the
// short form its cAlternateFileName, or the long name where the volume keeps no alias for it (a volume without 8.3 names)
inline bool resolve_path(Guest& g, const std::u16string& path, bool short_form, std::u16string& out, uint32_t& error) {
    error = 0; out.clear();
    if (path.empty()) { error = 3; return false; }
    if (!g.host.file_call) { error = kNotImplemented; return false; }
    auto drive_exists = [&](const std::u16string& root) {
        Host::FileCall q{Host::FileCall::Kind::DriveTypeW}; q.path_w = root;
        if (!g.call_file(q)) { error = q.error ? q.error : kNotImplemented; return false; }
        if (q.value <= 1) { error = 3; return false; }
        return true;
    };
    size_t root = 0;
    const bool drive = path.size() >= 2 && path[1] == u':' && ((path[0] | 0x20) >= u'a' && (path[0] | 0x20) <= u'z');
    if (path.size() >= 4 && path.compare(0, 4, u"\\\\?\\") == 0) { error = kNotSupported; return false; }
    if (path.size() >= 2 && path[0] == u'\\' && path[1] == u'\\') {
        const size_t server = path.find(u'\\', 2), share = server == std::u16string::npos ? server : path.find(u'\\', server + 1);
        if (server == std::u16string::npos || server == 2) { error = 123; return false; }
        root = share == std::u16string::npos ? path.size() : share + 1;
    } else if (drive) {
        root = path.size() > 2 && (path[2] == u'\\' || path[2] == u'/') ? 3 : 2;
        if (root == 3 && !drive_exists(std::u16string(path, 0, 2) + u"\\")) return false;
    } else if (path[0] == u'\\' || path[0] == u'/') root = 1;
    out = path.substr(0, root);
    std::replace(out.begin(), out.end(), u'/', u'\\');
    bool trailing = false;
    for (size_t i = root; i < path.size();) {
        size_t end = path.find_first_of(u"\\/", i);
        if (end == std::u16string::npos) end = path.size();
        const std::u16string part = path.substr(i, end - i);
        trailing = end < path.size();
        i = end + 1;
        if (part.empty()) continue;
        if (part.find_first_of(u"*?") != std::u16string::npos) { error = 123; return false; }
        if (!out.empty() && out.back() != u'\\' && out.back() != u':') out.push_back(u'\\');
        if (part == u"." || part == u"..") { out += part; continue; }
        Host::FileCall q{Host::FileCall::Kind::FindFirstW}; q.path_w = out + part;
        if (!g.call_file(q)) { error = q.error ? q.error : 2; return false; }
        const uint64_t handle = q.value;
        std::u16string name, alias;
        if (q.data.size() == 592) {
            for (size_t k = 0; k < 260; ++k) { const char16_t ch = char16_t(q.data[44 + k * 2] | q.data[45 + k * 2] << 8); if (!ch) break; name.push_back(ch); }
            for (size_t k = 0; k < 14; ++k) { const char16_t ch = char16_t(q.data[564 + k * 2] | q.data[565 + k * 2] << 8); if (!ch) break; alias.push_back(ch); }
        }
        Host::FileCall close{Host::FileCall::Kind::FindClose}; close.handle = handle; g.call_file(close);
        if (name.empty()) { error = kInvalidParameter; return false; }
        out += short_form && !alias.empty() ? alias : name;
    }
    if (trailing && !out.empty() && out.back() != u'\\') out.push_back(u'\\');
    if (out.size() > 32767) { error = 206; return false; }
    return true;
}

inline uint32_t path_route(Guest& g, Cpu& c, bool short_form) {
    const uint32_t in = c.arg(0), buffer = c.arg(1), capacity = c.arg(2);
    if (!in) { g.set_last_error(kInvalidParameter); return 0; }
    std::u16string path, resolved;
    if (!read_wide(g, in, path, 32768)) { g.set_last_error(kNoAccess); return 0; }
    uint32_t error = 0;
    if (!resolve_path(g, path, short_form, resolved, error)) { g.set_last_error(error); return 0; }
    const uint32_t n = uint32_t(resolved.size());
    if (!buffer || capacity <= n) return n + 1;  // the size needed with the terminator, nothing written
    if (!put_wide(g, buffer, resolved)) { g.set_last_error(kNoAccess); return 0; }
    return n;
}

inline void register_kernel32(Guest& g) {
    // Mutex and semaphore objects share the sync table of the A forms; a name that does not fit readable memory fails first
    add_route(g, "kernel32.dll", "CreateMutexW", Conv::Stdcall, 3, [](Guest& g, Cpu& c) -> uint32_t {
        std::u16string name;
        if (c.arg(2) && !read_wide(g, c.arg(2), name, 32768)) { g.set_last_error(kNoAccess); return 0; }
        return g.create_sync(Guest::SyncKind::Mutex, c.arg(2), true, false, false, 0, 0, c.arg(1) ? current_thread(c) : 0u);
    });
    add_route(g, "kernel32.dll", "CreateSemaphoreW", Conv::Stdcall, 4, [](Guest& g, Cpu& c) -> uint32_t {
        const int32_t initial = int32_t(c.arg(1)), maximum = int32_t(c.arg(2));
        std::u16string name;
        if (c.arg(3) && !read_wide(g, c.arg(3), name, 32768)) { g.set_last_error(kNoAccess); return 0; }
        if (initial < 0 || maximum <= 0 || initial > maximum) { g.set_last_error(kInvalidParameter); return 0; }
        return g.create_sync(Guest::SyncKind::Semaphore, c.arg(3), true, false, false, initial, maximum, 0);
    });
    // The guest is the whole machine it sees, so the native view is the view GetSystemInfo reports
    add_route(g, "kernel32.dll", "GetNativeSystemInfo", Conv::Stdcall, 1, [](Guest& g, Cpu& c) -> uint32_t {
        if (!writable(g, c.arg(0), 36)) { g.set_last_error(kNoAccess); return 0; }
        call_route(g, c, "kernel32.dll", "GetSystemInfo", {c.arg(0)});
        return 0;
    });
    // The wide directories are the A routes' native answer widened; where the A route has none they fail with its error
    for (const char* api : {"GetSystemDirectory", "GetWindowsDirectory"}) {
        const std::string wide_name = std::string(api) + "W", narrow_name = std::string(api) + "A";
        g.reg.add("kernel32.dll", wide_name, Conv::Stdcall, 2, [gp = &g, narrow_name](Cpu& c) -> uint32_t {
            Guest& g = *gp;
            const uint32_t out = c.arg(0), capacity = c.arg(1);
            Scratch scratch(g, 260);
            const uint32_t n = call_route(g, c, "kernel32.dll", narrow_name.c_str(), {scratch.p, 260});
            if (!n || n >= 260) return n;
            if (!out || capacity <= n) return n + 1;
            const std::vector<uint8_t> raw = g.mem.read_bytes(scratch.p, n);
            std::u16string text(raw.begin(), raw.end());
            if (!put_wide(g, out, text)) { g.set_last_error(kNoAccess); return 0; }
            return n;
        });
    }
    // GlobalAlloc hands out heap blocks whose handle is their address; the lock count lives beside the heap per guest
    auto locks = std::make_shared<std::map<uint32_t, uint32_t>>();
    if (auto it = g.reg.map.find({"kernel32.dll", "globalfree"}); it != g.reg.map.end()) {
        auto orig = it->second.fn;
        it->second.fn = [locks, orig](Cpu& c) -> uint32_t {
            locks->erase(c.arg(0));
            return orig(c);
        };
    }
    add_route(g, "kernel32.dll", "GlobalLock", Conv::Stdcall, 1, [locks](Guest& g, Cpu& c) -> uint32_t {
        const uint32_t h = c.arg(0);
        if (!live_block(g, h)) { locks->erase(h); g.set_last_error(kInvalidHandle); return 0; }
        uint32_t& count = (*locks)[h];
        if (count < 255) ++count;  // saturates at GMEM_LOCKCOUNT
        return h;
    });
    add_route(g, "kernel32.dll", "GlobalUnlock", Conv::Stdcall, 1, [locks](Guest& g, Cpu& c) -> uint32_t {
        const uint32_t h = c.arg(0);
        if (!live_block(g, h)) { locks->erase(h); g.set_last_error(kInvalidHandle); return 0; }
        auto it = locks->find(h);
        if (it == locks->end() || !it->second) { g.set_last_error(158); return 0; }  // ERROR_NOT_LOCKED
        if (--it->second) return 1;
        locks->erase(it);
        g.set_last_error(0);
        return 0;
    });
    add_route(g, "kernel32.dll", "GlobalFlags", Conv::Stdcall, 1, [locks](Guest& g, Cpu& c) -> uint32_t {
        const uint32_t h = c.arg(0);
        if (!live_block(g, h)) { locks->erase(h); g.set_last_error(kInvalidHandle); return 0x8000u; }  // GMEM_INVALID_HANDLE
        auto it = locks->find(h);
        return it == locks->end() ? 0u : it->second;
    });
    // A drive exists when the host file layer reports a drive type above DRIVE_NO_ROOT_DIR for its root
    add_route(g, "kernel32.dll", "GetLogicalDrives", Conv::Stdcall, 0, [](Guest& g, Cpu&) -> uint32_t {
        if (!g.host.file_call) { g.set_last_error(kNotImplemented); return 0; }
        uint32_t mask = 0; bool answered = false;
        for (unsigned i = 0; i < 26; ++i) {
            Host::FileCall q{Host::FileCall::Kind::DriveTypeW};
            q.path_w = std::u16string{char16_t(u'A' + i), u':', u'\\'};
            if (!g.call_file(q)) continue;
            answered = true;
            if (q.value > 1) mask |= 1u << i;
        }
        if (!answered) g.set_last_error(kNotImplemented);
        return mask;
    });
    add_route(g, "kernel32.dll", "GetLongPathNameW", Conv::Stdcall, 3, [](Guest& g, Cpu& c) -> uint32_t { return path_route(g, c, false); });
    add_route(g, "kernel32.dll", "GetShortPathNameW", Conv::Stdcall, 3, [](Guest& g, Cpu& c) -> uint32_t { return path_route(g, c, true); });
    // The translated-code cache is the only instruction cache a guest has, so flushing a range drops its translations
    add_route(g, "kernel32.dll", "FlushInstructionCache", Conv::Stdcall, 3, [](Guest& g, Cpu& c) -> uint32_t {
        const uint32_t process = c.arg(0), base = c.arg(1), size = c.arg(2);
        if (process != 0xffffffffu && !g.process_handles.count(process)) { g.set_last_error(kInvalidHandle); return 0; }
        if (uint64_t(base) + size > 0x100000000ull) { g.set_last_error(kNoAccess); return 0; }
        if (g.invalidate_dbt) g.invalidate_dbt(base, size);  // a zero size drops every translation, as a NULL, 0 flush means
        return 1;
    });
    // A GUI guest has no console window
    add_route(g, "kernel32.dll", "GetConsoleWindow", Conv::Stdcall, 0, [](Guest&, Cpu&) -> uint32_t { return 0; });
    add_route(g, "kernel32.dll", "lstrlenW", Conv::Stdcall, 1, [](Guest& g, Cpu& c) -> uint32_t {
        if (!c.arg(0)) return 0;
        uint32_t n = 0;
        if (!wide_length(g, c.arg(0), n)) { g.set_last_error(kNoAccess); return 0; }
        return n;
    });
    add_route(g, "kernel32.dll", "lstrcpyW", Conv::Stdcall, 2, [](Guest& g, Cpu& c) -> uint32_t {
        if (!c.arg(0) || !c.arg(1)) { g.set_last_error(kInvalidParameter); return 0; }
        std::u16string text;
        if (!read_wide(g, c.arg(1), text, 1u << 24) || !put_wide(g, c.arg(0), text)) { g.set_last_error(kNoAccess); return 0; }
        return c.arg(0);
    });
    // lstrcpynW takes its count as an unsigned value: it copies at most count - 1 units and always terminates
    add_route(g, "kernel32.dll", "lstrcpynW", Conv::Stdcall, 3, [](Guest& g, Cpu& c) -> uint32_t {
        const uint32_t count = c.arg(2);
        if (!c.arg(0) || !c.arg(1)) { g.set_last_error(kInvalidParameter); return 0; }
        if (!count) return c.arg(0);
        std::u16string text; bool terminated = false;
        if (!scan_wide(g, c.arg(1), std::min(count - 1, 1u << 24), text, terminated) || !put_wide(g, c.arg(0), text)) { g.set_last_error(kNoAccess); return 0; }
        return c.arg(0);
    });
    add_route(g, "kernel32.dll", "lstrcatW", Conv::Stdcall, 2, [](Guest& g, Cpu& c) -> uint32_t {
        if (!c.arg(0) || !c.arg(1)) { g.set_last_error(kInvalidParameter); return 0; }
        std::u16string head, tail;
        if (!read_wide(g, c.arg(0), head, 1u << 24) || !read_wide(g, c.arg(1), tail, 1u << 24) ||
            uint64_t(c.arg(0)) + head.size() * 2 > 0xffffffffull || !put_wide(g, c.arg(0) + uint32_t(head.size() * 2), tail)) { g.set_last_error(kNoAccess); return 0; }
        return c.arg(0);
    });
    // lstrcmpW and lstrcmpiW are CompareStringW with the user locale (NORM_IGNORECASE for the i form) minus CSTR_EQUAL. The
    // host NLS answers when attached; without it the answer is an ordinal comparison, exact for equality and for ordering
    // of text without locale-specific sort rules. A NULL sorts before any text, two NULLs are equal
    for (bool fold : {false, true}) {
        add_route(g, "kernel32.dll", fold ? "lstrcmpiW" : "lstrcmpW", Conv::Stdcall, 2, [fold](Guest& g, Cpu& c) -> uint32_t {
            const uint32_t a = c.arg(0), b = c.arg(1);
            if (!a && !b) return 0;
            if (!a) return 0xffffffffu;
            if (!b) return 1;
            std::u16string x, y;
            if (!read_wide(g, a, x, 1u << 24) || !read_wide(g, b, y, 1u << 24)) { g.set_last_error(kNoAccess); return 0; }
            const uint32_t saved_error = g.last_error();
            const uint32_t native = call_route(g, c, "kernel32.dll", "CompareStringW", {0x400u, fold ? 1u : 0u, a, 0xffffffffu, b, 0xffffffffu});
            g.set_last_error(saved_error);
            if (native) return uint32_t(int32_t(native) - 2);
            if (fold) { for (auto& ch : x) ch = char16_t(map_lower(map_upper(uint16_t(ch)))); for (auto& ch : y) ch = char16_t(map_lower(map_upper(uint16_t(ch)))); }
            const int order = x.compare(y);
            return order < 0 ? 0xffffffffu : order > 0 ? 1u : 0u;
        });
    }
    // File I/O completes before ReadFile and WriteFile return, so a valid handle never has a request to cancel
    add_route(g, "kernel32.dll", "CancelIoEx", Conv::Stdcall, 2, [](Guest& g, Cpu& c) -> uint32_t {
        g.set_last_error(io_handle(g, c.arg(0)) ? 1168u : kInvalidHandle);  // ERROR_NOT_FOUND: no request matches
        return 0;
    });
    // Only FileStandardInfo can be answered from the host file layer (the size); the other classes need the file's
    // attributes, name or identity, which a handle does not give the host here
    add_route(g, "kernel32.dll", "GetFileInformationByHandleEx", Conv::Stdcall, 4, [](Guest& g, Cpu& c) -> uint32_t {
        const uint32_t h = c.arg(0), info_class = c.arg(1), buffer = c.arg(2), size = c.arg(3);
        if (!io_handle(g, h)) { g.set_last_error(kInvalidHandle); return 0; }
        const bool setter_only = info_class == 3 || info_class == 4 || info_class == 5 || info_class == 6 || info_class == 21 || info_class == 22;
        if (info_class >= 23 || setter_only) { g.set_last_error(kInvalidParameter); return 0; }
        auto file = g.file_handles.find(h);
        if (file == g.file_handles.end()) { g.set_last_error(1); return 0; }  // ERROR_INVALID_FUNCTION on a console handle
        if (info_class != 1) { g.set_last_error(kNotSupported); return 0; }
        if (size < 24) { g.set_last_error(24); return 0; }  // ERROR_BAD_LENGTH
        if (!writable(g, buffer, 24)) { g.set_last_error(kNoAccess); return 0; }
        Host::FileCall q{Host::FileCall::Kind::Size}; q.handle = file->second; q.args[0] = 1;
        if (!g.call_file(q)) { g.set_last_error(q.error ? q.error : kNotImplemented); return 0; }
        const uint64_t end = (uint64_t(q.args[1]) << 32) | uint32_t(q.value);
        const uint64_t allocation = (end + 4095) & ~uint64_t(4095);  // whole 4 KiB clusters
        std::vector<uint8_t> info(24, 0);
        std::memcpy(info.data(), &allocation, 8);
        std::memcpy(info.data() + 8, &end, 8);
        info[16] = 1;  // NumberOfLinks; the file layer creates no hard links
        g.mem.write_bytes(buffer, info.data(), 24);
        return 1;
    });
    // The host reports whether a drive exists but nothing about its volume, so an existing root answers one fixed NTFS
    // volume: no label, serial kGuestVolumeSerial, 255 character components and the flags a current NTFS volume reports
    add_route(g, "kernel32.dll", "GetVolumeInformationW", Conv::Stdcall, 8, [](Guest& g, Cpu& c) -> uint32_t {
        std::u16string root;
        if (c.arg(0)) {
            if (!read_wide(g, c.arg(0), root, 32768)) { g.set_last_error(kNoAccess); return 0; }
            if (root.empty() || root.back() != u'\\') { g.set_last_error(123); return 0; }  // ERROR_INVALID_NAME, as for "C:"
        }
        const struct { uint32_t pointer; uint64_t bytes; } outputs[] = {{c.arg(1), uint64_t(c.arg(2)) * 2}, {c.arg(3), 4}, {c.arg(4), 4}, {c.arg(5), 4}, {c.arg(6), uint64_t(c.arg(7)) * 2}};
        for (const auto& out : outputs) if (out.pointer && !writable(g, out.pointer, out.bytes)) { g.set_last_error(kNoAccess); return 0; }
        if (!g.host.file_call) { g.set_last_error(kNotImplemented); return 0; }
        if (!root.empty()) {
            Host::FileCall q{Host::FileCall::Kind::DriveTypeW}; q.path_w = root;
            if (!g.call_file(q)) { g.set_last_error(q.error ? q.error : kNotImplemented); return 0; }
            if (q.value <= 1) { g.set_last_error(3); return 0; }
        }
        const char16_t fs_name[] = u"NTFS";
        if (c.arg(6) && c.arg(7) && c.arg(7) < 5) { g.set_last_error(24); return 0; }  // ERROR_BAD_LENGTH: "NTFS" and its NUL do not fit
        if (c.arg(1) && c.arg(2)) g.mem.w(c.arg(1), 0, 2);  // an empty label
        if (c.arg(3)) g.mem.w32(c.arg(3), kGuestVolumeSerial);
        if (c.arg(4)) g.mem.w32(c.arg(4), 255);
        if (c.arg(5)) g.mem.w32(c.arg(5), 0x00CF00FFu);  // case-preserving, Unicode, ACLs, compression, quotas, sparse, reparse, object ids, encryption, streams, hard links, EAs
        if (c.arg(6) && c.arg(7)) for (uint32_t i = 0; i < 5; ++i) g.mem.w(c.arg(6) + i * 2, fs_name[i], 2);
        g.set_last_error(0);
        return 1;
    });
    // Operations that need a device driver, a process or thread debugger, a change watcher or a pipe server
    add_route(g, "kernel32.dll", "DeviceIoControl", Conv::Stdcall, 8, [](Guest& g, Cpu& c) -> uint32_t {
        if (!io_handle(g, c.arg(0))) { g.set_last_error(kInvalidHandle); return 0; }
        if (c.arg(6)) {
            if (!writable(g, c.arg(6), 4)) { g.set_last_error(kNoAccess); return 0; }
            g.mem.w32(c.arg(6), 0);
        }
        g.set_last_error(kNotSupported);
        return 0;
    });
    add_route(g, "kernel32.dll", "CreateToolhelp32Snapshot", Conv::Stdcall, 2, [](Guest& g, Cpu& c) -> uint32_t {
        const uint32_t flags = c.arg(0);
        if (!flags || (flags & ~0x8000001Fu)) { g.set_last_error(kInvalidParameter); return kInvalidHandleValue; }
        if (flags & 0x2u) {  // TH32CS_SNAPPROCESS: a one-entry list holding this process
            const uint32_t h = 0x79000000u + (++g.process_snapshot_serial);
            g.process_snapshots[h] = 0;
            g.set_last_error(0);
            return h;
        }
        g.set_last_error(kNotSupported);  // no thread, module or heap list is exposed to the guest
        return kInvalidHandleValue;
    });
    auto thread_handle = [](Guest& g, uint32_t h) { return h == 0xfffffffeu || g.thread_ids.count(h) != 0; };
    add_route(g, "kernel32.dll", "GetThreadContext", Conv::Stdcall, 2, [thread_handle](Guest& g, Cpu& c) -> uint32_t {
        g.set_last_error(thread_handle(g, c.arg(0)) ? kAccessDenied : kInvalidHandle);  // THREAD_GET_CONTEXT is never granted
        return 0;
    });
    add_route(g, "kernel32.dll", "SetThreadContext", Conv::Stdcall, 2, [thread_handle](Guest& g, Cpu& c) -> uint32_t {
        g.set_last_error(thread_handle(g, c.arg(0)) ? kAccessDenied : kInvalidHandle);  // THREAD_SET_CONTEXT is never granted
        return 0;
    });
    add_route(g, "kernel32.dll", "SuspendThread", Conv::Stdcall, 1, [thread_handle](Guest& g, Cpu& c) -> uint32_t {
        // In single-threaded cooperative mode a worker that suspends itself is parked so the main thread can proceed: resumably
        // when allowed (its stack and TEB kept, suspend count 1), otherwise unwound for good. ResumeThread clears the marker and
        // reports the prior count; a resumably parked body then runs on from here, this call returning the prior count, 0.
        if (g.in_thread_body && (c.arg(0) == 0xFFFFFFFEu || (g.current_worker_handle != 0 && c.arg(0) == g.current_worker_handle))) {
            if (g.take_resume_token(c, Guest::WaitKind::Suspend)) return 0;
            if (g.current_worker_handle != 0) g.parked_threads.insert(g.current_worker_handle);
            g.park_suspended_worker(c);
            g.park_unsatisfiable_worker("SuspendThread");
            return 0;
        }
        g.set_last_error(thread_handle(g, c.arg(0)) ? kAccessDenied : kInvalidHandle);  // THREAD_SUSPEND_RESUME is never granted
        return 0xffffffffu;
    });
    add_route(g, "kernel32.dll", "OpenThread", Conv::Stdcall, 3, [](Guest& g, Cpu& c) -> uint32_t {
        const uint32_t id = c.arg(2);
        bool known = id && (id == current_thread(c) || g.host.known_thread_ids.count(id) || (g.host.thread_exists && g.host.thread_exists(id)));
        for (const auto& kv : g.thread_ids) if (kv.second == id) known = true;
        g.set_last_error(known ? kAccessDenied : kInvalidParameter);
        return 0;
    });
    add_route(g, "kernel32.dll", "FindFirstChangeNotificationW", Conv::Stdcall, 3, [](Guest& g, Cpu& c) -> uint32_t {
        std::u16string path;
        if (!c.arg(0)) { g.set_last_error(kInvalidParameter); return kInvalidHandleValue; }
        if (!read_wide(g, c.arg(0), path, 32768)) { g.set_last_error(kNoAccess); return kInvalidHandleValue; }
        if (!c.arg(2) || (c.arg(2) & ~0x17Fu)) { g.set_last_error(kInvalidParameter); return kInvalidHandleValue; }
        g.set_last_error(kNotSupported);  // the file layer reports no directory changes
        return kInvalidHandleValue;
    });
    // No change notification handle can exist, so these have nothing to act on
    add_route(g, "kernel32.dll", "FindNextChangeNotification", Conv::Stdcall, 1, [](Guest& g, Cpu&) -> uint32_t { g.set_last_error(kNotSupported); return 0; });
    add_route(g, "kernel32.dll", "FindCloseChangeNotification", Conv::Stdcall, 1, [](Guest& g, Cpu&) -> uint32_t { g.set_last_error(kNotSupported); return 0; });
    add_route(g, "kernel32.dll", "CreateNamedPipeW", Conv::Stdcall, 8, [](Guest& g, Cpu& c) -> uint32_t {
        std::u16string name;
        if (!c.arg(0)) { g.set_last_error(kInvalidParameter); return kInvalidHandleValue; }
        if (!read_wide(g, c.arg(0), name, 32768)) { g.set_last_error(kNoAccess); return kInvalidHandleValue; }
        std::u16string folded = name;
        for (auto& ch : folded) ch = char16_t(map_lower(uint16_t(ch)));
        if (folded.compare(0, 9, u"\\\\.\\pipe\\") != 0 || folded.size() == 9) { g.set_last_error(123); return kInvalidHandleValue; }  // ERROR_INVALID_NAME
        g.set_last_error(kNotSupported);  // CreatePipe is refused too: the guest has no pipe objects
        return kInvalidHandleValue;
    });
    add_route(g, "kernel32.dll", "ConnectNamedPipe", Conv::Stdcall, 2, [](Guest& g, Cpu& c) -> uint32_t {
        g.set_last_error(io_handle(g, c.arg(0)) ? 1u : kInvalidHandle);  // a file or console handle is not a pipe: ERROR_INVALID_FUNCTION
        return 0;
    });
}

inline void register_user32(Guest& g) {
    add_route(g, "user32.dll", "wsprintfW", Conv::Cdecl, 2, [](Guest& g, Cpu& c) -> uint32_t { return format_wsprintf_w(g, c); });
    for (bool upper : {false, true}) {
        // In-place case mapping of `count` units; the return is the count, 0 for a NULL buffer or a zero count
        add_route(g, "user32.dll", upper ? "CharUpperBuffW" : "CharLowerBuffW", Conv::Stdcall, 2, [upper](Guest& g, Cpu& c) -> uint32_t {
            const uint32_t text = c.arg(0), count = c.arg(1);
            if (!text || !count) return 0;
            if (uint64_t(count) * 2 > 0xffffffffull || !writable(g, text, uint64_t(count) * 2)) { g.set_last_error(kNoAccess); return 0; }
            for (uint32_t done = 0; done < count;) {
                const uint32_t chunk = std::min<uint32_t>(count - done, 4096);
                const std::vector<uint8_t> raw = g.mem.read_bytes(text + done * 2, chunk * 2);
                std::u16string unit;
                for (uint32_t i = 0; i < chunk; ++i) unit.push_back(char16_t(raw[i * 2] | raw[i * 2 + 1] << 8));
                const std::u16string mapped = map_case_text(g, c, upper, unit);
                std::vector<uint8_t> back(chunk * 2);
                for (uint32_t i = 0; i < chunk; ++i) { back[i * 2] = uint8_t(mapped[i]); back[i * 2 + 1] = uint8_t(mapped[i] >> 8); }
                g.mem.write_bytes(text + done * 2, back.data(), chunk * 2);
                done += chunk;
            }
            return count;
        });
        // A value below 0x10000 is one character, mapped and returned; anything else is a string converted in place
        add_route(g, "user32.dll", upper ? "CharUpperW" : "CharLowerW", Conv::Stdcall, 1, [upper](Guest& g, Cpu& c) -> uint32_t {
            const uint32_t p = c.arg(0);
            if (p <= 0xffffu) return upper ? map_upper(uint16_t(p)) : map_lower(uint16_t(p));
            std::u16string text;
            if (!read_wide(g, p, text, kStringLimit)) { g.set_last_error(kNoAccess); return p; }
            if (!put_wide(g, p, map_case_text(g, c, upper, text))) { g.set_last_error(kNoAccess); return p; }
            return p;
        });
    }
    // CharNextExA steps one character in the given ANSI code page: a double-byte lead byte takes its trail byte with it
    add_route(g, "user32.dll", "CharNextExA", Conv::Stdcall, 3, [](Guest& g, Cpu& c) -> uint32_t {
        const uint32_t page = c.arg(0) & 0xffffu, p = c.arg(1);
        if (!p) return 0;
        if (!readable(g, p, 1)) { g.set_last_error(kNoAccess); return 0; }
        const uint8_t first = g.mem.r8(p);
        if (!first) return p;
        const bool lead = page == 932 ? ((first >= 0x81 && first <= 0x9F) || (first >= 0xE0 && first <= 0xFC))
            : (page == 936 || page == 949 || page == 950) ? (first >= 0x81 && first <= 0xFE) : false;
        if (lead && readable(g, p + 1, 1) && g.mem.r8(p + 1)) return p + 2;
        return p + 1;
    });
    add_route(g, "user32.dll", "CopyRect", Conv::Stdcall, 2, [](Guest& g, Cpu& c) -> uint32_t {
        if (!c.arg(0) || !c.arg(1)) { g.set_last_error(kInvalidParameter); return 0; }
        if (!writable(g, c.arg(0), 16) || !readable(g, c.arg(1), 16)) { g.set_last_error(kNoAccess); return 0; }
        const std::vector<uint8_t> rect = g.mem.read_bytes(c.arg(1), 16);
        g.mem.write_bytes(c.arg(0), rect.data(), 16);
        return 1;
    });
    add_route(g, "user32.dll", "EqualRect", Conv::Stdcall, 2, [](Guest& g, Cpu& c) -> uint32_t {
        if (!c.arg(0) || !c.arg(1)) { g.set_last_error(kInvalidParameter); return 0; }
        if (!readable(g, c.arg(0), 16) || !readable(g, c.arg(1), 16)) { g.set_last_error(kNoAccess); return 0; }
        return g.mem.read_bytes(c.arg(0), 16) == g.mem.read_bytes(c.arg(1), 16) ? 1u : 0u;
    });
    add_route(g, "user32.dll", "SetRectEmpty", Conv::Stdcall, 1, [](Guest& g, Cpu& c) -> uint32_t {
        if (!c.arg(0)) { g.set_last_error(kInvalidParameter); return 0; }
        if (!writable(g, c.arg(0), 16)) { g.set_last_error(kNoAccess); return 0; }
        const uint8_t zero[16] = {};
        g.mem.write_bytes(c.arg(0), zero, 16);
        return 1;
    });
    // The message number is the same FNV hash RegisterWindowMessageA derives, over the name's units as bytes (a unit above
    // 0xFF contributes its low then high byte), so the A and W forms agree for any name the A form can spell
    add_route(g, "user32.dll", "RegisterWindowMessageW", Conv::Stdcall, 1, [](Guest& g, Cpu& c) -> uint32_t {
        std::u16string name; bool terminated = false;
        if (!c.arg(0)) { g.set_last_error(kInvalidParameter); return 0; }
        if (!scan_wide(g, c.arg(0), 256, name, terminated)) { g.set_last_error(kNoAccess); return 0; }
        if (name.empty() || !terminated || name.size() > 255) { g.set_last_error(kInvalidParameter); return 0; }
        uint32_t hash = 2166136261u;
        for (char16_t ch : name) {
            hash = (hash ^ uint8_t(ch)) * 16777619u;
            if (ch > 0xff) hash = (hash ^ uint8_t(ch >> 8)) * 16777619u;
        }
        return 0xc000u + (hash & 0x3fffu);
    });
}

inline uintptr_t native_window(Guest& g, uint32_t token) {
    auto it = g.host.window_handles.find(token);
    return token && it != g.host.window_handles.end() ? it->second : 0;
}
inline uint32_t guest_window(Guest& g, uintptr_t native) {
    if (!native) return 0;
    for (const auto& kv : g.host.window_handles) if (kv.second == native) return kv.first;
    return 0;
}
// A window operation the host window layer serves; `supported` is false when no layer answers
inline Host::WindowCall window_op(Guest& g, const char* name, std::initializer_list<uintptr_t> args, const std::vector<uint8_t>& input = {}) {
    Host::WindowCall q{}; q.name = name;
    size_t i = 0;
    for (uintptr_t a : args) if (i < 8) q.args[i++] = a;
    q.input = input;
    if (g.host.window_call) g.host.window_call(q);
    return q;
}
// The guest's own top-level windows, newest first; the host keeps no z-order, so creation order stands in for it
inline std::vector<uint32_t> top_level_windows(Guest& g) {
    std::vector<uint32_t> out;
    for (const auto& kv : g.host.window_handles) {
        auto meta = g.host.window_meta.find(kv.first);
        if (meta == g.host.window_meta.end() || !meta->second.child) out.push_back(kv.first);
    }
    std::sort(out.rbegin(), out.rend());
    return out;
}
inline bool find_menu_item(Guest& g, uint32_t menu, uint32_t id, bool by_position, uint32_t& owner, size_t& index, int depth = 0) {
    auto it = g.menus.find(menu);
    if (it == g.menus.end() || depth > 32) return false;
    const auto& items = it->second.items;
    if (by_position) { if (id >= items.size()) return false; owner = menu; index = id; return true; }
    for (size_t i = 0; i < items.size(); ++i) {
        const auto& item = items[i];
        if (item.type & 0x10u) {  // MF_POPUP: the id of a popup item is its submenu handle
            if (item.submenu == id) { owner = menu; index = i; return true; }
            if (item.submenu && find_menu_item(g, item.submenu, id, false, owner, index, depth + 1)) return true;
        } else if (item.id == id && (!(item.type & 0x800u) || id)) { owner = menu; index = i; return true; }
    }
    return false;
}
constexpr uint32_t rgb(uint32_t r, uint32_t green, uint32_t b) { return r | green << 8 | b << 16; }

inline void register_user32_windows(Guest& g) {
    // Repainting belongs to the host window layer; without one the request is not served
    add_route(g, "user32.dll", "InvalidateRect", Conv::Stdcall, 3, [](Guest& g, Cpu& c) -> uint32_t {
        const uint32_t token = c.arg(0), rect = c.arg(1);
        if (!token && rect) { g.set_last_error(kInvalidParameter); return 0; }
        if (rect && !readable(g, rect, 16)) { g.set_last_error(kNoAccess); return 0; }
        const std::vector<uint8_t> input = rect ? g.mem.read_bytes(rect, 16) : std::vector<uint8_t>();
        std::vector<uint32_t> targets;
        if (token) {
            if (!native_window(g, token)) { g.set_last_error(kInvalidWindow); return 0; }
            targets.push_back(token);
        } else {
            const uint32_t thread = current_thread(c);  // a NULL window is every window of the calling thread
            for (const auto& kv : g.host.window_threads) if (kv.second == thread && native_window(g, kv.first)) targets.push_back(kv.first);
        }
        for (uint32_t target : targets) {
            auto q = window_op(g, "InvalidateRect", {native_window(g, target), c.arg(2) ? 1u : 0u}, input);
            if (!q.supported) { g.set_last_error(kNotImplemented); return 0; }
            if (!q.result) { g.set_last_error(q.last_error ? q.last_error : kInvalidWindow); return 0; }
        }
        return 1;
    });
    // GW_OWNER is answered from the windows the guest created; the sibling and child commands depend on a z-order the host
    // keeps, so they go to the host window layer
    add_route(g, "user32.dll", "GetWindow", Conv::Stdcall, 2, [](Guest& g, Cpu& c) -> uint32_t {
        const uint32_t token = c.arg(0), command = c.arg(1);
        if (command > 6) { g.set_last_error(kInvalidParameter); return 0; }
        if (!native_window(g, token)) { g.set_last_error(kInvalidWindow); return 0; }
        if (command == 4) {
            auto meta = g.host.window_meta.find(token);
            return meta != g.host.window_meta.end() && native_window(g, meta->second.owner) ? meta->second.owner : 0u;
        }
        auto q = window_op(g, "GetWindow", {native_window(g, token), command});
        if (!q.supported) { g.set_last_error(kNotImplemented); return 0; }
        return guest_window(g, q.result);
    });
    // A NULL parent asks for the top window of the desktop; the guest sees only its own windows
    add_route(g, "user32.dll", "GetTopWindow", Conv::Stdcall, 1, [](Guest& g, Cpu& c) -> uint32_t {
        if (!c.arg(0)) { const auto windows = top_level_windows(g); return windows.empty() ? 0u : windows.front(); }
        if (!native_window(g, c.arg(0))) { g.set_last_error(kInvalidWindow); return 0; }
        auto q = window_op(g, "GetWindow", {native_window(g, c.arg(0)), 5});  // GW_CHILD
        if (!q.supported) { g.set_last_error(kNotImplemented); return 0; }
        return guest_window(g, q.result);
    });
    // Enumerates the guest's own top-level windows; a callback that returns zero stops it and is the result, as Windows has it
    add_route(g, "user32.dll", "EnumWindows", Conv::Stdcall, 2, [](Guest& g, Cpu& c) -> uint32_t {
        const uint32_t callback = c.arg(0), param = c.arg(1);
        if (!callback) { g.set_last_error(kInvalidParameter); return 0; }
        for (uint32_t token : top_level_windows(g)) {
            if (!native_window(g, token)) continue;  // destroyed by an earlier callback
            if (!c.call(callback, {token, param})) return 0;
        }
        return 1;
    });
    // PostThreadMessageW carries no string payload, so it is PostThreadMessageA's queue and checks
    add_route(g, "user32.dll", "PostThreadMessageW", Conv::Stdcall, 4, [](Guest& g, Cpu& c) -> uint32_t {
        return call_route(g, c, "user32.dll", "PostThreadMessageA", {c.arg(0), c.arg(1), c.arg(2), c.arg(3)});
    });
    // The registry keeps a class's name and window procedure but not the rest of its WNDCLASS, so a registered class cannot
    // be described and an unregistered one does not exist
    add_route(g, "user32.dll", "GetClassInfoW", Conv::Stdcall, 3, [](Guest& g, Cpu& c) -> uint32_t {
        const uint32_t name_arg = c.arg(1), out = c.arg(2);
        if (!name_arg || !out) { g.set_last_error(kInvalidParameter); return 0; }
        if (!writable(g, out, 40)) { g.set_last_error(kNoAccess); return 0; }
        std::u16string name;
        if (name_arg <= 0xffffu) {
            auto atom = g.host.window_class_atoms.find(name_arg);
            if (atom != g.host.window_class_atoms.end()) name = atom->second;
        } else if (!read_wide(g, name_arg, name, 256)) { g.set_last_error(kNoAccess); return 0; }
        auto fold = [](std::u16string text) { for (auto& ch : text) ch = char16_t(map_lower(uint16_t(ch))); return text; };
        const std::u16string folded = fold(name);  // class names are case-insensitive
        bool known = false;
        for (const auto& kv : g.host.window_class_procs) if (fold(kv.first) == folded) known = true;
        for (const auto& kv : g.host.window_class_atoms) if (fold(kv.second) == folded) known = true;
        if (folded.empty()) known = false;
        for (const char16_t* system : {u"button", u"combobox", u"edit", u"listbox", u"mdiclient", u"scrollbar", u"static", u"#32770", u"#32768"})
            if (folded == system) known = true;
        g.set_last_error(known ? kNotSupported : 1411u);  // ERROR_CLASS_DOES_NOT_EXIST
        return 0;
    });
    // The window procedure and atom come from the class registry; the other class words come from the host window layer
    add_route(g, "user32.dll", "GetClassLongW", Conv::Stdcall, 2, [](Guest& g, Cpu& c) -> uint32_t {
        const uint32_t token = c.arg(0);
        const int32_t index = int32_t(c.arg(1));
        if (!native_window(g, token)) { g.set_last_error(kInvalidWindow); return 0; }
        auto meta = g.host.window_meta.find(token);
        if (meta != g.host.window_meta.end()) {
            if (index == -24) { auto proc = g.host.window_class_procs.find(meta->second.class_name); if (proc != g.host.window_class_procs.end()) return proc->second; }
            if (index == -32) for (const auto& kv : g.host.window_class_atoms) if (kv.second == meta->second.class_name) return kv.first;
        }
        const bool named = index == -8 || index == -10 || index == -12 || index == -14 || index == -16 || index == -18 || index == -20 ||
            index == -24 || index == -26 || index == -32 || index == -34;
        if (index < 0 && !named) { g.set_last_error(1413); return 0; }  // ERROR_INVALID_INDEX
        const bool host_word = index >= 0 || index == -18 || index == -20 || index == -26 || index == -32;
        if (!host_word) { g.set_last_error(kNotImplemented); return 0; }
        auto q = window_op(g, "GetClassLongW", {native_window(g, token), uintptr_t(int32_t(index))});
        if (!q.supported) { g.set_last_error(kNotImplemented); return 0; }
        if (!q.result && q.last_error) g.set_last_error(q.last_error);
        return uint32_t(q.result);
    });
    // The system palette of this surface is the Windows 10 light theme: there is no host theme query behind it
    add_route(g, "user32.dll", "GetSysColor", Conv::Stdcall, 1, [](Guest& g, Cpu& c) -> uint32_t {
        static const uint32_t palette[31] = {
            rgb(200, 200, 200), rgb(0, 0, 0), rgb(153, 180, 209), rgb(191, 205, 219), rgb(240, 240, 240), rgb(255, 255, 255), rgb(100, 100, 100),
            rgb(0, 0, 0), rgb(0, 0, 0), rgb(0, 0, 0), rgb(180, 180, 180), rgb(244, 247, 252), rgb(171, 171, 171), rgb(0, 120, 215),
            rgb(255, 255, 255), rgb(240, 240, 240), rgb(160, 160, 160), rgb(109, 109, 109), rgb(0, 0, 0), rgb(0, 0, 0), rgb(255, 255, 255),
            rgb(105, 105, 105), rgb(227, 227, 227), rgb(0, 0, 0), rgb(255, 255, 225), 0, rgb(0, 102, 204), rgb(185, 209, 234),
            rgb(215, 228, 242), rgb(51, 153, 255), rgb(240, 240, 240)};
        const uint32_t index = c.arg(0);
        if (index > 30 || index == 25) { g.set_last_error(kInvalidParameter); return 0; }
        return palette[index];
    });
    // Posted messages are the one queue state the guest layer tracks. QS_POSTMESSAGE reports messages PeekMessage has not
    // yet reported and QS_ALLPOSTMESSAGE any queued message; the high word is the part new since the last call
    add_route(g, "user32.dll", "GetQueueStatus", Conv::Stdcall, 1, [](Guest& g, Cpu& c) -> uint32_t {
        const uint32_t flags = c.arg(0);
        if (flags & ~0x1dffu) { g.set_last_error(1004); return 0; }  // ERROR_INVALID_FLAGS
        auto queue = g.host.thread_messages.find(current_thread(c));
        uint32_t current = 0, changed = 0;
        if (queue != g.host.thread_messages.end()) {
            for (auto& m : queue->second) {
                if (flags & 0x100u) current |= 0x100u;
                if (!m.seen) { if (flags & 0x8u) current |= 0x8u; if (flags & 0x100u) changed |= 0x100u; if (flags & 0x8u) changed |= 0x8u; }
                if (flags & 0x108u) m.seen = true;
            }
        }
        return (changed << 16) | current;
    });
    add_route(g, "user32.dll", "SetActiveWindow", Conv::Stdcall, 1, [](Guest& g, Cpu& c) -> uint32_t {
        if (!native_window(g, c.arg(0))) { g.set_last_error(kInvalidWindow); return 0; }
        auto q = window_op(g, "SetActiveWindow", {native_window(g, c.arg(0))});
        if (!q.supported) { g.set_last_error(kNotImplemented); return 0; }
        return guest_window(g, q.result);
    });
    // The window system menu belongs to the native window, which the guest cannot reach
    add_route(g, "user32.dll", "GetSystemMenu", Conv::Stdcall, 2, [](Guest& g, Cpu& c) -> uint32_t {
        g.set_last_error(native_window(g, c.arg(0)) ? kNotSupported : kInvalidWindow);
        return 0;
    });
    // Menus the guest loaded are real here, so the state change is real; the previous state is MF_GRAYED and MF_DISABLED
    add_route(g, "user32.dll", "EnableMenuItem", Conv::Stdcall, 3, [](Guest& g, Cpu& c) -> uint32_t {
        if (!g.menus.count(c.arg(0))) { g.set_last_error(1401); return 0xffffffffu; }  // ERROR_INVALID_MENU_HANDLE
        uint32_t owner = 0; size_t index = 0;
        if (!find_menu_item(g, c.arg(0), c.arg(1), (c.arg(2) & 0x400u) != 0, owner, index)) { g.set_last_error(1456); return 0xffffffffu; }  // ERROR_MENU_ITEM_NOT_FOUND
        auto& item = g.menus.at(owner).items[index];
        const uint32_t previous = item.state & 3u;
        item.state = (item.state & ~3u) | (c.arg(2) & 3u);
        return previous;
    });
    // No icon is ever drawn: the guest has no bitmap behind an icon handle
    add_route(g, "user32.dll", "DrawIconEx", Conv::Stdcall, 9, [](Guest& g, Cpu& c) -> uint32_t {
        if (c.arg(8) & ~0x1fu) { g.set_last_error(kInvalidParameter); return 0; }
        if (!c.arg(3)) { g.set_last_error(1402); return 0; }  // ERROR_INVALID_CURSOR_HANDLE
        if (!c.arg(0)) { g.set_last_error(kInvalidHandle); return 0; }
        g.set_last_error(kNotSupported);
        return 0;
    });
    // Only a WH_GETMESSAGE hook on the calling thread runs (GetMessage/PeekMessage call it, hMod is ignored as for any
    // current-thread hook). Global hooks, other threads and every other hook kind run in a native loop the guest cannot enter.
    add_route(g, "user32.dll", "SetWindowsHookExW", Conv::Stdcall, 4, [](Guest& g, Cpu& c) -> uint32_t {
        const int32_t kind = int32_t(c.arg(0));
        if (kind < -1 || kind > 14) { g.set_last_error(1426); return 0; }  // ERROR_INVALID_HOOK_FILTER
        if (!c.arg(1)) { g.set_last_error(1427); return 0; }  // ERROR_INVALID_FILTER_PROC
        if (kind != 3) { g.set_last_error(kNotSupported); return 0; }
        uint32_t error = 0;
        const uint32_t hook = g.host.set_msg_hook(c, c.arg(1), c.arg(3), kNotSupported, error);
        if (!hook) g.set_last_error(error);
        return hook;
    });
    add_route(g, "user32.dll", "UnhookWindowsHookEx", Conv::Stdcall, 1, [](Guest& g, Cpu& c) -> uint32_t {
        if (g.host.remove_msg_hook(c.arg(0))) return 1;
        g.set_last_error(1404);  // ERROR_INVALID_HOOK_HANDLE
        return 0;
    });
}

inline void register_dbghelp(Guest& g) {
    // Walks the DOS header to the NT headers and returns them only for a PE32 image whose headers lie in readable memory
    add_route(g, "dbghelp.dll", "ImageNtHeader", Conv::Stdcall, 1, [](Guest& g, Cpu& c) -> uint32_t {
        const uint32_t base = c.arg(0);
        if (!base || !readable(g, base, 0x40) || g.mem.r(base, 2) != 0x5a4du) return 0;
        const uint32_t offset = g.mem.r32(base + 0x3c);
        if (offset >= 0x10000000u) return 0;
        const uint64_t nt = uint64_t(base) + offset;
        if (nt + 24 > 0x100000000ull || !g.mem.range_accessible(uint32_t(nt), 24, PROT_R)) return 0;
        if (g.mem.r32(uint32_t(nt)) != 0x00004550u) return 0;
        const uint32_t optional_size = g.mem.r(uint32_t(nt) + 20, 2);
        if (optional_size < 2 || !readable(g, uint32_t(nt), 24 + uint64_t(optional_size))) return 0;
        if (g.mem.r(uint32_t(nt) + 24, 2) != 0x10bu) return 0;
        return uint32_t(nt);
    });
    add_route(g, "dbghelp.dll", "MiniDumpWriteDump", Conv::Stdcall, 7, [](Guest& g, Cpu&) -> uint32_t {
        g.set_last_error(kNotSupported);  // the guest cannot read a process image back out of the host
        return 0;
    });
}

inline void register_comdlg32(Guest& g) {
    // Returns 0 with the file part in `title`, -1 for a name with no file part, or the buffer size needed in characters
    add_route(g, "comdlg32.dll", "GetFileTitleW", Conv::Stdcall, 3, [](Guest& g, Cpu& c) -> uint32_t {
        const uint32_t capacity = c.arg(2) & 0xffffu;
        std::u16string name;
        if (!c.arg(0) || !read_wide(g, c.arg(0), name, 32768) || name.empty()) return 0xffffffffu;
        if (name.find_first_of(u"*[]") != std::u16string::npos) return 0xffffffffu;
        if (name.back() == u'\\' || name.back() == u'/' || name.back() == u':') return 0xffffffffu;
        const size_t separator = name.find_last_of(u"\\/:");
        const std::u16string file = separator == std::u16string::npos ? name : name.substr(separator + 1);
        const uint32_t needed = uint32_t(file.size() + 1);
        if (capacity < needed) return needed;
        if (!c.arg(1) || !put_wide(g, c.arg(1), file)) return 0xffffffffu;
        return 0;
    });
    // No dialog can be shown, so the request ends as a cancelled one: FALSE, ERROR_CANCELLED, and the OPENFILENAME is only
    // read for its size and never written
    for (const char* name : {"GetOpenFileNameA", "GetOpenFileNameW", "GetSaveFileNameA", "GetSaveFileNameW"})
        add_route(g, "comdlg32.dll", name, Conv::Stdcall, 1, [](Guest& g, Cpu& c) -> uint32_t {
            const uint32_t p = c.arg(0);
            if (!p) { g.set_last_error(kInvalidParameter); return 0; }
            if (!readable(g, p, 4)) { g.set_last_error(kNoAccess); return 0; }
            const uint32_t size = g.mem.r32(p);
            if (size != 76 && size != 88) { g.set_last_error(kInvalidParameter); return 0; }  // OPENFILENAME_NT4 and OPENFILENAME
            if (!readable(g, p, size)) { g.set_last_error(kNoAccess); return 0; }
            g.set_last_error(1223);  // ERROR_CANCELLED
            return 0;
        });
}

}  // namespace owned_win32

inline void register_owned_win32(Guest& g) {
    owned_win32::register_kernel32(g);
    owned_win32::register_user32(g);
    owned_win32::register_user32_windows(g);
    owned_win32::register_dbghelp(g);
    owned_win32::register_comdlg32(g);
}

}  // namespace x86
