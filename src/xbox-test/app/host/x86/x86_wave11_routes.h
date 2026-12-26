// SPDX-License-Identifier: GPL-3.0-or-later
// Sweep #11 PE32 routes (issue #560): 64 names that Guest::register_all() does not bind. They span crypt32, dinput, gdi32, imm32,
// kernel32, mscoree, msvcrt, rpcrt4, shell32, shlwapi, user32, wininet and winmm. register_wave11_routes() skips every name that
// is already bound, so a second call changes nothing.
//
// Calling conventions and stack dword counts come from the Wine headers in /usr/include/wine/windows. Every name is stdcall, except
// the msvcrt exports, which are cdecl: _CItan, _getdrives, _snwprintf (variadic, three fixed dwords), log10 (one double, two dwords),
// wcstoul and wctomb. CorBindToRuntimeEx and the msvcrt names have no header on this machine, so their dword counts follow the MSDN
// prototypes.
//
// Each route does one of these:
//  - Does the work: DosDateTimeToFileTime is the exact UTC inverse of FileTimeToDosDateTime, UuidCreate writes a version 4 UUID,
//    UuidToStringA and RpcStringFreeA manage a guest heap block, PathAddBackslashA, PathIsUNCA, PathStripToRootA and UrlUnescapeA
//    work on guest strings, and _getdrives, log10, wcstoul, wctomb, _CItan and _snwprintf do their C library work.
//  - Forwards to a route that is bound: DefFrameProcA to DefWindowProcA, GetDCEx to GetDC, LoadBitmapA to LoadImageA,
//    SendNotifyMessageA to PostMessageA, ShowWindowAsync to ShowWindow and _getdrives to GetLogicalDrives.
//  - Returns the fixed answer of this host: GetDialogBaseUnits and MapDialogRect use 8 by 16 units, CountClipboardFormats and
//    GetClipboardSequenceNumber report an empty clipboard, InSendMessage reports FALSE and auxGetNumDevs reports no devices.
//  - Fails closed with the Win32, HRESULT, RPC, MMSYSERR or wininet code for the surface: ERROR_CALL_NOT_IMPLEMENTED where no backend
//    exists, ERROR_INVALID_HANDLE where no handle of that kind can exist here, and ERROR_INVALID_PARAMETER for bad arguments.
//  - Checks every guest range before use. A range that ends past 4 GiB is refused, so a wrapped pointer fails.
//
// Known limits, each also stated at its route: no console, menu, MIDI, MMIO, scroll bar, dialog, icon, certificate, message or IME
// object exists, so those handles are invalid or the call is not implemented. DDE packed parameters are not modeled. Icons, bitmaps
// and dialogs are not loaded. GetDialogBaseUnits has no font metrics behind it, so its 8 by 16 value is a fixed choice. _snwprintf,
// wcstoul and log10 do not set errno, and _snwprintf fails on a * width or precision and on %n. UrlUnescapeA accepts only the
// in-place flag. URL_UNESCAPE_HIGH_ANSI_ONLY and URL_DONT_UNESCAPE_EXTRA_INFO are unsupported and return E_NOTIMPL. In-place
// mode leaves the count unchanged. PathStripToRootA returns FALSE and leaves a relative path such as "rel\x" unchanged.
// SendNotifyMessageA defers delivery through PostMessageA, so a window procedure on this thread does not run inside the call.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <initializer_list>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <random>
#include <string>
#include <utility>
#include <vector>
// Delay x86_wave12_routes.h until namespace x86::wave11 below is defined.
#define X86_DELAY_WAVE12_INCLUDE
#include "x86_guest.h"

namespace x86 {
namespace wave11 {

// Win32, HRESULT, RPC, MMSYSERR and icon codes (winerror.h, rpcnterr.h, ole2.h, winuser.h, mmsystem.h, wininet.h).
constexpr uint32_t kErrInvalidHandle = 6u, kErrInvalidParameter = 87u, kErrInsufficientBuffer = 122u;
constexpr uint32_t kErrCallNotImplemented = 120u, kErrNoAccess = 998u, kErrInvalidWindowHandle = 1400u, kErrInvalidMenuHandle = 1401u;
constexpr uint32_t kHrNotImplemented = 0x80004001u, kHrPointer = 0x80004003u, kHrInvalidArg = 0x80070057u;
constexpr uint32_t kRpcOk = 0u, kRpcInvalidArg = 87u, kRpcOutOfMemory = 14u;
constexpr uint32_t kMmsysBadDeviceId = 2u, kMmsysInvalHandle = 5u, kMmsysInvalParam = 11u;
constexpr uint32_t kFail = 0xFFFFFFFFu;

// Struct sizes and fixed values.
constexpr uint32_t kFileTimeBytes = 8u, kSystemTimeBytes = 16u, kRectBytes = 16u, kScrollInfoBytes = 28u, kDlgTemplateBytes = 18u;
constexpr uint32_t kUuidBytes = 16u, kUuidStringBytes = 37u, kIconVersion2 = 0x00020000u, kIconVersion3 = 0x00030000u;
constexpr uint32_t kSbBoth = 3u, kImageBitmap = 0u, kUrlUnescapeInplace = 0x00100000u, kDriveC = 0x4u;
constexpr uint32_t kBaseX = 8u, kBaseY = 16u;
constexpr uint32_t kMaxPathChars = 260u, kMaxTextChars = 0x8000u, kOutputLimit = 0x8000u, kWidthLimit = 4096u;
constexpr uint64_t kFileTimeUnixEpoch = 116444736000000000ull;  // FILETIME ticks from 1601-01-01 to 1970-01-01

// Guest pointers are checked before use. A range that ends past 4 GiB is refused.
inline bool readable(const Memory& mem, uint32_t addr, uint32_t size) {
    return addr != 0 && size != 0 && uint64_t(addr) + size <= 0x100000000ull && mem.range_accessible(addr, size, PROT_R);
}
inline bool writable(const Memory& mem, uint32_t addr, uint32_t size) {
    return addr != 0 && size != 0 && uint64_t(addr) + size <= 0x100000000ull && mem.range_accessible(addr, size, PROT_W);
}
// The address `off` bytes past `base`, for a range the caller has already checked, so it cannot wrap.
inline uint32_t addr_add(uint32_t base, uint64_t off) { return static_cast<uint32_t>(uint64_t(base) + off); }

// Reads a NUL-terminated ANSI string of at most `max` bytes. False when it is unreadable, unterminated or too long.
inline bool read_ansi(Memory& mem, uint32_t p, uint32_t max, std::string& out) {
    out.clear();
    for (uint32_t i = 0; i <= max; ++i) {
        if (p == 0u || uint64_t(p) + i + 1u > 0x100000000ull) return false;
        const uint32_t addr = p + i;
        if (!readable(mem, addr, 1u)) return false;
        const uint8_t byte = mem.r8(addr);
        if (byte == 0u) return true;
        if (i == max) return false;
        out.push_back(static_cast<char>(byte));
    }
    return false;
}

// Reads a NUL-terminated UTF-16 string of at most `max` units. Truncated when no terminator comes within `max` units.
enum class WideText { ok, truncated, unreadable };
inline WideText read_wide(Memory& mem, uint32_t p, uint32_t max, std::u16string& out) {
    out.clear();
    for (uint32_t i = 0; i < max; ++i) {
        const uint64_t addr = uint64_t(p) + 2u * uint64_t(i);
        if (addr + 2u > 0x100000000ull || !readable(mem, static_cast<uint32_t>(addr), 2u)) return WideText::unreadable;
        const char16_t unit = static_cast<char16_t>(mem.r(static_cast<uint32_t>(addr), 2u));
        if (unit == u'\0') return WideText::ok;
        out.push_back(unit);
    }
    return WideText::truncated;
}

// Sets the Win32 error and returns `value`.
inline uint32_t fail(Guest& g, uint32_t error, uint32_t value = 0u) {
    g.set_last_error(error);
    return value;
}

// ERROR_CALL_NOT_IMPLEMENTED: the surface has no backend here.
inline uint32_t not_implemented(Guest& g, uint32_t value = 0u) { return fail(g, kErrCallNotImplemented, value); }

// ERROR_INVALID_HANDLE: no handle of this kind can exist here.
inline uint32_t bad_handle(Guest& g, uint32_t value = 0u) { return fail(g, kErrInvalidHandle, value); }

// Whether the guest holds this DC: a DC in the guest table or in the host table.
inline bool dc_known(const Guest& g, uint32_t hdc) {
    return hdc != 0u && (g.gdi_dcs.count(hdc) != 0 || g.host.dc_handles.count(hdc) != 0);
}

// A DC route with no state model. A DC this host does not hold is ERROR_INVALID_HANDLE, any other is not implemented.
inline uint32_t no_state(Guest& g, uint32_t hdc, uint32_t value = 0u) {
    return dc_known(g, hdc) ? not_implemented(g, value) : bad_handle(g, value);
}

// A window exists when the host holds its guest token.
inline bool window_known(const Guest& g, uint32_t h) { return h != 0u && g.host.window_handles.count(h) != 0; }

// The stdcall or cdecl dwords a forwarded call overwrites. They are restored when it returns, also on a throw, so the
// caller's frame is intact whatever the callee's arity.
struct StackSlots {
    Memory& mem;
    uint32_t esp;
    std::vector<uint32_t> saved;
    ~StackSlots() {
        for (uint32_t i = 0; i < saved.size(); ++i) mem.w32(esp + 4u + 4u * i, saved[i]);
    }
};

// Calls dll!name with the dwords `args` in place of the caller's stack slots. Empty when it is not bound.
inline std::optional<uint32_t> call_route(Guest& g, Cpu& c, const char* dll, const char* name,
                                          std::initializer_list<uint32_t> args) {
    auto it = g.reg.map.find({std::string(dll), Registry::key_sym(name)});
    if (it == g.reg.map.end()) return std::nullopt;
    StackSlots slots{g.mem, c.reg[ESP], {}};
    for (uint32_t i = 0; i < args.size(); ++i) slots.saved.push_back(g.mem.r32(slots.esp + 4u + 4u * i));
    uint32_t index = 0;
    for (uint32_t v : args) g.mem.w32(slots.esp + 4u + 4u * index++, v);
    return it->second.fn(c);
}

// The result of a bound route. ERROR_CALL_NOT_IMPLEMENTED with `value` when the route is not bound.
inline uint32_t forward(Guest& g, Cpu& c, const char* dll, const char* name, std::initializer_list<uint32_t> args,
                        uint32_t value = 0u) {
    const auto ret = call_route(g, c, dll, name, args);
    return ret ? *ret : fail(g, kErrCallNotImplemented, value);
}

// Binds `name` in dll unless it is already bound. A bound name is left as it is.
inline void bind_route(Guest& g, Conv conv, const char* dll, const char* name, unsigned argc, std::function<uint32_t(Cpu&)> fn) {
    if (g.reg.map.count({std::string(dll), Registry::key_sym(name)})) return;
    g.reg.add(dll, name, conv, argc, std::move(fn));
}

// ---- crypt32.dll ----

// No certificate context is ever issued here, so a NULL context is ERROR_INVALID_PARAMETER and any other is not implemented.
inline uint32_t cert_get_name_string_w(Guest& g, Cpu& c) {
    if (c.arg(0u) == 0u) return fail(g, kErrInvalidParameter);
    return not_implemented(g);
}

// A NULL message handle is a no-op that succeeds. No message handle is ever issued here, so any other handle is invalid.
inline uint32_t crypt_msg_close(Guest& g, Cpu& c) {
    if (c.arg(0u) == 0u) return 1u;
    return bad_handle(g);
}

// ---- dinput.dll ----

// DirectInput is not served, as direct_input_create_a in x86_wave8_routes.h. The IID must be readable, the output pointer is
// cleared and the call reports E_NOTIMPL. The output is the fourth argument, after the IID.
inline uint32_t direct_input_create_ex(Guest& g, Cpu& c) {
    if (!readable(g.mem, c.arg(2u), 16u)) return kHrInvalidArg;
    if (!writable(g.mem, c.arg(3u), 4u)) return kHrInvalidArg;
    g.mem.w32(c.arg(3u), 0u);
    return kHrNotImplemented;
}

// ---- gdi32.dll ----

// No pixel format is ever set on a DC here, so a known DC reports 0 without an error, as Wine does for an unset format.
// An unknown DC is ERROR_INVALID_HANDLE.
inline uint32_t get_pixel_format(Guest& g, Cpu& c) {
    return dc_known(g, c.arg(0u)) ? 0u : bad_handle(g);
}

// ---- imm32.dll ----

// No window is an IME UI window, so no message is one.
inline uint32_t imm_is_ui_message_a() { return 0u; }

// No IME context exists (ImmGetContext returns NULL), so every input context handle is ERROR_INVALID_HANDLE.
inline uint32_t imm_no_context(Guest& g) { return bad_handle(g); }

// ---- kernel32.dll ----

// The number of days in a Gregorian month. The month must be 1 to 12.
inline uint32_t days_in_month(uint32_t year, uint32_t month) {
    static const uint32_t kDays[12] = {31u, 28u, 31u, 30u, 31u, 30u, 31u, 31u, 30u, 31u, 30u, 31u};
    if (month == 2u) {
        const bool leap = (year % 4u == 0u && year % 100u != 0u) || year % 400u == 0u;
        return leap ? 29u : 28u;
    }
    return kDays[month - 1u];
}

// The day count since 1970-01-01 for a civil date (Howard Hinnant's algorithm). The inverse of the day split in
// file_time_to_dos_date_time, which x86_wave6_routes.h uses.
inline int64_t days_from_civil(int64_t y, int64_t m, int64_t d) {
    y -= m <= 2 ? 1 : 0;
    const int64_t era = (y >= 0 ? y : y - 399) / 400;
    const int64_t yoe = y - era * 400;
    const int64_t doy = (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + d - 1;
    const int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

// The DOS date and time are read as UTC, which is the inverse of the UTC split in file_time_to_dos_date_time. The date is
// 1980 to 2107 by its 7-bit year, the month must be 1 to 12, the day must fall in that month (leap years included), the hour
// must be below 24, the minute below 60 and the seconds field below 30, since it counts 2-second steps from 0 to 29. Both WORD arguments
// keep only their low 16 bits. The FILETIME is written only on success.
inline uint32_t dos_date_time_to_file_time(Guest& g, Cpu& c) {
    const uint32_t date = c.arg(0u) & 0xFFFFu, dos_time = c.arg(1u) & 0xFFFFu, ft = c.arg(2u);
    if (!writable(g.mem, ft, kFileTimeBytes)) return fail(g, kErrInvalidParameter);
    const uint32_t year = 1980u + (date >> 9), month = (date >> 5) & 0xFu, day = date & 0x1Fu;
    const uint32_t hour = dos_time >> 11, minute = (dos_time >> 5) & 0x3Fu, second = (dos_time & 0x1Fu) * 2u;
    if (month < 1u || month > 12u || day < 1u || day > days_in_month(year, month) || hour > 23u || minute > 59u ||
        (dos_time & 0x1Fu) >= 30u) {
        return fail(g, kErrInvalidParameter);
    }
    const int64_t days = days_from_civil(static_cast<int64_t>(year), static_cast<int64_t>(month), static_cast<int64_t>(day));
    const uint64_t secs = static_cast<uint64_t>(days) * 86400u + hour * 3600u + minute * 60u + second;
    const uint64_t ticks = secs * 10000000u + kFileTimeUnixEpoch;
    g.mem.w32(ft, static_cast<uint32_t>(ticks & 0xFFFFFFFFu));
    g.mem.w32(addr_add(ft, 4u), static_cast<uint32_t>(ticks >> 32));
    return 1u;
}

// Console screen buffers are not modeled. GetConsoleScreenBufferInfo already answers every console handle with
// ERROR_INVALID_HANDLE, so these calls do the same.
inline uint32_t fill_console_output(Guest& g) { return bad_handle(g); }

// The SYSTEMTIME is 8 WORDs. A field past its range is ERROR_INVALID_PARAMETER. A valid time is not implemented, because the
// host clock is not set from the guest.
inline uint32_t st_word(Memory& mem, uint32_t base, uint32_t off) { return mem.r(base + off, 2u); }
inline uint32_t set_local_time(Guest& g, Cpu& c) {
    const uint32_t st = c.arg(0u);
    if (!readable(g.mem, st, kSystemTimeBytes)) return fail(g, kErrInvalidParameter);
    const uint32_t year = st_word(g.mem, st, 0u), month = st_word(g.mem, st, 2u), day = st_word(g.mem, st, 6u);
    const uint32_t hour = st_word(g.mem, st, 8u), minute = st_word(g.mem, st, 10u), second = st_word(g.mem, st, 12u);
    const uint32_t ms = st_word(g.mem, st, 14u);
    const bool valid = year >= 1601u && month >= 1u && month <= 12u && day >= 1u && day <= days_in_month(year, month) &&
                       hour < 24u && minute < 60u && second < 60u && ms < 1000u;
    if (!valid) return fail(g, kErrInvalidParameter);
    return not_implemented(g);
}

// ---- mscoree.dll ----

// The runtime host is not served. ppv must be writable, and it is cleared. The call reports E_NOTIMPL, as the other
// runtime-hosting calls do here.
inline uint32_t cor_bind_to_runtime_ex(Guest& g, Cpu& c) {
    const uint32_t out = c.arg(5u);
    if (!writable(g.mem, out, 4u)) return kHrInvalidArg;
    g.mem.w32(out, 0u);
    return kHrNotImplemented;
}

// ---- msvcrt.dll (cdecl) ----

// x87 tangent of ST(0), replaced in place, as the _CI routes of x86_msvcrt_ext.h do. An empty stack yields a quiet NaN. EAX is
// preserved.
inline uint32_t ci_tan(Cpu& c) {
    if (c.fpu.is_empty(0)) {
        c.fpu.push(static_cast<Wide>(std::numeric_limits<double>::quiet_NaN()));
        return c.reg[EAX];
    }
    const double x = static_cast<double>(c.fpu.get(0));
    c.fpu.set(0, static_cast<Wide>(std::tan(x)));
    return c.reg[EAX];
}

// The drive mask is GetLogicalDrives, as Wine's _getdrives calls it. Unbound, only C: is reported, the one drive the host lists.
inline uint32_t get_drives(Guest& g, Cpu& c) {
    const auto ret = call_route(g, c, "kernel32.dll", "GetLogicalDrives", {});
    return ret ? *ret : kDriveC;
}

// The cdecl double (two dwords) is read from the stack, and the result goes to ST(0). EAX is not part of the result.
inline uint32_t log10_route(Cpu& c) {
    const uint64_t bits = (uint64_t(c.arg(1u)) << 32) | c.arg(0u);
    double x = 0.0;
    std::memcpy(&x, &bits, sizeof x);
    c.fpu.push(static_cast<Wide>(std::log10(x)));
    return c.reg[EAX];
}

// Wide printf for _snwprintf. %s and %c read wide units unless the h length is given, as the msvcrt wide family does.
// Numeric conversions go through the guest's narrow engine. A * width or precision, %n, a bad pointer or a limit is a failure.
struct VaFault {};
inline bool wformat(Guest& g, uint32_t fmt_ptr, uint32_t ap, std::u16string& out) {
    std::u16string fmt;
    if (read_wide(g.mem, fmt_ptr, kOutputLimit, fmt) != WideText::ok) return false;
    auto next = [&g, &ap]() -> uint32_t {
        if (!readable(g.mem, ap, 4u)) throw VaFault{};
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
            if (ch != u'%') {
                out.push_back(ch);
                continue;
            }
            if (i < n && fmt[i] == u'%') {
                out.push_back(u'%');
                ++i;
                continue;
            }
            std::string flags;
            while (i < n && (fmt[i] == u'-' || fmt[i] == u'+' || fmt[i] == u' ' || fmt[i] == u'#' || fmt[i] == u'0')) {
                flags.push_back(static_cast<char>(fmt[i++]));
            }
            const bool left = flags.find('-') != std::string::npos;
            if (i < n && fmt[i] == u'*') return false;
            uint32_t width = 0u;
            while (i < n && fmt[i] >= u'0' && fmt[i] <= u'9') {
                width = width * 10u + static_cast<uint32_t>(fmt[i++] - u'0');
                if (width > kWidthLimit) return false;
            }
            int64_t prec = -1;
            if (i < n && fmt[i] == u'.') {
                ++i;
                if (i < n && fmt[i] == u'*') return false;
                prec = 0;
                while (i < n && fmt[i] >= u'0' && fmt[i] <= u'9') {
                    prec = prec * 10 + static_cast<int64_t>(fmt[i++] - u'0');
                    if (prec > static_cast<int64_t>(kWidthLimit)) return false;
                }
            }
            std::string len;
            while (i < n && (fmt[i] == u'h' || fmt[i] == u'l' || fmt[i] == u'L' || fmt[i] == u'w' || fmt[i] == u'I' ||
                             fmt[i] == u'z') && len.size() < 3) {
                len.push_back(static_cast<char>(fmt[i++]));
            }
            if (i >= n) break;
            const char16_t conv = fmt[i++];
            auto pad = [&](std::u16string body) {
                if (body.size() < width) {
                    const std::u16string spaces(width - body.size(), u' ');
                    body = left ? body + spaces : spaces + body;
                }
                out += body;
            };
            if (conv == u's' || conv == u'S') {
                const bool narrow = (conv == u's' && len == "h") || (conv == u'S' && len != "l" && len != "w");
                const uint32_t p = next();
                std::u16string body;
                if (p == 0u) {
                    body = u"(null)";
                } else if (narrow) {
                    std::string bytes;
                    if (!read_ansi(g.mem, p, kOutputLimit, bytes)) return false;
                    for (char b : bytes) body.push_back(static_cast<char16_t>(static_cast<uint8_t>(b)));
                } else if (read_wide(g.mem, p, kOutputLimit, body) == WideText::unreadable) {
                    return false;
                }
                if (prec >= 0 && body.size() > static_cast<size_t>(prec)) body.resize(static_cast<size_t>(prec));
                pad(body);
            } else if (conv == u'c' || conv == u'C') {
                const bool narrow = (conv == u'c' && len == "h") || (conv == u'C' && len != "l" && len != "w");
                const uint32_t v = next();
                pad(std::u16string(1, static_cast<char16_t>(narrow ? (v & 0xffu) : (v & 0xffffu))));
            } else if (conv == u'n') {
                return false;
            } else if (std::u16string(u"diuoxXpfFeEgG").find(conv) != std::u16string::npos) {
                std::string spec = "%" + flags;
                if (width != 0u) spec += std::to_string(width);
                if (prec >= 0) spec += "." + std::to_string(prec);
                if (len == "h") spec += "h";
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

// cdecl varargs: the three fixed dwords are the buffer, the count and the format, and the arguments follow them after the
// return address. Like _vsnwprintf, a result that does not fit returns -1 and the buffer keeps the first `count` units with no
// NUL, and a NULL buffer with count 0 reports the length.
inline uint32_t snwprintf_route(Guest& g, Cpu& c) {
    const uint32_t dst = c.arg(0u), count = c.arg(1u), fmt = c.arg(2u);
    const uint32_t ap = addr_add(c.reg[ESP], 16u);
    std::u16string text;
    if (!wformat(g, fmt, ap, text)) return kFail;
    const uint32_t length = static_cast<uint32_t>(text.size());
    if (dst == 0u) return count == 0u ? length : kFail;
    const uint32_t put = std::min(length, count);
    const uint32_t units = put + (length < count ? 1u : 0u);
    if (units != 0u) {
        if (!writable(g.mem, dst, units * 2u)) return kFail;
        for (uint32_t i = 0; i < units; ++i) {
            const char16_t unit = i < put ? text[i] : u'\0';
            g.mem.w(dst + 2u * i, static_cast<uint32_t>(unit), 2u);
        }
    }
    return length > count ? kFail : length;
}

// The digit value of a wide unit in bases up to 36, or 36 for a character that is no digit.
inline uint32_t digit_value(char16_t ch) {
    if (ch >= u'0' && ch <= u'9') return static_cast<uint32_t>(ch - u'0');
    if (ch >= u'a' && ch <= u'z') return static_cast<uint32_t>(ch - u'a') + 10u;
    if (ch >= u'A' && ch <= u'Z') return static_cast<uint32_t>(ch - u'A') + 10u;
    return 36u;
}

// The C isspace set: space and \t \n \v \f \r.
inline bool is_space(char16_t ch) { return ch == u' ' || (ch >= u'\t' && ch <= u'\r'); }

// Parses an unsigned long from a wide string. Base 0 reads a 0x prefix as hex and a leading 0 as octal. A base outside 0 and 2..36
// is refused with no parse and the end pointer set to the start. Overflow is 0xFFFFFFFF. A negative value is negated modulo 2^32.
// The end pointer receives the first unparsed unit, or the start when no digit is read.
inline uint32_t wcstoul_route(Guest& g, Cpu& c) {
    const uint32_t str = c.arg(0u), endp = c.arg(1u);
    const int32_t base = static_cast<int32_t>(c.arg(2u));
    std::u16string s;
    if (read_wide(g.mem, str, kOutputLimit, s) == WideText::unreadable) return 0u;
    if (base != 0 && (base < 2 || base > 36)) {
        if (writable(g.mem, endp, 4u)) g.mem.w32(endp, str);
        return 0u;
    }
    size_t i = 0;
    while (i < s.size() && is_space(s[i])) ++i;
    bool neg = false;
    if (i < s.size() && (s[i] == u'+' || s[i] == u'-')) {
        neg = s[i] == u'-';
        ++i;
    }
    uint32_t radix = base == 0 ? 10u : static_cast<uint32_t>(base);
    const bool hex_prefix = i + 2 < s.size() && s[i] == u'0' && (s[i + 1] == u'x' || s[i + 1] == u'X') &&
                            digit_value(s[i + 2]) < 16u;
    if ((base == 0 || base == 16) && hex_prefix) {
        radix = 16u;
        i += 2;
    } else if (base == 0) {
        radix = (i < s.size() && s[i] == u'0') ? 8u : 10u;
    }
    const size_t start = i;
    uint64_t value = 0;
    bool overflow = false;
    while (i < s.size() && digit_value(s[i]) < radix) {
        if (!overflow) {
            value = value * radix + digit_value(s[i]);
            if (value > 0xFFFFFFFFull) overflow = true;
        }
        ++i;
    }
    if (i == start) {
        if (writable(g.mem, endp, 4u)) g.mem.w32(endp, str);
        return 0u;
    }
    if (writable(g.mem, endp, 4u)) g.mem.w32(endp, addr_add(str, 2u * uint64_t(i)));
    if (overflow) return 0xFFFFFFFFu;
    const uint32_t mag = static_cast<uint32_t>(value);
    return neg ? 0u - mag : mag;
}

// C locale: one byte per character, so a unit above 0xFF has no byte and fails. A NULL buffer returns 0, since the C locale has
// no shift state. A byte goes to a writable buffer.
inline uint32_t wctomb_route(Guest& g, Cpu& c) {
    const uint32_t dst = c.arg(0u), wc = c.arg(1u) & 0xFFFFu;
    if (dst == 0u) return 0u;
    if (wc > 0xFFu || !writable(g.mem, dst, 1u)) return kFail;
    g.mem.w8(dst, static_cast<uint8_t>(wc));
    return 1u;
}

// ---- rpcrt4.dll ----

// A version 4 UUID from a random source. The version nibble is the high nibble of Data3 (byte 7 in little-endian memory), and
// the variant bits are 10 in the top of Data4 (byte 8), as RFC 4122 sets them.
inline uint32_t uuid_create(Guest& g, Cpu& c) {
    const uint32_t uuid = c.arg(0u);
    if (!writable(g.mem, uuid, kUuidBytes)) return kRpcInvalidArg;
    static std::mt19937_64 rng{std::random_device{}()};
    uint8_t bytes[kUuidBytes];
    for (uint32_t i = 0; i < kUuidBytes; i += 8u) {
        const uint64_t word = rng();
        for (uint32_t b = 0; b < 8u; ++b) bytes[i + b] = static_cast<uint8_t>(word >> (8u * b));
    }
    bytes[7] = static_cast<uint8_t>((bytes[7] & 0x0Fu) | 0x40u);
    bytes[8] = static_cast<uint8_t>((bytes[8] & 0x3Fu) | 0x80u);
    g.mem.write_bytes(uuid, bytes, kUuidBytes);
    return kRpcOk;
}

// The UUID as lowercase text in the 8-4-4-4-12 form, into a guest heap block of 37 bytes. *StringUuid receives the block.
// The UUID must be readable and the output writable. No heap room is RPC_S_OUT_OF_MEMORY.
inline uint32_t uuid_to_string_a(Guest& g, Cpu& c) {
    const uint32_t uuid = c.arg(0u), out = c.arg(1u);
    if (!readable(g.mem, uuid, kUuidBytes) || !writable(g.mem, out, 4u)) return kRpcInvalidArg;
    const std::vector<uint8_t> b = g.mem.read_bytes(uuid, kUuidBytes);
    const uint32_t block = g.heap.try_alloc(kUuidStringBytes);
    if (block == 0u) return kRpcOutOfMemory;
    char text[kUuidStringBytes];
    std::snprintf(text, sizeof text, "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
                  static_cast<unsigned>(b[3]), static_cast<unsigned>(b[2]), static_cast<unsigned>(b[1]),
                  static_cast<unsigned>(b[0]), static_cast<unsigned>(b[5]), static_cast<unsigned>(b[4]),
                  static_cast<unsigned>(b[7]), static_cast<unsigned>(b[6]), static_cast<unsigned>(b[8]),
                  static_cast<unsigned>(b[9]), static_cast<unsigned>(b[10]), static_cast<unsigned>(b[11]),
                  static_cast<unsigned>(b[12]), static_cast<unsigned>(b[13]), static_cast<unsigned>(b[14]),
                  static_cast<unsigned>(b[15]));
    g.mem.write_bytes(block, text, kUuidStringBytes);
    g.mem.w32(out, block);
    return kRpcOk;
}

// Frees a string from UuidToStringA and clears the pointer. A NULL string is a no-op. A pointer that is not a live heap block is
// RPC_S_INVALID_ARG, and is left as it is.
inline uint32_t rpc_string_free_a(Guest& g, Cpu& c) {
    const uint32_t out = c.arg(0u);
    if (!writable(g.mem, out, 4u)) return kRpcInvalidArg;
    const uint32_t p = g.mem.r32(out);
    if (p == 0u) return kRpcOk;
    if (g.heap.size_of(p) == 0u) return kRpcInvalidArg;
    g.heap.release(p);
    g.mem.w32(out, 0u);
    return kRpcOk;
}

// ---- shell32.dll ----

// Icons are not read from files. A NULL or unreadable path is ERROR_INVALID_PARAMETER, and any other path is not implemented.
// Both return NULL.
inline uint32_t extract_icon_a(Guest& g, Cpu& c) {
    std::string path;
    if (!read_ansi(g.mem, c.arg(1u), kMaxPathChars, path)) return fail(g, kErrInvalidParameter);
    return not_implemented(g);
}

// ---- shlwapi.dll ----

// The path gets one trailing backslash, unless it is empty or already ends with one. The result is a pointer to the terminating
// NUL. NULL is returned for a bad pointer, or when the backslash would not fit MAX_PATH (260 characters with the NUL).
inline uint32_t path_add_backslash_a(Guest& g, Cpu& c) {
    const uint32_t path = c.arg(0u);
    std::string text;
    if (!read_ansi(g.mem, path, kMaxPathChars, text)) return 0u;
    const uint32_t len = static_cast<uint32_t>(text.size());
    if (len == 0u) return path;
    if (text[len - 1u] == '\\') return addr_add(path, len);
    if (len + 2u > kMaxPathChars || !writable(g.mem, path, len + 2u)) return 0u;
    const uint8_t tail[2] = {'\\', 0u};
    g.mem.write_bytes(addr_add(path, len), tail, 2u);
    return addr_add(path, len + 1u);
}

// A UNC path begins with two backslashes followed by a server name. The device forms \\?\ and \\.\ are not UNC.
inline uint32_t path_is_unc_a(Guest& g, Cpu& c) {
    std::string text;
    if (!read_ansi(g.mem, c.arg(0u), kMaxPathChars, text)) return 0u;
    if (text.size() < 3u || text[0] != '\\' || text[1] != '\\') return 0u;
    return (text[2] != '\\' && text[2] != '?' && text[2] != '.') ? 1u : 0u;
}

// Cuts the path to its root in place, as Wine 11 does. "X:" stays "X:", and "X:\..." becomes "X:\". A UNC "\\server\share\..."
// becomes "\\server\share" with no trailing backslash. A bare "\\server" is left as it is and returns TRUE. A path that begins with
// one backslash becomes "\". A relative path has no root, so it is left as it is and FALSE is returned. Every byte the cut writes
// is checked for writing first, and a read-only byte makes the call FALSE with the path unchanged.
inline uint32_t path_strip_to_root_a(Guest& g, Cpu& c) {
    const uint32_t path = c.arg(0u);
    std::string text;
    if (!read_ansi(g.mem, path, kMaxPathChars, text)) return 0u;
    const auto alpha = [](char ch) { return (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z'); };
    // Puts the NUL at `keep` when the string is longer than that, after checking the byte can be written.
    const auto cut = [&g, path](size_t keep, size_t length) {
        if (length <= keep) return true;
        if (!writable(g.mem, addr_add(path, keep), 1u)) return false;
        g.mem.w8(addr_add(path, keep), 0u);
        return true;
    };
    if (text.size() >= 2u && text[1] == ':' && alpha(text[0])) {
        const size_t keep = (text.size() >= 3u && text[2] == '\\') ? 3u : 2u;
        return cut(keep, text.size()) ? 1u : 0u;
    }
    if (text.size() >= 2u && text[0] == '\\' && text[1] == '\\') {
        const size_t server_end = text.find('\\', 2u);
        if (server_end == 2u) return 0u;
        if (server_end == std::string::npos) return text.size() > 2u ? 1u : 0u;
        const size_t share_end = text.find('\\', server_end + 1u);
        if (share_end == server_end + 1u) return 0u;
        if (share_end == std::string::npos) return 1u;
        return cut(share_end, text.size()) ? 1u : 0u;
    }
    if (!text.empty() && text[0] == '\\') return cut(1u, text.size()) ? 1u : 0u;
    return 0u;
}

// One %XX sequence with two hex digits is decoded. Anything else, including a lone or short % and a plus sign, is copied as it is.
inline uint32_t hex_value(char ch) {
    if (ch >= '0' && ch <= '9') return static_cast<uint32_t>(ch - '0');
    if (ch >= 'a' && ch <= 'f') return static_cast<uint32_t>(ch - 'a') + 10u;
    if (ch >= 'A' && ch <= 'F') return static_cast<uint32_t>(ch - 'A') + 10u;
    return 16u;
}
inline std::string unescape_percent(const std::string& text) {
    std::string out;
    out.reserve(text.size());
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '%' && i + 2 < text.size() && hex_value(text[i + 1]) < 16u && hex_value(text[i + 2]) < 16u) {
            out.push_back(static_cast<char>(hex_value(text[i + 1]) * 16u + hex_value(text[i + 2])));
            i += 2;
        } else {
            out.push_back(text[i]);
        }
    }
    return out;
}

// Decodes %XX into the output, or into the input when URL_UNESCAPE_INPLACE is set. The count is the length of the result in
// characters. A buffer too small for the result plus its NUL is E_POINTER, and the count is set to the size needed. Any other
// flag is E_NOTIMPL, since only the in-place flag is modeled. In-place mode leaves the count the caller passed unchanged.
inline uint32_t url_unescape_a(Guest& g, Cpu& c) {
    const uint32_t url = c.arg(0u), out = c.arg(1u), len_p = c.arg(2u), flags = c.arg(3u);
    if ((flags & ~kUrlUnescapeInplace) != 0u) return kHrNotImplemented;
    const bool inplace = (flags & kUrlUnescapeInplace) != 0u;
    std::string text;
    if (!read_ansi(g.mem, url, kMaxTextChars, text)) return kHrInvalidArg;
    if (!writable(g.mem, len_p, 4u)) return kHrInvalidArg;
    const std::string decoded = unescape_percent(text);
    const uint32_t length = static_cast<uint32_t>(decoded.size());
    if (inplace) {
        if (!writable(g.mem, url, static_cast<uint32_t>(text.size()) + 1u)) return kHrInvalidArg;
        g.mem.write_bytes(url, decoded.c_str(), length + 1u);
        return 0u;
    }
    if (out == 0u || !writable(g.mem, out, 1u)) return kHrInvalidArg;
    if (g.mem.r32(len_p) < length + 1u) {
        g.mem.w32(len_p, length + 1u);
        return kHrPointer;
    }
    if (!writable(g.mem, out, length + 1u)) return kHrInvalidArg;
    g.mem.write_bytes(out, decoded.c_str(), length + 1u);
    g.mem.w32(len_p, length);
    return 0u;
}

// ---- user32.dll ----

// No accelerator table is copied. A NULL table is ERROR_INVALID_HANDLE, and a table from CreateAcceleratorTableW is not implemented.
inline uint32_t copy_accelerator_table_a(Guest& g, Cpu& c) {
    if (c.arg(0u) == 0u) return bad_handle(g);
    return not_implemented(g);
}

// No clipboard is modeled, so no format is registered.
inline uint32_t count_clipboard_formats() { return 0u; }

// Only versions 0x00020000 and 0x00030000 are icon resource versions. The bits must be readable for the size given. A valid icon is
// not implemented, since no icon is decoded here. Both failures return NULL.
inline uint32_t create_icon_from_resource(Guest& g, Cpu& c) {
    const uint32_t bits = c.arg(0u), size = c.arg(1u), version = c.arg(3u);
    if (version != kIconVersion2 && version != kIconVersion3) return fail(g, kErrInvalidParameter);
    if (!readable(g.mem, bits, size)) return fail(g, kErrInvalidParameter);
    return not_implemented(g);
}

// No menu is created, so the call is not implemented and returns NULL. Every menu handle used later is ERROR_INVALID_MENU_HANDLE.
inline uint32_t create_menu(Guest& g) { return not_implemented(g); }

// The MDI client is not modeled, so a frame with a client is not implemented. A NULL client is the plain DefWindowProc case, which
// is forwarded to DefWindowProcA.
inline uint32_t def_frame_proc_a(Guest& g, Cpu& c) {
    if (c.arg(1u) != 0u) return not_implemented(g);
    return forward(g, c, "user32.dll", "DefWindowProcA", {c.arg(0u), c.arg(2u), c.arg(3u), c.arg(4u)});
}

// No dialog is created. A template shorter than its 18-byte DLGTEMPLATE header is ERROR_INVALID_PARAMETER. A valid one is not
// implemented. Both return -1, as the dialog box calls do on failure.
inline uint32_t dialog_box_indirect_param_w(Guest& g, Cpu& c) {
    if (!readable(g.mem, c.arg(1u), kDlgTemplateBytes)) return fail(g, kErrInvalidParameter, kFail);
    return not_implemented(g, kFail);
}

// No clipboard change has happened, so the sequence number is 0.
inline uint32_t get_clipboard_sequence_number() { return 0u; }

// A NULL window gives the screen DC, which is GetDC(NULL). A window DC needs a surface and is not implemented. The clip region is
// not applied. An unknown window is ERROR_INVALID_WINDOW_HANDLE.
inline uint32_t get_dc_ex(Guest& g, Cpu& c) {
    const uint32_t hwnd = c.arg(0u);
    if (hwnd == 0u) return forward(g, c, "user32.dll", "GetDC", {0u});
    if (!window_known(g, hwnd)) return fail(g, kErrInvalidWindowHandle);
    return not_implemented(g);
}

// The base units are the system font's average character width and height. This host has no font metrics, so they are fixed at
// 8 by 16 pixels, packed as MAKELONG(width, height). MapDialogRect uses the same values.
inline uint32_t get_dialog_base_units() { return kBaseX | (kBaseY << 16); }

// No dialog holds a control here, so the walk finds none. A known dialog is not implemented, and an unknown one is
// ERROR_INVALID_WINDOW_HANDLE.
inline uint32_t get_next_dlg_group_item(Guest& g, Cpu& c) {
    if (!window_known(g, c.arg(0u))) return fail(g, kErrInvalidWindowHandle);
    return not_implemented(g);
}

// No scroll bar is modeled. The bar must be SB_HORZ, SB_VERT, SB_CTL or SB_BOTH, and the SCROLLINFO must be writable with cbSize 28.
// A valid request is not implemented.
inline uint32_t get_scroll_info(Guest& g, Cpu& c) {
    if (!window_known(g, c.arg(0u))) return fail(g, kErrInvalidWindowHandle);
    if (c.arg(1u) > kSbBoth) return fail(g, kErrInvalidParameter);
    if (!writable(g.mem, c.arg(2u), kScrollInfoBytes) || g.mem.r32(c.arg(2u)) != kScrollInfoBytes) {
        return fail(g, kErrInvalidParameter);
    }
    return not_implemented(g);
}

// The string is drawn with a callback and a DC, neither of which is modeled. The DC route rule applies.
inline uint32_t gray_string_a(Guest& g, Cpu& c) { return no_state(g, c.arg(0u)); }

// The host does not run a guest window procedure from a sent message, so the thread is never inside one.
inline uint32_t in_send_message() { return 0u; }

// No menu handle can exist, since CreateMenu is not implemented, so every menu is ERROR_INVALID_MENU_HANDLE.
inline uint32_t insert_menu_a(Guest& g) { return fail(g, kErrInvalidMenuHandle); }

// The bitmap comes from LoadImageA with IMAGE_BITMAP and no size or flags, as Wine's LoadBitmapA does. Unbound, it is not implemented.
inline uint32_t load_bitmap_a(Guest& g, Cpu& c) {
    return forward(g, c, "user32.dll", "LoadImageA", {c.arg(0u), c.arg(1u), kImageBitmap, 0u, 0u, 0u});
}

// Dialog units to pixels: x scales by the base width over 4, and y by the base height over 8. The rectangle must be writable.
// A window that is not known is ERROR_INVALID_WINDOW_HANDLE, and a NULL window uses the same base units.
inline uint32_t map_dialog_rect(Guest& g, Cpu& c) {
    const uint32_t hwnd = c.arg(0u), rect = c.arg(1u);
    if (hwnd != 0u && !window_known(g, hwnd)) return fail(g, kErrInvalidWindowHandle);
    if (!writable(g.mem, rect, kRectBytes)) return fail(g, kErrInvalidParameter);
    const auto scale = [](uint32_t v, uint32_t base, uint32_t div) {
        return static_cast<uint32_t>((static_cast<int64_t>(static_cast<int32_t>(v)) * base) / div);
    };
    g.mem.w32(rect, scale(g.mem.r32(rect), kBaseX, 4u));
    g.mem.w32(addr_add(rect, 4u), scale(g.mem.r32(addr_add(rect, 4u)), kBaseY, 8u));
    g.mem.w32(addr_add(rect, 8u), scale(g.mem.r32(addr_add(rect, 8u)), kBaseX, 4u));
    g.mem.w32(addr_add(rect, 12u), scale(g.mem.r32(addr_add(rect, 12u)), kBaseY, 8u));
    return 1u;
}

// DDE packed parameters are not modeled, so there is no block to reuse. The call returns 0 with ERROR_CALL_NOT_IMPLEMENTED.
inline uint32_t reuse_dde_elparam(Guest& g) { return not_implemented(g); }

// A non-NULL rectangle must be readable. Scrolling needs a window surface, which is not modeled. A rectangle that cannot be
// read is ERROR_NOACCESS, and an unknown window is ERROR_INVALID_WINDOW_HANDLE.
inline bool rect_ok(const Memory& mem, uint32_t p) { return p == 0u || readable(mem, p, kRectBytes); }
inline uint32_t scroll_window(Guest& g, Cpu& c) {
    if (!window_known(g, c.arg(0u))) return fail(g, kErrInvalidWindowHandle);
    if (!rect_ok(g.mem, c.arg(3u)) || !rect_ok(g.mem, c.arg(4u))) return fail(g, kErrNoAccess);
    return not_implemented(g);
}

// As ScrollWindow. The update rectangle, when given, must be writable. ERROR (0) is the failure value.
inline uint32_t scroll_window_ex(Guest& g, Cpu& c) {
    if (!window_known(g, c.arg(0u))) return fail(g, kErrInvalidWindowHandle);
    if (!rect_ok(g.mem, c.arg(3u)) || !rect_ok(g.mem, c.arg(4u))) return fail(g, kErrNoAccess);
    if (c.arg(6u) != 0u && !writable(g.mem, c.arg(6u), kRectBytes)) return fail(g, kErrNoAccess);
    return not_implemented(g);
}

// The message is posted, so a known window gets it through PostMessageA. Delivery is deferred, as the Known limits note says.
// HWND_BROADCAST is not implemented. A NULL or unknown window is ERROR_INVALID_WINDOW_HANDLE.
inline uint32_t send_notify_message_a(Guest& g, Cpu& c) {
    const uint32_t hwnd = c.arg(0u);
    if (hwnd == 0xFFFFu) return not_implemented(g);
    if (!window_known(g, hwnd)) return fail(g, kErrInvalidWindowHandle);
    return forward(g, c, "user32.dll", "PostMessageA", {hwnd, c.arg(1u), c.arg(2u), c.arg(3u)});
}

// Controls are not modeled, so the dialog must be a known window, and a valid call is not implemented.
inline uint32_t set_dlg_item_int(Guest& g, Cpu& c) {
    if (!window_known(g, c.arg(0u))) return fail(g, kErrInvalidWindowHandle);
    return not_implemented(g);
}

// The SCROLLINFO is read here, so it must be readable with cbSize 28. A valid request is not implemented, since no scroll bar is
// modeled. The return value is 0 on failure.
inline uint32_t set_scroll_info(Guest& g, Cpu& c) {
    if (!window_known(g, c.arg(0u))) return fail(g, kErrInvalidWindowHandle);
    if (c.arg(1u) > kSbBoth) return fail(g, kErrInvalidParameter);
    if (!readable(g.mem, c.arg(2u), kScrollInfoBytes) || g.mem.r32(c.arg(2u)) != kScrollInfoBytes) {
        return fail(g, kErrInvalidParameter);
    }
    return not_implemented(g);
}

// Per-window context help ids. The value is kept for each known window. No guest call reads it back yet, since there is no
// GetWindowContextHelpId route.
struct State {
    std::map<uint32_t, uint32_t> context_help_ids;
};
inline uint32_t set_window_context_help_id(Guest& g, Cpu& c, State& st) {
    const uint32_t hwnd = c.arg(0u);
    if (!window_known(g, hwnd)) return fail(g, kErrInvalidWindowHandle);
    st.context_help_ids[hwnd] = c.arg(1u);
    return 1u;
}

// Owned popups are not tracked, so a known window is not implemented, and an unknown one is ERROR_INVALID_WINDOW_HANDLE.
inline uint32_t show_owned_popups(Guest& g, Cpu& c) {
    if (!window_known(g, c.arg(0u))) return fail(g, kErrInvalidWindowHandle);
    return not_implemented(g);
}

// The window is shown with ShowWindow, which is the same request sent without waiting. An unknown window is ERROR_INVALID_WINDOW_HANDLE.
inline uint32_t show_window_async(Guest& g, Cpu& c) {
    if (!window_known(g, c.arg(0u))) return fail(g, kErrInvalidWindowHandle);
    return forward(g, c, "user32.dll", "ShowWindow", {c.arg(0u), c.arg(1u)});
}

// The text is measured and drawn through a DC, so the DC route rule applies.
inline uint32_t tabbed_text_out_a(Guest& g, Cpu& c) { return no_state(g, c.arg(0u)); }

// No menu handle can exist, so every menu is ERROR_INVALID_MENU_HANDLE.
inline uint32_t track_popup_menu_ex(Guest& g) { return fail(g, kErrInvalidMenuHandle); }

// DDE packed parameters are not modeled. The output pointers must be writable, and a valid call is not implemented.
inline uint32_t unpack_dde_elparam(Guest& g, Cpu& c) {
    if (!writable(g.mem, c.arg(2u), 4u) || !writable(g.mem, c.arg(3u), 4u)) return fail(g, kErrInvalidParameter);
    return not_implemented(g);
}

// ---- wininet.dll ----

// No request handle exists here, so every handle is ERROR_INVALID_HANDLE.
inline uint32_t http_add_request_headers_a(Guest& g) { return bad_handle(g); }

// No request was ever made, so the last response has error 0 and no text. The error is written when the pointer is writable. The
// buffer gets an empty string with the length set to 0. A buffer too small for the NUL is ERROR_INSUFFICIENT_BUFFER, with the
// length set to the 1 character needed.
inline uint32_t internet_get_last_response_info_a(Guest& g, Cpu& c) {
    const uint32_t err = c.arg(0u), buf = c.arg(1u), len = c.arg(2u);
    if (!writable(g.mem, len, 4u)) return fail(g, kErrInvalidParameter);
    if (writable(g.mem, err, 4u)) g.mem.w32(err, 0u);
    if (g.mem.r32(len) < 1u) {
        g.mem.w32(len, 1u);
        return fail(g, kErrInsufficientBuffer);
    }
    if (!writable(g.mem, buf, 1u)) return fail(g, kErrInvalidParameter);
    g.mem.w8(buf, 0u);
    g.mem.w32(len, 0u);
    return 1u;
}

// ---- winmm.dll ----

// No auxiliary device exists, so every device ID is MMSYSERR_BADDEVICEID. The capabilities must be writable for cbac bytes, or
// the call is MMSYSERR_INVALPARAM.
inline uint32_t aux_get_dev_caps_a(Guest& g, Cpu& c) {
    if (!writable(g.mem, c.arg(1u), c.arg(2u))) return kMmsysInvalParam;
    return kMmsysBadDeviceId;
}

// No auxiliary device exists.
inline uint32_t aux_get_num_devs() { return 0u; }

// No device exists, so the volume call is MMSYSERR_BADDEVICEID. A NULL volume pointer is MMSYSERR_INVALPARAM.
inline uint32_t aux_get_volume(Guest& g, Cpu& c) {
    if (!writable(g.mem, c.arg(1u), 4u)) return kMmsysInvalParam;
    return kMmsysBadDeviceId;
}

// No device exists, so every device ID is MMSYSERR_BADDEVICEID.
inline uint32_t aux_set_volume() { return kMmsysBadDeviceId; }

// midiOutOpen never issues a handle, so every MIDI output handle is MMSYSERR_INVALHANDLE.
inline uint32_t midi_out_reset() { return kMmsysInvalHandle; }

// mmioOpenA never issues a handle, so every MMIO handle is MMSYSERR_INVALHANDLE.
inline uint32_t mmio_advance() { return kMmsysInvalHandle; }
inline uint32_t mmio_create_chunk() { return kMmsysInvalHandle; }
inline uint32_t mmio_set_info() { return kMmsysInvalHandle; }

// mmioWrite reports -1 for an invalid handle, which is the only kind here.
inline uint32_t mmio_write() { return kFail; }

}  // namespace wave11

// Registers the 64 route names with their slot counts and calling conventions. Names that are already bound are skipped.
inline void register_wave11_routes(Guest& g) {
    using wave11::bind_route;
    auto st = std::make_shared<wave11::State>();
    // crypt32.dll (2)
    bind_route(g, Conv::Stdcall, "crypt32.dll", "CertGetNameStringW", 6u, [&g](Cpu& c) -> uint32_t { return wave11::cert_get_name_string_w(g, c); });
    bind_route(g, Conv::Stdcall, "crypt32.dll", "CryptMsgClose", 1u, [&g](Cpu& c) -> uint32_t { return wave11::crypt_msg_close(g, c); });
    // dinput.dll (1)
    bind_route(g, Conv::Stdcall, "dinput.dll", "DirectInputCreateEx", 5u, [&g](Cpu& c) -> uint32_t { return wave11::direct_input_create_ex(g, c); });
    // gdi32.dll (1)
    bind_route(g, Conv::Stdcall, "gdi32.dll", "GetPixelFormat", 1u, [&g](Cpu& c) -> uint32_t { return wave11::get_pixel_format(g, c); });
    // imm32.dll (2)
    bind_route(g, Conv::Stdcall, "imm32.dll", "ImmIsUIMessageA", 4u, [](Cpu&) -> uint32_t { return wave11::imm_is_ui_message_a(); });
    bind_route(g, Conv::Stdcall, "imm32.dll", "ImmSetCompositionStringW", 6u, [&g](Cpu&) -> uint32_t { return wave11::imm_no_context(g); });
    // kernel32.dll (4)
    bind_route(g, Conv::Stdcall, "kernel32.dll", "DosDateTimeToFileTime", 3u, [&g](Cpu& c) -> uint32_t { return wave11::dos_date_time_to_file_time(g, c); });
    bind_route(g, Conv::Stdcall, "kernel32.dll", "FillConsoleOutputAttribute", 5u, [&g](Cpu&) -> uint32_t { return wave11::fill_console_output(g); });
    bind_route(g, Conv::Stdcall, "kernel32.dll", "FillConsoleOutputCharacterA", 5u, [&g](Cpu&) -> uint32_t { return wave11::fill_console_output(g); });
    bind_route(g, Conv::Stdcall, "kernel32.dll", "SetLocalTime", 1u, [&g](Cpu& c) -> uint32_t { return wave11::set_local_time(g, c); });
    // mscoree.dll (1)
    bind_route(g, Conv::Stdcall, "mscoree.dll", "CorBindToRuntimeEx", 6u, [&g](Cpu& c) -> uint32_t { return wave11::cor_bind_to_runtime_ex(g, c); });
    // msvcrt.dll (6, cdecl)
    bind_route(g, Conv::Cdecl, "msvcrt.dll", "_CItan", 0u, [](Cpu& c) -> uint32_t { return wave11::ci_tan(c); });
    bind_route(g, Conv::Cdecl, "msvcrt.dll", "_getdrives", 0u, [&g](Cpu& c) -> uint32_t { return wave11::get_drives(g, c); });
    bind_route(g, Conv::Cdecl, "msvcrt.dll", "_snwprintf", 3u, [&g](Cpu& c) -> uint32_t { return wave11::snwprintf_route(g, c); });
    bind_route(g, Conv::Cdecl, "msvcrt.dll", "log10", 2u, [](Cpu& c) -> uint32_t { return wave11::log10_route(c); });
    bind_route(g, Conv::Cdecl, "msvcrt.dll", "wcstoul", 3u, [&g](Cpu& c) -> uint32_t { return wave11::wcstoul_route(g, c); });
    bind_route(g, Conv::Cdecl, "msvcrt.dll", "wctomb", 2u, [&g](Cpu& c) -> uint32_t { return wave11::wctomb_route(g, c); });
    // rpcrt4.dll (3)
    bind_route(g, Conv::Stdcall, "rpcrt4.dll", "RpcStringFreeA", 1u, [&g](Cpu& c) -> uint32_t { return wave11::rpc_string_free_a(g, c); });
    bind_route(g, Conv::Stdcall, "rpcrt4.dll", "UuidCreate", 1u, [&g](Cpu& c) -> uint32_t { return wave11::uuid_create(g, c); });
    bind_route(g, Conv::Stdcall, "rpcrt4.dll", "UuidToStringA", 2u, [&g](Cpu& c) -> uint32_t { return wave11::uuid_to_string_a(g, c); });
    // shell32.dll (1)
    bind_route(g, Conv::Stdcall, "shell32.dll", "ExtractIconA", 3u, [&g](Cpu& c) -> uint32_t { return wave11::extract_icon_a(g, c); });
    // shlwapi.dll (4)
    bind_route(g, Conv::Stdcall, "shlwapi.dll", "PathAddBackslashA", 1u, [&g](Cpu& c) -> uint32_t { return wave11::path_add_backslash_a(g, c); });
    bind_route(g, Conv::Stdcall, "shlwapi.dll", "PathIsUNCA", 1u, [&g](Cpu& c) -> uint32_t { return wave11::path_is_unc_a(g, c); });
    bind_route(g, Conv::Stdcall, "shlwapi.dll", "PathStripToRootA", 1u, [&g](Cpu& c) -> uint32_t { return wave11::path_strip_to_root_a(g, c); });
    bind_route(g, Conv::Stdcall, "shlwapi.dll", "UrlUnescapeA", 4u, [&g](Cpu& c) -> uint32_t { return wave11::url_unescape_a(g, c); });
    // user32.dll (28)
    bind_route(g, Conv::Stdcall, "user32.dll", "CopyAcceleratorTableA", 3u, [&g](Cpu& c) -> uint32_t { return wave11::copy_accelerator_table_a(g, c); });
    bind_route(g, Conv::Stdcall, "user32.dll", "CountClipboardFormats", 0u, [](Cpu&) -> uint32_t { return wave11::count_clipboard_formats(); });
    bind_route(g, Conv::Stdcall, "user32.dll", "CreateIconFromResource", 4u, [&g](Cpu& c) -> uint32_t { return wave11::create_icon_from_resource(g, c); });
    bind_route(g, Conv::Stdcall, "user32.dll", "CreateMenu", 0u, [&g](Cpu&) -> uint32_t { return wave11::create_menu(g); });
    bind_route(g, Conv::Stdcall, "user32.dll", "DefFrameProcA", 5u, [&g](Cpu& c) -> uint32_t { return wave11::def_frame_proc_a(g, c); });
    bind_route(g, Conv::Stdcall, "user32.dll", "DialogBoxIndirectParamW", 5u, [&g](Cpu& c) -> uint32_t { return wave11::dialog_box_indirect_param_w(g, c); });
    bind_route(g, Conv::Stdcall, "user32.dll", "GetClipboardSequenceNumber", 0u, [](Cpu&) -> uint32_t { return wave11::get_clipboard_sequence_number(); });
    bind_route(g, Conv::Stdcall, "user32.dll", "GetDCEx", 3u, [&g](Cpu& c) -> uint32_t { return wave11::get_dc_ex(g, c); });
    bind_route(g, Conv::Stdcall, "user32.dll", "GetDialogBaseUnits", 0u, [](Cpu&) -> uint32_t { return wave11::get_dialog_base_units(); });
    bind_route(g, Conv::Stdcall, "user32.dll", "GetNextDlgGroupItem", 3u, [&g](Cpu& c) -> uint32_t { return wave11::get_next_dlg_group_item(g, c); });
    bind_route(g, Conv::Stdcall, "user32.dll", "GetScrollInfo", 3u, [&g](Cpu& c) -> uint32_t { return wave11::get_scroll_info(g, c); });
    bind_route(g, Conv::Stdcall, "user32.dll", "GrayStringA", 9u, [&g](Cpu& c) -> uint32_t { return wave11::gray_string_a(g, c); });
    bind_route(g, Conv::Stdcall, "user32.dll", "InSendMessage", 0u, [](Cpu&) -> uint32_t { return wave11::in_send_message(); });
    bind_route(g, Conv::Stdcall, "user32.dll", "InsertMenuA", 5u, [&g](Cpu&) -> uint32_t { return wave11::insert_menu_a(g); });
    bind_route(g, Conv::Stdcall, "user32.dll", "LoadBitmapA", 2u, [&g](Cpu& c) -> uint32_t { return wave11::load_bitmap_a(g, c); });
    bind_route(g, Conv::Stdcall, "user32.dll", "MapDialogRect", 2u, [&g](Cpu& c) -> uint32_t { return wave11::map_dialog_rect(g, c); });
    bind_route(g, Conv::Stdcall, "user32.dll", "ReuseDDElParam", 5u, [&g](Cpu&) -> uint32_t { return wave11::reuse_dde_elparam(g); });
    bind_route(g, Conv::Stdcall, "user32.dll", "ScrollWindow", 5u, [&g](Cpu& c) -> uint32_t { return wave11::scroll_window(g, c); });
    bind_route(g, Conv::Stdcall, "user32.dll", "ScrollWindowEx", 8u, [&g](Cpu& c) -> uint32_t { return wave11::scroll_window_ex(g, c); });
    bind_route(g, Conv::Stdcall, "user32.dll", "SendNotifyMessageA", 4u, [&g](Cpu& c) -> uint32_t { return wave11::send_notify_message_a(g, c); });
    bind_route(g, Conv::Stdcall, "user32.dll", "SetDlgItemInt", 4u, [&g](Cpu& c) -> uint32_t { return wave11::set_dlg_item_int(g, c); });
    bind_route(g, Conv::Stdcall, "user32.dll", "SetScrollInfo", 4u, [&g](Cpu& c) -> uint32_t { return wave11::set_scroll_info(g, c); });
    bind_route(g, Conv::Stdcall, "user32.dll", "SetWindowContextHelpId", 2u, [&g, st](Cpu& c) -> uint32_t { return wave11::set_window_context_help_id(g, c, *st); });
    bind_route(g, Conv::Stdcall, "user32.dll", "ShowOwnedPopups", 2u, [&g](Cpu& c) -> uint32_t { return wave11::show_owned_popups(g, c); });
    bind_route(g, Conv::Stdcall, "user32.dll", "ShowWindowAsync", 2u, [&g](Cpu& c) -> uint32_t { return wave11::show_window_async(g, c); });
    bind_route(g, Conv::Stdcall, "user32.dll", "TabbedTextOutA", 8u, [&g](Cpu& c) -> uint32_t { return wave11::tabbed_text_out_a(g, c); });
    bind_route(g, Conv::Stdcall, "user32.dll", "TrackPopupMenuEx", 6u, [&g](Cpu&) -> uint32_t { return wave11::track_popup_menu_ex(g); });
    bind_route(g, Conv::Stdcall, "user32.dll", "UnpackDDElParam", 4u, [&g](Cpu& c) -> uint32_t { return wave11::unpack_dde_elparam(g, c); });
    // wininet.dll (2)
    bind_route(g, Conv::Stdcall, "wininet.dll", "HttpAddRequestHeadersA", 4u, [&g](Cpu&) -> uint32_t { return wave11::http_add_request_headers_a(g); });
    bind_route(g, Conv::Stdcall, "wininet.dll", "InternetGetLastResponseInfoA", 3u, [&g](Cpu& c) -> uint32_t { return wave11::internet_get_last_response_info_a(g, c); });
    // winmm.dll (9)
    bind_route(g, Conv::Stdcall, "winmm.dll", "auxGetDevCapsA", 3u, [&g](Cpu& c) -> uint32_t { return wave11::aux_get_dev_caps_a(g, c); });
    bind_route(g, Conv::Stdcall, "winmm.dll", "auxGetNumDevs", 0u, [](Cpu&) -> uint32_t { return wave11::aux_get_num_devs(); });
    bind_route(g, Conv::Stdcall, "winmm.dll", "auxGetVolume", 2u, [&g](Cpu& c) -> uint32_t { return wave11::aux_get_volume(g, c); });
    bind_route(g, Conv::Stdcall, "winmm.dll", "auxSetVolume", 2u, [](Cpu&) -> uint32_t { return wave11::aux_set_volume(); });
    bind_route(g, Conv::Stdcall, "winmm.dll", "midiOutReset", 1u, [](Cpu&) -> uint32_t { return wave11::midi_out_reset(); });
    bind_route(g, Conv::Stdcall, "winmm.dll", "mmioAdvance", 3u, [](Cpu&) -> uint32_t { return wave11::mmio_advance(); });
    bind_route(g, Conv::Stdcall, "winmm.dll", "mmioCreateChunk", 3u, [](Cpu&) -> uint32_t { return wave11::mmio_create_chunk(); });
    bind_route(g, Conv::Stdcall, "winmm.dll", "mmioSetInfo", 3u, [](Cpu&) -> uint32_t { return wave11::mmio_set_info(); });
    bind_route(g, Conv::Stdcall, "winmm.dll", "mmioWrite", 3u, [](Cpu&) -> uint32_t { return wave11::mmio_write(); });
}

}  // namespace x86

#ifdef X86_DELAY_WAVE12_INCLUDE
#undef X86_DELAY_WAVE12_INCLUDE
#include "x86_wave12_routes.h"
#endif
