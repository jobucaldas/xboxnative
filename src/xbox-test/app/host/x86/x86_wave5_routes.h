// SPDX-License-Identifier: GPL-3.0-or-later
// Sweep #5 PE32 routes (issue #520): 62 exports that Guest::register_all(), x86_wave4_routes.h and x86_msvcrt_ext.h do
// not bind. They span 11 DLLs and are the unresolved imports of PE32 images outside msvcrt.dll and mfc140u.dll, plus
// user32.dll!RegisterPowerSettingNotification. Two of them are bound by name and by ordinal: comctl32.dll #17 is
// InitCommonControls and ws2_32.dll #53 is getprotobyname (checked against the Wine export tables and winsock.h).
// register_wave5_routes() runs after register_all() and the earlier route sets. It skips every name and ordinal that is
// already bound, so a second call changes nothing.
//
// Each route forwards to a route that is already bound when that route does the same work. The rest do what the host can
// do, or fail with the code that matches the host surface:
//  - No comm port, console, named pipe or service control manager exists. Their handles fail with ERROR_INVALID_HANDLE.
//    OpenSCManagerA fails with ERROR_ACCESS_DENIED, as it does for an account without service rights.
//  - No printer exists. The document and page calls return SP_ERROR with ERROR_INVALID_HANDLE. PrintDlgA is not implemented.
//  - No MIDI device or MCI device is installed. Each call reports the MMSYSERR or MCIERR code for a missing device.
//  - No network, URL parser or hotkey table exists. Connections fail as wave4 does. Hotkeys are never registered.
//  - No power notification is ever delivered, so RegisterPowerSettingNotification returns NULL as not implemented.
//  - ReadProcessMemory copies within the current process only. Any other handle fails with ERROR_PARTIAL_COPY.
//  - No clipboard format is modeled, so IsClipboardFormatAvailable is not implemented.
//  - Winsock addresses format IPv4 only. Other families fail with WSAEAFNOSUPPORT.
//  - ANSI text widens one byte per character, and wide characters above 0xFF narrow to '?', as in wave4.
#pragma once
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <exception>
#include <functional>
#include <initializer_list>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>
#include "x86_guest.h"

namespace x86 {
namespace wave5 {

// Win32, MMSYS, MCI, DDRAW, WinINet and Winsock results (winerror.h, mmsystem.h, ddraw.h, wininet.h, winsock.h, commdlg.h).
constexpr uint32_t kErrAccessDenied = 5u, kErrInvalidHandle = 6u, kErrNotEnoughMemory = 8u;
constexpr uint32_t kErrInvalidParameter = 87u, kErrCallNotImplemented = 120u, kErrPartialCopy = 299u;
constexpr uint32_t kErrNoAccess = 998u, kErrCancelled = 1223u, kErrHotkeyNotRegistered = 1419u;
constexpr uint32_t kErrInternetInternalError = 12004u, kErrInternetCannotConnect = 12029u;
constexpr uint32_t kMmsysErrBadDeviceId = 2u, kMmsysErrInvalHandle = 5u, kMmsysErrNoDriver = 6u, kMmsysErrInvalParam = 11u;
constexpr uint32_t kMciErrDeviceNotInstalled = 306u;  // MCIERR_BASE (256) + 50
constexpr uint32_t kWsaEfault = 10014u, kWsaEafNoSupport = 10047u, kWsaEnoBufs = 10055u, kWsaNotInitialised = 10093u;
constexpr uint32_t kWsaNoData = 11004u;
constexpr uint32_t kSocketError = 0xffffffffu;  // SOCKET_ERROR (-1)
constexpr uint32_t kSpError = 0xffffffffu;      // SP_ERROR (-1)
constexpr uint32_t kHrInvalidArg = 0x80070057u;          // E_INVALIDARG, which is DDERR_INVALIDPARAMS
constexpr uint32_t kHrNoDirectDrawSupport = 0x887600DEu;  // MAKE_DDHRESULT(222), DDERR_NODIRECTDRAWSUPPORT

// Structure sizes, flags and pseudo handles (winuser.h, wingdi.h, commctrl.h, winnt.h, ws2def.h, wininet.h).
constexpr uint32_t kCurrentProcess = 0xffffffffu;         // GetCurrentProcess pseudo handle
constexpr uint32_t kMidiMapper = 0xffffffffu;             // MIDI_MAPPER, (UINT)-1
constexpr uint32_t kAtomMax = 0xffffu;                    // a string pointer at most this value is a resource id or an atom
constexpr uint32_t kMaxText = 0x8000u;                    // characters: the longest path or environment value
constexpr uint32_t kMaxName = 64u;                        // characters: a protocol name
constexpr uint32_t kMaxBlock = 0x10000000u;               // largest guest block a route requests
constexpr uint32_t kInputKeyboard = 1u, kInputSize = 28u;  // INPUT_KEYBOARD; a DWORD type and a 24 byte union
constexpr uint32_t kKeyAllAccess = 0x000F003Fu;           // KEY_ALL_ACCESS
constexpr uint32_t kInitCommonControlsSize = 8u;          // dwSize, dwICC
constexpr uint32_t kIccWin95Classes = 0x000000FFu;        // ICC_WIN95_CLASSES
constexpr uint32_t kDevModeAnsiSize = 156u, kDevModeWideSize = 220u;  // sizeof(DEVMODEA), sizeof(DEVMODEW)
constexpr uint32_t kDevModeSizeOffset = 36u;              // dmSize, at the same offset in both forms
constexpr uint32_t kWindowPlacementSize = 44u;            // sizeof(WINDOWPLACEMENT)
constexpr uint32_t kDeviceNotifyServiceHandle = 1u;       // DEVICE_NOTIFY_SERVICE_HANDLE; the window form is 0
constexpr uint32_t kInternetConnectionOffline = 0x20u;    // INTERNET_CONNECTION_OFFLINE
constexpr uint32_t kAfInet = 2u;
constexpr uint32_t kSockAddrInSize = 16u, kSockAddrStorageSize = 128u;

// Guest pointers are checked before use: an unmapped access faults the guest. A range that ends past 4 GiB is refused.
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
        if (uint64_t(p) + i > 0xffffffffull || !readable(mem, p + i, 1)) return false;
        const uint8_t byte = static_cast<uint8_t>(mem.r(p + i, 1));
        if (byte == 0) return true;
        if (i == max) return false;
        out.push_back(static_cast<char>(byte));
    }
    return false;
}

// Writes UTF-16 text and its NUL at p. The caller checks the range.
inline void write_wide(Memory& mem, uint32_t p, const std::u16string& text) {
    for (size_t i = 0; i < text.size(); ++i) mem.w(p + 2u * uint32_t(i), text[i], 2);
    mem.w(p + 2u * uint32_t(text.size()), 0u, 2);
}

// ANSI bytes widen one for one.
inline std::u16string widen(const std::string& text) {
    std::u16string out;
    out.reserve(text.size());
    for (char ch : text) out.push_back(static_cast<char16_t>(static_cast<uint8_t>(ch)));
    return out;
}

// Wide characters above 0xFF narrow to '?'.
inline uint8_t narrow_char(uint32_t unit) { return unit > 0xffu ? uint8_t('?') : static_cast<uint8_t>(unit); }

inline void zero_guest(Memory& mem, uint32_t addr, uint32_t size) {
    mem.write_bytes(addr, std::vector<uint8_t>(size, 0).data(), size);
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
    // Returns 0 when the request is too large or the heap cannot provide the block.
    uint32_t alloc(uint32_t bytes) {
        if (bytes > kMaxBlock) return 0u;
        uint32_t block = 0u;
        try {
            block = heap_.alloc(bytes);
        } catch (const std::exception&) {
            return 0u;
        }
        if (block) blocks_.push_back(block);
        return block;
    }

private:
    GuestHeap& heap_;
    std::vector<uint32_t> blocks_;
};

// A block that lives as long as the guest does. Returns 0 when the request is too large or the heap cannot provide it.
inline uint32_t guest_alloc(Guest& g, uint32_t bytes) {
    if (bytes > kMaxBlock) return 0u;
    try {
        return g.heap.alloc(bytes);
    } catch (const std::exception&) {
        return 0u;
    }
}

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

// ---- advapi32.dll ----

// No service control manager exists, so no service handle is ever valid.
inline uint32_t open_sc_manager_a(Guest& g, Cpu&) { return fail(g, kErrAccessDenied); }

// RegOpenKey is RegOpenKeyEx with no options and KEY_ALL_ACCESS. The registry is served by the bound RegOpenKeyExW.
inline uint32_t reg_open_key_w(Guest& g, Cpu& c) {
    return forward_route(g, c, "advapi32.dll", "RegOpenKeyExW", {c.arg(0), c.arg(1), 0u, kKeyAllAccess, c.arg(2)},
                         kErrCallNotImplemented);
}

// ---- comctl32.dll ----

// InitCommonControls is InitCommonControlsEx with ICC_WIN95_CLASSES. The bound route checks the structure size.
inline uint32_t init_common_controls(Guest& g, Cpu& c) {
    Temps temps(g.heap);
    const uint32_t icc = temps.alloc(kInitCommonControlsSize);
    if (!icc) return 0u;
    g.mem.w32(icc, kInitCommonControlsSize);
    g.mem.w32(icc + 4, kIccWin95Classes);
    static_cast<void>(forward_route(g, c, "comctl32.dll", "InitCommonControlsEx", {icc}));
    return 0u;
}

// ---- comdlg32.dll ----

// No printer exists, so the print dialog is not implemented.
inline uint32_t print_dlg_a(Guest& g, Cpu&) { return fail(g, kErrCallNotImplemented); }

// ---- ddraw.dll ----

// No DirectDraw device exists. The out pointer is cleared, then the call fails with DDERR_NODIRECTDRAWSUPPORT.
// (Overridden by register_ddraw_routes() in Guest::register_all().)
inline uint32_t direct_draw_create(Guest& g, Cpu& c) {
    const uint32_t out = c.arg(1);
    if (!writable(g.mem, out, 4)) return kHrInvalidArg;
    g.mem.w32(out, 0u);
    return kHrNoDirectDrawSupport;
}

// ---- gdi32.dll ----

// Regions are not modeled, so no region handle is created.
inline uint32_t create_rect_rgn(Guest& g, Cpu&) { return not_implemented(g); }

// No printer device context exists. Document and page calls fail with SP_ERROR.
inline uint32_t print_call_fail(Guest& g) { return fail(g, kErrInvalidHandle, kSpError); }

// Forwards to GetCharWidth32W. No route in this set binds that name, so the forward fails with ERROR_CALL_NOT_IMPLEMENTED
// unless an earlier registration binds the wide route. The ANSI code page is not modeled, as in the other ANSI routes.
inline uint32_t get_char_width32_a(Guest& g, Cpu& c) {
    return forward_route(g, c, "gdi32.dll", "GetCharWidth32W", {c.arg(0), c.arg(1), c.arg(2), c.arg(3)});
}

// ---- kernel32.dll ----

// lstrcpynA copies at most n - 1 bytes and always ends the copy with a NUL. It returns dst. A zero n returns dst and touches
// no memory. Only the source bytes up to the NUL are read, so a short source needs only its own length in dst.
inline uint32_t lstrcpyn_a(Guest& g, Cpu& c) {
    const uint32_t dst = c.arg(0), src = c.arg(1), n = c.arg(2);
    if (n == 0u) return dst;
    if (!dst || !src || n > kMaxText) return fail(g, kErrInvalidParameter);
    std::vector<uint8_t> text;
    while (text.size() + 1u < n) {
        const uint64_t at = uint64_t(src) + text.size();
        if (at > 0xffffffffull || !readable(g.mem, uint32_t(at), 1)) return fail(g, kErrNoAccess);
        const uint8_t byte = static_cast<uint8_t>(g.mem.r(uint32_t(at), 1));
        if (byte == 0u) break;
        text.push_back(byte);
    }
    const uint32_t copied = uint32_t(text.size());
    if (!writable(g.mem, dst, copied + 1u)) return fail(g, kErrInvalidParameter);
    if (copied != 0u) g.mem.write_bytes(dst, text.data(), copied);
    g.mem.w8(dst + copied, uint8_t(0));
    return dst;
}

// Windows ends the process after it shows the message. The exit code is the argument.
inline uint32_t fatal_exit(Guest& g, Cpu& c) {
    static_cast<void>(call_route(g, c, "kernel32.dll", "ExitProcess", {c.arg(0)}));
    return 0u;
}

// Only the current process pseudo handle is readable. Its bytes are copied within guest memory once both ranges pass the
// bounds and permission checks, and a size of zero copies nothing. Any other handle, a size above the cap, or a range that
// is unreadable or unwritable fails with ERROR_PARTIAL_COPY. The bytes-read count is written when it is non-null: the copied
// size on success, zero on failure.
inline uint32_t read_process_memory(Guest& g, Cpu& c) {
    constexpr uint32_t kCopyCap = 0x100000u;  // largest same-process copy in one call
    const uint32_t process = c.arg(0), base = c.arg(1), buf = c.arg(2), size = c.arg(3), read = c.arg(4);
    const bool self = process == kCurrentProcess;
    const bool ranges_ok = size == 0u || (size <= kCopyCap && readable(g.mem, base, size) && writable(g.mem, buf, size));
    if (!self || !ranges_ok) {
        if (writable(g.mem, read, 4)) g.mem.w32(read, 0u);
        return fail(g, kErrPartialCopy);
    }
    if (size != 0u) {
        const std::vector<uint8_t> bytes = g.mem.read_bytes(base, size);
        g.mem.write_bytes(buf, bytes.data(), size);
    }
    if (writable(g.mem, read, 4)) g.mem.w32(read, size);
    return 1u;
}

// ---- shell32.dll ----

// No folder dialog is shown, so the dialog counts as cancelled: NULL with ERROR_CANCELLED.
inline uint32_t sh_browse_for_folder_a(Guest& g, Cpu&) { return fail(g, kErrCancelled); }

// ---- user32.dll ----

// The text is widened. A count of -1 means NUL-terminated text, and any other count is taken as a character count.
inline uint32_t draw_text_a(Guest& g, Cpu& c) {
    const uint32_t dc = c.arg(0), text = c.arg(1), count = c.arg(2), rect = c.arg(3), format = c.arg(4);
    const int32_t chars = static_cast<int32_t>(count);
    if (!text || chars < -1 || chars > static_cast<int32_t>(kMaxText)) return fail(g, kErrInvalidParameter);
    Temps temps(g.heap);
    uint32_t wide = 0u;
    if (chars == -1) {
        if (!widen_arg(g, temps, text, wide)) return fail(g, kErrInvalidParameter);
    } else if (!widen_counted(g, temps, text, count, wide)) {
        return fail(g, kErrInvalidParameter);
    }
    return forward_route(g, c, "user32.dll", "DrawTextW", {dc, wide, count, rect, format});
}

// The ANSI DEVMODE is the wide DEVMODE with 32 byte names instead of 64 byte names. The wide route fills a temp block,
// which is then narrowed into the caller's buffer. The field offsets follow wingdi.h for both forms.
inline uint32_t enum_display_settings_a(Guest& g, Cpu& c) {
    const uint32_t device = c.arg(0), mode = c.arg(1), dm = c.arg(2);
    if (!writable(g.mem, dm, kDevModeAnsiSize)) return fail(g, kErrInvalidParameter);
    Temps temps(g.heap);
    uint32_t device_w = 0u;
    if (!widen_arg(g, temps, device, device_w)) return fail(g, kErrInvalidParameter);
    const uint32_t wide = temps.alloc(kDevModeWideSize);
    if (!wide) return fail(g, kErrNotEnoughMemory);
    zero_guest(g.mem, wide, kDevModeWideSize);
    g.mem.w(wide + kDevModeSizeOffset, kDevModeWideSize, 2);
    const uint32_t ok = forward_route(g, c, "user32.dll", "EnumDisplaySettingsW", {device_w, mode, wide});
    if (!ok) return 0u;
    const std::vector<uint8_t> src = g.mem.read_bytes(wide, kDevModeWideSize);
    const auto unit_at = [&src](size_t at) -> uint8_t {
        return narrow_char(static_cast<uint32_t>(src[at]) | (static_cast<uint32_t>(src[at + 1]) << 8));
    };
    std::vector<uint8_t> out(kDevModeAnsiSize, 0);
    for (size_t i = 0; i < 32; ++i) out[i] = unit_at(2 * i);                       // dmDeviceName
    std::memcpy(out.data() + 32, src.data() + 64, 38);                             // dmSpecVersion to dmCollate
    for (size_t i = 0; i < 32; ++i) out[70 + i] = unit_at(102 + 2 * i);            // dmFormName
    std::memcpy(out.data() + 102, src.data() + 166, 54);                           // dmLogPixels to the end
    out[kDevModeSizeOffset] = static_cast<uint8_t>(kDevModeAnsiSize & 0xffu);
    out[kDevModeSizeOffset + 1] = static_cast<uint8_t>(kDevModeAnsiSize >> 8);
    g.mem.write_bytes(dm, out.data(), kDevModeAnsiSize);
    return ok;
}

// No clipboard format is modeled, so the query is not implemented and reports no format.
inline uint32_t is_clipboard_format_available(Guest& g, Cpu&) { return not_implemented(g); }

// keybd_event is SendInput with one keyboard INPUT: a DWORD type, then a 24 byte union whose KEYBDINPUT holds wVk, wScan,
// dwFlags, time and dwExtraInfo at offsets 4, 6, 8, 12 and 16.
inline uint32_t keybd_event_route(Guest& g, Cpu& c) {
    const uint32_t vk = c.arg(0) & 0xffu, scan = c.arg(1) & 0xffu, flags = c.arg(2), extra = c.arg(3);
    Temps temps(g.heap);
    const uint32_t input = temps.alloc(kInputSize);
    if (!input) return 0u;
    zero_guest(g.mem, input, kInputSize);
    g.mem.w32(input, kInputKeyboard);
    g.mem.w(input + 4, vk, 2);
    g.mem.w(input + 6, scan, 2);
    g.mem.w32(input + 8, flags);
    g.mem.w32(input + 16, extra);
    static_cast<void>(forward_route(g, c, "user32.dll", "SendInput", {1u, input, kInputSize}));
    return 0u;
}

// A resource id passes through unchanged. A name is widened, and the wide route resolves it.
inline uint32_t load_accelerators_a(Guest& g, Cpu& c) {
    const uint32_t instance = c.arg(0), name = c.arg(1);
    Temps temps(g.heap);
    uint32_t name_w = name;
    if (name > kAtomMax && !widen_arg(g, temps, name, name_w)) return fail(g, kErrInvalidParameter);
    return forward_route(g, c, "user32.dll", "LoadAcceleratorsW", {instance, name_w});
}

// No accelerator table is loaded from a resource, so the load is not implemented.
inline uint32_t load_accelerators_w(Guest& g, Cpu&) { return not_implemented(g); }

// No accelerator handle is ever valid, so nothing is translated.
inline uint32_t translate_accelerator(Guest& g, Cpu& c) { return no_handle(g, c); }

// The placement block is checked. The window placement is not applied.
inline uint32_t set_window_placement(Guest& g, Cpu& c) {
    const uint32_t placement = c.arg(1);
    if (!readable(g.mem, placement, kWindowPlacementSize) || g.mem.r32(placement) != kWindowPlacementSize)
        return fail(g, kErrInvalidParameter);
    return not_implemented(g);
}

// No hotkey can be registered, so none is ever in the table.
inline uint32_t register_hot_key(Guest& g, Cpu&) { return not_implemented(g); }
inline uint32_t unregister_hot_key(Guest& g, Cpu&) { return fail(g, kErrHotkeyNotRegistered); }

// The power setting GUID is read, and a flag other than the window or service form is refused. No power notification is
// ever delivered, so the registration is not implemented and returns NULL.
inline uint32_t register_power_setting_notification(Guest& g, Cpu& c) {
    const uint32_t guid = c.arg(1), flags = c.arg(2);
    if (!readable(g.mem, guid, 16) || flags > kDeviceNotifyServiceHandle) return fail(g, kErrInvalidParameter);
    return not_implemented(g);
}

// No frame is drawn, because brushes are not modeled.
inline uint32_t frame_rect(Guest& g, Cpu&) { return not_implemented(g); }

// ---- wininet.dll ----

// Every connection fails with ERROR_INTERNET_CANNOT_CONNECT. A null handle is ERROR_INVALID_HANDLE.
inline uint32_t no_network(Guest& g, uint32_t handle) {
    return fail(g, handle ? kErrInternetCannotConnect : kErrInvalidHandle);
}

// URL parsing is not modeled, so the call fails with ERROR_INTERNET_INTERNAL_ERROR.
inline uint32_t internet_url_unsupported(Guest& g, Cpu&) { return fail(g, kErrInternetInternalError); }

// The host is offline. The flags word is written when it is writable, and the call returns FALSE.
inline uint32_t internet_get_connected_state(Guest& g, Cpu& c) {
    const uint32_t flags = c.arg(0);
    if (!writable(g.mem, flags, 4)) return fail(g, kErrInvalidParameter);
    g.mem.w32(flags, kInternetConnectionOffline);
    return 0u;
}

// ---- winmm.dll ----

// The MCI error text is not modeled, so the lookup fails.
inline uint32_t mci_get_error_string_a(Guest&, Cpu&) { return 0u; }

// No MCI device is installed, so every command reports MCIERR_DEVICE_NOT_INSTALLED.
inline uint32_t mci_send_command_a(Guest&, Cpu&) { return kMciErrDeviceNotInstalled; }

// The return buffer is cleared when it is writable. The command reports MCIERR_DEVICE_NOT_INSTALLED.
inline uint32_t mci_send_string_a(Guest& g, Cpu& c) {
    const uint32_t ret = c.arg(1), ret_len = c.arg(2);
    if (writable(g.mem, ret, ret_len)) g.mem.w8(ret, uint8_t(0));
    return kMciErrDeviceNotInstalled;
}

// No MIDI output is installed. A MIDI_MAPPER open has no driver, and any other id is out of range.
inline uint32_t midi_out_open(Guest& g, Cpu& c) {
    const uint32_t handle = c.arg(0), device = c.arg(1);
    if (!writable(g.mem, handle, 4)) return kMmsysErrInvalParam;
    g.mem.w32(handle, 0u);
    return device == kMidiMapper ? kMmsysErrNoDriver : kMmsysErrBadDeviceId;
}

inline uint32_t midi_out_get_dev_caps_a(Guest&, Cpu& c) {
    return c.arg(0) == kMidiMapper ? kMmsysErrNoDriver : kMmsysErrBadDeviceId;
}

// No MIDI output handle is ever valid.
inline uint32_t midi_out_invalid_handle(Guest&, Cpu&) { return kMmsysErrInvalHandle; }

// ---- ws2_32.dll ----

// Winsock calls need WSAStartup first. The error sits in the thread's last-error slot, as the other ws2_32 routes keep it.
inline uint32_t wsa_error(Guest& g, uint32_t error) { return fail(g, error, kSocketError); }

// The protocol database. The name is matched without regard to case.
struct Protocol {
    const char* name;
    const char* alias;
    uint32_t number;
};
constexpr Protocol kProtocols[] = {{"ip", "IP", 0u}, {"icmp", "ICMP", 1u}, {"tcp", "TCP", 6u}, {"udp", "UDP", 17u}};

// Each PROTOENT is built once and kept, so repeated lookups return the same block.
struct ProtoState {
    std::map<std::string, uint32_t> entries;  // lowercase name -> PROTOENT address
};

// getprotobyname returns a PROTOENT: a name pointer, an alias array and the protocol number. An unknown or overlong name
// fails with WSANO_DATA, and an unreadable name pointer fails with WSAEFAULT. Blocks already allocated are released when a
// later allocation fails, so a failed lookup leaves no guest heap behind.
inline uint32_t getprotobyname_route(Guest& g, const std::shared_ptr<ProtoState>& st, Cpu& c) {
    if (!g.host.wsa_startup_count) return fail(g, kWsaNotInitialised);
    std::string name;
    if (!readable(g.mem, c.arg(0), 1)) return fail(g, kWsaEfault);
    if (!read_ansi(g.mem, c.arg(0), kMaxName, name)) return fail(g, kWsaNoData);
    for (char& ch : name) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    const Protocol* hit = nullptr;
    for (const Protocol& p : kProtocols) {
        if (name == p.name) hit = &p;
    }
    if (!hit) return fail(g, kWsaNoData);
    const auto found = st->entries.find(name);
    if (found != st->entries.end()) return found->second;
    const uint32_t name_len = uint32_t(std::strlen(hit->name)) + 1u, alias_len = uint32_t(std::strlen(hit->alias)) + 1u;
    const uint32_t entry = guest_alloc(g, 12u), aliases = guest_alloc(g, 8u);
    const uint32_t name_p = guest_alloc(g, name_len), alias_p = guest_alloc(g, alias_len);
    if (!entry || !aliases || !name_p || !alias_p) {
        for (uint32_t block : {entry, aliases, name_p, alias_p}) {
            if (block) g.heap.release(block);
        }
        return fail(g, kWsaEnoBufs);
    }
    g.mem.write_bytes(name_p, hit->name, name_len);
    g.mem.write_bytes(alias_p, hit->alias, alias_len);
    g.mem.w32(aliases, alias_p);
    g.mem.w32(aliases + 4, 0u);
    g.mem.w32(entry, name_p);
    g.mem.w32(entry + 4, aliases);
    g.mem.w(entry + 8, hit->number, 2);
    g.mem.w(entry + 10, 0u, 2);
    st->entries[name] = entry;
    return entry;
}

// Formats an AF_INET address as "a.b.c.d:port", or as "a.b.c.d" when sin_port is zero. The port is network order in the guest
// sockaddr and is shown in host order.
// The length of the text, NUL included, is written to the length dword. A short buffer fails with WSAEFAULT.
inline uint32_t wsa_address_to_string_a(Guest& g, Cpu& c) {
    const uint32_t addr = c.arg(0), addr_len = c.arg(1), out = c.arg(3), out_len = c.arg(4);
    if (!g.host.wsa_startup_count) return wsa_error(g, kWsaNotInitialised);
    if (!writable(g.mem, out_len, 4)) return wsa_error(g, kWsaEfault);
    if (addr_len < kSockAddrInSize || addr_len > kSockAddrStorageSize || !readable(g.mem, addr, kSockAddrInSize))
        return wsa_error(g, kWsaEfault);
    if (g.mem.r(addr, 2) != kAfInet) return wsa_error(g, kWsaEafNoSupport);
    const uint32_t port = (g.mem.r(addr + 2, 1) << 8) | g.mem.r(addr + 3, 1);
    char text[32];
    const uint32_t b0 = g.mem.r(addr + 4, 1), b1 = g.mem.r(addr + 5, 1), b2 = g.mem.r(addr + 6, 1), b3 = g.mem.r(addr + 7, 1);
    if (port != 0u) std::snprintf(text, sizeof text, "%u.%u.%u.%u:%u", b0, b1, b2, b3, port);
    else std::snprintf(text, sizeof text, "%u.%u.%u.%u", b0, b1, b2, b3);
    const uint32_t needed = uint32_t(std::strlen(text) + 1u);
    const bool fits = out != 0u && g.mem.r32(out_len) >= needed && writable(g.mem, out, needed);
    g.mem.w32(out_len, needed);
    if (!fits) return wsa_error(g, kWsaEfault);
    g.mem.write_bytes(out, text, needed);
    return 0u;
}

// Binds a route unless the name is already bound.
inline void bind_route(Guest& g, const char* dll, const char* name, unsigned argc, std::function<uint32_t(Cpu&)> fn) {
    if (g.reg.map.count({std::string(dll), Registry::key_sym(name)})) return;
    g.reg.add(dll, name, Conv::Stdcall, argc, std::move(fn));
}

// Binds an ordinal unless it is already bound.
inline void bind_ordinal(Guest& g, const char* dll, uint16_t ordinal, const char* name) {
    if (g.reg.ordinals.count({std::string(dll), ordinal})) return;
    g.reg.add_ordinal(dll, ordinal, name);
}

}  // namespace wave5

// Registers the 62 exports above, plus comctl32.dll #17 and ws2_32.dll #53. Names and ordinals that are already bound are
// left alone, so a second call changes nothing.
inline void register_wave5_routes(Guest& g) {
    auto protos = std::make_shared<wave5::ProtoState>();

    // advapi32.dll (5)
    wave5::bind_route(g, "advapi32.dll", "CloseServiceHandle", 1, [&g](Cpu& c) -> uint32_t { return wave5::no_handle(g, c); });
    wave5::bind_route(g, "advapi32.dll", "OpenSCManagerA", 3, [&g](Cpu& c) -> uint32_t { return wave5::open_sc_manager_a(g, c); });
    wave5::bind_route(g, "advapi32.dll", "OpenServiceA", 3, [&g](Cpu& c) -> uint32_t { return wave5::no_handle(g, c); });
    wave5::bind_route(g, "advapi32.dll", "RegOpenKeyW", 3, [&g](Cpu& c) -> uint32_t { return wave5::reg_open_key_w(g, c); });
    wave5::bind_route(g, "advapi32.dll", "StartServiceA", 3, [&g](Cpu& c) -> uint32_t { return wave5::no_handle(g, c); });

    // comctl32.dll (1 name, plus ordinal #17)
    wave5::bind_route(g, "comctl32.dll", "InitCommonControls", 0, [&g](Cpu& c) -> uint32_t { return wave5::init_common_controls(g, c); });
    wave5::bind_ordinal(g, "comctl32.dll", 17, "InitCommonControls");

    // comdlg32.dll (1)
    wave5::bind_route(g, "comdlg32.dll", "PrintDlgA", 1, [&g](Cpu& c) -> uint32_t { return wave5::print_dlg_a(g, c); });

    // ddraw.dll (1)
    wave5::bind_route(g, "ddraw.dll", "DirectDrawCreate", 3, [&g](Cpu& c) -> uint32_t { return wave5::direct_draw_create(g, c); });

    // gdi32.dll (6)
    wave5::bind_route(g, "gdi32.dll", "CreateRectRgn", 4, [&g](Cpu& c) -> uint32_t { return wave5::create_rect_rgn(g, c); });
    wave5::bind_route(g, "gdi32.dll", "EndDoc", 1, [&g](Cpu&) -> uint32_t { return wave5::print_call_fail(g); });
    wave5::bind_route(g, "gdi32.dll", "EndPage", 1, [&g](Cpu&) -> uint32_t { return wave5::print_call_fail(g); });
    wave5::bind_route(g, "gdi32.dll", "GetCharWidth32A", 4, [&g](Cpu& c) -> uint32_t { return wave5::get_char_width32_a(g, c); });
    wave5::bind_route(g, "gdi32.dll", "StartDocA", 2, [&g](Cpu&) -> uint32_t { return wave5::print_call_fail(g); });
    wave5::bind_route(g, "gdi32.dll", "StartPage", 1, [&g](Cpu&) -> uint32_t { return wave5::print_call_fail(g); });

    // kernel32.dll (17)
    wave5::bind_route(g, "kernel32.dll", "ClearCommBreak", 1, [&g](Cpu& c) -> uint32_t { return wave5::no_handle(g, c); });
    wave5::bind_route(g, "kernel32.dll", "ClearCommError", 3, [&g](Cpu& c) -> uint32_t { return wave5::no_handle(g, c); });
    wave5::bind_route(g, "kernel32.dll", "EscapeCommFunction", 2, [&g](Cpu& c) -> uint32_t { return wave5::no_handle(g, c); });
    wave5::bind_route(g, "kernel32.dll", "FatalExit", 1, [&g](Cpu& c) -> uint32_t { return wave5::fatal_exit(g, c); });
    wave5::bind_route(g, "kernel32.dll", "GetCommModemStatus", 2, [&g](Cpu& c) -> uint32_t { return wave5::no_handle(g, c); });
    wave5::bind_route(g, "kernel32.dll", "GetCommState", 2, [&g](Cpu& c) -> uint32_t { return wave5::no_handle(g, c); });
    wave5::bind_route(g, "kernel32.dll", "GetLargestConsoleWindowSize", 1, [&g](Cpu& c) -> uint32_t { return wave5::no_handle(g, c); });
    wave5::bind_route(g, "kernel32.dll", "lstrcpynA", 3, [&g](Cpu& c) -> uint32_t { return wave5::lstrcpyn_a(g, c); });
    wave5::bind_route(g, "kernel32.dll", "ReadConsoleOutputCharacterA", 5, [&g](Cpu& c) -> uint32_t { return wave5::no_handle(g, c); });
    wave5::bind_route(g, "kernel32.dll", "ReadProcessMemory", 5, [&g](Cpu& c) -> uint32_t { return wave5::read_process_memory(g, c); });
    wave5::bind_route(g, "kernel32.dll", "SetCommState", 2, [&g](Cpu& c) -> uint32_t { return wave5::no_handle(g, c); });
    wave5::bind_route(g, "kernel32.dll", "SetCommTimeouts", 2, [&g](Cpu& c) -> uint32_t { return wave5::no_handle(g, c); });
    wave5::bind_route(g, "kernel32.dll", "SetConsoleScreenBufferSize", 2, [&g](Cpu& c) -> uint32_t { return wave5::no_handle(g, c); });
    wave5::bind_route(g, "kernel32.dll", "SetConsoleWindowInfo", 3, [&g](Cpu& c) -> uint32_t { return wave5::no_handle(g, c); });
    wave5::bind_route(g, "kernel32.dll", "SetNamedPipeHandleState", 4, [&g](Cpu& c) -> uint32_t { return wave5::no_handle(g, c); });
    wave5::bind_route(g, "kernel32.dll", "TransactNamedPipe", 7, [&g](Cpu& c) -> uint32_t { return wave5::no_handle(g, c); });
    wave5::bind_route(g, "kernel32.dll", "WriteConsoleInputA", 4, [&g](Cpu& c) -> uint32_t { return wave5::no_handle(g, c); });

    // shell32.dll (1)
    wave5::bind_route(g, "shell32.dll", "SHBrowseForFolderA", 1, [&g](Cpu& c) -> uint32_t { return wave5::sh_browse_for_folder_a(g, c); });

    // user32.dll (13)
    wave5::bind_route(g, "user32.dll", "DrawTextA", 5, [&g](Cpu& c) -> uint32_t { return wave5::draw_text_a(g, c); });
    wave5::bind_route(g, "user32.dll", "EnumDisplaySettingsA", 3, [&g](Cpu& c) -> uint32_t { return wave5::enum_display_settings_a(g, c); });
    wave5::bind_route(g, "user32.dll", "FrameRect", 3, [&g](Cpu& c) -> uint32_t { return wave5::frame_rect(g, c); });
    wave5::bind_route(g, "user32.dll", "IsClipboardFormatAvailable", 1, [&g](Cpu& c) -> uint32_t { return wave5::is_clipboard_format_available(g, c); });
    wave5::bind_route(g, "user32.dll", "keybd_event", 4, [&g](Cpu& c) -> uint32_t { return wave5::keybd_event_route(g, c); });
    wave5::bind_route(g, "user32.dll", "LoadAcceleratorsA", 2, [&g](Cpu& c) -> uint32_t { return wave5::load_accelerators_a(g, c); });
    wave5::bind_route(g, "user32.dll", "LoadAcceleratorsW", 2, [&g](Cpu& c) -> uint32_t { return wave5::load_accelerators_w(g, c); });
    wave5::bind_route(g, "user32.dll", "RegisterHotKey", 4, [&g](Cpu& c) -> uint32_t { return wave5::register_hot_key(g, c); });
    wave5::bind_route(g, "user32.dll", "SetWindowPlacement", 2, [&g](Cpu& c) -> uint32_t { return wave5::set_window_placement(g, c); });
    wave5::bind_route(g, "user32.dll", "TranslateAcceleratorA", 3, [&g](Cpu& c) -> uint32_t { return wave5::translate_accelerator(g, c); });
    wave5::bind_route(g, "user32.dll", "TranslateAcceleratorW", 3, [&g](Cpu& c) -> uint32_t { return wave5::translate_accelerator(g, c); });
    wave5::bind_route(g, "user32.dll", "UnregisterHotKey", 2, [&g](Cpu& c) -> uint32_t { return wave5::unregister_hot_key(g, c); });
    wave5::bind_route(g, "user32.dll", "RegisterPowerSettingNotification", 3, [&g](Cpu& c) -> uint32_t { return wave5::register_power_setting_notification(g, c); });

    // wininet.dll (4)
    wave5::bind_route(g, "wininet.dll", "HttpEndRequestW", 4, [&g](Cpu& c) -> uint32_t { return wave5::no_network(g, c.arg(0)); });
    wave5::bind_route(g, "wininet.dll", "InternetCanonicalizeUrlA", 4, [&g](Cpu& c) -> uint32_t { return wave5::internet_url_unsupported(g, c); });
    wave5::bind_route(g, "wininet.dll", "InternetCrackUrlA", 4, [&g](Cpu& c) -> uint32_t { return wave5::internet_url_unsupported(g, c); });
    wave5::bind_route(g, "wininet.dll", "InternetGetConnectedState", 2, [&g](Cpu& c) -> uint32_t { return wave5::internet_get_connected_state(g, c); });

    // winmm.dll (11)
    wave5::bind_route(g, "winmm.dll", "mciGetErrorStringA", 3, [&g](Cpu& c) -> uint32_t { return wave5::mci_get_error_string_a(g, c); });
    wave5::bind_route(g, "winmm.dll", "mciSendCommandA", 4, [&g](Cpu& c) -> uint32_t { return wave5::mci_send_command_a(g, c); });
    wave5::bind_route(g, "winmm.dll", "mciSendStringA", 4, [&g](Cpu& c) -> uint32_t { return wave5::mci_send_string_a(g, c); });
    wave5::bind_route(g, "winmm.dll", "midiOutClose", 1, [&g](Cpu& c) -> uint32_t { return wave5::midi_out_invalid_handle(g, c); });
    wave5::bind_route(g, "winmm.dll", "midiOutGetDevCapsA", 3, [&g](Cpu& c) -> uint32_t { return wave5::midi_out_get_dev_caps_a(g, c); });
    wave5::bind_route(g, "winmm.dll", "midiOutGetNumDevs", 0, [](Cpu&) -> uint32_t { return 0u; });
    wave5::bind_route(g, "winmm.dll", "midiOutLongMsg", 3, [&g](Cpu& c) -> uint32_t { return wave5::midi_out_invalid_handle(g, c); });
    wave5::bind_route(g, "winmm.dll", "midiOutOpen", 5, [&g](Cpu& c) -> uint32_t { return wave5::midi_out_open(g, c); });
    wave5::bind_route(g, "winmm.dll", "midiOutPrepareHeader", 3, [&g](Cpu& c) -> uint32_t { return wave5::midi_out_invalid_handle(g, c); });
    wave5::bind_route(g, "winmm.dll", "midiOutShortMsg", 2, [&g](Cpu& c) -> uint32_t { return wave5::midi_out_invalid_handle(g, c); });
    wave5::bind_route(g, "winmm.dll", "midiOutUnprepareHeader", 3, [&g](Cpu& c) -> uint32_t { return wave5::midi_out_invalid_handle(g, c); });

    // ws2_32.dll (2 names, plus ordinal #53 for getprotobyname)
    wave5::bind_route(g, "ws2_32.dll", "getprotobyname", 1, [&g, protos](Cpu& c) -> uint32_t { return wave5::getprotobyname_route(g, protos, c); });
    wave5::bind_ordinal(g, "ws2_32.dll", 53, "getprotobyname");
    wave5::bind_route(g, "ws2_32.dll", "WSAAddressToStringA", 5, [&g](Cpu& c) -> uint32_t { return wave5::wsa_address_to_string_a(g, c); });
}

}  // namespace x86
