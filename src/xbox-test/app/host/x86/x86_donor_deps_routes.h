// SPDX-License-Identifier: GPL-3.0-or-later
// Donor dependency routes: 63 PE32 exports in 7 DLLs that donor runtimes import and that
// Guest::register_all() does not bind: msvcrt.dll (14), advapi32.dll (1), ole32.dll (13), oleaut32.dll (10),
// propsys.dll (2), rpcrt4.dll (21) and shlwapi.dll (2). register_donor_deps_routes() skips every name that is already
// bound, so a second call changes nothing and a route bound earlier is kept.
//
// Each route does one of these:
//  - Works on guest memory: the msvcrt printf, string, locale and ctype helpers, the VARIANT and PROPVARIANT copy and
//    conversion routines, UuidFromStringW and SHStrDupW. Every guest range is checked before it is read or written, so
//    a bad pointer is refused and never touched.
//  - Answers from fixed surface state: the RPC and MIDL stub proxies return a constant, and the RPC user marshal routines
//    return their size argument.
//  - Fails closed: RegDeleteTreeW never deletes host registry data, and the routes that could create or replace a file
//    go through Host::destructive_file_guard, which denies when no guard is installed.
//
// Calling conventions and dword counts follow the Wine .spec tables. Where a route is narrower than the native code,
// the comment on that route says so.
//
// Where this header differs from the native code:
//  - SHStrDupW reads at most 0x8000 UTF-16 units. A longer or unterminated string fails with E_INVALIDARG.
//  - SHCreateStreamOnFileW returns E_NOTIMPL for read modes, because no stream layer exists. A write, read-write or
//    create mode asks the destructive file guard first, and fails with E_ACCESSDENIED when the guard denies it.
//  - _scprintf refuses %n, and any width or precision above 4096, whether it is written in the format or comes from a
//    `*` argument. A refused call returns -1 with EINVAL. The j and t length modifiers are read as z.
//  - _wfsopen and SHCreateStreamOnFileW canonicalize names lexically. A leading .. on a relative name is kept, and on a
//    rooted name it stops at the root.
#pragma once
#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>
#include "x86_guest.h"

namespace x86 {
namespace donor_deps {

// HRESULT, errno, Win32, RPC and CRT codes the routes return.
constexpr uint32_t kHrInvalidArg = 0x80070057u;
constexpr uint32_t kHrOutOfMemory = 0x8007000Eu;
constexpr uint32_t kHrAccessDenied = 0x80070005u;
constexpr uint32_t kHrNotImpl = 0x80004001u;
constexpr uint32_t kHrNoInterface = 0x80004002u;
constexpr uint32_t kHrBadVarType = 0x80020008u;
constexpr uint32_t kHrOverflow = 0x8002000Au;
constexpr uint32_t kHrClassNotAvailable = 0x80040111u;
constexpr uint32_t kErrnoEnoent = 2u, kErrnoEacces = 13u, kErrnoEinval = 22u, kErrnoErange = 34u;
constexpr uint32_t kErrorFileNotFound = 2u, kErrorAccessDenied = 5u, kErrorInvalidHandle = 6u, kErrorInvalidParameter = 87u;
constexpr uint32_t kRpcInvalidStringUuid = 1705u;
constexpr uint32_t kStrunctate = 80u;
constexpr uint32_t kTruncate = 0xFFFFFFFFu;  // _TRUNCATE
constexpr uint64_t kAddressSpace = 0x100000000ull;
constexpr uint32_t kTextCap = 0x8000u;    // UTF-16 units or bytes read for one string argument
constexpr uint32_t kFormatCap = 0x10000u;  // bytes read for a printf format

// VARTYPE values the routes name.
constexpr uint32_t kVtEmpty = 0u, kVtNull = 1u, kVtI2 = 2u, kVtI4 = 3u, kVtR4 = 4u, kVtR8 = 5u, kVtCy = 6u, kVtDate = 7u,
                   kVtBstr = 8u, kVtError = 10u, kVtBool = 11u, kVtI1 = 16u, kVtUi1 = 17u, kVtUi2 = 18u, kVtUi4 = 19u,
                   kVtI8 = 20u, kVtUi8 = 21u, kVtInt = 22u, kVtUint = 23u, kVtLpstr = 30u, kVtLpwstr = 31u,
                   kVtFiletime = 64u, kVtClsid = 72u;
constexpr uint32_t kVtByref = 0x4000u, kVtVariant = 12u;

// True when [p, p+n) lies below 4 GiB, is not null and is mapped with the protection `need`.
inline bool span_ok(Memory& m, uint64_t p, uint64_t n, uint8_t need) {
    if (!p || p + n > kAddressSpace) return false;
    return n == 0 || m.range_accessible(uint32_t(p), uint32_t(n), need);
}
inline bool readable(Memory& m, uint32_t p, uint32_t n) { return span_ok(m, p, n, PROT_R); }
inline bool writable(Memory& m, uint32_t p, uint32_t n) { return span_ok(m, p, n, PROT_W); }

// Reads a NUL-terminated byte string of at most cap bytes. False when the pointer is null, unreadable or unterminated.
inline bool read_narrow(Memory& m, uint32_t p, uint32_t cap, std::string& out) {
    out.clear();
    for (uint64_t i = 0; i < cap; ++i) {
        const uint64_t a = uint64_t(p) + i;
        if (!p || a >= kAddressSpace || !m.range_accessible(uint32_t(a), 1, PROT_R)) return false;
        const uint8_t ch = m.r8(uint32_t(a));
        if (!ch) return true;
        out.push_back(char(ch));
    }
    return false;
}

// Reads a NUL-terminated UTF-16 string of at most cap code units. False when the pointer is null, unreadable or
// unterminated within cap.
inline bool read_wide(Memory& m, uint32_t p, uint32_t cap, std::u16string& out) {
    out.clear();
    for (uint64_t i = 0; i < cap; ++i) {
        const uint64_t a = uint64_t(p) + 2 * i;
        if (!p || a + 2 > kAddressSpace || !m.range_accessible(uint32_t(a), 2, PROT_R)) return false;
        const uint16_t unit = uint16_t(m.r(uint32_t(a), 2));
        if (!unit) return true;
        out.push_back(char16_t(unit));
    }
    return false;
}

inline void set_errno(Guest& g, uint32_t code) {
    if (g.errno_ptr) g.mem.w32(g.errno_ptr, code);
}

inline void zero_bytes(Memory& m, uint32_t p, uint32_t n) {
    const std::vector<uint8_t> zeros(n, 0u);
    m.write_bytes(p, zeros.data(), n);
}

inline void write_double(Memory& m, uint32_t p, double d) {
    uint64_t bits = 0;
    std::memcpy(&bits, &d, sizeof bits);
    m.w32(p, uint32_t(bits));
    m.w32(p + 4, uint32_t(bits >> 32));
}

// A double argument occupies two dwords, low dword first.
inline double read_double(const Cpu& c, unsigned at) {
    const uint64_t bits = uint64_t(c.arg(at)) | (uint64_t(c.arg(at + 1)) << 32);
    double d = 0.0;
    std::memcpy(&d, &bits, sizeof d);
    return d;
}

// A file name's lexical form: forward slashes become backslashes, "." segments drop, ".." removes the segment before
// it. A leading .. on a relative name stays, so ..\..\x never becomes x. On a rooted name (a leading "\" or "\\", or a
// drive followed by "\") a .. stops at the root. A drive letter and a leading "\" or "\\" are kept as the root.
inline std::u16string canonical_path(const std::u16string& in) {
    std::u16string s = in;
    for (char16_t& ch : s) if (ch == u'/') ch = u'\\';
    std::u16string root;
    size_t at = 0;
    if (s.size() >= 2 && s[1] == u':' && ((s[0] >= u'A' && s[0] <= u'Z') || (s[0] >= u'a' && s[0] <= u'z'))) {
        root = s.substr(0, 2);
        at = 2;
    }
    size_t slashes = 0;
    while (at + slashes < s.size() && s[at + slashes] == u'\\') ++slashes;
    if (slashes >= 2) root += u"\\\\";
    else if (slashes == 1) root += u"\\";
    at += slashes;
    std::vector<std::u16string> parts;
    const bool rooted = !root.empty() && root.back() == u'\\';
    while (at <= s.size()) {
        size_t end = s.find(u'\\', at);
        if (end == std::u16string::npos) end = s.size();
        const std::u16string part = s.substr(at, end - at);
        if (part == u"..") {
            if (!parts.empty() && parts.back() != u"..") parts.pop_back();
            else if (!rooted) parts.push_back(part);
        } else if (!part.empty() && part != u".") {
            parts.push_back(part);
        }
        if (end >= s.size()) break;
        at = end + 1;
    }
    std::u16string out = root;
    for (size_t i = 0; i < parts.size(); ++i) {
        if (i) out.push_back(u'\\');
        out += parts[i];
    }
    return out;
}

// Asks the host guard whether a destructive file operation may run. A missing guard denies, as guard_file does.
inline bool guard_allows(Guest& g, const char* op, const std::u16string& path) {
    return bool(g.host.destructive_file_guard) && g.host.destructive_file_guard(op, path);
}

// The C-locale ctype class of one byte, in MSVC's _ctype bits. Letters also carry _ALPHA (0x100), which isalpha reads,
// as msvcrt_ext2's table does, so the two published tables agree.
inline uint32_t ctype_class(uint32_t c) {
    constexpr uint32_t kUpper = 0x01u, kLower = 0x02u, kDigit = 0x04u, kSpace = 0x08u, kPunct = 0x10u,
                       kControl = 0x20u, kBlank = 0x40u, kHex = 0x80u, kAlpha = 0x100u;
    if (c == '\t') return kControl | kSpace | kBlank;
    if (c == ' ') return kSpace | kBlank;
    if (c == '\n' || c == '\v' || c == '\f' || c == '\r') return kControl | kSpace;
    if (c < 0x20u || c == 0x7Fu) return kControl;
    if (c >= 'A' && c <= 'Z') return kUpper | kAlpha | (c <= 'F' ? kHex : 0u);
    if (c >= 'a' && c <= 'z') return kLower | kAlpha | (c <= 'f' ? kHex : 0u);
    if (c >= '0' && c <= '9') return kDigit | kHex;
    if (c > 0x7Eu) return 0u;  // 0x80 to 0xFF are unclassified in the C locale
    return kPunct;
}

// The 257-entry C-locale table: entry 0 is the EOF entry and reads zero, entry 1 + c classifies byte c. Returns the
// table + 2 bytes that __pctype_func hands out, so pctype[-1] reads the EOF entry. 0 when the heap is exhausted.
inline uint32_t build_ctype(Guest& g) {
    const uint32_t table = g.heap.try_alloc(257u * 2u);
    if (!table) return 0u;
    g.mem.w(table, 0u, 2);
    for (uint32_t c = 0; c < 256u; ++c) g.mem.w(table + 2u * (c + 1u), ctype_class(c), 2);
    return table + 2u;
}

// Digit value of one character in bases up to 36, or -1 when it is not a letter or a digit.
inline int digit_value(int ch) {
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'z') return ch - 'a' + 10;
    if (ch >= 'A' && ch <= 'Z') return ch - 'A' + 10;
    return -1;
}

// The digits strtol-style parsing reads: magnitude with overflow flag, sign, and the bytes consumed (0 when no digit).
struct IntScan {
    uint64_t mag = 0;
    bool neg = false;
    bool overflow = false;
    uint32_t consumed = 0;
};

// Leading white space, an optional sign, the base prefix and the digits. base is 0 or 2..36; the caller checks it.
inline IntScan scan_integer(Memory& m, uint32_t s, uint32_t base) {
    IntScan r;
    uint64_t i = 0;
    auto at = [&m, s](uint64_t k) -> int {
        const uint64_t a = uint64_t(s) + k;
        return span_ok(m, a, 1, PROT_R) ? int(m.r8(uint32_t(a))) : -1;
    };
    int ch = at(i);
    while (ch == ' ' || (ch >= '\t' && ch <= '\r')) { ++i; ch = at(i); }
    if (ch == '+' || ch == '-') { r.neg = ch == '-'; ++i; ch = at(i); }
    uint32_t b = base;
    const int after = at(i + 1);
    if ((b == 0u || b == 16u) && ch == '0' && (after == 'x' || after == 'X') && digit_value(at(i + 2)) >= 0 &&
        digit_value(at(i + 2)) < 16) {
        b = 16u;
        i += 2;
        ch = at(i);
    } else if (b == 0u) {
        b = ch == '0' ? 8u : 10u;
    }
    bool any = false;
    for (int d = digit_value(ch); d >= 0 && d < int(b); d = digit_value(ch)) {
        any = true;
        const uint64_t dv = uint64_t(d);
        if (!r.overflow) {
            if (r.mag > (~uint64_t(0) - dv) / uint64_t(b)) r.overflow = true;
            else r.mag = r.mag * uint64_t(b) + dv;
        }
        ++i;
        ch = at(i);
    }
    r.consumed = any ? uint32_t(i) : 0u;
    return r;
}

// _strtoi64 and _strtoui64. Returns the low dword and leaves the high dword in EDX. Clamps on overflow with ERANGE.
inline uint32_t strto_int64(Guest& g, Cpu& c, bool is_signed) {
    Memory& m = g.mem;
    const uint32_t s = c.arg(0), endp = c.arg(1), base = c.arg(2);
    if (base == 1u || base > 36u) {
        if (endp && writable(m, endp, 4)) m.w32(endp, s);
        set_errno(g, kErrnoEinval);
        c.reg[EDX] = 0u;
        return 0u;
    }
    const IntScan r = scan_integer(m, s, base);
    if (endp && writable(m, endp, 4)) m.w32(endp, s + r.consumed);
    constexpr uint64_t kSignBit = 0x8000000000000000ull;
    uint64_t value = 0;
    if (is_signed) {
        if (r.overflow || (!r.neg && r.mag >= kSignBit) || (r.neg && r.mag > kSignBit)) {
            set_errno(g, kErrnoErange);
            value = r.neg ? kSignBit : kSignBit - 1u;
        } else {
            value = r.neg ? uint64_t(0) - r.mag : r.mag;
        }
    } else if (r.overflow) {
        set_errno(g, kErrnoErange);
        value = ~uint64_t(0);
    } else {
        value = r.neg ? uint64_t(0) - r.mag : r.mag;
    }
    c.reg[EDX] = uint32_t(value >> 32);
    return uint32_t(value);
}

// mbstowcs_s in the C locale: one byte is one wide character. count is the most characters converted (_TRUNCATE copies
// as many as fit and reports STRUNCATE); size is the destination in wide characters.
inline uint32_t mbstowcs_checked(Guest& g, Cpu& c) {
    Memory& m = g.mem;
    const uint32_t ret_p = c.arg(0), dst = c.arg(1), size = c.arg(2), src = c.arg(3), count = c.arg(4);
    if (!writable(m, ret_p, 4)) { set_errno(g, kErrnoEinval); return kErrnoEinval; }
    auto fail = [&m, ret_p, &g](uint32_t code) -> uint32_t {
        m.w32(ret_p, 0u);
        set_errno(g, code);
        return code;
    };
    if (!src) return fail(kErrnoEinval);
    const bool trunc = count == kTruncate;
    const uint64_t scan_limit = trunc ? 0x100000u : uint64_t(count);
    uint64_t len = 0;
    for (; len < scan_limit; ++len) {
        if (!span_ok(m, uint64_t(src) + len, 1, PROT_R)) return fail(kErrnoEinval);
        if (m.r8(uint32_t(uint64_t(src) + len)) == 0u) break;
    }
    if ((dst == 0u) != (size == 0u)) return fail(kErrnoEinval);
    auto put_chars = [&m, dst, src](uint64_t n) {
        for (uint64_t i = 0; i < n; ++i) m.w(uint32_t(uint64_t(dst) + 2 * i), m.r8(uint32_t(uint64_t(src) + i)), 2);
    };
    if (dst == 0u) {
        m.w32(ret_p, uint32_t(len + 1));
        return 0u;
    }
    if (!span_ok(m, dst, uint64_t(size) * 2u, PROT_W)) return fail(kErrnoEinval);
    if (trunc && len >= size) {
        put_chars(uint64_t(size) - 1u);
        m.w(uint32_t(uint64_t(dst) + 2 * (uint64_t(size) - 1u)), 0u, 2);
        m.w32(ret_p, size);
        return kStrunctate;
    }
    if (!trunc && len + 1 > size) {
        m.w(dst, 0u, 2);
        m.w32(ret_p, 0u);
        set_errno(g, kErrnoErange);
        return kErrnoErange;
    }
    put_chars(len);
    m.w(uint32_t(uint64_t(dst) + 2 * len), 0u, 2);
    m.w32(ret_p, uint32_t(len + 1));
    return 0u;
}

// A VARIANT scalar read as an integer or a double. ok is false for a type this helper does not convert.
struct Scalar {
    bool ok = false;
    bool real = false;
    int64_t i = 0;
    double d = 0.0;
};

inline Scalar read_scalar(Memory& m, uint32_t p, uint32_t vt) {
    Scalar s;
    s.ok = true;
    switch (vt) {
    case kVtI2: case kVtBool: s.i = int64_t(int16_t(uint16_t(m.r(p + 8, 2)))); break;
    case kVtUi2: s.i = int64_t(m.r(p + 8, 2)); break;
    case kVtI4: s.i = int64_t(int32_t(m.r32(p + 8))); break;
    case kVtUi4: s.i = int64_t(m.r32(p + 8)); break;
    case kVtR8: {
        const uint64_t bits = uint64_t(m.r32(p + 8)) | (uint64_t(m.r32(p + 12)) << 32);
        std::memcpy(&s.d, &bits, sizeof s.d);
        s.real = true;
        break;
    }
    default: s.ok = false; break;
    }
    return s;
}

inline bool is_scalar(uint32_t vt) {
    switch (vt) {
    case kVtEmpty: case kVtNull: case kVtI2: case kVtI4: case kVtR4: case kVtR8: case kVtCy: case kVtDate:
    case kVtError: case kVtBool: case kVtI1: case kVtUi1: case kVtUi2: case kVtUi4: case kVtI8: case kVtUi8:
    case kVtInt: case kVtUint: case kVtFiletime:
        return true;
    default:
        return false;
    }
}

// Known VARTYPE bases (0..31 without 15, 36 and 64..73) and every flagged array, vector or by-reference form.
inline bool known_vartype(uint32_t vt) {
    if (vt & 0xf000u) return true;
    return (vt <= 31u && vt != 15u) || vt == 36u || (vt >= 64u && vt <= 73u);
}

// Duplicates a string or CLSID payload into a guest heap block. out is 0 on success for a null payload.
inline uint32_t dup_payload(Guest& g, uint32_t vt, uint32_t payload, uint32_t& out) {
    Memory& m = g.mem;
    if (vt == kVtClsid) {
        if (!readable(m, payload, 16)) return kHrInvalidArg;
        out = g.heap.try_alloc(16u);
        if (!out) return kHrOutOfMemory;
        m.write_bytes(out, m.read_bytes(payload, 16).data(), 16);
        return 0u;
    }
    if (vt == kVtLpwstr) {
        std::u16string text;
        if (!read_wide(m, payload, kTextCap, text)) return kHrInvalidArg;
        out = g.heap.try_alloc(uint32_t((text.size() + 1) * 2));
        if (!out) return kHrOutOfMemory;
        for (size_t i = 0; i < text.size(); ++i) m.w(uint32_t(out + 2 * i), uint32_t(text[i]), 2);
        m.w(uint32_t(out + 2 * text.size()), 0u, 2);
        return 0u;
    }
    if (vt == kVtLpstr) {
        std::string text;
        if (!read_narrow(m, payload, kTextCap, text)) return kHrInvalidArg;
        out = g.heap.try_alloc(uint32_t(text.size() + 1));
        if (!out) return kHrOutOfMemory;
        m.write_bytes(out, text.c_str(), uint32_t(text.size() + 1));
        return 0u;
    }
    if (vt == kVtBstr) {
        // A BSTR points past a 4-byte byte-length prefix and carries a 2-byte NUL after its text.
        if (payload < 4u || !readable(m, payload - 4u, 4)) return kHrInvalidArg;
        const uint32_t bytes = m.r32(payload - 4u);
        if (bytes > 0x7ffffff0u || !readable(m, payload, bytes)) return kHrInvalidArg;
        const uint32_t block = g.heap.try_alloc(bytes + 6u);
        if (!block) return kHrOutOfMemory;
        m.w32(block, bytes);
        if (bytes) m.write_bytes(block + 4u, m.read_bytes(payload, bytes).data(), bytes);
        m.w(block + 4u + bytes, 0u, 2);
        out = block + 4u;
        return 0u;
    }
    return kHrNotImpl;
}

// Copies a VARIANT (prop = false) or PROPVARIANT (prop = true) from src to dst. The caller has checked both
// pointers. dst is zeroed on any failure.
inline uint32_t copy_variant(Guest& g, uint32_t dst, uint32_t src, bool prop) {
    Memory& m = g.mem;
    const uint32_t vt = m.r(src, 2);
    const std::vector<uint8_t> head = m.read_bytes(src, 16);
    if (is_scalar(vt) && (prop || vt != kVtFiletime)) {
        m.write_bytes(dst, head.data(), 16);
        return 0u;
    }
    const bool string_like = prop && (vt == kVtLpwstr || vt == kVtLpstr || vt == kVtClsid);
    const bool bstr_like = !prop && vt == kVtBstr;
    if (!string_like && !bstr_like) {
        zero_bytes(m, dst, 16);
        return known_vartype(vt) ? kHrNotImpl : kHrBadVarType;
    }
    uint32_t out = 0;
    const uint32_t payload = m.r32(src + 8);
    if (payload) {
        const uint32_t fail = dup_payload(g, vt, payload, out);
        if (fail) {
            zero_bytes(m, dst, 16);
            return fail;
        }
    }
    m.write_bytes(dst, head.data(), 16);
    m.w32(dst + 8, out);
    return 0u;
}

// The VARIANT a VT_BYREF source names, read in full before anything is written, so the source may be the destination.
struct ResolvedVariant {
    uint32_t vt = 0;
    uint32_t bstr = 0;
    uint8_t scalar[8] = {};
};

// Byte size of the scalar a VT_BYREF base type points at, or 0 when the routes do not copy that type through a pointer.
inline uint32_t byref_scalar_bytes(uint32_t base) {
    switch (base) {
    case kVtI1: case kVtUi1: return 1u;
    case kVtI2: case kVtUi2: case kVtBool: return 2u;
    case kVtI4: case kVtUi4: case kVtR4: case kVtError: case kVtInt: case kVtUint: return 4u;
    case kVtI8: case kVtUi8: case kVtR8: case kVtCy: case kVtDate: return 8u;
    default: return 0u;
    }
}

// Reads the value a VT_BYREF | base variant points at into out. Guest memory is only read. On failure out is not set.
inline uint32_t read_byref(Guest& g, uint32_t vt, uint32_t ptr, ResolvedVariant& out) {
    Memory& m = g.mem;
    const uint32_t base = vt & ~kVtByref;
    if (base == kVtBstr) {
        if (!readable(m, ptr, 4)) return kHrInvalidArg;
        const uint32_t bstr = m.r32(ptr);
        if (bstr) {
            const uint32_t fail = dup_payload(g, kVtBstr, bstr, out.bstr);
            if (fail) return fail;
        }
        out.vt = kVtBstr;
        return 0u;
    }
    const uint32_t bytes = byref_scalar_bytes(base);
    if (!bytes) return kHrNotImpl;
    if (!readable(m, ptr, bytes)) return kHrInvalidArg;
    const std::vector<uint8_t> value = m.read_bytes(ptr, bytes);
    std::memcpy(out.scalar, value.data(), bytes);
    out.vt = base;
    return 0u;
}

// Writes a value read by read_byref over dst. The 16 bytes are cleared first, so the unused union bytes are zero.
inline void store_resolved(Memory& m, uint32_t dst, const ResolvedVariant& v) {
    zero_bytes(m, dst, 16);
    m.w(dst, v.vt, 2);
    if (v.vt == kVtBstr) m.w32(dst + 8, v.bstr);
    else m.write_bytes(dst + 8, v.scalar, 8);
}

// Pointer hops allowed from a VT_BYREF | VT_VARIANT source to the VARIANT that is copied.
constexpr uint32_t kMaxVariantIndirections = 8u;

// VariantCopyInd on a VT_BYREF | VT_VARIANT source: follows the chain of such VARIANTs, then copies the first other VARIANT
// reached. A chain longer than kMaxVariantIndirections, a null or unreadable link, or a cycle fails with E_INVALIDARG.
inline uint32_t copy_through_variant_ref(Guest& g, uint32_t dst, uint32_t src) {
    Memory& m = g.mem;
    uint32_t target = m.r32(src + 8);
    for (uint32_t hops = 1u;; ++hops) {
        if (!readable(m, target, 16)) return kHrInvalidArg;
        if (m.r(target, 2) != (kVtByref | kVtVariant)) break;
        if (hops == kMaxVariantIndirections) return kHrInvalidArg;
        target = m.r32(target + 8);
    }
    const uint32_t tvt = m.r(target, 2);
    if (!(tvt & kVtByref)) return copy_variant(g, dst, target, false);
    ResolvedVariant v;
    const uint32_t fail = read_byref(g, tvt, m.r32(target + 8), v);
    if (fail) return fail;
    store_resolved(m, dst, v);
    return 0u;
}

// VariantCopyInd: a VT_BYREF source is dereferenced and its value copied. Any other source takes the VariantCopy path.
inline uint32_t variant_copy_ind(Guest& g, uint32_t dst, uint32_t src) {
    Memory& m = g.mem;
    const uint32_t vt = m.r(src, 2);
    if (!(vt & kVtByref)) {
        if (dst == src) return 0u;
        return copy_variant(g, dst, src, false);
    }
    if (vt == (kVtByref | kVtVariant)) return copy_through_variant_ref(g, dst, src);
    ResolvedVariant v;
    const uint32_t fail = read_byref(g, vt, m.r32(src + 8), v);
    if (fail) return fail;
    store_resolved(m, dst, v);
    return 0u;
}

// PropVariantChangeType: identity copy, VT_EMPTY, and conversions among the integer, BOOL and R8 scalars.
inline uint32_t change_type(Guest& g, uint32_t dst, uint32_t src, uint32_t target) {
    Memory& m = g.mem;
    const uint32_t svt = m.r(src, 2);
    if (svt == target) return copy_variant(g, dst, src, true);
    const bool numeric_target = target == kVtI2 || target == kVtI4 || target == kVtUi2 || target == kVtUi4 ||
                                target == kVtBool || target == kVtR8;
    if (svt == kVtEmpty) {
        zero_bytes(m, dst, 16);
        if (numeric_target) m.w(dst, target, 2);
        return 0u;
    }
    const Scalar in = read_scalar(m, src, svt);
    if (!in.ok || !numeric_target) {
        zero_bytes(m, dst, 16);
        return kHrNotImpl;
    }
    if (target == kVtR8) {
        zero_bytes(m, dst, 16);
        m.w(dst, target, 2);
        write_double(m, dst + 8, in.real ? in.d : double(in.i));
        return 0u;
    }
    if (target == kVtBool) {
        const bool nonzero = in.real ? in.d != 0.0 : in.i != 0;
        zero_bytes(m, dst, 16);
        m.w(dst, target, 2);
        m.w(dst + 8, nonzero ? 0xFFFFu : 0u, 2);
        return 0u;
    }
    int64_t v = in.i;
    if (in.real) {
        if (!std::isfinite(in.d) || std::fabs(in.d) >= 9223372036854775808.0) {
            zero_bytes(m, dst, 16);
            return kHrOverflow;
        }
        v = int64_t(std::llround(in.d));
    }
    const bool fits = target == kVtI2 ? (v >= -32768 && v <= 32767)
                    : target == kVtUi2 ? (v >= 0 && v <= 65535)
                    : target == kVtI4 ? (v >= -2147483648LL && v <= 2147483647LL)
                    : (v >= 0 && v <= 4294967295LL);
    zero_bytes(m, dst, 16);
    if (!fits) return kHrOverflow;
    m.w(dst, target, 2);
    if (target == kVtI2 || target == kVtUi2) m.w(dst + 8, uint32_t(v), 2);
    else m.w32(dst + 8, uint32_t(v));
    return 0u;
}

// PropVariantCompareEx: -1, 0 or 1 as an unsigned dword. Empty sorts first, then numbers and wide strings by value.
// Pairs of other types compare equal, which is the answer for "no order here".
inline uint32_t compare_variants(Memory& m, uint32_t a, uint32_t b) {
    const uint32_t va = m.r(a, 2), vb = m.r(b, 2);
    const bool ea = va == kVtEmpty || va == kVtNull, eb = vb == kVtEmpty || vb == kVtNull;
    if (ea || eb) {
        if (ea && eb) return 0u;
        return ea ? 0xFFFFFFFFu : 1u;
    }
    const Scalar x = read_scalar(m, a, va), y = read_scalar(m, b, vb);
    if (x.ok && y.ok) {
        int order = 0;
        if (x.real || y.real) {
            const double dx = x.real ? x.d : double(x.i), dy = y.real ? y.d : double(y.i);
            order = dx < dy ? -1 : dx > dy ? 1 : 0;
        } else {
            order = x.i < y.i ? -1 : x.i > y.i ? 1 : 0;
        }
        return order < 0 ? 0xFFFFFFFFu : order > 0 ? 1u : 0u;
    }
    if (va == kVtLpwstr && vb == kVtLpwstr) {
        std::u16string sa, sb;
        if (!read_wide(m, m.r32(a + 8), kTextCap, sa) || !read_wide(m, m.r32(b + 8), kTextCap, sb)) return 0u;
        return sa < sb ? 0xFFFFFFFFu : sb < sa ? 1u : 0u;
    }
    return 0u;
}

inline int hex_nibble(char16_t ch) {
    if (ch >= u'0' && ch <= u'9') return int(ch - u'0');
    if (ch >= u'a' && ch <= u'f') return int(ch - u'a') + 10;
    if (ch >= u'A' && ch <= u'F') return int(ch - u'A') + 10;
    return -1;
}

// Parses 8-4-4-4-12 hex digits into the 16-byte GUID layout: Data1, Data2 and Data3 little-endian, Data4 as written.
inline bool parse_uuid(const std::u16string& text, uint8_t* out) {
    if (text.size() != 36) return false;
    uint8_t nibbles[32] = {};
    size_t n = 0;
    for (size_t i = 0; i < 36; ++i) {
        if (i == 8 || i == 13 || i == 18 || i == 23) {
            if (text[i] != u'-') return false;
            continue;
        }
        const int v = hex_nibble(text[i]);
        if (v < 0) return false;
        nibbles[n++] = uint8_t(v);
    }
    for (size_t k = 0; k < 16; ++k) out[k] = uint8_t((nibbles[2 * k] << 4) | nibbles[2 * k + 1]);
    std::swap(out[0], out[3]);
    std::swap(out[1], out[2]);
    std::swap(out[4], out[5]);
    std::swap(out[6], out[7]);
    return true;
}

// Binds a route unless the name is already bound, so a route bound earlier is kept.
inline void bind_donor(Guest& g, const char* dll, const std::string& name, Conv conv, unsigned argc,
                       std::function<uint32_t(Cpu&)> fn) {
    if (g.reg.map.count({std::string(dll), Registry::key_sym(name)})) return;
    g.reg.add(dll, name, conv, argc, std::move(fn));
}

// The RPC user marshal family of one wire type: Size, Marshal and Unmarshal return the size argument, Free returns 0.
inline void bind_user_marshal(Guest& g, const char* dll, const std::string& type) {
    const std::string base = type + "_User";
    bind_donor(g, dll, base + "Size", Conv::Stdcall, 3, [](Cpu& c) -> uint32_t { return c.arg(1); });
    bind_donor(g, dll, base + "Marshal", Conv::Stdcall, 3, [](Cpu& c) -> uint32_t { return c.arg(1); });
    bind_donor(g, dll, base + "Unmarshal", Conv::Stdcall, 3, [](Cpu& c) -> uint32_t { return c.arg(1); });
    bind_donor(g, dll, base + "Free", Conv::Stdcall, 2, [](Cpu&) -> uint32_t { return 0u; });
}

// Zeroes the interface pointer an out parameter names, when the guest can hold one.
inline void zero_out_pointer(Memory& m, uint32_t p) {
    if (writable(m, p, 4)) m.w32(p, 0u);
}

// The width and precision _scprintf accepts, literal or from a `*` argument.
constexpr uint32_t kPrintfCap = 4096u;

// Reads a width or precision run of digits. False when the run is above kPrintfCap, which is checked before the value
// can grow past it.
inline bool read_count(const std::string& fmt, size_t& i, uint64_t& value) {
    value = 0;
    while (i < fmt.size() && fmt[i] >= '0' && fmt[i] <= '9') {
        value = value * 10u + uint64_t(fmt[i] - '0');
        if (value > kPrintfCap) return false;
        ++i;
    }
    return true;
}

// Walks a printf format the way Guest::format reads it. Refuses %n, a literal width or precision above kPrintfCap, and a
// `*` width whose magnitude is above kPrintfCap (INT_MIN included) or a `*` precision above it. The vararg slots are
// taken in order from argument 1, so each `*` and each conversion reads the slot Guest::format will read. The j and t
// length modifiers are written as z in `sanitized`, which Guest::format reads as one slot. False on refusal.
inline bool check_printf_format(const Cpu& c, const std::string& fmt, std::string& sanitized) {
    sanitized = fmt;
    unsigned slot = 1u;
    size_t i = 0;
    while (i < fmt.size()) {
        if (fmt[i++] != '%') continue;
        if (i < fmt.size() && fmt[i] == '%') {
            ++i;
            continue;
        }
        while (i < fmt.size() && (fmt[i] == '-' || fmt[i] == '+' || fmt[i] == ' ' || fmt[i] == '#' || fmt[i] == '0')) ++i;
        uint64_t count = 0;
        if (i < fmt.size() && fmt[i] == '*') {
            ++i;
            const int64_t width = int64_t(int32_t(c.arg(slot++)));
            const int64_t magnitude = width < 0 ? -width : width;  // int64, so INT_MIN does not overflow
            if (magnitude > int64_t(kPrintfCap)) return false;
        } else if (!read_count(fmt, i, count)) {
            return false;
        }
        if (i < fmt.size() && fmt[i] == '.') {
            ++i;
            if (i < fmt.size() && fmt[i] == '*') {
                ++i;
                const int64_t precision = int64_t(int32_t(c.arg(slot++)));
                if (precision > int64_t(kPrintfCap)) return false;
            } else if (!read_count(fmt, i, count)) {
                return false;
            }
        }
        bool wide = false;  // an 8-byte integer: ll or I64
        if (i < fmt.size()) {
            const char len = fmt[i];
            if (len == 'h') {
                ++i;
                if (i < fmt.size() && fmt[i] == 'h') ++i;
            } else if (len == 'l') {
                ++i;
                if (i < fmt.size() && fmt[i] == 'l') {
                    ++i;
                    wide = true;
                }
            } else if (len == 'L' || len == 'z') {
                ++i;
            } else if (len == 'j' || len == 't') {
                sanitized[i] = 'z';
                ++i;
            } else if (len == 'I') {
                ++i;
                if (i + 1 < fmt.size() && fmt[i] == '6' && fmt[i + 1] == '4') {
                    i += 2;
                    wide = true;
                } else if (i + 1 < fmt.size() && fmt[i] == '3' && fmt[i + 1] == '2') {
                    i += 2;
                }
            }
        }
        if (i >= fmt.size()) break;
        const char conv = fmt[i++];
        if (conv == 'n') return false;
        unsigned slots = 0;
        switch (conv) {
        case 'd': case 'i': case 'u': case 'o': case 'x': case 'X': slots = wide ? 2u : 1u; break;
        case 'c': case 's': case 'p': slots = 1u; break;
        case 'f': case 'F': case 'e': case 'E': case 'g': case 'G': slots = 2u; break;
        default: slots = 0u; break;  // Guest::format copies these through without a vararg
        }
        slot += slots;
    }
    return true;
}

// Registers the 63 donor dependency routes. Names already bound are skipped.
inline void register_donor_deps_routes_impl(Guest& g) {
    struct State {
        uint32_t lc_handle = 0;
        uint32_t pctype = 0;
    };
    auto state = std::make_shared<State>();

    // msvcrt.dll (14)
    bind_donor(g, "msvcrt.dll", "___lc_codepage_func", Conv::Cdecl, 0, [](Cpu&) -> uint32_t { return 0u; });
    bind_donor(g, "msvcrt.dll", "___lc_collate_cp_func", Conv::Cdecl, 0, [](Cpu&) -> uint32_t { return 0u; });
    bind_donor(g, "msvcrt.dll", "___lc_handle_func", Conv::Cdecl, 0, [&g, state](Cpu&) -> uint32_t {
        if (!state->lc_handle) {
            const uint32_t table = g.heap.try_alloc(24u);
            if (!table) return 0u;
            zero_bytes(g.mem, table, 24u);
            state->lc_handle = table;
        }
        return state->lc_handle;
    });
    bind_donor(g, "msvcrt.dll", "__pctype_func", Conv::Cdecl, 0, [&g, state](Cpu&) -> uint32_t {
        // A table the surface already published through the _pctype data export is the answer.
        const auto slot = g.reg.data.find({std::string("msvcrt.dll"), std::string("_pctype")});
        if (slot != g.reg.data.end() && readable(g.mem, slot->second, 4) && g.mem.r32(slot->second)) {
            return g.mem.r32(slot->second);
        }
        if (!state->pctype) state->pctype = build_ctype(g);
        return state->pctype;
    });
    bind_donor(g, "msvcrt.dll", "__uncaught_exception", Conv::Cdecl, 0, [](Cpu&) -> uint32_t { return 0u; });
    bind_donor(g, "msvcrt.dll", "_hypot", Conv::Cdecl, 4, [](Cpu& c) -> uint32_t {
        c.fpu.push(std::hypot(read_double(c, 0), read_double(c, 2)));
        return 0u;
    });
    bind_donor(g, "msvcrt.dll", "_invalid_parameter", Conv::Cdecl, 5, [&g](Cpu&) -> uint32_t {
        set_errno(g, kErrnoEinval);
        g.set_last_error(kErrorInvalidParameter);
        return 0u;
    });
    bind_donor(g, "msvcrt.dll", "_scprintf", Conv::Cdecl, 1, [&g](Cpu& c) -> uint32_t {
        std::string fmt;
        if (!read_narrow(g.mem, c.arg(0), kFormatCap, fmt)) {
            set_errno(g, kErrnoEinval);
            return 0xFFFFFFFFu;
        }
        std::string sanitized;
        if (!check_printf_format(c, fmt, sanitized)) {
            set_errno(g, kErrnoEinval);
            return 0xFFFFFFFFu;
        }
        unsigned arg_index = 1;
        const std::string text = g.format(Guest::FmtArgs{[&c, &arg_index]() -> uint32_t { return c.arg(arg_index++); }}, sanitized);
        return uint32_t(text.size());
    });
    bind_donor(g, "msvcrt.dll", "_strtoi64", Conv::Cdecl, 3, [&g](Cpu& c) -> uint32_t { return strto_int64(g, c, true); });
    bind_donor(g, "msvcrt.dll", "_strtoui64", Conv::Cdecl, 3, [&g](Cpu& c) -> uint32_t { return strto_int64(g, c, false); });
    bind_donor(g, "msvcrt.dll", "_wfsopen", Conv::Cdecl, 3, [&g](Cpu& c) -> uint32_t {
        std::u16string name, mode;
        if (!read_wide(g.mem, c.arg(0), kTextCap, name) || name.empty() ||
            !read_wide(g.mem, c.arg(1), kTextCap, mode) || mode.empty()) {
            set_errno(g, kErrnoEinval);
            return 0u;
        }
        // Write, append and update modes ask the guard first. The surface has no FILE layer, so an allowed open
        // still reports ENOENT.
        const bool writes = mode.find_first_of(u"wa+") != std::u16string::npos;
        if (writes && !guard_allows(g, "_wfsopen", canonical_path(name))) {
            set_errno(g, kErrnoEacces);
            g.set_last_error(kErrorAccessDenied);
            return 0u;
        }
        set_errno(g, kErrnoEnoent);
        g.set_last_error(kErrorFileNotFound);
        return 0u;
    });
    bind_donor(g, "msvcrt.dll", "cosh", Conv::Cdecl, 2, [](Cpu& c) -> uint32_t {
        c.fpu.push(std::cosh(read_double(c, 0)));
        return 0u;
    });
    bind_donor(g, "msvcrt.dll", "mbstowcs_s", Conv::Cdecl, 5, [&g](Cpu& c) -> uint32_t { return mbstowcs_checked(g, c); });
    bind_donor(g, "msvcrt.dll", "sinh", Conv::Cdecl, 2, [](Cpu& c) -> uint32_t {
        c.fpu.push(std::sinh(read_double(c, 0)));
        return 0u;
    });

    // advapi32.dll (1). Fails closed: no host registry key is ever deleted.
    bind_donor(g, "advapi32.dll", "RegDeleteTreeW", Conv::Stdcall, 2, [](Cpu& c) -> uint32_t {
        return c.arg(0) == 0u ? kErrorInvalidHandle : kErrorAccessDenied;
    });

    // ole32.dll (13)
    bind_user_marshal(g, "ole32.dll", "HBITMAP");
    bind_user_marshal(g, "ole32.dll", "HICON");
    bind_user_marshal(g, "ole32.dll", "HPALETTE");
    bind_donor(g, "ole32.dll", "PropVariantCopy", Conv::Stdcall, 2, [&g](Cpu& c) -> uint32_t {
        const uint32_t dst = c.arg(0), src = c.arg(1);
        if (!writable(g.mem, dst, 16) || !readable(g.mem, src, 16)) return kHrInvalidArg;
        return copy_variant(g, dst, src, true);
    });

    // oleaut32.dll (10)
    bind_user_marshal(g, "oleaut32.dll", "BSTR");
    bind_user_marshal(g, "oleaut32.dll", "LPSAFEARRAY");
    bind_donor(g, "oleaut32.dll", "VariantCopy", Conv::Stdcall, 2, [&g](Cpu& c) -> uint32_t {
        const uint32_t dst = c.arg(0), src = c.arg(1);
        if (!writable(g.mem, dst, 16) || !readable(g.mem, src, 16)) return kHrInvalidArg;
        if (dst == src) return 0u;
        return copy_variant(g, dst, src, false);
    });
    bind_donor(g, "oleaut32.dll", "VariantCopyInd", Conv::Stdcall, 2, [&g](Cpu& c) -> uint32_t {
        const uint32_t dst = c.arg(0), src = c.arg(1);
        if (!writable(g.mem, dst, 16) || !readable(g.mem, src, 16)) return kHrInvalidArg;
        return variant_copy_ind(g, dst, src);
    });
    if (g.reg.ordinals.count({std::string("oleaut32.dll"), static_cast<uint16_t>(11u)}) == 0u) {
        g.reg.add_ordinal("oleaut32.dll", static_cast<uint16_t>(11u), "VariantCopyInd");
    }

    // propsys.dll (2)
    bind_donor(g, "propsys.dll", "PropVariantChangeType", Conv::Stdcall, 4, [&g](Cpu& c) -> uint32_t {
        const uint32_t dst = c.arg(0), src = c.arg(1), target = c.arg(3) & 0xffffu;
        if (!writable(g.mem, dst, 16) || !readable(g.mem, src, 16)) return kHrInvalidArg;
        return change_type(g, dst, src, target);
    });
    bind_donor(g, "propsys.dll", "PropVariantCompareEx", Conv::Stdcall, 4, [&g](Cpu& c) -> uint32_t {
        const uint32_t a = c.arg(0), b = c.arg(1);
        if (!readable(g.mem, a, 16) || !readable(g.mem, b, 16)) return 0u;
        return compare_variants(g.mem, a, b);
    });

    // rpcrt4.dll (21)
    bind_donor(g, "rpcrt4.dll", "UuidFromStringW", Conv::Stdcall, 2, [&g](Cpu& c) -> uint32_t {
        Memory& m = g.mem;
        const uint32_t text = c.arg(0), out = c.arg(1);
        if (!out || !writable(m, out, 16)) return kErrorInvalidParameter;
        if (!text) {
            zero_bytes(m, out, 16);
            return 0u;
        }
        std::u16string value;
        uint8_t bytes[16] = {};
        if (!read_wide(m, text, 37u, value) || !parse_uuid(value, bytes)) return kRpcInvalidStringUuid;
        m.write_bytes(out, bytes, 16);
        return 0u;
    });
    bind_donor(g, "rpcrt4.dll", "NdrOleAllocate", Conv::Stdcall, 1, [&g](Cpu& c) -> uint32_t {
        return g.heap.try_alloc(c.arg(0) ? c.arg(0) : 1u);
    });
    bind_donor(g, "rpcrt4.dll", "NdrOleFree", Conv::Stdcall, 1, [&g](Cpu& c) -> uint32_t {
        const uint32_t p = c.arg(0);
        if (p && g.heap.size_of(p)) g.heap.release(p);
        return 0u;
    });
    bind_donor(g, "rpcrt4.dll", "CStdStubBuffer_AddRef", Conv::Stdcall, 1, [](Cpu&) -> uint32_t { return 1u; });
    bind_donor(g, "rpcrt4.dll", "CStdStubBuffer_Connect", Conv::Stdcall, 2, [](Cpu&) -> uint32_t { return kHrNotImpl; });
    bind_donor(g, "rpcrt4.dll", "CStdStubBuffer_CountRefs", Conv::Stdcall, 1, [](Cpu&) -> uint32_t { return 0u; });
    bind_donor(g, "rpcrt4.dll", "CStdStubBuffer_DebugServerQueryInterface", Conv::Stdcall, 2, [&g](Cpu& c) -> uint32_t {
        zero_out_pointer(g.mem, c.arg(1));
        return kHrNotImpl;
    });
    bind_donor(g, "rpcrt4.dll", "CStdStubBuffer_DebugServerRelease", Conv::Stdcall, 2, [](Cpu&) -> uint32_t { return 0u; });
    bind_donor(g, "rpcrt4.dll", "CStdStubBuffer_Disconnect", Conv::Stdcall, 1, [](Cpu&) -> uint32_t { return 0u; });
    bind_donor(g, "rpcrt4.dll", "CStdStubBuffer_Invoke", Conv::Stdcall, 3, [](Cpu&) -> uint32_t { return kHrNotImpl; });
    bind_donor(g, "rpcrt4.dll", "CStdStubBuffer_IsIIDSupported", Conv::Stdcall, 2, [](Cpu&) -> uint32_t { return 0u; });
    bind_donor(g, "rpcrt4.dll", "CStdStubBuffer_QueryInterface", Conv::Stdcall, 3, [&g](Cpu& c) -> uint32_t {
        zero_out_pointer(g.mem, c.arg(2));
        return kHrNoInterface;
    });
    bind_donor(g, "rpcrt4.dll", "IUnknown_AddRef_Proxy", Conv::Stdcall, 1, [](Cpu&) -> uint32_t { return 1u; });
    bind_donor(g, "rpcrt4.dll", "IUnknown_QueryInterface_Proxy", Conv::Stdcall, 3, [&g](Cpu& c) -> uint32_t {
        zero_out_pointer(g.mem, c.arg(2));
        return kHrNoInterface;
    });
    bind_donor(g, "rpcrt4.dll", "IUnknown_Release_Proxy", Conv::Stdcall, 1, [](Cpu&) -> uint32_t { return 0u; });
    bind_donor(g, "rpcrt4.dll", "NdrCStdStubBuffer2_Release", Conv::Stdcall, 2, [](Cpu&) -> uint32_t { return 0u; });
    bind_donor(g, "rpcrt4.dll", "NdrCStdStubBuffer_Release", Conv::Stdcall, 2, [](Cpu&) -> uint32_t { return 0u; });
    bind_donor(g, "rpcrt4.dll", "NdrDllCanUnloadNow", Conv::Stdcall, 1, [](Cpu&) -> uint32_t { return 1u; });
    bind_donor(g, "rpcrt4.dll", "NdrDllGetClassObject", Conv::Stdcall, 6, [&g](Cpu& c) -> uint32_t {
        zero_out_pointer(g.mem, c.arg(5));
        return kHrClassNotAvailable;
    });
    bind_donor(g, "rpcrt4.dll", "NdrStubCall2", Conv::Stdcall, 4, [](Cpu&) -> uint32_t { return kHrNotImpl; });
    bind_donor(g, "rpcrt4.dll", "NdrStubForwardingFunction", Conv::Stdcall, 4, [](Cpu&) -> uint32_t { return 0u; });

    // shlwapi.dll (2)
    bind_donor(g, "shlwapi.dll", "SHStrDupW", Conv::Stdcall, 2, [&g](Cpu& c) -> uint32_t {
        Memory& m = g.mem;
        const uint32_t src = c.arg(0), out = c.arg(1);
        if (!writable(m, out, 4)) return kHrInvalidArg;
        m.w32(out, 0u);
        std::u16string text;
        if (!src || !read_wide(m, src, kTextCap, text)) return kHrInvalidArg;
        const uint32_t block = g.heap.try_alloc(uint32_t((text.size() + 1) * 2));
        if (!block) return kHrOutOfMemory;
        for (size_t i = 0; i < text.size(); ++i) m.w(uint32_t(block + 2 * i), uint32_t(text[i]), 2);
        m.w(uint32_t(block + 2 * text.size()), 0u, 2);
        m.w32(out, block);
        return 0u;
    });
    bind_donor(g, "shlwapi.dll", "SHCreateStreamOnFileW", Conv::Stdcall, 3, [&g](Cpu& c) -> uint32_t {
        Memory& m = g.mem;
        const uint32_t file = c.arg(0), mode = c.arg(1), out = c.arg(2);
        if (!writable(m, out, 4)) return kHrInvalidArg;
        m.w32(out, 0u);
        if (!file) return kHrInvalidArg;
        // STGM_WRITE 1, STGM_READWRITE 2 and STGM_CREATE 0x1000 ask the guard first.
        if (mode & (0x1u | 0x2u | 0x1000u)) {
            std::u16string path;
            if (!read_wide(m, file, kTextCap, path)) return kHrInvalidArg;
            if (!guard_allows(g, "SHCreateStreamOnFileW", canonical_path(path))) return kHrAccessDenied;
        }
        return kHrNotImpl;
    });
}

}  // namespace donor_deps

// Public entry point, named as the other route headers are.
inline void register_donor_deps_routes(Guest& g) { donor_deps::register_donor_deps_routes_impl(g); }

}  // namespace x86
