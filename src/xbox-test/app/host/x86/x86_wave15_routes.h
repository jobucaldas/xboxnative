// SPDX-License-Identifier: GPL-3.0-or-later
// PE32 routes: 142 names in 16 DLLs that Guest::register_all() does not bind. They span advapi32, comdlg32, crypt32, dhcpcsvc, gdi32,
// imm32, iphlpapi, kernel32, secur32, setupapi, urlmon, user32, usp10, winmm, winspool.drv and ws2_32. register_wave15_routes() skips
// every name that is already bound, so a second call changes nothing and a route bound earlier is kept.
//
// Calling conventions and dword counts come from the Wine 10.0 spec files. Every name is stdcall. An int64 or TRACEHANDLE argument is
// two dwords, so CloseTrace takes 2 and ControlTraceW takes 5. A float is one dword. The 142 routes take 569 dwords in all.
//
// Each route does one of these:
//  - Does the work: SubtractRect, IsCharLowerA, IsMenu and EqualSid answer from their arguments and the Guest's menu table.
//    RtlCaptureContext writes the caller's registers and segment selectors. The graphics mode and the world transform of each DC
//    are kept in a table.
//  - Answers from fixed host state: ImmDisableTextFrameService, RegDisablePredefinedCache, the trace enable queries, NotifyWinEvent,
//    the MIDI device queries and the volume enumeration. This host holds no such state, so each call gives the answer for that case.
//  - Fails closed with the code for its surface: ERROR_CALL_NOT_IMPLEMENTED (120) where no backend exists, WSAEOPNOTSUPP (10045) for
//    Winsock, E_NOTIMPL and SEC_E_UNSUPPORTED_FUNCTION for HRESULT and SSPI routes, ERROR_INVALID_HANDLE (6) where no handle of that
//    kind can exist here, ERROR_INVALID_WINDOW_HANDLE (1400) and ERROR_INVALID_MENU_HANDLE (1401) for a window or menu the Guest does
//    not hold, and ERROR_INVALID_PARAMETER (87) for a bad argument.
//  - Checks every guest range before use, and writes only into a range that is writable in full. A range that ends past 4 GiB is refused.
//
// Where this header differs from Wine 10.0 (checked against the Wine 10.0 source):
//  - SubtractRect: a NULL destination is FALSE with ERROR_INVALID_PARAMETER. Wine returns FALSE without setting an error. An unreadable
//    source or an unwritable destination is ERROR_INVALID_PARAMETER here, where Wine faults. The second source is read only when the
//    first is not empty, as in Wine.
//  - IsCharLowerA: only the ASCII letters a to z are lower case. Wine converts the byte through the ANSI code page, so some bytes
//    above 0x7F are lower case there.
//  - EqualSid: a SID whose full length is not readable compares unequal. Wine's RtlValidSid checks the revision and the subauthority
//    count and catches a fault in the header read, then compares the bytes without a check, so a partly readable SID can fault there.
//    The last error is set to 0, as Wine sets it.
//  - ImmDisableTextFrameService: TRUE. Wine 10.0 is a stub that returns FALSE. No text frame service exists here, so nothing needs
//    disabling.
//  - RegDisablePredefinedCache: ERROR_SUCCESS, with no predefined cache to disable. Wine disables the cache of HKEY_CURRENT_USER.
//  - GetTraceEnableFlags and GetTraceEnableLevel: 0. Wine 10.0 returns 0 from the flags stub and TRACE_LEVEL_VERBOSE (5) from the
//    level stub. GetTraceLoggerHandle returns INVALID_PROCESSTRACE_HANDLE, as Wine's stub does.
//  - RevertToSelf: TRUE. Wine calls SetThreadToken with a NULL token, and its result depends on NtSetInformationThread. Here no
//    impersonation exists, so the answer is always TRUE.
//  - RtlCaptureContext: writes ContextFlags 0x10007 and the segment, integer, control and EFLAGS fields at the offsets Wine uses. Eip,
//    Esp and Ebp are the return address, the caller's stack pointer and the register value at the call. Wine reads them through the
//    frame pointer, so they differ when the caller keeps no frame. A NULL or unwritable context does nothing, where Wine faults.
//  - NotifyWinEvent: does nothing. Wine delivers the event to the installed hooks. This header keeps no hook table.
//  - FindFirstVolumeW and FindNextVolumeW: no volume exists, so the first call is INVALID_HANDLE_VALUE with ERROR_NO_MORE_FILES and
//    the next call is FALSE with ERROR_NO_MORE_FILES. Wine enumerates the volumes of its drives. FindVolumeClose is FALSE with
//    ERROR_INVALID_HANDLE. Wine passes the handle to HeapFree, so its error depends on the handle.
//  - GetClipboardFormatNameA: fails closed for every format. Wine reads its table of registered format names.
//  - Graphics mode and world transform: a DC with no entry is GM_COMPATIBLE with the identity transform. Wine's set_graphics_mode
//    refuses a mode other than 1 or 2 without setting an error, and this header sets ERROR_INVALID_PARAMETER. Wine's SetWorldTransform
//    returns FALSE without an error for a DC that is not GM_ADVANCED or a singular matrix, and this header sets ERROR_INVALID_PARAMETER.
//    GetWorldTransform and SetWorldTransform fault on an unwritable or unreadable transform in Wine. Here it is ERROR_INVALID_PARAMETER.
//  - ModifyWorldTransform: MWT_IDENTITY, MWT_LEFTMULTIPLY and MWT_RIGHTMULTIPLY are handled as in Wine, and the graphics mode is not
//    checked. Wine also accepts MWT_SET (4), which applies a checked SetWorldTransform. Here MWT_SET is ERROR_INVALID_PARAMETER. A NULL
//    transform, an unknown mode and a missing transform are FALSE with ERROR_INVALID_PARAMETER here, where Wine returns FALSE without
//    an error.
//  - Per-DC state: at most 4096 entries hold a graphics mode or transform. DeleteDC in x86_guest.h erases the DC from gdi_dcs, and this
//    table keeps the entry of a deleted DC until the cap is reached. Then the entries of DCs the Guest no longer holds are dropped, so
//    the cap counts live DCs with custom state, not lifetime churn. A new DC past 4096 live entries is ERROR_NOT_ENOUGH_MEMORY (8).
//    Wine has no such cap, and it drops the state with the DC. Guest DC handles come from a serial that only increases, so a
//    deleted DC's handle is not reissued to a new DC.
//  - MIDI: MMSYSERR_BADDEVICEID (2) for every device ID, because no device exists here. Wine answers from the drivers it finds.
//  - Process routes: VirtualAllocEx, VirtualFreeEx, VirtualProtectEx, WriteProcessMemory and CreateRemoteThread fail closed for every
//    process handle, the current one included. Wine runs the current process through the same memory calls.
//  - Output pointers: on a fail-closed route, an output that the route would fill with a handle, a pointer, a count or a flag is
//    zeroed where it is writable, so the guest never reads a stale value. Name buffers and the length outputs such as pcbNeeded and
//    pcReturned are not touched. Wine leaves some of these outputs alone on its failure paths.
//  - Every other route fails closed. Wine 10.0 has code for most of them: the token, tracing and registry calls in advapi32, the
//    certificate and crypto calls in crypt32, the printer, DHCP, Winsock lookup, setup, SSPI, Uniscribe, IME, metafile and console
//    routes. Each of those is a divergence.
//
// Known limits, each also stated at its route: no security token, certificate store, printer, DHCP lease, metafile, volume, console,
// pipe, job object, SSPI context, setup device or Uniscribe state exists here, and no process other than the Guest is reachable.
#pragma once
#include <cstdint>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>
#include "x86_guest.h"

namespace x86 {
namespace wave15 {

// Win32, HRESULT, SSPI, MMRESULT and Winsock codes (winerror.h, winuser.h, wingdi.h, mmsystem.h, winsock2.h, sspi.h).
constexpr uint32_t kErrSuccess = 0u, kErrInvalidHandle = 6u, kErrNotEnoughMemory = 8u, kErrNoMoreFiles = 18u;
constexpr uint32_t kErrInvalidParameter = 87u, kErrCallNotImplemented = 120u, kErrInvalidWindowHandle = 1400u, kErrInvalidMenuHandle = 1401u;
constexpr uint32_t kHrNotImplemented = 0x80004001u, kHrInvalidArg = 0x80070057u, kSecUnsupportedFunction = 0x80090302u;
constexpr uint32_t kMmsysBadDeviceId = 2u, kWsaInvalidHandle = 6u, kWsaOpNotSupported = 10045u;

// Fixed values: the -1 failure results, INVALID_HANDLE_VALUE, the flags and the structure sizes.
constexpr uint32_t kFail = 0xFFFFFFFFu, kInvalidHandleValue = 0xFFFFFFFFu, kTrue = 1u, kFalse = 0u;
constexpr uint32_t kGmCompatible = 1u, kGmAdvanced = 2u, kMwtIdentity = 1u, kMwtLeftMultiply = 2u, kMwtRightMultiply = 3u;
constexpr uint32_t kContextFlags = 0x10007u, kContextBytes = 716u, kRectBytes = 16u, kXformBytes = 24u;
constexpr uint32_t kSidMaxSubAuthorities = 15u, kSidHeaderBytes = 8u, kMaxDcStates = 4096u, kPointerBytes = 4u, kHandleBytes = 8u;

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

// Zeroes `n` bytes at `p` when the whole range is writable. A NULL or unwritable range is left alone.
inline void zero_bytes(Memory& mem, uint32_t p, uint32_t n) {
    if (!writable(mem, p, n)) return;
    for (uint32_t i = 0u; i < n; ++i) mem.w8(addr_add(p, i), static_cast<uint8_t>(0u));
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

// Whether the Guest holds this DC: a DC in the guest table or in the host table. NULL is never a DC.
inline bool dc_known(const Guest& g, uint32_t hdc) {
    return hdc != 0u && (g.gdi_dcs.count(hdc) != 0 || g.host.dc_handles.count(hdc) != 0);
}
// Whether the Guest holds this window.
inline bool window_known(const Guest& g, uint32_t hwnd) { return hwnd != 0u && g.host.window_handles.count(hwnd) != 0; }

// A held DC is ERROR_CALL_NOT_IMPLEMENTED. An unknown DC, NULL included, is ERROR_INVALID_HANDLE.
inline uint32_t dc_not_implemented(Guest& g, uint32_t hdc, uint32_t value = 0u) {
    return dc_known(g, hdc) ? not_implemented(g, value) : bad_handle(g, value);
}
// A held window is ERROR_CALL_NOT_IMPLEMENTED. An unknown window is ERROR_INVALID_WINDOW_HANDLE.
inline uint32_t window_not_implemented(Guest& g, uint32_t hwnd, uint32_t value = 0u) {
    return window_known(g, hwnd) ? not_implemented(g, value) : fail(g, kErrInvalidWindowHandle, value);
}
// A menu the Guest holds is ERROR_CALL_NOT_IMPLEMENTED. An unknown menu is ERROR_INVALID_MENU_HANDLE.
inline uint32_t menu_not_implemented(Guest& g, uint32_t hmenu, uint32_t value = 0u) {
    return g.menus.count(hmenu) != 0 ? not_implemented(g, value) : fail(g, kErrInvalidMenuHandle, value);
}

// Binds `name` in dll unless it is already bound. A bound name is left as it is.
inline void bind_route(Guest& g, Conv conv, const char* dll, const char* name, unsigned argc, std::function<uint32_t(Cpu&)> fn) {
    if (g.reg.map.count({std::string(dll), Registry::key_sym(name)})) return;
    g.reg.add(dll, name, conv, argc, std::move(fn));
}

// The bytes of a SID: revision 1 with at most 15 subauthorities. Empty when the SID is not valid or not fully readable.
inline std::vector<uint8_t> read_sid(Memory& mem, uint32_t p) {
    std::vector<uint8_t> sid;
    if (!readable(mem, p, 2u)) return sid;
    const uint32_t revision = mem.r8(p), count = mem.r8(addr_add(p, 1u));
    if (revision != 1u || count > kSidMaxSubAuthorities) return sid;
    const uint32_t len = kSidHeaderBytes + 4u * count;
    if (!readable(mem, p, len)) return sid;
    for (uint32_t i = 0u; i < len; ++i) sid.push_back(mem.r8(addr_add(p, i)));
    return sid;
}

// ---- rectangles: user32 SubtractRect ----

struct Rect {
    int32_t left, top, right, bottom;
};

inline bool read_rect(Memory& mem, uint32_t p, Rect& r) {
    if (!readable(mem, p, kRectBytes)) return false;
    r.left = static_cast<int32_t>(mem.r32(p));
    r.top = static_cast<int32_t>(mem.r32(addr_add(p, 4u)));
    r.right = static_cast<int32_t>(mem.r32(addr_add(p, 8u)));
    r.bottom = static_cast<int32_t>(mem.r32(addr_add(p, 12u)));
    return true;
}

// The caller has checked that the range is writable.
inline void write_rect(Memory& mem, uint32_t p, const Rect& r) {
    mem.w32(p, static_cast<uint32_t>(r.left));
    mem.w32(addr_add(p, 4u), static_cast<uint32_t>(r.top));
    mem.w32(addr_add(p, 8u), static_cast<uint32_t>(r.right));
    mem.w32(addr_add(p, 12u), static_cast<uint32_t>(r.bottom));
}

inline bool rect_empty(const Rect& r) { return r.left >= r.right || r.top >= r.bottom; }
inline bool rect_equal(const Rect& a, const Rect& b) {
    return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom;
}

// The overlap of two rectangles. False, with `out` left alone, when either is empty or they do not overlap.
inline bool intersect_rect(const Rect& a, const Rect& b, Rect& out) {
    if (rect_empty(a) || rect_empty(b)) return false;
    Rect r{};
    r.left = a.left > b.left ? a.left : b.left;
    r.top = a.top > b.top ? a.top : b.top;
    r.right = a.right < b.right ? a.right : b.right;
    r.bottom = a.bottom < b.bottom ? a.bottom : b.bottom;
    if (rect_empty(r)) return false;
    out = r;
    return true;
}

// SubtractRect: the first rectangle with the overlap cut away when the overlap spans it fully in one direction. The result is
// empty and FALSE when the overlap covers the first rectangle, and the first rectangle is FALSE with an empty result when it is empty.
inline uint32_t subtract_rect(Guest& g, Cpu& c) {
    const uint32_t dest = c.arg(0u), first = c.arg(1u), second = c.arg(2u);
    if (!writable(g.mem, dest, kRectBytes)) return fail(g, kErrInvalidParameter);
    Rect src1{}, src2{}, overlap{}, result{};
    if (!read_rect(g.mem, first, src1)) return fail(g, kErrInvalidParameter);
    if (rect_empty(src1)) {
        write_rect(g.mem, dest, Rect{});
        return kFalse;
    }
    if (!read_rect(g.mem, second, src2)) return fail(g, kErrInvalidParameter);
    result = src1;
    if (intersect_rect(src1, src2, overlap)) {
        if (rect_equal(overlap, src1)) {
            write_rect(g.mem, dest, Rect{});
            return kFalse;
        }
        if (overlap.top == result.top && overlap.bottom == result.bottom) {
            if (overlap.left == result.left) {
                result.left = overlap.right;
            } else if (overlap.right == result.right) {
                result.right = overlap.left;
            }
        } else if (overlap.left == result.left && overlap.right == result.right) {
            if (overlap.top == result.top) {
                result.top = overlap.bottom;
            } else if (overlap.bottom == result.bottom) {
                result.bottom = overlap.top;
            }
        }
    }
    write_rect(g.mem, dest, result);
    return kTrue;
}

// ---- user32: IsCharLowerA and IsMenu ----

// Only the ASCII letters a to z count as lower case here.
inline uint32_t is_char_lower_a(Cpu& c) {
    const uint32_t ch = c.arg(0u) & 0xFFu;
    return (ch >= 0x61u && ch <= 0x7Au) ? kTrue : kFalse;
}

// A menu the Guest holds is TRUE and leaves the last error alone. Any other handle is ERROR_INVALID_MENU_HANDLE and FALSE.
inline uint32_t is_menu(Guest& g, Cpu& c) {
    const uint32_t hmenu = c.arg(0u);
    if (g.menus.count(hmenu) != 0) return kTrue;
    return fail(g, kErrInvalidMenuHandle, kFalse);
}

// ---- advapi32: EqualSid and the trace handle ----

// Two SIDs are equal when both are valid and their bytes match. The last error is always 0, as Wine's EqualSid sets it.
inline uint32_t equal_sid(Guest& g, Cpu& c) {
    const std::vector<uint8_t> first = read_sid(g.mem, c.arg(0u));
    const std::vector<uint8_t> second = read_sid(g.mem, c.arg(1u));
    g.set_last_error(kErrSuccess);
    return (!first.empty() && first == second) ? kTrue : kFalse;
}

// INVALID_PROCESSTRACE_HANDLE is all ones: EAX holds the low dword and EDX the high dword of the 64-bit TRACEHANDLE.
inline uint32_t invalid_trace_handle(Cpu& c) {
    c.reg[EDX] = kInvalidHandleValue;
    return kInvalidHandleValue;
}

// ---- gdi32: graphics mode and world transform, per DC ----

// The six elements of an XFORM, in the order of the structure.
struct Xform {
    float eM11, eM12, eM21, eM22, eDx, eDy;
};
constexpr Xform kIdentity{1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f};

// The graphics mode and the world transform of one DC. A DC with no entry is in GM_COMPATIBLE with the identity transform.
struct DcState {
    uint32_t mode = kGmCompatible;
    Xform xform = kIdentity;
};
struct GdiState {
    std::map<uint32_t, DcState> dcs;
};

inline float bits_to_float(uint32_t bits) {
    float f = 0.0f;
    std::memcpy(&f, &bits, sizeof f);
    return f;
}
inline uint32_t float_to_bits(float f) {
    uint32_t bits = 0u;
    std::memcpy(&bits, &f, sizeof bits);
    return bits;
}

// The caller has checked that the range is readable.
inline Xform read_xform(Memory& mem, uint32_t p) {
    Xform x{};
    x.eM11 = bits_to_float(mem.r32(p));
    x.eM12 = bits_to_float(mem.r32(addr_add(p, 4u)));
    x.eM21 = bits_to_float(mem.r32(addr_add(p, 8u)));
    x.eM22 = bits_to_float(mem.r32(addr_add(p, 12u)));
    x.eDx = bits_to_float(mem.r32(addr_add(p, 16u)));
    x.eDy = bits_to_float(mem.r32(addr_add(p, 20u)));
    return x;
}

// The caller has checked that the range is writable.
inline void write_xform(Memory& mem, uint32_t p, const Xform& x) {
    mem.w32(p, float_to_bits(x.eM11));
    mem.w32(addr_add(p, 4u), float_to_bits(x.eM12));
    mem.w32(addr_add(p, 8u), float_to_bits(x.eM21));
    mem.w32(addr_add(p, 12u), float_to_bits(x.eM22));
    mem.w32(addr_add(p, 16u), float_to_bits(x.eDx));
    mem.w32(addr_add(p, 20u), float_to_bits(x.eDy));
}

// The product of two transforms, with the same terms as Wine's combine_transform: `a` is the first argument.
inline Xform combine(const Xform& a, const Xform& b) {
    Xform r{};
    r.eM11 = a.eM11 * b.eM11 + a.eM12 * b.eM21;
    r.eM12 = a.eM11 * b.eM12 + a.eM12 * b.eM22;
    r.eM21 = a.eM21 * b.eM11 + a.eM22 * b.eM21;
    r.eM22 = a.eM21 * b.eM12 + a.eM22 * b.eM22;
    r.eDx = a.eDx * b.eM11 + a.eDy * b.eM21 + b.eDx;
    r.eDy = a.eDx * b.eM12 + a.eDy * b.eM22 + b.eDy;
    return r;
}

// The state a DC holds, or the default when it holds none. This never adds an entry.
inline DcState current_state(const GdiState& s, uint32_t hdc) {
    const auto found = s.dcs.find(hdc);
    return found == s.dcs.end() ? DcState{} : found->second;
}

// The state of a DC, with an entry added at the default when there is room. At the cap, the entries of DCs the Guest no longer holds
// are dropped first, so only live DCs count against it. Null when the table is still full.
inline DcState* state_for(const Guest& g, GdiState& s, uint32_t hdc) {
    const auto found = s.dcs.find(hdc);
    if (found != s.dcs.end()) return &found->second;
    if (s.dcs.size() >= kMaxDcStates) {
        for (auto it = s.dcs.begin(); it != s.dcs.end();) {
            if (dc_known(g, it->first)) {
                ++it;
            } else {
                it = s.dcs.erase(it);
            }
        }
        if (s.dcs.size() >= kMaxDcStates) return nullptr;
    }
    return &s.dcs[hdc];
}

// SetGraphicsMode: the previous mode is returned. Only GM_COMPATIBLE and GM_ADVANCED are valid, and a mode change keeps the transform.
inline uint32_t set_graphics_mode(Guest& g, Cpu& c, GdiState& s) {
    const uint32_t hdc = c.arg(0u), mode = c.arg(1u);
    if (!dc_known(g, hdc)) return fail(g, kErrInvalidHandle, 0u);
    if (mode != kGmCompatible && mode != kGmAdvanced) return fail(g, kErrInvalidParameter, 0u);
    DcState* state = state_for(g, s, hdc);
    if (state == nullptr) return fail(g, kErrNotEnoughMemory, 0u);
    const uint32_t previous = state->mode;
    state->mode = mode;
    return previous;
}

// GetWorldTransform: the DC's transform is written, and the identity is written for a DC with no entry.
inline uint32_t get_world_transform(Guest& g, Cpu& c, const GdiState& s) {
    const uint32_t hdc = c.arg(0u), out = c.arg(1u);
    if (!dc_known(g, hdc)) return fail(g, kErrInvalidHandle, kFalse);
    if (!writable(g.mem, out, kXformBytes)) return fail(g, kErrInvalidParameter, kFalse);
    write_xform(g.mem, out, current_state(s, hdc).xform);
    return kTrue;
}

// SetWorldTransform: only a GM_ADVANCED DC with a nonsingular matrix takes the new transform.
inline uint32_t set_world_transform(Guest& g, Cpu& c, GdiState& s) {
    const uint32_t hdc = c.arg(0u), in = c.arg(1u);
    if (!dc_known(g, hdc)) return fail(g, kErrInvalidHandle, kFalse);
    if (!readable(g.mem, in, kXformBytes)) return fail(g, kErrInvalidParameter, kFalse);
    const Xform x = read_xform(g.mem, in);
    if (current_state(s, hdc).mode != kGmAdvanced || x.eM11 * x.eM22 == x.eM12 * x.eM21) return fail(g, kErrInvalidParameter, kFalse);
    DcState* state = state_for(g, s, hdc);
    if (state == nullptr) return fail(g, kErrNotEnoughMemory, kFalse);
    state->xform = x;
    return kTrue;
}

// ModifyWorldTransform: MWT_IDENTITY resets the transform. MWT_LEFTMULTIPLY and MWT_RIGHTMULTIPLY combine it with the given one.
// The graphics mode is not checked, as in Wine.
inline uint32_t modify_world_transform(Guest& g, Cpu& c, GdiState& s) {
    const uint32_t hdc = c.arg(0u), in = c.arg(1u), mode = c.arg(2u);
    if (!dc_known(g, hdc)) return fail(g, kErrInvalidHandle, kFalse);
    if (mode != kMwtIdentity && mode != kMwtLeftMultiply && mode != kMwtRightMultiply) return fail(g, kErrInvalidParameter, kFalse);
    Xform next = kIdentity;
    if (mode != kMwtIdentity) {
        if (!readable(g.mem, in, kXformBytes)) return fail(g, kErrInvalidParameter, kFalse);
        const Xform x = read_xform(g.mem, in);
        const Xform cur = current_state(s, hdc).xform;
        next = mode == kMwtLeftMultiply ? combine(x, cur) : combine(cur, x);
    }
    DcState* state = state_for(g, s, hdc);
    if (state == nullptr) return fail(g, kErrNotEnoughMemory, kFalse);
    state->xform = next;
    return kTrue;
}

// ---- kernel32: RtlCaptureContext ----

// Writes the caller's state into a 716-byte x86 CONTEXT: ContextFlags 0x10007, the segment selectors, the integer and control
// registers, EFLAGS and Esp. Eip is the return address, and Esp is the stack pointer above the return address and the one argument.
// The debug and floating point fields are left alone. A NULL or unwritable context does nothing.
inline uint32_t rtl_capture_context(Guest& g, Cpu& c) {
    const uint32_t ctx = c.arg(0u);
    if (!writable(g.mem, ctx, kContextBytes)) return 0u;
    const uint32_t return_eip = g.mem.r32(c.reg[ESP]);
    const uint32_t caller_esp = addr_add(c.reg[ESP], 8u);
    g.mem.w32(ctx, kContextFlags);
    g.mem.w(addr_add(ctx, 140u), c.seg_reg[5], 2u);
    g.mem.w(addr_add(ctx, 144u), c.seg_reg[4], 2u);
    g.mem.w(addr_add(ctx, 148u), c.seg_reg[0], 2u);
    g.mem.w(addr_add(ctx, 152u), c.seg_reg[3], 2u);
    g.mem.w32(addr_add(ctx, 156u), c.reg[EDI]);
    g.mem.w32(addr_add(ctx, 160u), c.reg[ESI]);
    g.mem.w32(addr_add(ctx, 164u), c.reg[EBX]);
    g.mem.w32(addr_add(ctx, 168u), c.reg[EDX]);
    g.mem.w32(addr_add(ctx, 172u), c.reg[ECX]);
    g.mem.w32(addr_add(ctx, 176u), c.reg[EAX]);
    g.mem.w32(addr_add(ctx, 180u), c.reg[EBP]);
    g.mem.w32(addr_add(ctx, 184u), return_eip);
    g.mem.w(addr_add(ctx, 188u), c.seg_reg[1], 2u);
    g.mem.w32(addr_add(ctx, 192u), c.eflags);
    g.mem.w32(addr_add(ctx, 196u), caller_esp);
    g.mem.w(addr_add(ctx, 200u), c.seg_reg[2], 2u);
    return 0u;
}

// ---- usp10: ScriptGetFontProperties ----

// Writes the fixed values of a 16-byte SCRIPT_FONTPROPERTIES: wgBlank 0x20 at 4, wgDefault 0x3f at 6, wgInvalid 0x3f at 8,
// wgKashida 0xffff at 10 and iKashidaWidth 0 at 12. cBytes must be 16 and the structure must be readable and writable in full. A NULL
// argument, another cBytes or a read-only structure is E_INVALIDARG, and nothing is written.
inline uint32_t script_get_font_properties(Guest& g, Cpu& c) {
    const uint32_t sfp = c.arg(2u);
    if (c.arg(0u) == 0u || c.arg(1u) == 0u || !writable(g.mem, sfp, 16u) || !readable(g.mem, sfp, 16u) || g.mem.r32(sfp) != 16u) {
        return kHrInvalidArg;
    }
    g.mem.w(addr_add(sfp, 4u), 0x0020u, 2u);
    g.mem.w(addr_add(sfp, 6u), 0x003fu, 2u);
    g.mem.w(addr_add(sfp, 8u), 0x003fu, 2u);
    g.mem.w(addr_add(sfp, 10u), 0xffffu, 2u);
    g.mem.w32(addr_add(sfp, 12u), 0u);
    return 0u;
}

}  // namespace wave15

// Registers the 142 route names with their slot counts and calling conventions. Names that are already bound are skipped.
inline void register_wave15_routes(Guest& g) {
    using wave15::bind_route;
    auto gdi = std::make_shared<wave15::GdiState>();
    // A route with no backend: ERROR_CALL_NOT_IMPLEMENTED with `value`, and the last error set.
    const auto unsupported = [&g](uint32_t value) -> std::function<uint32_t(Cpu&)> {
        return [&g, value](Cpu&) -> uint32_t { return wave15::not_implemented(g, value); };
    };
    // A route that returns an error code itself, as the DWORD and ULONG results do: no last error is set.
    const auto code = [](uint32_t value) -> std::function<uint32_t(Cpu&)> {
        return [value](Cpu&) -> uint32_t { return value; };
    };
    // A route with a fixed result that sets no error, such as an HRESULT, an SSPI status or an MMRESULT.
    const auto constant = [](uint32_t value) -> std::function<uint32_t(Cpu&)> {
        return [value](Cpu&) -> uint32_t { return value; };
    };
    // advapi32.dll (25)
    bind_route(g, Conv::Stdcall, "advapi32.dll", "EqualSid", 2u, [&g](Cpu& c) -> uint32_t { return wave15::equal_sid(g, c); });
    bind_route(g, Conv::Stdcall, "advapi32.dll", "CloseTrace", 2u, code(wave15::kErrCallNotImplemented));
    bind_route(g, Conv::Stdcall, "advapi32.dll", "ControlTraceW", 5u, code(wave15::kErrCallNotImplemented));
    bind_route(g, Conv::Stdcall, "advapi32.dll", "ConvertSidToStringSidW", 2u, [&g](Cpu& c) -> uint32_t {
        wave15::zero_bytes(g.mem, c.arg(1u), wave15::kPointerBytes);
        return wave15::not_implemented(g);
    });
    bind_route(g, Conv::Stdcall, "advapi32.dll", "ConvertStringSidToSidW", 2u, [&g](Cpu& c) -> uint32_t {
        wave15::zero_bytes(g.mem, c.arg(1u), wave15::kPointerBytes);
        return wave15::not_implemented(g);
    });
    bind_route(g, Conv::Stdcall, "advapi32.dll", "CreateProcessAsUserW", 11u, [&g](Cpu& c) -> uint32_t {
        wave15::zero_bytes(g.mem, c.arg(10u), 16u);
        return wave15::not_implemented(g);
    });
    bind_route(g, Conv::Stdcall, "advapi32.dll", "CreateRestrictedToken", 9u, [&g](Cpu& c) -> uint32_t {
        wave15::zero_bytes(g.mem, c.arg(8u), wave15::kPointerBytes);
        return wave15::not_implemented(g);
    });
    bind_route(g, Conv::Stdcall, "advapi32.dll", "CreateWellKnownSid", 4u, unsupported(0u));
    bind_route(g, Conv::Stdcall, "advapi32.dll", "CryptGenKey", 4u, [&g](Cpu& c) -> uint32_t {
        wave15::zero_bytes(g.mem, c.arg(3u), wave15::kPointerBytes);
        return wave15::not_implemented(g);
    });
    bind_route(g, Conv::Stdcall, "advapi32.dll", "DuplicateTokenEx", 6u, [&g](Cpu& c) -> uint32_t {
        wave15::zero_bytes(g.mem, c.arg(5u), wave15::kPointerBytes);
        return wave15::not_implemented(g);
    });
    bind_route(g, Conv::Stdcall, "advapi32.dll", "GetSecurityInfo", 8u, [&g](Cpu& c) -> uint32_t {
        for (unsigned i = 3u; i <= 7u; ++i) wave15::zero_bytes(g.mem, c.arg(i), wave15::kPointerBytes);
        return wave15::kErrCallNotImplemented;
    });
    bind_route(g, Conv::Stdcall, "advapi32.dll", "GetTraceEnableFlags", 2u, constant(0u));
    bind_route(g, Conv::Stdcall, "advapi32.dll", "GetTraceEnableLevel", 2u, constant(0u));
    bind_route(g, Conv::Stdcall, "advapi32.dll", "GetTraceLoggerHandle", 1u, [](Cpu& c) -> uint32_t { return wave15::invalid_trace_handle(c); });
    bind_route(g, Conv::Stdcall, "advapi32.dll", "OpenTraceW", 1u, [&g](Cpu& c) -> uint32_t {
        wave15::invalid_trace_handle(c);
        return wave15::not_implemented(g, wave15::kInvalidHandleValue);
    });
    bind_route(g, Conv::Stdcall, "advapi32.dll", "ProcessTrace", 4u, code(wave15::kErrCallNotImplemented));
    bind_route(g, Conv::Stdcall, "advapi32.dll", "RegDisablePredefinedCache", 0u, constant(wave15::kErrSuccess));
    bind_route(g, Conv::Stdcall, "advapi32.dll", "RegisterTraceGuidsW", 8u, [&g](Cpu& c) -> uint32_t {
        wave15::zero_bytes(g.mem, c.arg(7u), wave15::kHandleBytes);
        return wave15::kErrCallNotImplemented;
    });
    bind_route(g, Conv::Stdcall, "advapi32.dll", "RevertToSelf", 0u, constant(wave15::kTrue));
    bind_route(g, Conv::Stdcall, "advapi32.dll", "SetSecurityInfo", 7u, code(wave15::kErrCallNotImplemented));
    bind_route(g, Conv::Stdcall, "advapi32.dll", "SetThreadToken", 2u, unsupported(0u));
    bind_route(g, Conv::Stdcall, "advapi32.dll", "SetTokenInformation", 4u, unsupported(0u));
    bind_route(g, Conv::Stdcall, "advapi32.dll", "StartTraceW", 3u, [&g](Cpu& c) -> uint32_t {
        wave15::zero_bytes(g.mem, c.arg(0u), wave15::kHandleBytes);
        return wave15::kErrCallNotImplemented;
    });
    bind_route(g, Conv::Stdcall, "advapi32.dll", "TraceEvent", 3u, code(wave15::kErrCallNotImplemented));
    bind_route(g, Conv::Stdcall, "advapi32.dll", "UnregisterTraceGuids", 2u, code(wave15::kErrCallNotImplemented));
    // comdlg32.dll (1)
    bind_route(g, Conv::Stdcall, "comdlg32.dll", "PrintDlgExW", 1u, constant(wave15::kHrNotImplemented));
    // crypt32.dll (14)
    bind_route(g, Conv::Stdcall, "crypt32.dll", "CertCompareCertificateName", 3u, unsupported(0u));
    bind_route(g, Conv::Stdcall, "crypt32.dll", "CertRDNValueToStrW", 4u, unsupported(0u));
    bind_route(g, Conv::Stdcall, "crypt32.dll", "CryptDecodeObjectEx", 8u, unsupported(0u));
    bind_route(g, Conv::Stdcall, "crypt32.dll", "CryptFindOIDInfo", 3u, unsupported(0u));
    bind_route(g, Conv::Stdcall, "crypt32.dll", "CertAddEncodedCertificateToStore", 6u, [&g](Cpu& c) -> uint32_t {
        wave15::zero_bytes(g.mem, c.arg(5u), wave15::kPointerBytes);
        return wave15::not_implemented(g);
    });
    bind_route(g, Conv::Stdcall, "crypt32.dll", "CertAddSerializedElementToStore", 8u, [&g](Cpu& c) -> uint32_t {
        wave15::zero_bytes(g.mem, c.arg(7u), wave15::kPointerBytes);
        return wave15::not_implemented(g);
    });
    bind_route(g, Conv::Stdcall, "crypt32.dll", "CertFindExtension", 3u, unsupported(0u));
    bind_route(g, Conv::Stdcall, "crypt32.dll", "CertGetPublicKeyLength", 2u, unsupported(0u));
    bind_route(g, Conv::Stdcall, "crypt32.dll", "CertSetCertificateContextProperty", 4u, unsupported(0u));
    bind_route(g, Conv::Stdcall, "crypt32.dll", "CertVerifyCertificateChainPolicy", 4u, unsupported(0u));
    bind_route(g, Conv::Stdcall, "crypt32.dll", "CryptAcquireCertificatePrivateKey", 6u, [&g](Cpu& c) -> uint32_t {
        for (unsigned i = 3u; i <= 5u; ++i) wave15::zero_bytes(g.mem, c.arg(i), wave15::kPointerBytes);
        return wave15::not_implemented(g);
    });
    bind_route(g, Conv::Stdcall, "crypt32.dll", "CryptExportPublicKeyInfoEx", 8u, unsupported(0u));
    bind_route(g, Conv::Stdcall, "crypt32.dll", "CryptHashCertificate", 7u, unsupported(0u));
    bind_route(g, Conv::Stdcall, "crypt32.dll", "CryptSignAndEncodeCertificate", 9u, unsupported(0u));
    // dhcpcsvc.dll (2)
    bind_route(g, Conv::Stdcall, "dhcpcsvc.dll", "DhcpCApiInitialize", 1u, code(wave15::kErrCallNotImplemented));
    bind_route(g, Conv::Stdcall, "dhcpcsvc.dll", "DhcpRequestParams", 11u, code(wave15::kErrCallNotImplemented));
    // gdi32.dll (26)
    bind_route(g, Conv::Stdcall, "gdi32.dll", "GetWorldTransform", 2u, [&g, gdi](Cpu& c) -> uint32_t {
        return wave15::get_world_transform(g, c, *gdi);
    });
    bind_route(g, Conv::Stdcall, "gdi32.dll", "SetGraphicsMode", 2u, [&g, gdi](Cpu& c) -> uint32_t { return wave15::set_graphics_mode(g, c, *gdi); });
    bind_route(g, Conv::Stdcall, "gdi32.dll", "SetWorldTransform", 2u, [&g, gdi](Cpu& c) -> uint32_t {
        return wave15::set_world_transform(g, c, *gdi);
    });
    bind_route(g, Conv::Stdcall, "gdi32.dll", "StartDocW", 2u, [&g](Cpu& c) -> uint32_t {
        return wave15::dc_not_implemented(g, c.arg(0u), wave15::kFail);
    });
    bind_route(g, Conv::Stdcall, "gdi32.dll", "StrokePath", 1u, [&g](Cpu& c) -> uint32_t { return wave15::dc_not_implemented(g, c.arg(0u)); });
    bind_route(g, Conv::Stdcall, "gdi32.dll", "CancelDC", 1u, [&g](Cpu& c) -> uint32_t { return wave15::dc_not_implemented(g, c.arg(0u)); });
    bind_route(g, Conv::Stdcall, "gdi32.dll", "CloseEnhMetaFile", 1u, [&g](Cpu&) -> uint32_t { return wave15::bad_handle(g); });
    bind_route(g, Conv::Stdcall, "gdi32.dll", "CreateEnhMetaFileW", 4u, unsupported(0u));
    bind_route(g, Conv::Stdcall, "gdi32.dll", "DeleteEnhMetaFile", 1u, [&g](Cpu&) -> uint32_t { return wave15::bad_handle(g); });
    bind_route(g, Conv::Stdcall, "gdi32.dll", "EnumEnhMetaFile", 5u, [&g](Cpu&) -> uint32_t { return wave15::bad_handle(g); });
    bind_route(g, Conv::Stdcall, "gdi32.dll", "GdiComment", 3u, [&g](Cpu& c) -> uint32_t { return wave15::dc_not_implemented(g, c.arg(0u)); });
    bind_route(g, Conv::Stdcall, "gdi32.dll", "GetEnhMetaFileBits", 3u, [&g](Cpu&) -> uint32_t { return wave15::bad_handle(g); });
    bind_route(g, Conv::Stdcall, "gdi32.dll", "GetEnhMetaFileHeader", 3u, [&g](Cpu&) -> uint32_t { return wave15::bad_handle(g); });
    bind_route(g, Conv::Stdcall, "gdi32.dll", "GetEnhMetaFileW", 1u, unsupported(0u));
    bind_route(g, Conv::Stdcall, "gdi32.dll", "GetFontUnicodeRanges", 2u, [&g](Cpu& c) -> uint32_t {
        return wave15::dc_not_implemented(g, c.arg(0u));
    });
    bind_route(g, Conv::Stdcall, "gdi32.dll", "GetICMProfileW", 3u, [&g](Cpu& c) -> uint32_t { return wave15::dc_not_implemented(g, c.arg(0u)); });
    bind_route(g, Conv::Stdcall, "gdi32.dll", "GetTextExtentPointI", 4u, [&g](Cpu& c) -> uint32_t { return wave15::dc_not_implemented(g, c.arg(0u)); });
    bind_route(g, Conv::Stdcall, "gdi32.dll", "GetTextFaceW", 3u, [&g](Cpu& c) -> uint32_t { return wave15::dc_not_implemented(g, c.arg(0u)); });
    bind_route(g, Conv::Stdcall, "gdi32.dll", "ModifyWorldTransform", 3u, [&g, gdi](Cpu& c) -> uint32_t {
        return wave15::modify_world_transform(g, c, *gdi);
    });
    bind_route(g, Conv::Stdcall, "gdi32.dll", "PathToRegion", 1u, [&g](Cpu& c) -> uint32_t { return wave15::dc_not_implemented(g, c.arg(0u)); });
    bind_route(g, Conv::Stdcall, "gdi32.dll", "PlayEnhMetaFile", 3u, [&g](Cpu&) -> uint32_t { return wave15::bad_handle(g); });
    bind_route(g, Conv::Stdcall, "gdi32.dll", "PlayEnhMetaFileRecord", 4u, [&g](Cpu& c) -> uint32_t {
        return wave15::dc_not_implemented(g, c.arg(0u));
    });
    bind_route(g, Conv::Stdcall, "gdi32.dll", "PolyBezier", 3u, [&g](Cpu& c) -> uint32_t { return wave15::dc_not_implemented(g, c.arg(0u)); });
    bind_route(g, Conv::Stdcall, "gdi32.dll", "SetEnhMetaFileBits", 2u, unsupported(0u));
    bind_route(g, Conv::Stdcall, "gdi32.dll", "SetMiterLimit", 3u, [&g](Cpu& c) -> uint32_t { return wave15::dc_not_implemented(g, c.arg(0u)); });
    bind_route(g, Conv::Stdcall, "gdi32.dll", "StrokeAndFillPath", 1u, [&g](Cpu& c) -> uint32_t { return wave15::dc_not_implemented(g, c.arg(0u)); });
    // imm32.dll (3)
    bind_route(g, Conv::Stdcall, "imm32.dll", "ImmDisableTextFrameService", 1u, constant(wave15::kTrue));
    bind_route(g, Conv::Stdcall, "imm32.dll", "ImmGetIMEFileNameW", 3u, unsupported(0u));
    bind_route(g, Conv::Stdcall, "imm32.dll", "ImmSetCandidateWindow", 2u, unsupported(0u));
    // iphlpapi.dll (2)
    bind_route(g, Conv::Stdcall, "iphlpapi.dll", "CancelIPChangeNotify", 1u, unsupported(0u));
    bind_route(g, Conv::Stdcall, "iphlpapi.dll", "NotifyAddrChange", 2u, [&g](Cpu& c) -> uint32_t {
        wave15::zero_bytes(g.mem, c.arg(0u), wave15::kPointerBytes);
        return wave15::kErrCallNotImplemented;
    });
    // kernel32.dll (18)
    bind_route(g, Conv::Stdcall, "kernel32.dll", "CreateRemoteThread", 7u, [&g](Cpu& c) -> uint32_t {
        wave15::zero_bytes(g.mem, c.arg(6u), wave15::kPointerBytes);
        return wave15::not_implemented(g);
    });
    bind_route(g, Conv::Stdcall, "kernel32.dll", "DefineDosDeviceW", 3u, unsupported(0u));
    bind_route(g, Conv::Stdcall, "kernel32.dll", "FillConsoleOutputCharacterW", 5u, [&g](Cpu& c) -> uint32_t {
        wave15::zero_bytes(g.mem, c.arg(4u), wave15::kPointerBytes);
        return wave15::not_implemented(g);
    });
    bind_route(g, Conv::Stdcall, "kernel32.dll", "GetComputerNameExW", 3u, unsupported(0u));
    bind_route(g, Conv::Stdcall, "kernel32.dll", "GetNamedPipeInfo", 5u, unsupported(0u));
    bind_route(g, Conv::Stdcall, "kernel32.dll", "QueryDosDeviceW", 3u, unsupported(0u));
    bind_route(g, Conv::Stdcall, "kernel32.dll", "QueryInformationJobObject", 5u, unsupported(0u));
    bind_route(g, Conv::Stdcall, "kernel32.dll", "QueueUserWorkItem", 3u, unsupported(0u));
    bind_route(g, Conv::Stdcall, "kernel32.dll", "RtlCaptureContext", 1u, [&g](Cpu& c) -> uint32_t { return wave15::rtl_capture_context(g, c); });
    bind_route(g, Conv::Stdcall, "kernel32.dll", "TerminateJobObject", 2u, unsupported(0u));
    bind_route(g, Conv::Stdcall, "kernel32.dll", "VirtualAllocEx", 5u, unsupported(0u));
    bind_route(g, Conv::Stdcall, "kernel32.dll", "VirtualFreeEx", 4u, unsupported(0u));
    bind_route(g, Conv::Stdcall, "kernel32.dll", "VirtualProtectEx", 5u, [&g](Cpu& c) -> uint32_t {
        wave15::zero_bytes(g.mem, c.arg(4u), wave15::kPointerBytes);
        return wave15::not_implemented(g);
    });
    bind_route(g, Conv::Stdcall, "kernel32.dll", "WriteConsoleInputW", 4u, [&g](Cpu& c) -> uint32_t {
        wave15::zero_bytes(g.mem, c.arg(3u), wave15::kPointerBytes);
        return wave15::not_implemented(g);
    });
    bind_route(g, Conv::Stdcall, "kernel32.dll", "WriteProcessMemory", 5u, [&g](Cpu& c) -> uint32_t {
        wave15::zero_bytes(g.mem, c.arg(4u), wave15::kPointerBytes);
        return wave15::not_implemented(g);
    });
    bind_route(g, Conv::Stdcall, "kernel32.dll", "FindFirstVolumeW", 2u, [&g](Cpu&) -> uint32_t {
        return wave15::fail(g, wave15::kErrNoMoreFiles, wave15::kInvalidHandleValue);
    });
    bind_route(g, Conv::Stdcall, "kernel32.dll", "FindNextVolumeW", 3u, [&g](Cpu&) -> uint32_t { return wave15::fail(g, wave15::kErrNoMoreFiles); });
    bind_route(g, Conv::Stdcall, "kernel32.dll", "FindVolumeClose", 1u, [&g](Cpu&) -> uint32_t { return wave15::bad_handle(g); });
    // secur32.dll (5)
    bind_route(g, Conv::Stdcall, "secur32.dll", "AcquireCredentialsHandleW", 9u, [&g](Cpu& c) -> uint32_t {
        wave15::zero_bytes(g.mem, c.arg(7u), wave15::kHandleBytes);
        wave15::zero_bytes(g.mem, c.arg(8u), wave15::kHandleBytes);
        return wave15::kSecUnsupportedFunction;
    });
    bind_route(g, Conv::Stdcall, "secur32.dll", "CompleteAuthToken", 2u, constant(wave15::kSecUnsupportedFunction));
    bind_route(g, Conv::Stdcall, "secur32.dll", "InitializeSecurityContextA", 12u, [&g](Cpu& c) -> uint32_t {
        wave15::zero_bytes(g.mem, c.arg(8u), wave15::kHandleBytes);
        return wave15::kSecUnsupportedFunction;
    });
    bind_route(g, Conv::Stdcall, "secur32.dll", "InitializeSecurityContextW", 12u, [&g](Cpu& c) -> uint32_t {
        wave15::zero_bytes(g.mem, c.arg(8u), wave15::kHandleBytes);
        return wave15::kSecUnsupportedFunction;
    });
    bind_route(g, Conv::Stdcall, "secur32.dll", "QuerySecurityPackageInfoW", 2u, [&g](Cpu& c) -> uint32_t {
        wave15::zero_bytes(g.mem, c.arg(1u), wave15::kPointerBytes);
        return wave15::kSecUnsupportedFunction;
    });
    // setupapi.dll (6): no device information set exists, so every HDEVINFO is invalid
    bind_route(g, Conv::Stdcall, "setupapi.dll", "SetupDiBuildDriverInfoList", 3u, [&g](Cpu&) -> uint32_t { return wave15::bad_handle(g); });
    bind_route(g, Conv::Stdcall, "setupapi.dll", "SetupDiDestroyDriverInfoList", 3u, [&g](Cpu&) -> uint32_t { return wave15::bad_handle(g); });
    bind_route(g, Conv::Stdcall, "setupapi.dll", "SetupDiEnumDriverInfoW", 5u, [&g](Cpu&) -> uint32_t { return wave15::bad_handle(g); });
    bind_route(g, Conv::Stdcall, "setupapi.dll", "SetupDiGetClassDevsW", 4u, [&g](Cpu&) -> uint32_t {
        return wave15::not_implemented(g, wave15::kInvalidHandleValue);
    });
    bind_route(g, Conv::Stdcall, "setupapi.dll", "SetupDiGetDeviceInstallParamsW", 3u, [&g](Cpu&) -> uint32_t { return wave15::bad_handle(g); });
    bind_route(g, Conv::Stdcall, "setupapi.dll", "SetupDiSetDeviceInstallParamsW", 3u, [&g](Cpu&) -> uint32_t { return wave15::bad_handle(g); });
    // urlmon.dll (1)
    bind_route(g, Conv::Stdcall, "urlmon.dll", "CoInternetCreateSecurityManager", 3u, [&g](Cpu& c) -> uint32_t {
        wave15::zero_bytes(g.mem, c.arg(1u), wave15::kPointerBytes);
        return wave15::kHrNotImplemented;
    });
    // user32.dll (11)
    bind_route(g, Conv::Stdcall, "user32.dll", "DrawStateA", 10u, [&g](Cpu& c) -> uint32_t { return wave15::dc_not_implemented(g, c.arg(0u)); });
    bind_route(g, Conv::Stdcall, "user32.dll", "UpdateLayeredWindow", 9u, [&g](Cpu& c) -> uint32_t {
        return wave15::window_not_implemented(g, c.arg(0u));
    });
    bind_route(g, Conv::Stdcall, "user32.dll", "SetLayeredWindowAttributes", 4u, [&g](Cpu& c) -> uint32_t {
        return wave15::window_not_implemented(g, c.arg(0u));
    });
    bind_route(g, Conv::Stdcall, "user32.dll", "SubtractRect", 3u, [&g](Cpu& c) -> uint32_t { return wave15::subtract_rect(g, c); });
    bind_route(g, Conv::Stdcall, "user32.dll", "IsMenu", 1u, [&g](Cpu& c) -> uint32_t { return wave15::is_menu(g, c); });
    bind_route(g, Conv::Stdcall, "user32.dll", "IsCharLowerA", 1u, [](Cpu& c) -> uint32_t { return wave15::is_char_lower_a(c); });
    bind_route(g, Conv::Stdcall, "user32.dll", "EnableScrollBar", 3u, [&g](Cpu& c) -> uint32_t {
        return wave15::window_not_implemented(g, c.arg(0u));
    });
    bind_route(g, Conv::Stdcall, "user32.dll", "GetClipboardFormatNameA", 3u, unsupported(0u));
    bind_route(g, Conv::Stdcall, "user32.dll", "GetWindowRgn", 2u, [&g](Cpu& c) -> uint32_t { return wave15::window_not_implemented(g, c.arg(0u)); });
    bind_route(g, Conv::Stdcall, "user32.dll", "InsertMenuItemW", 4u, [&g](Cpu& c) -> uint32_t {
        return wave15::menu_not_implemented(g, c.arg(0u));
    });
    bind_route(g, Conv::Stdcall, "user32.dll", "NotifyWinEvent", 4u, constant(0u));
    // usp10.dll (19): every Uniscribe call is E_NOTIMPL, except ScriptGetFontProperties, which returns S_OK with fixed values or
    // E_INVALIDARG, and ScriptString_pSize, which returns 0 (NULL). ScriptGetProperties, ScriptRecordDigitSubstitution,
    // ScriptStringAnalyse and ScriptStringCPtoX also zero their output pointers. The other E_NOTIMPL stubs leave outputs untouched.
    bind_route(g, Conv::Stdcall, "usp10.dll", "ScriptApplyDigitSubstitution", 3u, constant(wave15::kHrNotImplemented));
    bind_route(g, Conv::Stdcall, "usp10.dll", "ScriptBreak", 4u, constant(wave15::kHrNotImplemented));
    bind_route(g, Conv::Stdcall, "usp10.dll", "ScriptCPtoX", 9u, constant(wave15::kHrNotImplemented));
    bind_route(g, Conv::Stdcall, "usp10.dll", "ScriptFreeCache", 1u, constant(wave15::kHrNotImplemented));
    bind_route(g, Conv::Stdcall, "usp10.dll", "ScriptGetFontProperties", 3u, [&g](Cpu& c) -> uint32_t {
        return wave15::script_get_font_properties(g, c);
    });
    bind_route(g, Conv::Stdcall, "usp10.dll", "ScriptGetProperties", 2u, [&g](Cpu& c) -> uint32_t {
        wave15::zero_bytes(g.mem, c.arg(0u), wave15::kPointerBytes);
        wave15::zero_bytes(g.mem, c.arg(1u), wave15::kPointerBytes);
        return wave15::kHrNotImplemented;
    });
    bind_route(g, Conv::Stdcall, "usp10.dll", "ScriptItemize", 7u, constant(wave15::kHrNotImplemented));
    bind_route(g, Conv::Stdcall, "usp10.dll", "ScriptJustify", 6u, constant(wave15::kHrNotImplemented));
    bind_route(g, Conv::Stdcall, "usp10.dll", "ScriptLayout", 4u, constant(wave15::kHrNotImplemented));
    bind_route(g, Conv::Stdcall, "usp10.dll", "ScriptPlace", 9u, constant(wave15::kHrNotImplemented));
    // SCRIPT_DIGITSUBSTITUTE is 12 bytes, all of which are zeroed.
    bind_route(g, Conv::Stdcall, "usp10.dll", "ScriptRecordDigitSubstitution", 2u, [&g](Cpu& c) -> uint32_t {
        wave15::zero_bytes(g.mem, c.arg(1u), 12u);
        return wave15::kHrNotImplemented;
    });
    bind_route(g, Conv::Stdcall, "usp10.dll", "ScriptShape", 10u, constant(wave15::kHrNotImplemented));
    bind_route(g, Conv::Stdcall, "usp10.dll", "ScriptStringAnalyse", 13u, [&g](Cpu& c) -> uint32_t {
        wave15::zero_bytes(g.mem, c.arg(12u), wave15::kPointerBytes);
        return wave15::kHrNotImplemented;
    });
    bind_route(g, Conv::Stdcall, "usp10.dll", "ScriptStringCPtoX", 4u, [&g](Cpu& c) -> uint32_t {
        wave15::zero_bytes(g.mem, c.arg(3u), wave15::kPointerBytes);
        return wave15::kHrNotImplemented;
    });
    bind_route(g, Conv::Stdcall, "usp10.dll", "ScriptStringFree", 1u, constant(wave15::kHrNotImplemented));
    bind_route(g, Conv::Stdcall, "usp10.dll", "ScriptStringOut", 8u, constant(wave15::kHrNotImplemented));
    bind_route(g, Conv::Stdcall, "usp10.dll", "ScriptString_pSize", 1u, constant(0u));
    bind_route(g, Conv::Stdcall, "usp10.dll", "ScriptTextOut", 14u, constant(wave15::kHrNotImplemented));
    bind_route(g, Conv::Stdcall, "usp10.dll", "ScriptXtoCP", 9u, constant(wave15::kHrNotImplemented));
    // winmm.dll (2)
    bind_route(g, Conv::Stdcall, "winmm.dll", "midiInGetDevCapsW", 3u, constant(wave15::kMmsysBadDeviceId));
    bind_route(g, Conv::Stdcall, "winmm.dll", "midiOutGetDevCapsW", 3u, constant(wave15::kMmsysBadDeviceId));
    // winspool.drv (2)
    bind_route(g, Conv::Stdcall, "winspool.drv", "EnumPrintersW", 7u, unsupported(0u));
    bind_route(g, Conv::Stdcall, "winspool.drv", "GetPrinterDriverW", 6u, unsupported(0u));
    // ws2_32.dll (5): Winsock routes fail with WSAEOPNOTSUPP, the code Wine maps STATUS_NOT_IMPLEMENTED to
    bind_route(g, Conv::Stdcall, "ws2_32.dll", "WSADuplicateSocketW", 3u, [&g](Cpu&) -> uint32_t {
        return wave15::fail(g, wave15::kWsaOpNotSupported, wave15::kFail);
    });
    bind_route(g, Conv::Stdcall, "ws2_32.dll", "WSALookupServiceBeginW", 3u, [&g](Cpu& c) -> uint32_t {
        wave15::zero_bytes(g.mem, c.arg(2u), wave15::kPointerBytes);
        return wave15::fail(g, wave15::kWsaOpNotSupported, wave15::kFail);
    });
    bind_route(g, Conv::Stdcall, "ws2_32.dll", "WSALookupServiceEnd", 1u, [&g](Cpu&) -> uint32_t {
        return wave15::fail(g, wave15::kWsaInvalidHandle, wave15::kFail);
    });
    bind_route(g, Conv::Stdcall, "ws2_32.dll", "WSALookupServiceNextW", 4u, [&g](Cpu&) -> uint32_t {
        return wave15::fail(g, wave15::kWsaInvalidHandle, wave15::kFail);
    });
    bind_route(g, Conv::Stdcall, "ws2_32.dll", "WSCEnumProtocols", 4u, [&g](Cpu& c) -> uint32_t {
        const uint32_t err_no = c.arg(3u);
        if (wave15::writable(g.mem, err_no, wave15::kPointerBytes)) g.mem.w32(err_no, wave15::kWsaOpNotSupported);
        return wave15::fail(g, wave15::kWsaOpNotSupported, wave15::kFail);
    });
}

}  // namespace x86
