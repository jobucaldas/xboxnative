// SPDX-License-Identifier: GPL-3.0-or-later
// PE32 routes: 96 names in 20 DLLs that Guest::register_all() does not bind, and 21 ordinals. They span avifil32,
// cabinet, comctl32, gdi32, glu32, kernel32, mscms, msi, msimg32, msvfw32, netapi32, ole32, oleacc, oleaut32, psapi, rpcrt4,
// shlwapi, user32, userenv and ws2_32. register_wave14_routes() skips every name and ordinal that is already bound, so a second call
// changes nothing and a route bound earlier is kept.
//
// Calling conventions and dword counts come from the Wine 10.0 spec files. Every name is stdcall, except the cabinet names, which are
// cdecl. A double argument is two dwords, so gluLookAt takes 18 dwords and VarBstrFromDate takes 5. The ordinals follow the same
// tables: cabinet 20 to 23, comctl32 16, msi 90, msvfw32 2, and oleaut32 10, 13 to 15, 19 to 24, 35, 114, 184 and 185.
//
// Each route does one of these:
//  - Does the work: GetNumberFormatA formats a plain decimal value. UuidToStringW and RpcStringFreeW keep a guest string on the
//    heap. StrCmpW, PathGetCharTypeW and PathRemoveExtensionW read guest strings. UrlCreateFromPathA and W convert a drive path.
//    UnlockFileEx and ProcessIdToSessionId check their arguments. gluErrorString caches one guest string per message.
//  - Forwards to a route that is bound: AlphaBlend to GdiAlphaBlend, MessageBoxExW to MessageBoxW, WSASocketW to socket, and
//    SHGetValueA to RegOpenKeyExA, RegQueryValueExA and RegCloseKey.
//  - Answers from fixed host state: no cabinet, image list, colour profile, SAFEARRAY, object, address or Netbios session exists here,
//    so each call answers with the failure code for that surface.
//  - Fails closed with the Win32, HRESULT, RPC or WSA code for the surface: ERROR_CALL_NOT_IMPLEMENTED where no backend exists,
//    ERROR_INVALID_HANDLE where no handle of that kind can exist here, and ERROR_INVALID_PARAMETER for bad arguments.
//  - Checks every guest range before use. A range that ends past 4 GiB is refused.
//
// Where this header differs from Wine 10.0 (checked against the Wine 10.0 source unless noted):
//  - PathGetCharTypeW: the flag values are the ones in Wine's shlwapi.h, INVALID 0, LFNCHAR 1, SHORTCHAR 2, WILD 4 and SEPARATOR 8.
//    The classification follows Wine's kernelbase/path.c.
//  - PathRemoveExtensionW: the scan stops at a backslash, a forward slash or a space. Wine's PathFindExtensionW stops only at a
//    backslash and a space, so a forward slash is not a separator there.
//  - StrCmpW: UTF-16 code units are compared in order and the result is -1, 0 or 1. Wine compares with CompareStringW under the
//    thread locale. A NULL pointer is less than any string and equal to NULL. An unreadable string is ERROR_INVALID_PARAMETER and 0.
//  - UrlCreateFromPathA and UrlCreateFromPathW: only a drive path is converted, a letter, a colon and then a backslash or a forward
//    slash. Any other path is E_INVALIDARG. Wine converts other forms and returns S_FALSE for a path that already has a scheme. The
//    slash and escape rules, and the length written on success, are not checked against Wine's UrlEscapeW.
//    A nonzero reserved value and a NULL output are E_INVALIDARG, as Wine returns them.
//  - GetNumberFormatA: the locale is ignored, so the defaults are "." for the decimal point, "," for thousands and two fraction
//    digits. dwFlags is ignored. Wine rejects LOCALE_NOUSEROVERRIDE with a format. A format's Grouping, LeadingZero and NegativeOrder
//    are ignored. A fraction is cut to NumDigits, not rounded. A NumDigits above 32 is ERROR_INVALID_PARAMETER. NULL separators are
//    ERROR_INVALID_PARAMETER, as Wine returns them. A value of up to 255 characters is read here. Wine copies the value into a 128-unit buffer, so it cuts a longer value.
//  - RpcStringFreeW: *String is cleared. Only a string that UuidToStringW returned and that is still live is released. Wine frees any
//    pointer it is given and leaves *String alone.
//  - UuidToStringW: an unreadable UUID or output is RPC_S_INVALID_ARG, which Wine does not check. At most 4096 strings are live at
//    once, and the next one is RPC_S_OUT_OF_MEMORY. Wine has no such cap.
//  - DestroyEnvironmentBlock: always FALSE with ERROR_INVALID_PARAMETER, since no environment block is created here. Wine calls
//    RtlDestroyEnvironment and returns TRUE when that succeeds.
//  - UrlCreateFromPathA: the path is read one byte to one UTF-16 unit (Latin-1), and the URL is written back the same way. Wine converts
//    through the active code page.
//  - Netbios: every command returns NRC_SYSTEM (0x40), and the NCB result fields are set to it. Wine returns NRC_INVADDRESS (0x39) for a
//    NULL NCB and dispatches on the command.
//  - ProcessIdToSessionId: the current process ID and 0 both give session 1. Any other ID is ERROR_INVALID_PARAMETER. Wine opens the
//    process to ask the session.
//  - IsProcessInJob: only the current process pseudo handle with a NULL job is answered, as FALSE. Any other handle is
//    ERROR_INVALID_HANDLE. Wine asks NtIsProcessInJob for every handle.
//  - UnlockFileEx: checks the OVERLAPPED for readability and ignores hEvent, then forwards to kernel32 UnlockFile, as Wine 10.0
//    dlls/kernelbase/file.c does. A nonzero reserved value is ERROR_INVALID_PARAMETER, as Wine checks it. An unreadable OVERLAPPED is
//    ERROR_INVALID_PARAMETER, which Wine does not check. The handle and the lock are checked by UnlockFile.
//  - gluErrorString: the table has the standard codes 0x0500 to 0x0505. An unknown code returns "unknown error" here, where Wine returns
//    NULL. Wine also has strings for 0x8031 (table too large) and 0x0506 (invalid framebuffer operation), which are not modeled here.
//  - SHGetValueA: the value is read with RegQueryValueExA, not with the SHQueryValueExA helper. An empty subkey is the same key, as
//    Wine opens it. The route sets no last error of its own, so the registry routes set it.
//  - The image list, cabinet, colour profile, SAFEARRAY, object, address and remaining stubs return fixed values. Their
//    behavior beyond the calling convention and dword count was not checked against Wine 10.0.
//
// Known limits, each also stated at its route: no image list, cabinet, colour profile, SAFEARRAY, object, address or Netbios session
// exists here. The GDI device contexts are the ones the guest and the host already hold.
#pragma once
#include <cstdint>
#include <cstring>
#include <functional>
#include <initializer_list>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>
#include "x86_guest.h"

namespace x86 {
namespace wave14 {

// Win32, HRESULT, RPC, WSA, GDI and NCB codes (winerror.h, winnls.h, ole2.h, rpc.h, winuser.h, winsock2.h, wingdi.h, nb30.h).
constexpr uint32_t kErrInvalidHandle = 6u, kErrFileNotFound = 2u, kErrOutOfMemory = 14u, kErrInvalidParameter = 87u;
constexpr uint32_t kErrInsufficientBuffer = 122u, kErrCallNotImplemented = 120u, kErrInvalidMenuHandle = 1401u;
constexpr uint32_t kHrOk = 0u, kHrFalse = 1u, kHrNotImplemented = 0x80004001u, kHrNoInterface = 0x80004002u, kHrPointer = 0x80004003u;
constexpr uint32_t kHrInvalidArg = 0x80070057u, kHrNoObject = 0x800401E3u;
constexpr uint32_t kRpcOk = 0u, kRpcOutOfMemory = 14u, kRpcInvalidArg = 87u;
constexpr uint32_t kWsaHostNotFound = 11001u, kNrcSystem = 0x40u;

// Fixed values: the failure value, the flags, the sizes and the answers of this host.
constexpr uint32_t kFail = 0xFFFFFFFFu;  // -1: CLR_NONE, INSTALLSTATE_UNKNOWN and the other -1 failure results
constexpr uint32_t kCurrentProcess = 0xFFFFFFFFu, kClrInvalid = 0xFFFFFFFFu, kDefaultDcPenColor = 0u, kSessionId = 1u;
constexpr uint32_t kGctInvalid = 0x0u, kGctLfnChar = 0x1u, kGctShortChar = 0x2u, kGctWild = 0x4u, kGctSeparator = 0x8u;
constexpr uint32_t kVideoForWindowsVersion = 0x0001000Au, kKeyQueryValue = 0x1u;
constexpr uint32_t kMaxPathChars = 260u, kMaxWideChars = 0x8000u, kMaxKeyChars = 255u, kMaxSeparatorChars = 8u, kMaxNumberChars = 255u;
constexpr uint32_t kMaxNumberDigits = 32u, kDefaultNumberDigits = 2u, kNumberFmtBytes = 24u, kOverlappedBytes = 20u;
constexpr uint32_t kNcbBytes = 64u, kUuidBytes = 16u, kUuidChars = 36u, kPerfBytes = 12u, kNumberFmtDecimalOffset = 12u;
constexpr uint32_t kNumberFmtThousandOffset = 16u;

// ---- helpers: each one checks its guest ranges before use, and this header depends on no other route header ----

// Guest pointers are checked before use. A range that ends past 4 GiB is refused.
inline bool readable(const Memory& mem, uint32_t addr, uint32_t size) {
    return addr != 0u && size != 0u && uint64_t(addr) + size <= 0x100000000ull && mem.range_accessible(addr, size, PROT_R);
}
inline bool writable(const Memory& mem, uint32_t addr, uint32_t size) {
    return addr != 0u && size != 0u && uint64_t(addr) + size <= 0x100000000ull && mem.range_accessible(addr, size, PROT_W);
}
// The address `off` bytes past `base`, for a range the caller has already checked, so it cannot wrap.
inline uint32_t addr_add(uint32_t base, uint64_t off) { return static_cast<uint32_t>(uint64_t(base) + off); }

// Reads a NUL-terminated ANSI string of at most `max` bytes. False when it is unreadable, unterminated or too long.
inline bool read_ansi(Memory& mem, uint32_t p, uint32_t max, std::string& out) {
    out.clear();
    for (uint32_t i = 0u; i <= max; ++i) {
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

// Reads a NUL-terminated UTF-16 string of at most `max` units. False when it is unreadable, unterminated or too long.
inline bool read_wide(Memory& mem, uint32_t p, uint32_t max, std::u16string& out) {
    out.clear();
    if (p == 0u) return false;
    for (uint32_t i = 0u; i <= max; ++i) {
        const uint64_t at = uint64_t(p) + 2u * uint64_t(i);
        if (at + 2u > 0x100000000ull) return false;
        const uint32_t addr = static_cast<uint32_t>(at);
        if (!readable(mem, addr, 2u)) return false;
        const char16_t unit = static_cast<char16_t>(mem.r(addr, 2u));
        if (unit == u'\0') return true;
        if (i == max) return false;
        out.push_back(unit);
    }
    return false;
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

// Clears a pointer-sized output when it is writable. A NULL or unwritable output is left alone.
inline void clear_pointer(Memory& mem, uint32_t p) {
    if (writable(mem, p, 4u)) mem.w32(p, 0u);
}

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

// ---- gdi32.dll ----

// The destination and the source DCs must both be known. Only the pair is checked: no pixel is copied, because no surface exists here.
inline uint32_t gdi_alpha_blend(Guest& g, Cpu& c) {
    if (!dc_known(g, c.arg(0u)) || !dc_known(g, c.arg(5u))) return bad_handle(g);
    return not_implemented(g);
}

// The DC's pen colour is kept per Guest, starting at black. The previous colour is returned. An unknown DC, including NULL, is
// CLR_INVALID with ERROR_INVALID_HANDLE.
inline uint32_t set_dc_pen_color(Guest& g, Cpu& c, std::map<uint32_t, uint32_t>& colors) {
    const uint32_t hdc = c.arg(0u), color = c.arg(1u);
    if (!dc_known(g, hdc)) return fail(g, kErrInvalidHandle, kClrInvalid);
    const auto found = colors.find(hdc);
    const uint32_t previous = found == colors.end() ? kDefaultDcPenColor : found->second;
    colors[hdc] = color;
    return previous;
}

// ---- glu32.dll ----

// The lazily allocated guest strings for gluErrorString, one per message. A failed allocation is NULL.
struct GluStrings {
    std::map<std::string, uint32_t> addresses;
};

// The string for the GL or GLU error code, on the guest heap. Each message is allocated once and then reused. An unknown code is
// "unknown error", and a failed allocation returns NULL.
inline uint32_t glu_error_string(Guest& g, Cpu& c, GluStrings& cache) {
    const char* text = "unknown error";
    switch (c.arg(0u)) {
        case 0x0000u: text = "no error"; break;
        case 0x0500u: text = "invalid enumerant"; break;
        case 0x0501u: text = "invalid value"; break;
        case 0x0502u: text = "invalid operation"; break;
        case 0x0503u: text = "stack overflow"; break;
        case 0x0504u: text = "stack underflow"; break;
        case 0x0505u: text = "out of memory"; break;
        default: break;
    }
    const std::string key(text);
    const auto found = cache.addresses.find(key);
    if (found != cache.addresses.end()) return found->second;
    const uint32_t size = static_cast<uint32_t>(key.size() + 1u);
    const uint32_t addr = g.heap.try_alloc(size);
    if (addr == 0u) return 0u;
    g.mem.write_bytes(addr, text, size);
    cache.addresses[key] = addr;
    return addr;
}

// ---- kernel32.dll ----

// The integer and fraction digits of a plain decimal value: an optional sign, the integer digits, and an optional dot with the
// fraction digits. At least one digit is required.
struct NumberText {
    bool negative = false;
    std::string integer;
    std::string fraction;
};

inline bool is_ascii_digit(char ch) { return ch >= '0' && ch <= '9'; }

inline bool parse_number(const std::string& text, NumberText& out) {
    size_t i = 0u;
    if (i < text.size() && (text[i] == '+' || text[i] == '-')) {
        out.negative = text[i] == '-';
        ++i;
    }
    while (i < text.size() && is_ascii_digit(text[i])) out.integer.push_back(text[i++]);
    if (i < text.size() && text[i] == '.') {
        ++i;
        while (i < text.size() && is_ascii_digit(text[i])) out.fraction.push_back(text[i++]);
    }
    return i == text.size() && (!out.integer.empty() || !out.fraction.empty());
}

// The integer part has no leading zeros, but keeps one digit. Thousands are grouped every three digits. The fraction is cut to
// `digits` and padded with zeros to that length. The fraction is cut, not rounded.
inline std::string format_number(const NumberText& number, uint32_t digits, const std::string& decimal, const std::string& thousand) {
    const size_t first = number.integer.find_first_not_of('0');
    const std::string integer = first == std::string::npos ? std::string("0") : number.integer.substr(first);
    std::string fraction = number.fraction.substr(0u, digits);
    fraction.append(digits - fraction.size(), '0');
    std::string out = number.negative ? std::string("-") : std::string();
    for (size_t i = 0u; i < integer.size(); ++i) {
        if (i > 0u && (integer.size() - i) % 3u == 0u) out += thousand;
        out.push_back(integer[i]);
    }
    if (digits > 0u) out += decimal + fraction;
    return out;
}

// GetNumberFormatA: the value is formatted with the default separators, or with the format's NumDigits and separators. A zero
// capacity asks for the length, which includes the NUL. A buffer too short is ERROR_INSUFFICIENT_BUFFER.
inline uint32_t get_number_format_a(Guest& g, Cpu& c) {
    const uint32_t value_ptr = c.arg(2u), format = c.arg(3u), out = c.arg(4u);
    const int32_t capacity = static_cast<int32_t>(c.arg(5u));
    std::string value;
    if (capacity < 0 || !read_ansi(g.mem, value_ptr, kMaxNumberChars, value)) return fail(g, kErrInvalidParameter);
    NumberText number;
    if (!parse_number(value, number)) return fail(g, kErrInvalidParameter);
    uint32_t digits = kDefaultNumberDigits;
    std::string decimal = ".", thousand = ",";
    if (format != 0u) {
        if (!readable(g.mem, format, kNumberFmtBytes)) return fail(g, kErrInvalidParameter);
        digits = g.mem.r32(format);
        if (digits > kMaxNumberDigits) return fail(g, kErrInvalidParameter);
        const uint32_t decimal_ptr = g.mem.r32(addr_add(format, kNumberFmtDecimalOffset));
        const uint32_t thousand_ptr = g.mem.r32(addr_add(format, kNumberFmtThousandOffset));
        if (!read_ansi(g.mem, decimal_ptr, kMaxSeparatorChars, decimal) || !read_ansi(g.mem, thousand_ptr, kMaxSeparatorChars, thousand)) {
            return fail(g, kErrInvalidParameter);
        }
    }
    const std::string text = format_number(number, digits, decimal, thousand);
    const uint32_t need = static_cast<uint32_t>(text.size()) + 1u;
    if (capacity == 0) return need;
    if (static_cast<uint32_t>(capacity) < need) return fail(g, kErrInsufficientBuffer);
    if (!writable(g.mem, out, need)) return fail(g, kErrInvalidParameter);
    g.mem.write_bytes(out, text.c_str(), need);
    return need;
}

// The reserved value must be 0 and the OVERLAPPED must be readable, or the call is ERROR_INVALID_PARAMETER. Wine 10.0 checks the
// reserved value first, in kernelbase/file.c. The offset is read from the OVERLAPPED, and the call forwards to kernel32 UnlockFile,
// which checks the handle and the lock. The hEvent field is not used. Unbound, UnlockFile is ERROR_CALL_NOT_IMPLEMENTED and FALSE.
inline uint32_t unlock_file_ex(Guest& g, Cpu& c) {
    const uint32_t overlapped = c.arg(4u);
    if (c.arg(1u) != 0u || !readable(g.mem, overlapped, kOverlappedBytes)) return fail(g, kErrInvalidParameter);
    const uint32_t offset_low = g.mem.r32(addr_add(overlapped, 8u)), offset_high = g.mem.r32(addr_add(overlapped, 12u));
    return forward(g, c, "kernel32.dll", "UnlockFile", {c.arg(0u), offset_low, offset_high, c.arg(2u), c.arg(3u)});
}

// The current process, or 0, is session 1. Any other process is ERROR_INVALID_PARAMETER and FALSE, since no other process exists here.
inline uint32_t process_id_to_session_id(Guest& g, Cpu& c) {
    const uint32_t pid = c.arg(0u), session = c.arg(1u);
    if (!writable(g.mem, session, 4u)) return fail(g, kErrInvalidParameter);
    if (pid != 0u && pid != Guest::process_id) return fail(g, kErrInvalidParameter);
    g.mem.w32(session, kSessionId);
    return 1u;
}

// The current process pseudo handle with no job is not in a job, so the result is FALSE. Any other handle is ERROR_INVALID_HANDLE.
// The result must be writable, or the call is ERROR_INVALID_PARAMETER.
inline uint32_t is_process_in_job(Guest& g, Cpu& c) {
    const uint32_t process = c.arg(0u), job = c.arg(1u), result = c.arg(2u);
    if (!writable(g.mem, result, 4u)) return fail(g, kErrInvalidParameter);
    if (process != kCurrentProcess || job != 0u) return bad_handle(g);
    g.mem.w32(result, 0u);
    return 1u;
}

// ---- rpcrt4.dll ----

// Appends `digits` lowercase hex digits of `value`, most significant first.
inline void append_hex(std::u16string& out, uint32_t value, uint32_t digits) {
    for (uint32_t i = digits; i-- > 0u;) {
        const uint32_t nibble = (value >> (4u * i)) & 0xFu;
        out.push_back(static_cast<char16_t>(nibble < 10u ? u'0' + nibble : u'a' + (nibble - 10u)));
    }
}

// Reads `n` bytes starting at `off` as a little-endian value.
inline uint32_t read_le(const uint8_t* bytes, uint32_t off, uint32_t n) {
    uint32_t value = 0u;
    for (uint32_t i = n; i-- > 0u;) value = (value << 8u) | static_cast<uint32_t>(bytes[off + i]);
    return value;
}

// The guest strings that UuidToStringW has handed out and that are not yet freed, per Guest. A new string is refused past the cap.
struct State {
    std::set<uint32_t> uuid_strings;
};
constexpr uint32_t kMaxUuidStrings = 4096u;

// The UUID as 8-4-4-4-12 lowercase hex: Data1 little-endian, then Data2 and Data3 little-endian, then Data4 in byte order. A NULL
// UUID is the nil UUID. The string is copied to the guest heap and the pointer is written to the output.
inline uint32_t uuid_to_string_w(Guest& g, Cpu& c, State& state) {
    const uint32_t uuid = c.arg(0u), out = c.arg(1u);
    if (!writable(g.mem, out, 4u)) return kRpcInvalidArg;
    g.mem.w32(out, 0u);
    uint8_t bytes[kUuidBytes] = {};
    if (uuid != 0u) {
        if (!readable(g.mem, uuid, kUuidBytes)) return kRpcInvalidArg;
        for (uint32_t i = 0u; i < kUuidBytes; ++i) bytes[i] = g.mem.r8(addr_add(uuid, i));
    }
    std::u16string text;
    append_hex(text, read_le(bytes, 0u, 4u), 8u);
    text.push_back(u'-');
    append_hex(text, read_le(bytes, 4u, 2u), 4u);
    text.push_back(u'-');
    append_hex(text, read_le(bytes, 6u, 2u), 4u);
    text.push_back(u'-');
    for (uint32_t i = 8u; i < kUuidBytes; ++i) {
        if (i == 10u) text.push_back(u'-');
        append_hex(text, bytes[i], 2u);
    }
    if (state.uuid_strings.size() >= kMaxUuidStrings) return kRpcOutOfMemory;
    const uint32_t dst = g.heap.try_alloc(2u * (kUuidChars + 1u));
    if (dst == 0u) return kRpcOutOfMemory;
    for (size_t i = 0u; i < text.size(); ++i) g.mem.w(addr_add(dst, 2u * uint64_t(i)), static_cast<uint32_t>(text[i]), 2u);
    g.mem.w(addr_add(dst, 2u * uint64_t(kUuidChars)), 0u, 2u);
    state.uuid_strings.insert(dst);
    g.mem.w32(out, dst);
    return kRpcOk;
}

// A string that UuidToStringW returned and that is still live is released from the guest heap. The pointer is cleared in every case.
inline uint32_t rpc_string_free_w(Guest& g, Cpu& c, State& state) {
    const uint32_t string = c.arg(0u);
    if (!writable(g.mem, string, 4u)) return kRpcInvalidArg;
    const uint32_t ptr = g.mem.r32(string);
    if (state.uuid_strings.erase(ptr) != 0u) g.heap.release(ptr);
    g.mem.w32(string, 0u);
    return kRpcOk;
}

// ---- shlwapi.dll ----

// The subkey is opened with RegOpenKeyExA when it is not empty, and the value is read with RegQueryValueExA from that key or from
// hkey itself. The opened key is closed again. The result is the registry status, so 0, 2, 87 or 234 are returned as they come.
// An unreadable subkey is ERROR_INVALID_PARAMETER. A registry route that is not bound is ERROR_CALL_NOT_IMPLEMENTED.
inline uint32_t sh_get_value_a(Guest& g, Cpu& c) {
    const uint32_t hkey = c.arg(0u), subkey = c.arg(1u), value = c.arg(2u), type = c.arg(3u), data = c.arg(4u), data_len = c.arg(5u);
    std::string name;
    if (subkey != 0u && !read_ansi(g.mem, subkey, kMaxKeyChars, name)) return kErrInvalidParameter;
    uint32_t target = hkey, opened = 0u;
    if (!name.empty()) {
        const uint32_t handle_out = g.heap.try_alloc(4u);
        if (handle_out == 0u) return kErrOutOfMemory;
        const auto open_result = call_route(g, c, "advapi32.dll", "RegOpenKeyExA", {hkey, subkey, 0u, kKeyQueryValue, handle_out});
        if (!open_result) {
            g.heap.release(handle_out);
            return kErrCallNotImplemented;
        }
        if (*open_result != 0u) {
            g.heap.release(handle_out);
            return *open_result;
        }
        opened = g.mem.r32(handle_out);
        g.heap.release(handle_out);
        target = opened;
    }
    const auto query = call_route(g, c, "advapi32.dll", "RegQueryValueExA", {target, value, 0u, type, data, data_len});
    if (opened != 0u) call_route(g, c, "advapi32.dll", "RegCloseKey", {opened});
    return query ? *query : kErrCallNotImplemented;
}

// Compares two UTF-16 strings by code unit. A NULL string is less than any string and equal to NULL. An unreadable string is
// ERROR_INVALID_PARAMETER and 0. The result is -1, 0 or 1.
inline uint32_t str_cmp_w(Guest& g, Cpu& c) {
    const uint32_t left = c.arg(0u), right = c.arg(1u);
    if (left == 0u || right == 0u) {
        if (left == right) return 0u;
        return left == 0u ? kFail : 1u;
    }
    std::u16string a, b;
    if (!read_wide(g.mem, left, kMaxWideChars, a) || !read_wide(g.mem, right, kMaxWideChars, b)) return fail(g, kErrInvalidParameter);
    const size_t common = a.size() < b.size() ? a.size() : b.size();
    for (size_t i = 0u; i < common; ++i) {
        if (a[i] != b[i]) return a[i] < b[i] ? kFail : 1u;
    }
    if (a.size() == b.size()) return 0u;
    return a.size() < b.size() ? kFail : 1u;
}

// The character class of a code unit, as Wine's kernelbase PathGetCharTypeW classifies it.
inline bool is_ascii_alnum(char16_t ch) {
    return (ch >= u'0' && ch <= u'9') || (ch >= u'A' && ch <= u'Z') || (ch >= u'a' && ch <= u'z');
}
inline uint32_t path_get_char_type_w(Cpu& c) {
    const char16_t ch = static_cast<char16_t>(c.arg(0u) & 0xFFFFu);
    if (ch == u'\0' || ch < u' ' || ch == u'<' || ch == u'>' || ch == u'"' || ch == u'|' || ch == u'/') return kGctInvalid;
    if (ch == u'*' || ch == u'?') return kGctWild;
    if (ch == u'\\' || ch == u':') return kGctSeparator;
    uint32_t flags = 0u;
    if (static_cast<uint32_t>(ch) < 126u) {
        const bool odd_not_semicolon = (static_cast<uint32_t>(ch) & 1u) != 0u && ch != u';';
        if (odd_not_semicolon || is_ascii_alnum(ch) || ch == u'$' || ch == u'&' || ch == u'(' || ch == u'.' || ch == u'@' ||
            ch == u'^' || ch == u'\'' || ch == u'`') {
            flags |= kGctShortChar;
        }
    } else {
        flags |= kGctShortChar;
    }
    flags |= kGctLfnChar;
    return flags;
}

// The last dot in the leaf is cut, with the NUL written over it. The scan stops at a backslash, a forward slash or a space, where no
// extension is found. A NULL or unreadable path does nothing. A dot in a page that is not writable is ERROR_INVALID_PARAMETER.
inline uint32_t path_remove_extension_w(Guest& g, Cpu& c) {
    const uint32_t path = c.arg(0u);
    std::u16string text;
    if (!read_wide(g.mem, path, kMaxWideChars, text)) return 0u;
    for (size_t i = text.size(); i-- > 0u;) {
        const char16_t ch = text[i];
        if (ch == u'.') {
            const uint32_t at = addr_add(path, 2u * uint64_t(i));
            if (!writable(g.mem, at, 2u)) return fail(g, kErrInvalidParameter);
            g.mem.w(at, 0u, 2u);
            return 0u;
        }
        if (ch == u'\\' || ch == u'/' || ch == u' ') return 0u;
    }
    return 0u;
}

// A drive path is a letter, a colon and then a backslash or a forward slash. The URL is file:///, then the path with each backslash
// as a forward slash, each space as %20 and each percent sign as %25. Any other path is not converted.
inline bool file_url_from_path(const std::u16string& path, std::u16string& url) {
    const bool letter = path.size() >= 3u && ((path[0] >= u'A' && path[0] <= u'Z') || (path[0] >= u'a' && path[0] <= u'z'));
    if (!letter || path[1] != u':' || (path[2] != u'\\' && path[2] != u'/')) return false;
    url = u"file:///";
    for (char16_t ch : path) {
        if (ch == u'\\') {
            url.push_back(u'/');
        } else if (ch == u' ') {
            url += u"%20";
        } else if (ch == u'%') {
            url += u"%25";
        } else {
            url.push_back(ch);
        }
    }
    return true;
}

// UrlCreateFromPathA and W: the reserved value must be 0, the output and the length must be given. The length is in characters, with
// the NUL. A length too small is E_POINTER with the needed length. A path that is not a drive path is E_INVALIDARG. On success the
// length written is the URL length without the NUL.
inline uint32_t url_create_from_path(Guest& g, Cpu& c, bool wide) {
    const uint32_t path = c.arg(0u), out = c.arg(1u), len_ptr = c.arg(2u), reserved = c.arg(3u);
    if (reserved != 0u || out == 0u || !readable(g.mem, len_ptr, 4u) || !writable(g.mem, len_ptr, 4u)) return kHrInvalidArg;
    std::u16string text;
    if (wide) {
        if (!read_wide(g.mem, path, kMaxPathChars, text)) return kHrInvalidArg;
    } else {
        std::string narrow;
        if (!read_ansi(g.mem, path, kMaxPathChars, narrow)) return kHrInvalidArg;
        for (char ch : narrow) text.push_back(static_cast<char16_t>(static_cast<uint8_t>(ch)));
    }
    std::u16string url;
    if (!file_url_from_path(text, url)) return kHrInvalidArg;
    const uint32_t needed = static_cast<uint32_t>(url.size()) + 1u;
    if (g.mem.r32(len_ptr) < needed) {
        g.mem.w32(len_ptr, needed);
        return kHrPointer;
    }
    const uint32_t unit = wide ? 2u : 1u;
    if (!writable(g.mem, out, needed * unit)) return kHrInvalidArg;
    for (size_t i = 0u; i < url.size(); ++i) {
        if (wide) {
            g.mem.w(addr_add(out, 2u * uint64_t(i)), static_cast<uint32_t>(url[i]), 2u);
        } else {
            g.mem.w8(addr_add(out, uint64_t(i)), static_cast<uint8_t>(url[i]));
        }
    }
    const uint32_t end = addr_add(out, uint64_t(unit) * url.size());
    if (wide) {
        g.mem.w(end, 0u, 2u);
    } else {
        g.mem.w8(end, 0u);
    }
    g.mem.w32(len_ptr, static_cast<uint32_t>(url.size()));
    return kHrOk;
}

// ---- userenv.dll ----

// The profile type is 0, a user profile, for every profile. A NULL or unwritable flags pointer is ERROR_INVALID_PARAMETER.
inline uint32_t get_profile_type(Guest& g, Cpu& c) {
    const uint32_t flags = c.arg(0u);
    if (!writable(g.mem, flags, 4u)) return fail(g, kErrInvalidParameter);
    g.mem.w32(flags, 0u);
    return 1u;
}

// ---- user32.dll ----

// No menu exists, so the call is ERROR_INVALID_MENU_HANDLE. Nothing is written to the string, which matches Wine 10.0 user32/menu.c:
// the wrapper writes nothing into the buffer itself.
inline uint32_t get_menu_string_w(Guest& g) { return fail(g, kErrInvalidMenuHandle); }

// ---- netapi32.dll ----

// The NCB's result fields are set to NRC_SYSTEM, which is the result of every command here: ncb_retcode at offset 1 and ncb_cmd_cplt
// at offset 49. Only a writable NCB is written.
inline uint32_t netbios(Guest& g, Cpu& c) {
    const uint32_t ncb = c.arg(0u);
    if (writable(g.mem, ncb, kNcbBytes)) {
        g.mem.w8(addr_add(ncb, 1u), static_cast<uint8_t>(kNrcSystem));
        g.mem.w8(addr_add(ncb, 49u), static_cast<uint8_t>(kNrcSystem));
    }
    return kNrcSystem;
}

}  // namespace wave14

// Registers the 96 route names with their slot counts and calling conventions, and the 21 ordinals. Names that are already bound are
// skipped, and so is an ordinal that is mapped already.
inline void register_wave14_routes(Guest& g) {
    using wave14::bind_route;
    auto dc_pens = std::make_shared<std::map<uint32_t, uint32_t>>();
    auto glu_strings = std::make_shared<wave14::GluStrings>();
    auto rpc_state = std::make_shared<wave14::State>();
    // avifil32.dll (13)
    bind_route(g, Conv::Stdcall, "avifil32.dll", "AVIFileInit", 0u, [](Cpu&) -> uint32_t { return 0u; });
    bind_route(g, Conv::Stdcall, "avifil32.dll", "AVIFileOpenA", 4u, [&g](Cpu& c) -> uint32_t {
        wave14::clear_pointer(g.mem, c.arg(0u));
        return 0x8004406Fu;
    });
    bind_route(g, Conv::Stdcall, "avifil32.dll", "AVIFileRelease", 1u, [](Cpu&) -> uint32_t { return 0u; });
    bind_route(g, Conv::Stdcall, "avifil32.dll", "AVIFileGetStream", 4u, [&g](Cpu& c) -> uint32_t {
        wave14::clear_pointer(g.mem, c.arg(1u));
        return 0x80044073u;
    });
    bind_route(g, Conv::Stdcall, "avifil32.dll", "AVIFileCreateStreamA", 3u, [&g](Cpu& c) -> uint32_t {
        wave14::clear_pointer(g.mem, c.arg(1u));
        return 0x80044065u;
    });
    bind_route(g, Conv::Stdcall, "avifil32.dll", "AVIMakeCompressedStream", 4u, [&g](Cpu& c) -> uint32_t {
        wave14::clear_pointer(g.mem, c.arg(0u));
        return 0x80044065u;
    });
    bind_route(g, Conv::Stdcall, "avifil32.dll", "AVISaveOptions", 5u, [](Cpu&) -> uint32_t { return 0u; });
    bind_route(g, Conv::Stdcall, "avifil32.dll", "AVIStreamInfoA", 3u, [](Cpu&) -> uint32_t { return 0x80044068u; });
    bind_route(g, Conv::Stdcall, "avifil32.dll", "AVIStreamSetFormat", 4u, [](Cpu&) -> uint32_t { return 0x80044068u; });
    bind_route(g, Conv::Stdcall, "avifil32.dll", "AVIStreamWrite", 8u, [](Cpu&) -> uint32_t { return 0x80044068u; });
    bind_route(g, Conv::Stdcall, "avifil32.dll", "AVIStreamGetFrameOpen", 2u, [](Cpu&) -> uint32_t { return 0u; });
    bind_route(g, Conv::Stdcall, "avifil32.dll", "AVIStreamGetFrame", 2u, [](Cpu&) -> uint32_t { return 0u; });
    bind_route(g, Conv::Stdcall, "avifil32.dll", "AVIStreamGetFrameClose", 1u, [](Cpu&) -> uint32_t { return 0x80044068u; });
    // cabinet.dll (4, cdecl)
    bind_route(g, Conv::Cdecl, "cabinet.dll", "FDICreate", 9u, [&g](Cpu& c) -> uint32_t {
        const uint32_t perf = c.arg(8u);
        if (wave14::writable(g.mem, perf, wave14::kPerfBytes)) {
            const uint8_t zeros[wave14::kPerfBytes] = {};
            g.mem.write_bytes(perf, zeros, wave14::kPerfBytes);
        }
        return 0u;
    });
    bind_route(g, Conv::Cdecl, "cabinet.dll", "FDIIsCabinet", 3u, [](Cpu&) -> uint32_t { return 0u; });
    bind_route(g, Conv::Cdecl, "cabinet.dll", "FDICopy", 7u, [](Cpu&) -> uint32_t { return 0u; });
    bind_route(g, Conv::Cdecl, "cabinet.dll", "FDIDestroy", 1u, [](Cpu&) -> uint32_t { return 0u; });
    // comctl32.dll (16)
    bind_route(g, Conv::Stdcall, "comctl32.dll", "CreateUpDownControl", 12u, [&g](Cpu&) -> uint32_t { return wave14::not_implemented(g); });
    bind_route(g, Conv::Stdcall, "comctl32.dll", "CreateStatusWindowW", 4u, [&g](Cpu&) -> uint32_t { return wave14::not_implemented(g); });
    bind_route(g, Conv::Stdcall, "comctl32.dll", "ImageList_Add", 3u, [](Cpu&) -> uint32_t { return wave14::kFail; });
    bind_route(g, Conv::Stdcall, "comctl32.dll", "ImageList_AddMasked", 3u, [](Cpu&) -> uint32_t { return wave14::kFail; });
    bind_route(g, Conv::Stdcall, "comctl32.dll", "ImageList_BeginDrag", 4u, [](Cpu&) -> uint32_t { return 0u; });
    bind_route(g, Conv::Stdcall, "comctl32.dll", "ImageList_DragEnter", 3u, [](Cpu&) -> uint32_t { return 0u; });
    bind_route(g, Conv::Stdcall, "comctl32.dll", "ImageList_DragLeave", 1u, [](Cpu&) -> uint32_t { return 0u; });
    bind_route(g, Conv::Stdcall, "comctl32.dll", "ImageList_DragMove", 2u, [](Cpu&) -> uint32_t { return 0u; });
    bind_route(g, Conv::Stdcall, "comctl32.dll", "ImageList_EndDrag", 0u, [](Cpu&) -> uint32_t { return 0u; });
    bind_route(g, Conv::Stdcall, "comctl32.dll", "ImageList_GetIcon", 3u, [](Cpu&) -> uint32_t { return 0u; });
    bind_route(g, Conv::Stdcall, "comctl32.dll", "ImageList_GetIconSize", 3u, [](Cpu&) -> uint32_t { return 0u; });
    bind_route(g, Conv::Stdcall, "comctl32.dll", "ImageList_GetImageCount", 1u, [](Cpu&) -> uint32_t { return 0u; });
    bind_route(g, Conv::Stdcall, "comctl32.dll", "ImageList_Remove", 2u, [](Cpu&) -> uint32_t { return 0u; });
    bind_route(g, Conv::Stdcall, "comctl32.dll", "ImageList_Replace", 4u, [](Cpu&) -> uint32_t { return 0u; });
    bind_route(g, Conv::Stdcall, "comctl32.dll", "ImageList_SetBkColor", 2u, [](Cpu&) -> uint32_t { return wave14::kFail; });
    bind_route(g, Conv::Stdcall, "comctl32.dll", "ImageList_SetDragCursorImage", 4u, [](Cpu&) -> uint32_t { return 0u; });
    // gdi32.dll (3)
    bind_route(g, Conv::Stdcall, "gdi32.dll", "RemoveFontResourceA", 1u, [&g](Cpu&) -> uint32_t { return wave14::fail(g, wave14::kErrFileNotFound); });
    bind_route(g, Conv::Stdcall, "gdi32.dll", "GdiAlphaBlend", 11u, [&g](Cpu& c) -> uint32_t { return wave14::gdi_alpha_blend(g, c); });
    bind_route(g, Conv::Stdcall, "gdi32.dll", "SetDCPenColor", 2u, [&g, dc_pens](Cpu& c) -> uint32_t { return wave14::set_dc_pen_color(g, c, *dc_pens); });
    // glu32.dll (11)
    bind_route(g, Conv::Stdcall, "glu32.dll", "gluLookAt", 18u, [](Cpu&) -> uint32_t { return 0u; });
    bind_route(g, Conv::Stdcall, "glu32.dll", "gluPerspective", 8u, [](Cpu&) -> uint32_t { return 0u; });
    bind_route(g, Conv::Stdcall, "glu32.dll", "gluProject", 12u, [](Cpu&) -> uint32_t { return 0u; });
    bind_route(g, Conv::Stdcall, "glu32.dll", "gluUnProject", 12u, [](Cpu&) -> uint32_t { return 0u; });
    bind_route(g, Conv::Stdcall, "glu32.dll", "gluNewTess", 0u, [](Cpu&) -> uint32_t { return 0u; });
    bind_route(g, Conv::Stdcall, "glu32.dll", "gluDeleteTess", 1u, [](Cpu&) -> uint32_t { return 0u; });
    bind_route(g, Conv::Stdcall, "glu32.dll", "gluBeginPolygon", 1u, [](Cpu&) -> uint32_t { return 0u; });
    bind_route(g, Conv::Stdcall, "glu32.dll", "gluEndPolygon", 1u, [](Cpu&) -> uint32_t { return 0u; });
    bind_route(g, Conv::Stdcall, "glu32.dll", "gluTessCallback", 3u, [](Cpu&) -> uint32_t { return 0u; });
    bind_route(g, Conv::Stdcall, "glu32.dll", "gluTessVertex", 3u, [](Cpu&) -> uint32_t { return 0u; });
    bind_route(g, Conv::Stdcall, "glu32.dll", "gluErrorString", 1u, [&g, glu_strings](Cpu& c) -> uint32_t { return wave14::glu_error_string(g, c, *glu_strings); });
    // kernel32.dll (4)
    bind_route(g, Conv::Stdcall, "kernel32.dll", "GetNumberFormatA", 6u, [&g](Cpu& c) -> uint32_t { return wave14::get_number_format_a(g, c); });
    bind_route(g, Conv::Stdcall, "kernel32.dll", "UnlockFileEx", 5u, [&g](Cpu& c) -> uint32_t { return wave14::unlock_file_ex(g, c); });
    bind_route(g, Conv::Stdcall, "kernel32.dll", "ProcessIdToSessionId", 2u, [&g](Cpu& c) -> uint32_t { return wave14::process_id_to_session_id(g, c); });
    bind_route(g, Conv::Stdcall, "kernel32.dll", "IsProcessInJob", 3u, [&g](Cpu& c) -> uint32_t { return wave14::is_process_in_job(g, c); });
    // mscms.dll (5)
    bind_route(g, Conv::Stdcall, "mscms.dll", "OpenColorProfileW", 4u, [&g](Cpu&) -> uint32_t { return wave14::fail(g, wave14::kErrFileNotFound); });
    bind_route(g, Conv::Stdcall, "mscms.dll", "CloseColorProfile", 1u, [&g](Cpu&) -> uint32_t { return wave14::bad_handle(g); });
    bind_route(g, Conv::Stdcall, "mscms.dll", "CreateColorTransformW", 4u, [&g](Cpu&) -> uint32_t { return wave14::not_implemented(g); });
    bind_route(g, Conv::Stdcall, "mscms.dll", "DeleteColorTransform", 1u, [&g](Cpu&) -> uint32_t { return wave14::bad_handle(g); });
    bind_route(g, Conv::Stdcall, "mscms.dll", "TranslateBitmapBits", 11u, [&g](Cpu&) -> uint32_t { return wave14::bad_handle(g); });
    // msi.dll (1)
    bind_route(g, Conv::Stdcall, "msi.dll", "MsiLocateComponentW", 3u, [](Cpu&) -> uint32_t { return wave14::kFail; });
    // msimg32.dll (1)
    bind_route(g, Conv::Stdcall, "msimg32.dll", "AlphaBlend", 11u, [&g](Cpu& c) -> uint32_t {
        return wave14::forward(g, c, "gdi32.dll", "GdiAlphaBlend",
                               {c.arg(0u), c.arg(1u), c.arg(2u), c.arg(3u), c.arg(4u), c.arg(5u), c.arg(6u), c.arg(7u), c.arg(8u), c.arg(9u), c.arg(10u)});
    });
    // msvfw32.dll (1)
    bind_route(g, Conv::Stdcall, "msvfw32.dll", "VideoForWindowsVersion", 0u, [](Cpu&) -> uint32_t { return wave14::kVideoForWindowsVersion; });
    // netapi32.dll (1)
    bind_route(g, Conv::Stdcall, "netapi32.dll", "Netbios", 1u, [&g](Cpu& c) -> uint32_t { return wave14::netbios(g, c); });
    // ole32.dll (2)
    bind_route(g, Conv::Stdcall, "ole32.dll", "OleDuplicateData", 3u, [](Cpu&) -> uint32_t { return 0u; });
    bind_route(g, Conv::Stdcall, "ole32.dll", "OleIsCurrentClipboard", 1u, [](Cpu&) -> uint32_t { return wave14::kHrFalse; });
    // oleacc.dll (1)
    bind_route(g, Conv::Stdcall, "oleacc.dll", "AccessibleObjectFromWindow", 4u, [&g](Cpu& c) -> uint32_t {
        wave14::clear_pointer(g.mem, c.arg(3u));
        return wave14::kHrNoInterface;
    });
    // oleaut32.dll (13)
    bind_route(g, Conv::Stdcall, "oleaut32.dll", "SafeArrayCreate", 3u, [](Cpu&) -> uint32_t { return 0u; });
    bind_route(g, Conv::Stdcall, "oleaut32.dll", "VarBstrFromDate", 5u, [&g](Cpu& c) -> uint32_t {
        wave14::clear_pointer(g.mem, c.arg(4u));
        return wave14::kHrNotImplemented;
    });
    bind_route(g, Conv::Stdcall, "oleaut32.dll", "VariantTimeToDosDateTime", 4u, [](Cpu&) -> uint32_t { return 0u; });
    bind_route(g, Conv::Stdcall, "oleaut32.dll", "DosDateTimeToVariantTime", 3u, [](Cpu&) -> uint32_t { return 0u; });
    bind_route(g, Conv::Stdcall, "oleaut32.dll", "SystemTimeToVariantTime", 2u, [](Cpu&) -> uint32_t { return 0u; });
    bind_route(g, Conv::Stdcall, "oleaut32.dll", "VariantTimeToSystemTime", 3u, [](Cpu&) -> uint32_t { return 0u; });
    bind_route(g, Conv::Stdcall, "oleaut32.dll", "SafeArrayGetUBound", 3u, [](Cpu&) -> uint32_t { return wave14::kHrInvalidArg; });
    bind_route(g, Conv::Stdcall, "oleaut32.dll", "SafeArrayGetLBound", 3u, [](Cpu&) -> uint32_t { return wave14::kHrInvalidArg; });
    bind_route(g, Conv::Stdcall, "oleaut32.dll", "SafeArrayLock", 1u, [](Cpu&) -> uint32_t { return wave14::kHrInvalidArg; });
    bind_route(g, Conv::Stdcall, "oleaut32.dll", "SafeArrayUnlock", 1u, [](Cpu&) -> uint32_t { return wave14::kHrInvalidArg; });
    bind_route(g, Conv::Stdcall, "oleaut32.dll", "SafeArrayAccessData", 2u, [&g](Cpu& c) -> uint32_t {
        wave14::clear_pointer(g.mem, c.arg(1u));
        return wave14::kHrInvalidArg;
    });
    bind_route(g, Conv::Stdcall, "oleaut32.dll", "SafeArrayUnaccessData", 1u, [](Cpu&) -> uint32_t { return wave14::kHrInvalidArg; });
    bind_route(g, Conv::Stdcall, "oleaut32.dll", "GetActiveObject", 3u, [&g](Cpu& c) -> uint32_t {
        wave14::clear_pointer(g.mem, c.arg(2u));
        return wave14::kHrNoObject;
    });
    // psapi.dll (1)
    bind_route(g, Conv::Stdcall, "psapi.dll", "QueryWorkingSet", 3u, [&g](Cpu&) -> uint32_t { return wave14::not_implemented(g); });
    // rpcrt4.dll (2)
    bind_route(g, Conv::Stdcall, "rpcrt4.dll", "UuidToStringW", 2u, [&g, rpc_state](Cpu& c) -> uint32_t { return wave14::uuid_to_string_w(g, c, *rpc_state); });
    bind_route(g, Conv::Stdcall, "rpcrt4.dll", "RpcStringFreeW", 1u, [&g, rpc_state](Cpu& c) -> uint32_t { return wave14::rpc_string_free_w(g, c, *rpc_state); });
    // shlwapi.dll (6)
    bind_route(g, Conv::Stdcall, "shlwapi.dll", "SHGetValueA", 6u, [&g](Cpu& c) -> uint32_t { return wave14::sh_get_value_a(g, c); });
    bind_route(g, Conv::Stdcall, "shlwapi.dll", "StrCmpW", 2u, [&g](Cpu& c) -> uint32_t { return wave14::str_cmp_w(g, c); });
    bind_route(g, Conv::Stdcall, "shlwapi.dll", "PathGetCharTypeW", 1u, [](Cpu& c) -> uint32_t { return wave14::path_get_char_type_w(c); });
    bind_route(g, Conv::Stdcall, "shlwapi.dll", "PathRemoveExtensionW", 1u, [&g](Cpu& c) -> uint32_t { return wave14::path_remove_extension_w(g, c); });
    bind_route(g, Conv::Stdcall, "shlwapi.dll", "UrlCreateFromPathA", 4u, [&g](Cpu& c) -> uint32_t { return wave14::url_create_from_path(g, c, false); });
    bind_route(g, Conv::Stdcall, "shlwapi.dll", "UrlCreateFromPathW", 4u, [&g](Cpu& c) -> uint32_t { return wave14::url_create_from_path(g, c, true); });
    // user32.dll (5)
    bind_route(g, Conv::Stdcall, "user32.dll", "MessageBoxExW", 5u, [&g](Cpu& c) -> uint32_t {
        return wave14::forward(g, c, "user32.dll", "MessageBoxW", {c.arg(0u), c.arg(1u), c.arg(2u), c.arg(3u)});
    });
    bind_route(g, Conv::Stdcall, "user32.dll", "SetMenuInfo", 2u, [&g](Cpu&) -> uint32_t { return wave14::fail(g, wave14::kErrInvalidMenuHandle); });
    bind_route(g, Conv::Stdcall, "user32.dll", "GetMenuStringW", 5u, [&g](Cpu&) -> uint32_t { return wave14::get_menu_string_w(g); });
    bind_route(g, Conv::Stdcall, "user32.dll", "GetMenuDefaultItem", 3u, [&g](Cpu&) -> uint32_t {
        return wave14::fail(g, wave14::kErrInvalidMenuHandle, wave14::kFail);
    });
    bind_route(g, Conv::Stdcall, "user32.dll", "LoadCursorFromFileA", 1u, [&g](Cpu&) -> uint32_t { return wave14::fail(g, wave14::kErrFileNotFound); });
    // userenv.dll (3)
    bind_route(g, Conv::Stdcall, "userenv.dll", "CreateEnvironmentBlock", 3u, [&g](Cpu& c) -> uint32_t {
        wave14::clear_pointer(g.mem, c.arg(0u));
        return wave14::not_implemented(g);
    });
    bind_route(g, Conv::Stdcall, "userenv.dll", "DestroyEnvironmentBlock", 1u, [&g](Cpu&) -> uint32_t { return wave14::fail(g, wave14::kErrInvalidParameter); });
    bind_route(g, Conv::Stdcall, "userenv.dll", "GetProfileType", 1u, [&g](Cpu& c) -> uint32_t { return wave14::get_profile_type(g, c); });
    // ws2_32.dll (3)
    bind_route(g, Conv::Stdcall, "ws2_32.dll", "WSASocketW", 6u, [&g](Cpu& c) -> uint32_t {
        return wave14::forward(g, c, "ws2_32.dll", "socket", {c.arg(0u), c.arg(1u), c.arg(2u)}, 0xFFFFFFFFu);
    });
    bind_route(g, Conv::Stdcall, "ws2_32.dll", "GetAddrInfoW", 4u, [&g](Cpu& c) -> uint32_t {
        wave14::clear_pointer(g.mem, c.arg(3u));
        g.set_last_error(wave14::kWsaHostNotFound);
        return wave14::kWsaHostNotFound;
    });
    bind_route(g, Conv::Stdcall, "ws2_32.dll", "FreeAddrInfoW", 1u, [](Cpu&) -> uint32_t { return 0u; });
    // The ordinals of the 20 DLLs, as the Wine spec files number them. A mapping that exists is kept.
    const auto ordinal = [&g](const char* dll, uint16_t number, const char* name) {
        if (g.reg.ordinals.count({std::string(dll), number}) == 0u) g.reg.add_ordinal(dll, number, name);
    };
    ordinal("cabinet.dll", 20u, "FDICreate");
    ordinal("cabinet.dll", 21u, "FDIIsCabinet");
    ordinal("cabinet.dll", 22u, "FDICopy");
    ordinal("cabinet.dll", 23u, "FDIDestroy");
    ordinal("comctl32.dll", 16u, "CreateUpDownControl");
    ordinal("msi.dll", 90u, "MsiLocateComponentW");
    ordinal("msvfw32.dll", 2u, "VideoForWindowsVersion");
    ordinal("oleaut32.dll", 10u, "VariantCopy");
    ordinal("oleaut32.dll", 13u, "VariantTimeToDosDateTime");
    ordinal("oleaut32.dll", 14u, "DosDateTimeToVariantTime");
    ordinal("oleaut32.dll", 15u, "SafeArrayCreate");
    ordinal("oleaut32.dll", 19u, "SafeArrayGetUBound");
    ordinal("oleaut32.dll", 20u, "SafeArrayGetLBound");
    ordinal("oleaut32.dll", 21u, "SafeArrayLock");
    ordinal("oleaut32.dll", 22u, "SafeArrayUnlock");
    ordinal("oleaut32.dll", 23u, "SafeArrayAccessData");
    ordinal("oleaut32.dll", 24u, "SafeArrayUnaccessData");
    ordinal("oleaut32.dll", 35u, "GetActiveObject");
    ordinal("oleaut32.dll", 114u, "VarBstrFromDate");
    ordinal("oleaut32.dll", 184u, "SystemTimeToVariantTime");
    ordinal("oleaut32.dll", 185u, "VariantTimeToSystemTime");
}

}  // namespace x86
