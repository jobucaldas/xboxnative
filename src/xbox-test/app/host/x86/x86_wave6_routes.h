// SPDX-License-Identifier: GPL-3.0-or-later
// PE32 routes: 122 route names and 7 ordinal entries that Guest::register_all() and the earlier
// route sets do not bind. The names span 15 DLLs. They are the 115 listed exports plus the 7 bindings that the ordinal
// entries ws2_32.dll #55, #56, #103, #108 and #113, and wsock32.dll #103 and #108, resolve to.
// register_wave6_routes() skips every name and ordinal that is already bound, so a second call changes nothing.
//
// Stdcall argument counts come from the Wine headers in /usr/include/wine/windows. ReportFault is declared in errorrep.h
// there. The ordinal names come from the export tables of Wine's ws2_32.dll and wsock32.dll: #103 is WSAAsyncGetHostByName
// and #108 is WSACancelAsyncRequest. Winsock names the ordinals as WinSock 1.1 does.
//
// Each route does one of these:
//  - Keeps real state: atoms (GlobalAddAtomA), scroll positions and ranges, the clipboard viewer chain, palette objects and
//    their DC selection, the common dialog extended error, the process heap list and the thread times.
//  - Converts a real value: FileTimeToDosDateTime (UTC, since the host has no time zone database), CharLowerA (ASCII
//    letters only), GetProfileStringA (no profile file exists, so the default string is returned), GetNumaHighestNodeNumber
//    (one node), VirtualLock (the range must be mapped), PathIsDirectoryW (via GetFileAttributesW).
//  - Forwards to a route that is already bound when that route does the same work. DefMDIChildProcA goes to DefWindowProcA,
//    DrawTextExA to DrawTextA, SendMessageTimeoutA to SendMessageA, MapVirtualKeyExW to MapVirtualKeyW, WSAConnect to
//    connect and WSASocketA to socket. RegGetValueA uses RegOpenKeyExA, RegQueryValueExA and RegCloseKey. An unbound target
//    fails with ERROR_CALL_NOT_IMPLEMENTED.
//  - Fails closed: WinExec returns 5 (ERROR_ACCESS_DENIED) and ShellExecuteExA fails with ERROR_ACCESS_DENIED. No process
//    is started.
//  - Reports the surface's lack of a model: fibers, timer queues, I/O completion ports, fonts, regions, icons, dialogs,
//    cursors, IME contexts, cryptographic providers, event logs, network name lookup and Direct3D 8 have no backend here.
//    Each fails with ERROR_CALL_NOT_IMPLEMENTED or with the code that the API returns for a handle this host does not have.
//  - Checks every guest range before it reads or writes it. A range that ends past 4 GiB is refused, so a wrapped pointer
//    fails instead of reaching the guest memory map.
//
// GetPropA and RemovePropA forward to GetPropW and RemovePropW, so they read the window property store that SetPropW
// fills. SetKeyboardState and SetSysColors fail because GetKeyboardState and GetSysColor keep their own state in other
// headers, and this header does not write into it. Palettes, accelerator tables, scroll bars and clipboard viewers stop
// at 4096 entries each, and a new entry past that fails with ERROR_NOT_ENOUGH_MEMORY.
#pragma once
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <exception>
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
namespace wave6 {

// Win32, WinSock, CryptoAPI, NT status and common dialog codes (winerror.h, winsock.h, wincrypt.h, commdlg.h, winnt.h).
constexpr uint32_t kErrAccessDenied = 5u, kErrInvalidHandle = 6u, kErrNotEnoughMemory = 8u;
constexpr uint32_t kErrInvalidParameter = 87u, kErrCallNotImplemented = 120u, kErrNotLocked = 158u;
constexpr uint32_t kErrNoMoreItems = 259u, kErrInvalidAddress = 487u, kErrNoAccess = 998u;
constexpr uint32_t kErrInvalidWindowHandle = 1400u, kErrClassDoesNotExist = 1411u;
constexpr uint32_t kWsaEfault = 10014u, kWsaEinval = 10022u, kWsaEopNotSupp = 10045u;
constexpr uint32_t kWsaHostNotFound = 11001u, kWsaNoData = 11004u;
constexpr uint32_t kNteBadUid = 0x80090001u, kNteBadHash = 0x80090002u, kNteBadKey = 0x80090003u;
constexpr uint32_t kCryptENotFound = 0x80092004u;
constexpr uint32_t kStatusNotSupported = 0xC00000BBu, kStatusInvalidHandle = 0xC0000008u;
constexpr uint32_t kCdErrInitialization = 0x0002u, kCdErrDialogFailure = 0xFFFFu;

// Return values (winuser.h, wingdi.h, winsock2.h, winbase.h, winreg.h). The -1 results are stored as their 32-bit forms.
constexpr uint32_t kDispChangeSuccessful = 0u, kDispChangeBadMode = 0xFFFFFFFEu;  // DISP_CHANGE_BADMODE is -2
constexpr uint32_t kDlgFailed = 0xFFFFFFFFu;                                       // -1
constexpr uint32_t kGdiError = 0xFFFFFFFFu, kRgnError = 0u, kSysPalError = 0u;
constexpr uint32_t kSysPalStatic = 1u, kSysPalNoStatic = 2u;
constexpr uint32_t kSocketError = 0xFFFFFFFFu, kInvalidSocket = 0xFFFFFFFFu, kWsaFlagOverlapped = 0x1u;
constexpr uint32_t kFileAttributeDirectory = 0x10u, kInvalidFileAttributes = 0xFFFFFFFFu;
constexpr uint32_t kKeyRead = 0x20019u;   // KEY_READ: READ_CONTROL | KEY_QUERY_VALUE | KEY_ENUMERATE_SUB_KEYS | KEY_NOTIFY
constexpr uint32_t kRrfRtAny = 0xFFFFu;   // RRF_RT_ANY

// Pseudo handles and structure sizes (winbase.h, winuser.h, shellapi.h, wingdi.h, winnt.h).
constexpr uint32_t kCurrentThread = 0xFFFFFFFEu;   // GetCurrentThread
constexpr uint32_t kRectSize = 16u, kFileTimeSize = 8u, kDlgTemplateSize = 18u;  // RECT, FILETIME, DLGTEMPLATE
constexpr uint32_t kWndClassASize = 40u, kWndClassExASize = 48u;               // WNDCLASSA, WNDCLASSEXA
constexpr uint32_t kShellExecInfoSize = 60u;                                    // SHELLEXECUTEINFOA on PE32
constexpr uint32_t kShellExecHInstAppOffset = 32u, kShellExecHProcessOffset = 56u;
constexpr uint32_t kLogPaletteVersion = 0x300u, kMaxPalette = 1024u;
constexpr uint32_t kAtomMax = 0xFFFFu;  // a pointer at most kAtomMax is an integer atom
constexpr uint32_t kMaxText = 0x8000u, kMaxName = 255u;        // characters: the longest value a route reads
constexpr uint32_t kMaxBlock = 0x10000000u;                    // largest guest block a route requests
constexpr size_t kMaxPalettes = 4096, kMaxAccelerators = 4096, kMaxScrollBars = 4096, kMaxClipboardViewers = 4096;
constexpr uint32_t kHandleStep = 4u, kHandleFirst = 0x79000000u;  // palette and accelerator handles
constexpr uint64_t kFileTimeUnixEpoch = 116444736000000000ull;  // FILETIME ticks from 1601-01-01 to 1970-01-01

// Guest pointers are checked before use. A range that ends past 4 GiB is refused.
inline bool readable(const Memory& mem, uint32_t addr, uint32_t size) {
    return addr != 0 && size != 0 && uint64_t(addr) + size <= 0x100000000ull && mem.range_accessible(addr, size, PROT_R);
}
inline bool writable(const Memory& mem, uint32_t addr, uint32_t size) {
    return addr != 0 && size != 0 && uint64_t(addr) + size <= 0x100000000ull && mem.range_accessible(addr, size, PROT_W);
}
// An array of `count` elements of `elem` bytes. The product is taken in 64 bits, so it cannot wrap.
inline bool readable_array(const Memory& mem, uint32_t addr, uint64_t count, uint32_t elem) {
    const uint64_t bytes = count * elem;
    return bytes != 0 && bytes <= 0xffffffffull && readable(mem, addr, uint32_t(bytes));
}
inline bool writable_array(const Memory& mem, uint32_t addr, uint64_t count, uint32_t elem) {
    const uint64_t bytes = count * elem;
    return bytes != 0 && bytes <= 0xffffffffull && writable(mem, addr, uint32_t(bytes));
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

// ASCII letters only, as in the C locale. Bytes above 0x7F are left alone, since no ANSI code page is modeled.
inline uint8_t lower_byte(uint8_t b) { return (b >= 'A' && b <= 'Z') ? static_cast<uint8_t>(b + 32u) : b; }
inline char16_t lower_unit(char16_t u) { return (u >= u'A' && u <= u'Z') ? static_cast<char16_t>(u + 32u) : u; }
inline std::string fold(const std::string& text) {
    std::string out(text);
    for (char& ch : out) ch = static_cast<char>(lower_byte(static_cast<uint8_t>(ch)));
    return out;
}

inline void zero_guest(Memory& mem, uint32_t addr, uint32_t size) {
    mem.write_bytes(addr, std::vector<uint8_t>(size, 0).data(), size);
}
inline void write_filetime(Memory& mem, uint32_t addr, uint64_t ticks) {
    mem.w32(addr, static_cast<uint32_t>(ticks & 0xffffffffull));
    mem.w32(addr + 4u, static_cast<uint32_t>(ticks >> 32));
}

// The current time as FILETIME ticks (100 ns since 1601-01-01 UTC).
inline uint64_t now_filetime() {
    const int64_t ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    return static_cast<uint64_t>(ns) / 100u + kFileTimeUnixEpoch;
}

// The MS-DOS date and time for a FILETIME, read as UTC. False when the year is outside 1980 to 2107, which DOS cannot hold.
inline bool dos_date_time(uint64_t ticks, uint32_t& date, uint32_t& dos_time) {
    if (ticks < kFileTimeUnixEpoch) return false;
    const uint64_t secs = (ticks - kFileTimeUnixEpoch) / 10000000ull;
    const uint64_t days = secs / 86400ull, rem = secs % 86400ull;
    // Civil date from a day count since 1970-01-01 (proleptic Gregorian calendar).
    const int64_t z = static_cast<int64_t>(days) + 719468;
    const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    const int64_t doe = z - era * 146097;
    const int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const int64_t mp = (5 * doy + 2) / 153;
    const int64_t day = doy - (153 * mp + 2) / 5 + 1;
    const int64_t month = mp < 10 ? mp + 3 : mp - 9;
    const int64_t year = yoe + era * 400 + (month <= 2 ? 1 : 0);
    if (year < 1980 || year > 2107) return false;
    date = (static_cast<uint32_t>(year - 1980) << 9) | (static_cast<uint32_t>(month) << 5) | static_cast<uint32_t>(day);
    dos_time = (static_cast<uint32_t>(rem / 3600) << 11) | (static_cast<uint32_t>(rem % 3600 / 60) << 5)
             | static_cast<uint32_t>(rem % 60 / 2);
    return true;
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
    // Returns 0 when the request is too large or the heap cannot provide the block. Never throws into the guest.
    uint32_t alloc(uint32_t bytes) {
        if (bytes == 0 || bytes > kMaxBlock) return 0u;
        const uint32_t block = heap_.try_alloc(bytes);
        if (block) blocks_.push_back(block);
        return block;
    }

private:
    GuestHeap& heap_;
    std::vector<uint32_t> blocks_;
};

// The stack dwords a forwarded call overwrites. They are restored when it returns, also on a throw, so the caller's frame
// is intact whatever the callee's arity.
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

// Whether dll!name is bound. Used before a route that needs several forward targets.
inline bool bound(const Guest& g, const char* dll, const char* name) {
    return g.reg.map.count({std::string(dll), Registry::key_sym(name)}) != 0;
}

// Sets the Win32 error and returns `value`.
inline uint32_t fail(Guest& g, uint32_t error, uint32_t value = 0u) {
    g.set_last_error(error);
    return value;
}

// ERROR_CALL_NOT_IMPLEMENTED: the surface has no state or backend for this call.
inline uint32_t not_implemented(Guest& g, uint32_t value = 0u) { return fail(g, kErrCallNotImplemented, value); }

// A handle that is not open here: ERROR_INVALID_HANDLE, and the FALSE or NULL result of the call.
inline uint32_t bad_handle(Guest& g) { return fail(g, kErrInvalidHandle); }

// The result of a bound route, or ERROR_CALL_NOT_IMPLEMENTED with `value` when the route is not bound.
inline uint32_t forward(Guest& g, Cpu& c, const char* dll, const char* name, std::initializer_list<uint32_t> args,
                        uint32_t value = 0u) {
    const auto ret = call_route(g, c, dll, name, args);
    if (!ret) return fail(g, kErrCallNotImplemented, value);
    return *ret;
}

// Route state shared by the routes of one registration.
struct Scroll {
    int32_t pos = 0, lo = 0, hi = 100;  // a scroll bar starts at 0 with the range 0 to 100
};
struct State {
    uint64_t start_ft = 0;                                         // FILETIME the process state was created at
    std::map<std::pair<uint32_t, uint32_t>, Scroll> scrolls;       // (window, bar) -> scroll state
    std::vector<uint32_t> clipboard_chain;                         // viewers, next viewer first
    uint32_t cd_error = 0u;                                        // CommDlgExtendedError
    uint32_t system_palette_use = kSysPalStatic;
    std::map<uint32_t, std::vector<uint32_t>> palettes;            // palette handle -> PALETTEENTRY values
    std::map<uint32_t, uint32_t> dc_palette;                       // DC -> selected palette, 0 when none
    std::map<uint32_t, uint32_t> accelerators;                     // accelerator table handle -> entry count
    uint32_t next_handle = kHandleFirst;
};

// Whether a DC handle is open in the guest. Both the guest DC table and the host DC table are checked.
inline bool dc_known(const Guest& g, uint32_t hdc) {
    return hdc != 0 && (g.gdi_dcs.count(hdc) != 0 || g.host.dc_handles.count(hdc) != 0);
}

// A handle for a new palette or accelerator table. Values the GDI table already holds are skipped. 0 when none is free.
inline uint32_t mint_handle(const Guest& g, State& st) {
    for (uint32_t i = 0; i < 0x10000u; ++i) {
        const uint32_t h = st.next_handle;
        st.next_handle += kHandleStep;
        if (!st.palettes.count(h) && !st.accelerators.count(h) && !g.gdi_objects.count(h) && !g.gdi_dcs.count(h)) return h;
    }
    return 0u;
}

// Whether a window class with this name is registered by the guest. Names compare without case.
inline bool class_registered(const Guest& g, const std::string& name) {
    const std::string key = fold(name);
    for (const auto& kv : g.host.window_class_atoms) {
        if (kv.second.size() != key.size()) continue;
        bool same = true;
        for (size_t i = 0; i < key.size() && same; ++i) {
            same = lower_unit(kv.second[i]) == static_cast<char16_t>(static_cast<uint8_t>(key[i]));
        }
        if (same) return true;
    }
    return false;
}

// ---- user32.dll ----

// NULL restores the registry defaults, which is the state already in place. Any other mode is refused.
inline uint32_t change_display_settings_ex_a(Guest& g, Cpu& c) {
    if (!c.arg(1)) return kDispChangeSuccessful;
    return fail(g, kErrCallNotImplemented, kDispChangeBadMode);
}

// A value at most 0xFFFF is one character and returns the converted character. A string converts in place.
inline uint32_t char_lower_a(Guest& g, Cpu& c) {
    const uint32_t p = c.arg(0);
    if (p <= 0xFFFFu) return lower_byte(static_cast<uint8_t>(p & 0xFFu));
    std::string text;
    if (!read_ansi(g.mem, p, kMaxText, text)) return fail(g, kErrNoAccess);
    if (!writable(g.mem, p, uint32_t(text.size()) + 1u)) return fail(g, kErrNoAccess);
    for (size_t i = 0; i < text.size(); ++i) {
        g.mem.w(p + uint32_t(i), lower_byte(static_cast<uint8_t>(text[i])), 1);
    }
    return p;
}

// The MDI default procedure does the same work as DefWindowProc for a window that is not an MDI client.
inline uint32_t def_mdi_child_proc_a(Guest& g, Cpu& c) {
    return forward(g, c, "user32.dll", "DefWindowProcA", {c.arg(0), c.arg(1), c.arg(2), c.arg(3)});
}

// No dialog engine exists. A template that cannot be read is an invalid parameter.
inline uint32_t dialog_box_indirect_param_a(Guest& g, Cpu& c) {
    if (!readable(g.mem, c.arg(1), kDlgTemplateSize)) return fail(g, kErrInvalidParameter, kDlgFailed);
    return fail(g, kErrCallNotImplemented, kDlgFailed);
}

// The DRAWTEXTPARAMS block (tab stops and margins) is not modeled, so a call that passes one is not implemented.
inline uint32_t draw_text_ex_a(Guest& g, Cpu& c) {
    if (c.arg(5)) return not_implemented(g);
    return forward(g, c, "user32.dll", "DrawTextA", {c.arg(0), c.arg(1), c.arg(2), c.arg(3), c.arg(4)});
}

// No drawing surface records a focus rectangle, so the call reports that it cannot draw.
inline uint32_t draw_focus_rect(Guest& g, Cpu& c) {
    if (!readable(g.mem, c.arg(1), kRectSize)) return fail(g, kErrNoAccess);
    if (!dc_known(g, c.arg(0))) return bad_handle(g);
    return not_implemented(g);
}

// No window tree is modeled, so the children cannot be walked.
inline uint32_t enum_child_windows(Guest& g, Cpu& c) {
    if (!c.arg(1)) return fail(g, kErrInvalidParameter);
    return not_implemented(g);
}

// A class the guest registered has data this surface does not hold, so its class info is not implemented. An unknown
// class is ERROR_CLASS_DOES_NOT_EXIST.
inline uint32_t class_info_a(Guest& g, Cpu& c, uint32_t size) {
    const uint32_t name = c.arg(1), out = c.arg(2);
    if (!out) return fail(g, kErrInvalidParameter);
    if (!writable(g.mem, out, size)) return fail(g, kErrNoAccess);
    if (!name) return fail(g, kErrInvalidParameter);
    if (name <= kAtomMax) {
        return g.host.window_class_atoms.count(name) ? not_implemented(g) : fail(g, kErrClassDoesNotExist);
    }
    std::string text;
    if (!read_ansi(g.mem, name, kMaxName, text)) return fail(g, kErrNoAccess);
    return class_registered(g, text) ? not_implemented(g) : fail(g, kErrClassDoesNotExist);
}

// No clipboard format is modeled, so the priority list cannot be answered.
inline uint32_t priority_clipboard_format(Guest& g, Cpu& c) {
    const int32_t count = static_cast<int32_t>(c.arg(1));
    if (count <= 0) return fail(g, kErrInvalidParameter, kDlgFailed);
    if (!readable_array(g.mem, c.arg(0), uint64_t(count), 4u)) return fail(g, kErrNoAccess, kDlgFailed);
    return fail(g, kErrCallNotImplemented, kDlgFailed);
}

// Widens the ANSI property name into a temp block and calls the wide route, which owns the window property store. An
// integer atom is refused: the store is keyed by name, and a small value read as a string would fault in guest memory.
inline uint32_t forward_prop_a(Guest& g, Cpu& c, const char* wide_name) {
    const uint32_t hwnd = c.arg(0), name = c.arg(1);
    if (name <= kAtomMax) return fail(g, kErrInvalidParameter);
    std::string ansi;
    if (!read_ansi(g.mem, name, kMaxName, ansi)) return fail(g, kErrNoAccess);
    Temps temps(g.heap);
    const uint32_t block = temps.alloc(2u * uint32_t(ansi.size() + 1u));
    if (!block) return fail(g, kErrNotEnoughMemory);
    for (size_t i = 0; i < ansi.size(); ++i) {
        g.mem.w(block + 2u * uint32_t(i), static_cast<uint8_t>(ansi[i]), 2);
    }
    g.mem.w(block + 2u * uint32_t(ansi.size()), 0u, 2);
    return forward(g, c, "user32.dll", wide_name, {hwnd, block});
}

// GetPropA and RemovePropA read and remove what SetPropW stores under the same window token.
inline uint32_t get_prop_a(Guest& g, Cpu& c) { return forward_prop_a(g, c, "GetPropW"); }
inline uint32_t remove_prop_a(Guest& g, Cpu& c) { return forward_prop_a(g, c, "RemovePropW"); }

inline uint32_t get_scroll_pos(Guest& g, Cpu& c, State& st) {
    const uint32_t hwnd = c.arg(0), bar = c.arg(1);
    if (!hwnd) return fail(g, kErrInvalidWindowHandle);
    if (bar > 3u) return fail(g, kErrInvalidParameter);
    const auto it = st.scrolls.find({hwnd, bar});
    return it == st.scrolls.end() ? 0u : static_cast<uint32_t>(it->second.pos);
}

inline uint32_t get_scroll_range(Guest& g, Cpu& c, State& st) {
    const uint32_t hwnd = c.arg(0), bar = c.arg(1), lo_p = c.arg(2), hi_p = c.arg(3);
    if (!hwnd) return fail(g, kErrInvalidWindowHandle);
    if (bar > 3u) return fail(g, kErrInvalidParameter);
    if ((lo_p && !writable(g.mem, lo_p, 4u)) || (hi_p && !writable(g.mem, hi_p, 4u))) return fail(g, kErrNoAccess);
    const auto it = st.scrolls.find({hwnd, bar});
    const Scroll range = it == st.scrolls.end() ? Scroll{} : it->second;
    if (lo_p) g.mem.w32(lo_p, static_cast<uint32_t>(range.lo));
    if (hi_p) g.mem.w32(hi_p, static_cast<uint32_t>(range.hi));
    return 1u;
}

// Sets the position, clamped to the range, and returns the position it replaced.
inline uint32_t set_scroll_pos(Guest& g, Cpu& c, State& st) {
    const uint32_t hwnd = c.arg(0), bar = c.arg(1);
    if (!hwnd) return fail(g, kErrInvalidWindowHandle);
    if (bar > 3u) return fail(g, kErrInvalidParameter);
    const std::pair<uint32_t, uint32_t> key{hwnd, bar};
    if (!st.scrolls.count(key) && st.scrolls.size() >= kMaxScrollBars) return fail(g, kErrNotEnoughMemory);
    Scroll& s = st.scrolls[key];
    const uint32_t previous = static_cast<uint32_t>(s.pos);
    int32_t pos = static_cast<int32_t>(c.arg(2));
    if (pos < s.lo) pos = s.lo;
    if (pos > s.hi) pos = s.hi;
    s.pos = pos;
    return previous;
}

// Nothing is ever invalidated, so no update region exists. The rectangle is cleared, as the call does for an empty region.
inline uint32_t get_update_rect(Guest& g, Cpu& c) {
    const uint32_t hwnd = c.arg(0), rect = c.arg(1);
    if (!hwnd) return fail(g, kErrInvalidWindowHandle);
    if (rect) {
        if (!writable(g.mem, rect, kRectSize)) return fail(g, kErrNoAccess);
        zero_guest(g.mem, rect, kRectSize);
    }
    return 0u;
}

inline uint32_t load_cursor_from_file_w(Guest& g, Cpu& c) {
    if (!c.arg(0)) return fail(g, kErrInvalidParameter);
    return not_implemented(g);
}

// The message goes to SendMessageA. The result is copied out when the caller asked for it.
inline uint32_t send_message_timeout_a(Guest& g, Cpu& c) {
    const uint32_t result = c.arg(6);
    if (result && !writable(g.mem, result, 4u)) return fail(g, kErrNoAccess);
    const auto ret = call_route(g, c, "user32.dll", "SendMessageA", {c.arg(0), c.arg(1), c.arg(2), c.arg(3)});
    if (!ret) return fail(g, kErrCallNotImplemented);
    if (result) g.mem.w32(result, *ret);
    return 1u;
}

// The clipboard viewer chain is real state. The chain is updated, but no WM_DRAWCLIPBOARD is delivered, since no clipboard
// changes happen here.
inline uint32_t set_clipboard_viewer(Guest& g, Cpu& c, State& st) {
    const uint32_t hwnd = c.arg(0);
    if (!hwnd) return fail(g, kErrInvalidWindowHandle);
    const uint32_t previous = st.clipboard_chain.empty() ? 0u : st.clipboard_chain.front();
    if (std::find(st.clipboard_chain.begin(), st.clipboard_chain.end(), hwnd) == st.clipboard_chain.end()) {
        if (st.clipboard_chain.size() >= kMaxClipboardViewers) return fail(g, kErrNotEnoughMemory);
        st.clipboard_chain.insert(st.clipboard_chain.begin(), hwnd);
    }
    return previous;
}

// Removes hWnd from the chain and links its predecessor to hWndNext.
inline uint32_t change_clipboard_chain(Guest& g, Cpu& c, State& st) {
    const uint32_t hwnd = c.arg(0), next = c.arg(1);
    const auto it = std::find(st.clipboard_chain.begin(), st.clipboard_chain.end(), hwnd);
    if (!hwnd || it == st.clipboard_chain.end()) return fail(g, kErrInvalidWindowHandle);
    if (next && std::find(st.clipboard_chain.begin(), st.clipboard_chain.end(), next) != st.clipboard_chain.end()) {
        return fail(g, kErrInvalidParameter);
    }
    if (next) {
        *it = next;
    } else {
        st.clipboard_chain.erase(it);
    }
    return 1u;
}

// ---- kernel32.dll ----

inline uint32_t convert_thread_to_fiber_ex(Guest& g) { return not_implemented(g); }
inline uint32_t convert_fiber_to_thread(Guest& g) { return not_implemented(g); }
inline uint32_t create_fiber_ex(Guest& g) { return not_implemented(g); }
inline uint32_t switch_to_fiber(Guest& g) { return not_implemented(g); }

// A fiber cannot be created, so there is nothing to delete.
inline uint32_t delete_fiber() { return 0u; }

// The port list is empty, so an existing port is not open. A new port would need a completion model, which is missing.
inline uint32_t create_io_completion_port(Guest& g, Cpu& c) {
    if (c.arg(1)) return bad_handle(g);
    return not_implemented(g);
}

// Timer queues have no scheduler behind them, so no queue or timer can run a callback.
inline uint32_t create_timer_queue(Guest& g) { return not_implemented(g); }

// The handle of the wait or queue is never open here.
inline uint32_t timer_handle_fail(Guest& g) { return bad_handle(g); }

// The UTC time is written as the DOS date and time. The host has no time zone database, so the zone offset is zero.
inline uint32_t file_time_to_dos_date_time(Guest& g, Cpu& c) {
    const uint32_t ft = c.arg(0), date_p = c.arg(1), time_p = c.arg(2);
    if (!readable(g.mem, ft, kFileTimeSize) || !writable(g.mem, date_p, 2u) || !writable(g.mem, time_p, 2u)) {
        return fail(g, kErrInvalidParameter);
    }
    const uint64_t ticks = uint64_t(g.mem.r32(ft)) | (uint64_t(g.mem.r32(ft + 4u)) << 32);
    uint32_t date = 0u, dos_time = 0u;
    if (!dos_date_time(ticks, date, dos_time)) return fail(g, kErrInvalidParameter);
    g.mem.w(date_p, date, 2);
    g.mem.w(time_p, dos_time, 2);
    return 1u;
}

// One node exists, so the highest node number is 0.
inline uint32_t get_numa_highest_node_number(Guest& g, Cpu& c) {
    const uint32_t out = c.arg(0);
    if (!writable(g.mem, out, 4u)) return fail(g, kErrInvalidParameter);
    g.mem.w32(out, 0u);
    return 1u;
}

// The one process heap is the handle GetProcessHeap returns. Only as many handles are written as the caller has room for.
inline uint32_t get_process_heaps(Guest& g, Cpu& c) {
    const uint32_t count = c.arg(0), out = c.arg(1);
    const auto heap = call_route(g, c, "kernel32.dll", "GetProcessHeap", {});
    if (!heap) return fail(g, kErrCallNotImplemented);
    if (count >= 1u) {
        if (!writable(g.mem, out, 4u)) return fail(g, kErrNoAccess);
        g.mem.w32(out, *heap);
    }
    return 1u;
}

// The working-set sizes are not modeled, so the call is not implemented for any process.
inline uint32_t get_process_working_set_size(Guest& g) { return not_implemented(g); }

// The profile file does not exist, so the default string is what the call returns, as the Win32 call does for a missing key.
inline uint32_t get_profile_string_a(Guest& g, Cpu& c) {
    const uint32_t app = c.arg(0), key = c.arg(1), def = c.arg(2), buf = c.arg(3), size = c.arg(4);
    std::string text, scratch;
    if (app && !read_ansi(g.mem, app, kMaxText, scratch)) return fail(g, kErrNoAccess);
    if (key && !read_ansi(g.mem, key, kMaxText, scratch)) return fail(g, kErrNoAccess);
    if (def && !read_ansi(g.mem, def, kMaxText, text)) return fail(g, kErrNoAccess);
    if (size == 0u) return 0u;
    const uint32_t copy = static_cast<uint32_t>(std::min<size_t>(text.size(), size_t(size - 1u)));
    if (!writable(g.mem, buf, copy + 1u)) return fail(g, kErrNoAccess);
    for (uint32_t i = 0; i < copy; ++i) g.mem.w(buf + i, static_cast<uint8_t>(text[i]), 1);
    g.mem.w(buf + copy, 0u, 1);
    return copy;
}

// The language is the low word of the system default LCID, which the bound GetSystemDefaultLCID reports.
inline uint32_t get_system_default_lang_id(Guest& g, Cpu& c) {
    const auto lcid = call_route(g, c, "kernel32.dll", "GetSystemDefaultLCID", {});
    if (!lcid) return fail(g, kErrCallNotImplemented);
    return *lcid & 0xFFFFu;
}

// Only the calling thread's pseudo handle has times. Its creation time is the state's start time, its user time is the CPU
// time the host reports, and kernel time and exit time are zero, because the surface does not split or end the thread.
inline uint32_t get_thread_times(Guest& g, Cpu& c, State& st) {
    if (c.arg(0) != kCurrentThread) return bad_handle(g);
    const uint32_t out[4] = {c.arg(1), c.arg(2), c.arg(3), c.arg(4)};
    for (uint32_t p : out) {
        if (p && !writable(g.mem, p, 8u)) return fail(g, kErrNoAccess);
    }
    const std::clock_t ticks = std::clock();
    const uint64_t user = ticks > 0 ? static_cast<uint64_t>(ticks) * 10000000ull / static_cast<uint64_t>(CLOCKS_PER_SEC) : 0ull;
    const uint64_t values[4] = {st.start_ft, 0ull, 0ull, user};
    for (size_t i = 0; i < 4; ++i) {
        if (out[i]) write_filetime(g.mem, out[i], values[i]);
    }
    return 1u;
}

// Atoms are shared with GlobalAddAtomW, GlobalFindAtomW, GlobalDeleteAtom and GlobalGetAtomNameW on Guest.
inline uint32_t global_add_atom_a(Guest& g, Cpu& c) {
    const uint32_t p = c.arg(0);
    if (p <= kAtomMax) return fail(g, kErrInvalidParameter);
    std::string name;
    if (!read_ansi(g.mem, p, kMaxText, name)) return fail(g, kErrNoAccess);
    if (name.empty() || name.size() > kMaxName) return fail(g, kErrInvalidParameter);
    std::u16string wide_name;
    wide_name.reserve(name.size());
    for (char ch : name) {
        wide_name.push_back(static_cast<char16_t>(static_cast<uint8_t>(ch)));
    }
    const uint16_t atom = g.add_global_atom(wide_name);
    if (!atom) return fail(g, kErrNotEnoughMemory);
    return atom;
}

// Local memory is the guest heap, as LocalAlloc makes it. A fixed block is its own handle and is never locked.
inline bool local_block(const Guest& g, uint32_t h) { return h != 0 && g.heap.size_of(h) != 0; }

inline uint32_t local_handle(Guest& g, Cpu& c) {
    const uint32_t p = c.arg(0);
    return local_block(g, p) ? p : fail(g, kErrInvalidHandle);
}

inline uint32_t local_lock(Guest& g, Cpu& c) {
    const uint32_t h = c.arg(0);
    return local_block(g, h) ? h : fail(g, kErrInvalidHandle);
}

inline uint32_t local_size(Guest& g, Cpu& c) {
    const uint32_t h = c.arg(0);
    if (!local_block(g, h)) return fail(g, kErrInvalidHandle);
    return g.heap.size_of(h);
}

inline uint32_t local_unlock(Guest& g, Cpu& c) {
    if (local_block(g, c.arg(0))) return fail(g, kErrNotLocked);
    return fail(g, kErrInvalidHandle);
}

// The range must be mapped. Every mapped page is resident in the guest, so a mapped range is locked.
inline uint32_t virtual_lock(Guest& g, Cpu& c) {
    const uint32_t addr = c.arg(0), size = c.arg(1);
    if (size == 0u) return fail(g, kErrInvalidParameter);
    if (!readable(g.mem, addr, size)) return fail(g, kErrInvalidAddress);
    return 1u;
}

// A search needs the guest file system, which these routes do not reach.
inline uint32_t search_path_w(Guest& g) { return not_implemented(g); }

// WinExec returns a value at most 31 for a failure, and 5 (ERROR_ACCESS_DENIED) is one of them. Nothing is started.
inline uint32_t win_exec(Guest& g) { return fail(g, kErrAccessDenied, kErrAccessDenied); }

// ---- gdi32.dll ----

// The font table is empty, so no font file can be added.
inline uint32_t add_font_resource_ex_w(Guest& g) { return not_implemented(g); }

inline uint32_t combine_rgn(Guest& g) { return not_implemented(g, kRgnError); }

// A palette is a copy of its LOGPALETTE entries, held under a handle this host mints.
inline uint32_t create_palette(Guest& g, Cpu& c, State& st) {
    const uint32_t lp = c.arg(0);
    if (!readable(g.mem, lp, 4u)) return fail(g, kErrInvalidParameter);
    const uint32_t version = g.mem.r(lp, 2), count = g.mem.r(lp + 2u, 2);
    if (version != kLogPaletteVersion || count == 0u || count > kMaxPalette) return fail(g, kErrInvalidParameter);
    if (!readable(g.mem, lp, 4u + 4u * count)) return fail(g, kErrInvalidParameter);
    if (st.palettes.size() >= kMaxPalettes) return fail(g, kErrNotEnoughMemory);
    std::vector<uint32_t> entries(count);
    for (uint32_t i = 0; i < count; ++i) entries[i] = g.mem.r32(lp + 4u + 4u * i);
    const uint32_t handle = mint_handle(g, st);
    if (!handle) return fail(g, kErrNotEnoughMemory);
    st.palettes[handle] = std::move(entries);
    return handle;
}

// A 256-entry halftone palette: the 6 x 6 x 6 colour cube, then a grey ramp. The DC is not checked, because the palette
// does not depend on the device.
inline uint32_t create_halftone_palette(Guest& g, State& st) {
    if (st.palettes.size() >= kMaxPalettes) return fail(g, kErrNotEnoughMemory);
    static constexpr uint32_t kLevels[6] = {0u, 51u, 102u, 153u, 204u, 255u};
    std::vector<uint32_t> entries;
    entries.reserve(256);
    for (uint32_t r = 0; r < 6u; ++r)
        for (uint32_t gr = 0; gr < 6u; ++gr)
            for (uint32_t b = 0; b < 6u; ++b) entries.push_back(kLevels[r] | (kLevels[gr] << 8) | (kLevels[b] << 16));
    for (uint32_t k = 0; k < 40u; ++k) {
        const uint32_t level = k * 255u / 39u;
        entries.push_back(level | (level << 8) | (level << 16));
    }
    const uint32_t handle = mint_handle(g, st);
    if (!handle) return fail(g, kErrNotEnoughMemory);
    st.palettes[handle] = std::move(entries);
    return handle;
}

inline uint32_t enum_fonts_w(Guest& g) { return not_implemented(g); }

inline uint32_t ext_create_region(Guest& g) { return not_implemented(g); }

inline uint32_t get_font_data(Guest& g) { return not_implemented(g, kGdiError); }

// No system palette is modeled, so no entries are returned.
inline uint32_t get_system_palette_entries(Guest& g) { return not_implemented(g); }

inline uint32_t get_system_palette_use(Guest& g, Cpu& c, State& st) {
    if (!dc_known(g, c.arg(0))) return fail(g, kErrInvalidHandle, kSysPalError);
    return st.system_palette_use;
}

inline uint32_t get_text_extent_ex_point_a(Guest& g) { return not_implemented(g); }

inline uint32_t line_to(Guest& g, Cpu& c) {
    if (!dc_known(g, c.arg(0))) return bad_handle(g);
    return not_implemented(g);
}

// No system palette is modeled, so no entry changes. A DC without a selected palette has nothing to realize.
inline uint32_t realize_palette(Guest& g, Cpu& c, State& st) {
    const uint32_t hdc = c.arg(0);
    if (!dc_known(g, hdc)) return fail(g, kErrInvalidHandle, kGdiError);
    const auto it = st.dc_palette.find(hdc);
    if (it == st.dc_palette.end() || it->second == 0u) return kGdiError;
    return 0u;
}

// Returns the palette the DC had selected before, or 0 when it had none.
inline uint32_t select_palette(Guest& g, Cpu& c, State& st) {
    const uint32_t hdc = c.arg(0), hpal = c.arg(1);
    if (!dc_known(g, hdc) || !st.palettes.count(hpal)) return fail(g, kErrInvalidHandle);
    uint32_t& selected = st.dc_palette[hdc];
    const uint32_t previous = selected;
    selected = hpal;
    return previous;
}

inline uint32_t set_dib_color_table(Guest& g) { return not_implemented(g); }

// Copies `count` entries into the palette and returns the count. The range must lie inside the palette.
inline uint32_t set_palette_entries(Guest& g, Cpu& c, State& st) {
    const auto it = st.palettes.find(c.arg(0));
    if (it == st.palettes.end()) return fail(g, kErrInvalidHandle);
    const uint32_t start = c.arg(1), count = c.arg(2), entries = c.arg(3);
    if (uint64_t(start) + count > it->second.size()) return fail(g, kErrInvalidParameter);
    if (count == 0u) return 0u;
    if (!readable_array(g.mem, entries, count, 4u)) return fail(g, kErrNoAccess);
    for (uint32_t i = 0; i < count; ++i) it->second[start + i] = g.mem.r32(entries + 4u * i);
    return count;
}

// Returns the usage it replaced. Only SYSPAL_STATIC and SYSPAL_NOSTATIC are valid.
inline uint32_t set_system_palette_use(Guest& g, Cpu& c, State& st) {
    if (!dc_known(g, c.arg(0))) return fail(g, kErrInvalidHandle, kSysPalError);
    const uint32_t use = c.arg(1);
    if (use != kSysPalStatic && use != kSysPalNoStatic) return fail(g, kErrInvalidParameter, kSysPalError);
    const uint32_t previous = st.system_palette_use;
    st.system_palette_use = use;
    return previous;
}

// A palette realizes to nothing here, so unrealizing it succeeds. Other GDI objects also succeed.
inline uint32_t unrealize_object(Guest& g, Cpu& c, State& st) {
    const uint32_t h = c.arg(0);
    if (st.palettes.count(h) || g.gdi_objects.count(h)) return 1u;
    return bad_handle(g);
}

// ---- advapi32.dll ----

// No cryptographic provider exists, so any key, hash or provider handle is invalid.
inline uint32_t crypt_fail(Guest& g, uint32_t error) { return fail(g, error); }

// No providers are installed, so enumeration ends at once.
inline uint32_t crypt_enum_providers_w(Guest& g) { return fail(g, kErrNoMoreItems); }

// Reads a value through the bound registry routes. Only RRF_RT_ANY is accepted, and the other RRF flags are refused.
inline uint32_t reg_get_value_a(Guest& g, Cpu& c) {
    const uint32_t flags = c.arg(3);
    if ((flags & 0xFFFF0000u) != 0u || (flags & 0xFFFFu) != kRrfRtAny) return fail(g, kErrCallNotImplemented);
    if (!bound(g, "advapi32.dll", "RegOpenKeyExA") || !bound(g, "advapi32.dll", "RegQueryValueExA") ||
        !bound(g, "advapi32.dll", "RegCloseKey")) {
        return fail(g, kErrCallNotImplemented);
    }
    Temps temps(g.heap);
    const uint32_t out = temps.alloc(4u);
    if (!out) return fail(g, kErrNotEnoughMemory);
    g.mem.w32(out, 0u);
    uint32_t key = c.arg(0), opened = 0u;
    if (c.arg(1)) {
        const auto open_status = call_route(g, c, "advapi32.dll", "RegOpenKeyExA", {c.arg(0), c.arg(1), 0u, kKeyRead, out});
        if (!open_status) return fail(g, kErrCallNotImplemented);
        if (*open_status != 0u) return *open_status;
        opened = key = g.mem.r32(out);
    }
    const auto query = call_route(g, c, "advapi32.dll", "RegQueryValueExA",
                                  {key, c.arg(2), 0u, c.arg(4), c.arg(5), c.arg(6)});
    if (opened) call_route(g, c, "advapi32.dll", "RegCloseKey", {opened});
    if (!query) return fail(g, kErrCallNotImplemented);
    return *query;
}

// ---- imm32.dll ----

// No IME is installed, so a window has no input context.
inline uint32_t imm_get_context() { return 0u; }

// No IME is installed, so no IME is present.
inline uint32_t imm_is_ime() { return 0u; }

// ---- ws2_32.dll and wsock32.dll ----

// Connect data and QOS are not modeled, so any of them is refused. The socket is connected through the bound connect route.
inline uint32_t wsa_connect(Guest& g, Cpu& c) {
    if (c.arg(3) || c.arg(4) || c.arg(5) || c.arg(6)) return fail(g, kWsaEopNotSupp, kSocketError);
    return forward(g, c, "ws2_32.dll", "connect", {c.arg(0), c.arg(1), c.arg(2)}, kSocketError);
}

// Group sockets and protocol info are not modeled. Only the overlapped flag is accepted.
inline uint32_t wsa_socket_a(Guest& g, Cpu& c) {
    if (c.arg(3) || c.arg(4) || (c.arg(5) & ~kWsaFlagOverlapped) != 0u) return fail(g, kWsaEinval, kInvalidSocket);
    return forward(g, c, "ws2_32.dll", "socket", {c.arg(0), c.arg(1), c.arg(2)}, kInvalidSocket);
}

// No services database exists. A name the guest cannot read is WSAEFAULT.
inline uint32_t getservbyname(Guest& g, Cpu& c) {
    std::string name;
    if (c.arg(0) && !read_ansi(g.mem, c.arg(0), kMaxName, name)) return fail(g, kWsaEfault);
    return fail(g, kWsaNoData);
}

inline uint32_t getservbyport(Guest& g) { return fail(g, kWsaNoData); }

// No blocking call is in progress.
inline uint32_t wsa_cancel_blocking_call(Guest& g) { return fail(g, kWsaEinval, kSocketError); }

// No resolver exists, so the lookup has no result.
inline uint32_t wsa_async_get_host_by_name(Guest& g) { return fail(g, kWsaHostNotFound); }

// No asynchronous request is open, so the handle is invalid.
inline uint32_t wsa_cancel_async_request(Guest& g) { return fail(g, kErrInvalidHandle, kSocketError); }

// ---- shell32.dll ----

// No drop handle is ever produced, so there is nothing to finish.
inline uint32_t drag_finish() { return 0u; }

// Fails closed: the call does not start a program. It reports ERROR_ACCESS_DENIED, and hInstApp and hProcess are set to
// the failure codes that the structure uses. The struct is written only when its cbSize covers the fields.
inline uint32_t shell_execute_ex_a(Guest& g, Cpu& c) {
    const uint32_t info = c.arg(0);
    if (!info) return fail(g, kErrInvalidParameter);
    if (!readable(g.mem, info, 4u)) return fail(g, kErrNoAccess);
    if (g.mem.r32(info) >= kShellExecInfoSize && writable(g.mem, info, kShellExecInfoSize)) {
        g.mem.w32(info + kShellExecHInstAppOffset, kErrAccessDenied);
        g.mem.w32(info + kShellExecHProcessOffset, 0u);
    }
    return fail(g, kErrAccessDenied);
}

// ---- bcrypt.dll, crypt32.dll, comdlg32.dll, iphlpapi.dll, shlwapi.dll, faultrep.dll, d3d8.dll ----

// No algorithm provider can be opened, so the handle is cleared and the status is not supported.
inline uint32_t bcrypt_open_algorithm_provider(Guest& g, Cpu& c) {
    const uint32_t handle = c.arg(0);
    if (writable(g.mem, handle, 4u)) g.mem.w32(handle, 0u);
    return kStatusNotSupported;
}

inline uint32_t bcrypt_close_algorithm_provider() { return kStatusInvalidHandle; }

// A duplicate of a context is the same pointer, since no reference count is kept.
inline uint32_t cert_duplicate_certificate_context(Cpu& c) { return c.arg(0); }

// No certificate contexts are created here, so no property exists.
inline uint32_t cert_get_certificate_context_property(Guest& g, Cpu& c) {
    const uint32_t size = c.arg(3);
    if (writable(g.mem, size, 4u)) g.mem.w32(size, 0u);
    return fail(g, kCryptENotFound);
}

// No dialog engine exists, so a missing structure is an initialization error and a real one is a dialog failure.
inline uint32_t choose_color_a(Cpu& c, State& st) {
    st.cd_error = c.arg(0) ? kCdErrDialogFailure : kCdErrInitialization;
    return 0u;
}

inline uint32_t comm_dlg_extended_error(const State& st) { return st.cd_error; }

inline uint32_t free_mib_table() { return 0u; }

// No adapter table exists. The table pointer is cleared, as the call does on failure.
inline uint32_t get_unicast_ip_address_table(Guest& g, Cpu& c) {
    const uint32_t table = c.arg(1);
    if (writable(g.mem, table, 4u)) g.mem.w32(table, 0u);
    return kErrCallNotImplemented;
}

// A path is a directory when GetFileAttributesW reports the directory bit. An unknown path is not a directory.
inline uint32_t path_is_directory_w(Guest& g, Cpu& c) {
    const uint32_t path = c.arg(0);
    if (!path) return fail(g, kErrInvalidParameter);
    const auto attrs = call_route(g, c, "kernel32.dll", "GetFileAttributesW", {path});
    if (!attrs) return fail(g, kErrCallNotImplemented);
    if (*attrs == kInvalidFileAttributes) return 0u;
    return (*attrs & kFileAttributeDirectory) ? 1u : 0u;
}

// No error reporting service exists, so the fault is not reported.
inline uint32_t report_fault(Guest& g) { return not_implemented(g); }

// No Direct3D 8 backend exists, so the call returns NULL, as it does when the runtime is missing.
inline uint32_t direct3d_create8(Guest& g) { return not_implemented(g); }

// Binds `name` in dll unless it is already bound. A bound name is left as it is.
inline void bind_route(Guest& g, const char* dll, const char* name, unsigned argc, std::function<uint32_t(Cpu&)> fn) {
    if (g.reg.map.count({std::string(dll), Registry::key_sym(name)})) return;
    g.reg.add(dll, name, Conv::Stdcall, argc, std::move(fn));
}

// Binds an ordinal unless it is already bound.
inline void bind_ordinal(Guest& g, const char* dll, uint16_t ordinal, const char* name) {
    if (g.reg.ordinals.count({std::string(dll), ordinal})) return;
    g.reg.add_ordinal(dll, ordinal, name);
}

}  // namespace wave6

// Registers the 121 route names (the 114 listed exports plus the 7 names behind the ordinal entries) and binds the 7
// ordinal entries. The argument counts are the Wine-header stdcall counts.
// Names and ordinals that are already bound are skipped, so a second call changes nothing.
inline void register_wave6_routes(Guest& g) {
    auto st = std::make_shared<wave6::State>();
    st->start_ft = wave6::now_filetime();

    // user32.dll (32)
    wave6::bind_route(g, "user32.dll", "ChangeDisplaySettingsExA", 5, [&g](Cpu& c) -> uint32_t { return wave6::change_display_settings_ex_a(g, c); });
    wave6::bind_route(g, "user32.dll", "CharLowerA", 1, [&g](Cpu& c) -> uint32_t { return wave6::char_lower_a(g, c); });
    wave6::bind_route(g, "user32.dll", "CreateAcceleratorTableW", 2, [&g, st](Cpu& c) -> uint32_t {
        const int32_t n = static_cast<int32_t>(c.arg(1));
        if (n <= 0) return wave6::fail(g, wave6::kErrInvalidParameter);
        if (!wave6::readable_array(g.mem, c.arg(0), uint64_t(n), 6u)) return wave6::fail(g, wave6::kErrNoAccess);
        if (st->accelerators.size() >= wave6::kMaxAccelerators) return wave6::fail(g, wave6::kErrNotEnoughMemory);
        const uint32_t handle = wave6::mint_handle(g, *st);
        if (!handle) return wave6::fail(g, wave6::kErrNotEnoughMemory);
        st->accelerators[handle] = static_cast<uint32_t>(n);
        return handle;
    });
    wave6::bind_route(g, "user32.dll", "CreateIconFromResourceEx", 7, [&g](Cpu& c) -> uint32_t {
        if (!wave6::readable(g.mem, c.arg(0), c.arg(1))) return wave6::fail(g, wave6::kErrInvalidParameter);
        return wave6::not_implemented(g);
    });
    wave6::bind_route(g, "user32.dll", "DefMDIChildProcA", 4, [&g](Cpu& c) -> uint32_t { return wave6::def_mdi_child_proc_a(g, c); });
    wave6::bind_route(g, "user32.dll", "DestroyAcceleratorTable", 1, [&g, st](Cpu& c) -> uint32_t {
        if (st->accelerators.erase(c.arg(0))) return 1u;
        return wave6::fail(g, wave6::kErrInvalidHandle);
    });
    wave6::bind_route(g, "user32.dll", "DialogBoxIndirectParamA", 5, [&g](Cpu& c) -> uint32_t { return wave6::dialog_box_indirect_param_a(g, c); });
    wave6::bind_route(g, "user32.dll", "DrawFocusRect", 2, [&g](Cpu& c) -> uint32_t { return wave6::draw_focus_rect(g, c); });
    wave6::bind_route(g, "user32.dll", "DrawTextExA", 6, [&g](Cpu& c) -> uint32_t { return wave6::draw_text_ex_a(g, c); });
    wave6::bind_route(g, "user32.dll", "EnumChildWindows", 3, [&g](Cpu& c) -> uint32_t { return wave6::enum_child_windows(g, c); });
    wave6::bind_route(g, "user32.dll", "GetClassInfoA", 3, [&g](Cpu& c) -> uint32_t { return wave6::class_info_a(g, c, wave6::kWndClassASize); });
    wave6::bind_route(g, "user32.dll", "GetClassInfoExA", 3, [&g](Cpu& c) -> uint32_t { return wave6::class_info_a(g, c, wave6::kWndClassExASize); });
    wave6::bind_route(g, "user32.dll", "GetPriorityClipboardFormat", 2, [&g](Cpu& c) -> uint32_t { return wave6::priority_clipboard_format(g, c); });
    wave6::bind_route(g, "user32.dll", "GetProcessWindowStation", 0, [&g](Cpu&) -> uint32_t { return wave6::not_implemented(g); });
    wave6::bind_route(g, "user32.dll", "GetPropA", 2, [&g](Cpu& c) -> uint32_t { return wave6::get_prop_a(g, c); });
    wave6::bind_route(g, "user32.dll", "GetScrollPos", 2, [&g, st](Cpu& c) -> uint32_t { return wave6::get_scroll_pos(g, c, *st); });
    wave6::bind_route(g, "user32.dll", "GetScrollRange", 4, [&g, st](Cpu& c) -> uint32_t { return wave6::get_scroll_range(g, c, *st); });
    wave6::bind_route(g, "user32.dll", "GetUpdateRect", 3, [&g](Cpu& c) -> uint32_t { return wave6::get_update_rect(g, c); });
    wave6::bind_route(g, "user32.dll", "GetUserObjectInformationW", 5, [&g](Cpu&) -> uint32_t { return wave6::bad_handle(g); });
    wave6::bind_route(g, "user32.dll", "LoadCursorFromFileW", 1, [&g](Cpu& c) -> uint32_t { return wave6::load_cursor_from_file_w(g, c); });
    wave6::bind_route(g, "user32.dll", "MapVirtualKeyExW", 3, [&g](Cpu& c) -> uint32_t {
        return wave6::forward(g, c, "user32.dll", "MapVirtualKeyW", {c.arg(0), c.arg(1)});
    });
    wave6::bind_route(g, "user32.dll", "RemovePropA", 2, [&g](Cpu& c) -> uint32_t { return wave6::remove_prop_a(g, c); });
    wave6::bind_route(g, "user32.dll", "SendMessageTimeoutA", 7, [&g](Cpu& c) -> uint32_t { return wave6::send_message_timeout_a(g, c); });
    wave6::bind_route(g, "user32.dll", "SetClassLongA", 3, [&g](Cpu&) -> uint32_t { return wave6::not_implemented(g); });
    wave6::bind_route(g, "user32.dll", "SetKeyboardState", 1, [&g](Cpu&) -> uint32_t { return wave6::not_implemented(g); });
    wave6::bind_route(g, "user32.dll", "SetParent", 2, [&g](Cpu& c) -> uint32_t {
        if (!c.arg(0)) return wave6::fail(g, wave6::kErrInvalidWindowHandle);
        return wave6::not_implemented(g);
    });
    wave6::bind_route(g, "user32.dll", "SetScrollPos", 4, [&g, st](Cpu& c) -> uint32_t { return wave6::set_scroll_pos(g, c, *st); });
    wave6::bind_route(g, "user32.dll", "SetSysColors", 3, [&g](Cpu&) -> uint32_t { return wave6::not_implemented(g); });
    wave6::bind_route(g, "user32.dll", "SetWindowRgn", 3, [&g](Cpu& c) -> uint32_t {
        if (!c.arg(0)) return wave6::fail(g, wave6::kErrInvalidWindowHandle);
        return wave6::not_implemented(g);
    });
    wave6::bind_route(g, "user32.dll", "WinHelpA", 4, [&g](Cpu&) -> uint32_t { return wave6::not_implemented(g); });
    wave6::bind_route(g, "user32.dll", "SetClipboardViewer", 1, [&g, st](Cpu& c) -> uint32_t { return wave6::set_clipboard_viewer(g, c, *st); });
    wave6::bind_route(g, "user32.dll", "ChangeClipboardChain", 2, [&g, st](Cpu& c) -> uint32_t { return wave6::change_clipboard_chain(g, c, *st); });

    // kernel32.dll (28)
    wave6::bind_route(g, "kernel32.dll", "ChangeTimerQueueTimer", 4, [&g](Cpu&) -> uint32_t { return wave6::timer_handle_fail(g); });
    wave6::bind_route(g, "kernel32.dll", "ConvertFiberToThread", 0, [&g](Cpu&) -> uint32_t { return wave6::convert_fiber_to_thread(g); });
    wave6::bind_route(g, "kernel32.dll", "ConvertThreadToFiberEx", 2, [&g](Cpu&) -> uint32_t { return wave6::convert_thread_to_fiber_ex(g); });
    wave6::bind_route(g, "kernel32.dll", "CreateFiberEx", 5, [&g](Cpu&) -> uint32_t { return wave6::create_fiber_ex(g); });
    wave6::bind_route(g, "kernel32.dll", "CreateIoCompletionPort", 4, [&g](Cpu& c) -> uint32_t { return wave6::create_io_completion_port(g, c); });
    wave6::bind_route(g, "kernel32.dll", "CreateTimerQueue", 0, [&g](Cpu&) -> uint32_t { return wave6::create_timer_queue(g); });
    wave6::bind_route(g, "kernel32.dll", "CreateTimerQueueTimer", 7, [&g](Cpu&) -> uint32_t { return wave6::not_implemented(g); });
    wave6::bind_route(g, "kernel32.dll", "DeleteFiber", 1, [](Cpu&) -> uint32_t { return wave6::delete_fiber(); });
    wave6::bind_route(g, "kernel32.dll", "DeleteTimerQueueTimer", 3, [&g](Cpu&) -> uint32_t { return wave6::timer_handle_fail(g); });
    wave6::bind_route(g, "kernel32.dll", "FileTimeToDosDateTime", 3, [&g](Cpu& c) -> uint32_t { return wave6::file_time_to_dos_date_time(g, c); });
    wave6::bind_route(g, "kernel32.dll", "GetNumaHighestNodeNumber", 1, [&g](Cpu& c) -> uint32_t { return wave6::get_numa_highest_node_number(g, c); });
    wave6::bind_route(g, "kernel32.dll", "GetProcessHeaps", 2, [&g](Cpu& c) -> uint32_t { return wave6::get_process_heaps(g, c); });
    wave6::bind_route(g, "kernel32.dll", "GetProcessWorkingSetSize", 3, [&g](Cpu&) -> uint32_t { return wave6::get_process_working_set_size(g); });
    wave6::bind_route(g, "kernel32.dll", "GetProfileStringA", 5, [&g](Cpu& c) -> uint32_t { return wave6::get_profile_string_a(g, c); });
    wave6::bind_route(g, "kernel32.dll", "GetQueuedCompletionStatus", 5, [&g](Cpu&) -> uint32_t { return wave6::bad_handle(g); });
    wave6::bind_route(g, "kernel32.dll", "GetSystemDefaultLangID", 0, [&g](Cpu& c) -> uint32_t { return wave6::get_system_default_lang_id(g, c); });
    wave6::bind_route(g, "kernel32.dll", "GetThreadTimes", 5, [&g, st](Cpu& c) -> uint32_t { return wave6::get_thread_times(g, c, *st); });
    wave6::bind_route(g, "kernel32.dll", "GlobalAddAtomA", 1, [&g](Cpu& c) -> uint32_t { return wave6::global_add_atom_a(g, c); });
    wave6::bind_route(g, "kernel32.dll", "LocalHandle", 1, [&g](Cpu& c) -> uint32_t { return wave6::local_handle(g, c); });
    wave6::bind_route(g, "kernel32.dll", "LocalLock", 1, [&g](Cpu& c) -> uint32_t { return wave6::local_lock(g, c); });
    wave6::bind_route(g, "kernel32.dll", "LocalSize", 1, [&g](Cpu& c) -> uint32_t { return wave6::local_size(g, c); });
    wave6::bind_route(g, "kernel32.dll", "LocalUnlock", 1, [&g](Cpu& c) -> uint32_t { return wave6::local_unlock(g, c); });
    wave6::bind_route(g, "kernel32.dll", "PostQueuedCompletionStatus", 4, [&g](Cpu&) -> uint32_t { return wave6::bad_handle(g); });
    wave6::bind_route(g, "kernel32.dll", "SearchPathW", 6, [&g](Cpu&) -> uint32_t { return wave6::search_path_w(g); });
    wave6::bind_route(g, "kernel32.dll", "SwitchToFiber", 1, [&g](Cpu&) -> uint32_t { return wave6::switch_to_fiber(g); });
    wave6::bind_route(g, "kernel32.dll", "UnregisterWait", 1, [&g](Cpu&) -> uint32_t { return wave6::bad_handle(g); });
    wave6::bind_route(g, "kernel32.dll", "VirtualLock", 2, [&g](Cpu& c) -> uint32_t { return wave6::virtual_lock(g, c); });
    wave6::bind_route(g, "kernel32.dll", "WinExec", 2, [&g](Cpu&) -> uint32_t { return wave6::win_exec(g); });

    // gdi32.dll (18)
    wave6::bind_route(g, "gdi32.dll", "AddFontResourceExW", 3, [&g](Cpu&) -> uint32_t { return wave6::add_font_resource_ex_w(g); });
    wave6::bind_route(g, "gdi32.dll", "CombineRgn", 4, [&g](Cpu&) -> uint32_t { return wave6::combine_rgn(g); });
    wave6::bind_route(g, "gdi32.dll", "CreatePalette", 1, [&g, st](Cpu& c) -> uint32_t { return wave6::create_palette(g, c, *st); });
    wave6::bind_route(g, "gdi32.dll", "CreateHalftonePalette", 1, [&g, st](Cpu&) -> uint32_t { return wave6::create_halftone_palette(g, *st); });
    wave6::bind_route(g, "gdi32.dll", "EnumFontFamiliesExW", 5, [&g](Cpu&) -> uint32_t { return wave6::enum_fonts_w(g); });
    wave6::bind_route(g, "gdi32.dll", "EnumFontsW", 4, [&g](Cpu&) -> uint32_t { return wave6::enum_fonts_w(g); });
    wave6::bind_route(g, "gdi32.dll", "ExtCreateRegion", 3, [&g](Cpu&) -> uint32_t { return wave6::ext_create_region(g); });
    wave6::bind_route(g, "gdi32.dll", "GetFontData", 5, [&g](Cpu&) -> uint32_t { return wave6::get_font_data(g); });
    wave6::bind_route(g, "gdi32.dll", "GetSystemPaletteEntries", 4, [&g](Cpu&) -> uint32_t { return wave6::get_system_palette_entries(g); });
    wave6::bind_route(g, "gdi32.dll", "GetSystemPaletteUse", 1, [&g, st](Cpu& c) -> uint32_t { return wave6::get_system_palette_use(g, c, *st); });
    wave6::bind_route(g, "gdi32.dll", "GetTextExtentExPointA", 7, [&g](Cpu&) -> uint32_t { return wave6::get_text_extent_ex_point_a(g); });
    wave6::bind_route(g, "gdi32.dll", "LineTo", 3, [&g](Cpu& c) -> uint32_t { return wave6::line_to(g, c); });
    wave6::bind_route(g, "gdi32.dll", "RealizePalette", 1, [&g, st](Cpu& c) -> uint32_t { return wave6::realize_palette(g, c, *st); });
    wave6::bind_route(g, "gdi32.dll", "SelectPalette", 3, [&g, st](Cpu& c) -> uint32_t { return wave6::select_palette(g, c, *st); });
    wave6::bind_route(g, "gdi32.dll", "SetDIBColorTable", 4, [&g](Cpu&) -> uint32_t { return wave6::set_dib_color_table(g); });
    wave6::bind_route(g, "gdi32.dll", "SetPaletteEntries", 4, [&g, st](Cpu& c) -> uint32_t { return wave6::set_palette_entries(g, c, *st); });
    wave6::bind_route(g, "gdi32.dll", "SetSystemPaletteUse", 2, [&g, st](Cpu& c) -> uint32_t { return wave6::set_system_palette_use(g, c, *st); });
    wave6::bind_route(g, "gdi32.dll", "UnrealizeObject", 1, [&g, st](Cpu& c) -> uint32_t { return wave6::unrealize_object(g, c, *st); });

    // advapi32.dll (11)
    wave6::bind_route(g, "advapi32.dll", "CryptDecrypt", 6, [&g](Cpu&) -> uint32_t { return wave6::crypt_fail(g, wave6::kNteBadKey); });
    wave6::bind_route(g, "advapi32.dll", "CryptEnumProvidersW", 6, [&g](Cpu&) -> uint32_t { return wave6::crypt_enum_providers_w(g); });
    wave6::bind_route(g, "advapi32.dll", "CryptExportKey", 6, [&g](Cpu&) -> uint32_t { return wave6::crypt_fail(g, wave6::kNteBadKey); });
    wave6::bind_route(g, "advapi32.dll", "CryptGetProvParam", 5, [&g](Cpu&) -> uint32_t { return wave6::crypt_fail(g, wave6::kNteBadUid); });
    wave6::bind_route(g, "advapi32.dll", "CryptGetUserKey", 3, [&g](Cpu&) -> uint32_t { return wave6::crypt_fail(g, wave6::kNteBadUid); });
    wave6::bind_route(g, "advapi32.dll", "CryptSetHashParam", 4, [&g](Cpu&) -> uint32_t { return wave6::crypt_fail(g, wave6::kNteBadHash); });
    wave6::bind_route(g, "advapi32.dll", "CryptSignHashW", 6, [&g](Cpu&) -> uint32_t { return wave6::crypt_fail(g, wave6::kNteBadHash); });
    wave6::bind_route(g, "advapi32.dll", "DeregisterEventSource", 1, [&g](Cpu&) -> uint32_t { return wave6::bad_handle(g); });
    wave6::bind_route(g, "advapi32.dll", "RegGetValueA", 7, [&g](Cpu& c) -> uint32_t { return wave6::reg_get_value_a(g, c); });
    wave6::bind_route(g, "advapi32.dll", "RegisterEventSourceW", 2, [&g](Cpu&) -> uint32_t { return wave6::not_implemented(g); });
    wave6::bind_route(g, "advapi32.dll", "ReportEventW", 9, [&g](Cpu&) -> uint32_t { return wave6::bad_handle(g); });

    // imm32.dll (9)
    wave6::bind_route(g, "imm32.dll", "ImmGetContext", 1, [](Cpu&) -> uint32_t { return wave6::imm_get_context(); });
    wave6::bind_route(g, "imm32.dll", "ImmGetConversionStatus", 3, [&g](Cpu&) -> uint32_t { return wave6::bad_handle(g); });
    wave6::bind_route(g, "imm32.dll", "ImmGetOpenStatus", 1, [&g](Cpu&) -> uint32_t { return wave6::bad_handle(g); });
    wave6::bind_route(g, "imm32.dll", "ImmIsIME", 1, [](Cpu&) -> uint32_t { return wave6::imm_is_ime(); });
    wave6::bind_route(g, "imm32.dll", "ImmReleaseContext", 2, [&g](Cpu&) -> uint32_t { return wave6::bad_handle(g); });
    wave6::bind_route(g, "imm32.dll", "ImmSetCompositionFontW", 2, [&g](Cpu&) -> uint32_t { return wave6::bad_handle(g); });
    wave6::bind_route(g, "imm32.dll", "ImmSetCompositionWindow", 2, [&g](Cpu&) -> uint32_t { return wave6::bad_handle(g); });
    wave6::bind_route(g, "imm32.dll", "ImmSetConversionStatus", 3, [&g](Cpu&) -> uint32_t { return wave6::bad_handle(g); });
    wave6::bind_route(g, "imm32.dll", "ImmSetOpenStatus", 2, [&g](Cpu&) -> uint32_t { return wave6::bad_handle(g); });

    // ws2_32.dll (7 routes, with ordinals #55, #56, #103, #108 and #113 bound to five of them)
    wave6::bind_route(g, "ws2_32.dll", "WSAConnect", 7, [&g](Cpu& c) -> uint32_t { return wave6::wsa_connect(g, c); });
    wave6::bind_route(g, "ws2_32.dll", "WSASocketA", 6, [&g](Cpu& c) -> uint32_t { return wave6::wsa_socket_a(g, c); });
    wave6::bind_route(g, "ws2_32.dll", "getservbyname", 2, [&g](Cpu& c) -> uint32_t { return wave6::getservbyname(g, c); });
    wave6::bind_ordinal(g, "ws2_32.dll", 55, "getservbyname");
    wave6::bind_route(g, "ws2_32.dll", "getservbyport", 2, [&g](Cpu&) -> uint32_t { return wave6::getservbyport(g); });
    wave6::bind_ordinal(g, "ws2_32.dll", 56, "getservbyport");
    wave6::bind_route(g, "ws2_32.dll", "WSAAsyncGetHostByName", 5, [&g](Cpu&) -> uint32_t { return wave6::wsa_async_get_host_by_name(g); });
    wave6::bind_ordinal(g, "ws2_32.dll", 103, "WSAAsyncGetHostByName");
    wave6::bind_route(g, "ws2_32.dll", "WSACancelAsyncRequest", 1, [&g](Cpu&) -> uint32_t { return wave6::wsa_cancel_async_request(g); });
    wave6::bind_ordinal(g, "ws2_32.dll", 108, "WSACancelAsyncRequest");
    wave6::bind_route(g, "ws2_32.dll", "WSACancelBlockingCall", 0, [&g](Cpu&) -> uint32_t { return wave6::wsa_cancel_blocking_call(g); });
    wave6::bind_ordinal(g, "ws2_32.dll", 113, "WSACancelBlockingCall");

    // wsock32.dll (3 routes, with ordinals #103 and #108 bound to two of them)
    wave6::bind_route(g, "wsock32.dll", "WSACancelBlockingCall", 0, [&g](Cpu&) -> uint32_t { return wave6::wsa_cancel_blocking_call(g); });
    wave6::bind_route(g, "wsock32.dll", "WSAAsyncGetHostByName", 5, [&g](Cpu&) -> uint32_t { return wave6::wsa_async_get_host_by_name(g); });
    wave6::bind_ordinal(g, "wsock32.dll", 103, "WSAAsyncGetHostByName");
    wave6::bind_route(g, "wsock32.dll", "WSACancelAsyncRequest", 1, [&g](Cpu&) -> uint32_t { return wave6::wsa_cancel_async_request(g); });
    wave6::bind_ordinal(g, "wsock32.dll", 108, "WSACancelAsyncRequest");

    // shell32.dll (3)
    wave6::bind_route(g, "shell32.dll", "DragFinish", 1, [](Cpu&) -> uint32_t { return wave6::drag_finish(); });
    wave6::bind_route(g, "shell32.dll", "DragQueryFileW", 4, [&g](Cpu&) -> uint32_t { return wave6::bad_handle(g); });
    wave6::bind_route(g, "shell32.dll", "ShellExecuteExA", 1, [&g](Cpu& c) -> uint32_t { return wave6::shell_execute_ex_a(g, c); });

    // bcrypt.dll (2)
    wave6::bind_route(g, "bcrypt.dll", "BCryptCloseAlgorithmProvider", 2, [](Cpu&) -> uint32_t { return wave6::bcrypt_close_algorithm_provider(); });
    wave6::bind_route(g, "bcrypt.dll", "BCryptOpenAlgorithmProvider", 4, [&g](Cpu& c) -> uint32_t { return wave6::bcrypt_open_algorithm_provider(g, c); });

    // crypt32.dll (2)
    wave6::bind_route(g, "crypt32.dll", "CertDuplicateCertificateContext", 1, [](Cpu& c) -> uint32_t { return wave6::cert_duplicate_certificate_context(c); });
    wave6::bind_route(g, "crypt32.dll", "CertGetCertificateContextProperty", 4, [&g](Cpu& c) -> uint32_t { return wave6::cert_get_certificate_context_property(g, c); });

    // comdlg32.dll (2)
    wave6::bind_route(g, "comdlg32.dll", "ChooseColorA", 1, [st](Cpu& c) -> uint32_t { return wave6::choose_color_a(c, *st); });
    wave6::bind_route(g, "comdlg32.dll", "CommDlgExtendedError", 0, [st](Cpu&) -> uint32_t { return wave6::comm_dlg_extended_error(*st); });

    // iphlpapi.dll (2)
    wave6::bind_route(g, "iphlpapi.dll", "FreeMibTable", 1, [](Cpu&) -> uint32_t { return wave6::free_mib_table(); });
    wave6::bind_route(g, "iphlpapi.dll", "GetUnicastIpAddressTable", 2, [&g](Cpu& c) -> uint32_t { return wave6::get_unicast_ip_address_table(g, c); });

    // shlwapi.dll (1)
    wave6::bind_route(g, "shlwapi.dll", "PathIsDirectoryW", 1, [&g](Cpu& c) -> uint32_t { return wave6::path_is_directory_w(g, c); });

    // faultrep.dll (1)
    wave6::bind_route(g, "faultrep.dll", "ReportFault", 2, [&g](Cpu&) -> uint32_t { return wave6::report_fault(g); });

    // d3d8.dll (1)
    wave6::bind_route(g, "d3d8.dll", "Direct3DCreate8", 1, [&g](Cpu&) -> uint32_t { return wave6::direct3d_create8(g); });
}

}  // namespace x86
