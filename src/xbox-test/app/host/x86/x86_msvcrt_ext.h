// SPDX-License-Identifier: GPL-3.0-or-later
// msvcrt.dll extension routes for PE32 guests (issue #514): the 49 exports that Guest::register_all() does not bind.
// register_msvcrt_ext_routes() runs after register_all() (which clears the data table, so the two data exports must
// be added afterwards); the coordinator wires the call. A name that is already bound, as a route or as data, is left
// alone and counted as skipped, so a second call adds nothing. msvcrt_ext::register_routes() does the same work and
// returns the added and skipped counts. Nothing else is edited.
//
// Calling conventions (all cdecl, nothing is popped by the route):
//  - _CI* take their operands in x87 registers: one-operand routines replace ST(0); _CIatan2, _CIfmod and _CIpow
//    compute f(ST(1), ST(0)), pop both and push the result. An empty stack operand yields a quiet NaN.
//  - Routines that return double push the result on the guest x87 stack and leave EAX untouched.
//  - A double argument takes two stack slots, low dword first.
//
// Honest limits, each also stated at its route:
//  - The x87 routines compute in host double, not in the 64-bit significand the hardware would use.
//  - __CxxFrameHandler does not unwind C++ exceptions: it always declines (ExceptionContinueSearch).
//  - _XcptFilter has no signal table: it returns the result of kernel32!UnhandledExceptionFilter, or
//    EXCEPTION_CONTINUE_SEARCH when that route is not bound.
//  - operator new has no new-handler loop and returns NULL on failure, as the VC6-era msvcrt.dll does.
//  - _tempnam does not consult TMP and does not probe for an existing file: the name is unique per process only.
//  - _strdate and _strtime read the guest clock (the same source as GetLocalTime).
//  - strtod and atof parse decimal text only (no hex floats, "inf" or "nan"); at most 4095 characters are examined.
//  - sscanf examines at most 65535 input characters; integer overflow wraps. %n, %c, %s, %[ and the integer and float
//    conversions are supported; a bad destination pointer stops the scan and sets errno to EINVAL.
//  - rand has one generator for the process; the real CRT keeps one per thread.
//  - Character classes use the C locale tables (single-byte code page). isw* classify ASCII and Latin-1 exactly and
//    other characters from a compact range table, not the full Unicode database.
//  - _vsnwprintf widens narrow strings byte by byte; width and precision are limited to 65535.
//  - _controlfp reports and sets the exception masks, rounding and precision of the x87 and the SSE control words. The
//    denormal-control field is neither reported nor changed.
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

namespace x86 {
namespace msvcrt_ext {

constexpr const char* kDll = "msvcrt.dll";
constexpr uint32_t kEnomem = 12u, kEinval = 22u, kErange = 34u;
constexpr uint32_t kEof = 0xffffffffu;
constexpr uint32_t kNumberLimit = 4096u, kScanLimit = 65536u, kPathLimit = 260u, kFormatLimit = 65536u;
constexpr uint32_t kWidthLimit = 65535u, kOutputLimit = 1u << 20, kOnexitLimit = 1u << 20;
constexpr uint32_t kNewLimit = 0x40000000u;

// _CRT floating-point control and status constants (float.h).
constexpr uint32_t kEmInvalid = 0x10u, kEmDenormal = 0x80000u, kEmZeroDivide = 8u, kEmOverflow = 4u,
    kEmUnderflow = 2u, kEmInexact = 1u;
constexpr uint32_t kMcwEm = 0x8001fu, kMcwRc = 0x300u, kMcwPc = 0x30000u, kMcwIc = 0x40000u;
constexpr uint32_t kEmAmbiguous = 0x80000000u;

// ioinfo of msvcrt.dll (pre-VC8 layout): handle, wxflag, lookahead[3], exflag, CRITICAL_SECTION; 32 per block.
constexpr uint32_t kIoinfoSize = 36u, kIoBlockEntries = 32u, kPioinfoSlots = 64u;
constexpr uint32_t kWxOpen = 0x01u, kWxText = 0x80u;

struct Report {
    uint32_t added = 0, skipped = 0;
};

// ---- guest memory ----

inline bool readable(const Memory& mem, uint32_t addr, uint32_t size) {
    return addr != 0 && size != 0 && uint64_t(addr) + size <= 0x100000000ull && mem.range_accessible(addr, size, PROT_R);
}
inline bool writable(const Memory& mem, uint32_t addr, uint32_t size) {
    return addr != 0 && size != 0 && uint64_t(addr) + size <= 0x100000000ull && mem.range_accessible(addr, size, PROT_W);
}

enum class Text { ok, truncated, unreadable };

// Reads up to `max` characters of a NUL-terminated string. `truncated` means the limit came first.
inline Text read_narrow(Memory& mem, uint32_t p, uint32_t max, std::string& out) {
    out.clear();
    for (uint32_t i = 0; i < max; ++i) {
        if (!readable(mem, p + i, 1)) return Text::unreadable;
        const char ch = static_cast<char>(mem.r(p + i, 1));
        if (ch == '\0') return Text::ok;
        out.push_back(ch);
    }
    return Text::truncated;
}
inline Text read_wide(Memory& mem, uint32_t p, uint32_t max, std::u16string& out) {
    out.clear();
    for (uint32_t i = 0; i < max; ++i) {
        const uint32_t at = p + 2u * i;
        if (!readable(mem, at, 2)) return Text::unreadable;
        const char16_t ch = static_cast<char16_t>(mem.r(at, 2));
        if (ch == u'\0') return Text::ok;
        out.push_back(ch);
    }
    return Text::truncated;
}

inline void write_units(Memory& mem, uint32_t dst, const char16_t* src, uint32_t count) {
    std::vector<uint8_t> bytes(static_cast<size_t>(count) * 2u);
    for (size_t i = 0; i < count; ++i) {
        bytes[2 * i] = static_cast<uint8_t>(src[i] & 0xffu);
        bytes[2 * i + 1] = static_cast<uint8_t>((src[i] >> 8) & 0xffu);
    }
    if (!bytes.empty()) mem.write_bytes(dst, bytes.data(), static_cast<uint32_t>(bytes.size()));
}
inline void write_double(Memory& mem, uint32_t at, double v) {
    uint64_t bits = 0;
    std::memcpy(&bits, &v, sizeof bits);
    mem.w32(at, static_cast<uint32_t>(bits & 0xffffffffu));
    mem.w32(at + 4u, static_cast<uint32_t>(bits >> 32));
}
inline void store_int(Memory& mem, uint32_t at, uint64_t v, uint32_t size) {
    if (size == 1u) mem.w8(at, static_cast<uint8_t>(v & 0xffu));
    else if (size == 2u) mem.w(at, static_cast<uint32_t>(v & 0xffffu), 2);
    else if (size == 4u) mem.w32(at, static_cast<uint32_t>(v & 0xffffffffu));
    else {
        mem.w32(at, static_cast<uint32_t>(v & 0xffffffffu));
        mem.w32(at + 4u, static_cast<uint32_t>(v >> 32));
    }
}

inline void set_errno(Guest& g, uint32_t value) {
    if (g.errno_ptr && writable(g.mem, g.errno_ptr, 4)) g.mem.w32(g.errno_ptr, value);
}

// ---- arguments and results ----

inline double arg_double(const Cpu& c, unsigned index) {
    const uint64_t bits = (uint64_t(c.arg(index + 1u)) << 32) | c.arg(index);
    double v = 0.0;
    std::memcpy(&v, &bits, sizeof v);
    return v;
}
// cdecl double results travel in ST(0); EAX is not part of the result.
inline uint32_t return_double(Cpu& c, double v) {
    c.fpu.push(static_cast<Wide>(v));
    return c.reg[EAX];
}
inline double quiet_nan() { return std::numeric_limits<double>::quiet_NaN(); }

// ---- _CI* x87 intrinsics ----

inline uint32_t ci_unary(Cpu& c, double (*fn)(double)) {
    if (c.fpu.is_empty(0)) {
        c.fpu.push(static_cast<Wide>(quiet_nan()));
        return c.reg[EAX];
    }
    const double x = static_cast<double>(c.fpu.get(0));
    c.fpu.set(0, static_cast<Wide>(fn(x)));
    return c.reg[EAX];
}
// f(ST(1), ST(0)): the first C argument was loaded first, so it sits deeper in the register stack.
inline uint32_t ci_binary(Cpu& c, double (*fn)(double, double)) {
    const bool have_y = !c.fpu.is_empty(0);
    const bool have_x = have_y && !c.fpu.is_empty(1);
    const double y = have_y ? static_cast<double>(c.fpu.get(0)) : quiet_nan();
    const double x = have_x ? static_cast<double>(c.fpu.get(1)) : quiet_nan();
    if (have_y) c.fpu.pop();
    if (have_x) c.fpu.pop();
    c.fpu.push(static_cast<Wide>(have_x ? fn(x, y) : quiet_nan()));
    return c.reg[EAX];
}

// ---- floating-point environment ----

inline uint32_t flags_to_ms(uint32_t bits) {  // x87/MXCSR order: invalid, denormal, zero-divide, overflow, underflow, inexact
    static const uint32_t ms[6] = {kEmInvalid, kEmDenormal, kEmZeroDivide, kEmOverflow, kEmUnderflow, kEmInexact};
    uint32_t out = 0;
    for (unsigned i = 0; i < 6; ++i) if (bits & (1u << i)) out |= ms[i];
    return out;
}
inline uint32_t ms_to_flags(uint32_t ms_bits) {
    static const uint32_t ms[6] = {kEmInvalid, kEmDenormal, kEmZeroDivide, kEmOverflow, kEmUnderflow, kEmInexact};
    uint32_t out = 0;
    for (unsigned i = 0; i < 6; ++i) if (ms_bits & ms[i]) out |= 1u << i;
    return out;
}
inline uint32_t cw_to_ms(uint32_t cw) {
    uint32_t out = flags_to_ms(cw & 0x3fu);
    out |= ((cw >> 10) & 3u) << 8;  // rounding control
    const uint32_t pc = (cw >> 8) & 3u;
    if (pc == 0u) out |= 0x20000u;       // 24-bit
    else if (pc == 2u) out |= 0x10000u;  // 53-bit
    if (cw & 0x1000u) out |= kMcwIc;
    return out;
}
inline uint32_t mxcsr_to_ms(uint32_t mxcsr) {
    return flags_to_ms((mxcsr >> 7) & 0x3fu) | (((mxcsr >> 13) & 3u) << 8);
}

inline uint32_t control_fp(Cpu& c, uint32_t newval, uint32_t mask) {
    uint32_t cw = c.fpu.cw, mx = c.mxcsr;
    if (mask & (kMcwEm | kMcwRc | kMcwPc | kMcwIc)) {
        const uint32_t merged = (cw_to_ms(cw) & ~mask) | (newval & mask);
        if (mask & kMcwEm) {
            const uint32_t bits = ms_to_flags(merged);
            cw = (cw & ~0x3fu) | bits;
            mx = (mx & ~(0x3fu << 7)) | (bits << 7);
        }
        if (mask & kMcwRc) {
            const uint32_t rc = (merged >> 8) & 3u;
            cw = (cw & ~0xc00u) | (rc << 10);
            mx = (mx & ~0x6000u) | (rc << 13);
        }
        if (mask & kMcwPc) {
            const uint32_t pc = merged & kMcwPc;
            cw = (cw & ~0x300u) | (pc == 0u ? 0x300u : pc == 0x10000u ? 0x200u : 0u);
        }
        if (mask & kMcwIc) cw = (merged & kMcwIc) ? (cw | 0x1000u) : (cw & ~0x1000u);
        c.fpu.cw = static_cast<uint16_t>(cw);
        c.mxcsr = mx;
    }
    uint32_t out = cw_to_ms(c.fpu.cw);
    if (((out ^ mxcsr_to_ms(c.mxcsr)) & (kMcwEm | kMcwRc)) != 0u) out |= kEmAmbiguous;
    return out;
}

inline uint32_t clear_fp(Cpu& c) {
    const uint32_t flags = flags_to_ms(c.fpu.sw & 0x3fu) | flags_to_ms(c.mxcsr & 0x3fu);
    c.fpu.sw = static_cast<uint16_t>(c.fpu.sw & 0x7f00u);  // fnclex: exception, stack-fault, summary and busy bits
    c.mxcsr &= ~0x3fu;
    return flags;
}

// ---- character classes (C locale tables of msvcrt.dll) ----

constexpr uint32_t kCtUpper = 0x01u, kCtLower = 0x02u, kCtDigit = 0x04u, kCtSpace = 0x08u, kCtPunct = 0x10u,
    kCtControl = 0x20u, kCtBlank = 0x40u, kCtHex = 0x80u, kCtAlphaBit = 0x100u, kCtAlpha = 0x103u;

inline uint32_t ctype_bits(int32_t ch) {
    if (ch < 0 || ch > 127) return 0u;
    if (ch >= 'A' && ch <= 'Z') return kCtUpper | kCtAlphaBit | (ch <= 'F' ? kCtHex : 0u);
    if (ch >= 'a' && ch <= 'z') return kCtLower | kCtAlphaBit | (ch <= 'f' ? kCtHex : 0u);
    if (ch >= '0' && ch <= '9') return kCtDigit | kCtHex;
    if (ch == ' ') return kCtSpace | kCtBlank;
    if (ch == '\t') return kCtControl | kCtSpace | kCtBlank;
    if (ch >= 10 && ch <= 13) return kCtControl | kCtSpace;
    if (ch < 32 || ch == 127) return kCtControl;
    return kCtPunct;
}

struct Range {
    uint16_t lo, hi;
};
inline bool in_ranges(const Range* ranges, size_t count, uint32_t wc) {
    for (size_t i = 0; i < count; ++i) if (wc >= ranges[i].lo && wc <= ranges[i].hi) return true;
    return false;
}

// Class bits of a wide character: ASCII and Latin-1 follow the narrow table; above that a range table decides.
inline uint32_t wctype_bits(uint32_t wc) {
    if (wc < 0x80u) return ctype_bits(static_cast<int32_t>(wc));
    if (wc < 0xa0u) return wc == 0x85u ? (kCtControl | kCtSpace) : kCtControl;
    if (wc < 0x100u) {
        if (wc == 0xa0u) return kCtSpace | kCtBlank;
        if (wc == 0xaau || wc == 0xbau || wc == 0xb5u) return kCtLower | kCtAlphaBit;
        if (wc == 0xd7u || wc == 0xf7u) return kCtPunct;
        if (wc >= 0xc0u && wc <= 0xdeu) return kCtUpper | kCtAlphaBit;
        if (wc >= 0xdfu) return kCtLower | kCtAlphaBit;
        return kCtPunct;
    }
    static const Range digit[] = {{0x0660, 0x0669}, {0x06f0, 0x06f9}, {0xff10, 0xff19}};
    static const Range space[] = {{0x1680, 0x1680}, {0x2000, 0x200a}, {0x2028, 0x2029}, {0x202f, 0x202f},
                                  {0x205f, 0x205f}, {0x3000, 0x3000}};
    static const Range punct[] = {{0x2010, 0x2027}, {0x2030, 0x205e}, {0x3001, 0x3003}, {0x3008, 0x3011},
                                  {0x3014, 0x301f}, {0xff01, 0xff0f}, {0xff1a, 0xff20}, {0xff3b, 0xff40},
                                  {0xff5b, 0xff65}};
    static const Range alpha[] = {{0x0100, 0x02c1}, {0x0370, 0x0373}, {0x0376, 0x0377}, {0x037b, 0x037d},
                                  {0x0386, 0x0386}, {0x0388, 0x03f5}, {0x03f7, 0x0481}, {0x048a, 0x052f},
                                  {0x0531, 0x0556}, {0x0561, 0x0587}, {0x05d0, 0x05ea}, {0x0621, 0x064a},
                                  {0x0671, 0x06d3}, {0x0e01, 0x0e30}, {0x1e00, 0x1fff}, {0x3041, 0x3096},
                                  {0x30a1, 0x30fa}, {0x3400, 0x4dbf}, {0x4e00, 0x9fff}, {0xac00, 0xd7a3},
                                  {0xff21, 0xff3a}, {0xff41, 0xff5a}, {0xff66, 0xff9d}};
    if (in_ranges(digit, sizeof digit / sizeof digit[0], wc)) return kCtDigit;
    if (in_ranges(space, sizeof space / sizeof space[0], wc)) return kCtSpace;
    if (in_ranges(punct, sizeof punct / sizeof punct[0], wc)) return kCtPunct;
    if (in_ranges(alpha, sizeof alpha / sizeof alpha[0], wc)) return kCtAlphaBit;
    return 0u;
}

// ---- numbers ----

struct Decimal {
    double value = 0.0;
    size_t used = 0;     // characters consumed from the start of the text, leading blanks included; 0 = no conversion
    bool range = false;  // overflow to infinity, or underflow to zero
};

inline bool is_blank(char ch) { return ch == ' ' || (ch >= '\t' && ch <= '\r'); }
inline bool is_digit(char ch) { return ch >= '0' && ch <= '9'; }

// [blanks][sign]digits[.digits][e[sign]digits] or [blanks][sign].digits[...]. A bare "e" without digits is not consumed.
inline Decimal parse_decimal(const std::string& s) {
    Decimal d;
    const size_t n = s.size();
    size_t i = 0;
    while (i < n && is_blank(s[i])) ++i;
    const size_t start = i;
    if (i < n && (s[i] == '+' || s[i] == '-')) ++i;
    size_t digits = 0;
    bool nonzero = false;
    while (i < n && is_digit(s[i])) { nonzero = nonzero || s[i] != '0'; ++digits; ++i; }
    if (i < n && s[i] == '.') {
        ++i;
        while (i < n && is_digit(s[i])) { nonzero = nonzero || s[i] != '0'; ++digits; ++i; }
    }
    if (digits == 0) return d;
    if (i < n && (s[i] == 'e' || s[i] == 'E')) {
        size_t j = i + 1;
        if (j < n && (s[j] == '+' || s[j] == '-')) ++j;
        const size_t exp_start = j;
        while (j < n && is_digit(s[j])) ++j;
        if (j > exp_start) i = j;
    }
    const std::string number = s.substr(start, i - start);
    d.value = std::strtod(number.c_str(), nullptr);
    d.used = i;
    d.range = std::isinf(d.value) || (d.value == 0.0 && nonzero);
    return d;
}

inline uint32_t digit_value(char ch) {
    if (ch >= '0' && ch <= '9') return static_cast<uint32_t>(ch - '0');
    if (ch >= 'a' && ch <= 'z') return static_cast<uint32_t>(ch - 'a') + 10u;
    if (ch >= 'A' && ch <= 'Z') return static_cast<uint32_t>(ch - 'A') + 10u;
    return 99u;
}

inline std::string to_base(uint32_t value, uint32_t radix, bool negative) {
    std::string digits;
    do {
        digits.push_back("0123456789abcdefghijklmnopqrstuvwxyz"[value % radix]);
        value /= radix;
    } while (value != 0u);
    if (negative) digits.push_back('-');
    std::reverse(digits.begin(), digits.end());
    return digits;
}

// ---- date, time and temporary names ----

// SYSTEMTIME words: year, month, day of week, day, hour, minute, second, milliseconds.
inline std::string format_strdate(const uint16_t (&t)[8]) {
    char buf[16];
    std::snprintf(buf, sizeof buf, "%02u/%02u/%02u", unsigned(t[1]) % 100u, unsigned(t[3]) % 100u, unsigned(t[0]) % 100u);
    return buf;
}
inline std::string format_strtime(const uint16_t (&t)[8]) {
    char buf[16];
    std::snprintf(buf, sizeof buf, "%02u:%02u:%02u", unsigned(t[4]) % 100u, unsigned(t[5]) % 100u, unsigned(t[6]) % 100u);
    return buf;
}
inline bool guest_clock(Guest& g, uint16_t (&t)[8]) {
    uint32_t scratch = 0;
    try { scratch = g.heap.alloc(16); } catch (...) { return false; }
    g.fill_system_time(scratch);
    for (uint32_t i = 0; i < 8; ++i) t[i] = static_cast<uint16_t>(g.mem.r(scratch + 2u * i, 2));
    g.heap.release(scratch);
    return true;
}
inline uint32_t clock_text(Guest& g, Cpu& c, bool date) {
    const uint32_t dst = c.arg(0);
    uint16_t t[8] = {};
    if (!writable(g.mem, dst, 9) || !guest_clock(g, t)) {
        set_errno(g, kEinval);
        return 0u;
    }
    const std::string text = date ? format_strdate(t) : format_strtime(t);
    g.mem.write_bytes(dst, text.c_str(), static_cast<uint32_t>(text.size() + 1));
    return dst;
}

inline std::string temp_name(const std::string& dir, const std::string& prefix, uint32_t serial) {
    std::string name = dir.empty() ? std::string("\\") : dir;
    if (name.back() != '\\' && name.back() != '/') name.push_back('\\');
    return name + prefix + to_base(serial, 36u, false);
}

// ---- runtime services ----

inline uint32_t dllonexit(Guest& g, Cpu& c) {
    const uint32_t func = c.arg(0), pbegin = c.arg(1), pend = c.arg(2);
    Memory& mem = g.mem;
    if (!readable(mem, pbegin, 4) || !writable(mem, pbegin, 4) || !readable(mem, pend, 4) || !writable(mem, pend, 4)) {
        set_errno(g, kEinval);
        return 0u;
    }
    const uint32_t begin = mem.r32(pbegin), end = mem.r32(pend);
    uint32_t count = 0;
    if (begin != 0u || end != 0u) {  // both zero is an empty table that has not been allocated yet
        if (begin == 0u || end < begin || ((end - begin) & 3u) != 0u || (end - begin) / 4u > kOnexitLimit) return 0u;
        count = (end - begin) / 4u;
        if (count != 0u && !readable(mem, begin, count * 4u)) return 0u;
    }
    uint32_t fresh = 0;
    try { fresh = g.heap.alloc((count + 1u) * 4u); } catch (...) { return 0u; }
    if (count != 0u) mem.write_bytes(fresh, mem.read_bytes(begin, count * 4u).data(), count * 4u);
    mem.w32(fresh + count * 4u, func);
    if (begin != 0u && g.heap.size_of(begin) != 0u) g.heap.release(begin);  // a table inside an image is never freed
    mem.w32(pbegin, fresh);
    mem.w32(pend, fresh + (count + 1u) * 4u);
    return func;
}

// Restores one stack slot when the call ends, including by exception.
struct SlotGuard {
    Memory& mem;
    uint32_t at, saved;
    ~SlotGuard() { mem.w32(at, saved); }
};

inline uint32_t xcpt_filter(Guest& g, Cpu& c) {
    auto route = g.reg.map.find({"kernel32.dll", Registry::key_sym("UnhandledExceptionFilter")});
    if (route == g.reg.map.end()) return 0u;  // EXCEPTION_CONTINUE_SEARCH
    const uint32_t pointers = c.arg(1), slot = c.reg[ESP] + 4u;
    SlotGuard guard{c.mem, slot, c.mem.r32(slot)};
    c.mem.w32(slot, pointers);
    return route->second.fn(c);
}

inline uint32_t stop_process(Guest& g, Cpu& c, const char* message) {
    g.emit(2, message);
    c.exited = true;
    c.exit_code = 3u;
    return 0u;
}

inline uint32_t itoa_route(Guest& g, Cpu& c) {
    const int32_t value = static_cast<int32_t>(c.arg(0));
    const uint32_t buf = c.arg(1), radix = c.arg(2);
    if (radix < 2u || radix > 36u) {
        set_errno(g, kEinval);
        if (writable(g.mem, buf, 1)) g.mem.w8(buf, 0);
        return buf;
    }
    const bool negative = radix == 10u && value < 0;
    const uint32_t bits = static_cast<uint32_t>(value);
    const std::string text = to_base(negative ? 0u - bits : bits, radix, negative);
    if (!writable(g.mem, buf, static_cast<uint32_t>(text.size() + 1))) {
        set_errno(g, kEinval);
        return 0u;
    }
    g.mem.write_bytes(buf, text.c_str(), static_cast<uint32_t>(text.size() + 1));
    return buf;
}

inline uint32_t tempnam_route(Guest& g, Cpu& c, uint32_t& serial) {
    const uint32_t dir_ptr = c.arg(0), prefix_ptr = c.arg(1);
    std::string dir, prefix;
    if (dir_ptr && read_narrow(g.mem, dir_ptr, kPathLimit, dir) != Text::ok) { set_errno(g, kEinval); return 0u; }
    if (prefix_ptr && read_narrow(g.mem, prefix_ptr, kPathLimit, prefix) != Text::ok) { set_errno(g, kEinval); return 0u; }
    const std::string name = temp_name(dir, prefix, ++serial);
    if (name.size() >= kPathLimit) { set_errno(g, kEinval); return 0u; }
    try { return g.put_str(name); } catch (...) { set_errno(g, kEnomem); return 0u; }
}

inline uint32_t new_route(Guest& g, Cpu& c) {
    const uint32_t size = c.arg(0);
    if (size > kNewLimit) { set_errno(g, kEnomem); return 0u; }
    try { return g.heap.alloc(size); } catch (...) { set_errno(g, kEnomem); return 0u; }
}

inline uint32_t strtod_route(Guest& g, Cpu& c, bool with_end) {
    const uint32_t text_ptr = c.arg(0), end_ptr = with_end ? c.arg(1) : 0u;
    std::string text;
    if (!text_ptr || read_narrow(g.mem, text_ptr, kNumberLimit - 1u, text) == Text::unreadable) {
        set_errno(g, kEinval);
        if (end_ptr && writable(g.mem, end_ptr, 4)) g.mem.w32(end_ptr, text_ptr);
        return return_double(c, 0.0);
    }
    const Decimal d = parse_decimal(text);
    if (d.range) set_errno(g, kErange);
    if (end_ptr && writable(g.mem, end_ptr, 4)) g.mem.w32(end_ptr, text_ptr + static_cast<uint32_t>(d.used));
    return return_double(c, d.value);
}

inline uint32_t frexp_route(Guest& g, Cpu& c) {
    const double x = arg_double(c, 0);
    const uint32_t exp_ptr = c.arg(2);
    int exponent = 0;
    const double mantissa = std::isfinite(x) ? std::frexp(x, &exponent) : x;
    if (writable(g.mem, exp_ptr, 4)) g.mem.w32(exp_ptr, static_cast<uint32_t>(exponent));
    else set_errno(g, kEinval);
    return return_double(c, mantissa);
}
inline uint32_t ldexp_route(Guest& g, Cpu& c) {
    const double x = arg_double(c, 0);
    const double r = std::ldexp(x, static_cast<int>(static_cast<int32_t>(c.arg(2))));
    if (std::isfinite(x) && ((!std::isfinite(r)) || (r == 0.0 && x != 0.0))) set_errno(g, kErange);
    return return_double(c, r);
}
inline uint32_t modf_route(Guest& g, Cpu& c) {
    const double x = arg_double(c, 0);
    const uint32_t int_ptr = c.arg(2);
    double whole = 0.0;
    const double frac = std::modf(x, &whole);
    if (writable(g.mem, int_ptr, 8)) write_double(g.mem, int_ptr, whole);
    else set_errno(g, kEinval);
    return return_double(c, frac);
}

// ---- _vsnwprintf ----

struct VaFault {};

// Formats a wide format string; numeric conversions go through the guest's narrow engine, strings and characters
// are handled here because the wide printf family reads %s and %c as wide. False on a bad pointer or a limit.
inline bool wformat(Guest& g, uint32_t fmt_ptr, uint32_t ap, std::u16string& out) {
    std::u16string fmt;
    if (read_wide(g.mem, fmt_ptr, kFormatLimit, fmt) != Text::ok) return false;
    auto next = [&g, &ap]() -> uint32_t {
        if (!readable(g.mem, ap, 4)) throw VaFault{};
        const uint32_t v = g.mem.r32(ap);
        ap += 4u;
        return v;
    };
    out.clear();
    const size_t n = fmt.size();
    try {
        for (size_t i = 0; i < n;) {
            if (out.size() > kOutputLimit) return false;
            const char16_t ch = fmt[i++];
            if (ch != u'%') { out.push_back(ch); continue; }
            if (i < n && fmt[i] == u'%') { out.push_back(u'%'); ++i; continue; }
            std::string flags;
            while (i < n && (fmt[i] == u'-' || fmt[i] == u'+' || fmt[i] == u' ' || fmt[i] == u'#' || fmt[i] == u'0')) {
                flags.push_back(static_cast<char>(fmt[i++]));
            }
            bool left = flags.find('-') != std::string::npos;
            uint32_t width = 0;
            if (i < n && fmt[i] == u'*') {
                ++i;
                const int32_t w = static_cast<int32_t>(next());
                if (w < 0) { left = true; if (flags.find('-') == std::string::npos) flags.push_back('-'); }
                width = w < 0 ? 0u - static_cast<uint32_t>(w) : static_cast<uint32_t>(w);
            } else {
                while (i < n && fmt[i] >= u'0' && fmt[i] <= u'9') {
                    width = width * 10u + static_cast<uint32_t>(fmt[i++] - u'0');
                    if (width > kWidthLimit) return false;
                }
            }
            if (width > kWidthLimit) return false;
            int64_t prec = -1;
            if (i < n && fmt[i] == u'.') {
                ++i;
                prec = 0;
                if (i < n && fmt[i] == u'*') {
                    ++i;
                    const int32_t p = static_cast<int32_t>(next());
                    prec = p < 0 ? -1 : p;
                } else {
                    while (i < n && fmt[i] >= u'0' && fmt[i] <= u'9') {
                        prec = prec * 10 + static_cast<int64_t>(fmt[i++] - u'0');
                        if (prec > static_cast<int64_t>(kWidthLimit)) return false;
                    }
                }
            }
            if (prec > static_cast<int64_t>(kWidthLimit)) return false;
            std::string len;
            while (i < n && (fmt[i] == u'h' || fmt[i] == u'l' || fmt[i] == u'L' || fmt[i] == u'w' || fmt[i] == u'z' ||
                             fmt[i] == u'I' || (!len.empty() && len[0] == 'I' && fmt[i] >= u'0' && fmt[i] <= u'9')) &&
                   len.size() < 3) {
                len.push_back(static_cast<char>(fmt[i++]));
            }
            if (i >= n) break;
            const char16_t conv = fmt[i++];
            auto pad = [&](std::u16string body) {
                if (body.size() < width) {
                    const std::u16string fill(width - body.size(), u' ');
                    body = left ? body + fill : fill + body;
                }
                out += body;
            };
            if (conv == u's' || conv == u'S') {
                const bool narrow = (conv == u's' && len == "h") || (conv == u'S' && len != "l" && len != "w");
                const uint32_t p = next();
                std::u16string body;
                if (!p) {
                    body = u"(null)";
                } else {
                    const uint32_t limit = prec >= 0 ? static_cast<uint32_t>(prec) : kFormatLimit;
                    if (narrow) {
                        std::string bytes;
                        const Text t = read_narrow(g.mem, p, limit, bytes);
                        if (t == Text::unreadable || (t == Text::truncated && prec < 0)) return false;
                        for (char b : bytes) body.push_back(static_cast<char16_t>(static_cast<uint8_t>(b)));
                    } else {
                        const Text t = read_wide(g.mem, p, limit, body);
                        if (t == Text::unreadable || (t == Text::truncated && prec < 0)) return false;
                    }
                }
                pad(body);
            } else if (conv == u'c' || conv == u'C') {
                const bool narrow = (conv == u'c' && len == "h") || (conv == u'C' && len != "l" && len != "w");
                const uint32_t v = next();
                pad(std::u16string(1, static_cast<char16_t>(narrow ? (v & 0xffu) : (v & 0xffffu))));
            } else if (conv == u'n') {
                const uint32_t p = next();
                if (writable(g.mem, p, 4)) g.mem.w32(p, static_cast<uint32_t>(out.size()));
            } else if (std::u16string(u"diuoxXpfFeEgG").find(conv) != std::u16string::npos) {
                std::string spec = "%" + flags;
                if (width != 0u) spec += std::to_string(width);
                if (prec >= 0) spec += "." + std::to_string(prec);
                spec += len;
                spec.push_back(static_cast<char>(conv));
                const std::string piece = g.format(Guest::FmtArgs{next}, spec);
                for (char b : piece) out.push_back(static_cast<char16_t>(static_cast<uint8_t>(b)));
            } else {
                out.push_back(u'%');
                out.push_back(conv);
            }
        }
    } catch (const VaFault&) {
        return false;
    }
    return out.size() <= kOutputLimit;
}

inline uint32_t vsnwprintf_route(Guest& g, Cpu& c) {
    const uint32_t dst = c.arg(0), count = c.arg(1), fmt = c.arg(2), ap = c.arg(3);
    std::u16string text;
    if (!wformat(g, fmt, ap, text)) { set_errno(g, kEinval); return kEof; }
    const uint32_t length = static_cast<uint32_t>(text.size());
    if (!dst) {
        if (count == 0u) return length;  // length query, as the newer CRTs answer it
        set_errno(g, kEinval);
        return kEof;
    }
    const uint32_t put = std::min(length, count);
    const uint32_t units = put + (length < count ? 1u : 0u);
    if (units != 0u) {
        if (!writable(g.mem, dst, units * 2u)) { set_errno(g, kEinval); return kEof; }
        text.push_back(u'\0');
        write_units(g.mem, dst, text.c_str(), units);
    }
    return length > count ? kEof : length;  // length == count fills the buffer without a terminator
}

// ---- sscanf ----

// Reads the next vararg slot as a destination pointer that must accept `size` bytes.
inline bool take_dest(Cpu& c, unsigned& index, uint32_t size, uint32_t& dest) {
    const uint32_t slot = c.reg[ESP] + 4u + 4u * index;
    if (!readable(c.mem, slot, 4)) return false;
    dest = c.mem.r32(slot);
    ++index;
    return writable(c.mem, dest, size);
}

// Returns the assignment count, or EOF when the input ends before the first conversion.
inline uint32_t scan_text(Guest& g, Cpu& c, const std::string& in, const std::string& fmt, unsigned first_arg) {
    const size_t n = in.size(), fn = fmt.size();
    size_t pos = 0, fi = 0;
    unsigned argi = first_arg;
    uint32_t assigned = 0;
    auto skip_blanks = [&]() { while (pos < n && is_blank(in[pos])) ++pos; };
    auto stop = [&](bool input_ended) -> uint32_t { return (assigned == 0u && input_ended) ? kEof : assigned; };
    auto bad_dest = [&]() -> uint32_t { set_errno(g, kEinval); return assigned; };
    while (fi < fn) {
        const char f = fmt[fi];
        if (is_blank(f)) { skip_blanks(); ++fi; continue; }
        if (f != '%') {
            if (pos >= n) return stop(true);
            if (in[pos] != f) return stop(false);
            ++pos;
            ++fi;
            continue;
        }
        if (++fi >= fn) break;
        if (fmt[fi] == '%') {
            skip_blanks();
            if (pos >= n) return stop(true);
            if (in[pos] != '%') return stop(false);
            ++pos;
            ++fi;
            continue;
        }
        bool suppress = false, has_width = false;
        if (fmt[fi] == '*') { suppress = true; ++fi; }
        uint32_t width = 0;
        while (fi < fn && is_digit(fmt[fi])) {
            has_width = true;
            width = std::min(width * 10u + static_cast<uint32_t>(fmt[fi++] - '0'), kScanLimit);
        }
        uint32_t size = 4u;  // bytes stored per integer conversion
        bool wide_float = false;
        if (fi < fn) {
            if (fmt[fi] == 'h') { ++fi; size = 2u; if (fi < fn && fmt[fi] == 'h') { ++fi; size = 1u; } }
            else if (fmt[fi] == 'l') { ++fi; wide_float = true; if (fi < fn && fmt[fi] == 'l') { ++fi; size = 8u; } }
            else if (fmt[fi] == 'L') { ++fi; wide_float = true; }
            else if (fmt[fi] == 'w') { ++fi; }
            else if (fmt[fi] == 'I') {
                ++fi;
                if (fi + 1 < fn && fmt[fi] == '6' && fmt[fi + 1] == '4') { fi += 2; size = 8u; }
                else if (fi + 1 < fn && fmt[fi] == '3' && fmt[fi + 1] == '2') { fi += 2; }
            }
        }
        if (fi >= fn) break;
        const char conv = fmt[fi++];
        const uint32_t limit = has_width ? width : kScanLimit;
        uint32_t dest = 0;
        if (conv == 'n') {
            if (!suppress) {
                if (!take_dest(c, argi, size, dest)) return bad_dest();
                store_int(g.mem, dest, pos, size);
            }
            continue;
        }
        if (conv == 'c') {
            const uint32_t want = has_width ? width : 1u;
            if (pos >= n) return stop(true);
            if (want == 0u || pos + want > n) return stop(false);
            if (!suppress) {
                if (!take_dest(c, argi, want, dest)) return bad_dest();
                g.mem.write_bytes(dest, in.data() + pos, want);
                ++assigned;
            }
            pos += want;
            continue;
        }
        if (conv == '[') {
            bool negate = false, set[256] = {};
            if (fi < fn && fmt[fi] == '^') { negate = true; ++fi; }
            bool first = true;
            while (fi < fn && (fmt[fi] != ']' || first)) {
                const uint8_t lo = static_cast<uint8_t>(fmt[fi]);
                if (fi + 2 < fn && fmt[fi + 1] == '-' && fmt[fi + 2] != ']') {
                    const uint8_t hi = static_cast<uint8_t>(fmt[fi + 2]);
                    for (uint32_t v = lo; v <= hi; ++v) set[v] = true;
                    fi += 3;
                } else {
                    set[lo] = true;
                    ++fi;
                }
                first = false;
            }
            if (fi >= fn) break;  // unterminated set
            ++fi;
            if (pos >= n) return stop(true);
            size_t end = pos;
            while (end < n && end - pos < limit && set[static_cast<uint8_t>(in[end])] != negate) ++end;
            if (end == pos) return stop(false);
            const uint32_t len = static_cast<uint32_t>(end - pos);
            if (!suppress) {
                if (!take_dest(c, argi, len + 1u, dest)) return bad_dest();
                g.mem.write_bytes(dest, in.data() + pos, len);
                g.mem.w8(dest + len, 0);
                ++assigned;
            }
            pos = end;
            continue;
        }
        skip_blanks();
        if (pos >= n) return stop(true);
        if (conv == 's') {
            size_t end = pos;
            while (end < n && end - pos < limit && !is_blank(in[end])) ++end;
            const uint32_t len = static_cast<uint32_t>(end - pos);
            if (!suppress) {
                if (!take_dest(c, argi, len + 1u, dest)) return bad_dest();
                g.mem.write_bytes(dest, in.data() + pos, len);
                g.mem.w8(dest + len, 0);
                ++assigned;
            }
            pos = end;
            continue;
        }
        if (conv == 'e' || conv == 'E' || conv == 'f' || conv == 'g' || conv == 'G') {
            const Decimal d = parse_decimal(in.substr(pos, limit));
            if (d.used == 0) return stop(false);
            if (!suppress) {
                const uint32_t bytes = wide_float ? 8u : 4u;
                if (!take_dest(c, argi, bytes, dest)) return bad_dest();
                if (wide_float) {
                    write_double(g.mem, dest, d.value);
                } else {
                    const bool beyond = std::fabs(d.value) > static_cast<double>(std::numeric_limits<float>::max());
                    const float f32 = beyond ? std::copysign(std::numeric_limits<float>::infinity(), static_cast<float>(d.value < 0.0 ? -1.0 : 1.0))
                                             : static_cast<float>(d.value);
                    uint32_t bits = 0;
                    std::memcpy(&bits, &f32, sizeof bits);
                    g.mem.w32(dest, bits);
                }
                ++assigned;
            }
            if (d.range) set_errno(g, kErange);
            pos += d.used;
            continue;
        }
        if (conv == 'd' || conv == 'i' || conv == 'u' || conv == 'o' || conv == 'x' || conv == 'X' || conv == 'p') {
            uint32_t base = (conv == 'd' || conv == 'u') ? 10u : conv == 'o' ? 8u : conv == 'i' ? 0u : 16u;
            const size_t from = pos;
            bool negative = false;
            if (pos < n && pos - from < limit && (in[pos] == '+' || in[pos] == '-')) negative = in[pos++] == '-';
            if ((base == 0u || base == 16u) && pos + 2 < n && pos - from + 2 <= limit && in[pos] == '0' &&
                (in[pos + 1] == 'x' || in[pos + 1] == 'X') && digit_value(in[pos + 2]) < 16u) {
                pos += 2;
                base = 16u;
            } else if (base == 0u) {
                base = (pos < n && in[pos] == '0') ? 8u : 10u;
            }
            uint64_t value = 0;
            size_t digits = 0;
            while (pos < n && pos - from < limit && digit_value(in[pos]) < base) {
                value = value * base + digit_value(in[pos]);
                ++pos;
                ++digits;
            }
            if (digits == 0) return stop(pos >= n);
            if (negative) value = 0ull - value;
            if (!suppress) {
                const uint32_t bytes = conv == 'p' ? 4u : size;
                if (!take_dest(c, argi, bytes, dest)) return bad_dest();
                store_int(g.mem, dest, value, bytes);
                ++assigned;
            }
            continue;
        }
        break;  // unknown conversion
    }
    return assigned;
}

inline uint32_t sscanf_route(Guest& g, Cpu& c) {
    std::string input, format;
    const uint32_t in_ptr = c.arg(0), fmt_ptr = c.arg(1);
    if (!in_ptr || read_narrow(g.mem, in_ptr, kScanLimit - 1u, input) == Text::unreadable ||
        !fmt_ptr || read_narrow(g.mem, fmt_ptr, kNumberLimit - 1u, format) != Text::ok) {
        set_errno(g, kEinval);
        return kEof;
    }
    return scan_text(g, c, input, format, 2u);
}

// ---- registration ----

inline Report register_routes(Guest& g) {
    Report report;
    auto bound = [&g](const char* name) {
        const std::pair<std::string, std::string> key(kDll, Registry::key_sym(name));
        return g.reg.map.count(key) != 0 || g.reg.data.count(key) != 0;
    };
    auto route = [&g, &report, &bound](const char* name, unsigned argc, std::function<uint32_t(Cpu&)> body) {
        if (bound(name)) { ++report.skipped; return; }
        g.reg.add(kDll, name, Conv::Cdecl, argc, std::move(body));
        ++report.added;
    };

    // x87 intrinsics (11)
    route("_CIacos", 0, [](Cpu& c) -> uint32_t { return ci_unary(c, [](double v) { return std::acos(v); }); });
    route("_CIasin", 0, [](Cpu& c) -> uint32_t { return ci_unary(c, [](double v) { return std::asin(v); }); });
    route("_CIatan", 0, [](Cpu& c) -> uint32_t { return ci_unary(c, [](double v) { return std::atan(v); }); });
    route("_CIatan2", 0, [](Cpu& c) -> uint32_t { return ci_binary(c, [](double y, double x) { return std::atan2(y, x); }); });
    route("_CIcos", 0, [](Cpu& c) -> uint32_t { return ci_unary(c, [](double v) { return std::cos(v); }); });
    route("_CIexp", 0, [](Cpu& c) -> uint32_t { return ci_unary(c, [](double v) { return std::exp(v); }); });
    route("_CIfmod", 0, [](Cpu& c) -> uint32_t { return ci_binary(c, [](double x, double y) { return std::fmod(x, y); }); });
    route("_CIlog", 0, [](Cpu& c) -> uint32_t { return ci_unary(c, [](double v) { return std::log(v); }); });
    route("_CIpow", 0, [](Cpu& c) -> uint32_t { return ci_binary(c, [](double x, double y) { return std::pow(x, y); }); });
    route("_CIsin", 0, [](Cpu& c) -> uint32_t { return ci_unary(c, [](double v) { return std::sin(v); }); });
    route("_CIsqrt", 0, [](Cpu& c) -> uint32_t { return ci_unary(c, [](double v) { return std::sqrt(v); }); });

    // runtime services (13)
    route("__dllonexit", 3, [&g](Cpu& c) -> uint32_t { return dllonexit(g, c); });
    route("_purecall", 0, [&g](Cpu& c) -> uint32_t { return stop_process(g, c, "R6025\n- pure virtual function call\n"); });
    route("_XcptFilter", 2, [&g](Cpu& c) -> uint32_t { return xcpt_filter(g, c); });
    // The C++ frame handler cannot unwind guest frames here, so it declines every exception.
    route("__CxxFrameHandler", 4, [](Cpu&) -> uint32_t { return 1u; });  // ExceptionContinueSearch
    route("_clearfp", 0, [](Cpu& c) -> uint32_t { return clear_fp(c); });
    route("_controlfp", 2, [](Cpu& c) -> uint32_t { return control_fp(c, c.arg(0), c.arg(1) & ~kEmDenormal); });
    route("_finite", 2, [](Cpu& c) -> uint32_t { return std::isfinite(arg_double(c, 0)) ? 1u : 0u; });
    route("_isnan", 2, [](Cpu& c) -> uint32_t { return std::isnan(arg_double(c, 0)) ? 1u : 0u; });
    route("_itoa", 3, [&g](Cpu& c) -> uint32_t { return itoa_route(g, c); });
    route("_strdate", 1, [&g](Cpu& c) -> uint32_t { return clock_text(g, c, true); });
    route("_strtime", 1, [&g](Cpu& c) -> uint32_t { return clock_text(g, c, false); });
    auto serial = std::make_shared<uint32_t>(0u);
    route("_tempnam", 2, [&g, serial](Cpu& c) -> uint32_t { return tempnam_route(g, c, *serial); });
    route("_vsnwprintf", 4, [&g](Cpu& c) -> uint32_t { return vsnwprintf_route(g, c); });

    // C++ runtime (3)
    route("??2@YAPAXI@Z", 1, [&g](Cpu& c) -> uint32_t { return new_route(g, c); });
    route("??3@YAXPAX@Z", 1, [&g](Cpu& c) -> uint32_t {
        if (c.arg(0)) g.heap.release(c.arg(0));
        return 0u;
    });
    route("?terminate@@YAXXZ", 0, [&g](Cpu& c) -> uint32_t { return stop_process(g, c, "terminate() called\n"); });

    // math and conversion (10)
    route("atof", 1, [&g](Cpu& c) -> uint32_t { return strtod_route(g, c, false); });
    route("ceil", 2, [](Cpu& c) -> uint32_t { return return_double(c, std::ceil(arg_double(c, 0))); });
    route("floor", 2, [](Cpu& c) -> uint32_t { return return_double(c, std::floor(arg_double(c, 0))); });
    route("frexp", 3, [&g](Cpu& c) -> uint32_t { return frexp_route(g, c); });
    route("ldexp", 3, [&g](Cpu& c) -> uint32_t { return ldexp_route(g, c); });
    route("modf", 3, [&g](Cpu& c) -> uint32_t { return modf_route(g, c); });
    auto seed = std::make_shared<uint32_t>(1u);
    route("rand", 0, [seed](Cpu&) -> uint32_t {
        *seed = *seed * 214013u + 2531011u;
        return (*seed >> 16) & 0x7fffu;
    });
    route("srand", 1, [seed](Cpu& c) -> uint32_t { *seed = c.arg(0); return 0u; });
    route("sscanf", 2, [&g](Cpu& c) -> uint32_t { return sscanf_route(g, c); });
    route("strtod", 2, [&g](Cpu& c) -> uint32_t { return strtod_route(g, c, true); });

    // character classes (10)
    route("isalnum", 1, [](Cpu& c) -> uint32_t { return ctype_bits(static_cast<int32_t>(c.arg(0))) & (kCtAlpha | kCtDigit); });
    route("isalpha", 1, [](Cpu& c) -> uint32_t { return ctype_bits(static_cast<int32_t>(c.arg(0))) & kCtAlpha; });
    route("isdigit", 1, [](Cpu& c) -> uint32_t { return ctype_bits(static_cast<int32_t>(c.arg(0))) & kCtDigit; });
    route("isleadbyte", 1, [](Cpu&) -> uint32_t { return 0u; });  // single-byte code page: no lead bytes
    route("isspace", 1, [](Cpu& c) -> uint32_t { return ctype_bits(static_cast<int32_t>(c.arg(0))) & kCtSpace; });
    route("iswalpha", 1, [](Cpu& c) -> uint32_t { return wctype_bits(c.arg(0) & 0xffffu) & kCtAlpha; });
    route("iswdigit", 1, [](Cpu& c) -> uint32_t { return wctype_bits(c.arg(0) & 0xffffu) & kCtDigit; });
    route("iswpunct", 1, [](Cpu& c) -> uint32_t { return wctype_bits(c.arg(0) & 0xffffu) & kCtPunct; });
    route("iswspace", 1, [](Cpu& c) -> uint32_t { return wctype_bits(c.arg(0) & 0xffffu) & kCtSpace; });
    route("isxdigit", 1, [](Cpu& c) -> uint32_t { return ctype_bits(static_cast<int32_t>(c.arg(0))) & kCtHex; });

    // data exports (2): memory is taken from the guest heap only when the name is free
    if (bound("__badioinfo")) {
        ++report.skipped;
    } else {
        const uint32_t entry = g.heap.alloc(kIoinfoSize);
        const std::vector<uint8_t> zeros(kIoinfoSize, 0);
        g.mem.write_bytes(entry, zeros.data(), kIoinfoSize);
        g.mem.w32(entry, 0xffffffffu);  // INVALID_HANDLE_VALUE
        g.mem.w8(entry + 4u, static_cast<uint8_t>(kWxText));
        g.reg.add_data(kDll, "__badioinfo", entry);
        ++report.added;
    }
    if (bound("__pioinfo")) {
        ++report.skipped;
    } else {
        const uint32_t table = g.heap.alloc(kPioinfoSlots * 4u);
        const uint32_t block = g.heap.alloc(kIoBlockEntries * kIoinfoSize);
        const std::vector<uint8_t> table_zeros(kPioinfoSlots * 4u, 0), block_zeros(kIoBlockEntries * kIoinfoSize, 0);
        g.mem.write_bytes(table, table_zeros.data(), kPioinfoSlots * 4u);
        g.mem.write_bytes(block, block_zeros.data(), kIoBlockEntries * kIoinfoSize);
        const uint32_t std_handles[3] = {Host::H_STDIN, Host::H_STDOUT, Host::H_STDERR};
        for (uint32_t fd = 0; fd < kIoBlockEntries; ++fd) {
            const uint32_t at = block + fd * kIoinfoSize;
            g.mem.w32(at, fd < 3u ? std_handles[fd] : 0xffffffffu);
            if (fd < 3u) g.mem.w8(at + 4u, static_cast<uint8_t>(kWxOpen | kWxText));
        }
        g.mem.w32(table, block);
        g.reg.add_data(kDll, "__pioinfo", table);
        ++report.added;
    }
    return report;
}

}  // namespace msvcrt_ext

inline void register_msvcrt_ext_routes(Guest& g) { static_cast<void>(msvcrt_ext::register_routes(g)); }

}  // namespace x86
