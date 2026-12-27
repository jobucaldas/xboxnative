// SPDX-License-Identifier: GPL-3.0-or-later
// Sweep #9 PE32 Win32, OLE, DirectDraw and msvcrt routes (issue #549): 39 names that Guest::register_all() does not bind,
// plus 5 ordinals of oleaut32.dll. They span kernel32, advapi32, user32, gdi32, ddraw, ole32, oleaut32 and msvcrt.
// register_wave9_routes() skips every name and ordinal that is already bound, so a second call changes nothing.
//
// Stdcall argument counts come from the Wine headers in /usr/include/wine/windows. The oleaut32 ordinals and names come from
// the Wine oleaut32.spec. msvcrt routes are cdecl, so their slot count is the number of dwords they read: a double takes two.
//
// Each route does one of these:
//  - Does the work: lstrcatA appends with bounded reads, _ltoa, _fcvt and _gcvt format numbers, _makepath joins a path,
//    _msize reads the size the guest heap keeps for a block, and VarUI4FromStr parses an unsigned decimal.
//  - Forwards to a bound route: VirtualQueryEx to VirtualQuery, RegQueryValueA to RegOpenKeyExA and RegQueryValueExA,
//    RegQueryInfoKeyA to RegQueryInfoKeyW (class name widened and narrowed), SetPropA to SetPropW, GetTextExtentPointA to
//    GetTextExtentPoint32A, _chdir to SetCurrentDirectoryA, and ModifyMenuA to ModifyMenuW when that is bound.
//  - Returns the fixed answer of this host: GetInputState is 0 (no input is pending), _heapmin is 0, and _chdrive accepts C:.
//  - Fails closed with the Win32, HRESULT or errno code for the surface: ERROR_CALL_NOT_IMPLEMENTED where there is no backend
//    (deferred window positions, menus, type libraries, font objects, DirectDraw devices and running objects), and
//    ERROR_INVALID_HANDLE where no handle of that kind can exist here (BeginDeferWindowPos never mints an HDWP).
//    When Guest::register_all() runs, register_ddraw_routes() overrides the two ddraw.dll fallback stubs.
//  - Checks every guest range before use. A range that ends past 4 GiB is refused, so a wrapped pointer fails.
//
// Known limits. SetScrollRange fails closed, because the scroll state lives in x86_wave6_routes.h, which this header cannot
// write, so GetScrollRange keeps the range it has. EnumThreadWindows validates nothing it cannot check, and never calls back,
// since no window is enumerated here. In standalone registration, DirectDrawEnumerateExA likewise never calls back; inside
// Guest::register_all(), register_ddraw_routes() replaces both ddraw.dll stubs. lstrcatA has no buffer size to check, so
// it bounds each string at 32 KiB and the write at the guest mapping. _fcvt and _gcvt round with the host printf.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <initializer_list>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>
#include "x86_guest.h"

namespace x86 {
namespace wave9 {

// Win32, OLE, DirectDraw, HRESULT and errno codes (winerror.h, ddraw.h, winbase.h, winuser.h, errno.h).
constexpr uint32_t kErrInvalidHandle = 6u, kErrNotEnoughMemory = 8u, kErrNoAccess = 998u, kErrInvalidParameter = 87u;
constexpr uint32_t kErrCallNotImplemented = 120u, kErrInvalidWindowHandle = 1400u;
constexpr uint32_t kErrFileNotFound = 2u, kErrPathNotFound = 3u, kErrAccessDenied = 5u;
constexpr uint32_t kHrNotImplemented = 0x80004001u, kHrFail = 0x80004005u, kHrInvalidArg = 0x80070057u;
constexpr uint32_t kHrDdNoDirectDrawSupport = 0x887600DEu;  // DDERR_NODIRECTDRAWSUPPORT = MAKE_HRESULT(1, 0x876, 222)
constexpr uint32_t kHrCoClassString = 0x800401F3u, kHrRegdbClassNotReg = 0x80040154u;
constexpr uint32_t kHrTypeCantLoad = 0x80029C4Au, kHrTypeLibNotRegistered = 0x8002801Du;
constexpr uint32_t kHrDispTypeMismatch = 0x80020005u, kHrDispOverflow = 0x8002000Au;
constexpr uint32_t kErrnoEdom = 33u, kErrnoEnoent = 2u, kErrnoEnomem = 12u, kErrnoEacces = 13u, kErrnoEinval = 22u;
constexpr uint32_t kClrInvalid = 0xFFFFFFFFu, kMinusOne = 0xFFFFFFFFu, kCurrentProcess = 0xFFFFFFFFu;
constexpr uint32_t kKeyRead = 0x20019u, kMfBitmap = 0x4u, kMfOwnerDraw = 0x100u, kClsidSize = 16u;
constexpr uint32_t kDriveC = 3u, kDriveCount = 26u, kAtomMax = 0xFFFFu;
constexpr uint32_t kMaxNameChars = 255u, kMaxPathChars = 260u, kMaxTextChars = 0x8000u, kMaxBlock = 0x10000u;
constexpr uint32_t kMaxDigits = 340u, kFcvtBuf = 1024u;  // precision clamp for _fcvt and _gcvt, and the _fcvt static buffer
constexpr char kDigitChars[] = "0123456789abcdefghijklmnopqrstuvwxyz";

// The route state: the static buffer that _fcvt returns, allocated on the first call.
struct State {
    uint32_t fcvt_buf = 0u;
};

// Guest pointers are checked before use. A range that ends past 4 GiB is refused.
inline bool readable(const Memory& mem, uint32_t addr, uint32_t size) {
    return addr != 0 && size != 0 && uint64_t(addr) + size <= 0x100000000ull && mem.range_accessible(addr, size, PROT_R);
}
inline bool writable(const Memory& mem, uint32_t addr, uint32_t size) {
    return addr != 0 && size != 0 && uint64_t(addr) + size <= 0x100000000ull && mem.range_accessible(addr, size, PROT_W);
}
inline bool executable(const Memory& mem, uint32_t addr) {
    return addr != 0 && mem.range_accessible(addr, 1u, PROT_X);
}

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

// Reads a NUL-terminated UTF-16 string as the low byte of each unit. False when it is unreadable, unterminated or too long.
inline bool read_wide_ascii(Memory& mem, uint32_t p, uint32_t max, std::string& out) {
    out.clear();
    for (uint32_t i = 0; i <= max; ++i) {
        if (p == 0u || uint64_t(p) + 2u * uint64_t(i) + 2u > 0x100000000ull) return false;
        const uint32_t addr = p + 2u * i;
        if (!readable(mem, addr, 2u)) return false;
        const uint32_t unit = mem.r(addr, 2u);
        if (unit == 0u) return true;
        if (i == max) return false;
        out.push_back(static_cast<char>(static_cast<uint8_t>(unit & 0xFFu)));
    }
    return false;
}

// An optional ANSI string: a NULL pointer is the empty string.
inline bool read_optional(Memory& mem, uint32_t p, std::string& out) {
    if (p == 0u) {
        out.clear();
        return true;
    }
    return read_ansi(mem, p, kMaxPathChars, out);
}

// The low byte of each of `units` UTF-16 units, which is the ANSI text when no code page is modeled.
inline std::string read_wide_as_ansi(Guest& g, uint32_t p, uint32_t units) {
    std::string out;
    for (uint32_t i = 0; i < units; ++i) out.push_back(static_cast<char>(static_cast<uint8_t>(g.mem.r(p + 2u * i, 2u) & 0xFFu)));
    return out;
}

// A zeroed guest heap block. 0 when the size is 0 or above kMaxBlock. Free it with g.heap.release.
inline uint32_t heap_block(Guest& g, uint32_t bytes) {
    if (bytes == 0u || bytes > kMaxBlock) return 0u;
    const uint32_t p = g.heap.alloc(bytes);
    const std::vector<uint8_t> zero(bytes, 0u);
    g.mem.write_bytes(p, zero.data(), bytes);
    return p;
}

// Copies a byte string to a guest heap block as UTF-16, one unit per byte. 0 on failure.
inline uint32_t put_wide(Guest& g, const std::string& s) {
    const uint32_t bytes = static_cast<uint32_t>((s.size() + 1u) * 2u);
    const uint32_t p = heap_block(g, bytes);
    if (!p) return 0u;
    std::vector<uint8_t> units(bytes, 0u);
    for (size_t i = 0; i < s.size(); ++i) units[2u * i] = static_cast<uint8_t>(s[i]);
    g.mem.write_bytes(p, units.data(), bytes);
    return p;
}

// Clears a guest output the caller can write. A bad pointer is skipped.
inline void zero_out(Guest& g, uint32_t out, uint32_t size) {
    if (!writable(g.mem, out, size)) return;
    const std::vector<uint8_t> zero(size, 0u);
    g.mem.write_bytes(out, zero.data(), size);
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

// Sets errno. The guest's errno cell is written only when it is a writable dword.
inline void set_errno(Guest& g, uint32_t value) {
    if (g.errno_ptr && writable(g.mem, g.errno_ptr, 4u)) g.mem.w32(g.errno_ptr, value);
}

// Whether the guest holds this DC: a DC in the guest table or in the host table.
inline bool dc_known(const Guest& g, uint32_t hdc) {
    return hdc != 0u && (g.gdi_dcs.count(hdc) != 0 || g.host.dc_handles.count(hdc) != 0);
}

// A DC route with no state model. A DC this host does not hold is ERROR_INVALID_HANDLE, any other is not implemented.
inline uint32_t no_state(Guest& g, uint32_t hdc, uint32_t value = 0u) {
    return dc_known(g, hdc) ? not_implemented(g, value) : bad_handle(g, value);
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

// Whether dll!name is bound.
inline bool bound(const Guest& g, const char* dll, const char* name) {
    return g.reg.map.count({std::string(dll), Registry::key_sym(name)}) != 0;
}

// The result of a bound route. ERROR_CALL_NOT_IMPLEMENTED with `value` when the route is not bound.
inline uint32_t forward(Guest& g, Cpu& c, const char* dll, const char* name, std::initializer_list<uint32_t> args,
                        uint32_t value = 0u) {
    const auto ret = call_route(g, c, dll, name, args);
    return ret ? *ret : fail(g, kErrCallNotImplemented, value);
}

// The return code of a route whose result is an error code (registry). Unbound is ERROR_CALL_NOT_IMPLEMENTED.
inline uint32_t forward_code(Guest& g, Cpu& c, const char* dll, const char* name, std::initializer_list<uint32_t> args) {
    const auto ret = call_route(g, c, dll, name, args);
    return ret ? *ret : kErrCallNotImplemented;
}

// Sets _doserrno through the bound __doserrno route, which returns the guest address of the dword. Unbound, it is left alone.
inline void set_doserrno(Guest& g, Cpu& c, uint32_t value) {
    const auto where = call_route(g, c, "msvcrt.dll", "__doserrno", {});
    if (where && writable(g.mem, *where, 4u)) g.mem.w32(*where, value);
}

// A double argument: two dwords, the low one first, as both conventions push them.
inline double double_arg(Cpu& c, unsigned index) {
    const uint64_t bits = (uint64_t(c.arg(index + 1u)) << 32) | uint64_t(c.arg(index));
    double value = 0.0;
    std::memcpy(&value, &bits, sizeof value);
    return value;
}

// ---- kernel32.dll ----

// lstrcatA appends the source to the destination. Both strings are read in full first, so the copy never reads what it wrote.
// The bytes it writes, the terminator of the destination through the source's NUL, must be writable guest memory.
inline uint32_t lstrcat_a(Guest& g, Cpu& c) {
    const uint32_t dst = c.arg(0u), src = c.arg(1u);
    std::string head, tail;
    if (!read_ansi(g.mem, dst, kMaxTextChars, head) || !read_ansi(g.mem, src, kMaxTextChars, tail)) {
        return fail(g, kErrInvalidParameter);
    }
    const uint32_t end = dst + uint32_t(head.size());
    const uint32_t need = uint32_t(tail.size()) + 1u;
    if (!writable(g.mem, end, need)) return fail(g, kErrInvalidParameter);
    g.mem.write_bytes(end, tail.c_str(), need);
    return dst;
}

// Only the current-process pseudo-handle is accepted. VirtualQuery answers for it.
inline uint32_t virtual_query_ex(Guest& g, Cpu& c) {
    if (c.arg(0u) != kCurrentProcess) return fail(g, kErrInvalidHandle);
    return forward(g, c, "kernel32.dll", "VirtualQuery", {c.arg(1u), c.arg(2u), c.arg(3u)});
}

// ---- advapi32.dll ----

// RegQueryValueA reads the default value of the key, or of the subkey when one is named. A named subkey is opened read-only,
// read with RegQueryValueExA, and closed again.
inline uint32_t reg_query_value_a(Guest& g, Cpu& c) {
    const uint32_t key = c.arg(0u), subkey = c.arg(1u), data = c.arg(2u), cb = c.arg(3u);
    std::string name;
    if (!read_optional(g.mem, subkey, name)) return kErrInvalidParameter;
    if (name.empty()) return forward_code(g, c, "advapi32.dll", "RegQueryValueExA", {key, 0u, 0u, 0u, data, cb});
    const uint32_t slot = heap_block(g, 4u);
    if (!slot) return kErrNotEnoughMemory;
    uint32_t code = forward_code(g, c, "advapi32.dll", "RegOpenKeyExA", {key, subkey, 0u, kKeyRead, slot});
    if (code == 0u) {
        const uint32_t child = g.mem.r32(slot);
        code = forward_code(g, c, "advapi32.dll", "RegQueryValueExA", {child, 0u, 0u, 0u, data, cb});
        forward_code(g, c, "advapi32.dll", "RegCloseKey", {child});
    }
    g.heap.release(slot);
    return code;
}

// RegQueryInfoKeyA is RegQueryInfoKeyW. The class name is read through a wide buffer of *lpcchClass characters, and is narrowed
// back into the caller's buffer on success. Without RegQueryInfoKeyW the call fails closed and clears every output it can write.
inline uint32_t reg_query_info_key_a(Guest& g, Cpu& c) {
    const uint32_t key = c.arg(0u), cls = c.arg(1u), cch = c.arg(2u), reserved = c.arg(3u);
    if (!bound(g, "advapi32.dll", "RegQueryInfoKeyW")) {
        zero_out(g, cls, 1u);
        for (unsigned i : {2u, 4u, 5u, 6u, 7u, 8u, 9u, 10u}) zero_out(g, c.arg(i), 4u);
        zero_out(g, c.arg(11u), 8u);
        return kErrCallNotImplemented;
    }
    if (cls == 0u) {
        return forward_code(g, c, "advapi32.dll", "RegQueryInfoKeyW",
                            {key, 0u, cch, reserved, c.arg(4u), c.arg(5u), c.arg(6u), c.arg(7u), c.arg(8u), c.arg(9u), c.arg(10u),
                             c.arg(11u)});
    }
    if (!writable(g.mem, cch, 4u)) return kErrInvalidParameter;
    const uint32_t count = g.mem.r32(cch);
    if (count == 0u || count > kMaxNameChars + 1u || !writable(g.mem, cls, count)) return kErrInvalidParameter;
    const uint32_t wide = heap_block(g, count * 2u);
    if (!wide) return kErrNotEnoughMemory;
    const uint32_t code = forward_code(g, c, "advapi32.dll", "RegQueryInfoKeyW",
                                       {key, wide, cch, reserved, c.arg(4u), c.arg(5u), c.arg(6u), c.arg(7u), c.arg(8u), c.arg(9u),
                                        c.arg(10u), c.arg(11u)});
    if (code == 0u) {
        const uint32_t n = std::min(g.mem.r32(cch), count - 1u);
        const std::string text = read_wide_as_ansi(g, wide, n);
        g.mem.write_bytes(cls, text.c_str(), n + 1u);
    }
    g.heap.release(wide);
    return code;
}

// ---- user32.dll ----

// Windows are deferred only through a handle that BeginDeferWindowPos would mint, and it never does here. A count below zero is
// invalid. Otherwise the call is not implemented, so the handle stays NULL.
inline uint32_t begin_defer_window_pos(Guest& g, Cpu& c) {
    if ((c.arg(0u) & 0x80000000u) != 0u) return fail(g, kErrInvalidParameter);
    return not_implemented(g);
}

// Menus are not modeled, so the caller's buffer is cleared when it is writable and the call fails closed.
inline uint32_t get_menu_string_a(Guest& g, Cpu& c) {
    const uint32_t out = c.arg(2u), count = c.arg(3u);
    if (count > 0u) zero_out(g, out, 1u);
    if (c.arg(0u) == 0u) return bad_handle(g);
    return not_implemented(g);
}

// ModifyMenuA widens the item text and forwards to ModifyMenuW. A bitmap or owner-draw item, or an integer, is passed through as
// it is. Without ModifyMenuW the call fails closed.
inline uint32_t modify_menu_a(Guest& g, Cpu& c) {
    const uint32_t flags = c.arg(2u), item = c.arg(3u), text = c.arg(4u);
    if (!bound(g, "user32.dll", "ModifyMenuW")) return not_implemented(g);
    if (text <= kAtomMax || (flags & (kMfBitmap | kMfOwnerDraw)) != 0u) {
        return forward(g, c, "user32.dll", "ModifyMenuW", {c.arg(0u), c.arg(1u), flags, item, text});
    }
    std::string ansi;
    if (!read_ansi(g.mem, text, kMaxTextChars, ansi)) return fail(g, kErrNoAccess);
    const uint32_t wide = put_wide(g, ansi);
    if (!wide) return fail(g, kErrNotEnoughMemory);
    const uint32_t ok = forward(g, c, "user32.dll", "ModifyMenuW", {c.arg(0u), c.arg(1u), flags, item, wide});
    g.heap.release(wide);
    return ok;
}

// SetPropA widens the property name and forwards to SetPropW, as GetPropA and RemovePropA do. An integer atom is refused.
inline uint32_t set_prop_a(Guest& g, Cpu& c) {
    const uint32_t hwnd = c.arg(0u), name = c.arg(1u), handle = c.arg(2u);
    if (name <= kAtomMax) return fail(g, kErrInvalidParameter);
    std::string ansi;
    if (!read_ansi(g.mem, name, kMaxNameChars, ansi)) return fail(g, kErrNoAccess);
    const uint32_t wide = put_wide(g, ansi);
    if (!wide) return fail(g, kErrNotEnoughMemory);
    const uint32_t ok = forward(g, c, "user32.dll", "SetPropW", {hwnd, wide, handle});
    g.heap.release(wide);
    return ok;
}

// The scroll state lives in x86_wave6_routes.h, so the range cannot be set from here. The call fails closed and GetScrollRange
// keeps the range it has. A NULL window is ERROR_INVALID_WINDOW_HANDLE, and a bar other than SB_HORZ, SB_VERT, SB_CTL or SB_BOTH
// is invalid.
inline uint32_t set_scroll_range(Guest& g, Cpu& c) {
    if (c.arg(0u) == 0u) return fail(g, kErrInvalidWindowHandle);
    if (c.arg(1u) > 3u) return fail(g, kErrInvalidParameter);
    return not_implemented(g);
}

// No MDI client is modeled, so there is no MDI window to translate for. A NULL window is ERROR_INVALID_WINDOW_HANDLE.
inline uint32_t translate_mdi_sys_accel(Guest& g, Cpu& c) {
    if (c.arg(0u) == 0u) return fail(g, kErrInvalidWindowHandle);
    return not_implemented(g);
}

// ---- gdi32.dll ----

// Palettes are not modeled, so a palette handle that exists is not implemented and any other is CLR_INVALID with an invalid handle.
inline uint32_t get_nearest_palette_index(Guest& g, Cpu& c) {
    return g.gdi_objects.count(c.arg(0u)) ? not_implemented(g, kClrInvalid) : bad_handle(g, kClrInvalid);
}

// A DC this host holds gets the same answer as the wide route, which is the route GetTextExtentPoint32A already forwards to.
inline uint32_t get_text_extent_point_a(Guest& g, Cpu& c) {
    return forward(g, c, "gdi32.dll", "GetTextExtentPoint32A", {c.arg(0u), c.arg(1u), c.arg(2u), c.arg(3u)});
}

// No polygon is filled. A known DC fails closed and an unknown DC is ERROR_INVALID_HANDLE. The points are not read.
inline uint32_t polygon(Guest& g, Cpu& c) { return no_state(g, c.arg(0u)); }

// ---- ddraw.dll ----

// No DirectDraw device is modeled, so no object is created. The output is cleared when it is writable. A NULL or unwritable output
// is E_INVALIDARG, and any other call reports DDERR_NODIRECTDRAWSUPPORT. (Overridden by register_ddraw_routes() in Guest::register_all().)
inline uint32_t direct_draw_create_ex(Guest& g, Cpu& c) {
    const uint32_t out = c.arg(1u);
    if (!writable(g.mem, out, 4u)) return kHrInvalidArg;
    g.mem.w32(out, 0u);
    return kHrDdNoDirectDrawSupport;
}

// The callback is validated as code: NULL or a non-executable address is E_INVALIDARG. No display adapter is enumerated, so the
// callback is never called and the call reports DDERR_UNSUPPORTED (E_NOTIMPL).
inline uint32_t direct_draw_enumerate_ex_a(Guest& g, Cpu& c) {
    if (!executable(g.mem, c.arg(0u))) return kHrInvalidArg;
    return kHrNotImplemented;
}

// ---- ole32.dll ----

// The CLSID is cleared when it is writable. A NULL ProgID is E_INVALIDARG and an empty or unreadable one is CO_E_CLASSSTRING.
// A ProgID the guest cannot resolve is REGDB_E_CLASSNOTREG, since no ProgID registry is modeled.
inline uint32_t clsid_from_prog_id(Guest& g, Cpu& c) {
    const uint32_t progid = c.arg(0u), clsid = c.arg(1u);
    if (progid == 0u || !writable(g.mem, clsid, kClsidSize)) return kHrInvalidArg;
    zero_out(g, clsid, kClsidSize);
    std::string id;
    if (!read_wide_ascii(g.mem, progid, kMaxNameChars, id) || id.empty()) return kHrCoClassString;
    return kHrRegdbClassNotReg;
}

// No running-object table is modeled, so no object is running. A NULL object is E_INVALIDARG and any other is E_FAIL.
inline uint32_t ole_lock_running(Guest&, Cpu& c) { return c.arg(0u) == 0u ? kHrInvalidArg : kHrFail; }

// ---- oleaut32.dll ----

// The byte length is the prefix that SysAllocStringLen writes before the characters, which SysStringLen (ordinal 7) halves.
// A NULL or a string with no prefix is 0.
inline uint32_t sys_string_byte_len(Guest& g, Cpu& c) {
    const uint32_t bstr = c.arg(0u);
    if (bstr < 4u || !readable(g.mem, bstr - 4u, 4u)) return 0u;
    return g.mem.r32(bstr - 4u);
}

// Type libraries are not loaded, so the output is cleared when it is writable and the call reports TYPE_E_CANTLOADLIBRARY.
inline uint32_t load_type_lib(Guest& g, Cpu& c) {
    zero_out(g, c.arg(1u), 4u);
    return kHrTypeCantLoad;
}

// No registered type library is modeled, so the output is cleared when it is writable and the call reports TYPE_E_LIBNOTREGISTERED.
inline uint32_t load_reg_type_lib(Guest& g, Cpu& c) {
    zero_out(g, c.arg(4u), 4u);
    return kHrTypeLibNotRegistered;
}

// Parses an unsigned decimal ULONG with blanks around it and an optional plus. Returns 0 and sets `out`, or the HRESULT of the
// failure. A minus sign on a nonzero value, or a value above 0xFFFFFFFF, is DISP_E_OVERFLOW. Other text is DISP_E_TYPEMISMATCH.
inline uint32_t parse_ulong(const std::string& s, uint32_t& out) {
    const auto blank = [](char ch) { return ch == ' ' || (ch >= '\t' && ch <= '\r'); };
    size_t i = 0;
    while (i < s.size() && blank(s[i])) ++i;
    bool negative = false;
    if (i < s.size() && (s[i] == '+' || s[i] == '-')) {
        negative = s[i] == '-';
        ++i;
    }
    uint64_t value = 0u;
    bool overflow = false;
    size_t digits = 0;
    for (; i < s.size() && s[i] >= '0' && s[i] <= '9'; ++i, ++digits) {
        if (overflow) continue;
        value = value * 10u + static_cast<uint64_t>(s[i] - '0');
        if (value > 0xFFFFFFFFull) overflow = true;
    }
    if (digits == 0) return kHrDispTypeMismatch;
    while (i < s.size() && blank(s[i])) ++i;
    if (i != s.size()) return kHrDispTypeMismatch;
    if (overflow || (negative && value != 0u)) return kHrDispOverflow;
    out = static_cast<uint32_t>(value);
    return 0u;
}

// The string is read as UTF-16 and parsed by parse_ulong. The output is written only on success, as the Windows call does.
inline uint32_t var_ui4_from_str(Guest& g, Cpu& c) {
    const uint32_t out = c.arg(3u);
    if (!writable(g.mem, out, 4u)) return kHrInvalidArg;
    std::string text;
    if (!read_wide_ascii(g.mem, c.arg(0u), kMaxTextChars, text)) return kHrInvalidArg;
    uint32_t value = 0u;
    const uint32_t hr = parse_ulong(text, value);
    if (hr == 0u) g.mem.w32(out, value);
    return hr;
}

// No font object is created, so the interface pointer is cleared when it is writable and the call reports E_NOTIMPL.
inline uint32_t ole_create_font_indirect(Guest& g, Cpu& c) {
    zero_out(g, c.arg(2u), 4u);
    return kHrNotImplemented;
}

// ---- msvcrt.dll (cdecl) ----

// _chdir forwards to SetCurrentDirectoryA. A failed change sets _doserrno to the Win32 error and errno to the matching code:
// ENOENT for a missing file or path, EACCES for access denied, and EINVAL for anything else.
inline uint32_t chdir_crt(Guest& g, Cpu& c) {
    const uint32_t path = c.arg(0u);
    std::string text;
    if (!read_ansi(g.mem, path, kMaxPathChars, text)) {
        set_errno(g, kErrnoEinval);
        return kMinusOne;
    }
    if (forward(g, c, "kernel32.dll", "SetCurrentDirectoryA", {path}) != 0u) return 0u;
    const uint32_t dos = g.last_error();
    set_doserrno(g, c, dos);
    if (dos == kErrFileNotFound || dos == kErrPathNotFound) {
        set_errno(g, kErrnoEnoent);
    } else if (dos == kErrAccessDenied) {
        set_errno(g, kErrnoEacces);
    } else {
        set_errno(g, kErrnoEinval);
    }
    return kMinusOne;
}

// Only drive 3, C:, exists here, and it is the current drive, so changing to it succeeds. Another drive letter is EACCES, and a
// number outside 1 to 26 is EINVAL.
inline uint32_t chdrive_crt(Guest& g, Cpu& c) {
    const uint32_t drive = c.arg(0u);
    if (drive == kDriveC) return 0u;
    set_errno(g, drive >= 1u && drive <= kDriveCount ? kErrnoEacces : kErrnoEinval);
    return kMinusOne;
}

// _ltoa writes the value in the radix. Only radix 10 shows a minus sign, and other radixes read the value as unsigned. A radix
// outside 2 to 36 is EINVAL and returns NULL. The buffer must hold the digits and their NUL.
inline uint32_t ltoa_crt(Guest& g, Cpu& c) {
    const uint32_t raw = c.arg(0u), buf = c.arg(1u), radix = c.arg(2u);
    if (radix < 2u || radix > 36u) {
        set_errno(g, kErrnoEinval);
        return 0u;
    }
    const bool negative = radix == 10u && (raw & 0x80000000u) != 0u;
    uint32_t rest = negative ? 0u - raw : raw;
    std::string text;
    do {
        text.push_back(kDigitChars[rest % radix]);
        rest /= radix;
    } while (rest != 0u);
    if (negative) text.push_back('-');
    std::reverse(text.begin(), text.end());
    const uint32_t need = uint32_t(text.size()) + 1u;
    if (!writable(g.mem, buf, need)) {
        set_errno(g, kErrnoEinval);
        return 0u;
    }
    g.mem.write_bytes(buf, text.c_str(), need);
    return buf;
}

// The fixed-point text of a finite magnitude, with `digits` places after the point.
inline std::string format_fixed(double magnitude, uint32_t digits) {
    const int precision = static_cast<int>(digits);
    const int width = std::snprintf(nullptr, 0, "%.*f", precision, magnitude);
    if (width <= 0) return std::string();
    std::vector<char> text(static_cast<size_t>(width) + 1u);
    std::snprintf(text.data(), text.size(), "%.*f", precision, magnitude);
    return std::string(text.data());
}

// The general text of a finite value at `digits` significant digits, as the %g form.
inline std::string format_general(double value, uint32_t digits) {
    const int precision = static_cast<int>(digits);
    const int width = std::snprintf(nullptr, 0, "%.*g", precision, value);
    if (width <= 0) return std::string();
    std::vector<char> text(static_cast<size_t>(width) + 1u);
    std::snprintf(text.data(), text.size(), "%.*g", precision, value);
    return std::string(text.data());
}

// _fcvt returns the digits of |value| with `ndigit` places after the point, and the point position in *decpt (the count of digits
// before it, 0 for a value below one). *sign is 1 for a negative value. The digits are in a static guest buffer that the next call
// overwrites. A non-finite value is EDOM and NULL. A zero result of ndigit 0 is "0".
inline uint32_t fcvt_crt(Guest& g, Cpu& c, State& st) {
    const double value = double_arg(c, 0u);
    const uint32_t raw = c.arg(2u), decpt_out = c.arg(3u), sign_out = c.arg(4u);
    if (!writable(g.mem, decpt_out, 4u) || !writable(g.mem, sign_out, 4u)) {
        set_errno(g, kErrnoEinval);
        return 0u;
    }
    if (!std::isfinite(value)) {
        set_errno(g, kErrnoEdom);
        return 0u;
    }
    if (st.fcvt_buf == 0u) st.fcvt_buf = g.heap.try_alloc(kFcvtBuf);
    if (st.fcvt_buf == 0u) {
        set_errno(g, kErrnoEnomem);
        return 0u;
    }
    const uint32_t digits = (raw & 0x80000000u) != 0u ? 0u : std::min(raw, kMaxDigits);
    const std::string text = format_fixed(std::fabs(value), digits);
    const size_t dot = text.find('.');
    std::string whole = dot == std::string::npos ? text : text.substr(0u, dot);
    const std::string frac = dot == std::string::npos ? std::string() : text.substr(dot + 1u);
    if (whole == "0") whole.clear();
    std::string joined = whole + frac;
    if (joined.empty()) joined = "0";
    const uint32_t need = uint32_t(joined.size()) + 1u;  // at most 649 digits for a finite double, inside kFcvtBuf
    g.mem.write_bytes(st.fcvt_buf, joined.c_str(), need);
    g.mem.w32(decpt_out, uint32_t(whole.size()));
    g.mem.w32(sign_out, value < 0.0 ? 1u : 0u);
    return st.fcvt_buf;
}

// _gcvt writes the value in %g form with `ndigit` significant digits (1 to 340) into the caller's buffer, and returns that buffer.
// A non-finite value is EDOM and NULL. The buffer must hold the text and its NUL.
inline uint32_t gcvt_crt(Guest& g, Cpu& c) {
    const double value = double_arg(c, 0u);
    const uint32_t raw = c.arg(2u), buf = c.arg(3u);
    if (!std::isfinite(value)) {
        set_errno(g, kErrnoEdom);
        return 0u;
    }
    const uint32_t digits = (raw & 0x80000000u) != 0u ? 1u : std::max(1u, std::min(raw, kMaxDigits));
    const std::string text = format_general(value, digits);
    const uint32_t need = uint32_t(text.size()) + 1u;
    if (!writable(g.mem, buf, need)) {
        set_errno(g, kErrnoEinval);
        return 0u;
    }
    g.mem.write_bytes(buf, text.c_str(), need);
    return buf;
}

// _makepath joins the drive (with its colon), the directory (with a separator), the name and the extension (with its dot), each
// added only when it is missing. A NULL part is empty. The joined path must fit in writable guest memory.
inline uint32_t makepath_crt(Guest& g, Cpu& c) {
    const uint32_t path = c.arg(0u);
    std::string drive, dir, fname, ext;
    if (path == 0u || !read_optional(g.mem, c.arg(1u), drive) || !read_optional(g.mem, c.arg(2u), dir) ||
        !read_optional(g.mem, c.arg(3u), fname) || !read_optional(g.mem, c.arg(4u), ext)) {
        set_errno(g, kErrnoEinval);
        return 0u;
    }
    std::string joined;
    if (!drive.empty()) {
        joined += drive;
        if (drive.back() != ':') joined += ':';
    }
    if (!dir.empty()) {
        joined += dir;
        if (dir.back() != '\\' && dir.back() != '/') joined += '\\';
    }
    joined += fname;
    if (!ext.empty()) {
        if (ext.front() != '.') joined += '.';
        joined += ext;
    }
    const uint32_t need = uint32_t(joined.size()) + 1u;
    if (!writable(g.mem, path, need)) {
        set_errno(g, kErrnoEinval);
        return 0u;
    }
    g.mem.write_bytes(path, joined.c_str(), need);
    return 0u;
}

// The guest heap has nothing to release, so this is always 0.
inline uint32_t heapmin_crt() { return 0u; }

// The size is the one the guest heap recorded for the block, which is the size malloc was asked for. A pointer that is not a live
// block is EINVAL and returns -1.
inline uint32_t msize_crt(Guest& g, Cpu& c) {
    const uint32_t ptr = c.arg(0u);
    if (!g.heap.live(ptr)) {
        set_errno(g, kErrnoEinval);
        return kMinusOne;
    }
    return g.heap.requested_size_of(ptr);
}

// Binds `name` in dll unless it is already bound. A bound name is left as it is.
inline void bind_route(Guest& g, Conv conv, const char* dll, const char* name, unsigned argc, std::function<uint32_t(Cpu&)> fn) {
    if (g.reg.map.count({std::string(dll), Registry::key_sym(name)})) return;
    g.reg.add(dll, name, conv, argc, std::move(fn));
}

// Binds the ordinal of dll to `name` unless the ordinal is already bound.
inline void bind_ordinal(Guest& g, const char* dll, uint16_t ordinal, const char* name) {
    if (g.reg.ordinals.count({std::string(dll), ordinal})) return;
    g.reg.add_ordinal(dll, ordinal, name);
}

}  // namespace wave9

// Registers the 39 route names with their slot counts, and the 5 oleaut32.dll ordinals. Names and ordinals that are already bound are skipped.
inline void register_wave9_routes(Guest& g) {
    auto st = std::make_shared<wave9::State>();
    using wave9::bind_route;
    using wave9::bind_ordinal;

    // kernel32.dll (2)
    bind_route(g, Conv::Stdcall, "kernel32.dll", "lstrcatA", 2u, [&g](Cpu& c) -> uint32_t { return wave9::lstrcat_a(g, c); });
    bind_route(g, Conv::Stdcall, "kernel32.dll", "VirtualQueryEx", 4u, [&g](Cpu& c) -> uint32_t { return wave9::virtual_query_ex(g, c); });
    // advapi32.dll (2)
    bind_route(g, Conv::Stdcall, "advapi32.dll", "RegQueryValueA", 4u, [&g](Cpu& c) -> uint32_t { return wave9::reg_query_value_a(g, c); });
    bind_route(g, Conv::Stdcall, "advapi32.dll", "RegQueryInfoKeyA", 12u, [&g](Cpu& c) -> uint32_t { return wave9::reg_query_info_key_a(g, c); });
    // user32.dll (15)
    bind_route(g, Conv::Stdcall, "user32.dll", "BeginDeferWindowPos", 1u, [&g](Cpu& c) -> uint32_t { return wave9::begin_defer_window_pos(g, c); });
    bind_route(g, Conv::Stdcall, "user32.dll", "DeferWindowPos", 8u, [&g](Cpu&) -> uint32_t { return wave9::bad_handle(g); });
    bind_route(g, Conv::Stdcall, "user32.dll", "EndDeferWindowPos", 1u, [&g](Cpu&) -> uint32_t { return wave9::bad_handle(g); });
    bind_route(g, Conv::Stdcall, "user32.dll", "DrawEdge", 4u, [&g](Cpu& c) -> uint32_t { return wave9::no_state(g, c.arg(0u)); });
    bind_route(g, Conv::Stdcall, "user32.dll", "EnumThreadWindows", 3u, [&g](Cpu&) -> uint32_t { return wave9::not_implemented(g); });
    bind_route(g, Conv::Stdcall, "user32.dll", "GetInputState", 0u, [](Cpu&) -> uint32_t { return 0u; });
    bind_route(g, Conv::Stdcall, "user32.dll", "GetMenuStringA", 5u, [&g](Cpu& c) -> uint32_t { return wave9::get_menu_string_a(g, c); });
    bind_route(g, Conv::Stdcall, "user32.dll", "GetTabbedTextExtentA", 5u, [&g](Cpu& c) -> uint32_t { return wave9::no_state(g, c.arg(0u)); });
    bind_route(g, Conv::Stdcall, "user32.dll", "InvertRect", 2u, [&g](Cpu& c) -> uint32_t { return wave9::no_state(g, c.arg(0u)); });
    bind_route(g, Conv::Stdcall, "user32.dll", "LoadMenuIndirectA", 1u, [&g](Cpu&) -> uint32_t { return wave9::not_implemented(g); });
    bind_route(g, Conv::Stdcall, "user32.dll", "LockWindowUpdate", 1u, [&g](Cpu&) -> uint32_t { return wave9::not_implemented(g); });
    bind_route(g, Conv::Stdcall, "user32.dll", "ModifyMenuA", 5u, [&g](Cpu& c) -> uint32_t { return wave9::modify_menu_a(g, c); });
    bind_route(g, Conv::Stdcall, "user32.dll", "SetPropA", 3u, [&g](Cpu& c) -> uint32_t { return wave9::set_prop_a(g, c); });
    bind_route(g, Conv::Stdcall, "user32.dll", "SetScrollRange", 5u, [&g](Cpu& c) -> uint32_t { return wave9::set_scroll_range(g, c); });
    bind_route(g, Conv::Stdcall, "user32.dll", "TranslateMDISysAccel", 2u, [&g](Cpu& c) -> uint32_t { return wave9::translate_mdi_sys_accel(g, c); });
    // gdi32.dll (3)
    bind_route(g, Conv::Stdcall, "gdi32.dll", "GetNearestPaletteIndex", 2u, [&g](Cpu& c) -> uint32_t { return wave9::get_nearest_palette_index(g, c); });
    bind_route(g, Conv::Stdcall, "gdi32.dll", "GetTextExtentPointA", 4u, [&g](Cpu& c) -> uint32_t { return wave9::get_text_extent_point_a(g, c); });
    bind_route(g, Conv::Stdcall, "gdi32.dll", "Polygon", 3u, [&g](Cpu& c) -> uint32_t { return wave9::polygon(g, c); });
    // ddraw.dll (2)
    bind_route(g, Conv::Stdcall, "ddraw.dll", "DirectDrawCreateEx", 4u, [&g](Cpu& c) -> uint32_t { return wave9::direct_draw_create_ex(g, c); });
    bind_route(g, Conv::Stdcall, "ddraw.dll", "DirectDrawEnumerateExA", 3u, [&g](Cpu& c) -> uint32_t { return wave9::direct_draw_enumerate_ex_a(g, c); });
    // ole32.dll (2)
    bind_route(g, Conv::Stdcall, "ole32.dll", "CLSIDFromProgID", 2u, [&g](Cpu& c) -> uint32_t { return wave9::clsid_from_prog_id(g, c); });
    bind_route(g, Conv::Stdcall, "ole32.dll", "OleLockRunning", 3u, [&g](Cpu& c) -> uint32_t { return wave9::ole_lock_running(g, c); });
    // oleaut32.dll (5): the names are bound here and their ordinals below
    bind_route(g, Conv::Stdcall, "oleaut32.dll", "SysStringByteLen", 1u, [&g](Cpu& c) -> uint32_t { return wave9::sys_string_byte_len(g, c); });
    bind_route(g, Conv::Stdcall, "oleaut32.dll", "LoadTypeLib", 2u, [&g](Cpu& c) -> uint32_t { return wave9::load_type_lib(g, c); });
    bind_route(g, Conv::Stdcall, "oleaut32.dll", "LoadRegTypeLib", 5u, [&g](Cpu& c) -> uint32_t { return wave9::load_reg_type_lib(g, c); });
    bind_route(g, Conv::Stdcall, "oleaut32.dll", "VarUI4FromStr", 4u, [&g](Cpu& c) -> uint32_t { return wave9::var_ui4_from_str(g, c); });
    bind_route(g, Conv::Stdcall, "oleaut32.dll", "OleCreateFontIndirect", 3u, [&g](Cpu& c) -> uint32_t { return wave9::ole_create_font_indirect(g, c); });
    bind_ordinal(g, "oleaut32.dll", 149, "SysStringByteLen");
    bind_ordinal(g, "oleaut32.dll", 161, "LoadTypeLib");
    bind_ordinal(g, "oleaut32.dll", 162, "LoadRegTypeLib");
    bind_ordinal(g, "oleaut32.dll", 277, "VarUI4FromStr");
    bind_ordinal(g, "oleaut32.dll", 420, "OleCreateFontIndirect");
    // msvcrt.dll (8, cdecl)
    bind_route(g, Conv::Cdecl, "msvcrt.dll", "_chdir", 1u, [&g](Cpu& c) -> uint32_t { return wave9::chdir_crt(g, c); });
    bind_route(g, Conv::Cdecl, "msvcrt.dll", "_chdrive", 1u, [&g](Cpu& c) -> uint32_t { return wave9::chdrive_crt(g, c); });
    bind_route(g, Conv::Cdecl, "msvcrt.dll", "_ltoa", 3u, [&g](Cpu& c) -> uint32_t { return wave9::ltoa_crt(g, c); });
    bind_route(g, Conv::Cdecl, "msvcrt.dll", "_fcvt", 5u, [&g, st](Cpu& c) -> uint32_t { return wave9::fcvt_crt(g, c, *st); });
    bind_route(g, Conv::Cdecl, "msvcrt.dll", "_gcvt", 4u, [&g](Cpu& c) -> uint32_t { return wave9::gcvt_crt(g, c); });
    bind_route(g, Conv::Cdecl, "msvcrt.dll", "_makepath", 5u, [&g](Cpu& c) -> uint32_t { return wave9::makepath_crt(g, c); });
    bind_route(g, Conv::Cdecl, "msvcrt.dll", "_heapmin", 0u, [](Cpu&) -> uint32_t { return wave9::heapmin_crt(); });
    bind_route(g, Conv::Cdecl, "msvcrt.dll", "_msize", 1u, [&g](Cpu& c) -> uint32_t { return wave9::msize_crt(g, c); });
}

}  // namespace x86
