// SPDX-License-Identifier: GPL-3.0-or-later
// Standalone route surface for shell32, dwmapi, uxtheme, wtsapi32, kernel32, ole32, oleaut32, user32 and gdi32:
// 41 bindings, which are 39 stdcall names plus the ordinal aliases shell32.dll!#727 and uxtheme.dll!#47. Argument
// counts match the i686-w64-mingw32 import libraries. register_ui_shell_routes() skips any name or ordinal that is
// already bound, so a second call changes nothing and earlier bindings are kept.
//
// Each route does one of these:
//  - Answers from fixed host state: no visual styles engine (IsAppThemed is 0, theme handles fail with E_HANDLE),
//    one console session (WTSGetActiveConsoleSessionId is 1), no touch input, no shell image lists and no DWM
//    attribute store.
//  - Forwards: RealGetWindowClassW calls user32.dll!GetClassNameW with the same three arguments when that is bound.
//  - Fails closed with the HRESULT or Win32 code for its surface, and validates every guest pointer before use.
//
// Output pointers are zeroed only when writable. Argument positions follow the llvm-mingw headers:
//  - GetThemePartSize writes its SIZE to arg(6) (psz). Arg(5) is the THEMESIZE enum.
//  - GetThemeMargins writes its MARGINS to arg(6) (pMargins). Arg(5) is the RECT pointer.
//  - SHGetKnownFolderIDList writes its PIDL to arg(3) (ppidl).
//  - SHGetImageList writes its interface pointer to arg(2) (ppvObj).
//
// Intentional choices:
//  - ChangeWindowMessageFilterEx accepts a live window from Host::window_handles. A NULL pChangeFilterStruct is allowed.
//  - DwmGetWindowAttribute and DwmSetWindowAttribute reject cbAttribute above 4096 bytes with E_INVALIDARG before any
//    guest access, so a huge length cannot wrap or force a large host allocation.
//  - GetCharABCWidthsFloatW writes ABCFLOAT entries {0.0f, 8.0f, 0.0f}, matching GetCharABCWidthsI in x86_d3dx_gaps.h.
//    Ranges above 65536 glyphs and reversed ranges fail with ERROR_INVALID_PARAMETER.
//  - GetCurrentThemeName zeroes each (buffer, count) pair with a positive signed count and returns
//    E_PROP_ID_UNSUPPORTED (0x80070490).
#pragma once
#include <cstdint>
#include <cstring>
#include <functional>
#include <initializer_list>
#include <optional>
#include <utility>
#include "x86_guest.h"

namespace x86 {
namespace ui_shell {

// HRESULT, Win32 and structure constants.
constexpr uint32_t kHrOk = 0u, kHrNotImpl = 0x80004001u, kHrNoInterface = 0x80004002u, kHrPointer = 0x80004003u;
constexpr uint32_t kHrFail = 0x80004005u, kHrHandle = 0x80070006u, kHrInvalidArg = 0x80070057u;
constexpr uint32_t kHrPropIdUnsupported = 0x80070490u;
constexpr uint32_t kErrInvalidHandle = 6u, kErrInvalidParameter = 87u, kErrCallNotImplemented = 120u;
constexpr uint32_t kErrInvalidWindowHandle = 1400u;
constexpr uint32_t kPointerBytes = 4u, kRectBytes = 16u, kSizeBytes = 8u, kMarginsBytes = 16u, kBlurBehindBytes = 16u;
constexpr uint32_t kMaxDwmAttrBytes = 4096u;
constexpr uint32_t kWideCharBytes = 2u, kMemContextTask = 1u, kPoNotFound = 4u, kConsoleSessionId = 1u;
constexpr uint32_t kNoImageIndex = 0xFFFFFFFFu;
constexpr uint32_t kShStockIconInfoBytes = 536u, kStockIconHIconOffset = 4u, kStockIconIndexOffset = 8u;
constexpr uint32_t kStockIconIconOffset = 12u, kStockIconPathOffset = 16u;
constexpr uint32_t kChangeFilterBytes = 8u, kChangeFilterExtStatusOffset = 4u;
constexpr uint32_t kAbcFloatBytes = 12u, kMaxAbcFloatGlyphs = 65536u;

// ---- range, error and registry helpers (self-contained, same shape as the other route headers) ----

inline bool readable(const Memory& mem, uint32_t addr, uint32_t size) {
    return addr != 0u && size != 0u && uint64_t(addr) + size <= 0x100000000ull && mem.range_accessible(addr, size, PROT_R);
}
inline bool writable(const Memory& mem, uint32_t addr, uint32_t size) {
    return addr != 0u && size != 0u && uint64_t(addr) + size <= 0x100000000ull && mem.range_accessible(addr, size, PROT_W);
}
inline uint32_t addr_add(uint32_t base, uint64_t off) { return static_cast<uint32_t>(uint64_t(base) + off); }

// Zeroes guest memory in fixed chunks, so the host never allocates a buffer the size of the guest range.
inline void zero_bytes(Memory& mem, uint32_t p, uint32_t n) {
    if (!writable(mem, p, n)) return;
    static constexpr uint8_t kZeros[256] = {};
    uint32_t done = 0u;
    while (done < n) {
        const uint32_t left = n - done;
        const uint32_t chunk = left < static_cast<uint32_t>(sizeof kZeros) ? left : static_cast<uint32_t>(sizeof kZeros);
        mem.write_bytes(addr_add(p, done), kZeros, chunk);
        done += chunk;
    }
}
inline void write_u32_if_writable(Memory& mem, uint32_t p, uint32_t value) {
    if (writable(mem, p, kPointerBytes)) mem.w32(p, value);
}
inline uint32_t float_bits(float value) {
    uint32_t bits = 0u;
    std::memcpy(&bits, &value, sizeof bits);
    return bits;
}
inline uint32_t fail(Guest& g, uint32_t error, uint32_t value = 0u) {
    g.set_last_error(error);
    return value;
}
inline bool window_known(const Guest& g, uint32_t hwnd) {
    return hwnd != 0u && g.host.window_handles.count(hwnd) != 0;
}

inline void bind_route(Guest& g, const char* dll, const char* name, unsigned argc, std::function<uint32_t(Cpu&)> fn) {
    if (g.reg.map.count({std::string(dll), Registry::key_sym(name)}) != 0) return;
    g.reg.add(dll, name, Conv::Stdcall, argc, std::move(fn));
}
inline void bind_ordinal(Guest& g, const char* dll, uint16_t ordinal, const char* name) {
    if (g.reg.ordinals.count({std::string(dll), ordinal}) != 0) return;
    g.reg.add_ordinal(dll, ordinal, name);
}

// Nested stack frame guard so forwarded calls never clobber caller arguments or trailing stack sentinels.
struct EspScope {
    Cpu& cpu;
    uint32_t saved;
    ~EspScope() { cpu.reg[ESP] = saved; }
};

inline std::optional<uint32_t> call_route(Guest& g, Cpu& c, const char* dll, const char* name,
                                          std::initializer_list<uint32_t> args) {
    auto it = g.reg.map.find({std::string(dll), Registry::key_sym(name)});
    if (it == g.reg.map.end()) return std::nullopt;
    const uint32_t frame = 4u + 4u * static_cast<uint32_t>(args.size());
    if (c.reg[ESP] < frame) return std::nullopt;
    const uint32_t new_esp = c.reg[ESP] - frame;
    if (!writable(g.mem, new_esp, frame)) return std::nullopt;
    EspScope guard{c, c.reg[ESP]};
    c.reg[ESP] = new_esp;
    g.mem.w32(new_esp, 0u);
    uint32_t idx = 0u;
    for (uint32_t v : args) {
        g.mem.w32(addr_add(new_esp, 4ull + 4ull * idx), v);
        ++idx;
    }
    return it->second.fn(c);
}

// ---- shell32.dll ----

inline uint32_t sh_get_stock_icon_info(Guest& g, Cpu& c) {
    const uint32_t psii = c.arg(2u);
    if (!writable(g.mem, psii, kShStockIconInfoBytes) || !readable(g.mem, psii, kPointerBytes) ||
        g.mem.r32(psii) != kShStockIconInfoBytes) {
        return kHrInvalidArg;
    }
    g.mem.w32(addr_add(psii, kStockIconHIconOffset), 0u);
    g.mem.w32(addr_add(psii, kStockIconIndexOffset), kNoImageIndex);
    g.mem.w32(addr_add(psii, kStockIconIconOffset), 0u);
    g.mem.w(addr_add(psii, kStockIconPathOffset), 0u, kWideCharBytes);
    return kHrFail;
}

// ---- dwmapi.dll ----

inline uint32_t dwm_set_window_attribute(Guest& g, Cpu& c) {
    if (c.arg(0u) == 0u) return kHrHandle;
    const uint32_t pv = c.arg(2u), cb = c.arg(3u);
    if (pv == 0u || cb == 0u || cb > kMaxDwmAttrBytes || !readable(g.mem, pv, cb)) return kHrInvalidArg;
    return kHrNotImpl;
}

inline uint32_t dwm_get_window_attribute(Guest& g, Cpu& c) {
    if (c.arg(0u) == 0u) return kHrHandle;
    const uint32_t pv = c.arg(2u), cb = c.arg(3u);
    if (pv == 0u || cb == 0u || cb > kMaxDwmAttrBytes || !writable(g.mem, pv, cb)) return kHrInvalidArg;
    zero_bytes(g.mem, pv, cb);
    return kHrNotImpl;
}

inline uint32_t dwm_enable_blur_behind_window(Guest& g, Cpu& c) {
    if (c.arg(0u) == 0u) return kHrHandle;
    if (!readable(g.mem, c.arg(1u), kBlurBehindBytes)) return kHrInvalidArg;
    return kHrNotImpl;
}

// ---- uxtheme.dll ----

inline uint32_t get_current_theme_name(Guest& g, Cpu& c) {
    // (pszThemeFileName, cchMaxNameChars), (pszColorBuff, cchMaxColorChars), (pszSizeBuff, cchMaxSizeChars).
    for (unsigned i = 0u; i < 6u; i += 2u) {
        const uint32_t buf = c.arg(i), cch = c.arg(i + 1u);
        if (buf != 0u && static_cast<int32_t>(cch) > 0 && writable(g.mem, buf, kWideCharBytes)) {
            g.mem.w(buf, 0u, kWideCharBytes);
        }
    }
    return kHrPropIdUnsupported;
}

// ---- wtsapi32.dll and kernel32.dll ----

inline uint32_t wts_query_session_information_w(Guest& g, Cpu& c) {
    zero_bytes(g.mem, c.arg(3u), kPointerBytes);
    zero_bytes(g.mem, c.arg(4u), kPointerBytes);
    return fail(g, kErrCallNotImplemented, 0u);
}

// ---- ole32.dll and oleaut32.dll ----

inline uint32_t co_get_malloc(Guest& g, Cpu& c) {
    const uint32_t ctx = c.arg(0u), out = c.arg(1u);
    zero_bytes(g.mem, out, kPointerBytes);
    if (ctx != kMemContextTask || !writable(g.mem, out, kPointerBytes)) return kHrInvalidArg;
    return kHrNotImpl;
}

// ---- user32.dll ----

inline uint32_t is_touch_window(Guest& g, Cpu& c) {
    zero_bytes(g.mem, c.arg(1u), kPointerBytes);
    return 0u;
}

inline uint32_t real_get_window_class_w(Guest& g, Cpu& c) {
    const auto ret = call_route(g, c, "user32.dll", "GetClassNameW", {c.arg(0u), c.arg(1u), c.arg(2u)});
    return ret ? *ret : fail(g, kErrCallNotImplemented, 0u);
}

inline uint32_t change_window_message_filter_ex(Guest& g, Cpu& c) {
    if (!window_known(g, c.arg(0u))) return fail(g, kErrInvalidWindowHandle, 0u);
    const uint32_t cfs = c.arg(3u);
    if (cfs == 0u) return 1u;
    if (!writable(g.mem, cfs, kChangeFilterBytes) || !readable(g.mem, cfs, kPointerBytes) ||
        g.mem.r32(cfs) < kChangeFilterBytes) {
        return fail(g, kErrInvalidParameter, 0u);
    }
    g.mem.w32(addr_add(cfs, kChangeFilterExtStatusOffset), 0u);
    return 1u;
}

// ---- gdi32.dll ----

inline uint32_t get_char_abc_widths_float_w(Guest& g, Cpu& c) {
    const uint32_t hdc = c.arg(0u), first = c.arg(1u), last = c.arg(2u), out = c.arg(3u);
    if (hdc == 0u || first > last) return fail(g, kErrInvalidParameter, 0u);
    const uint64_t count = uint64_t(last) - uint64_t(first) + 1ull;
    if (count > kMaxAbcFloatGlyphs) return fail(g, kErrInvalidParameter, 0u);
    const uint32_t glyphs = static_cast<uint32_t>(count);
    if (!writable(g.mem, out, static_cast<uint32_t>(count * kAbcFloatBytes))) return fail(g, kErrInvalidParameter, 0u);
    const uint32_t entry[3] = {float_bits(0.0f), float_bits(8.0f), float_bits(0.0f)};
    for (uint32_t i = 0u; i < glyphs; ++i) {
        for (uint32_t k = 0u; k < 3u; ++k) {
            g.mem.w32(addr_add(out, uint64_t(i) * kAbcFloatBytes + 4ull * k), entry[k]);
        }
    }
    return 1u;
}

}  // namespace ui_shell

// Registers the 41 bindings (39 stdcall names and 2 ordinal aliases). Names and ordinals already bound are skipped.
inline void register_ui_shell_routes(Guest& g) {
    namespace ui = ui_shell;

    // shell32.dll (4 names, ordinal 727 aliases SHGetImageList)
    ui::bind_route(g, "shell32.dll", "SHGetStockIconInfo", 3u,
                   [&g](Cpu& c) -> uint32_t { return ui::sh_get_stock_icon_info(g, c); });
    ui::bind_route(g, "shell32.dll", "SHGetKnownFolderIDList", 4u, [&g](Cpu& c) -> uint32_t {
        ui::zero_bytes(g.mem, c.arg(3u), ui::kPointerBytes);
        return ui::kHrNotImpl;
    });
    ui::bind_route(g, "shell32.dll", "Shell_NotifyIconGetRect", 2u, [&g](Cpu& c) -> uint32_t {
        ui::zero_bytes(g.mem, c.arg(1u), ui::kRectBytes);
        return ui::kHrFail;
    });
    ui::bind_route(g, "shell32.dll", "SHGetImageList", 3u, [&g](Cpu& c) -> uint32_t {
        ui::zero_bytes(g.mem, c.arg(2u), ui::kPointerBytes);
        return ui::kHrNoInterface;
    });
    ui::bind_ordinal(g, "shell32.dll", 727u, "SHGetImageList");

    // dwmapi.dll (3)
    ui::bind_route(g, "dwmapi.dll", "DwmSetWindowAttribute", 4u,
                   [&g](Cpu& c) -> uint32_t { return ui::dwm_set_window_attribute(g, c); });
    ui::bind_route(g, "dwmapi.dll", "DwmGetWindowAttribute", 4u,
                   [&g](Cpu& c) -> uint32_t { return ui::dwm_get_window_attribute(g, c); });
    ui::bind_route(g, "dwmapi.dll", "DwmEnableBlurBehindWindow", 2u,
                   [&g](Cpu& c) -> uint32_t { return ui::dwm_enable_blur_behind_window(g, c); });

    // uxtheme.dll (14 names, ordinal 47 aliases DrawThemeBackgroundEx)
    ui::bind_route(g, "uxtheme.dll", "IsAppThemed", 0u, [](Cpu&) -> uint32_t { return 0u; });
    ui::bind_route(g, "uxtheme.dll", "CloseThemeData", 1u, [](Cpu&) -> uint32_t { return ui::kHrOk; });
    ui::bind_route(g, "uxtheme.dll", "SetWindowTheme", 3u, [](Cpu& c) -> uint32_t {
        return c.arg(0u) == 0u ? ui::kHrHandle : ui::kHrNotImpl;
    });
    ui::bind_route(g, "uxtheme.dll", "IsThemeBackgroundPartiallyTransparent", 3u, [](Cpu&) -> uint32_t { return 0u; });
    ui::bind_route(g, "uxtheme.dll", "DrawThemeBackgroundEx", 6u, [](Cpu&) -> uint32_t { return ui::kHrHandle; });
    ui::bind_ordinal(g, "uxtheme.dll", 47u, "DrawThemeBackgroundEx");
    ui::bind_route(g, "uxtheme.dll", "GetCurrentThemeName", 6u,
                   [&g](Cpu& c) -> uint32_t { return ui::get_current_theme_name(g, c); });
    ui::bind_route(g, "uxtheme.dll", "GetThemeBackgroundRegion", 6u, [&g](Cpu& c) -> uint32_t {
        ui::zero_bytes(g.mem, c.arg(5u), ui::kPointerBytes);
        return ui::kHrHandle;
    });
    ui::bind_route(g, "uxtheme.dll", "GetThemeTransitionDuration", 6u, [&g](Cpu& c) -> uint32_t {
        ui::zero_bytes(g.mem, c.arg(5u), ui::kPointerBytes);
        return ui::kHrHandle;
    });
    ui::bind_route(g, "uxtheme.dll", "GetThemePropertyOrigin", 5u, [&g](Cpu& c) -> uint32_t {
        ui::write_u32_if_writable(g.mem, c.arg(4u), ui::kPoNotFound);
        return ui::kHrHandle;
    });
    ui::bind_route(g, "uxtheme.dll", "GetThemeMargins", 7u, [&g](Cpu& c) -> uint32_t {
        ui::zero_bytes(g.mem, c.arg(6u), ui::kMarginsBytes);
        return ui::kHrHandle;
    });
    ui::bind_route(g, "uxtheme.dll", "GetThemeEnumValue", 5u, [&g](Cpu& c) -> uint32_t {
        ui::zero_bytes(g.mem, c.arg(4u), ui::kPointerBytes);
        return ui::kHrHandle;
    });
    ui::bind_route(g, "uxtheme.dll", "GetThemeInt", 5u, [&g](Cpu& c) -> uint32_t {
        ui::zero_bytes(g.mem, c.arg(4u), ui::kPointerBytes);
        return ui::kHrHandle;
    });
    ui::bind_route(g, "uxtheme.dll", "GetThemePartSize", 7u, [&g](Cpu& c) -> uint32_t {
        ui::zero_bytes(g.mem, c.arg(6u), ui::kSizeBytes);
        return ui::kHrHandle;
    });
    ui::bind_route(g, "uxtheme.dll", "GetThemeBool", 5u, [&g](Cpu& c) -> uint32_t {
        ui::zero_bytes(g.mem, c.arg(4u), ui::kPointerBytes);
        return ui::kHrHandle;
    });

    // wtsapi32.dll (2) and kernel32.dll (1)
    ui::bind_route(g, "wtsapi32.dll", "WTSQuerySessionInformationW", 5u,
                   [&g](Cpu& c) -> uint32_t { return ui::wts_query_session_information_w(g, c); });
    ui::bind_route(g, "wtsapi32.dll", "WTSFreeMemory", 1u, [](Cpu&) -> uint32_t { return 0u; });
    ui::bind_route(g, "kernel32.dll", "WTSGetActiveConsoleSessionId", 0u,
                   [](Cpu&) -> uint32_t { return ui::kConsoleSessionId; });

    // ole32.dll (1) and oleaut32.dll (2)
    ui::bind_route(g, "ole32.dll", "CoGetMalloc", 2u, [&g](Cpu& c) -> uint32_t { return ui::co_get_malloc(g, c); });
    ui::bind_route(g, "oleaut32.dll", "SafeArrayCreateVector", 3u,
                   [&g](Cpu&) -> uint32_t { return ui::fail(g, ui::kErrCallNotImplemented, 0u); });
    ui::bind_route(g, "oleaut32.dll", "SafeArrayPutElement", 3u, [](Cpu& c) -> uint32_t {
        return c.arg(0u) == 0u ? ui::kHrInvalidArg : ui::kHrNotImpl;
    });

    // user32.dll (10)
    ui::bind_route(g, "user32.dll", "RegisterTouchWindow", 2u,
                   [&g](Cpu&) -> uint32_t { return ui::fail(g, ui::kErrCallNotImplemented, 0u); });
    ui::bind_route(g, "user32.dll", "UnregisterTouchWindow", 1u,
                   [&g](Cpu&) -> uint32_t { return ui::fail(g, ui::kErrCallNotImplemented, 0u); });
    ui::bind_route(g, "user32.dll", "IsTouchWindow", 2u, [&g](Cpu& c) -> uint32_t { return ui::is_touch_window(g, c); });
    ui::bind_route(g, "user32.dll", "GetTouchInputInfo", 4u,
                   [&g](Cpu&) -> uint32_t { return ui::fail(g, ui::kErrInvalidHandle, 0u); });
    ui::bind_route(g, "user32.dll", "CloseTouchInputHandle", 1u,
                   [&g](Cpu&) -> uint32_t { return ui::fail(g, ui::kErrInvalidHandle, 0u); });
    ui::bind_route(g, "user32.dll", "UnregisterPowerSettingNotification", 1u,
                   [&g](Cpu&) -> uint32_t { return ui::fail(g, ui::kErrInvalidHandle, 0u); });
    ui::bind_route(g, "user32.dll", "RealGetWindowClassW", 3u,
                   [&g](Cpu& c) -> uint32_t { return ui::real_get_window_class_w(g, c); });
    ui::bind_route(g, "user32.dll", "ChangeWindowMessageFilterEx", 4u,
                   [&g](Cpu& c) -> uint32_t { return ui::change_window_message_filter_ex(g, c); });
    ui::bind_route(g, "user32.dll", "IsHungAppWindow", 1u, [](Cpu&) -> uint32_t { return 0u; });
    ui::bind_route(g, "user32.dll", "UpdateLayeredWindowIndirect", 2u,
                   [&g](Cpu&) -> uint32_t { return ui::fail(g, ui::kErrCallNotImplemented, 0u); });

    // gdi32.dll (2)
    ui::bind_route(g, "gdi32.dll", "GetCharABCWidthsFloatW", 4u,
                   [&g](Cpu& c) -> uint32_t { return ui::get_char_abc_widths_float_w(g, c); });
    ui::bind_route(g, "gdi32.dll", "RemoveFontResourceExW", 3u,
                   [&g](Cpu&) -> uint32_t { return ui::fail(g, ui::kErrCallNotImplemented, 0u); });
}

}  // namespace x86
