// SPDX-License-Identifier: GPL-3.0-or-later
// Standalone msvcrt.dll extension routes for PE32 guests: 50 exports left unbound by Guest::register_all(),
// x86_msvcrt_ext.h, x86_msvcrt_ext2.h and x86_msvcrt_ext3.h. Call register_msvcrt_ext4_routes(g) after
// Guest::register_all(). Any name already bound as a route or data cell is skipped, so repeat calls are no-ops.
// Reuses the per-Guest State of x86_msvcrt_ext2.h (descriptor table, doserrno, static tm buffer, errno helpers)
// and the wide-string helpers of x86_msvcrt_ext3.h.
//
// Calling conventions (all cdecl, callee pops nothing):
//  - _ftol2 and _ftol2_sse take their input in x87 ST(0), pop it, and return a truncated signed 64-bit integer in
//    EDX:EAX (0x8000000000000000 on NaN, out-of-range or empty stack), delegating to msvcrt_ext2::ftol_route.
//  - ??_U@YAPAXI@Z and ??_V@YAXPAX@Z are 1-dword cdecl array new/delete wrappers over the guest heap.
//  - tanh takes one double (two stack slots, low dword first) and pushes the double result onto x87 ST(0).
//  - _time64 and _mktime64 return __time64_t in EDX:EAX; _gmtime64 and _localtime64 take const __time64_t*.
//    All three accept [0, 0x793406fff] (3001-01-01 07:59:59 UTC), matching MSVC _MAX__TIME64_T.
//  - _stat64 and _wstat64 write the 56-byte 8-byte-aligned struct _stat64 layout.
//  - Varargs routes (sprintf_s, vsprintf_s, swprintf_s, _snwprintf_s, fwprintf) read i386 4-byte-aligned slots.
//
// Safety model:
//  - Guest string reads and buffer writes are range checked before access; bad pointers fail with EINVAL.
//  - _chmod, _wrename (both source and target) and _wsopen (write/create intent) pass a lexically canonicalized path
//    to Host::destructive_file_guard and fail closed with EACCES when the guard is missing or denies the call.
//    When the host current directory is available, relative paths join against it first. Drive-relative paths
//    ("X:rel") fail closed with EACCES when cwd is unavailable, has no drive letter, or sits on a different drive.
//    Non-drive relative paths keep leading ".." when cwd is unavailable, while rooted, drive-rooted and UNC paths
//    clamp ".." at their root.
//  - Varargs formatters cap format strings at 65536 units, literal and "*" widths/precisions at 4096, and output at
//    1 MiB. Every stack or va_list slot read is range checked. %n is rejected in all *_s formatting routes.
//  - system (non-NULL command), tmpfile, tmpnam, getwchar, fscanf, _dup and __unDName fail closed.
//
// Intentional divergences from Wine 10.0 and known limits:
//  - Local time is UTC in _gmtime64, _localtime64 and _mktime64; _mktime64 sets ERANGE on range failure.
//  - Wide filesystem routes narrow UTF-16 paths to bytes, failing with EINVAL for code units above U+00FF.
//  - _stat64 and _wstat64 derive timestamps and 64-bit size from Host::FileCall AttributesA; drive number falls
//    back to 2 (C:) when no drive letter is present, and executable mode checks .exe, .com, .cmd and .bat.
//  - _wsopen shares the 32-entry descriptor table of x86_msvcrt_ext2.h (binary I/O only).
//  - _ismbblead, _mbscmp and _mbstrlen assume a single-byte C locale (no DBCS lead bytes).
//  - _memicmp, _wcsicmp and _wcsnicmp fold ASCII A-Z only; _memicmp caps count at 16 MiB.
//  - wcstol streams up to 1 MiB UTF-16 units (msvcrt_ext2::kStringLimit).
//  - memcpy_s copies through a temporary host buffer so overlapping ranges succeed, matching MSVC/Wine rather than
//    C11 Annex K rejection.
//  - _wgetenv reads the guest UTF-16 environment block and returns a pointer valid until the next environment change.
//  - Secure copy and path functions return errno codes and clear the destination without invoking an invalid
//    parameter handler.
//  - sprintf_s, vsprintf_s, swprintf_s and _snwprintf_s reject %n, trailing '%', unknown specifiers, and widths or
//    precisions above 4096, returning -1 with EINVAL instead of invoking an invalid parameter handler.
//  - fwprintf knows stdout and stderr only, caps widths/precisions at 4096, honors %n length modifiers
//    (hh, h, default, l, L, w, z, t, I, I32, ll, j, I64), and narrows output to bytes (EILSEQ above U+00FF).
//    clearerr accepts stdin, stdout and stderr as no-ops. _putws and fputws narrow to bytes (EILSEQ above U+00FF)
//    and return WEOF (0xFFFF) on error.
//  - system(NULL) returns 0 (no command interpreter); system(non-NULL) returns -1 with EACCES.
//  - tmpfile returns NULL with EACCES; tmpnam clears a writable destination byte and returns NULL with EACCES.
//  - getwchar returns WEOF (0xFFFF) and fscanf returns EOF (-1) after validating stdin and format (no console input).
//  - _dup returns -1 with EBADF for unknown descriptors and -1 with ENOSYS for valid ones.
//  - __unDName clears the first byte of a writable output buffer, never calls memget or memfree, and returns NULL
//    with ENOSYS (EINVAL on NULL name or invalid length).
//  - operator new[] returns NULL with ENOMEM on failure or size above 1 GiB (no new-handler loop).
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <limits>
#include <memory>
#include <string>
#include <utility>
#include <vector>
#include "x86_guest.h"
#include "x86_msvcrt_ext2.h"
#include "x86_msvcrt_ext3.h"

namespace x86 {
namespace msvcrt_ext4 {

namespace e2 = ::x86::msvcrt_ext2;
namespace e3 = ::x86::msvcrt_ext3;

constexpr const char* kDll = "msvcrt.dll";
constexpr uint32_t kStruncate = 80u;
constexpr uint32_t kTruncate = 0xffffffffu;
constexpr uint32_t kNewLimit = 0x40000000u;
constexpr uint32_t kMemLimit = 1u << 24;
constexpr uint32_t kFormatLimit = 65536u;
constexpr uint32_t kWidthCap = 4096u;
constexpr uint32_t kOutputLimit = 1u << 20;
constexpr uint32_t kStat64Size = 56u;
constexpr uint32_t kEilseq = 42u;
constexpr int64_t kMaxTime64 = 0x793406fffll;

struct Report {
    uint32_t added = 0, skipped = 0;
};

struct VaFault {};

// ---- integer and path helpers ----

inline uint32_t return_i64(Cpu& c, int64_t v) {
    const uint64_t bits = static_cast<uint64_t>(v);
    c.reg[EDX] = static_cast<uint32_t>(bits >> 32);
    return static_cast<uint32_t>(bits & 0xffffffffull);
}

inline void put64(std::vector<uint8_t>& b, size_t at, uint64_t v) {
    for (unsigned i = 0; i < 8u; ++i) b[at + i] = static_cast<uint8_t>((v >> (8u * i)) & 0xffu);
}

inline uint64_t filetime_to_unix64(uint64_t ft) {
    if (ft == 0u) return 0u;
    const uint64_t secs = ft / 10000000ull;
    if (secs < static_cast<uint64_t>(e2::kUnixToFiletime)) return 0u;
    const uint64_t unix_secs = secs - static_cast<uint64_t>(e2::kUnixToFiletime);
    return std::min<uint64_t>(unix_secs, static_cast<uint64_t>(kMaxTime64));
}

inline char16_t towlower_ascii(char16_t ch) {
    return (ch >= u'A' && ch <= u'Z') ? static_cast<char16_t>(ch - u'A' + u'a') : ch;
}

inline uint32_t wdigit_value(char16_t ch) {
    if (ch >= u'0' && ch <= u'9') return static_cast<uint32_t>(ch - u'0');
    if (ch >= u'a' && ch <= u'z') return static_cast<uint32_t>(ch - u'a') + 10u;
    if (ch >= u'A' && ch <= u'Z') return static_cast<uint32_t>(ch - u'A') + 10u;
    return 99u;
}

inline bool is_ascii_letter(char16_t ch) {
    return (ch >= u'A' && ch <= u'Z') || (ch >= u'a' && ch <= u'z');
}

// Lexical path normalizer: keeps leading ".." on relative and drive-relative paths, clamps ".." at root on rooted paths
inline std::u16string canonical_path(const std::u16string& in) {
    std::u16string s = in;
    for (char16_t& ch : s) if (ch == u'/') ch = u'\\';

    std::u16string root;
    size_t at = 0u;
    bool has_drive = false;
    if (s.size() >= 2u && s[1] == u':' && is_ascii_letter(s[0])) {
        root = s.substr(0u, 2u);
        at = 2u;
        has_drive = true;
    }

    size_t slashes = 0u;
    while (at + slashes < s.size() && s[at + slashes] == u'\\') ++slashes;
    bool unc = false;
    if (!has_drive && slashes >= 2u) {
        root = u"\\\\";
        unc = true;
    } else if (slashes >= 1u) {
        root.push_back(u'\\');
    }
    at += slashes;

    const bool rooted = !root.empty() && root.back() == u'\\';
    const size_t lock = unc ? 2u : 0u;
    std::vector<std::u16string> parts;
    while (at <= s.size()) {
        size_t end = s.find(u'\\', at);
        if (end == std::u16string::npos) end = s.size();
        const std::u16string part = s.substr(at, end - at);
        if (part == u"..") {
            if (parts.size() > lock && parts.back() != u"..") parts.pop_back();
            else if (!rooted) parts.push_back(part);
        } else if (!part.empty() && part != u".") {
            parts.push_back(part);
        }
        if (end >= s.size()) break;
        at = end + 1u;
    }

    std::u16string out = root;
    for (size_t i = 0u; i < parts.size(); ++i) {
        if (i != 0u) out.push_back(u'\\');
        out += parts[i];
    }
    if (out.empty() && !in.empty()) return u".";
    return out;
}

inline bool probe_cwd(Guest& g, std::string& out) {
    Host::FileCall q{Host::FileCall::Kind::GetCurrentDirectoryA};
    q.args[0] = e2::kCwdCapacity;
    if (!g.call_file(q) || q.value == 0u || q.value >= e2::kCwdCapacity || q.data.size() < q.value + 1u) return false;
    out.assign(reinterpret_cast<const char*>(q.data.data()), static_cast<size_t>(q.value));
    return true;
}

inline bool guard_allowed(Guest& g, e2::State& st, const char* op, const std::string& path,
                          std::string* resolved_out = nullptr) {
    if (!g.host.destructive_file_guard) {
        e2::fail(g, st, e2::kEacces, 5u);
        return false;
    }

    std::string candidate = path;
    for (char& ch : candidate) if (ch == '/') ch = '\\';
    const bool is_unc = candidate.size() >= 2u && candidate[0] == '\\' && candidate[1] == '\\';
    const bool has_drive = candidate.size() >= 2u && candidate[1] == ':' && e2::is_alpha(candidate[0]);
    const bool is_drive_abs = has_drive && candidate.size() >= 3u && candidate[2] == '\\';
    const bool is_drive_rel = has_drive && !is_drive_abs;
    if (is_drive_rel) {
        std::string cwd;
        const bool cwd_ok = probe_cwd(g, cwd);
        const bool cwd_drive = cwd_ok && cwd.size() >= 2u && cwd[1] == ':' && e2::is_alpha(cwd[0]);
        if (!cwd_drive || e2::lower_of(cwd[0]) != e2::lower_of(candidate[0])) {
            e2::fail(g, st, e2::kEacces, 5u);
            return false;
        }
        candidate = cwd + "\\" + candidate.substr(2u);
    } else if (!is_unc && !is_drive_abs) {
        std::string cwd;
        if (probe_cwd(g, cwd)) {
            const bool cwd_drive = cwd.size() >= 2u && cwd[1] == ':' && e2::is_alpha(cwd[0]);
            if (!candidate.empty() && candidate[0] == '\\') {
                candidate = (cwd_drive ? cwd.substr(0u, 2u) : std::string()) + candidate;
            } else {
                candidate = candidate.empty() ? cwd : cwd + "\\" + candidate;
            }
        }
    }

    const std::u16string canonical = canonical_path(e3::wide_of(candidate));
    if (!g.host.destructive_file_guard(op, canonical)) {
        e2::fail(g, st, e2::kEacces, 5u);
        return false;
    }
    if (resolved_out != nullptr) {
        std::string narrowed;
        if (e3::narrow_of(canonical, narrowed)) *resolved_out = std::move(narrowed);
    }
    return true;
}

inline bool read_stack_slot(Cpu& c, unsigned index, uint32_t& out) {
    const uint64_t addr = uint64_t(c.reg[ESP]) + 4ull + 4ull * uint64_t(index);
    if (addr + 4ull > 0x100000000ull || !e2::readable(c.mem, static_cast<uint32_t>(addr), 4u)) return false;
    out = c.mem.r32(static_cast<uint32_t>(addr));
    return true;
}

inline void clear_c0(Guest& g, uint32_t dst) {
    if (e2::writable(g.mem, dst, 1u)) g.mem.w8(dst, 0u);
}

inline void clear_w0(Guest& g, uint32_t dst) {
    if (e2::writable(g.mem, dst, 2u)) g.mem.w(dst, 0u, 2u);
}

inline bool wide_writable(const Memory& mem, uint32_t dst, uint64_t units) {
    const uint64_t bytes = units * 2ull;
    return bytes <= 0xffffffffull && e2::writable(mem, dst, static_cast<uint32_t>(bytes));
}

// ---- C++ array allocation ----

inline uint32_t new_array_route(Guest& g, e2::State& st, Cpu& c) {
    const uint32_t size = c.arg(0);
    if (size > kNewLimit) {
        e2::fail(g, st, e2::kEnomem, 8u);
        return 0u;
    }
    const uint32_t ptr = g.heap.try_alloc(size);
    if (ptr == 0u) e2::fail(g, st, e2::kEnomem, 8u);
    return ptr;
}

// ---- 64-bit time ----

inline uint32_t time64_route(Guest& g, e2::State& st, Cpu& c) {
    int64_t now = 0;
    uint32_t millis = 0;
    if (!e2::guest_clock(g, now, millis)) {
        e2::fail(g, st, e2::kEnomem, 8u);
        return return_i64(c, -1ll);
    }
    const uint32_t dst = c.arg(0);
    if (dst != 0u) {
        if (!e2::writable(g.mem, dst, 8u)) {
            e2::fail(g, st, e2::kEinval);
            return return_i64(c, -1ll);
        }
        g.mem.w64(dst, static_cast<uint64_t>(now));
    }
    return return_i64(c, now);
}

inline uint32_t gmtime64_route(Guest& g, e2::State& st, Cpu& c) {
    const uint32_t src = c.arg(0);
    if (!e2::readable(g.mem, src, 8u)) {
        e2::fail(g, st, e2::kEinval);
        return 0u;
    }
    const int64_t t = static_cast<int64_t>(g.mem.r64(src));
    if (t < 0 || t > kMaxTime64) {
        e2::fail(g, st, e2::kEinval);
        return 0u;
    }
    const uint32_t out = e2::static_buffer(g, st.tm_buf, 40u);
    if (out == 0u) {
        e2::fail(g, st, e2::kEnomem);
        return 0u;
    }
    e2::store_tm(g.mem, out, e2::break_time(t));
    return out;
}

inline uint32_t mktime64_route(Guest& g, e2::State& st, Cpu& c) {
    const uint32_t at = c.arg(0);
    if (!e2::readable(g.mem, at, 36u) || !e2::writable(g.mem, at, 36u)) {
        e2::fail(g, st, e2::kEinval);
        return return_i64(c, -1ll);
    }
    int64_t v[6];
    for (uint32_t i = 0u; i < 6u; ++i) v[i] = e2::as_i32(g.mem.r32(at + 4u * i));
    const int64_t months = (v[5] + 1900) * 12 + v[4];
    const int64_t year = months >= 0 ? months / 12 : -((11 - months) / 12);
    const int64_t month = months - year * 12;
    const int64_t days = e2::days_from_civil(year, month + 1, 1) + (v[3] - 1);
    if (days < -100000000ll || days > 100000000ll) {
        e2::fail(g, st, e2::kErange);
        return return_i64(c, -1ll);
    }
    const int64_t t = days * 86400ll + v[2] * 3600ll + v[1] * 60ll + v[0];
    if (t < 0 || t > kMaxTime64) {
        e2::fail(g, st, e2::kErange);
        return return_i64(c, -1ll);
    }
    e2::store_tm(g.mem, at, e2::break_time(t));
    return return_i64(c, t);
}

// ---- filesystem, environment and cwd ----

inline uint32_t stat64_core(Guest& g, e2::State& st, const std::string& path, uint32_t dst) {
    if (!e2::writable(g.mem, dst, kStat64Size)) {
        e2::fail(g, st, e2::kEinval, 87u);
        return e2::kFail;
    }
    if (path.find_first_of("*?") != std::string::npos) {
        e2::fail(g, st, e2::kEnoent, 2u);
        return e2::kFail;
    }
    Host::FileCall q{Host::FileCall::Kind::AttributesA};
    q.path_a = path;
    q.args[0] = 0u;
    q.args[1] = 1u;
    if (!e2::host_file(g, st, q)) return e2::kFail;
    if (q.data.size() < 36u) {
        e2::fail(g, st, e2::kEinval, 87u);
        return e2::kFail;
    }

    const uint32_t attrs = e2::le32(q.data, 0u);
    const uint64_t file_size = (static_cast<uint64_t>(e2::le32(q.data, 28u)) << 32) | e2::le32(q.data, 32u);
    const uint64_t created = filetime_to_unix64(e2::le64(q.data, 4u));
    const uint64_t accessed = filetime_to_unix64(e2::le64(q.data, 12u));
    const uint64_t written = filetime_to_unix64(e2::le64(q.data, 20u));

    const bool dir = (attrs & 0x10u) != 0u;
    uint32_t mode = (dir ? 0x4040u : 0x8000u) | 0x100u;
    if ((attrs & 0x01u) == 0u) mode |= 0x80u;
    if (!dir && path.size() >= 4u) {
        std::string ext = path.substr(path.size() - 4u);
        for (char& ch : ext) ch = e2::lower_of(ch);
        if (ext == ".exe" || ext == ".com" || ext == ".cmd" || ext == ".bat") mode |= 0x40u;
    }
    const uint32_t drive = path.size() >= 2u && path[1] == ':' && e2::is_alpha(path[0])
                               ? static_cast<uint32_t>(e2::byte_of(e2::lower_of(path[0])) - 'a')
                               : 2u;

    std::vector<uint8_t> out(kStat64Size, 0u);
    e2::put32(out, 0u, drive);
    e2::put16(out, 6u, mode);
    e2::put16(out, 8u, 1u);
    e2::put32(out, 16u, drive);
    put64(out, 24u, file_size);
    put64(out, 32u, accessed != 0u ? accessed : written);
    put64(out, 40u, written);
    put64(out, 48u, created != 0u ? created : written);
    g.mem.write_bytes(dst, out.data(), kStat64Size);
    return 0u;
}

inline uint32_t chmod_route(Guest& g, e2::State& st, Cpu& c) {
    std::string path;
    if (!e2::read_path(g, st, c.arg(0), path)) return e2::kFail;
    const uint32_t mode = c.arg(1);
    if ((mode & ~0x180u) != 0u) {
        e2::fail(g, st, e2::kEinval, 87u);
        return e2::kFail;
    }
    if (!guard_allowed(g, st, "_chmod", path)) return e2::kFail;

    Host::FileCall get{Host::FileCall::Kind::AttributesA};
    get.path_a = path;
    if (!e2::host_file(g, st, get)) return e2::kFail;
    const uint32_t base = static_cast<uint32_t>(get.value) & ~0x80u;
    uint32_t attrs = (mode & 0x80u) != 0u ? (base & ~0x01u) : (base | 0x01u);
    if (attrs == 0u) attrs = 0x80u;

    Host::FileCall set{Host::FileCall::Kind::SetAttributesW};
    set.path_w = e3::wide_of(path);
    set.args[0] = attrs;
    return e2::host_file(g, st, set) ? 0u : e2::kFail;
}

inline uint32_t wrename_route(Guest& g, e2::State& st, Cpu& c) {
    std::string from, to;
    if (!e3::read_wpath(g, st, c.arg(0), from) || !e3::read_wpath(g, st, c.arg(1), to)) return e2::kFail;
    if (!guard_allowed(g, st, "_wrename", from) || !guard_allowed(g, st, "_wrename", to)) return e2::kFail;
    Host::FileCall q{Host::FileCall::Kind::Move};
    q.operation = Host::FileCall::Operation::MoveFileA;
    q.path_a = from;
    q.path2_a = to;
    return e2::host_file(g, st, q) ? 0u : e2::kFail;
}

inline uint32_t wsopen_route(Guest& g, e2::State& st, Cpu& c) {
    std::string path;
    if (!e3::read_wpath(g, st, c.arg(0), path)) return e2::kFail;
    const uint32_t oflag = c.arg(1), shflag = c.arg(2);
    constexpr uint32_t kAppend = 0x8u, kTemporary = 0x40u, kCreat = 0x100u, kTrunc = 0x200u, kExcl = 0x400u;
    constexpr uint32_t kKnown =
        0x3u | 0x8u | 0x10u | 0x20u | 0x40u | 0x80u | 0x100u | 0x200u | 0x400u | 0x1000u | 0x4000u | 0x8000u;
    const uint32_t rights = oflag & 3u;
    const bool valid_share = shflag == 0x10u || shflag == 0x20u || shflag == 0x30u || shflag == 0x40u;
    if ((oflag & ~kKnown) != 0u || rights == 3u || !valid_share) {
        e2::fail(g, st, e2::kEinval, 87u);
        return e2::kFail;
    }

    uint32_t pmode = 0u;
    if ((oflag & kCreat) != 0u && !read_stack_slot(c, 3u, pmode)) {
        e2::fail(g, st, e2::kEinval, 87u);
        return e2::kFail;
    }

    const bool writes = rights != 0u || (oflag & (kAppend | kCreat | kTrunc | kTemporary)) != 0u;
    std::string full = path;
    if (writes && !guard_allowed(g, st, "_wsopen", path, &full)) return e2::kFail;

    uint32_t fd = e2::kFirstFd;
    while (fd < e2::kFirstFd + e2::kMaxFds && st.fds.count(fd) != 0u) ++fd;
    if (fd >= e2::kFirstFd + e2::kMaxFds) {
        e2::fail(g, st, e2::kEmfile, 4u);
        return e2::kFail;
    }

    Host::FileCall q{Host::FileCall::Kind::CreateA};
    q.path_a = path;
    q.args[0] = (rights == 0u ? 0x80000000u : rights == 1u ? 0x40000000u : 0xc0000000u);
    q.args[1] = shflag == 0x10u ? 0u : shflag == 0x20u ? 1u : shflag == 0x30u ? 2u : 3u;
    q.args[2] = (oflag & kCreat) != 0u ? ((oflag & kExcl) != 0u ? 1u : (oflag & kTrunc) != 0u ? 2u : 4u)
                                       : (oflag & kTrunc) != 0u ? 5u
                                                                : 3u;
    q.args[3] = (((oflag & kCreat) != 0u && (pmode & 0x80u) == 0u) ? 0x01u : 0x80u) |
                ((oflag & kTemporary) != 0u ? 0x04000000u : 0u);
    if (!g.call_file(q) || q.value == UINT64_MAX) {
        const uint32_t code = q.error != 0u ? q.error : 120u;
        e2::fail(g, st, e2::win_errno(code), code);
        return e2::kFail;
    }

    e2::FdEntry entry;
    entry.host = q.value;
    entry.path = full;
    entry.read = rights != 1u;
    entry.write = rights != 0u;
    entry.append = (oflag & kAppend) != 0u;
    if (entry.append) {
        Host::FileCall to_end{Host::FileCall::Kind::SeekEx};
        to_end.handle = entry.host;
        to_end.method = 2u;
        to_end.args[0] = 1u;
        g.call_file(to_end);
    }
    st.fds[fd] = std::move(entry);
    return fd;
}

inline uint32_t wgetcwd_route(Guest& g, e2::State& st, Cpu& c) {
    const uint32_t dst = c.arg(0);
    const int32_t max = e2::as_i32(c.arg(1));
    if (max < 0 || (dst != 0u && max == 0)) {
        e2::fail(g, st, e2::kEinval, 87u);
        return 0u;
    }
    std::string cwd;
    if (!e2::current_directory(g, st, cwd)) return 0u;
    const std::u16string wide = e3::wide_of(cwd);
    const uint64_t need = static_cast<uint64_t>(wide.size()) + 1ull;
    uint32_t out = dst;
    bool allocated = false;
    if (dst == 0u) {
        const uint64_t units = max == 0 ? need : static_cast<uint64_t>(max);
        if (units < need) {
            e2::fail(g, st, e2::kErange, 111u);
            return 0u;
        }
        if (units * 2ull > e2::kAllocLimit) {
            e2::fail(g, st, e2::kEnomem, 8u);
            return 0u;
        }
        out = g.heap.try_alloc(static_cast<uint32_t>(units * 2ull));
        if (out == 0u) {
            e2::fail(g, st, e2::kEnomem, 8u);
            return 0u;
        }
        allocated = true;
    } else if (need > static_cast<uint64_t>(max)) {
        e2::fail(g, st, e2::kErange, 111u);
        return 0u;
    }
    if (!wide_writable(g.mem, out, need)) {
        if (allocated) g.heap.release(out);
        e2::fail(g, st, e2::kEinval, 87u);
        return 0u;
    }
    e3::put_wide(g.mem, out, wide);
    return out;
}

inline uint32_t wgetenv_route(Guest& g, e2::State& st, Cpu& c) {
    const uint32_t p = c.arg(0);
    std::u16string wname;
    if (p == 0u || e3::read_wide(g.mem, p, e2::kEnvVarLimit, wname) != e2::Text::ok) {
        e2::fail(g, st, e2::kEinval);
        return 0u;
    }
    std::string narrow;
    if (!e3::narrow_of(wname, narrow) || narrow.empty() || narrow.find('=') != std::string::npos) return 0u;
    const std::string key = g.env_key(narrow);
    if (g.guest_environment.count(key) == 0u) return 0u;
    if (g.env_w_ptr == 0u) {
        try {
            g.rebuild_environment();
        } catch (const std::exception&) {
            e2::fail(g, st, e2::kEnomem);
            return 0u;
        }
    }
    if (g.env_w_ptr == 0u) return 0u;

    uint32_t cursor = g.env_w_ptr;
    uint32_t total_bytes = 0u;
    for (uint32_t entry_index = 0u; entry_index < e2::kEnvEntries && total_bytes < e2::kEnvBytes; ++entry_index) {
        std::u16string entry;
        const uint32_t remain = (e2::kEnvBytes - total_bytes) / 2u;
        const e2::Text rd = e3::read_wide(g.mem, cursor, remain, entry);
        if (rd != e2::Text::ok || entry.empty()) break;
        const size_t eq = entry.find(u'=');
        if (eq != std::u16string::npos) {
            std::string entry_name;
            if (e3::narrow_of(entry.substr(0u, eq), entry_name) && g.env_key(entry_name) == key) {
                uint32_t value_addr = 0u;
                return e3::unit_address(cursor, eq + 1u, value_addr) ? value_addr : 0u;
            }
        }
        const uint32_t step = static_cast<uint32_t>(entry.size() + 1u) * 2u;
        if (uint64_t(cursor) + step > 0xffffffffull) break;
        cursor += step;
        total_bytes += step;
    }
    return 0u;
}

// ---- multibyte, memory and wide-string helpers ----

inline uint32_t mbscmp_route(Guest& g, e2::State& st, Cpu& c) {
    const uint32_t a = c.arg(0), b = c.arg(1);
    if (a == 0u || b == 0u) {
        e2::fail(g, st, e2::kEinval);
        return e2::kCmpError;
    }
    for (uint32_t i = 0u; i < e2::kStringLimit; ++i) {
        if (uint64_t(a) + i > 0xffffffffull || uint64_t(b) + i > 0xffffffffull ||
            !e2::readable(g.mem, a + i, 1u) || !e2::readable(g.mem, b + i, 1u)) {
            e2::fail(g, st, e2::kEinval);
            return e2::kCmpError;
        }
        const uint32_t x = g.mem.r8(a + i);
        const uint32_t y = g.mem.r8(b + i);
        if (x != y) return x < y ? e2::kFail : 1u;
        if (x == 0u) return 0u;
    }
    e2::fail(g, st, e2::kEinval);
    return e2::kCmpError;
}

inline uint32_t mbstrlen_route(Guest& g, e2::State& st, Cpu& c) {
    const uint32_t p = c.arg(0);
    uint32_t len = 0u;
    if (p == 0u || !e2::string_length(g.mem, p, len)) {
        e2::fail(g, st, e2::kEinval);
        return e2::kFail;
    }
    return len;
}

inline uint32_t memicmp_route(Guest& g, e2::State& st, Cpu& c) {
    const uint32_t a = c.arg(0), b = c.arg(1), count = c.arg(2);
    if (a == 0u || b == 0u) {
        e2::fail(g, st, e2::kEinval);
        return e2::kCmpError;
    }
    if (count == 0u) return 0u;
    if (count > kMemLimit || !e2::readable(g.mem, a, count) || !e2::readable(g.mem, b, count)) {
        e2::fail(g, st, e2::kEinval);
        return e2::kCmpError;
    }
    for (uint32_t i = 0u; i < count; ++i) {
        const int32_t x = e2::byte_of(e2::lower_of(static_cast<char>(g.mem.r8(a + i))));
        const int32_t y = e2::byte_of(e2::lower_of(static_cast<char>(g.mem.r8(b + i))));
        if (x != y) return e2::as_u32(x - y);
    }
    return 0u;
}

inline uint32_t wcsdup_route(Guest& g, e2::State& st, Cpu& c) {
    const uint32_t src = c.arg(0);
    if (src == 0u) return 0u;
    std::u16string wide;
    if (e3::read_wide(g.mem, src, e2::kStringLimit, wide) != e2::Text::ok) {
        e2::fail(g, st, e2::kEinval);
        return 0u;
    }
    const uint32_t bytes = static_cast<uint32_t>((wide.size() + 1u) * 2u);
    const uint32_t dst = g.heap.try_alloc(bytes);
    if (dst == 0u) {
        e2::fail(g, st, e2::kEnomem);
        return 0u;
    }
    e3::put_wide(g.mem, dst, wide);
    return dst;
}

inline uint32_t wcs_cmp_nocase(Guest& g, e2::State& st, uint32_t a, uint32_t b, uint32_t limit, bool bounded) {
    if (a == 0u || b == 0u) {
        e2::fail(g, st, e2::kEinval);
        return e2::kCmpError;
    }
    if (bounded && limit == 0u) return 0u;
    const uint32_t max_steps = bounded ? std::min(limit, e2::kStringLimit) : e2::kStringLimit;
    for (uint32_t i = 0u; i < max_steps; ++i) {
        uint32_t pa = 0u, pb = 0u;
        if (!e3::unit_address(a, i, pa) || !e3::unit_address(b, i, pb) ||
            !e2::readable(g.mem, pa, 2u) || !e2::readable(g.mem, pb, 2u)) {
            e2::fail(g, st, e2::kEinval);
            return e2::kCmpError;
        }
        const uint32_t x = static_cast<uint32_t>(towlower_ascii(static_cast<char16_t>(g.mem.r(pa, 2u))));
        const uint32_t y = static_cast<uint32_t>(towlower_ascii(static_cast<char16_t>(g.mem.r(pb, 2u))));
        if (x != y) return e2::as_u32(static_cast<int32_t>(x) - static_cast<int32_t>(y));
        if (x == 0u) return 0u;
    }
    if (bounded && limit <= e2::kStringLimit) return 0u;
    e2::fail(g, st, e2::kEinval);
    return e2::kCmpError;
}

inline uint32_t wcsncmp_route(Guest& g, e2::State& st, Cpu& c) {
    const uint32_t a = c.arg(0), b = c.arg(1), count = c.arg(2);
    if (count == 0u) return 0u;
    if (a == 0u || b == 0u) {
        e2::fail(g, st, e2::kEinval);
        return e2::kFail;
    }
    const uint32_t max_steps = std::min(count, e2::kStringLimit);
    for (uint32_t i = 0u; i < max_steps; ++i) {
        uint32_t pa = 0u, pb = 0u;
        if (!e3::unit_address(a, i, pa) || !e3::unit_address(b, i, pb) ||
            !e2::readable(g.mem, pa, 2u) || !e2::readable(g.mem, pb, 2u)) {
            e2::fail(g, st, e2::kEinval);
            return e2::kFail;
        }
        const uint32_t x = g.mem.r(pa, 2u);
        const uint32_t y = g.mem.r(pb, 2u);
        if (x != y) return x < y ? e2::kFail : 1u;
        if (x == 0u) return 0u;
    }
    if (count <= e2::kStringLimit) return 0u;
    e2::fail(g, st, e2::kEinval);
    return e2::kFail;
}

inline uint32_t wcstol_route(Guest& g, e2::State& st, Cpu& c) {
    const uint32_t text_ptr = c.arg(0), end_ptr = c.arg(1);
    const int32_t base_arg = e2::as_i32(c.arg(2));
    auto set_end = [&](uint32_t value) {
        if (end_ptr != 0u && e2::writable(g.mem, end_ptr, 4u)) g.mem.w32(end_ptr, value);
    };
    if (text_ptr == 0u || base_arg == 1 || base_arg < 0 || base_arg > 36) {
        e2::fail(g, st, e2::kEinval);
        set_end(text_ptr);
        return 0u;
    }
    auto read_unit = [&](size_t idx, char16_t& out_ch, bool& hit_limit) -> bool {
        if (idx >= e2::kStringLimit) {
            hit_limit = true;
            return false;
        }
        uint32_t addr = 0u;
        if (!e3::unit_address(text_ptr, idx, addr) || !e2::readable(g.mem, addr, 2u)) {
            hit_limit = false;
            return false;
        }
        out_ch = static_cast<char16_t>(g.mem.r(addr, 2u));
        return true;
    };

    size_t pos = 0u;
    char16_t ch = u'\0';
    bool hit_limit = false;
    if (!read_unit(pos, ch, hit_limit)) {
        e2::fail(g, st, e2::kEinval);
        set_end(text_ptr);
        return 0u;
    }
    while (ch == u' ' || (ch >= u'\t' && ch <= u'\r')) {
        ++pos;
        if (!read_unit(pos, ch, hit_limit)) {
            e2::fail(g, st, e2::kEinval);
            set_end(text_ptr);
            return 0u;
        }
    }
    bool negative = false;
    if (ch == u'+' || ch == u'-') {
        negative = ch == u'-';
        ++pos;
        if (!read_unit(pos, ch, hit_limit)) {
            e2::fail(g, st, e2::kEinval);
            set_end(text_ptr);
            return 0u;
        }
    }
    uint32_t base = static_cast<uint32_t>(base_arg);
    if ((base == 0u || base == 16u) && ch == u'0') {
        char16_t ch1 = u'\0', ch2 = u'\0';
        bool lim1 = false, lim2 = false;
        if (!read_unit(pos + 1u, ch1, lim1)) {
            e2::fail(g, st, e2::kEinval);
            set_end(text_ptr);
            return 0u;
        }
        if (ch1 == u'x' || ch1 == u'X') {
            if (!read_unit(pos + 2u, ch2, lim2)) {
                e2::fail(g, st, e2::kEinval);
                set_end(text_ptr);
                return 0u;
            }
            if (wdigit_value(ch2) < 16u) {
                pos += 2u;
                ch = ch2;
                base = 16u;
            }
        }
        if (base == 0u) base = 8u;
    } else if (base == 0u) {
        base = 10u;
    }

    const uint64_t limit = negative ? 0x80000000ull : 0x7fffffffull;
    uint64_t value = 0u;
    size_t digits = 0u;
    bool overflow = false;
    while (wdigit_value(ch) < base) {
        if (!overflow) {
            value = value * base + wdigit_value(ch);
            if (value > limit) overflow = true;
        }
        ++pos;
        ++digits;
        if (!read_unit(pos, ch, hit_limit)) {
            if (hit_limit && overflow) {
                uint32_t end_addr = text_ptr;
                if (e3::unit_address(text_ptr, pos, end_addr)) set_end(end_addr);
                e2::fail(g, st, e2::kErange);
                return negative ? 0x80000000u : 0x7fffffffu;
            }
            e2::fail(g, st, e2::kEinval);
            set_end(text_ptr);
            return 0u;
        }
    }
    if (digits == 0u) {
        set_end(text_ptr);
        return 0u;
    }
    uint32_t end_addr = text_ptr;
    if (e3::unit_address(text_ptr, pos, end_addr)) set_end(end_addr);
    if (overflow) {
        e2::fail(g, st, e2::kErange);
        return negative ? 0x80000000u : 0x7fffffffu;
    }
    return negative ? static_cast<uint32_t>(0ull - value) : static_cast<uint32_t>(value);
}

// ---- secure memory, string and path routes ----

inline uint32_t memcpy_s_route(Guest& g, e2::State& st, Cpu& c) {
    const uint32_t dst = c.arg(0), dstsz = c.arg(1), src = c.arg(2), count = c.arg(3);
    if (count == 0u) return 0u;
    if (dst == 0u) {
        e2::fail(g, st, e2::kEinval);
        return e2::kEinval;
    }
    auto clear_dst = [&]() {
        if (dstsz > 0u && dstsz <= kMemLimit && e2::writable(g.mem, dst, dstsz)) {
            const std::vector<uint8_t> zeros(dstsz, 0u);
            g.mem.write_bytes(dst, zeros.data(), dstsz);
        }
    };
    if (src == 0u) {
        clear_dst();
        e2::fail(g, st, e2::kEinval);
        return e2::kEinval;
    }
    if (dstsz < count) {
        clear_dst();
        e2::fail(g, st, e2::kErange);
        return e2::kErange;
    }
    if (count > kMemLimit || !e2::readable(g.mem, src, count) || !e2::writable(g.mem, dst, count)) {
        clear_dst();
        e2::fail(g, st, e2::kEinval);
        return e2::kEinval;
    }
    const std::vector<uint8_t> bytes = g.mem.read_bytes(src, count);
    g.mem.write_bytes(dst, bytes.data(), count);
    return 0u;
}

inline uint32_t strcpy_s_route(Guest& g, e2::State& st, Cpu& c) {
    const uint32_t dst = c.arg(0), dstsz = c.arg(1), src = c.arg(2);
    if (dst == 0u || dstsz == 0u) {
        e2::fail(g, st, e2::kEinval);
        return e2::kEinval;
    }
    if (src == 0u) {
        clear_c0(g, dst);
        e2::fail(g, st, e2::kEinval);
        return e2::kEinval;
    }
    std::string text;
    const e2::Text rd = e2::read_narrow(g.mem, src, std::min(dstsz, e2::kStringLimit), text);
    if (rd == e2::Text::unreadable) {
        clear_c0(g, dst);
        e2::fail(g, st, e2::kEinval);
        return e2::kEinval;
    }
    if (rd == e2::Text::truncated) {
        clear_c0(g, dst);
        const uint32_t err = dstsz <= e2::kStringLimit ? e2::kErange : e2::kEinval;
        e2::fail(g, st, err);
        return err;
    }
    const uint32_t need = static_cast<uint32_t>(text.size() + 1u);
    if (!e2::writable(g.mem, dst, need)) {
        clear_c0(g, dst);
        e2::fail(g, st, e2::kEinval);
        return e2::kEinval;
    }
    g.mem.write_bytes(dst, text.c_str(), need);
    return 0u;
}

inline uint32_t strcat_s_route(Guest& g, e2::State& st, Cpu& c) {
    const uint32_t dst = c.arg(0), dstsz = c.arg(1), src = c.arg(2);
    if (dst == 0u || dstsz == 0u) {
        e2::fail(g, st, e2::kEinval);
        return e2::kEinval;
    }
    if (src == 0u) {
        clear_c0(g, dst);
        e2::fail(g, st, e2::kEinval);
        return e2::kEinval;
    }
    std::string existing;
    if (e2::read_narrow(g.mem, dst, std::min(dstsz, e2::kStringLimit), existing) != e2::Text::ok) {
        clear_c0(g, dst);
        e2::fail(g, st, e2::kEinval);
        return e2::kEinval;
    }
    const uint32_t avail = dstsz - static_cast<uint32_t>(existing.size());
    std::string add;
    const e2::Text rd = e2::read_narrow(g.mem, src, std::min(avail, e2::kStringLimit), add);
    if (rd == e2::Text::unreadable) {
        clear_c0(g, dst);
        e2::fail(g, st, e2::kEinval);
        return e2::kEinval;
    }
    if (rd == e2::Text::truncated) {
        clear_c0(g, dst);
        const uint32_t err = avail <= e2::kStringLimit ? e2::kErange : e2::kEinval;
        e2::fail(g, st, err);
        return err;
    }
    const uint32_t at = dst + static_cast<uint32_t>(existing.size());
    const uint32_t need = static_cast<uint32_t>(add.size() + 1u);
    if (!e2::writable(g.mem, at, need)) {
        clear_c0(g, dst);
        e2::fail(g, st, e2::kEinval);
        return e2::kEinval;
    }
    g.mem.write_bytes(at, add.c_str(), need);
    return 0u;
}

inline uint32_t strncpy_s_route(Guest& g, e2::State& st, Cpu& c) {
    const uint32_t dst = c.arg(0), dstsz = c.arg(1), src = c.arg(2), count = c.arg(3);
    if (count == 0u && dst == 0u && dstsz == 0u) return 0u;
    if (dst == 0u || dstsz == 0u) {
        e2::fail(g, st, e2::kEinval);
        return e2::kEinval;
    }
    if (count == 0u) {
        if (!e2::writable(g.mem, dst, 1u)) {
            e2::fail(g, st, e2::kEinval);
            return e2::kEinval;
        }
        g.mem.w8(dst, 0u);
        return 0u;
    }
    if (src == 0u) {
        clear_c0(g, dst);
        e2::fail(g, st, e2::kEinval);
        return e2::kEinval;
    }
    const bool trunc = count == kTruncate;
    const uint32_t max_read = trunc ? std::min(dstsz, e2::kStringLimit)
                                    : std::min(count, std::min(dstsz, e2::kStringLimit));
    std::string text;
    const e2::Text rd = e2::read_narrow(g.mem, src, max_read, text);
    if (rd == e2::Text::unreadable) {
        clear_c0(g, dst);
        e2::fail(g, st, e2::kEinval);
        return e2::kEinval;
    }
    if (rd == e2::Text::ok) {
        const uint32_t need = static_cast<uint32_t>(text.size() + 1u);
        if (!e2::writable(g.mem, dst, need)) {
            clear_c0(g, dst);
            e2::fail(g, st, e2::kEinval);
            return e2::kEinval;
        }
        g.mem.write_bytes(dst, text.c_str(), need);
        return 0u;
    }
    if (trunc) {
        if (dstsz > e2::kStringLimit || !e2::writable(g.mem, dst, dstsz)) {
            clear_c0(g, dst);
            e2::fail(g, st, e2::kEinval);
            return e2::kEinval;
        }
        if (dstsz > 1u) g.mem.write_bytes(dst, text.data(), dstsz - 1u);
        g.mem.w8(dst + dstsz - 1u, 0u);
        return kStruncate;
    }
    if (count < dstsz && count <= e2::kStringLimit) {
        if (!e2::writable(g.mem, dst, count + 1u)) {
            clear_c0(g, dst);
            e2::fail(g, st, e2::kEinval);
            return e2::kEinval;
        }
        g.mem.write_bytes(dst, text.data(), count);
        g.mem.w8(dst + count, 0u);
        return 0u;
    }
    clear_c0(g, dst);
    const uint32_t err = dstsz <= e2::kStringLimit ? e2::kErange : e2::kEinval;
    e2::fail(g, st, err);
    return err;
}

inline uint32_t wcscpy_s_route(Guest& g, e2::State& st, Cpu& c) {
    const uint32_t dst = c.arg(0), dstsz = c.arg(1), src = c.arg(2);
    if (dst == 0u || dstsz == 0u) {
        e2::fail(g, st, e2::kEinval);
        return e2::kEinval;
    }
    if (src == 0u) {
        clear_w0(g, dst);
        e2::fail(g, st, e2::kEinval);
        return e2::kEinval;
    }
    std::u16string text;
    const e2::Text rd = e3::read_wide(g.mem, src, std::min(dstsz, e2::kStringLimit), text);
    if (rd == e2::Text::unreadable) {
        clear_w0(g, dst);
        e2::fail(g, st, e2::kEinval);
        return e2::kEinval;
    }
    if (rd == e2::Text::truncated) {
        clear_w0(g, dst);
        const uint32_t err = dstsz <= e2::kStringLimit ? e2::kErange : e2::kEinval;
        e2::fail(g, st, err);
        return err;
    }
    if (!wide_writable(g.mem, dst, static_cast<uint64_t>(text.size()) + 1ull)) {
        clear_w0(g, dst);
        e2::fail(g, st, e2::kEinval);
        return e2::kEinval;
    }
    e3::put_wide(g.mem, dst, text);
    return 0u;
}

inline uint32_t wcscat_s_route(Guest& g, e2::State& st, Cpu& c) {
    const uint32_t dst = c.arg(0), dstsz = c.arg(1), src = c.arg(2);
    if (dst == 0u || dstsz == 0u) {
        e2::fail(g, st, e2::kEinval);
        return e2::kEinval;
    }
    if (src == 0u) {
        clear_w0(g, dst);
        e2::fail(g, st, e2::kEinval);
        return e2::kEinval;
    }
    std::u16string existing;
    if (e3::read_wide(g.mem, dst, std::min(dstsz, e2::kStringLimit), existing) != e2::Text::ok) {
        clear_w0(g, dst);
        e2::fail(g, st, e2::kEinval);
        return e2::kEinval;
    }
    const uint32_t avail = dstsz - static_cast<uint32_t>(existing.size());
    std::u16string add;
    const e2::Text rd = e3::read_wide(g.mem, src, std::min(avail, e2::kStringLimit), add);
    if (rd == e2::Text::unreadable) {
        clear_w0(g, dst);
        e2::fail(g, st, e2::kEinval);
        return e2::kEinval;
    }
    if (rd == e2::Text::truncated) {
        clear_w0(g, dst);
        const uint32_t err = avail <= e2::kStringLimit ? e2::kErange : e2::kEinval;
        e2::fail(g, st, err);
        return err;
    }
    uint32_t at = 0u;
    if (!e3::unit_address(dst, existing.size(), at) ||
        !wide_writable(g.mem, at, static_cast<uint64_t>(add.size()) + 1ull)) {
        clear_w0(g, dst);
        e2::fail(g, st, e2::kEinval);
        return e2::kEinval;
    }
    e3::put_wide(g.mem, at, add);
    return 0u;
}

inline uint32_t wcsncpy_s_route(Guest& g, e2::State& st, Cpu& c) {
    const uint32_t dst = c.arg(0), dstsz = c.arg(1), src = c.arg(2), count = c.arg(3);
    if (count == 0u && dst == 0u && dstsz == 0u) return 0u;
    if (dst == 0u || dstsz == 0u) {
        e2::fail(g, st, e2::kEinval);
        return e2::kEinval;
    }
    if (count == 0u) {
        if (!e2::writable(g.mem, dst, 2u)) {
            e2::fail(g, st, e2::kEinval);
            return e2::kEinval;
        }
        g.mem.w(dst, 0u, 2u);
        return 0u;
    }
    if (src == 0u) {
        clear_w0(g, dst);
        e2::fail(g, st, e2::kEinval);
        return e2::kEinval;
    }
    const bool trunc = count == kTruncate;
    const uint32_t max_read = trunc ? std::min(dstsz, e2::kStringLimit)
                                    : std::min(count, std::min(dstsz, e2::kStringLimit));
    std::u16string text;
    const e2::Text rd = e3::read_wide(g.mem, src, max_read, text);
    if (rd == e2::Text::unreadable) {
        clear_w0(g, dst);
        e2::fail(g, st, e2::kEinval);
        return e2::kEinval;
    }
    if (rd == e2::Text::ok) {
        if (!wide_writable(g.mem, dst, static_cast<uint64_t>(text.size()) + 1ull)) {
            clear_w0(g, dst);
            e2::fail(g, st, e2::kEinval);
            return e2::kEinval;
        }
        e3::put_wide(g.mem, dst, text);
        return 0u;
    }
    if (trunc) {
        if (dstsz > e2::kStringLimit || !wide_writable(g.mem, dst, dstsz)) {
            clear_w0(g, dst);
            e2::fail(g, st, e2::kEinval);
            return e2::kEinval;
        }
        text.resize(dstsz - 1u);
        e3::put_wide(g.mem, dst, text);
        return kStruncate;
    }
    if (count < dstsz && count <= e2::kStringLimit) {
        if (!wide_writable(g.mem, dst, static_cast<uint64_t>(count) + 1ull)) {
            clear_w0(g, dst);
            e2::fail(g, st, e2::kEinval);
            return e2::kEinval;
        }
        text.resize(count);
        e3::put_wide(g.mem, dst, text);
        return 0u;
    }
    clear_w0(g, dst);
    const uint32_t err = dstsz <= e2::kStringLimit ? e2::kErange : e2::kEinval;
    e2::fail(g, st, err);
    return err;
}

inline uint32_t wcsncat_s_route(Guest& g, e2::State& st, Cpu& c) {
    const uint32_t dst = c.arg(0), dstsz = c.arg(1), src = c.arg(2), count = c.arg(3);
    if (count == 0u && dst == 0u && dstsz == 0u) return 0u;
    if (dst == 0u || dstsz == 0u) {
        e2::fail(g, st, e2::kEinval);
        return e2::kEinval;
    }
    std::u16string existing;
    if (e3::read_wide(g.mem, dst, std::min(dstsz, e2::kStringLimit), existing) != e2::Text::ok) {
        clear_w0(g, dst);
        e2::fail(g, st, e2::kEinval);
        return e2::kEinval;
    }
    if (count == 0u) return 0u;
    if (src == 0u) {
        clear_w0(g, dst);
        e2::fail(g, st, e2::kEinval);
        return e2::kEinval;
    }
    const uint32_t avail = dstsz - static_cast<uint32_t>(existing.size());
    uint32_t at = 0u;
    if (!e3::unit_address(dst, existing.size(), at)) {
        clear_w0(g, dst);
        e2::fail(g, st, e2::kEinval);
        return e2::kEinval;
    }
    const bool trunc = count == kTruncate;
    const uint32_t max_read = trunc ? std::min(avail, e2::kStringLimit)
                                    : std::min(count, std::min(avail, e2::kStringLimit));
    std::u16string add;
    const e2::Text rd = e3::read_wide(g.mem, src, max_read, add);
    if (rd == e2::Text::unreadable) {
        clear_w0(g, dst);
        e2::fail(g, st, e2::kEinval);
        return e2::kEinval;
    }
    if (rd == e2::Text::ok) {
        if (!wide_writable(g.mem, at, static_cast<uint64_t>(add.size()) + 1ull)) {
            clear_w0(g, dst);
            e2::fail(g, st, e2::kEinval);
            return e2::kEinval;
        }
        e3::put_wide(g.mem, at, add);
        return 0u;
    }
    if (trunc) {
        if (avail > e2::kStringLimit || !wide_writable(g.mem, at, avail)) {
            clear_w0(g, dst);
            e2::fail(g, st, e2::kEinval);
            return e2::kEinval;
        }
        add.resize(avail - 1u);
        e3::put_wide(g.mem, at, add);
        return kStruncate;
    }
    if (count < avail && count <= e2::kStringLimit) {
        if (!wide_writable(g.mem, at, static_cast<uint64_t>(count) + 1ull)) {
            clear_w0(g, dst);
            e2::fail(g, st, e2::kEinval);
            return e2::kEinval;
        }
        add.resize(count);
        e3::put_wide(g.mem, at, add);
        return 0u;
    }
    clear_w0(g, dst);
    const uint32_t err = avail <= e2::kStringLimit ? e2::kErange : e2::kEinval;
    e2::fail(g, st, err);
    return err;
}

inline uint32_t wmakepath_s_route(Guest& g, e2::State& st, Cpu& c) {
    const uint32_t dst = c.arg(0), cap = c.arg(1);
    if (dst == 0u || cap == 0u) {
        e2::fail(g, st, e2::kEinval);
        return e2::kEinval;
    }
    auto read_opt = [&](uint32_t ptr, std::u16string& out) -> bool {
        out.clear();
        if (ptr == 0u) return true;
        return e3::read_wide(g.mem, ptr, e2::kPathLimit * 4u, out) == e2::Text::ok;
    };
    std::u16string drive, dir, fname, ext;
    if (!read_opt(c.arg(2), drive) || !read_opt(c.arg(3), dir) ||
        !read_opt(c.arg(4), fname) || !read_opt(c.arg(5), ext)) {
        clear_w0(g, dst);
        e2::fail(g, st, e2::kEinval);
        return e2::kEinval;
    }
    std::u16string out;
    if (!drive.empty()) {
        out.push_back(drive[0]);
        out.push_back(u':');
    }
    if (!dir.empty()) {
        out += dir;
        if (dir.back() != u'\\' && dir.back() != u'/') out.push_back(u'\\');
    }
    out += fname;
    if (!ext.empty()) {
        if (ext[0] != u'.') out.push_back(u'.');
        out += ext;
    }
    const uint64_t need = static_cast<uint64_t>(out.size()) + 1ull;
    if (need > cap) {
        clear_w0(g, dst);
        e2::fail(g, st, e2::kErange);
        return e2::kErange;
    }
    if (!wide_writable(g.mem, dst, need)) {
        clear_w0(g, dst);
        e2::fail(g, st, e2::kEinval);
        return e2::kEinval;
    }
    e3::put_wide(g.mem, dst, out);
    return 0u;
}

inline uint32_t wsplitpath_s_route(Guest& g, e2::State& st, Cpu& c) {
    struct OutPair { uint32_t ptr, len; };
    const OutPair pairs[4] = {
        {c.arg(1), c.arg(2)}, {c.arg(3), c.arg(4)}, {c.arg(5), c.arg(6)}, {c.arg(7), c.arg(8)}};
    auto clear_pairs = [&]() {
        for (const OutPair& p : pairs) {
            if (p.ptr != 0u && p.len != 0u) clear_w0(g, p.ptr);
        }
    };
    const uint32_t path_ptr = c.arg(0);
    if (path_ptr == 0u) {
        clear_pairs();
        e2::fail(g, st, e2::kEinval);
        return e2::kEinval;
    }
    for (const OutPair& p : pairs) {
        if ((p.ptr == 0u) != (p.len == 0u)) {
            clear_pairs();
            e2::fail(g, st, e2::kEinval);
            return e2::kEinval;
        }
    }
    std::u16string path;
    if (e3::read_wide(g.mem, path_ptr, e2::kPathLimit * 4u, path) != e2::Text::ok) {
        clear_pairs();
        e2::fail(g, st, e2::kEinval);
        return e2::kEinval;
    }
    auto is_slash = [](char16_t ch) { return ch == u'\\' || ch == u'/'; };
    const std::u16string drive =
        (path.size() >= 2u && is_ascii_letter(path[0]) && path[1] == u':') ? path.substr(0u, 2u) : std::u16string();
    const size_t at = drive.size();
    size_t last_slash = std::u16string::npos;
    for (size_t i = at; i < path.size(); ++i) if (is_slash(path[i])) last_slash = i;
    const size_t file_start = last_slash == std::u16string::npos ? at : last_slash + 1u;
    const std::u16string dir = path.substr(at, file_start - at);
    const size_t dot = path.rfind(u'.');
    const bool has_ext = dot != std::u16string::npos && dot >= file_start;
    const std::u16string fname = path.substr(file_start, (has_ext ? dot : path.size()) - file_start);
    const std::u16string ext = has_ext ? path.substr(dot) : std::u16string();
    const std::u16string* const parts[4] = {&drive, &dir, &fname, &ext};

    for (size_t i = 0u; i < 4u; ++i) {
        if (pairs[i].ptr == 0u) continue;
        if (static_cast<uint64_t>(parts[i]->size()) + 1ull > pairs[i].len) {
            clear_pairs();
            e2::fail(g, st, e2::kErange);
            return e2::kErange;
        }
    }
    for (size_t i = 0u; i < 4u; ++i) {
        if (pairs[i].ptr == 0u) continue;
        if (!wide_writable(g.mem, pairs[i].ptr, static_cast<uint64_t>(parts[i]->size()) + 1ull)) {
            clear_pairs();
            e2::fail(g, st, e2::kEinval);
            return e2::kEinval;
        }
    }
    for (size_t i = 0u; i < 4u; ++i) {
        if (pairs[i].ptr != 0u) e3::put_wide(g.mem, pairs[i].ptr, *parts[i]);
    }
    return 0u;
}

// ---- bounded printf formatter ----

inline bool format_float_piece(const std::string& flags, uint32_t width, int64_t prec, char conv,
                               double value, std::string& piece) {
    char spec[64];
    int nspec = 0;
    spec[nspec++] = '%';
    for (char f : flags) {
        if (nspec < 16) spec[nspec++] = f;
    }
    if (width != 0u) nspec += std::snprintf(spec + nspec, sizeof spec - static_cast<size_t>(nspec), "%u", width);
    if (prec >= 0) {
        nspec += std::snprintf(spec + nspec, sizeof spec - static_cast<size_t>(nspec), ".%lld",
                               static_cast<long long>(prec));
    }
    spec[nspec++] = conv;
    spec[nspec] = '\0';

    const size_t initial = std::max<size_t>(512u, static_cast<size_t>(width) +
                                                      static_cast<size_t>(prec > 0 ? prec : 0) + 128u);
    std::vector<char> buf(std::min<size_t>(initial, kOutputLimit + 1u));
    const int n = std::snprintf(buf.data(), buf.size(), spec, value);
    if (n < 0) return false;
    if (static_cast<size_t>(n) >= buf.size()) {
        const size_t need = static_cast<size_t>(n) + 1u;
        if (need > kOutputLimit + 1u) return false;
        buf.resize(need);
        const int n2 = std::snprintf(buf.data(), buf.size(), spec, value);
        if (n2 < 0 || static_cast<size_t>(n2) >= buf.size()) return false;
        piece.assign(buf.data(), static_cast<size_t>(n2));
        return true;
    }
    piece.assign(buf.data(), static_cast<size_t>(n));
    return true;
}

inline bool format_core(Guest& g, e2::State& st, const std::u16string& fmt,
                        const std::function<uint32_t()>& next_arg, bool wide_mode, bool secure,
                        std::u16string& out) {
    out.clear();
    const size_t n = fmt.size();
    try {
        for (size_t i = 0u; i < n;) {
            if (out.size() > kOutputLimit) {
                e2::fail(g, st, e2::kEinval);
                return false;
            }
            const char16_t ch = fmt[i++];
            if (ch != u'%') {
                out.push_back(ch);
                continue;
            }
            if (i >= n) {
                if (secure) {
                    e2::fail(g, st, e2::kEinval);
                    return false;
                }
                break;
            }
            if (fmt[i] == u'%') {
                out.push_back(u'%');
                ++i;
                continue;
            }

            std::string flags;
            while (i < n && (fmt[i] == u'-' || fmt[i] == u'+' || fmt[i] == u' ' || fmt[i] == u'#' || fmt[i] == u'0')) {
                const char fc = static_cast<char>(fmt[i++]);
                if (flags.find(fc) == std::string::npos) flags.push_back(fc);
            }
            bool left = flags.find('-') != std::string::npos;

            uint32_t width = 0u;
            if (i < n && fmt[i] == u'*') {
                ++i;
                const int64_t w = static_cast<int64_t>(e2::as_i32(next_arg()));
                const int64_t mag = w < 0 ? -w : w;
                if (mag > static_cast<int64_t>(kWidthCap)) {
                    e2::fail(g, st, e2::kEinval);
                    return false;
                }
                if (w < 0 && !left) {
                    left = true;
                    flags.push_back('-');
                }
                width = static_cast<uint32_t>(mag);
            } else {
                while (i < n && fmt[i] >= u'0' && fmt[i] <= u'9') {
                    width = width * 10u + static_cast<uint32_t>(fmt[i++] - u'0');
                    if (width > kWidthCap) {
                        e2::fail(g, st, e2::kEinval);
                        return false;
                    }
                }
            }

            int64_t prec = -1;
            if (i < n && fmt[i] == u'.') {
                ++i;
                prec = 0;
                if (i < n && fmt[i] == u'*') {
                    ++i;
                    const int64_t p = static_cast<int64_t>(e2::as_i32(next_arg()));
                    if (p > static_cast<int64_t>(kWidthCap)) {
                        e2::fail(g, st, e2::kEinval);
                        return false;
                    }
                    prec = p < 0 ? -1 : p;
                } else {
                    while (i < n && fmt[i] >= u'0' && fmt[i] <= u'9') {
                        prec = prec * 10 + static_cast<int64_t>(fmt[i++] - u'0');
                        if (prec > static_cast<int64_t>(kWidthCap)) {
                            e2::fail(g, st, e2::kEinval);
                            return false;
                        }
                    }
                }
            }

            std::string len;
            if (i < n) {
                const char16_t lc = fmt[i];
                if (lc == u'h') {
                    ++i;
                    len = "h";
                    if (i < n && fmt[i] == u'h') {
                        ++i;
                        len = "hh";
                    }
                } else if (lc == u'l') {
                    ++i;
                    len = "l";
                    if (i < n && fmt[i] == u'l') {
                        ++i;
                        len = "ll";
                    }
                } else if (lc == u'L') {
                    ++i;
                    len = "L";
                } else if (lc == u'w') {
                    ++i;
                    len = "w";
                } else if (lc == u'z' || lc == u't') {
                    ++i;
                    len = "z";
                } else if (lc == u'j') {
                    ++i;
                    len = "ll";
                } else if (lc == u'I') {
                    ++i;
                    if (i + 1u < n && fmt[i] == u'6' && fmt[i + 1u] == u'4') {
                        i += 2u;
                        len = "I64";
                    } else if (i + 1u < n && fmt[i] == u'3' && fmt[i + 1u] == u'2') {
                        i += 2u;
                        len.clear();
                    } else {
                        len = "z";
                    }
                }
            }

            if (i >= n) {
                if (secure) {
                    e2::fail(g, st, e2::kEinval);
                    return false;
                }
                break;
            }
            const char16_t conv = fmt[i++];

            auto append_padded = [&](std::u16string body) -> bool {
                if (body.size() < width) {
                    const std::u16string fill(width - body.size(), u' ');
                    body = left ? body + fill : fill + body;
                }
                if (out.size() + body.size() > kOutputLimit) {
                    e2::fail(g, st, e2::kEinval);
                    return false;
                }
                out += body;
                return true;
            };

            if (conv == u'n') {
                if (secure) {
                    e2::fail(g, st, e2::kEinval);
                    return false;
                }
                const uint32_t dst = next_arg();
                const uint32_t width_bytes =
                    len == "hh" ? 1u : len == "h" ? 2u : (len == "ll" || len == "I64") ? 8u : 4u;
                if (!e2::writable(g.mem, dst, width_bytes)) {
                    e2::fail(g, st, e2::kEinval);
                    return false;
                }
                const uint64_t count = static_cast<uint64_t>(out.size());
                if (width_bytes == 1u) g.mem.w8(dst, static_cast<uint8_t>(count & 0xffull));
                else if (width_bytes == 2u) g.mem.w(dst, static_cast<uint32_t>(count & 0xffffull), 2u);
                else if (width_bytes == 8u) g.mem.w64(dst, count);
                else g.mem.w32(dst, static_cast<uint32_t>(count & 0xffffffffull));
            } else if (conv == u's' || conv == u'S') {
                const bool is_wide_arg = wide_mode
                                             ? ((conv == u's' && len != "h") || (conv == u'S' && (len == "l" || len == "w")))
                                             : ((conv == u's' && (len == "l" || len == "w")) || (conv == u'S' && len != "h"));
                const uint32_t ptr = next_arg();
                std::u16string body;
                if (ptr == 0u) {
                    body = u"(null)";
                    if (prec >= 0 && body.size() > static_cast<size_t>(prec)) body.resize(static_cast<size_t>(prec));
                } else {
                    const uint32_t limit = prec >= 0 ? static_cast<uint32_t>(prec) : kFormatLimit;
                    if (is_wide_arg) {
                        const e2::Text rd = e3::read_wide(g.mem, ptr, limit, body);
                        if (rd == e2::Text::unreadable || (rd == e2::Text::truncated && prec < 0)) {
                            e2::fail(g, st, e2::kEinval);
                            return false;
                        }
                        if (!wide_mode) {
                            for (char16_t u : body) {
                                if (static_cast<uint32_t>(u) > 0xffu) {
                                    e2::fail(g, st, kEilseq);
                                    return false;
                                }
                            }
                        }
                    } else {
                        std::string bytes;
                        const e2::Text rd = e2::read_narrow(g.mem, ptr, limit, bytes);
                        if (rd == e2::Text::unreadable || (rd == e2::Text::truncated && prec < 0)) {
                            e2::fail(g, st, e2::kEinval);
                            return false;
                        }
                        body = e3::wide_of(bytes);
                    }
                }
                if (!append_padded(std::move(body))) return false;
            } else if (conv == u'c' || conv == u'C') {
                const bool is_wide_arg = wide_mode
                                             ? ((conv == u'c' && len != "h") || (conv == u'C' && (len == "l" || len == "w")))
                                             : ((conv == u'c' && (len == "l" || len == "w")) || (conv == u'C' && len != "h"));
                const uint32_t raw = next_arg();
                const uint32_t unit = is_wide_arg ? (raw & 0xffffu) : (raw & 0xffu);
                if (!wide_mode && unit > 0xffu) {
                    e2::fail(g, st, kEilseq);
                    return false;
                }
                if (!append_padded(std::u16string(1u, static_cast<char16_t>(unit)))) return false;
            } else if (std::u16string(u"diuoxXp").find(conv) != std::u16string::npos) {
                std::string spec = "%" + flags;
                if (width != 0u) spec += std::to_string(width);
                if (prec >= 0) spec += "." + std::to_string(prec);
                if (len != "w" && len != "L") spec += len;
                spec.push_back(static_cast<char>(conv));
                const std::string piece = g.format(Guest::FmtArgs{next_arg}, spec);
                if (out.size() + piece.size() > kOutputLimit) {
                    e2::fail(g, st, e2::kEinval);
                    return false;
                }
                out += e3::wide_of(piece);
            } else if (std::u16string(u"fFeEgG").find(conv) != std::u16string::npos) {
                const uint32_t lo = next_arg();
                const uint32_t hi = next_arg();
                const uint64_t bits = static_cast<uint64_t>(lo) | (static_cast<uint64_t>(hi) << 32);
                double val = 0.0;
                std::memcpy(&val, &bits, sizeof val);
                std::string piece;
                if (!format_float_piece(flags, width, prec, static_cast<char>(conv), val, piece) ||
                    out.size() + piece.size() > kOutputLimit) {
                    e2::fail(g, st, e2::kEinval);
                    return false;
                }
                out += e3::wide_of(piece);
            } else {
                if (secure) {
                    e2::fail(g, st, e2::kEinval);
                    return false;
                }
                if (out.size() + 2u > kOutputLimit) {
                    e2::fail(g, st, e2::kEinval);
                    return false;
                }
                out.push_back(u'%');
                out.push_back(conv);
            }
        }
    } catch (const VaFault&) {
        e2::fail(g, st, e2::kEinval);
        return false;
    }
    return out.size() <= kOutputLimit;
}

inline std::function<uint32_t()> stack_reader(Cpu& c, unsigned first_arg) {
    auto slot = std::make_shared<unsigned>(first_arg);
    return [&c, slot]() -> uint32_t {
        uint32_t v = 0u;
        if (!read_stack_slot(c, (*slot)++, v)) throw VaFault{};
        return v;
    };
}

inline std::function<uint32_t()> va_reader(Guest& g, uint32_t ap) {
    auto cursor = std::make_shared<uint32_t>(ap);
    return [&g, cursor]() -> uint32_t {
        if (*cursor == 0u || !e2::readable(g.mem, *cursor, 4u)) throw VaFault{};
        const uint32_t v = g.mem.r32(*cursor);
        if (uint64_t(*cursor) + 4ull > 0x100000000ull) *cursor = 0u;
        else *cursor += 4u;
        return v;
    };
}

inline uint32_t sprintf_s_core(Guest& g, e2::State& st, uint32_t dst, uint32_t size, uint32_t fmt_ptr,
                               const std::function<uint32_t()>& next_arg) {
    if (dst == 0u || size == 0u || fmt_ptr == 0u) {
        if (dst != 0u && size != 0u) clear_c0(g, dst);
        e2::fail(g, st, e2::kEinval);
        return e2::kFail;
    }
    std::string fmt;
    if (e2::read_narrow(g.mem, fmt_ptr, kFormatLimit, fmt) != e2::Text::ok) {
        clear_c0(g, dst);
        e2::fail(g, st, e2::kEinval);
        return e2::kFail;
    }
    std::u16string wide_out;
    if (!format_core(g, st, e3::wide_of(fmt), next_arg, false, true, wide_out)) {
        clear_c0(g, dst);
        return e2::kFail;
    }
    std::string out;
    if (!e3::narrow_of(wide_out, out)) {
        clear_c0(g, dst);
        e2::fail(g, st, kEilseq);
        return e2::kFail;
    }
    const uint64_t need = static_cast<uint64_t>(out.size()) + 1ull;
    if (need > size) {
        clear_c0(g, dst);
        e2::fail(g, st, e2::kErange);
        return e2::kFail;
    }
    if (!e2::writable(g.mem, dst, static_cast<uint32_t>(need))) {
        clear_c0(g, dst);
        e2::fail(g, st, e2::kEinval);
        return e2::kFail;
    }
    g.mem.write_bytes(dst, out.c_str(), static_cast<uint32_t>(need));
    return static_cast<uint32_t>(out.size());
}

inline uint32_t swprintf_s_route(Guest& g, e2::State& st, Cpu& c) {
    const uint32_t dst = c.arg(0), size = c.arg(1), fmt_ptr = c.arg(2);
    if (dst == 0u || size == 0u || fmt_ptr == 0u) {
        if (dst != 0u && size != 0u) clear_w0(g, dst);
        e2::fail(g, st, e2::kEinval);
        return e2::kFail;
    }
    std::u16string fmt, out;
    if (e3::read_wide(g.mem, fmt_ptr, kFormatLimit, fmt) != e2::Text::ok) {
        clear_w0(g, dst);
        e2::fail(g, st, e2::kEinval);
        return e2::kFail;
    }
    if (!format_core(g, st, fmt, stack_reader(c, 3u), true, true, out)) {
        clear_w0(g, dst);
        return e2::kFail;
    }
    const uint64_t need = static_cast<uint64_t>(out.size()) + 1ull;
    if (need > size) {
        clear_w0(g, dst);
        e2::fail(g, st, e2::kErange);
        return e2::kFail;
    }
    if (!wide_writable(g.mem, dst, need)) {
        clear_w0(g, dst);
        e2::fail(g, st, e2::kEinval);
        return e2::kFail;
    }
    e3::put_wide(g.mem, dst, out);
    return static_cast<uint32_t>(out.size());
}

inline uint32_t snwprintf_s_route(Guest& g, e2::State& st, Cpu& c) {
    const uint32_t dst = c.arg(0), size = c.arg(1), count = c.arg(2), fmt_ptr = c.arg(3);
    if (dst == 0u || size == 0u || fmt_ptr == 0u) {
        if (dst != 0u && size != 0u) clear_w0(g, dst);
        e2::fail(g, st, e2::kEinval);
        return e2::kFail;
    }
    if (count == 0u) {
        if (!e2::writable(g.mem, dst, 2u)) {
            e2::fail(g, st, e2::kEinval);
            return e2::kFail;
        }
        g.mem.w(dst, 0u, 2u);
        return 0u;
    }
    std::u16string fmt, out;
    if (e3::read_wide(g.mem, fmt_ptr, kFormatLimit, fmt) != e2::Text::ok) {
        clear_w0(g, dst);
        e2::fail(g, st, e2::kEinval);
        return e2::kFail;
    }
    if (!format_core(g, st, fmt, stack_reader(c, 4u), true, true, out)) {
        clear_w0(g, dst);
        return e2::kFail;
    }
    const size_t len = out.size();
    if (count == kTruncate) {
        if (len < size) {
            if (!wide_writable(g.mem, dst, static_cast<uint64_t>(len) + 1ull)) {
                clear_w0(g, dst);
                e2::fail(g, st, e2::kEinval);
                return e2::kFail;
            }
            e3::put_wide(g.mem, dst, out);
            return static_cast<uint32_t>(len);
        }
        if (!wide_writable(g.mem, dst, size)) {
            clear_w0(g, dst);
            e2::fail(g, st, e2::kEinval);
            return e2::kFail;
        }
        out.resize(size - 1u);
        e3::put_wide(g.mem, dst, out);
        return e2::kFail;
    }
    if (len <= count && len < size) {
        if (!wide_writable(g.mem, dst, static_cast<uint64_t>(len) + 1ull)) {
            clear_w0(g, dst);
            e2::fail(g, st, e2::kEinval);
            return e2::kFail;
        }
        e3::put_wide(g.mem, dst, out);
        return static_cast<uint32_t>(len);
    }
    if (count < size && len > count) {
        if (!wide_writable(g.mem, dst, static_cast<uint64_t>(count) + 1ull)) {
            clear_w0(g, dst);
            e2::fail(g, st, e2::kEinval);
            return e2::kFail;
        }
        out.resize(count);
        e3::put_wide(g.mem, dst, out);
        return e2::kFail;
    }
    clear_w0(g, dst);
    e2::fail(g, st, e2::kErange);
    return e2::kFail;
}

inline uint32_t fwprintf_route(Guest& g, e2::State& st, Cpu& c) {
    const uint32_t stream = c.arg(0), fmt_ptr = c.arg(1);
    const int index = g.file_index(stream);
    if (index < 1) {
        e2::fail(g, st, stream == 0u ? e2::kEinval : e2::kEbadf, stream == 0u ? 87u : 6u);
        return e2::kFail;
    }
    std::u16string fmt, out;
    if (fmt_ptr == 0u || e3::read_wide(g.mem, fmt_ptr, kFormatLimit, fmt) != e2::Text::ok) {
        e2::fail(g, st, e2::kEinval);
        return e2::kFail;
    }
    if (!format_core(g, st, fmt, stack_reader(c, 2u), true, false, out)) return e2::kFail;
    std::string narrow;
    if (!e3::narrow_of(out, narrow)) {
        e2::fail(g, st, kEilseq);
        return e2::kFail;
    }
    g.emit(index, narrow);
    return static_cast<uint32_t>(out.size());
}

// ---- stdio and fail-closed routes ----

inline uint32_t putws_route(Guest& g, e2::State& st, Cpu& c) {
    std::u16string wide;
    if (!e3::wide_arg(g, st, c.arg(0), wide)) return e3::kWeof;
    std::string narrow;
    if (!e3::narrow_of(wide, narrow)) {
        e2::fail(g, st, kEilseq);
        return e3::kWeof;
    }
    narrow.push_back('\n');
    g.emit(1, narrow);
    return 0u;
}

inline uint32_t fputws_route(Guest& g, e2::State& st, Cpu& c) {
    const uint32_t stream = c.arg(1);
    const int index = g.file_index(stream);
    if (index < 1) {
        e2::fail(g, st, stream == 0u ? e2::kEinval : e2::kEbadf, stream == 0u ? 87u : 6u);
        return e3::kWeof;
    }
    std::u16string wide;
    if (!e3::wide_arg(g, st, c.arg(0), wide)) return e3::kWeof;
    std::string narrow;
    if (!e3::narrow_of(wide, narrow)) {
        e2::fail(g, st, kEilseq);
        return e3::kWeof;
    }
    g.emit(index, narrow);
    return 0u;
}

inline uint32_t system_route(Guest& g, e2::State& st, Cpu& c) {
    const uint32_t cmd = c.arg(0);
    if (cmd == 0u) return 0u;
    std::string text;
    if (e2::read_narrow(g.mem, cmd, e2::kStringLimit, text) == e2::Text::unreadable) {
        e2::fail(g, st, e2::kEinval, 87u);
        return e2::kFail;
    }
    e2::fail(g, st, e2::kEacces, 5u);
    return e2::kFail;
}

inline uint32_t tmpnam_route(Guest& g, e2::State& st, Cpu& c) {
    const uint32_t dst = c.arg(0);
    if (dst != 0u) {
        if (!e2::writable(g.mem, dst, 1u)) {
            e2::fail(g, st, e2::kEinval);
            return 0u;
        }
        g.mem.w8(dst, 0u);
    }
    e2::fail(g, st, e2::kEacces, 5u);
    return 0u;
}

inline uint32_t fscanf_route(Guest& g, e2::State& st, Cpu& c) {
    const uint32_t stream = c.arg(0), fmt_ptr = c.arg(1);
    if (g.file_index(stream) != 0) {
        e2::fail(g, st, stream == 0u ? e2::kEinval : e2::kEbadf, stream == 0u ? 87u : 6u);
        return e2::kEof;
    }
    std::string fmt;
    if (fmt_ptr == 0u || e2::read_narrow(g.mem, fmt_ptr, kFormatLimit, fmt) != e2::Text::ok) {
        e2::fail(g, st, e2::kEinval);
        return e2::kEof;
    }
    return e2::kEof;
}

inline uint32_t dup_route(Guest& g, e2::State& st, Cpu& c) {
    const int32_t fd = e2::as_i32(c.arg(0));
    if (fd < 0 || (fd > 2 && st.fds.count(static_cast<uint32_t>(fd)) == 0u)) {
        e2::fail(g, st, e2::kEbadf, 6u);
        return e2::kFail;
    }
    e2::fail(g, st, e2::kEnosys, 120u);
    return e2::kFail;
}

inline uint32_t undname_route(Guest& g, e2::State& st, Cpu& c) {
    const uint32_t dst = c.arg(0), mangled = c.arg(1);
    const int32_t len = e2::as_i32(c.arg(2));
    if (dst != 0u && len > 0) clear_c0(g, dst);
    if (mangled == 0u || len < 0 || (dst != 0u && len == 0)) {
        e2::fail(g, st, e2::kEinval, 87u);
        return 0u;
    }
    e2::fail(g, st, e2::kEnosys, 120u);
    return 0u;
}

// ---- registration ----

inline Report register_routes(Guest& g) {
    Report report;
    const std::shared_ptr<e2::State> st = e2::state_for(g);
    auto bound = [&g](const char* name) {
        const std::pair<std::string, std::string> key(kDll, Registry::key_sym(name));
        return g.reg.map.count(key) != 0u || g.reg.data.count(key) != 0u;
    };
    auto route = [&g, &report, &bound](const char* name, unsigned argc, std::function<uint32_t(Cpu&)> body) {
        if (bound(name)) {
            ++report.skipped;
            return;
        }
        g.reg.add(kDll, name, Conv::Cdecl, argc, std::move(body));
        ++report.added;
    };

    // C++ array new/delete (2)
    route("??_U@YAPAXI@Z", 1u, [&g, st](Cpu& c) -> uint32_t { return new_array_route(g, *st, c); });
    route("??_V@YAXPAX@Z", 1u, [&g](Cpu& c) -> uint32_t {
        if (c.arg(0) != 0u) g.heap.release(c.arg(0));
        return 0u;
    });

    // float conversion and math (3)
    route("_ftol2", 0u, [](Cpu& c) -> uint32_t { return e2::ftol_route(c); });
    route("_ftol2_sse", 0u, [](Cpu& c) -> uint32_t { return e2::ftol_route(c); });
    route("tanh", 2u, [](Cpu& c) -> uint32_t { return e2::return_double(c, std::tanh(e2::arg_double(c, 0u))); });

    // 64-bit time (4)
    route("_time64", 1u, [&g, st](Cpu& c) -> uint32_t { return time64_route(g, *st, c); });
    route("_gmtime64", 1u, [&g, st](Cpu& c) -> uint32_t { return gmtime64_route(g, *st, c); });
    route("_localtime64", 1u, [&g, st](Cpu& c) -> uint32_t { return gmtime64_route(g, *st, c); });
    route("_mktime64", 1u, [&g, st](Cpu& c) -> uint32_t { return mktime64_route(g, *st, c); });

    // filesystem, cwd and environment (7)
    route("_stat64", 2u, [&g, st](Cpu& c) -> uint32_t {
        std::string path;
        return e2::read_path(g, *st, c.arg(0), path) ? stat64_core(g, *st, path, c.arg(1)) : e2::kFail;
    });
    route("_wstat64", 2u, [&g, st](Cpu& c) -> uint32_t {
        std::string path;
        return e3::read_wpath(g, *st, c.arg(0), path) ? stat64_core(g, *st, path, c.arg(1)) : e2::kFail;
    });
    route("_chmod", 2u, [&g, st](Cpu& c) -> uint32_t { return chmod_route(g, *st, c); });
    route("_wrename", 2u, [&g, st](Cpu& c) -> uint32_t { return wrename_route(g, *st, c); });
    route("_wsopen", 4u, [&g, st](Cpu& c) -> uint32_t { return wsopen_route(g, *st, c); });
    route("_wgetcwd", 2u, [&g, st](Cpu& c) -> uint32_t { return wgetcwd_route(g, *st, c); });
    route("_wgetenv", 1u, [&g, st](Cpu& c) -> uint32_t { return wgetenv_route(g, *st, c); });

    // multibyte, memory and wide strings (9)
    route("_ismbblead", 1u, [](Cpu&) -> uint32_t { return 0u; });
    route("_mbscmp", 2u, [&g, st](Cpu& c) -> uint32_t { return mbscmp_route(g, *st, c); });
    route("_mbstrlen", 1u, [&g, st](Cpu& c) -> uint32_t { return mbstrlen_route(g, *st, c); });
    route("_memicmp", 3u, [&g, st](Cpu& c) -> uint32_t { return memicmp_route(g, *st, c); });
    route("_wcsdup", 1u, [&g, st](Cpu& c) -> uint32_t { return wcsdup_route(g, *st, c); });
    route("_wcsicmp", 2u, [&g, st](Cpu& c) -> uint32_t { return wcs_cmp_nocase(g, *st, c.arg(0), c.arg(1), 0u, false); });
    route("_wcsnicmp", 3u, [&g, st](Cpu& c) -> uint32_t { return wcs_cmp_nocase(g, *st, c.arg(0), c.arg(1), c.arg(2), true); });
    route("wcsncmp", 3u, [&g, st](Cpu& c) -> uint32_t { return wcsncmp_route(g, *st, c); });
    route("wcstol", 3u, [&g, st](Cpu& c) -> uint32_t { return wcstol_route(g, *st, c); });

    // secure memory, string and path routines (10)
    route("memcpy_s", 4u, [&g, st](Cpu& c) -> uint32_t { return memcpy_s_route(g, *st, c); });
    route("strcpy_s", 3u, [&g, st](Cpu& c) -> uint32_t { return strcpy_s_route(g, *st, c); });
    route("strcat_s", 3u, [&g, st](Cpu& c) -> uint32_t { return strcat_s_route(g, *st, c); });
    route("strncpy_s", 4u, [&g, st](Cpu& c) -> uint32_t { return strncpy_s_route(g, *st, c); });
    route("wcscpy_s", 3u, [&g, st](Cpu& c) -> uint32_t { return wcscpy_s_route(g, *st, c); });
    route("wcscat_s", 3u, [&g, st](Cpu& c) -> uint32_t { return wcscat_s_route(g, *st, c); });
    route("wcsncpy_s", 4u, [&g, st](Cpu& c) -> uint32_t { return wcsncpy_s_route(g, *st, c); });
    route("wcsncat_s", 4u, [&g, st](Cpu& c) -> uint32_t { return wcsncat_s_route(g, *st, c); });
    route("_wmakepath_s", 6u, [&g, st](Cpu& c) -> uint32_t { return wmakepath_s_route(g, *st, c); });
    route("_wsplitpath_s", 9u, [&g, st](Cpu& c) -> uint32_t { return wsplitpath_s_route(g, *st, c); });

    // formatted I/O (5)
    route("sprintf_s", 3u, [&g, st](Cpu& c) -> uint32_t {
        return sprintf_s_core(g, *st, c.arg(0), c.arg(1), c.arg(2), stack_reader(c, 3u));
    });
    route("vsprintf_s", 4u, [&g, st](Cpu& c) -> uint32_t {
        return sprintf_s_core(g, *st, c.arg(0), c.arg(1), c.arg(2), va_reader(g, c.arg(3)));
    });
    route("swprintf_s", 3u, [&g, st](Cpu& c) -> uint32_t { return swprintf_s_route(g, *st, c); });
    route("_snwprintf_s", 4u, [&g, st](Cpu& c) -> uint32_t { return snwprintf_s_route(g, *st, c); });
    route("fwprintf", 2u, [&g, st](Cpu& c) -> uint32_t { return fwprintf_route(g, *st, c); });

    // stdio and fail-closed routines (10)
    route("clearerr", 1u, [&g, st](Cpu& c) -> uint32_t {
        const uint32_t stream = c.arg(0);
        if (g.file_index(stream) < 0) e2::fail(g, *st, stream == 0u ? e2::kEinval : e2::kEbadf, stream == 0u ? 87u : 6u);
        return 0u;
    });
    route("_putws", 1u, [&g, st](Cpu& c) -> uint32_t { return putws_route(g, *st, c); });
    route("fputws", 2u, [&g, st](Cpu& c) -> uint32_t { return fputws_route(g, *st, c); });
    route("system", 1u, [&g, st](Cpu& c) -> uint32_t { return system_route(g, *st, c); });
    route("tmpfile", 0u, [&g, st](Cpu&) -> uint32_t {
        e2::fail(g, *st, e2::kEacces, 5u);
        return 0u;
    });
    route("tmpnam", 1u, [&g, st](Cpu& c) -> uint32_t { return tmpnam_route(g, *st, c); });
    route("getwchar", 0u, [](Cpu&) -> uint32_t { return e3::kWeof; });
    route("fscanf", 2u, [&g, st](Cpu& c) -> uint32_t { return fscanf_route(g, *st, c); });
    route("_dup", 1u, [&g, st](Cpu& c) -> uint32_t { return dup_route(g, *st, c); });
    route("__unDName", 6u, [&g, st](Cpu& c) -> uint32_t { return undname_route(g, *st, c); });

    return report;
}

}  // namespace msvcrt_ext4

inline void register_msvcrt_ext4_routes(Guest& g) {
    static_cast<void>(msvcrt_ext4::register_routes(g));
}

}  // namespace x86
