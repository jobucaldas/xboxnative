// SPDX-License-Identifier: GPL-3.0-or-later
// Sweep #8 PE32 Win32 routes (issue #543): 105 exports that Guest::register_all() does not bind. They span advapi32,
// kernel32, user32, gdi32, shell32, ole32, comctl32, dbghelp, iphlpapi, psapi and dinput.
// register_wave8_routes() skips every name that is already bound, so a second call changes nothing.
//
// Stdcall argument counts come from the Wine headers in /usr/include/wine/windows. The contract test checks each one.
//
// Each route does one of these:
//  - Keeps real state: registered clipboard formats (IDs from 0xC000, at most 4096 names), and the DC background mode,
//    background color and text color that Guest::gdi_dcs already holds.
//  - Forwards to a route that is bound: RegCreateKeyA to RegCreateKeyExA, RegSetValueA to RegSetValueExA, GlobalFindAtomA
//    to GlobalFindAtomW, GetClassNameA to GetClassNameW, CreateAcceleratorTableA to CreateAcceleratorTableW, mouse_event
//    to SendInput, InvalidateRgn to InvalidateRect, CreateRectRgnIndirect to CreateRectRgn, and so on. The ANSI names are
//    widened (or narrowed) through a guest heap block, one byte per character, because no code page is modeled.
//  - Returns the fixed answer of this host: GetUserDefaultLangID is 0x0409, GetLogicalDriveStringsA lists C:\, GetCaretBlinkTime
//    is 530 ms, GetSystemPowerStatus reports AC power at 100 percent, GetProfileIntA returns nDefault because no profile exists.
//  - Fails closed with the Win32 error for the surface: ERROR_CALL_NOT_IMPLEMENTED where there is no backend (pipes, menus,
//    dialog templates, printing, drawing, DirectInput 3, COM class objects), and ERROR_INVALID_HANDLE where no handle of that
//    kind can exist here (toolhelp snapshots, metafiles and the HDROP of a drop).
//  - Checks every guest range before use. A range that ends past 4 GiB is refused, so a wrapped pointer fails.
//
// Known limits. SetMapMode, SetStretchBltMode, SetViewportOrgEx, SetWindowExtEx and the other mapping setters keep their state
// in x86_gdi_advapi_ws2.h, which this header cannot read. So GetMapMode, GetStretchBltMode, LPtoDP, DPtoLP and the window and
// viewport origin and extent routes fail closed rather than return a default that a setter may have changed. GlobalGetAtomNameA needs GlobalGetAtomNameW, which is
// not bound, so it fails with ERROR_CALL_NOT_IMPLEMENTED. GlobalFindAtomA searches the wide atom table. GlobalAddAtomA (Sweep
// #6) keeps a separate table, so an atom it adds is not found here. GetTextAlign reports the default because SetTextAlign
// (Sweep #4) always fails. SetRectRgn, OffsetRgn, GetRgnBox and CreateEllipticRgn have no region model and fail closed.
#pragma once
#include <algorithm>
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
namespace wave8 {

// Win32, COM and IP Helper codes (winerror.h, winbase.h, ntstatus.h, objbase.h).
constexpr uint32_t kErrInvalidHandle = 6u, kErrNotEnoughMemory = 8u, kErrNoAccess = 998u;
constexpr uint32_t kErrInvalidParameter = 87u, kErrInsufficientBuffer = 122u, kErrBadLength = 24u;
constexpr uint32_t kErrCallNotImplemented = 120u, kErrInvalidSid = 1337u;
constexpr uint32_t kHrNotImplemented = 0x80004001u, kHrInvalidArg = 0x80070057u, kHrOutOfMemory = 0x8007000Eu;

// Return values and DC defaults (winuser.h, wingdi.h, winreg.h, winbase.h).
constexpr uint32_t kGdiError = 0xFFFFFFFFu, kClrInvalid = 0xFFFFFFFFu, kSpError = 0xFFFFFFFFu;
constexpr uint32_t kBkOpaque = 2u, kR2CopyPen = 13u, kPolyFillAlternate = 1u, kObjDc = 3u, kCurrentProcess = 0xFFFFFFFFu;
constexpr uint32_t kTaLeftTopNoUpdateCp = 0u, kColorWhite = 0x00FFFFFFu, kCharExtraError = 0x80000000u, kRgnCopy = 5u;
constexpr uint32_t kKeyAllAccess = 0xF003Fu, kRegSz = 1u, kLangEnglishUs = 0x0409u, kCaretBlinkMs = 530u;
constexpr uint32_t kCosmeticPen = 0u, kPsTypeMask = 0x000F0000u, kPsStyleMask = 0x0Fu, kBsSolid = 0u;
constexpr uint32_t kGdiFontKind = 3u;  // GdiObject kind for fonts (x86_guest.h)

// Structure sizes on PE32 (winuser.h, wingdi.h, winbase.h, psapi.h): RECT, POINT, LOGBRUSH, SYSTEM_POWER_STATUS, INPUT
// (a 4-byte type and a 24-byte MOUSEINPUT), and PROCESS_MEMORY_COUNTERS.
constexpr uint32_t kRectSize = 16u, kPointSize = 8u, kLogBrushSize = 12u, kPowerStatusSize = 12u;
constexpr uint32_t kInputSize = 28u, kInputMouse = 0u, kPmcSize = 40u;
constexpr uint32_t kMaxNameChars = 255u, kMaxPathChars = 260u, kMaxTextChars = 0x8000u;
constexpr uint32_t kMaxBlock = 0x10000u;  // largest guest scratch block a route requests
constexpr uint32_t kMaxTableEntries = 4096u;  // clipboard formats, points per call, characters per call
constexpr uint32_t kClipboardFirst = 0xC000u;

// The route state: registered clipboard format names, folded to lower case, with their IDs.
struct State {
    std::map<std::string, uint32_t> clipboard_formats;
};

// Guest pointers are checked before use. A range that ends past 4 GiB is refused.
inline bool readable(const Memory& mem, uint32_t addr, uint32_t size) {
    return addr != 0 && size != 0 && uint64_t(addr) + size <= 0x100000000ull && mem.range_accessible(addr, size, PROT_R);
}
inline bool writable(const Memory& mem, uint32_t addr, uint32_t size) {
    return addr != 0 && size != 0 && uint64_t(addr) + size <= 0x100000000ull && mem.range_accessible(addr, size, PROT_W);
}

// Reads a NUL-terminated ANSI string of at most `max` bytes. False when it is unreadable, unterminated or too long.
inline bool read_ansi(Memory& mem, uint32_t p, uint32_t max, std::string& out) {
    out.clear();
    for (uint32_t i = 0; i <= max; ++i) {
        if (uint64_t(p) + i >= 0x100000000ull || !readable(mem, p + i, 1u)) return false;
        const uint8_t byte = mem.r8(p + i);
        if (byte == 0u) return true;
        if (i == max) return false;
        out.push_back(static_cast<char>(byte));
    }
    return false;
}

// The low byte of each of `units` UTF-16 units, which is the ANSI text when no code page is modeled.
inline std::string read_wide_as_ansi(Guest& g, uint32_t p, uint32_t units) {
    std::string out;
    for (uint32_t i = 0; i < units; ++i) out.push_back(static_cast<char>(static_cast<uint8_t>(g.mem.r(p + 2u * i, 2u) & 0xFFu)));
    return out;
}

// ASCII lower case, as in the C locale.
inline std::string fold(std::string s) {
    for (char& ch : s) {
        if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch + ('a' - 'A'));
    }
    return s;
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

// A DC query that returns a fixed default for a DC this host holds, and `failed` otherwise.
inline uint32_t dc_default(Guest& g, uint32_t hdc, uint32_t value, uint32_t failed) {
    return dc_known(g, hdc) ? value : bad_handle(g, failed);
}

// The stdcall dwords a forwarded call overwrites. They are restored when it returns, also on a throw, so the caller's frame
// is intact whatever the callee's arity.
struct StackSlots {
    Memory& mem;
    uint32_t esp;
    std::vector<uint32_t> saved;
    ~StackSlots() {
        for (uint32_t i = 0; i < saved.size(); ++i) mem.w32(esp + 4u + 4u * i, saved[i]);
    }
};

// Calls dll!name with the stdcall dwords `args` in place of the caller's stack slots. Empty when it is not bound.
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

// The return code of a route whose result is an error code (registry, IP Helper). Unbound is ERROR_CALL_NOT_IMPLEMENTED.
inline uint32_t forward_code(Guest& g, Cpu& c, const char* dll, const char* name, std::initializer_list<uint32_t> args) {
    const auto ret = call_route(g, c, dll, name, args);
    return ret ? *ret : kErrCallNotImplemented;
}

// ---- advapi32.dll ----

// RegCreateKeyA is RegCreateKeyExA with KEY_ALL_ACCESS and no class, options or security attributes.
inline uint32_t reg_create_key_a(Guest& g, Cpu& c) {
    return forward_code(g, c, "advapi32.dll", "RegCreateKeyExA",
                        {c.arg(0), c.arg(1), 0u, 0u, 0u, kKeyAllAccess, 0u, c.arg(2), 0u});
}

// RegSetValueA sets the default value of a REG_SZ key. It creates the named subkey first, when there is one.
inline uint32_t reg_set_value_a(Guest& g, Cpu& c) {
    std::string data, subkey;
    if (c.arg(2) != kRegSz || !read_ansi(g.mem, c.arg(3), kMaxTextChars, data)) return kErrInvalidParameter;
    if (c.arg(1) != 0u && !read_ansi(g.mem, c.arg(1), kMaxNameChars, subkey)) return kErrInvalidParameter;
    const uint32_t size = static_cast<uint32_t>(data.size() + 1u);
    const uint32_t key = c.arg(0), value = c.arg(3);
    if (subkey.empty()) return forward_code(g, c, "advapi32.dll", "RegSetValueExA", {key, 0u, 0u, kRegSz, value, size});
    const uint32_t slot = heap_block(g, 4u);
    if (!slot) return kErrNotEnoughMemory;
    const uint32_t opened = forward_code(g, c, "advapi32.dll", "RegCreateKeyExA",
                                         {key, c.arg(1), 0u, 0u, 0u, kKeyAllAccess, 0u, slot, 0u});
    uint32_t code = opened;
    if (opened == 0u) {
        const uint32_t child = g.mem.r32(slot);
        code = forward_code(g, c, "advapi32.dll", "RegSetValueExA", {child, 0u, 0u, kRegSz, value, size});
        forward_code(g, c, "advapi32.dll", "RegCloseKey", {child});
    }
    g.heap.release(slot);
    return code;
}

// IsTextUnicode is a heuristic that is not modeled, so the call reports no answer rather than guess.
inline uint32_t is_text_unicode(Guest& g, Cpu&) { return not_implemented(g); }

// Formats a SID as S-R-I-S... (sddl.h). The string is in a LocalAlloc block that the caller frees with LocalFree.
inline uint32_t convert_sid_to_string_sid_a(Guest& g, Cpu& c) {
    const uint32_t sid = c.arg(0), out = c.arg(1);
    if (!writable(g.mem, out, 4u)) return fail(g, kErrInvalidParameter);
    g.mem.w32(out, 0u);
    if (!readable(g.mem, sid, 8u)) return fail(g, kErrInvalidParameter);
    const uint32_t revision = g.mem.r8(sid), subs = g.mem.r8(sid + 1u);
    if (revision != 1u || subs > 15u) return fail(g, kErrInvalidSid);
    if (!readable(g.mem, sid, 8u + 4u * subs)) return fail(g, kErrInvalidParameter);
    uint64_t authority = 0u;
    for (uint32_t i = 0; i < 6u; ++i) authority = (authority << 8) | static_cast<uint64_t>(g.mem.r8(sid + 2u + i));
    char buf[64];
    if (authority < 0x100000000ull) {
        std::snprintf(buf, sizeof buf, "S-1-%llu", static_cast<unsigned long long>(authority));
    } else {
        std::snprintf(buf, sizeof buf, "S-1-0x%012llx", static_cast<unsigned long long>(authority));
    }
    std::string text(buf);
    for (uint32_t i = 0; i < subs; ++i) {
        std::snprintf(buf, sizeof buf, "-%u", static_cast<unsigned int>(g.mem.r32(sid + 8u + 4u * i)));
        text += buf;
    }
    const uint32_t size = static_cast<uint32_t>(text.size() + 1u);
    const uint32_t block = forward(g, c, "kernel32.dll", "LocalAlloc", {0u, size});  // LMEM_FIXED
    if (!block) return fail(g, kErrNotEnoughMemory);
    g.mem.write_bytes(block, text.c_str(), size);
    g.mem.w32(out, block);
    return 1u;
}

// SDDL parsing is not modeled. The output pointer is cleared, as a failed call leaves it.
inline uint32_t convert_sddl_a(Guest& g, Cpu& c) {
    if (writable(g.mem, c.arg(2), 4u)) g.mem.w32(c.arg(2), 0u);
    return not_implemented(g);
}

// ---- kernel32.dll ----

// CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS) returns a self-process snapshot (wave 4 enumerates it). No module
// snapshot exists, so Module32First/Next find no handle and every handle is invalid here.
inline uint32_t toolhelp_module(Guest& g) { return bad_handle(g); }

// VerLanguageNameA names 0x0409 only. Other languages are not modeled.
inline uint32_t ver_language_name_a(Guest& g, Cpu& c) {
    static const char kName[] = "English (United States)";
    const uint32_t lang = c.arg(0) & 0xFFFFu, out = c.arg(1), count = c.arg(2);
    if (lang != kLangEnglishUs) return not_implemented(g);
    const uint32_t need = static_cast<uint32_t>(sizeof kName);  // the name and its NUL
    if (count < need) return fail(g, kErrInsufficientBuffer);
    if (!writable(g.mem, out, need)) return fail(g, kErrInvalidParameter);
    g.mem.write_bytes(out, kName, need);
    return need - 1u;
}

// The drive map of this host holds C: only, so the list is "C:\" NUL and a final NUL.
inline uint32_t get_logical_drive_strings_a(Guest& g, Cpu& c) {
    static const char kDrives[] = {'C', ':', '\\', '\0', '\0'};
    const uint32_t count = c.arg(0), out = c.arg(1), need = 5u;
    if (count < need) return need;
    if (!writable(g.mem, out, need)) return fail(g, kErrInvalidParameter);
    g.mem.write_bytes(out, kDrives, need);
    return 4u;
}

// The atom is looked up through GlobalFindAtomW, which holds the table. Integer atoms are passed through.
inline uint32_t global_find_atom_a(Guest& g, Cpu& c) {
    const uint32_t p = c.arg(0);
    if (p == 0u || (p & 0xFFFF0000u) == 0u) return forward(g, c, "kernel32.dll", "GlobalFindAtomW", {p});
    std::string name;
    if (!read_ansi(g.mem, p, kMaxNameChars, name)) return fail(g, kErrInvalidParameter);
    const uint32_t wide = put_wide(g, name);
    if (!wide) return fail(g, kErrNotEnoughMemory);
    const uint32_t atom = forward(g, c, "kernel32.dll", "GlobalFindAtomW", {wide});
    g.heap.release(wide);
    return atom;
}

// The name is read through GlobalGetAtomNameW. That route is not bound, so this fails until it is.
inline uint32_t global_get_atom_name_a(Guest& g, Cpu& c) {
    const uint32_t out = c.arg(1), count = c.arg(2);
    if (!bound(g, "kernel32.dll", "GlobalGetAtomNameW")) return not_implemented(g);
    if (count == 0u || count > kMaxTableEntries || !writable(g.mem, out, count)) return fail(g, kErrInvalidParameter);
    const uint32_t wide = heap_block(g, count * 2u);
    if (!wide) return fail(g, kErrNotEnoughMemory);
    const uint32_t raw = forward(g, c, "kernel32.dll", "GlobalGetAtomNameW", {c.arg(0), wide, count});
    const uint32_t n = std::min(raw, count - 1u);
    const std::string text = read_wide_as_ansi(g, wide, n);
    g.mem.write_bytes(out, text.c_str(), n + 1u);
    g.heap.release(wide);
    return n;
}

// AC line online, high battery at 100 percent, and unknown battery times.
inline uint32_t get_system_power_status(Guest& g, Cpu& c) {
    const uint32_t p = c.arg(0);
    if (!writable(g.mem, p, kPowerStatusSize)) return fail(g, kErrInvalidParameter);
    g.mem.w8(p, static_cast<uint8_t>(1u));
    g.mem.w8(p + 1u, static_cast<uint8_t>(1u));
    g.mem.w8(p + 2u, static_cast<uint8_t>(100u));
    g.mem.w8(p + 3u, static_cast<uint8_t>(0u));
    g.mem.w32(p + 4u, 0xFFFFFFFFu);
    g.mem.w32(p + 8u, 0xFFFFFFFFu);
    return 1u;
}

// Named pipes have no backend, so CreateNamedPipeA never opens a handle.
inline uint32_t create_named_pipe_a(Guest& g) { return fail(g, kErrCallNotImplemented, 0xFFFFFFFFu); }

// ---- user32.dll ----

// A clipboard format name is registered once. Its ID is 0xC000 plus the count of names before it, up to 4096 names.
inline uint32_t register_clipboard_format_a(Guest& g, Cpu& c, State& st) {
    std::string name;
    if (!read_ansi(g.mem, c.arg(0), kMaxNameChars, name) || name.empty()) return fail(g, kErrInvalidParameter);
    const std::string key = fold(name);
    const auto found = st.clipboard_formats.find(key);
    if (found != st.clipboard_formats.end()) {
        g.set_last_error(0u);
        return found->second;
    }
    if (st.clipboard_formats.size() >= kMaxTableEntries) return fail(g, kErrNotEnoughMemory);
    const uint32_t id = kClipboardFirst + static_cast<uint32_t>(st.clipboard_formats.size());
    st.clipboard_formats.emplace(key, id);
    g.set_last_error(0u);
    return id;
}

// Window class names are read through GetClassNameW, so both encodings report the same name.
inline uint32_t get_class_name_a(Guest& g, Cpu& c) {
    const uint32_t out = c.arg(1), count = c.arg(2);
    if (count == 0u) return 0u;
    if (count > kMaxTableEntries || !writable(g.mem, out, count)) return fail(g, kErrInvalidParameter);
    const uint32_t wide = heap_block(g, count * 2u);
    if (!wide) return fail(g, kErrNotEnoughMemory);
    const uint32_t raw = forward(g, c, "user32.dll", "GetClassNameW", {c.arg(0), wide, count});
    const uint32_t n = std::min(raw, count - 1u);
    const std::string text = read_wide_as_ansi(g, wide, n);
    g.mem.write_bytes(out, text.c_str(), n + 1u);
    g.heap.release(wide);
    return n;
}

// No region is modeled, so the whole client area is invalidated. That covers the region, and it is exact for a NULL region.
inline uint32_t invalidate_rgn(Guest& g, Cpu& c) { return forward(g, c, "user32.dll", "InvalidateRect", {c.arg(0), 0u, c.arg(2)}); }

// ACCEL has the same layout in both encodings, so the table is the wide route's table.
inline uint32_t create_accelerator_table_a(Guest& g, Cpu& c) {
    return forward(g, c, "user32.dll", "CreateAcceleratorTableW", {c.arg(0), c.arg(1)});
}

// mouse_event(dwFlags, dx, dy, dwData, dwExtraInfo) is SendInput with one INPUT whose MOUSEINPUT carries the same values.
// INPUT is type (+0), dx (+4), dy (+8), mouseData (+12), dwFlags (+16), time (+20) and dwExtraInfo (+24), 28 bytes in all.
inline uint32_t mouse_event(Guest& g, Cpu& c) {
    const uint32_t input = heap_block(g, kInputSize);
    if (!input) return fail(g, kErrNotEnoughMemory);
    g.mem.w32(input, kInputMouse);
    g.mem.w32(input + 4u, c.arg(1));
    g.mem.w32(input + 8u, c.arg(2));
    g.mem.w32(input + 12u, c.arg(3));
    g.mem.w32(input + 16u, c.arg(0));
    g.mem.w32(input + 20u, 0u);
    g.mem.w32(input + 24u, c.arg(4));
    forward(g, c, "user32.dll", "SendInput", {1u, input, kInputSize});
    g.heap.release(input);
    return 0u;
}

// No keyboard layout is modeled, so the character has no virtual key. -1 is the failure value.
inline uint32_t vk_key_scan_a(Guest& g) { return fail(g, kErrCallNotImplemented, 0xFFFFFFFFu); }

// The message is the same structure in both encodings, so the wide route handles it.
inline uint32_t is_dialog_message_a(Guest& g, Cpu& c) { return forward(g, c, "user32.dll", "IsDialogMessageW", {c.arg(0), c.arg(1)}); }

// Parses a control's text as Windows does: blanks, an optional minus when signed, decimal digits, and trailing blanks.
inline bool parse_int(const std::string& s, bool is_signed, uint32_t& out) {
    const auto blank = [](char ch) { return ch == ' ' || (ch >= '\t' && ch <= '\r'); };
    size_t i = 0;
    while (i < s.size() && blank(s[i])) ++i;
    bool negative = false;
    if (is_signed && i < s.size() && s[i] == '-') {
        negative = true;
        ++i;
    }
    uint64_t value = 0u;
    size_t digits = 0;
    for (; i < s.size() && s[i] >= '0' && s[i] <= '9'; ++i, ++digits) {
        value = value * 10u + static_cast<uint64_t>(s[i] - '0');
        if (value > 0xFFFFFFFFull) return false;
    }
    if (digits == 0) return false;
    while (i < s.size() && blank(s[i])) ++i;
    if (i != s.size()) return false;
    if (negative && value > 0x80000000ull) return false;
    if (!negative && is_signed && value > 0x7FFFFFFFull) return false;
    const uint32_t magnitude = static_cast<uint32_t>(value);
    out = negative ? 0u - magnitude : magnitude;
    return true;
}

// The control text is read through GetDlgItemTextA and parsed. A failed parse sets *lpTranslated to FALSE and returns 0.
inline uint32_t get_dlg_item_int(Guest& g, Cpu& c) {
    const uint32_t translated = c.arg(2);
    const bool is_signed = c.arg(3) != 0u;
    const uint32_t buf = heap_block(g, 128u);
    if (!buf) return fail(g, kErrNotEnoughMemory);
    const uint32_t copied = forward(g, c, "user32.dll", "GetDlgItemTextA", {c.arg(0), c.arg(1), buf, 128u});
    std::string text;
    uint32_t value = 0u;
    const bool ok = copied != 0u && read_ansi(g.mem, buf, 127u, text) && parse_int(text, is_signed, value);
    g.heap.release(buf);
    if (translated != 0u && writable(g.mem, translated, 4u)) g.mem.w32(translated, ok ? 1u : 0u);
    return ok ? value : 0u;
}

// The character is advanced by one byte. The code page is single-byte, so there are no lead bytes to skip.
inline uint32_t char_next_a(Guest& g, Cpu& c) {
    const uint32_t p = c.arg(0);
    if (!readable(g.mem, p, 1u) || p == 0xFFFFFFFFu || g.mem.r8(p) == 0u) return p;
    return p + 1u;
}

// ---- gdi32.dll ----

// The DC's background mode, or the default when the DC has no entry in the guest table.
inline uint32_t get_bk_mode(Guest& g, Cpu& c) {
    const uint32_t hdc = c.arg(0);
    if (!dc_known(g, hdc)) return bad_handle(g);
    const auto dc = g.gdi_dcs.find(hdc);
    return dc == g.gdi_dcs.end() ? kBkOpaque : static_cast<uint32_t>(dc->second.bk_mode);
}

// The DC's background color, or white when the DC has no entry in the guest table.
inline uint32_t get_bk_color(Guest& g, Cpu& c) {
    const uint32_t hdc = c.arg(0);
    if (!dc_known(g, hdc)) return bad_handle(g, kClrInvalid);
    const auto dc = g.gdi_dcs.find(hdc);
    return dc == g.gdi_dcs.end() ? kColorWhite : dc->second.bk_color;
}

// The DC's text color, or black when the DC has no entry in the guest table.
inline uint32_t get_text_color(Guest& g, Cpu& c) {
    const uint32_t hdc = c.arg(0);
    if (!dc_known(g, hdc)) return bad_handle(g, kClrInvalid);
    const auto dc = g.gdi_dcs.find(hdc);
    return dc == g.gdi_dcs.end() ? 0u : dc->second.text_color;
}

// The face of the font selected into the DC. A DC with no such font has no face to report.
inline uint32_t get_text_face_a(Guest& g, Cpu& c) {
    const uint32_t hdc = c.arg(0), count = c.arg(1), out = c.arg(2);
    if (!dc_known(g, hdc)) return bad_handle(g);
    const auto dc = g.gdi_dcs.find(hdc);
    if (dc == g.gdi_dcs.end()) return not_implemented(g);
    const auto font = g.gdi_objects.find(dc->second.font);
    if (font == g.gdi_objects.end() || font->second.kind != kGdiFontKind || font->second.face.empty()) return not_implemented(g);
    std::string face;
    for (char16_t unit : font->second.face) face.push_back(static_cast<char>(static_cast<uint8_t>(unit & 0xFFu)));
    const uint32_t need = static_cast<uint32_t>(face.size() + 1u);  // the name and its NUL
    if (out == 0u) return need;
    const uint32_t chars = std::min(count, need);
    if (chars == 0u) return 0u;
    if (!writable(g.mem, out, chars)) return fail(g, kErrInvalidParameter);
    const std::string text = face.substr(0, chars - 1u);
    g.mem.write_bytes(out, text.c_str(), chars);
    return chars;
}

// Zeroes an output structure the guest can write, so a failed call never leaves stale bytes behind. A bad pointer is skipped.
inline void zero_out(Guest& g, uint32_t out, uint32_t size) {
    if (!writable(g.mem, out, size)) return;
    const std::vector<uint8_t> zero(size, 0u);
    g.mem.write_bytes(out, zero.data(), size);
}

// A cosmetic solid pen is CreatePen. Geometric, styled and brush-based pens are not modeled.
inline uint32_t ext_create_pen(Guest& g, Cpu& c) {
    const uint32_t style = c.arg(0), width = c.arg(1), brush = c.arg(2);
    if ((style & kPsTypeMask) != kCosmeticPen || c.arg(3) != 0u || !readable(g.mem, brush, kLogBrushSize)) {
        return not_implemented(g);
    }
    if (g.mem.r32(brush) != kBsSolid) return not_implemented(g);
    return forward(g, c, "gdi32.dll", "CreatePen", {style & kPsStyleMask, width, g.mem.r32(brush + 4u)});
}

// The rectangle is read from the guest and made by CreateRectRgn.
inline uint32_t create_rect_rgn_indirect(Guest& g, Cpu& c) {
    const uint32_t rc = c.arg(0);
    if (!readable(g.mem, rc, kRectSize)) return fail(g, kErrInvalidParameter);
    const uint32_t left = g.mem.r32(rc), top = g.mem.r32(rc + 4u), right = g.mem.r32(rc + 8u), bottom = g.mem.r32(rc + 12u);
    return forward(g, c, "gdi32.dll", "CreateRectRgn", {left, top, right, bottom});
}

// A live DC is OBJ_DC. Any other known object (a pen, brush, font or bitmap) has no type model here, and an unknown handle is invalid.
inline uint32_t get_object_type(Guest& g, Cpu& c) {
    const uint32_t h = c.arg(0);
    if (dc_known(g, h)) return kObjDc;
    return g.gdi_objects.count(h) ? not_implemented(g) : bad_handle(g);
}

// The font path is widened and passed to AddFontResourceW.
inline uint32_t add_font_resource_a(Guest& g, Cpu& c) {
    std::string path;
    if (!read_ansi(g.mem, c.arg(0), kMaxPathChars, path)) return fail(g, kErrInvalidParameter);
    const uint32_t wide = put_wide(g, path);
    if (!wide) return fail(g, kErrNotEnoughMemory);
    const uint32_t count = forward(g, c, "gdi32.dll", "AddFontResourceW", {wide});
    g.heap.release(wide);
    return count;
}

// A polyline is LineTo for each point, so the current position follows LineTo.
inline uint32_t polyline_to(Guest& g, Cpu& c) {
    const uint32_t hdc = c.arg(0), points = c.arg(1), count = c.arg(2);
    if (!dc_known(g, hdc)) return bad_handle(g);
    if (count == 0u || count > kMaxTableEntries) return fail(g, kErrInvalidParameter);
    if (!readable(g.mem, points, count * kPointSize)) return fail(g, kErrNoAccess);
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t x = g.mem.r32(points + kPointSize * i), y = g.mem.r32(points + kPointSize * i + 4u);
        if (forward(g, c, "gdi32.dll", "LineTo", {hdc, x, y}) == 0u) return 0u;
    }
    return 1u;
}

// ExtSelectClipRgn with RGN_COPY is SelectClipRgn. The other modes need a clip model that is not here.
inline uint32_t ext_select_clip_rgn(Guest& g, Cpu& c) {
    if (c.arg(2) != kRgnCopy) return no_state(g, c.arg(0));
    return forward(g, c, "gdi32.dll", "SelectClipRgn", {c.arg(0), c.arg(1)});
}

// Metafile handles are never minted here: CreateMetaFileA fails and the other creators are not bound. A metafile handle is invalid.
inline uint32_t metafile_bad(Guest& g) { return bad_handle(g); }

// ---- shell32.dll, ole32.dll, comctl32.dll, dbghelp.dll, iphlpapi.dll, psapi.dll, dinput.dll ----

// No HDROP is minted: DragQueryFileA is a stub, so a drop handle never exists.
inline uint32_t drag_query_point(Guest& g) { return bad_handle(g); }

// The GUID is written as {XXXXXXXX-XXXX-XXXX-XXXX-XXXXXXXXXXXX} in upper case, in a CoTaskMemAlloc block.
inline uint32_t string_from_clsid(Guest& g, Cpu& c) {
    const uint32_t id = c.arg(0), out = c.arg(1);
    if (!writable(g.mem, out, 4u)) return kHrInvalidArg;
    g.mem.w32(out, 0u);
    if (!readable(g.mem, id, 16u)) return kHrInvalidArg;
    char text[48];
    std::snprintf(text, sizeof text, "{%08X-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X}",
                  static_cast<unsigned int>(g.mem.r32(id)), static_cast<unsigned int>(g.mem.r(id + 4u, 2u)),
                  static_cast<unsigned int>(g.mem.r(id + 6u, 2u)), static_cast<unsigned int>(g.mem.r8(id + 8u)),
                  static_cast<unsigned int>(g.mem.r8(id + 9u)), static_cast<unsigned int>(g.mem.r8(id + 10u)),
                  static_cast<unsigned int>(g.mem.r8(id + 11u)), static_cast<unsigned int>(g.mem.r8(id + 12u)),
                  static_cast<unsigned int>(g.mem.r8(id + 13u)), static_cast<unsigned int>(g.mem.r8(id + 14u)),
                  static_cast<unsigned int>(g.mem.r8(id + 15u)));
    const uint32_t units = static_cast<uint32_t>(std::strlen(text)) + 1u;
    const uint32_t bytes = units * 2u;
    const uint32_t block = forward(g, c, "ole32.dll", "CoTaskMemAlloc", {bytes});
    if (!block) return kHrOutOfMemory;
    std::vector<uint8_t> wide(bytes, 0u);
    for (uint32_t i = 0; i + 1u < units; ++i) wide[2u * i] = static_cast<uint8_t>(text[i]);
    g.mem.write_bytes(block, wide.data(), bytes);
    g.mem.w32(out, block);
    return 0u;
}

// Class objects are not served, so the call reports E_NOTIMPL and clears the output pointer.
inline uint32_t co_get_class_object(Guest& g, Cpu& c) {
    if (!writable(g.mem, c.arg(4), 4u)) return kHrInvalidArg;
    g.mem.w32(c.arg(4), 0u);
    return kHrNotImplemented;
}

// The IP Helper calls report their error as the return code. No adapter table is modeled.
inline uint32_t adapters_info_route(Guest& g, Cpu& c) {
    if (!writable(g.mem, c.arg(1), 4u)) return kErrInvalidParameter;
    return kErrCallNotImplemented;
}

// Only the current-process pseudo-handle is accepted, because no other process is modeled. The counters are zeroed, and cb
// is the caller's size, which the call only checks.
inline uint32_t get_process_memory_info(Guest& g, Cpu& c) {
    const uint32_t process = c.arg(0), counters = c.arg(1), cb = c.arg(2);
    if (process != kCurrentProcess) return bad_handle(g);
    if (cb < kPmcSize) return fail(g, kErrBadLength);
    if (!writable(g.mem, counters, kPmcSize)) return fail(g, kErrInvalidParameter);
    for (uint32_t off = 4u; off < kPmcSize; off += 4u) g.mem.w32(counters + off, 0u);
    return 1u;
}

// DirectInput 3 is not served. The output pointer is cleared and the call reports E_NOTIMPL.
inline uint32_t direct_input_create_a(Guest& g, Cpu& c) {
    if (!writable(g.mem, c.arg(2), 4u)) return kHrInvalidArg;
    g.mem.w32(c.arg(2), 0u);
    return kHrNotImplemented;
}

// Binds `name` in dll unless it is already bound. A bound name is left as it is.
inline void bind_route(Guest& g, const char* dll, const char* name, unsigned argc, std::function<uint32_t(Cpu&)> fn) {
    if (g.reg.map.count({std::string(dll), Registry::key_sym(name)})) return;
    g.reg.add(dll, name, Conv::Stdcall, argc, std::move(fn));
}

}  // namespace wave8

// Registers the 105 route names with their stdcall slot counts. Names that are already bound are skipped.
inline void register_wave8_routes(Guest& g) {
    auto st = std::make_shared<wave8::State>();

    // advapi32.dll (5)
    wave8::bind_route(g, "advapi32.dll", "RegCreateKeyA", 3u, [&g](Cpu& c) -> uint32_t { return wave8::reg_create_key_a(g, c); });
    wave8::bind_route(g, "advapi32.dll", "RegSetValueA", 5u, [&g](Cpu& c) -> uint32_t { return wave8::reg_set_value_a(g, c); });
    wave8::bind_route(g, "advapi32.dll", "IsTextUnicode", 3u, [&g](Cpu& c) -> uint32_t { return wave8::is_text_unicode(g, c); });
    wave8::bind_route(g, "advapi32.dll", "ConvertSidToStringSidA", 2u, [&g](Cpu& c) -> uint32_t { return wave8::convert_sid_to_string_sid_a(g, c); });
    wave8::bind_route(g, "advapi32.dll", "ConvertStringSecurityDescriptorToSecurityDescriptorA", 4u, [&g](Cpu& c) -> uint32_t { return wave8::convert_sddl_a(g, c); });
    // kernel32.dll (14)
    wave8::bind_route(g, "kernel32.dll", "Module32First", 2u, [&g](Cpu&) -> uint32_t { return wave8::toolhelp_module(g); });
    wave8::bind_route(g, "kernel32.dll", "Module32Next", 2u, [&g](Cpu&) -> uint32_t { return wave8::toolhelp_module(g); });
    wave8::bind_route(g, "kernel32.dll", "GetUserDefaultLangID", 0u, [](Cpu&) -> uint32_t { return wave8::kLangEnglishUs; });
    wave8::bind_route(g, "kernel32.dll", "VerLanguageNameA", 3u, [&g](Cpu& c) -> uint32_t { return wave8::ver_language_name_a(g, c); });
    wave8::bind_route(g, "kernel32.dll", "GetLogicalDriveStringsA", 2u, [&g](Cpu& c) -> uint32_t { return wave8::get_logical_drive_strings_a(g, c); });
    wave8::bind_route(g, "kernel32.dll", "EnumResourceLanguagesA", 5u, [&g](Cpu&) -> uint32_t { return wave8::not_implemented(g); });
    wave8::bind_route(g, "kernel32.dll", "EnumResourceTypesA", 3u, [&g](Cpu&) -> uint32_t { return wave8::not_implemented(g); });
    wave8::bind_route(g, "kernel32.dll", "GetProfileIntA", 3u, [](Cpu& c) -> uint32_t { return c.arg(2); });
    wave8::bind_route(g, "kernel32.dll", "SearchPathA", 6u, [&g](Cpu&) -> uint32_t { return wave8::not_implemented(g); });
    wave8::bind_route(g, "kernel32.dll", "GlobalFindAtomA", 1u, [&g](Cpu& c) -> uint32_t { return wave8::global_find_atom_a(g, c); });
    wave8::bind_route(g, "kernel32.dll", "GlobalGetAtomNameA", 3u, [&g](Cpu& c) -> uint32_t { return wave8::global_get_atom_name_a(g, c); });
    wave8::bind_route(g, "kernel32.dll", "GetSystemPowerStatus", 1u, [&g](Cpu& c) -> uint32_t { return wave8::get_system_power_status(g, c); });
    wave8::bind_route(g, "kernel32.dll", "CreateNamedPipeA", 8u, [&g](Cpu&) -> uint32_t { return wave8::create_named_pipe_a(g); });
    wave8::bind_route(g, "kernel32.dll", "DisconnectNamedPipe", 1u, [&g](Cpu&) -> uint32_t { return wave8::not_implemented(g); });
    // user32.dll (15)
    wave8::bind_route(g, "user32.dll", "RegisterClipboardFormatA", 1u, [&g, st](Cpu& c) -> uint32_t { return wave8::register_clipboard_format_a(g, c, *st); });
    wave8::bind_route(g, "user32.dll", "AttachThreadInput", 3u, [&g](Cpu&) -> uint32_t { return wave8::not_implemented(g); });
    wave8::bind_route(g, "user32.dll", "GetClassNameA", 3u, [&g](Cpu& c) -> uint32_t { return wave8::get_class_name_a(g, c); });
    wave8::bind_route(g, "user32.dll", "InvalidateRgn", 3u, [&g](Cpu& c) -> uint32_t { return wave8::invalidate_rgn(g, c); });
    wave8::bind_route(g, "user32.dll", "GetMenuItemInfoA", 4u, [&g](Cpu&) -> uint32_t { return wave8::not_implemented(g); });
    wave8::bind_route(g, "user32.dll", "InsertMenuItemA", 4u, [&g](Cpu&) -> uint32_t { return wave8::not_implemented(g); });
    wave8::bind_route(g, "user32.dll", "CreateAcceleratorTableA", 2u, [&g](Cpu& c) -> uint32_t { return wave8::create_accelerator_table_a(g, c); });
    wave8::bind_route(g, "user32.dll", "mouse_event", 5u, [&g](Cpu& c) -> uint32_t { return wave8::mouse_event(g, c); });
    wave8::bind_route(g, "user32.dll", "GetCaretBlinkTime", 0u, [](Cpu&) -> uint32_t { return wave8::kCaretBlinkMs; });
    wave8::bind_route(g, "user32.dll", "VkKeyScanA", 1u, [&g](Cpu&) -> uint32_t { return wave8::vk_key_scan_a(g); });
    wave8::bind_route(g, "user32.dll", "IsDialogMessageA", 2u, [&g](Cpu& c) -> uint32_t { return wave8::is_dialog_message_a(g, c); });
    wave8::bind_route(g, "user32.dll", "CreateDialogIndirectParamA", 5u, [&g](Cpu&) -> uint32_t { return wave8::not_implemented(g); });
    wave8::bind_route(g, "user32.dll", "GetDlgItemInt", 4u, [&g](Cpu& c) -> uint32_t { return wave8::get_dlg_item_int(g, c); });
    wave8::bind_route(g, "user32.dll", "DrawFrameControl", 4u, [&g](Cpu& c) -> uint32_t { return wave8::no_state(g, c.arg(0)); });
    wave8::bind_route(g, "user32.dll", "CharNextA", 1u, [&g](Cpu& c) -> uint32_t { return wave8::char_next_a(g, c); });
    // gdi32.dll (58)
    wave8::bind_route(g, "gdi32.dll", "GetMapMode", 1u, [&g](Cpu& c) -> uint32_t { return wave8::no_state(g, c.arg(0)); });
    wave8::bind_route(g, "gdi32.dll", "AddFontResourceA", 1u, [&g](Cpu& c) -> uint32_t { return wave8::add_font_resource_a(g, c); });
    wave8::bind_route(g, "gdi32.dll", "Rectangle", 5u, [&g](Cpu& c) -> uint32_t { return wave8::no_state(g, c.arg(0)); });
    wave8::bind_route(g, "gdi32.dll", "Ellipse", 5u, [&g](Cpu& c) -> uint32_t { return wave8::no_state(g, c.arg(0)); });
    wave8::bind_route(g, "gdi32.dll", "GetBkMode", 1u, [&g](Cpu& c) -> uint32_t { return wave8::get_bk_mode(g, c); });
    wave8::bind_route(g, "gdi32.dll", "GetBkColor", 1u, [&g](Cpu& c) -> uint32_t { return wave8::get_bk_color(g, c); });
    wave8::bind_route(g, "gdi32.dll", "GetTextColor", 1u, [&g](Cpu& c) -> uint32_t { return wave8::get_text_color(g, c); });
    wave8::bind_route(g, "gdi32.dll", "GetTextAlign", 1u, [&g](Cpu& c) -> uint32_t { return wave8::dc_default(g, c.arg(0), wave8::kTaLeftTopNoUpdateCp, wave8::kGdiError); });
    wave8::bind_route(g, "gdi32.dll", "GetCurrentPositionEx", 2u, [&g](Cpu& c) -> uint32_t { wave8::zero_out(g, c.arg(1), 8u); return wave8::no_state(g, c.arg(0)); });
    wave8::bind_route(g, "gdi32.dll", "GetWindowOrgEx", 2u, [&g](Cpu& c) -> uint32_t { wave8::zero_out(g, c.arg(1), 8u); return wave8::no_state(g, c.arg(0)); });
    wave8::bind_route(g, "gdi32.dll", "GetWindowExtEx", 2u, [&g](Cpu& c) -> uint32_t { wave8::zero_out(g, c.arg(1), 8u); return wave8::no_state(g, c.arg(0)); });
    wave8::bind_route(g, "gdi32.dll", "GetViewportOrgEx", 2u, [&g](Cpu& c) -> uint32_t { wave8::zero_out(g, c.arg(1), 8u); return wave8::no_state(g, c.arg(0)); });
    wave8::bind_route(g, "gdi32.dll", "GetViewportExtEx", 2u, [&g](Cpu& c) -> uint32_t { wave8::zero_out(g, c.arg(1), 8u); return wave8::no_state(g, c.arg(0)); });
    wave8::bind_route(g, "gdi32.dll", "GetClipRgn", 2u, [&g](Cpu& c) -> uint32_t { return wave8::no_state(g, c.arg(0), wave8::kGdiError); });
    wave8::bind_route(g, "gdi32.dll", "GetRgnBox", 2u, [&g](Cpu& c) -> uint32_t { wave8::zero_out(g, c.arg(1), 16u); return wave8::not_implemented(g); });
    wave8::bind_route(g, "gdi32.dll", "CreateRectRgnIndirect", 1u, [&g](Cpu& c) -> uint32_t { return wave8::create_rect_rgn_indirect(g, c); });
    wave8::bind_route(g, "gdi32.dll", "CreateEllipticRgn", 4u, [&g](Cpu&) -> uint32_t { return wave8::not_implemented(g); });
    wave8::bind_route(g, "gdi32.dll", "SetRectRgn", 5u, [&g](Cpu&) -> uint32_t { return wave8::not_implemented(g); });
    wave8::bind_route(g, "gdi32.dll", "OffsetRgn", 3u, [&g](Cpu&) -> uint32_t { return wave8::not_implemented(g); });
    wave8::bind_route(g, "gdi32.dll", "OffsetClipRgn", 3u, [&g](Cpu& c) -> uint32_t { return wave8::no_state(g, c.arg(0)); });
    wave8::bind_route(g, "gdi32.dll", "ExtSelectClipRgn", 3u, [&g](Cpu& c) -> uint32_t { return wave8::ext_select_clip_rgn(g, c); });
    wave8::bind_route(g, "gdi32.dll", "SetROP2", 2u, [&g](Cpu& c) -> uint32_t { return wave8::no_state(g, c.arg(0)); });
    wave8::bind_route(g, "gdi32.dll", "GetROP2", 1u, [&g](Cpu& c) -> uint32_t { return wave8::dc_default(g, c.arg(0), wave8::kR2CopyPen, 0u); });
    wave8::bind_route(g, "gdi32.dll", "SetPolyFillMode", 2u, [&g](Cpu& c) -> uint32_t { return wave8::no_state(g, c.arg(0)); });
    wave8::bind_route(g, "gdi32.dll", "GetPolyFillMode", 1u, [&g](Cpu& c) -> uint32_t { return wave8::dc_default(g, c.arg(0), wave8::kPolyFillAlternate, 0u); });
    wave8::bind_route(g, "gdi32.dll", "SetTextCharacterExtra", 2u, [&g](Cpu& c) -> uint32_t { return wave8::no_state(g, c.arg(0), wave8::kCharExtraError); });
    wave8::bind_route(g, "gdi32.dll", "SetTextJustification", 3u, [&g](Cpu& c) -> uint32_t { return wave8::no_state(g, c.arg(0)); });
    wave8::bind_route(g, "gdi32.dll", "GetStretchBltMode", 1u, [&g](Cpu& c) -> uint32_t { return wave8::no_state(g, c.arg(0)); });
    wave8::bind_route(g, "gdi32.dll", "GetObjectType", 1u, [&g](Cpu& c) -> uint32_t { return wave8::get_object_type(g, c); });
    wave8::bind_route(g, "gdi32.dll", "GetNearestColor", 2u, [&g](Cpu& c) -> uint32_t {
        return wave8::dc_known(g, c.arg(0)) ? (c.arg(1) & 0x00FFFFFFu) : wave8::bad_handle(g, wave8::kClrInvalid);
    });
    wave8::bind_route(g, "gdi32.dll", "SetWindowOrgEx", 4u, [&g](Cpu& c) -> uint32_t { wave8::zero_out(g, c.arg(3), 8u); return wave8::no_state(g, c.arg(0)); });
    wave8::bind_route(g, "gdi32.dll", "OffsetWindowOrgEx", 4u, [&g](Cpu& c) -> uint32_t { wave8::zero_out(g, c.arg(3), 8u); return wave8::no_state(g, c.arg(0)); });
    wave8::bind_route(g, "gdi32.dll", "SetBrushOrgEx", 4u, [&g](Cpu& c) -> uint32_t { wave8::zero_out(g, c.arg(3), 8u); return wave8::no_state(g, c.arg(0)); });
    wave8::bind_route(g, "gdi32.dll", "LPtoDP", 3u, [&g](Cpu& c) -> uint32_t { return wave8::no_state(g, c.arg(0)); });
    wave8::bind_route(g, "gdi32.dll", "DPtoLP", 3u, [&g](Cpu& c) -> uint32_t { return wave8::no_state(g, c.arg(0)); });
    wave8::bind_route(g, "gdi32.dll", "ExtCreatePen", 5u, [&g](Cpu& c) -> uint32_t { return wave8::ext_create_pen(g, c); });
    wave8::bind_route(g, "gdi32.dll", "CreateHatchBrush", 2u, [&g](Cpu&) -> uint32_t { return wave8::not_implemented(g); });
    wave8::bind_route(g, "gdi32.dll", "CreateDIBPatternBrushPt", 2u, [&g](Cpu&) -> uint32_t { return wave8::not_implemented(g); });
    wave8::bind_route(g, "gdi32.dll", "EnumFontFamiliesExA", 5u, [&g](Cpu&) -> uint32_t { return wave8::not_implemented(g); });
    wave8::bind_route(g, "gdi32.dll", "GetTextFaceA", 3u, [&g](Cpu& c) -> uint32_t { return wave8::get_text_face_a(g, c); });
    wave8::bind_route(g, "gdi32.dll", "GetCharWidthA", 4u, [&g](Cpu& c) -> uint32_t {
        return wave8::forward(g, c, "gdi32.dll", "GetCharWidth32A", {c.arg(0), c.arg(1), c.arg(2), c.arg(3)});
    });
    wave8::bind_route(g, "gdi32.dll", "PolyDraw", 4u, [&g](Cpu& c) -> uint32_t { return wave8::no_state(g, c.arg(0)); });
    wave8::bind_route(g, "gdi32.dll", "PolylineTo", 3u, [&g](Cpu& c) -> uint32_t { return wave8::polyline_to(g, c); });
    wave8::bind_route(g, "gdi32.dll", "PolyBezierTo", 3u, [&g](Cpu& c) -> uint32_t { return wave8::no_state(g, c.arg(0)); });
    wave8::bind_route(g, "gdi32.dll", "ArcTo", 9u, [&g](Cpu& c) -> uint32_t { return wave8::no_state(g, c.arg(0)); });
    wave8::bind_route(g, "gdi32.dll", "SetArcDirection", 2u, [&g](Cpu& c) -> uint32_t { return wave8::no_state(g, c.arg(0)); });
    wave8::bind_route(g, "gdi32.dll", "SetMapperFlags", 2u, [&g](Cpu& c) -> uint32_t { return wave8::no_state(g, c.arg(0), wave8::kGdiError); });
    wave8::bind_route(g, "gdi32.dll", "SetColorAdjustment", 2u, [&g](Cpu& c) -> uint32_t { return wave8::no_state(g, c.arg(0)); });
    wave8::bind_route(g, "gdi32.dll", "SelectClipPath", 2u, [&g](Cpu& c) -> uint32_t { return wave8::no_state(g, c.arg(0)); });
    wave8::bind_route(g, "gdi32.dll", "AbortDoc", 1u, [&g](Cpu& c) -> uint32_t { return wave8::no_state(g, c.arg(0), wave8::kSpError); });
    wave8::bind_route(g, "gdi32.dll", "SetAbortProc", 2u, [&g](Cpu& c) -> uint32_t { return wave8::no_state(g, c.arg(0)); });
    wave8::bind_route(g, "gdi32.dll", "CreateMetaFileA", 1u, [&g](Cpu&) -> uint32_t { return wave8::not_implemented(g); });
    wave8::bind_route(g, "gdi32.dll", "CloseMetaFile", 1u, [&g](Cpu&) -> uint32_t { return wave8::metafile_bad(g); });
    wave8::bind_route(g, "gdi32.dll", "CopyMetaFileA", 2u, [&g](Cpu&) -> uint32_t { return wave8::metafile_bad(g); });
    wave8::bind_route(g, "gdi32.dll", "DeleteMetaFile", 1u, [&g](Cpu&) -> uint32_t { return wave8::metafile_bad(g); });
    wave8::bind_route(g, "gdi32.dll", "EnumMetaFile", 4u, [&g](Cpu&) -> uint32_t { return wave8::metafile_bad(g); });
    wave8::bind_route(g, "gdi32.dll", "PlayMetaFile", 2u, [&g](Cpu&) -> uint32_t { return wave8::metafile_bad(g); });
    wave8::bind_route(g, "gdi32.dll", "PlayMetaFileRecord", 4u, [&g](Cpu&) -> uint32_t { return wave8::not_implemented(g); });
    // shell32.dll (2)
    wave8::bind_route(g, "shell32.dll", "DragQueryPoint", 2u, [&g](Cpu&) -> uint32_t { return wave8::drag_query_point(g); });
    wave8::bind_route(g, "shell32.dll", "ExtractIconExA", 5u, [&g](Cpu&) -> uint32_t { return wave8::fail(g, wave8::kErrCallNotImplemented, 0xFFFFFFFFu); });
    // ole32.dll (2)
    wave8::bind_route(g, "ole32.dll", "StringFromCLSID", 2u, [&g](Cpu& c) -> uint32_t { return wave8::string_from_clsid(g, c); });
    wave8::bind_route(g, "ole32.dll", "CoGetClassObject", 5u, [&g](Cpu& c) -> uint32_t { return wave8::co_get_class_object(g, c); });
    // comctl32.dll (2)
    wave8::bind_route(g, "comctl32.dll", "CreateToolbarEx", 13u, [&g](Cpu&) -> uint32_t { return wave8::not_implemented(g); });
    wave8::bind_route(g, "comctl32.dll", "_TrackMouseEvent", 1u, [&g](Cpu& c) -> uint32_t { return wave8::forward(g, c, "user32.dll", "TrackMouseEvent", {c.arg(0)}); });
    // dbghelp.dll (3)
    wave8::bind_route(g, "dbghelp.dll", "SymLoadModule", 6u, [&g](Cpu&) -> uint32_t { return wave8::not_implemented(g); });
    wave8::bind_route(g, "dbghelp.dll", "SymGetModuleInfo", 3u, [&g](Cpu&) -> uint32_t { return wave8::not_implemented(g); });
    wave8::bind_route(g, "dbghelp.dll", "SymGetLineFromAddr", 4u, [&g](Cpu&) -> uint32_t { return wave8::not_implemented(g); });
    // iphlpapi.dll (2)
    wave8::bind_route(g, "iphlpapi.dll", "GetAdaptersInfo", 2u, [&g](Cpu& c) -> uint32_t { return wave8::adapters_info_route(g, c); });
    wave8::bind_route(g, "iphlpapi.dll", "GetIpAddrTable", 3u, [&g](Cpu& c) -> uint32_t { return wave8::adapters_info_route(g, c); });
    // psapi.dll (1)
    wave8::bind_route(g, "psapi.dll", "GetProcessMemoryInfo", 3u, [&g](Cpu& c) -> uint32_t { return wave8::get_process_memory_info(g, c); });
    // dinput.dll (1)
    wave8::bind_route(g, "dinput.dll", "DirectInputCreateA", 4u, [&g](Cpu& c) -> uint32_t { return wave8::direct_input_create_a(g, c); });
}

}  // namespace x86
