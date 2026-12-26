// SPDX-License-Identifier: GPL-3.0-or-later
// Sweep #4 batch 1 PE32 routes (issue #514): 57 exports that Guest::register_all() does not bind. They are 56 names
// across 12 DLLs, and oleaut32.dll ordinal #150 (SysAllocStringByteLen). register_wave4_routes() runs after
// register_all(); the coordinator wires the call. Nothing else is edited.
//
// Each route forwards to a route that is already bound, when that route does the same work. ANSI forms widen their
// strings and copy their output buffers back. The rest do what the host can do, or fail with the Win32 error that
// matches the host surface:
//  - No console exists, as GetConsoleMode already reports, so console routes fail with ERROR_INVALID_HANDLE.
//  - CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS) returns a self-process snapshot enumerated by Process32First and Process32Next.
//  - No caret exists: CreateCaret is not implemented, and the other caret calls fail with ERROR_INVALID_HANDLE.
//    Clip regions, text alignment, move-to positions and outline fonts are not implemented (ERROR_CALL_NOT_IMPLEMENTED).
//  - No window has a point hit-test or a flash state. WindowFromPoint finds nothing and FlashWindowEx reports no flash.
//  - WaitForInputIdle returns 0 for the current process pseudo-handle; GetKeyboardLayoutList exposes the fixed US layout.
//  - No network exists. Any non-null handle fails to connect with ERROR_INTERNET_CANNOT_CONNECT; a null handle is invalid.
//  - No IME, mixer device, multimedia file, AVI stream or video compressor exists. Each reports its "no such handle".
//  - GdiplusStartup writes token 1 and returns Ok so callers can proceed to the wave6 GDI+ bitmap/handle routes.
//  - ANSI text widens one byte per character. The guest code page is not modeled.
#pragma once
#include <cstdint>
#include <cstring>
#include <exception>
#include <functional>
#include <initializer_list>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>
#include "x86_guest.h"

namespace x86 {
namespace wave4 {

// Win32, COM, GDI+, WinINet, multimedia and vfw results (winerror.h, winuser.h, wininet.h, gdiplustypes.h, mmsystem.h).
constexpr uint32_t kErrInvalidHandle = 6u, kErrNotEnoughMemory = 8u, kErrInvalidParameter = 87u;
constexpr uint32_t kErrNoAccess = 998u, kErrCallNotImplemented = 120u, kErrInternetCannotConnect = 12029u;
constexpr uint32_t kErrBufferOverflow = 111u;
constexpr uint32_t kHrOk = 0u, kHrNoInterface = 0x80004002u, kHrPointer = 0x80004003u;
constexpr uint32_t kHrInvalidArg = 0x80070057u, kHrOutOfMemory = 0x8007000Eu;
constexpr uint32_t kWaitObject0 = 0u, kWaitFailed = 0xffffffffu, kGdiError = 0xffffffffu;
constexpr uint32_t kGdiplusInvalidParameter = 2u;
constexpr uint32_t kMmsysErrInvalHandle = 5u, kMmsysErrInvalParam = 11u;
constexpr uint32_t kIcErrBadHandle = 0xfffffff8u;  // ICERR_BADHANDLE is -8, as an LRESULT

// 32-bit structure sizes and flags (winuser.h, wingdi.h, mmsystem.h, commctrl.h).
constexpr uint32_t kCursorInfoSize = 20u;         // cbSize, flags, hCursor, ptScreenPos (POINT is two dwords)
constexpr uint32_t kCursorShowing = 0x1u;         // CURSOR_SHOWING
constexpr uint32_t kFlashWinfoSize = 20u;         // cbSize, hwnd, dwFlags, uCount, dwTimeout
constexpr uint32_t kInitCommonControlsSize = 8u;  // dwSize, dwICC
constexpr uint32_t kMixerDetailsSize = 24u;       // cbStruct, dwControlID, cChannels, hwndOwner, cbDetails, paDetails
constexpr uint32_t kGcpResultsSize = 36u;         // lStructSize, lpOutString, lpOrder, lpDx, lpCaretPos, lpClass, lpGlyphs, nGlyphs, nMaxFit
constexpr uint32_t kGcpOutStringOffset = 4u;
constexpr uint32_t kHwndTop = 0u, kSwpNoSize = 0x1u, kSwpNoMove = 0x2u, kSwRestore = 9u;
constexpr uint32_t kMfBitmap = 0x4u, kMfOwnerDraw = 0x100u, kMfSeparator = 0x800u;  // AppendMenu items whose lpNewItem is not a string
constexpr uint32_t kAtomMax = 0xffffu;                       // a class name at most this value is an atom
constexpr uint32_t kCurrentProcess = 0xffffffffu;            // GetCurrentProcess pseudo handle
constexpr uint32_t kMaxText = 0x8000u;                       // characters: the longest path or environment value
// Longest expanded environment string, in characters without the NUL. A longer result fails with ERROR_BUFFER_OVERFLOW.
constexpr size_t kMaxExpandedChars = 32767;
// Largest block handed out through IMalloc. Larger requests fail with NULL before the guest heap is touched.
constexpr uint32_t kMaxAllocBytes = 0x10000000u;

// IID_IUnknown and IID_IMalloc in guest (little-endian) byte order.
constexpr uint8_t kIidUnknown[16] = {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46};
constexpr uint8_t kIidMalloc[16] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46};

// Guest pointers are checked before use: an unmapped access faults the guest.
inline bool readable(const Memory& mem, uint32_t addr, uint32_t size) {
    return addr != 0 && size != 0 && uint64_t(addr) + size <= 0x100000000ull && mem.range_accessible(addr, size, PROT_R);
}
inline bool writable(const Memory& mem, uint32_t addr, uint32_t size) {
    return addr != 0 && size != 0 && uint64_t(addr) + size <= 0x100000000ull && mem.range_accessible(addr, size, PROT_W);
}
inline bool executable(const Memory& mem, uint32_t addr) {
    return addr != 0 && uint64_t(addr) + 1 <= 0x100000000ull && mem.range_accessible(addr, 1, PROT_X);
}

// Reads a NUL-terminated ANSI string of at most `max` bytes. False when it is unreadable, unterminated or too long.
inline bool read_ansi(Memory& mem, uint32_t p, uint32_t max, std::string& out) {
    out.clear();
    for (uint32_t i = 0; i <= max; ++i) {
        if (uint64_t(p) + i > 0xffffffffull || !readable(mem, p + i, 1)) return false;
        const uint8_t byte = static_cast<uint8_t>(mem.r(p + i, 1));
        if (byte == 0) return true;
        if (i == max) return false;
        out.push_back(static_cast<char>(byte));
    }
    return false;
}

// Reads a NUL-terminated UTF-16 string of at most `max` characters. False when it is unreadable, unterminated or too long.
inline bool read_wide(Memory& mem, uint32_t p, uint32_t max, std::u16string& out) {
    out.clear();
    for (uint32_t i = 0; i <= max; ++i) {
        if (uint64_t(p) + 2ull * i + 2 > 0x100000000ull || !readable(mem, p + 2u * i, 2)) return false;
        const uint32_t unit = mem.r(p + 2u * i, 2);
        if (unit == 0) return true;
        if (i == max) return false;
        out.push_back(static_cast<char16_t>(unit));
    }
    return false;
}

// Writes UTF-16 text and its NUL at p. The caller checks the range.
inline void write_wide(Memory& mem, uint32_t p, const std::u16string& text) {
    for (size_t i = 0; i < text.size(); ++i) mem.w(p + 2u * uint32_t(i), text[i], 2);
    mem.w(p + 2u * uint32_t(text.size()), 0u, 2);
}

// ANSI bytes widen one for one. Wide characters above 0xFF narrow to '?'.
inline std::u16string widen(const std::string& text) {
    std::u16string out;
    out.reserve(text.size());
    for (char ch : text) out.push_back(static_cast<char16_t>(static_cast<uint8_t>(ch)));
    return out;
}
inline uint8_t narrow_char(char16_t unit) {
    return static_cast<uint32_t>(unit) > 0xffu ? uint8_t('?') : static_cast<uint8_t>(unit);
}

// Copies up to `chars` wide characters from the temp block at `wide` into the ANSI buffer at p, stopping after the NUL.
// The caller checks both ranges.
inline void narrow_into(Memory& mem, uint32_t wide, uint32_t p, uint32_t chars) {
    for (uint32_t i = 0; i < chars; ++i) {
        const uint32_t unit = mem.r(wide + 2u * i, 2);
        mem.w8(p + i, narrow_char(static_cast<char16_t>(unit)));
        if (unit == 0) return;
    }
}

// Copies a wide result back when it is a length below `cch`: the text and its NUL then fit the caller's buffer.
inline void copy_back(Memory& mem, uint32_t wide, uint32_t out, uint32_t length, uint32_t cch) {
    if (wide && out && length != 0 && length < cch) narrow_into(mem, wide, out, length + 1u);
}

// Guest heap blocks a route needs for a forwarded call. They are released when the route returns, also on a throw.
class Temps {
public:
    explicit Temps(GuestHeap& heap) : heap_(heap) {}
    Temps(const Temps&) = delete;
    Temps& operator=(const Temps&) = delete;
    ~Temps() {
        for (uint32_t block : blocks_) heap_.release(block);
    }
    // Returns 0 when the heap cannot provide the block.
    uint32_t alloc(uint32_t bytes) {
        const uint32_t block = heap_.alloc(bytes);
        if (block) blocks_.push_back(block);
        return block;
    }

private:
    GuestHeap& heap_;
    std::vector<uint32_t> blocks_;
};

// Widens the ANSI string at p into a temp block. NULL stays NULL. False when the string is unreadable or too long.
inline bool widen_arg(Guest& g, Temps& temps, uint32_t p, uint32_t& out) {
    out = 0u;
    if (!p) return true;
    std::string text;
    if (!read_ansi(g.mem, p, kMaxText, text)) return false;
    const std::u16string wide = widen(text);
    out = temps.alloc(uint32_t(2u * (wide.size() + 1)));
    if (!out) return false;
    write_wide(g.mem, out, wide);
    return true;
}

// Narrows the wide string at p into a temp block for an ANSI route. NULL stays NULL.
inline bool narrow_arg(Guest& g, Temps& temps, uint32_t p, uint32_t& out) {
    out = 0u;
    if (!p) return true;
    std::u16string wide;
    if (!read_wide(g.mem, p, kMaxText, wide)) return false;
    out = temps.alloc(uint32_t(wide.size() + 1));
    if (!out) return false;
    for (size_t i = 0; i < wide.size(); ++i) g.mem.w8(out + uint32_t(i), narrow_char(wide[i]));
    g.mem.w8(out + uint32_t(wide.size()), 0);
    return true;
}

// Widens `count` ANSI bytes at p into a temp block, with no terminator. An empty string gives 0. False when unreadable.
inline bool widen_counted(Guest& g, Temps& temps, uint32_t p, uint32_t count, uint32_t& out) {
    out = 0u;
    if (!count) return true;
    if (!readable(g.mem, p, count)) return false;
    out = temps.alloc(2u * count);
    if (!out) return false;
    for (uint32_t i = 0; i < count; ++i) g.mem.w(out + 2u * i, g.mem.r(p + i, 1), 2);
    return true;
}

// The stack dwords a forwarded call overwrites. They are restored when it returns, also on a throw, so the caller's frame
// is intact whatever the callee's arity: the dwords past the route's own argc included.
struct StackSlots {
    Memory& mem;
    uint32_t esp;
    std::vector<uint32_t> saved;
    ~StackSlots() {
        for (uint32_t i = 0; i < saved.size(); ++i) mem.w32(esp + 4 + 4 * i, saved[i]);
    }
};

// Puts the lpOutString field of a GCP_RESULTS block back when the call ends.
struct OutStringSlot {
    Memory& mem;
    uint32_t addr;
    uint32_t value;
    ~OutStringSlot() { mem.w32(addr, value); }
};

// Calls route dll!name with the stdcall dwords `args` in place of the caller's stack slots. Empty when it is not bound.
inline std::optional<uint32_t> call_route(Guest& g, Cpu& c, const char* dll, const char* name,
                                          std::initializer_list<uint32_t> args) {
    auto it = g.reg.map.find({std::string(dll), Registry::key_sym(name)});
    if (it == g.reg.map.end()) return std::nullopt;
    StackSlots slots{g.mem, c.reg[ESP], {}};
    for (uint32_t i = 0; i < args.size(); ++i) slots.saved.push_back(g.mem.r32(slots.esp + 4 + 4 * i));
    uint32_t index = 0;
    for (uint32_t v : args) g.mem.w32(slots.esp + 4 + 4 * index++, v);
    return it->second.fn(c);
}

// Sets the Win32 error and returns `value`.
inline uint32_t fail(Guest& g, uint32_t error, uint32_t value = 0u) {
    g.set_last_error(error);
    return value;
}

// ERROR_CALL_NOT_IMPLEMENTED: the surface has no state for this call.
inline uint32_t not_implemented(Guest& g, uint32_t value = 0u) { return fail(g, kErrCallNotImplemented, value); }

// The result of a bound route, or ERROR_CALL_NOT_IMPLEMENTED with `value` when the route is not bound.
inline uint32_t forward_route(Guest& g, Cpu& c, const char* dll, const char* name, std::initializer_list<uint32_t> args,
                              uint32_t value = 0u) {
    const auto ret = call_route(g, c, dll, name, args);
    if (!ret) return fail(g, kErrCallNotImplemented, value);
    return *ret;
}

// A handle that is not open here: ERROR_INVALID_HANDLE.
inline uint32_t no_handle(Guest& g, Cpu&) { return fail(g, kErrInvalidHandle); }

// ---- kernel32.dll ----

// Process32First/Next over a TH32CS_SNAPPROCESS snapshot, which lists only this process. The cursor is the
// number of entries already returned. A short or unwritable PROCESSENTRY32 fails and keeps the caller's dwSize.
// The W forms share the cursor: PROCESSENTRY32W is 556 bytes with a 260 WCHAR szExeFile at offset 36.
inline uint32_t process32(Guest& g, Cpu& c, bool first, bool wide = false) {
    const uint32_t kEntrySize = wide ? 556u : 296u;
    constexpr uint32_t kErrBadLength = 24u, kErrNoMoreFiles = 18u;
    auto snapshot = g.process_snapshots.find(c.arg(0));
    if (snapshot == g.process_snapshots.end()) return fail(g, kErrInvalidHandle);
    const uint32_t entry = c.arg(1);
    if (!writable(g.mem, entry, kEntrySize)) return fail(g, kErrNoAccess);
    const uint32_t size = g.mem.r32(entry);
    if (size < kEntrySize) return fail(g, kErrBadLength);
    if (first) snapshot->second = 0;
    if (snapshot->second >= 1u) return fail(g, kErrNoMoreFiles);
    const std::string& path = g.exe_path;
    const size_t slash = path.find_last_of("\\/");
    const std::string name = path.substr(slash == std::string::npos ? 0 : slash + 1);
    const uint8_t zero[556u - 4] = {};
    g.mem.write_bytes(entry + 4, zero, kEntrySize - 4);
    g.mem.w32(entry + 8, g.process_id);
    g.mem.w32(entry + 20, 1u);
    g.mem.w32(entry + 28, 8u);
    if (wide) {
        const std::u16string text = widen(name);
        const uint32_t units = uint32_t(std::min<size_t>(text.size(), 259u));
        for (uint32_t i = 0; i < units; ++i) g.mem.w(entry + 36 + 2 * i, text[i], 2);
    } else {
        const uint32_t chars = uint32_t(std::min<size_t>(name.size(), 259u));
        if (chars) g.mem.write_bytes(entry + 36, name.data(), chars);
    }
    snapshot->second = 1u;
    return fail(g, 0u, 1u);
}

// The ANSI path forms widen the input and copy the wide result back when it fits the caller's buffer.
inline uint32_t long_path_a(Guest& g, Cpu& c) {
    const uint32_t out = c.arg(1), cch = c.arg(2);
    if (cch > kMaxText || (out && cch && !writable(g.mem, out, cch))) return fail(g, kErrInvalidParameter);
    Temps temps(g.heap);
    uint32_t in = 0u;
    if (!widen_arg(g, temps, c.arg(0), in)) return fail(g, kErrInvalidParameter);
    const uint32_t wide_out = out && cch ? temps.alloc(2u * cch) : 0u;
    if (out && cch && !wide_out) return fail(g, kErrNotEnoughMemory);
    const uint32_t ret = forward_route(g, c, "kernel32.dll", "GetLongPathNameW", {in, wide_out, cch});
    copy_back(g.mem, wide_out, out, ret, cch);
    return ret;
}

inline uint32_t temp_path_a(Guest& g, Cpu& c) {
    const uint32_t cch = c.arg(0), out = c.arg(1);
    if (cch > kMaxText || (out && cch && !writable(g.mem, out, cch))) return fail(g, kErrInvalidParameter);
    Temps temps(g.heap);
    const uint32_t wide_out = out && cch ? temps.alloc(2u * cch) : 0u;
    if (out && cch && !wide_out) return fail(g, kErrNotEnoughMemory);
    const uint32_t ret = forward_route(g, c, "kernel32.dll", "GetTempPathW", {cch, wide_out});
    copy_back(g.mem, wide_out, out, ret, cch);
    return ret;
}

// The volume name and file system name buffers are copied back only when the call succeeds.
inline uint32_t volume_information_a(Guest& g, Cpu& c) {
    const uint32_t root = c.arg(0), volume = c.arg(1), volume_cch = c.arg(2), serial = c.arg(3);
    const uint32_t max_component = c.arg(4), flags = c.arg(5), fs = c.arg(6), fs_cch = c.arg(7);
    if (volume_cch > kMaxText || fs_cch > kMaxText || (volume && volume_cch && !writable(g.mem, volume, volume_cch)) ||
        (fs && fs_cch && !writable(g.mem, fs, fs_cch)))
        return fail(g, kErrInvalidParameter);
    Temps temps(g.heap);
    uint32_t root_w = 0u;
    if (!widen_arg(g, temps, root, root_w)) return fail(g, kErrInvalidParameter);
    const uint32_t wide_volume = volume && volume_cch ? temps.alloc(2u * volume_cch) : 0u;
    const uint32_t wide_fs = fs && fs_cch ? temps.alloc(2u * fs_cch) : 0u;
    if ((volume && volume_cch && !wide_volume) || (fs && fs_cch && !wide_fs)) return fail(g, kErrNotEnoughMemory);
    const uint32_t ret = forward_route(g, c, "kernel32.dll", "GetVolumeInformationW",
                                       {root_w, wide_volume, volume_cch, serial, max_component, flags, wide_fs, fs_cch});
    if (ret) {
        if (wide_volume) narrow_into(g.mem, wide_volume, volume, volume_cch);
        if (wide_fs) narrow_into(g.mem, wide_fs, fs, fs_cch);
    }
    return ret;
}

inline uint32_t drive_type_a(Guest& g, Cpu& c) {
    Temps temps(g.heap);
    uint32_t root = 0u;
    if (!widen_arg(g, temps, c.arg(0), root)) return fail(g, kErrInvalidParameter);
    return forward_route(g, c, "kernel32.dll", "GetDriveTypeW", {root});
}

inline uint32_t open_mutex_a(Guest& g, Cpu& c) {
    const uint32_t access = c.arg(0), inherit = c.arg(1);
    Temps temps(g.heap);
    uint32_t name = 0u;
    if (!widen_arg(g, temps, c.arg(2), name)) return fail(g, kErrInvalidParameter);
    return forward_route(g, c, "kernel32.dll", "OpenMutexW", {access, inherit, name});
}

inline uint32_t create_waitable_timer_w(Guest& g, Cpu& c) {
    const uint32_t attributes = c.arg(0), manual = c.arg(1);
    Temps temps(g.heap);
    uint32_t name = 0u;
    if (!narrow_arg(g, temps, c.arg(2), name)) return fail(g, kErrInvalidParameter);
    return forward_route(g, c, "kernel32.dll", "CreateWaitableTimerA", {attributes, manual, name});
}

// Reads one variable through the bound GetEnvironmentVariableW. False when it is not set.
inline bool environment_value(Guest& g, Cpu& c, const std::u16string& name, std::u16string& value) {
    Temps temps(g.heap);  // released on return, so each lookup frees its blocks before the next lookup
    const uint32_t name_ptr = temps.alloc(uint32_t(2u * (name.size() + 1)));
    if (!name_ptr) return false;
    write_wide(g.mem, name_ptr, name);
    const auto needed = call_route(g, c, "kernel32.dll", "GetEnvironmentVariableW", {name_ptr, 0u, 0u});
    if (!needed || *needed == 0u) return false;
    const uint32_t buffer = temps.alloc(2u * *needed);
    if (!buffer) return false;
    const auto got = call_route(g, c, "kernel32.dll", "GetEnvironmentVariableW", {name_ptr, buffer, *needed});
    if (!got || *got == 0u || *got >= *needed) return false;
    value.clear();
    for (uint32_t i = 0; i < *got; ++i) value.push_back(static_cast<char16_t>(g.mem.r(buffer + 2u * i, 2)));
    return true;
}

// Each %NAME% whose variable is set is replaced by its value. Anything else stays as written. The result is copied to
// dst when it fits; otherwise the required size in characters, NUL included, is returned and nothing is written. A result
// longer than kMaxExpandedChars fails with ERROR_BUFFER_OVERFLOW and returns 0.
inline uint32_t expand_environment_w(Guest& g, Cpu& c) {
    const uint32_t src = c.arg(0), dst = c.arg(1), size = c.arg(2);
    std::u16string text;
    if (!read_wide(g.mem, src, kMaxText, text)) return fail(g, kErrInvalidParameter);
    std::u16string result;
    size_t i = 0;
    while (i < text.size()) {
        if (text[i] != u'%') {
            result.push_back(text[i++]);
            continue;
        }
        const size_t close = text.find(u'%', i + 1);
        if (close == std::u16string::npos) {
            result.append(text, i, std::u16string::npos);
            break;
        }
        std::u16string value;
        if (close == i + 1 || !environment_value(g, c, text.substr(i + 1, close - i - 1), value))
            result.append(text, i, close - i + 1);
        else
            result += value;
        if (result.size() > kMaxExpandedChars) return fail(g, kErrBufferOverflow);
        i = close + 1;
    }
    if (result.size() > kMaxExpandedChars) return fail(g, kErrBufferOverflow);
    const uint32_t needed = uint32_t(result.size() + 1);
    if (dst && size >= needed) {
        if (!writable(g.mem, dst, 2u * needed)) return fail(g, kErrNoAccess);
        write_wide(g.mem, dst, result);
    }
    return needed;
}

// Windows shows the message before it ends the process. No message box is modeled, so the message is dropped and the
// process ends through the bound ExitProcess with exit code 1.
inline uint32_t fatal_app_exit_a(Guest& g, Cpu& c) {
    call_route(g, c, "kernel32.dll", "ExitProcess", {1u});
    return 0u;
}

inline uint32_t is_bad_code_ptr(Guest& g, Cpu& c) { return executable(g.mem, c.arg(0)) ? 0u : 1u; }

// ---- user32.dll ----

// Bitmap, owner-drawn and separator items carry no string, so lpNewItem passes through unchanged.
inline uint32_t append_menu_a(Guest& g, Cpu& c) {
    const uint32_t menu = c.arg(0), flags = c.arg(1), id = c.arg(2), item = c.arg(3);
    Temps temps(g.heap);
    uint32_t text = item;
    if (!(flags & (kMfBitmap | kMfOwnerDraw | kMfSeparator)) && !widen_arg(g, temps, item, text))
        return fail(g, kErrInvalidParameter);
    return forward_route(g, c, "user32.dll", "AppendMenuW", {menu, flags, id, text});
}

// Raises the window with SetWindowPos at HWND_TOP, keeping its position and size.
inline uint32_t bring_window_to_top(Guest& g, Cpu& c) {
    return forward_route(g, c, "user32.dll", "SetWindowPos",
                         {c.arg(0), kHwndTop, 0u, 0u, 0u, 0u, kSwpNoMove | kSwpNoSize});
}

// No flash state is kept. A valid FLASHWINFO reports that the window is not flashing.
inline uint32_t flash_window_ex(Guest& g, Cpu& c) {
    const uint32_t info = c.arg(0);
    if (!readable(g.mem, info, kFlashWinfoSize) || g.mem.r32(info) != kFlashWinfoSize) return fail(g, kErrInvalidParameter);
    return 0u;
}

// The current cursor, from GetCursorInfo. A hidden cursor reports NULL.
inline uint32_t get_cursor(Guest& g, Cpu& c) {
    Temps temps(g.heap);
    const uint32_t info = temps.alloc(kCursorInfoSize);
    if (!info) return fail(g, kErrNotEnoughMemory);
    g.mem.write_bytes(info, std::vector<uint8_t>(kCursorInfoSize, uint8_t(0)).data(), kCursorInfoSize);
    g.mem.w32(info, kCursorInfoSize);
    const auto ok = call_route(g, c, "user32.dll", "GetCursorInfo", {info});
    if (!ok || *ok == 0u || !(g.mem.r32(info + 4) & kCursorShowing)) return 0u;
    return g.mem.r32(info + 8);
}

// The window is restored with ShowWindow(SW_RESTORE). ShowWindow returns the previous visibility, so success is read
// from the last error: a window the bound ShowWindow rejects fails here too.
inline uint32_t open_icon(Guest& g, Cpu& c) {
    const uint32_t hwnd = c.arg(0);
    g.set_last_error(0u);
    if (!call_route(g, c, "user32.dll", "ShowWindow", {hwnd, kSwRestore})) return not_implemented(g);
    return g.mem.r32(g.cur_teb + 0x34) == 0u ? 1u : 0u;
}

// Single fixed US English keyboard layout (matches uwph/user32).
inline uint32_t get_keyboard_layout_list(Guest& g, Cpu& c) {
    const int32_t count = int32_t(c.arg(0));
    const uint32_t list = c.arg(1);
    if (count > 0 && list) {
        if (!writable(g.mem, list, 4u)) return fail(g, kErrNoAccess);
        g.mem.w32(list, 0x04090409u);
    }
    return 1u;
}

// There is no hit-test over the host's windows, so no window is ever found at a point.
inline uint32_t window_from_point(Guest&, Cpu&) { return 0u; }

// Only a search of the top-level windows (no parent and no child) is forwarded to FindWindowW.
inline uint32_t find_window_ex_a(Guest& g, Cpu& c) {
    const uint32_t parent = c.arg(0), child = c.arg(1), cls = c.arg(2), title = c.arg(3);
    if (parent || child) return not_implemented(g);
    Temps temps(g.heap);
    uint32_t cls_w = cls;  // an atom passes through
    if (cls > kAtomMax && !widen_arg(g, temps, cls, cls_w)) return fail(g, kErrInvalidParameter);
    uint32_t title_w = 0u;
    if (!widen_arg(g, temps, title, title_w)) return fail(g, kErrInvalidParameter);
    return forward_route(g, c, "user32.dll", "FindWindowW", {cls_w, title_w});
}

// The guest has no input queue, so a process that exists is always idle. A handle that is not a process fails.
inline uint32_t wait_for_input_idle(Guest& g, Cpu& c) {
    const uint32_t process = c.arg(0);
    if (process != kCurrentProcess && !g.process_handles.count(process)) return fail(g, kErrInvalidHandle, kWaitFailed);
    return kWaitObject0;
}

// ---- gdi32.dll ----

inline uint32_t ext_text_out_a(Guest& g, Cpu& c) {
    const uint32_t dc = c.arg(0), x = c.arg(1), y = c.arg(2), options = c.arg(3), rect = c.arg(4);
    const uint32_t text = c.arg(5), count = c.arg(6), dx = c.arg(7);
    if (count > kMaxText) return fail(g, kErrInvalidParameter);
    Temps temps(g.heap);
    uint32_t wide = 0u;
    if (!widen_counted(g, temps, text, count, wide)) return fail(g, kErrInvalidParameter);
    return forward_route(g, c, "gdi32.dll", "ExtTextOutW", {dc, x, y, options, rect, wide, count, dx});
}

// The text is widened. A GCP_RESULTS block has its lpOutString redirected to a wide buffer during the call, and the
// characters are copied back into the caller's buffer when the call succeeds. lpClass and lpGlyphs are not redirected.
inline uint32_t character_placement_a(Guest& g, Cpu& c) {
    const uint32_t dc = c.arg(0), text = c.arg(1), count = c.arg(2), extent = c.arg(3);
    const uint32_t results = c.arg(4), flags = c.arg(5);
    if (count > kMaxText || (results && (!readable(g.mem, results, kGcpResultsSize) || !writable(g.mem, results, kGcpResultsSize))))
        return fail(g, kErrInvalidParameter);
    Temps temps(g.heap);
    uint32_t in = 0u;
    if (!widen_counted(g, temps, text, count, in)) return fail(g, kErrInvalidParameter);
    if (!results) return forward_route(g, c, "gdi32.dll", "GetCharacterPlacementW", {dc, in, count, extent, 0u, flags});
    const uint32_t out = g.mem.r32(results + kGcpOutStringOffset);
    uint32_t wide_out = 0u;
    if (out && count) {
        if (!writable(g.mem, out, count)) return fail(g, kErrInvalidParameter);
        wide_out = temps.alloc(2u * count);
        if (!wide_out) return fail(g, kErrNotEnoughMemory);
    }
    uint32_t value = 0u;
    {
        OutStringSlot restore{g.mem, results + kGcpOutStringOffset, out};
        if (wide_out) g.mem.w32(results + kGcpOutStringOffset, wide_out);
        value = forward_route(g, c, "gdi32.dll", "GetCharacterPlacementW", {dc, in, count, extent, results, flags});
        if (wide_out && value) narrow_into(g.mem, wide_out, out, count);
    }
    return value;
}

// No font is selected into a DC here, so no language-specific flags apply.
inline uint32_t font_language_info(Guest&, Cpu&) { return 0u; }

// ---- wininet.dll ----

// An open session fails to connect because the host has no network. A null handle is ERROR_INVALID_HANDLE.
inline uint32_t no_network(Guest& g, uint32_t handle, uint32_t value = 0u) {
    return fail(g, handle ? kErrInternetCannotConnect : kErrInvalidHandle, value);
}

inline uint32_t internet_open_a(Guest& g, Cpu& c) {
    const uint32_t access = c.arg(1), flags = c.arg(4);
    Temps temps(g.heap);
    uint32_t agent = 0u, proxy = 0u, bypass = 0u;
    if (!widen_arg(g, temps, c.arg(0), agent) || !widen_arg(g, temps, c.arg(2), proxy) ||
        !widen_arg(g, temps, c.arg(3), bypass))
        return fail(g, kErrInvalidParameter);
    return forward_route(g, c, "wininet.dll", "InternetOpenW", {agent, access, proxy, bypass, flags});
}

// ---- ole32.dll ----

// Security is not negotiated here, so the call is accepted and changes nothing.
inline uint32_t co_initialize_security(Guest&, Cpu&) { return kHrOk; }

// ---- oleaut32.dll (ordinal #150) ----

// Builds a BSTR with the layout of SysAllocStringLen: a byte-length prefix, the characters and a NUL. Each ANSI byte
// widens to one character. A NULL source gives zeroed characters.
inline uint32_t sys_alloc_string_byte_len(Guest& g, Cpu& c) {
    const uint32_t source = c.arg(0), len = c.arg(1);
    const uint64_t bytes = 2ull * len;
    if (bytes > 0x7ffffff0ull) return 0u;
    if (source && len && !readable(g.mem, source, len)) return 0u;
    const uint32_t base = g.heap.alloc(uint32_t(bytes + 6));
    if (!base) return 0u;
    g.mem.w32(base, uint32_t(bytes));
    for (uint32_t i = 0; i < len; ++i) g.mem.w(base + 4 + 2u * i, source ? g.mem.r(source + i, 1) : 0u, 2);
    g.mem.w(base + 4 + uint32_t(bytes), 0u, 2);
    return base + 4;
}

// ---- comctl32.dll ----

// Only the size is checked. The class bits are accepted as given.
inline uint32_t init_common_controls_ex(Guest& g, Cpu& c) {
    const uint32_t icc = c.arg(0);
    if (!readable(g.mem, icc, kInitCommonControlsSize) || g.mem.r32(icc) != kInitCommonControlsSize)
        return fail(g, kErrInvalidParameter);
    return 1u;
}

// ---- gdiplus.dll ----

// Issues a token so callers reach the in-memory GDI+ bitmap, font and graphics routes.
inline uint32_t gdiplus_startup(Guest& g, Cpu& c) {
    const uint32_t token = c.arg(0);
    if (!writable(g.mem, token, 4)) return kGdiplusInvalidParameter;
    g.mem.w32(token, 1u);
    return 0u;
}

inline uint32_t gdiplus_shutdown(Guest&, Cpu&) { return 0u; }

// ---- imm32.dll ----

inline uint32_t imm_disable_ime(Guest&, Cpu&) { return 1u; }  // TRUE: there is no IME to disable
inline uint32_t imm_get_default_ime_wnd(Guest&, Cpu&) { return 0u; }  // no IME window exists

// ---- shell32.dll: the task allocator ----

// The shared task allocator is one object per thunk table: a guest block that holds the IMalloc vtable pointer. Like the
// Windows allocator it is never freed, so Release only counts references.
struct Allocator {
    std::map<const ThunkTable*, uint32_t> objects;  // thunk table -> object address
    std::map<uint32_t, uint32_t> refs;              // object address -> reference count
};

constexpr uint32_t kMallocSlots = 9u;  // IUnknown (3) and the IMalloc methods (6)

inline uint32_t malloc_query(Guest& g, Allocator& st, Cpu& c) {
    const uint32_t object = c.arg(0), riid = c.arg(1), ppv = c.arg(2);
    if (!writable(g.mem, ppv, 4)) return kHrPointer;
    g.mem.w32(ppv, 0u);
    if (!readable(g.mem, riid, 16)) return kHrNoInterface;
    const std::vector<uint8_t> id = g.mem.read_bytes(riid, 16);
    if (std::memcmp(id.data(), kIidUnknown, 16) != 0 && std::memcmp(id.data(), kIidMalloc, 16) != 0) return kHrNoInterface;
    ++st.refs[object];
    g.mem.w32(ppv, object);
    return kHrOk;
}

inline uint32_t malloc_add_ref(Allocator& st, Cpu& c) { return ++st.refs[c.arg(0)]; }

inline uint32_t malloc_release(Allocator& st, Cpu& c) {
    uint32_t& refs = st.refs[c.arg(0)];
    if (refs > 0) --refs;
    return refs;
}

// GuestHeap::alloc behind the cap. A request above kMaxAllocBytes, or one that faults or throws while the arena is mapped,
// returns NULL and leaves the heap as it was.
inline uint32_t guest_alloc(Guest& g, uint32_t bytes) {
    if (bytes > kMaxAllocBytes) return 0u;
    try {
        return g.heap.alloc(bytes);
    } catch (const std::exception&) {
        return 0u;
    }
}

inline uint32_t malloc_alloc(Guest& g, Cpu& c) { return guest_alloc(g, c.arg(1)); }

// Mirrors CoTaskMemRealloc: an unknown block fails, a zero size frees the block, and a grow that is refused or fails
// leaves the old block valid.
inline uint32_t malloc_realloc(Guest& g, Cpu& c) {
    const uint32_t old = c.arg(1), size = c.arg(2);
    if (!old) return size ? guest_alloc(g, size) : 0u;
    if (!g.heap.size_of(old)) return 0u;
    if (!size) {
        g.heap.release(old);
        return 0u;
    }
    if (size > kMaxAllocBytes) return 0u;
    return g.heap.try_realloc(old, size);
}

inline uint32_t malloc_free(Guest& g, Cpu& c) {
    const uint32_t block = c.arg(1);
    if (block && g.heap.size_of(block)) g.heap.release(block);
    return 0u;
}

// (SIZE_T)-1 for a block this allocator does not own.
inline uint32_t malloc_get_size(Guest& g, Cpu& c) {
    const uint32_t size = g.heap.size_of(c.arg(1));
    return size ? size : 0xffffffffu;
}

inline uint32_t malloc_did_alloc(Guest& g, Cpu& c) { return g.heap.size_of(c.arg(1)) ? 1u : 0u; }

// Builds the IMalloc object for the calling thunk table, or returns the one already built. Returns 0 when the thunk table
// or the heap is full. The thunks added so far are rolled back and nothing is left allocated.
inline uint32_t malloc_object(Guest& g, const std::shared_ptr<Allocator>& st, Cpu& caller) {
    auto found = st->objects.find(&caller.thunks);
    if (found != st->objects.end()) return found->second;
    const size_t before = caller.thunks.entries.size();
    uint32_t slots[kMallocSlots] = {};
    uint32_t vtable = 0u, object = 0u;  // blocks this build owns until it succeeds
    // Gives back every block and thunk this build added. Every failure path uses it, including a throw from the heap.
    const auto rollback = [&g, &caller, before, &vtable, &object]() -> uint32_t {
        if (vtable) g.heap.release(vtable);
        if (object) g.heap.release(object);
        caller.thunks.truncate(before);
        return 0u;
    };
    const auto add = [&caller](const char* name, uint32_t argc, std::function<uint32_t(Cpu&)> fn) -> uint32_t {
        Thunk t{};
        t.dll = "shell32.dll";
        t.name = name;
        t.conv = Conv::Stdcall;
        t.argc = argc;
        t.fn = std::move(fn);
        return caller.thunks.add(std::move(t));
    };
    try {
        slots[0] = add("IUnknown::QueryInterface", 3, [&g, st](Cpu& c) -> uint32_t { return malloc_query(g, *st, c); });
        slots[1] = add("IUnknown::AddRef", 1, [st](Cpu& c) -> uint32_t { return malloc_add_ref(*st, c); });
        slots[2] = add("IUnknown::Release", 1, [st](Cpu& c) -> uint32_t { return malloc_release(*st, c); });
        slots[3] = add("IMalloc::Alloc", 2, [&g](Cpu& c) -> uint32_t { return malloc_alloc(g, c); });
        slots[4] = add("IMalloc::Realloc", 3, [&g](Cpu& c) -> uint32_t { return malloc_realloc(g, c); });
        slots[5] = add("IMalloc::Free", 2, [&g](Cpu& c) -> uint32_t { return malloc_free(g, c); });
        slots[6] = add("IMalloc::GetSize", 2, [&g](Cpu& c) -> uint32_t { return malloc_get_size(g, c); });
        slots[7] = add("IMalloc::DidAlloc", 2, [&g](Cpu& c) -> uint32_t { return malloc_did_alloc(g, c); });
        slots[8] = add("IMalloc::HeapMinimize", 1, [](Cpu&) -> uint32_t { return 0u; });
        vtable = g.heap.alloc(4u * kMallocSlots);
        object = vtable ? g.heap.alloc(4u) : 0u;
        if (!vtable || !object) return rollback();
        for (uint32_t i = 0; i < kMallocSlots; ++i) g.mem.w32(vtable + 4u * i, slots[i]);
        g.mem.w32(object, vtable);
    } catch (const std::exception&) {
        return rollback();
    }
    st->objects[&caller.thunks] = object;
    st->refs[object] = 0u;
    return object;
}

// The caller receives a reference, as from the Windows call.
inline uint32_t sh_get_malloc(Guest& g, const std::shared_ptr<Allocator>& st, Cpu& c) {
    const uint32_t out = c.arg(0);
    if (!writable(g.mem, out, 4)) return kHrInvalidArg;
    const uint32_t object = malloc_object(g, st, c);
    if (!object) return kHrOutOfMemory;
    ++st->refs[object];
    g.mem.w32(out, object);
    return kHrOk;
}

// ---- winmm.dll ----

// The details block is checked first. No mixer device is ever opened, so every valid call reports an invalid handle.
inline uint32_t mixer_set_control_details(Guest& g, Cpu& c) {
    const uint32_t details = c.arg(1);
    if (!readable(g.mem, details, kMixerDetailsSize) || g.mem.r32(details) != kMixerDetailsSize) return kMmsysErrInvalParam;
    return kMmsysErrInvalHandle;
}

// No multimedia file is ever opened, so no handle is valid.
inline uint32_t mmio_close(Guest&, Cpu&) { return kMmsysErrInvalHandle; }

// ---- avifil32.dll and msvfw32.dll ----

// AVIFileInit is not bound, so there is nothing to tear down.
inline uint32_t avi_file_exit(Guest&, Cpu&) { return 0u; }

// No stream object is ever created, so there is no reference to drop.
inline uint32_t avi_stream_release(Guest&, Cpu&) { return 0u; }

// No compressor handle is ever opened, so every close reports ICERR_BADHANDLE.
inline uint32_t ic_close(Guest&, Cpu&) { return kIcErrBadHandle; }

}  // namespace wave4

// Registers the 58 exports above. Idempotent: the marker route is bound by the first call, and later calls return.
inline void register_wave4_routes(Guest& g) {
    if (g.reg.map.count({"gdiplus.dll", Registry::key_sym("GdiplusShutdown")})) return;
    auto st = std::make_shared<wave4::Allocator>();

    // kernel32.dll (16)
    g.reg.add("kernel32.dll", "GetLongPathNameA", Conv::Stdcall, 3, [&g](Cpu& c) -> uint32_t { return wave4::long_path_a(g, c); });
    g.reg.add("kernel32.dll", "GetVolumeInformationA", Conv::Stdcall, 8, [&g](Cpu& c) -> uint32_t { return wave4::volume_information_a(g, c); });
    g.reg.add("kernel32.dll", "GetDriveTypeA", Conv::Stdcall, 1, [&g](Cpu& c) -> uint32_t { return wave4::drive_type_a(g, c); });
    g.reg.add("kernel32.dll", "GetTempPathA", Conv::Stdcall, 2, [&g](Cpu& c) -> uint32_t { return wave4::temp_path_a(g, c); });
    g.reg.add("kernel32.dll", "OpenMutexA", Conv::Stdcall, 3, [&g](Cpu& c) -> uint32_t { return wave4::open_mutex_a(g, c); });
    g.reg.add("kernel32.dll", "Process32First", Conv::Stdcall, 2, [&g](Cpu& c) -> uint32_t { return wave4::process32(g, c, true); });
    g.reg.add("kernel32.dll", "Process32Next", Conv::Stdcall, 2, [&g](Cpu& c) -> uint32_t { return wave4::process32(g, c, false); });
    g.reg.add("kernel32.dll", "Process32FirstW", Conv::Stdcall, 2, [&g](Cpu& c) -> uint32_t { return wave4::process32(g, c, true, true); });
    g.reg.add("kernel32.dll", "Process32NextW", Conv::Stdcall, 2, [&g](Cpu& c) -> uint32_t { return wave4::process32(g, c, false, true); });
    g.reg.add("kernel32.dll", "GetConsoleCursorInfo", Conv::Stdcall, 2, [&g](Cpu& c) -> uint32_t { return wave4::no_handle(g, c); });
    g.reg.add("kernel32.dll", "GetConsoleScreenBufferInfo", Conv::Stdcall, 2, [&g](Cpu& c) -> uint32_t { return wave4::no_handle(g, c); });
    g.reg.add("kernel32.dll", "SetConsoleCursorInfo", Conv::Stdcall, 2, [&g](Cpu& c) -> uint32_t { return wave4::no_handle(g, c); });
    g.reg.add("kernel32.dll", "SetConsoleCursorPosition", Conv::Stdcall, 2, [&g](Cpu& c) -> uint32_t { return wave4::no_handle(g, c); });
    g.reg.add("kernel32.dll", "SetConsoleTextAttribute", Conv::Stdcall, 2, [&g](Cpu& c) -> uint32_t { return wave4::no_handle(g, c); });
    g.reg.add("kernel32.dll", "CreateWaitableTimerW", Conv::Stdcall, 3, [&g](Cpu& c) -> uint32_t { return wave4::create_waitable_timer_w(g, c); });
    g.reg.add("kernel32.dll", "ExpandEnvironmentStringsW", Conv::Stdcall, 3, [&g](Cpu& c) -> uint32_t { return wave4::expand_environment_w(g, c); });
    g.reg.add("kernel32.dll", "FatalAppExitA", Conv::Stdcall, 2, [&g](Cpu& c) -> uint32_t { return wave4::fatal_app_exit_a(g, c); });
    g.reg.add("kernel32.dll", "IsBadCodePtr", Conv::Stdcall, 1, [&g](Cpu& c) -> uint32_t { return wave4::is_bad_code_ptr(g, c); });

    // user32.dll (15)
    g.reg.add("user32.dll", "AppendMenuA", Conv::Stdcall, 4, [&g](Cpu& c) -> uint32_t { return wave4::append_menu_a(g, c); });
    g.reg.add("user32.dll", "GetKeyboardLayoutList", Conv::Stdcall, 2, [&g](Cpu& c) -> uint32_t { return wave4::get_keyboard_layout_list(g, c); });
    g.reg.add("user32.dll", "BringWindowToTop", Conv::Stdcall, 1, [&g](Cpu& c) -> uint32_t { return wave4::bring_window_to_top(g, c); });
    g.reg.add("user32.dll", "CreateCaret", Conv::Stdcall, 4, [&g](Cpu&) -> uint32_t { return wave4::not_implemented(g); });
    g.reg.add("user32.dll", "DestroyCaret", Conv::Stdcall, 0, [&g](Cpu& c) -> uint32_t { return wave4::no_handle(g, c); });
    g.reg.add("user32.dll", "FillRect", Conv::Stdcall, 3, [&g](Cpu&) -> uint32_t { return wave4::not_implemented(g); });
    g.reg.add("user32.dll", "FlashWindowEx", Conv::Stdcall, 1, [&g](Cpu& c) -> uint32_t { return wave4::flash_window_ex(g, c); });
    g.reg.add("user32.dll", "GetCursor", Conv::Stdcall, 0, [&g](Cpu& c) -> uint32_t { return wave4::get_cursor(g, c); });
    g.reg.add("user32.dll", "HideCaret", Conv::Stdcall, 1, [&g](Cpu& c) -> uint32_t { return wave4::no_handle(g, c); });
    g.reg.add("user32.dll", "OpenIcon", Conv::Stdcall, 1, [&g](Cpu& c) -> uint32_t { return wave4::open_icon(g, c); });
    g.reg.add("user32.dll", "SetCaretPos", Conv::Stdcall, 2, [&g](Cpu& c) -> uint32_t { return wave4::no_handle(g, c); });
    g.reg.add("user32.dll", "ShowCaret", Conv::Stdcall, 1, [&g](Cpu& c) -> uint32_t { return wave4::no_handle(g, c); });
    g.reg.add("user32.dll", "WindowFromPoint", Conv::Stdcall, 2, [&g](Cpu& c) -> uint32_t { return wave4::window_from_point(g, c); });
    g.reg.add("user32.dll", "FindWindowExA", Conv::Stdcall, 4, [&g](Cpu& c) -> uint32_t { return wave4::find_window_ex_a(g, c); });
    g.reg.add("user32.dll", "WaitForInputIdle", Conv::Stdcall, 2, [&g](Cpu& c) -> uint32_t { return wave4::wait_for_input_idle(g, c); });

    // gdi32.dll (9)
    g.reg.add("gdi32.dll", "GetCharABCWidthsA", Conv::Stdcall, 4, [&g](Cpu&) -> uint32_t { return wave4::not_implemented(g); });
    g.reg.add("gdi32.dll", "IntersectClipRect", Conv::Stdcall, 5, [&g](Cpu&) -> uint32_t { return wave4::not_implemented(g); });
    g.reg.add("gdi32.dll", "SelectClipRgn", Conv::Stdcall, 2, [&g](Cpu&) -> uint32_t { return wave4::not_implemented(g); });
    g.reg.add("gdi32.dll", "ExtTextOutA", Conv::Stdcall, 8, [&g](Cpu& c) -> uint32_t { return wave4::ext_text_out_a(g, c); });
    g.reg.add("gdi32.dll", "GetCharacterPlacementA", Conv::Stdcall, 6, [&g](Cpu& c) -> uint32_t { return wave4::character_placement_a(g, c); });
    g.reg.add("gdi32.dll", "GetFontLanguageInfo", Conv::Stdcall, 1, [&g](Cpu& c) -> uint32_t { return wave4::font_language_info(g, c); });
    g.reg.add("gdi32.dll", "GetOutlineTextMetricsA", Conv::Stdcall, 3, [&g](Cpu&) -> uint32_t { return wave4::not_implemented(g); });
    g.reg.add("gdi32.dll", "MoveToEx", Conv::Stdcall, 4, [&g](Cpu&) -> uint32_t { return wave4::not_implemented(g); });
    g.reg.add("gdi32.dll", "SetTextAlign", Conv::Stdcall, 2, [&g](Cpu&) -> uint32_t { return wave4::not_implemented(g, wave4::kGdiError); });

    // wininet.dll (5)
    g.reg.add("wininet.dll", "InternetOpenA", Conv::Stdcall, 5, [&g](Cpu& c) -> uint32_t { return wave4::internet_open_a(g, c); });
    g.reg.add("wininet.dll", "InternetConnectA", Conv::Stdcall, 8, [&g](Cpu& c) -> uint32_t { return wave4::no_network(g, c.arg(0)); });
    g.reg.add("wininet.dll", "HttpOpenRequestA", Conv::Stdcall, 8, [&g](Cpu& c) -> uint32_t { return wave4::no_network(g, c.arg(0)); });
    g.reg.add("wininet.dll", "HttpSendRequestA", Conv::Stdcall, 5, [&g](Cpu& c) -> uint32_t { return wave4::no_network(g, c.arg(0)); });
    g.reg.add("wininet.dll", "HttpQueryInfoA", Conv::Stdcall, 5, [&g](Cpu& c) -> uint32_t { return wave4::no_network(g, c.arg(0)); });

    // ole32.dll (1)
    g.reg.add("ole32.dll", "CoInitializeSecurity", Conv::Stdcall, 9, [&g](Cpu& c) -> uint32_t { return wave4::co_initialize_security(g, c); });

    // oleaut32.dll (1 name, registered by ordinal #150)
    g.reg.add("oleaut32.dll", "SysAllocStringByteLen", Conv::Stdcall, 2, [&g](Cpu& c) -> uint32_t { return wave4::sys_alloc_string_byte_len(g, c); });
    g.reg.add_ordinal("oleaut32.dll", 150, "SysAllocStringByteLen");

    // comctl32.dll (1)
    g.reg.add("comctl32.dll", "InitCommonControlsEx", Conv::Stdcall, 1, [&g](Cpu& c) -> uint32_t { return wave4::init_common_controls_ex(g, c); });

    // gdiplus.dll (2)
    g.reg.add("gdiplus.dll", "GdiplusStartup", Conv::Stdcall, 3, [&g](Cpu& c) -> uint32_t { return wave4::gdiplus_startup(g, c); });
    g.reg.add("gdiplus.dll", "GdiplusShutdown", Conv::Stdcall, 1, [&g](Cpu& c) -> uint32_t { return wave4::gdiplus_shutdown(g, c); });

    // imm32.dll (2)
    g.reg.add("imm32.dll", "ImmDisableIME", Conv::Stdcall, 1, [&g](Cpu& c) -> uint32_t { return wave4::imm_disable_ime(g, c); });
    g.reg.add("imm32.dll", "ImmGetDefaultIMEWnd", Conv::Stdcall, 1, [&g](Cpu& c) -> uint32_t { return wave4::imm_get_default_ime_wnd(g, c); });

    // shell32.dll (1)
    g.reg.add("shell32.dll", "SHGetMalloc", Conv::Stdcall, 1, [&g, st](Cpu& c) -> uint32_t { return wave4::sh_get_malloc(g, st, c); });

    // winmm.dll (2)
    g.reg.add("winmm.dll", "mixerSetControlDetails", Conv::Stdcall, 3, [&g](Cpu& c) -> uint32_t { return wave4::mixer_set_control_details(g, c); });
    g.reg.add("winmm.dll", "mmioClose", Conv::Stdcall, 2, [&g](Cpu& c) -> uint32_t { return wave4::mmio_close(g, c); });

    // avifil32.dll (2)
    g.reg.add("avifil32.dll", "AVIFileExit", Conv::Stdcall, 0, [&g](Cpu& c) -> uint32_t { return wave4::avi_file_exit(g, c); });
    g.reg.add("avifil32.dll", "AVIStreamRelease", Conv::Stdcall, 1, [&g](Cpu& c) -> uint32_t { return wave4::avi_stream_release(g, c); });

    // msvfw32.dll (1)
    g.reg.add("msvfw32.dll", "ICClose", Conv::Stdcall, 1, [&g](Cpu& c) -> uint32_t { return wave4::ic_close(g, c); });
}

}  // namespace x86
