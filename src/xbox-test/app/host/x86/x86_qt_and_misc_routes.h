// SPDX-License-Identifier: GPL-3.0-or-later
// PE32 routes a Qt5 title imports beyond the core surface: D3D compile/reflect, LDAP, WinINet,
// a few CRT, OLE Automation, shell path, OpenMP, COM and media entry points.
// Network, printing, media and compiler services are not modeled: those routes clear their out
// parameters and report a real error. Call register_qt_and_misc_routes after Guest::register_all.
#pragma once
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <utility>
#include <vector>
#include "x86_guest.h"

namespace x86 {
namespace qtmisc {

constexpr uint32_t kOk = 0u, kNotImpl = 0x80004001u, kPointer = 0x80004003u, kInvalidArg = 0x80070057u;
constexpr uint32_t kTypeMismatch = 0x80020005u, kOverflow = 0x8002000Au;
constexpr uint32_t kErrInvalidHandle = 6u, kErrNotSupported = 50u, kErrInvalidParameter = 87u, kErrInsufficientBuffer = 122u;
constexpr uint32_t kErrInvalidPrinterName = 1801u;
constexpr uint32_t kInetInvalidUrl = 12005u, kInetBadScheme = 12006u, kInetInvalidOption = 12009u;
constexpr uint32_t kInetWrongHandleType = 12018u, kInetCannotConnect = 12029u;
constexpr uint32_t kLdapServerDown = 0x51u, kLdapParamError = 0x59u;
constexpr uint32_t kMaxAlloc = 0x04000000u;

struct Jump { uint32_t esp, eip; size_t depth; };          // one _setjmp3 capture

struct State {
    std::map<uint32_t, Jump> jumps;                            // jmp_buf address -> capture
    std::set<uint32_t> ldap;                                   // live LDAP structures (guest heap)
    std::map<uint32_t, uint32_t> ldap_errors;                  // code -> guest string
    std::map<uint32_t, uint32_t> inet;                         // HINTERNET -> status callback
    uint32_t inet_serial = 0;
    std::map<uint32_t, uint32_t> aligned;                      // aligned pointer -> heap block
    std::set<uint32_t> closed_fds;
    std::map<const ThunkTable*, uint32_t> memory_resources;    // thunk table -> guest object
};

// The State of one register_qt_and_misc_routes call, by Guest, so another route table can record a setjmp capture in
// the same jumps map that _setjmp3 and longjmp use. The entry expires with the routes that own the State.
inline std::map<const Guest*, std::weak_ptr<State>>& shared_states() {
    static std::map<const Guest*, std::weak_ptr<State>> states;
    return states;
}
inline std::mutex& shared_states_mutex() {
    static std::mutex m;
    return m;
}
// Records a capture exactly as _setjmp3 does: the call-time esp, the return address and the live call depth. It does
// nothing when the guest has no registered qt routes (longjmp then relies on its stack floor check alone).
inline void record_jump(const Guest& g, uint32_t buf, uint32_t esp, uint32_t eip, size_t depth) {
    std::shared_ptr<State> state;
    {
        std::lock_guard<std::mutex> lock(shared_states_mutex());
        const auto it = shared_states().find(&g);
        if (it != shared_states().end()) state = it->second.lock();
    }
    if (state) state->jumps[buf] = Jump{esp, eip, depth};
}

inline int hex_digit(char16_t c) {
    if (c >= u'0' && c <= u'9') return c - u'0';
    if (c >= u'a' && c <= u'f') return c - u'a' + 10;
    if (c >= u'A' && c <= u'F') return c - u'A' + 10;
    return -1;
}

// %XX -> one code unit, or with utf8 a run of %XX bytes -> UTF-16. Malformed escapes stay as text.
inline std::u16string unescape(const std::u16string& s, bool utf8, bool keep_extra) {
    std::u16string out;
    std::string bytes;
    auto flush = [&] { if (!bytes.empty()) { out += utf8_to_utf16(bytes); bytes.clear(); } };
    for (size_t i = 0; i < s.size(); ++i) {
        if (keep_extra && (s[i] == u'?' || s[i] == u'#')) { flush(); out += s.substr(i); return out; }
        const int hi = s[i] == u'%' && i + 2 < s.size() ? hex_digit(s[i + 1]) : -1;
        const int lo = hi >= 0 ? hex_digit(s[i + 2]) : -1;
        if (lo < 0) { flush(); out.push_back(s[i]); continue; }
        const unsigned v = unsigned(hi * 16 + lo);
        if (utf8) bytes.push_back(char(v)); else out.push_back(char16_t(v));
        i += 2;
    }
    flush();
    return out;
}

inline void put_units(Guest& g, uint32_t at, const std::u16string& s) {
    for (size_t i = 0; i < s.size(); ++i) g.mem.w(at + uint32_t(i * 2), s[i], 2);
    g.mem.w(at + uint32_t(s.size() * 2), 0, 2);
}

// Simple case fold for ordinal compares: ASCII, Latin-1, basic Greek and Cyrillic.
inline char16_t fold(char16_t c) {
    const bool upper = (c >= u'A' && c <= u'Z') || (c >= 0xC0 && c <= 0xDE && c != 0xD7) ||
                       (c >= 0x391 && c <= 0x3AB && c != 0x3A2) || (c >= 0x410 && c <= 0x42F);
    if (upper) return char16_t(c + 32);
    if (c >= 0x400 && c <= 0x40F) return char16_t(c + 80);
    return c;
}

// ---- URLs ----
inline std::u16string remove_dot_segments(const std::u16string& path) {
    std::vector<std::u16string> parts;
    bool trailing = false;
    for (size_t i = 1; i <= path.size();) {
        size_t end = path.find(u'/', i);
        if (end == std::u16string::npos) end = path.size();
        const std::u16string part = path.substr(i, end - i);
        trailing = end < path.size();
        if (part == u"..") { if (!parts.empty()) parts.pop_back(); trailing = true; }
        else if (part == u".") trailing = true;
        else parts.push_back(part);
        i = end + 1;
    }
    std::u16string out;
    for (const auto& part : parts) out += u"/" + part;
    if (trailing || out.empty()) out.push_back(u'/');
    return out;
}

inline std::u16string canonicalize(const std::u16string& in, uint32_t flags) {
    constexpr uint32_t no_encode = 0x20000000u, decode = 0x10000000u, no_meta = 0x08000000u, spaces_only = 0x04000000u;
    size_t a = 0, b = in.size();
    while (a < b && in[a] <= 0x20) ++a;
    while (b > a && in[b - 1] <= 0x20) --b;
    std::u16string url;
    for (size_t i = a; i < b; ++i) if (in[i] != u'\t' && in[i] != u'\r' && in[i] != u'\n') url.push_back(in[i]);
    if (flags & decode) url = unescape(url, false, false);
    size_t tail = url.find_first_of(u"?#");
    if (tail == std::u16string::npos) tail = url.size();
    std::u16string head = url.substr(0, tail), extra = url.substr(tail);
    const size_t colon = head.find(u':');
    if (colon != std::u16string::npos && colon > 1) {
        for (size_t i = 0; i < colon; ++i) head[i] = fold(head[i]);
        const std::u16string scheme = head.substr(0, colon);
        if (scheme == u"http" || scheme == u"https" || scheme == u"ftp") {
            for (auto& ch : head) if (ch == u'\\') ch = u'/';
            if (head.compare(colon, 3, u"://") == 0 && !(flags & no_meta)) {
                const size_t path = head.find(u'/', colon + 3);
                if (path == std::u16string::npos) head.push_back(u'/');
                else head = head.substr(0, path) + remove_dot_segments(head.substr(path));
            }
        }
    }
    url = head + extra;
    if (flags & no_encode) return url;
    std::u16string out;
    auto escape = [&](uint8_t byte) {
        const char* digits = "0123456789ABCDEF";
        out.push_back(u'%'); out.push_back(char16_t(digits[byte >> 4])); out.push_back(char16_t(digits[byte & 15]));
    };
    for (size_t i = 0; i < url.size(); ++i) {
        const char16_t c = url[i];
        const bool unsafe = c <= 0x20 || c >= 0x7F || std::u16string(u"<>\"{}|\\^`").find(c) != std::u16string::npos;
        if (!unsafe || ((flags & spaces_only) && c != u' ')) { out.push_back(c); continue; }
        uint32_t cp = c;
        if (c >= 0xD800 && c < 0xDC00 && i + 1 < url.size() && url[i + 1] >= 0xDC00 && url[i + 1] < 0xE000)
            cp = 0x10000u + ((uint32_t(c) - 0xD800u) << 10) + (uint32_t(url[++i]) - 0xDC00u);
        if (cp < 0x80) escape(uint8_t(cp));
        else if (cp < 0x800) { escape(uint8_t(0xC0 | (cp >> 6))); escape(uint8_t(0x80 | (cp & 63))); }
        else if (cp < 0x10000) { escape(uint8_t(0xE0 | (cp >> 12))); escape(uint8_t(0x80 | ((cp >> 6) & 63))); escape(uint8_t(0x80 | (cp & 63))); }
        else { escape(uint8_t(0xF0 | (cp >> 18))); escape(uint8_t(0x80 | ((cp >> 12) & 63))); escape(uint8_t(0x80 | ((cp >> 6) & 63))); escape(uint8_t(0x80 | (cp & 63))); }
    }
    return out;
}

inline uint32_t canonicalize_url(Guest& g, Cpu& c) {
    const uint32_t url = c.arg(0), out = c.arg(1), lenp = c.arg(2);
    if (!url || !out || !lenp) { g.set_last_error(kErrInvalidParameter); return 0; }
    const std::u16string result = canonicalize(g.wstr(url), c.arg(3));
    const uint32_t need = uint32_t(result.size() + 1);
    if (g.mem.r32(lenp) < need) { g.mem.w32(lenp, need); g.set_last_error(kErrInsufficientBuffer); return 0; }
    put_units(g, out, result);
    g.mem.w32(lenp, need - 1);
    return 1;
}

// URL_COMPONENTSW is 60 bytes on PE32; each string is a (pointer, length) pair.
inline uint32_t crack_url(Guest& g, Cpu& c) {
    const uint32_t urlp = c.arg(0), count = c.arg(1), flags = c.arg(2), uc = c.arg(3);
    auto fail = [&](uint32_t error) -> uint32_t { g.set_last_error(error); return 0; };
    if (!urlp || !uc || g.mem.r32(uc) != 60 || count > 0x10000u) return fail(kErrInvalidParameter);
    std::u16string url;
    for (uint32_t i = 0; count ? i < count : i < 0x10000u; ++i) {
        const char16_t ch = char16_t(g.mem.r(urlp + i * 2, 2));
        if (!ch) break;
        url.push_back(ch);
    }
    const size_t colon = url.find(u':');
    if (colon == std::u16string::npos || colon == 0 || url.find_first_of(u"/?#") < colon) return fail(kInetBadScheme);
    std::u16string scheme = url.substr(0, colon);
    for (auto& ch : scheme) ch = fold(ch);
    struct Known { const char16_t* name; int32_t id; uint16_t port; };
    const Known known[] = {{u"ftp", 1, 21}, {u"gopher", 2, 70}, {u"http", 3, 80}, {u"https", 4, 443}, {u"file", 5, 0},
                           {u"news", 6, 0}, {u"mailto", 7, 0}, {u"socks", 8, 0}, {u"javascript", 9, 0},
                           {u"vbscript", 10, 0}, {u"res", 11, 0}};
    int32_t id = -1; uint32_t port = 0;
    for (const Known& k : known) if (scheme == k.name) { id = k.id; port = k.port; }

    struct Part { size_t at = 0, len = 0; };
    Part part[6];  // scheme, host, user, password, path, extra
    part[0] = {0, colon};
    size_t pos = colon + 1;
    if (url.compare(pos, 2, u"//") == 0) {
        pos += 2;
        size_t end = url.find_first_of(u"/?#", pos);
        if (end == std::u16string::npos) end = url.size();
        size_t host = pos;
        const size_t at = url.substr(pos, end - pos).rfind(u'@');
        if (at != std::u16string::npos) {
            const size_t user_end = pos + at, sep = url.find(u':', pos);
            if (sep < user_end) { part[2] = {pos, sep - pos}; part[3] = {sep + 1, user_end - sep - 1}; }
            else part[2] = {pos, at};
            host = user_end + 1;
        }
        size_t host_end = end, port_at = std::u16string::npos;
        if (host < end && url[host] == u'[') {
            const size_t close = url.find(u']', host);
            if (close >= end) return fail(kInetInvalidUrl);
            ++host; host_end = close;
            if (close + 1 < end) { if (url[close + 1] != u':') return fail(kInetInvalidUrl); port_at = close + 2; }
        } else {
            const size_t sep = url.find(u':', host);
            if (sep < end) { host_end = sep; port_at = sep + 1; }
        }
        part[1] = {host, host_end - host};
        if (port_at != std::u16string::npos && port_at < end) {
            uint32_t value = 0;
            for (size_t i = port_at; i < end; ++i) {
                if (url[i] < u'0' || url[i] > u'9') return fail(kInetInvalidUrl);
                value = value * 10 + uint32_t(url[i] - u'0');
                if (value > 0xffffu) return fail(kInetInvalidUrl);
            }
            port = value;
        }
        pos = end;
    }
    size_t extra = url.find_first_of(u"?#", pos);
    // A caller that does not ask for the extra info gets it as part of the path.
    if (extra == std::u16string::npos || (!g.mem.r32(uc + 52) && !g.mem.r32(uc + 56))) extra = url.size();
    part[4] = {pos, extra - pos};
    part[5] = {extra, url.size() - extra};

    const uint32_t offsets[6] = {4, 16, 28, 36, 44, 52};
    const bool decode = (flags & 0x90000000u) != 0;  // ICU_DECODE | ICU_ESCAPE
    // Decoding needs caller buffers: reject before writing any of the six components.
    for (const uint32_t off : offsets)
        if (decode && !g.mem.r32(uc + off) && g.mem.r32(uc + off + 4)) return fail(kErrInvalidParameter);
    bool fits = true;
    for (int i = 0; i < 6; ++i) {
        const uint32_t ptr = g.mem.r32(uc + offsets[i]), cap = g.mem.r32(uc + offsets[i] + 4);
        if (!ptr) {
            if (!cap) continue;
            g.mem.w32(uc + offsets[i], part[i].len ? urlp + uint32_t(part[i].at * 2) : 0);
            g.mem.w32(uc + offsets[i] + 4, uint32_t(part[i].len));
            continue;
        }
        std::u16string value = url.substr(part[i].at, part[i].len);
        if (decode) value = unescape(value, false, false);
        if (cap <= value.size()) { g.mem.w32(uc + offsets[i] + 4, uint32_t(value.size() + 1)); fits = false; continue; }
        put_units(g, ptr, value);
        g.mem.w32(uc + offsets[i] + 4, uint32_t(value.size()));
    }
    g.mem.w32(uc + 12, uint32_t(id));
    g.mem.w(uc + 24, port, 2);
    return fits ? 1u : fail(kErrInsufficientBuffer);
}

// ---- CRT ----
inline uint32_t aligned_alloc(Guest& g, State& s, uint32_t size, uint32_t align) {
    if (!align || (align & (align - 1))) { g.mem.w32(g.errno_ptr, 22); return 0; }  // EINVAL
    if (size > kMaxAlloc || align > kMaxAlloc) { g.mem.w32(g.errno_ptr, 12); return 0; }  // ENOMEM
    const uint32_t block = g.heap.alloc(size + align);
    const uint32_t at = (block + align - 1) & ~(align - 1);
    s.aligned[at] = block;
    return at;
}

inline void aligned_free(Guest& g, State& s, uint32_t at) {
    auto it = s.aligned.find(at);
    if (it == s.aligned.end()) return;
    g.heap.release(it->second);
    s.aligned.erase(it);
}

// longjmp over the 32-bit _JUMP_BUFFER: Ebp Ebx Edi Esi Esp Eip Registration TryLevel Cookie.
// SEH termination handlers between the two frames are not run.
inline uint32_t long_jump(Guest& g, const State& s, Cpu& c) {
    const uint32_t buf = c.arg(0), value = c.arg(1) ? c.arg(1) : 1u, esp = c.mem.r32(buf + 16);
    const bool leaves_handler = c.in_seh_handler() && esp >= c.seh_frames.back().esp;
    const uint32_t floor = leaves_handler ? c.seh_frames.back().outer_call_esp
                                          : (c.call_entry_esps.empty() ? 0u : c.call_entry_esps.back());
    // A callback's entry ESP can sit above the target, so also compare host call depth. Copied or
    // stale buffers have no matching capture and rely on the ESP floor alone.
    const auto jump = s.jumps.find(buf);
    const size_t live = leaves_handler ? c.seh_frames.back().depth : c.call_entry_esps.size();
    const bool deeper = jump != s.jumps.end() && jump->second.esp == esp &&
                        jump->second.eip == c.mem.r32(buf + 20) && live > jump->second.depth;
    if (deeper || (floor && esp >= floor)) throw Fault(FaultKind::Unsupported, c.eip, buf, "longjmp: cannot unwind across a host callback frame");
    c.reg[EBP] = c.mem.r32(buf); c.reg[EBX] = c.mem.r32(buf + 4); c.reg[EDI] = c.mem.r32(buf + 8); c.reg[ESI] = c.mem.r32(buf + 12);
    if (c.fs_base) g.mem.w32(c.fs_base, c.mem.r32(buf + 24));
    c.reg[EAX] = value;
    c.resume_at(c.mem.r32(buf + 20), esp + 4);
    if (leaves_handler) throw Cpu::SehTransfer{};
    return value;
}

// ---- std::pmr::memory_resource for MSVC: vtable {dtor, allocate, deallocate, is_equal}, thiscall ----
inline uint32_t memory_resource(Guest& g, const std::shared_ptr<State>& s, Cpu& c) {
    auto found = s->memory_resources.find(&c.thunks);
    if (found != s->memory_resources.end()) return found->second;
    const size_t thunks = c.thunks.entries.size();
    const uint32_t object = g.heap.alloc(24), vtable = object + 8;  // vtable[-1] (RTTI) stays null
    g.mem.w32(object + 4, 0);
    auto method = [&](uint32_t slot, const char* name, unsigned argc, std::function<uint32_t(Cpu&)> fn) {
        g.mem.w32(vtable + slot * 4, c.thunks.add(Thunk{"msvcp140_1.dll", name, Conv::Stdcall, argc, std::move(fn)}));
    };
    Guest* gp = &g;
    try {
        method(0, "memory_resource::~memory_resource", 1, [](Cpu& x) -> uint32_t { return x.reg[ECX]; });
        method(1, "memory_resource::do_allocate", 2, [gp, s](Cpu& x) -> uint32_t { return aligned_alloc(*gp, *s, x.arg(0), x.arg(1)); });
        method(2, "memory_resource::do_deallocate", 3, [gp, s](Cpu& x) -> uint32_t { aligned_free(*gp, *s, x.arg(0)); return 0; });
        method(3, "memory_resource::do_is_equal", 1, [](Cpu& x) -> uint32_t { return x.arg(0) == x.reg[ECX] ? 1u : 0u; });
    } catch (...) {
        c.thunks.truncate(thunks);
        g.heap.release(object);
        throw;
    }
    g.mem.w32(object, vtable);
    s->memory_resources[&c.thunks] = object;
    return object;
}

// ---- OLE Automation ----
inline std::u16string bstr_text(Guest& g, uint32_t p) {
    std::u16string s;
    if (!p) return s;
    const uint32_t n = std::min(g.mem.r32(p - 4) / 2, 0x01000000u);
    for (uint32_t i = 0; i < n; ++i) s.push_back(char16_t(g.mem.r(p + i * 2, 2)));
    return s;
}

inline uint32_t new_bstr(Guest& g, const std::u16string& s) {
    const uint32_t base = g.heap.alloc(uint32_t(s.size() * 2 + 6));
    g.mem.w32(base, uint32_t(s.size() * 2));
    put_units(g, base + 4, s);
    return base + 4;
}

inline uint32_t bstr_compare(Guest& g, Cpu& c) {
    std::u16string a = bstr_text(g, c.arg(0)), b = bstr_text(g, c.arg(1));
    if (c.arg(3) & 1u) {  // NORM_IGNORECASE
        for (auto& ch : a) ch = fold(ch);
        for (auto& ch : b) ch = fold(ch);
    }
    const int r = a.compare(b);
    return r < 0 ? 0u : r == 0 ? 1u : 2u;  // VARCMP_LT, EQ, GT
}

// VT_EMPTY, NULL, I2, I4, R4, R8, BSTR, BOOL, UI2, UI4. Anything else is a type mismatch.
// `shift` is 1 for VariantChangeTypeEx, whose lcid sits at argument 2 and moves flags and vt up one slot.
inline uint32_t change_type(Guest& g, Cpu& c, uint32_t shift = 0) {
    const uint32_t dst = c.arg(0), src = c.arg(1), flags = c.arg(2 + shift), to = c.arg(3 + shift) & 0xffffu;
    if (!dst || !src) return kInvalidArg;
    const uint32_t from = g.mem.r(src, 2);
    auto known = [](uint32_t vt) { return vt <= 5 || vt == 8 || vt == 11 || vt == 18 || vt == 19; };
    if (!known(from) || !known(to)) return kTypeMismatch;
    const uint64_t raw = g.mem.r64(src + 8);
    if (from == to && dst == src) return kOk;
    if ((from == 1 && to != 1) || (to == 1 && from != 1 && from != 0)) return kTypeMismatch;
    uint64_t out = 0;
    if (from == to) out = from == 8 && uint32_t(raw) ? new_bstr(g, bstr_text(g, uint32_t(raw))) : raw;
    else if (to != 0 && to != 1) {
        double v = 0;
        float f = 0;
        std::u16string text;
        const uint32_t low = uint32_t(raw);
        switch (from) {
            case 2: v = int16_t(uint16_t(low)); break;
            case 3: v = int32_t(low); break;
            case 4: std::memcpy(&f, &low, 4); v = double(f); break;
            case 5: std::memcpy(&v, &raw, 8); break;
            case 8: text = bstr_text(g, low); break;
            case 11: v = int16_t(uint16_t(low)) ? -1 : 0; break;
            case 18: v = uint16_t(low); break;
            case 19: v = low; break;
            default: break;  // VT_EMPTY is zero or ""
        }
        if (from == 8 && to != 8) {
            std::string narrow;
            for (char16_t ch : text) narrow.push_back(ch < 0x80 ? char(ch) : '?');
            const size_t a = narrow.find_first_not_of(" \t"), b = narrow.find_last_not_of(" \t");
            narrow = a == std::string::npos ? std::string() : narrow.substr(a, b - a + 1);
            std::string lower = narrow;
            for (auto& ch : lower) ch = char(std::tolower((unsigned char)ch));
            if (to == 11 && (lower == "true" || lower == "false")) v = lower == "true" ? -1 : 0;
            else {
                char* end = nullptr;
                if (narrow.empty() || narrow.find_first_not_of("0123456789+-.eE") != std::string::npos) return kTypeMismatch;
                v = std::strtod(narrow.c_str(), &end);
                if (*end) return kTypeMismatch;
                if (!std::isfinite(v)) return kOverflow;
            }
        }
        auto integer = [&](double lo, double hi) -> bool {
            const double r = std::nearbyint(v);
            if (!(r >= lo && r <= hi)) return false;
            out = uint64_t(int64_t(r));
            return true;
        };
        switch (to) {
            case 2: if (!integer(-32768, 32767)) return kOverflow; out &= 0xffffu; break;
            case 3: if (!integer(-2147483648.0, 2147483647.0)) return kOverflow; out &= 0xffffffffu; break;
            case 4: {
                if (std::isfinite(v) && std::fabs(v) > 3.402823466e38) return kOverflow;
                const float narrowed = float(v);
                uint32_t bits = 0;
                std::memcpy(&bits, &narrowed, 4);
                out = bits;
                break;
            }
            case 5: std::memcpy(&out, &v, 8); break;
            case 11: out = v != 0 ? 0xffffu : 0u; break;
            // VARIANT_TRUE converts to an all-ones unsigned value.
            case 18: if (from == 11) out = uint64_t(int64_t(v)) & 0xffffu; else if (!integer(0, 65535)) return kOverflow; break;
            case 19: if (from == 11) out = uint64_t(int64_t(v)) & 0xffffffffu; else if (!integer(0, 4294967295.0)) return kOverflow; break;
            case 8: {
                char buf[40] = "";
                if (from == 11 && (flags & 2u)) std::snprintf(buf, sizeof buf, "%s", v != 0 ? "True" : "False");  // VARIANT_ALPHABOOL
                else if (from != 0) std::snprintf(buf, sizeof buf, from == 4 ? "%.7G" : from == 5 ? "%.15G" : "%.10G", v);
                out = new_bstr(g, utf8_to_utf16(buf));
                break;
            }
            default: break;
        }
    }
    if (g.mem.r(dst, 2) == 8) {
        const uint32_t old = g.mem.r32(dst + 8);
        if (old >= 4 && g.heap.size_of(old - 4)) g.heap.release(old - 4);
    }
    for (uint32_t i = 0; i < 16; i += 4) g.mem.w32(dst + i, 0);
    g.mem.w(dst, to, 2);
    g.mem.w64(dst + 8, out);
    return kOk;
}

// ---- shell paths ----
inline uint32_t strip_to_root(Guest& g, uint32_t p) {
    if (!p) return 0;
    const std::u16string path = g.wstr(p);
    size_t keep = 0;
    if (path.size() >= 2 && path[1] == u':') keep = path.size() > 2 && path[2] == u'\\' ? 3 : 2;
    else if (path.compare(0, 2, u"\\\\") == 0) {
        const size_t server = path.find(u'\\', 2);
        const size_t share = server == std::u16string::npos ? server : path.find(u'\\', server + 1);
        keep = share == std::u16string::npos ? path.size() : share;
    } else if (!path.empty() && path[0] == u'\\') keep = 1;
    g.mem.w(p + uint32_t(keep * 2), 0, 2);
    return keep ? 1u : 0u;
}

inline uint32_t url_unescape(Guest& g, Cpu& c) {
    const uint32_t url = c.arg(0), out = c.arg(1), lenp = c.arg(2), flags = c.arg(3);
    const bool in_place = (flags & 0x00100000u) != 0;
    if (!url || (!in_place && (!out || !lenp))) return kInvalidArg;
    const std::u16string result = unescape(g.wstr(url), (flags & 0x00040000u) != 0, (flags & 0x02000000u) != 0);
    if (in_place) { put_units(g, url, result); return kOk; }
    if (g.mem.r32(lenp) <= result.size()) { g.mem.w32(lenp, uint32_t(result.size() + 1)); return kPointer; }
    put_units(g, out, result);
    g.mem.w32(lenp, uint32_t(result.size()));
    return kOk;
}

}  // namespace qtmisc

inline void register_qt_and_misc_routes(Guest& g) {
    using namespace qtmisc;
    auto s = std::make_shared<State>();
    {
        std::lock_guard<std::mutex> lock(shared_states_mutex());
        for (auto it = shared_states().begin(); it != shared_states().end();) it = it->second.expired() ? shared_states().erase(it) : std::next(it);
        shared_states()[&g] = s;
    }
    Guest* gp = &g;
    Registry& r = g.reg;
    auto std_call = [&r](const char* dll, const char* name, unsigned argc, std::function<uint32_t(Cpu&)> fn) {
        r.add(dll, name, Conv::Stdcall, argc, std::move(fn));
    };
    auto c_call = [&r](const char* dll, const char* name, unsigned argc, std::function<uint32_t(Cpu&)> fn) {
        r.add(dll, name, Conv::Cdecl, argc, std::move(fn));
    };
    auto zero = [](Cpu&) -> uint32_t { return 0; };
    // Clears the out pointer in argument `index` and answers `result`.
    auto refuse = [](unsigned index, uint32_t result) {
        return [index, result](Cpu& c) -> uint32_t {
            if (!c.arg(index)) return kPointer;
            c.mem.w32(c.arg(index), 0);
            return result;
        };
    };
    // Sets the thread's last error and answers `result`.
    auto error = [gp](uint32_t code, uint32_t result) {
        return [gp, code, result](Cpu&) -> uint32_t { gp->set_last_error(code); return result; };
    };

    // ---- shader compile and reflection ----
    std_call("d3dx11_43.dll", "D3DX11CompileFromMemory", 13, [](Cpu& c) -> uint32_t {
        for (unsigned i = 10; i < 13; ++i) if (c.arg(i)) c.mem.w32(c.arg(i), 0);
        return c.arg(0) && c.arg(1) && c.arg(10) ? kNotImpl : kInvalidArg;
    });
    std_call("d3dcompiler_43.dll", "D3DReflect", 4, [](Cpu& c) -> uint32_t {
        if (c.arg(3)) c.mem.w32(c.arg(3), 0);
        return c.arg(0) && c.arg(1) && c.arg(3) ? kNotImpl : kInvalidArg;
    });

    // ---- wldap32: cdecl, ordinal imports. No directory server is ever reachable. ----
    auto ldap = [&](uint16_t ordinal, const char* name, unsigned argc, std::function<uint32_t(Cpu&)> fn) {
        c_call("wldap32.dll", name, argc, std::move(fn));
        r.add_ordinal("wldap32.dll", ordinal, name);
    };
    auto ldap_open = [gp, s](Cpu&) -> uint32_t {
        const uint32_t ld = gp->heap.alloc(64);
        for (uint32_t i = 0; i < 64; i += 4) gp->mem.w32(ld + i, 0);
        s->ldap.insert(ld);
        return ld;
    };
    auto ldap_bind = [s](Cpu& c) -> uint32_t { return s->ldap.count(c.arg(0)) ? kLdapServerDown : kLdapParamError; };
    ldap(22, "ldap_err2string", 1, [gp, s](Cpu& c) -> uint32_t {
        uint32_t code = c.arg(0);
        if (code != 0 && code != kLdapServerDown && code != kLdapParamError) code = 0xffffffffu;  // one "unknown" entry
        auto it = s->ldap_errors.find(code);
        if (it != s->ldap_errors.end()) return it->second;
        const char* text = code == 0 ? "Success" : code == kLdapServerDown ? "Server Down"
                         : code == kLdapParamError ? "Parameter Error" : "Unknown Error";
        return s->ldap_errors[code] = gp->put_str(text);
    });
    ldap(26, "ldap_first_entry", 2, zero);
    ldap(27, "ldap_next_entry", 2, zero);
    ldap(30, "ldap_get_dn", 2, zero);
    ldap(32, "ldap_first_attribute", 3, [](Cpu& c) -> uint32_t { if (c.arg(2)) c.mem.w32(c.arg(2), 0); return 0; });
    ldap(33, "ldap_next_attribute", 3, zero);
    ldap(35, "ldap_get_values_len", 3, zero);
    ldap(41, "ldap_msgfree", 1, zero);
    ldap(45, "ldap_bind_s", 4, ldap_bind);
    ldap(46, "ldap_unbind_s", 1, [gp, s](Cpu& c) -> uint32_t {
        if (!s->ldap.erase(c.arg(0))) return kLdapParamError;
        gp->heap.release(c.arg(0));
        return 0;
    });
    ldap(50, "ldap_search_s", 7, [s](Cpu& c) -> uint32_t {
        if (c.arg(6)) c.mem.w32(c.arg(6), 0);
        return s->ldap.count(c.arg(0)) ? kLdapServerDown : kLdapParamError;
    });
    ldap(60, "ldap_simple_bind_s", 3, ldap_bind);
    ldap(79, "ldap_value_free_len", 1, zero);
    ldap(143, "ldap_init", 2, ldap_open);
    ldap(200, "ldap_memfree", 1, zero);
    ldap(211, "ldap_set_option", 3, [s](Cpu& c) -> uint32_t { return !c.arg(0) || s->ldap.count(c.arg(0)) ? 0u : kLdapParamError; });
    ldap(217, "ldap_sslinit", 3, ldap_open);
    ldap(301, "ber_free", 2, zero);

    // ---- wininet: sessions open, nothing connects ----
    auto live = [s](uint32_t h) { return s->inet.count(h) != 0; };
    // An operation that needs a request handle: none can exist while every open fails.
    auto no_request = [gp, live](unsigned zero_arg, uint32_t result) {
        return [gp, live, zero_arg, result](Cpu& c) -> uint32_t {
            if (zero_arg && c.arg(zero_arg)) c.mem.w32(c.arg(zero_arg), 0);
            gp->set_last_error(live(c.arg(0)) ? kInetWrongHandleType : kErrInvalidHandle);
            return result;
        };
    };
    const char* const inet = "wininet.dll";
    std_call(inet, "InternetCanonicalizeUrlW", 4, [gp](Cpu& c) { return canonicalize_url(*gp, c); });
    std_call(inet, "InternetCrackUrlW", 4, [gp](Cpu& c) { return crack_url(*gp, c); });
    std_call(inet, "InternetOpenW", 5, [s](Cpu&) -> uint32_t {
        const uint32_t h = 0x7A000000u + 4u * ++s->inet_serial;
        s->inet[h] = 0;
        return h;
    });
    std_call(inet, "InternetCloseHandle", 1, [gp, s](Cpu& c) -> uint32_t {
        if (s->inet.erase(c.arg(0))) return 1;
        gp->set_last_error(kErrInvalidHandle);
        return 0;
    });
    std_call(inet, "InternetOpenUrlW", 6, [gp, live](Cpu& c) -> uint32_t {
        gp->set_last_error(!live(c.arg(0)) ? kErrInvalidHandle : !c.arg(1) ? kErrInvalidParameter : kInetCannotConnect);
        return 0;
    });
    std_call(inet, "InternetSetStatusCallbackW", 2, [gp, s](Cpu& c) -> uint32_t {
        auto it = s->inet.find(c.arg(0));
        if (it == s->inet.end()) { gp->set_last_error(kErrInvalidHandle); return 0xffffffffu; }  // INTERNET_INVALID_STATUS_CALLBACK
        return std::exchange(it->second, c.arg(1));
    });
    std_call(inet, "InternetQueryDataAvailable", 4, no_request(1, 0));
    std_call(inet, "InternetReadFile", 4, no_request(3, 0));
    std_call(inet, "InternetWriteFile", 4, no_request(3, 0));
    std_call(inet, "InternetSetFilePointer", 5, no_request(0, 0xffffffffu));
    std_call(inet, "InternetQueryOptionW", 4, [gp, live](Cpu& c) -> uint32_t {
        gp->set_last_error(c.arg(0) && !live(c.arg(0)) ? kErrInvalidHandle : kInetInvalidOption);
        return 0;
    });
    std_call(inet, "InternetGetLastResponseInfoW", 3, [gp](Cpu& c) -> uint32_t {
        const uint32_t code = c.arg(0), buf = c.arg(1), lenp = c.arg(2);
        if (!code || !lenp) { gp->set_last_error(kErrInvalidParameter); return 0; }
        c.mem.w32(code, 0);
        if (buf && c.mem.r32(lenp)) c.mem.w(buf, 0, 2);
        c.mem.w32(lenp, 0);
        return 1;
    });

    // ---- msvcrt ----
    const char* const crt = "msvcrt.dll";
    c_call(crt, "_aligned_malloc", 2, [gp, s](Cpu& c) -> uint32_t { return aligned_alloc(*gp, *s, c.arg(0), c.arg(1)); });
    c_call(crt, "_aligned_free", 1, [gp, s](Cpu& c) -> uint32_t { aligned_free(*gp, *s, c.arg(0)); return 0; });
    c_call(crt, "_strdup", 1, [gp](Cpu& c) -> uint32_t { return c.arg(0) ? gp->put_str(gp->str(c.arg(0))) : 0u; });
    c_call(crt, "_ultoa", 3, [gp](Cpu& c) -> uint32_t {
        uint32_t value = c.arg(0);
        const uint32_t buf = c.arg(1), radix = c.arg(2);
        if (!buf || radix < 2 || radix > 36) { gp->mem.w32(gp->errno_ptr, 22); if (buf) gp->mem.w8(buf, 0); return buf; }
        std::string digits;
        do { digits.push_back("0123456789abcdefghijklmnopqrstuvwxyz"[value % radix]); value /= radix; } while (value);
        std::reverse(digits.begin(), digits.end());
        gp->mem.write_bytes(buf, digits.c_str(), uint32_t(digits.size() + 1));
        return buf;
    });
    c_call(crt, "sin", 2, [](Cpu& c) -> uint32_t {
        const uint64_t bits = uint64_t(c.arg(1)) << 32 | c.arg(0);
        double v = 0;
        std::memcpy(&v, &bits, 8);
        c.fpu.push(std::sin(v));  // cdecl returns a double in ST(0)
        return c.reg[EAX];
    });
    c_call(crt, "_close", 1, [gp, s](Cpu& c) -> uint32_t {
        const uint32_t fd = c.arg(0);
        if (auto r = msvcrt_ext2_close(*gp, c, int32_t(fd))) return uint32_t(*r);
        if (fd <= 2 && s->closed_fds.insert(fd).second) return 0;  // only the std descriptors exist
        gp->mem.w32(gp->errno_ptr, 9);  // EBADF
        return 0xffffffffu;
    });
    c_call(crt, "_endthreadex", 1, [gp](Cpu& c) -> uint32_t {
        gp->thread_exit_code = c.arg(0);
        if (gp->in_thread_body) throw Guest::ThreadExit{};
        return 0;
    });
    c_call(crt, "_setjmp3", 2, [s](Cpu& c) -> uint32_t {
        const uint32_t buf = c.arg(0), esp = c.reg[ESP];
        const uint32_t words[9] = {c.reg[EBP], c.reg[EBX], c.reg[EDI], c.reg[ESI], esp, c.mem.r32(esp),
                                   c.fs_base ? c.mem.r32(c.fs_base) : 0xffffffffu, 0xffffffffu, 0x56433230u};
        for (uint32_t i = 0; i < 9; ++i) c.mem.w32(buf + i * 4, words[i]);
        s->jumps[buf] = {esp, words[5], c.call_entry_esps.size()};
        return 0;
    });
    c_call(crt, "longjmp", 2, [gp, s](Cpu& c) { return long_jump(*gp, *s, c); });

    // ---- oleaut32 ----
    std_call("oleaut32.dll", "OleCreatePropertyFrame", 11, [](Cpu&) -> uint32_t { return kNotImpl; });
    r.add_ordinal("oleaut32.dll", 417, "OleCreatePropertyFrame");
    std_call("oleaut32.dll", "VarBstrCmp", 4, [gp](Cpu& c) { return bstr_compare(*gp, c); });
    r.add_ordinal("oleaut32.dll", 314, "VarBstrCmp");
    std_call("oleaut32.dll", "VariantChangeType", 4, [gp](Cpu& c) { return change_type(*gp, c); });
    r.add_ordinal("oleaut32.dll", 12, "VariantChangeType");
    std_call("oleaut32.dll", "VariantChangeTypeEx", 5, [gp](Cpu& c) { return change_type(*gp, c, 1); });
    r.add_ordinal("oleaut32.dll", 147, "VariantChangeTypeEx");

    // ---- shlwapi ----
    std_call("shlwapi.dll", "PathIsUNCW", 1, [gp](Cpu& c) -> uint32_t {
        const std::u16string p = gp->wstr(c.arg(0));
        if (p.compare(0, 2, u"\\\\") != 0) return 0;
        if (p.compare(2, 2, u"?\\") != 0) return 1;
        return p.size() >= 8 && fold(p[4]) == u'u' && fold(p[5]) == u'n' && fold(p[6]) == u'c' && p[7] == u'\\' ? 1u : 0u;
    });
    std_call("shlwapi.dll", "PathStripToRootW", 1, [gp](Cpu& c) { return strip_to_root(*gp, c.arg(0)); });
    std_call("shlwapi.dll", "UrlUnescapeW", 4, [gp](Cpu& c) { return url_unescape(*gp, c); });

    // ---- vcomp140: one thread, so a parallel region runs once and a static loop gets the whole range ----
    c_call("vcomp140.dll", "_vcomp_for_static_simple_init", 6, [](Cpu& c) -> uint32_t {
        // (first, last, step, increment, &begin, &end): a team of one takes [first, last] unchanged.
        c.mem.w32(c.arg(4), c.arg(0));
        c.mem.w32(c.arg(5), c.arg(1));
        return 0;
    });
    c_call("vcomp140.dll", "_vcomp_for_static_end", 0, zero);
    c_call("vcomp140.dll", "_vcomp_fork", 3, [](Cpu& c) -> uint32_t {
        // (ifval, nargs, wrapper, ...): the wrapper is cdecl and takes the nargs trailing words.
        const uint32_t count = c.arg(1), wrapper = c.arg(2), esp = c.reg[ESP];
        if (count > 256) throw Fault(FaultKind::Unsupported, c.eip, count, "_vcomp_fork: too many arguments");
        const uint32_t frame = esp - 4 * count;
        for (uint32_t i = 0; i < count; ++i) c.mem.w32(frame + 4 * i, c.arg(3 + i));
        c.reg[ESP] = frame;
        c.call(wrapper, {});
        c.reg[ESP] = esp;
        return 0;
    });

    // ---- printing, ICMP: absent ----
    std_call("winspool.drv", "OpenPrinterW", 3, [gp](Cpu& c) -> uint32_t {
        if (c.arg(1)) c.mem.w32(c.arg(1), 0);
        gp->set_last_error(kErrInvalidPrinterName);
        return 0;
    });
    std_call("winspool.drv", "ClosePrinter", 1, error(kErrInvalidHandle, 0));
    std_call("winspool.drv", "DocumentPropertiesW", 6, error(kErrInvalidHandle, 0xffffffffu));
    std_call("iphlpapi.dll", "IcmpCreateFile", 0, error(kErrNotSupported, 0xffffffffu));
    std_call("iphlpapi.dll", "IcmpSendEcho", 8, error(kErrInvalidHandle, 0));

    // ---- COM, accessibility, media ----
    std_call("ole32.dll", "CoFreeUnusedLibraries", 0, zero);
    std_call("ole32.dll", "StringFromIID", 2, [gp](Cpu& c) -> uint32_t {
        const uint32_t iid = c.arg(0), out = c.arg(1);
        if (!out) return kInvalidArg;
        c.mem.w32(out, 0);
        if (!iid) return kInvalidArg;
        char text[40];
        std::snprintf(text, sizeof text, "{%08X-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X}",
                      unsigned(c.mem.r32(iid)), unsigned(c.mem.r(iid + 4, 2)), unsigned(c.mem.r(iid + 6, 2)),
                      unsigned(c.mem.r8(iid + 8)), unsigned(c.mem.r8(iid + 9)), unsigned(c.mem.r8(iid + 10)),
                      unsigned(c.mem.r8(iid + 11)), unsigned(c.mem.r8(iid + 12)), unsigned(c.mem.r8(iid + 13)),
                      unsigned(c.mem.r8(iid + 14)), unsigned(c.mem.r8(iid + 15)));
        c.mem.w32(out, gp->put_wstr(utf8_to_utf16(text)));
        return kOk;
    });
    std_call("oleacc.dll", "CreateStdAccessibleObject", 4, refuse(3, kNotImpl));
    std_call("oleacc.dll", "LresultFromObject", 3, [](Cpu&) -> uint32_t { return kNotImpl; });
    std_call("wmvcore.dll", "WMCreateReader", 3, refuse(2, kNotImpl));
    std_call("wmvcore.dll", "WMCreateSyncReader", 3, refuse(2, kNotImpl));
    std_call("msacm32.dll", "acmStreamSize", 4, [](Cpu& c) -> uint32_t {
        if (c.arg(2)) c.mem.w32(c.arg(2), 0);
        return 5;  // MMSYSERR_INVALHANDLE: no conversion stream can be open
    });

    // ---- MSVC pmr and Vulkan ----
    c_call("msvcp140_1.dll", "_Aligned_get_default_resource", 0, [gp, s](Cpu& c) { return memory_resource(*gp, s, c); });
    // No Vulkan loader: the caller falls back to Direct3D or OpenGL.
    std_call("vulkan-1.dll", "vkGetInstanceProcAddr", 2, zero);
}

}  // namespace x86
