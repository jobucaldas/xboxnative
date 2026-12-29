// SPDX-License-Identifier: GPL-3.0-or-later
// PE32 routes: 105 unbound stdcall names across 16 DLLs (345 dwords total), verified against the i686-w64-mingw32
// import libraries and Windows/Wine headers. They span advapi32, comdlg32, crypt32, gdi32, gdiplus, hid, kernel32,
// ole32, secur32, shell32, shlwapi, urlmon, user32, winhttp, winmm and winspool.drv. register_wave16_routes() skips
// any name that is already bound, so a second call changes nothing and earlier bindings are kept.
//
// Each route does one of these:
//  - Does the work: GetSecurityDescriptorSacl, InitializeAcl, GetFileTitleA, PathSkipRootA, CharToOemW, CopyStgMedium
//    (for TYMED_NULL), GetLayout, SetLayout (per-DC table with a 4096-entry cap and dead-DC reclamation),
//    GetTextExtentPointW (forwards to GetTextExtentPoint32W, with a local fallback when unbound), and
//    GlobalGetAtomNameW (mirrors GlobalAddAtomW and GlobalDeleteAtom when bound beforehand).
//  - Forwards to bound routes after validating arguments: CreatePenIndirect, CreateBitmapIndirect, SetPixelV,
//    GdipDrawImageI, SHGetDiskFreeSpaceExW and DefFrameProcW (NULL MDI client only).
//  - Answers from fixed host state: GetTextCharacterExtra returns 0 for a known DC, FlashWindow returns 0 for a known
//    window, GdipGetImagePixelFormat validates live bitmaps via GdipGetImageWidth before returning NotImplemented,
//    DDEML reports uninitialized/error codes, HID reports invalid handles or preparsed data, winmm reports
//    unplugged joystick or missing mixer devices, and winspool.drv reports invalid printer name or handle.
//  - Fails closed with the Win32, HRESULT, SSPI, GDI+ or NTSTATUS code for its surface and validates every guest
//    pointer before use (rejecting NULL, unmapped, read-only, truncated and >4 GiB wrap-around ranges).
//
// Output pointers zeroed on failure (only when writable):
//  - ConvertStringSecurityDescriptorToSecurityDescriptorW: arg(2) (4 bytes) and arg(3) (4 bytes).
//  - CryptVerifyMessageSignature: arg(6) (ppSignerCert, 4 bytes).
//  - GdipBitmapLockBits: arg(4) (BitmapData, 24 bytes).
//  - GdipCreateBitmapFromHBITMAP: arg(2) (4 bytes).
//  - GdipCreateBitmapFromStream: arg(1) (4 bytes).
//  - GdipCreateFromHDC: arg(1) (4 bytes).
//  - GdipGetImagePaletteSize: arg(1) (4 bytes).
//  - GdipGetImagePixelFormat: arg(1) (4 bytes).
//  - CreateBindCtx: arg(1) (4 bytes).
//  - OleCreate: arg(6) (4 bytes).
//  - SHGetDesktopFolder: arg(0) (4 bytes).
//  - CopyStgMedium: arg(1) (STGMEDIUM, 12 bytes) once source readability and destination writability pass.
//  - DdeInitializeW: arg(0) (pidInst, 4 bytes) when ulRes is 0 and pidInst is writable.
//  - DdeClientTransaction: arg(7) (pdwResult, 4 bytes).
//  - joyGetThreshold: arg(1) (4 bytes) when uJoyID < 16 and writable.
//  - mixerGetID: arg(1) (4 bytes) when writable.
//  - OpenPrinterA: arg(1) (4 bytes) when writable.
//  - ShellExecuteExW: writes hInstApp = 5 and hProcess = 0 only when cbSize >= 60 and the struct is writable.
//
// Intentional divergences from Wine:
//  - GlobalGetAtomNameW mirrors GlobalAddAtomW and GlobalDeleteAtom and observes GlobalAddAtomA when bound before
//    register_wave16_routes(). Every string atom ID returned by GlobalAddAtomA (0xC000..0xFFFF) is recorded, and
//    GlobalGetAtomNameW fails closed with 0 and ERROR_FILE_NOT_FOUND for those IDs so colliding or A-table IDs never
//    return the wrong string. Atoms added before register_wave16_routes() are not in the mirror. Wine shares one
//    global atom table across A and W calls. An atom of 0 or an unknown string atom fails with ERROR_INVALID_HANDLE;
//    a size <= 0 returns 0 with ERROR_MORE_DATA without writing. On truncation (0 < nSize <= name.size()), it writes
//    nSize - 1 characters plus NUL and returns nSize - 1 with ERROR_MORE_DATA (Wine/Windows leave ERROR_SUCCESS).
//  - PathSkipRootA handles drive roots ("C:\", "C:"), single-backslash root ("\"), and UNC "\\server\share[\...]"
//    bounded to 260 bytes. Malformed UNC prefixes, empty server or share, relative paths and bad pointers return NULL.
//  - CharToOemW converts UTF-16 to CP437 using the same static mapping and best-fit fallbacks as CharToOemA and
//    CharToOemBuffW, rather than the active host OEM code page. Source and destination may overlap (in-place works).
//  - GetLayout and SetLayout accept only LAYOUT_RTL (0x01) and LAYOUT_BITMAPORIENTATIONPRESERVED (0x08) (mask 0x09),
//    rejecting all other bits with GDI_ERROR and ERROR_INVALID_PARAMETER. Custom entries are capped at 4096 live DCs,
//    reclaiming deleted DCs only when the cap is hit; exceeding 4096 live entries returns GDI_ERROR with
//    ERROR_NOT_ENOUGH_MEMORY.
//  - GetTextExtentPointW checks DC membership in gdi_dcs and forwards to GetTextExtentPoint32W, falling back to the
//    same fixed-cell font math when unbound.
//  - GetSecurityDescriptorSacl validates full 20-byte readability before reading fields, checks revision 1, writes
//    *lpbSaclPresent = 0 and explicitly zeroes *pSacl and *lpbSaclDefaulted when non-NULL and writable if
//    SE_SACL_PRESENT is clear (NULL pointers remain allowed), and rejects self-relative wrap-around with
//    ERROR_INVALID_SECURITY_DESCR without partially updating outputs.
//  - InitializeAcl accepts revisions 2..4, aligns nAclLength down to a multiple of 4, checks full writability for the
//    aligned length, and rejects lengths < 8 with ERROR_INSUFFICIENT_BUFFER and > 0xFFFF with ERROR_INVALID_PARAMETER.
//  - GetFileTitleA rejects names containing '*', '[' or ']', trailing '\', '/' or ':', empty strings and unreadable
//    buffers, matching the existing GetFileTitleW implementation.
//  - GetTextCharacterExtra always returns 0 for a known DC because SetTextCharacterExtra fails closed.
//  - CopyStgMedium supports only TYMED_NULL with NULL pUnkForRelease (returning S_OK and zeroing dest) and returns
//    E_NOTIMPL for all other media types after zeroing dest.
//  - GdipGetImagePixelFormat zeroes *format when writable, validates live bitmap handles via GdipGetImageWidth when
//    bound, and fails closed with NotImplemented (6).
//  - joyGetThreshold, joySetThreshold, joySetCapture and joyReleaseCapture reject uJoyID >= 16 with JOYERR_PARMS (165)
//    before returning JOYERR_UNPLUGGED (167).
//  - CertVerifyTimeValidity fails closed with -1 (0xFFFFFFFF) and ERROR_CALL_NOT_IMPLEMENTED rather than 0, because
//    0 denotes a time-valid certificate in Win32.
//  - DdeInitializeW fails closed with DMLERR_SYS_ERROR (0x400F) or DMLERR_INVALIDPARAMETER (0x4006), never 0.
//  - SetCaretBlinkTime fails closed with ERROR_CALL_NOT_IMPLEMENTED so GetCaretBlinkTime stays consistent at 530 ms.
//  - Region, metafile, printing, crypt32, comdlg32 dialog, WinHTTP, HID, DDE and OLE container routes fail closed
//    because this host has no corresponding backend state.
#pragma once
#include <algorithm>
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
namespace wave16 {

// Win32, HRESULT, SSPI, GDI, GDI+, NTSTATUS, DDEML and MMRESULT codes.
constexpr uint32_t kErrSuccess = 0u, kErrFileNotFound = 2u, kErrAccessDenied = 5u, kErrInvalidHandle = 6u;
constexpr uint32_t kErrNotEnoughMemory = 8u;
constexpr uint32_t kErrInvalidParameter = 87u, kErrCallNotImplemented = 120u, kErrInsufficientBuffer = 122u;
constexpr uint32_t kErrMoreData = 234u, kErrNoAccess = 998u, kErrUnknownRevision = 1305u;
constexpr uint32_t kErrInvalidSecurityDescr = 1338u, kErrInvalidWindowHandle = 1400u, kErrInvalidPrinterName = 1801u;
constexpr uint32_t kHrOk = 0u, kHrNotImplemented = 0x80004001u, kHrPointer = 0x80004003u;
constexpr uint32_t kHrHandle = 0x80070006u, kHrInvalidArg = 0x80070057u, kSecUnsupportedFunction = 0x80090302u;
constexpr uint32_t kGdiError = 0xFFFFFFFFu, kClrInvalid = 0xFFFFFFFFu, kCharExtraError = 0x80000000u;
constexpr uint32_t kLayoutLtr = 0u, kLayoutMask = 0x09u;
constexpr uint32_t kGdipOk = 0u, kGdipInvalidParameter = 2u, kGdipOutOfMemory = 3u, kGdipNotImplemented = 6u;
constexpr uint32_t kHidStatusInvalidPreparsedData = 0xC0110001u;
constexpr uint32_t kDmlerrDllNotInitialized = 0x4003u, kDmlerrInvalidParameter = 0x4006u, kDmlerrSysError = 0x400Fu;
constexpr uint32_t kMmsysBadDeviceId = 2u, kMmsysInvalHandle = 5u, kMmsysInvalParam = 11u;
constexpr uint32_t kJoyErrParms = 165u, kJoyErrUnplugged = 167u, kMaxJoyId = 16u, kMixerObjectfHandle = 0x80000000u;

// Structure sizes, flags and limits (x86 layout).
constexpr uint32_t kFail = 0xFFFFFFFFu, kTrue = 1u, kFalse = 0u, kPointerBytes = 4u, kMaxDcStates = 4096u;
constexpr uint32_t kAclHeaderBytes = 8u, kSdBytes = 20u, kSdSaclOffset = 12u;
constexpr uint32_t kSeSaclPresent = 0x0010u, kSeSaclDefaulted = 0x0020u, kSeSelfRelative = 0x8000u;
constexpr uint32_t kFindReplaceBytes = 40u, kPageSetupBytes = 84u, kUrlComponentsBytes = 60u;
constexpr uint32_t kShellExecInfoBytes = 60u, kShellExecHInstAppOffset = 32u, kShellExecHProcessOffset = 56u;
constexpr uint32_t kLogPenBytes = 16u, kBitmapBytes = 24u, kBitmapDataBytes = 24u;
constexpr uint32_t kStgMediumBytes = 12u, kMsgBytes = 28u;
constexpr uint32_t kAtomNameChars = 255u, kIntAtomMax = 0xBFFFu;
constexpr uint32_t kStringAtomFirst = 0xC000u, kStringAtomLast = 0xFFFFu;
constexpr uint32_t kMaxPathChars = 260u, kMaxWideChars = 0x8000u, kMaxFileTitle = 0x7FFFu;

// CP437 glyphs for bytes 0x80..0xFF as Unicode code points (matches x86_u32_tail.h).
constexpr uint16_t kOem437[128] = {
    0x00C7, 0x00FC, 0x00E9, 0x00E2, 0x00E4, 0x00E0, 0x00E5, 0x00E7, 0x00EA, 0x00EB, 0x00E8, 0x00EF, 0x00EE, 0x00EC, 0x00C4, 0x00C5,
    0x00C9, 0x00E6, 0x00C6, 0x00F4, 0x00F6, 0x00F2, 0x00FB, 0x00F9, 0x00FF, 0x00D6, 0x00DC, 0x00A2, 0x00A3, 0x00A5, 0x20A7, 0x0192,
    0x00E1, 0x00ED, 0x00F3, 0x00FA, 0x00F1, 0x00D1, 0x00AA, 0x00BA, 0x00BF, 0x2310, 0x00AC, 0x00BD, 0x00BC, 0x00A1, 0x00AB, 0x00BB,
    0x2591, 0x2592, 0x2593, 0x2502, 0x2524, 0x2561, 0x2562, 0x2556, 0x2555, 0x2563, 0x2551, 0x2557, 0x255D, 0x255C, 0x255B, 0x2510,
    0x2514, 0x2534, 0x252C, 0x251C, 0x2500, 0x253C, 0x255E, 0x255F, 0x255A, 0x2554, 0x2569, 0x2566, 0x2560, 0x2550, 0x256C, 0x2567,
    0x2568, 0x2564, 0x2565, 0x2559, 0x2558, 0x2552, 0x2553, 0x256B, 0x256A, 0x2518, 0x250C, 0x2588, 0x2584, 0x258C, 0x2590, 0x2580,
    0x03B1, 0x00DF, 0x0393, 0x03C0, 0x03A3, 0x03C3, 0x00B5, 0x03C4, 0x03A6, 0x0398, 0x03A9, 0x03B4, 0x221E, 0x03C6, 0x03B5, 0x2229,
    0x2261, 0x00B1, 0x2265, 0x2264, 0x2320, 0x2321, 0x00F7, 0x2248, 0x00B0, 0x2219, 0x00B7, 0x221A, 0x207F, 0x00B2, 0x25A0, 0x00A0};
// Best-fit ASCII for Latin-1 letters 0xC0..0xFF absent from CP437.
constexpr char kLatinFit[65] = "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYTsaaaaaaaceeeeiiiidnooooo/ouuuuyty";

// ---- range, error and registry helpers (self-contained, no other route header needed) ----

inline bool readable(const Memory& mem, uint32_t addr, uint32_t size) {
    return addr != 0u && size != 0u && uint64_t(addr) + size <= 0x100000000ull && mem.range_accessible(addr, size, PROT_R);
}
inline bool writable(const Memory& mem, uint32_t addr, uint32_t size) {
    return addr != 0u && size != 0u && uint64_t(addr) + size <= 0x100000000ull && mem.range_accessible(addr, size, PROT_W);
}
inline uint32_t addr_add(uint32_t base, uint64_t off) { return static_cast<uint32_t>(uint64_t(base) + off); }

inline void zero_bytes(Memory& mem, uint32_t p, uint32_t n) {
    if (!writable(mem, p, n)) return;
    const std::vector<uint8_t> zeros(n, 0u);
    mem.write_bytes(p, zeros.data(), n);
}

inline bool read_ansi(Memory& mem, uint32_t p, uint32_t max_chars, std::string& out) {
    out.clear();
    if (p == 0u) return false;
    for (uint32_t i = 0u; i <= max_chars; ++i) {
        if (uint64_t(p) + i + 1ull > 0x100000000ull) return false;
        const uint32_t at = addr_add(p, i);
        if (!readable(mem, at, 1u)) return false;
        const uint8_t ch = mem.r8(at);
        if (ch == 0u) return true;
        if (i == max_chars) return false;
        out.push_back(static_cast<char>(ch));
    }
    return false;
}

inline bool read_wide(Memory& mem, uint32_t p, uint32_t max_chars, std::u16string& out) {
    out.clear();
    if (p == 0u) return false;
    for (uint32_t i = 0u; i <= max_chars; ++i) {
        const uint64_t off = uint64_t(i) * 2ull;
        if (uint64_t(p) + off + 2ull > 0x100000000ull) return false;
        const uint32_t at = addr_add(p, off);
        if (!readable(mem, at, 2u)) return false;
        const char16_t unit = static_cast<char16_t>(mem.r(at, 2u));
        if (unit == u'\0') return true;
        if (i == max_chars) return false;
        out.push_back(unit);
    }
    return false;
}

inline uint32_t fail(Guest& g, uint32_t error, uint32_t value = 0u) {
    g.set_last_error(error);
    return value;
}
inline uint32_t not_implemented(Guest& g, uint32_t value = 0u) { return fail(g, kErrCallNotImplemented, value); }
inline uint32_t bad_handle(Guest& g, uint32_t value = 0u) { return fail(g, kErrInvalidHandle, value); }

inline bool dc_known(const Guest& g, uint32_t hdc) {
    return hdc != 0u && (g.gdi_dcs.count(hdc) != 0 || g.host.dc_handles.count(hdc) != 0);
}
inline bool window_known(const Guest& g, uint32_t hwnd) {
    return hwnd != 0u && g.host.window_handles.count(hwnd) != 0;
}

inline uint32_t dc_not_implemented(Guest& g, uint32_t hdc, uint32_t value = 0u) {
    return dc_known(g, hdc) ? not_implemented(g, value) : bad_handle(g, value);
}
inline uint32_t window_not_implemented(Guest& g, uint32_t hwnd, uint32_t value = 0u) {
    return window_known(g, hwnd) ? not_implemented(g, value) : fail(g, kErrInvalidWindowHandle, value);
}

inline bool bound(const Guest& g, const char* dll, const char* name) {
    return g.reg.map.count({std::string(dll), Registry::key_sym(name)}) != 0;
}

inline void bind_route(Guest& g, Conv conv, const char* dll, const char* name, unsigned argc,
                       std::function<uint32_t(Cpu&)> fn) {
    if (bound(g, dll, name)) return;
    g.reg.add(dll, name, conv, argc, std::move(fn));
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

struct HeapTemp {
    GuestHeap& heap;
    uint32_t addr = 0u;
    HeapTemp(GuestHeap& h, uint32_t bytes) : heap(h), addr(h.try_alloc(bytes)) {}
    HeapTemp(const HeapTemp&) = delete;
    HeapTemp& operator=(const HeapTemp&) = delete;
    ~HeapTemp() {
        if (addr != 0u) heap.release(addr);
    }
};

// ---- state tables ----

struct LayoutState {
    std::map<uint32_t, uint32_t> layouts;
};

struct GlobalAtomEntry {
    std::u16string name;
    uint32_t refs = 0u;
};

struct GlobalAtomMirror {
    std::map<uint16_t, GlobalAtomEntry> entries;
    std::set<uint16_t> ansi_ids;
};

// ---- advapi32.dll ----

inline uint32_t get_security_descriptor_sacl(Guest& g, Cpu& c) {
    const uint32_t sd = c.arg(0u), present = c.arg(1u), sacl_out = c.arg(2u), defaulted_out = c.arg(3u);
    if (!readable(g.mem, sd, kSdBytes) || !writable(g.mem, present, kPointerBytes)) {
        return fail(g, kErrInvalidParameter, kFalse);
    }
    if (g.mem.r8(sd) != 1u) return fail(g, kErrUnknownRevision, kFalse);
    const uint32_t control = g.mem.r(addr_add(sd, 2u), 2u);
    if ((control & kSeSaclPresent) == 0u) {
        g.mem.w32(present, 0u);
        zero_bytes(g.mem, sacl_out, kPointerBytes);
        zero_bytes(g.mem, defaulted_out, kPointerBytes);
        return kTrue;
    }
    if (!writable(g.mem, sacl_out, kPointerBytes) || !writable(g.mem, defaulted_out, kPointerBytes)) {
        return fail(g, kErrInvalidParameter, kFalse);
    }
    const uint32_t raw = g.mem.r32(addr_add(sd, kSdSaclOffset));
    uint32_t sacl = raw;
    if ((control & kSeSelfRelative) != 0u) {
        if (raw == 0u) {
            sacl = 0u;
        } else if (uint64_t(sd) + raw < 0x100000000ull) {
            sacl = addr_add(sd, raw);
        } else {
            return fail(g, kErrInvalidSecurityDescr, kFalse);
        }
    }
    g.mem.w32(present, 1u);
    g.mem.w32(sacl_out, sacl);
    g.mem.w32(defaulted_out, (control & kSeSaclDefaulted) != 0u ? 1u : 0u);
    return kTrue;
}

inline uint32_t initialize_acl(Guest& g, Cpu& c) {
    const uint32_t acl = c.arg(0u), len = c.arg(1u), rev = c.arg(2u);
    if (len < kAclHeaderBytes) return fail(g, kErrInsufficientBuffer, kFalse);
    if (len > 0xFFFFu) return fail(g, kErrInvalidParameter, kFalse);
    if (rev < 2u || rev > 4u) return fail(g, kErrUnknownRevision, kFalse);
    const uint32_t aligned = len & ~3u;
    if (!writable(g.mem, acl, aligned)) return fail(g, kErrInvalidParameter, kFalse);
    g.mem.w8(acl, static_cast<uint8_t>(rev));
    g.mem.w8(addr_add(acl, 1u), 0u);
    g.mem.w(addr_add(acl, 2u), aligned, 2u);
    g.mem.w(addr_add(acl, 4u), 0u, 2u);
    g.mem.w(addr_add(acl, 6u), 0u, 2u);
    return kTrue;
}

// ---- comdlg32.dll ----

inline uint32_t find_or_replace_text_w(Guest& g, Cpu& c) {
    const uint32_t p = c.arg(0u);
    if (!readable(g.mem, p, kFindReplaceBytes) || g.mem.r32(p) != kFindReplaceBytes) {
        return fail(g, kErrInvalidParameter, 0u);
    }
    return not_implemented(g, 0u);
}

inline uint32_t page_setup_dlg_w(Guest& g, Cpu& c) {
    const uint32_t p = c.arg(0u);
    if (!readable(g.mem, p, kPageSetupBytes) || g.mem.r32(p) != kPageSetupBytes) {
        return fail(g, kErrInvalidParameter, 0u);
    }
    return not_implemented(g, 0u);
}

inline uint32_t get_file_title_a(Guest& g, Cpu& c) {
    const uint32_t src = c.arg(0u), dst = c.arg(1u), cap = c.arg(2u) & 0xFFFFu;
    std::string name;
    if (!read_ansi(g.mem, src, kMaxFileTitle, name) || name.empty()) return kFail;
    if (name.find_first_of("*[]") != std::string::npos) return kFail;
    const char last = name.back();
    if (last == '\\' || last == '/' || last == ':') return kFail;
    const size_t sep = name.find_last_of("\\/:");
    const std::string file = sep == std::string::npos ? name : name.substr(sep + 1u);
    const uint32_t needed = static_cast<uint32_t>(file.size()) + 1u;
    if (needed > kMaxFileTitle) return kFail;
    if (cap < needed) return needed;
    if (!writable(g.mem, dst, needed)) return kFail;
    g.mem.write_bytes(dst, file.c_str(), needed);
    return 0u;
}

// ---- gdi32.dll ----

inline uint32_t get_layout(Guest& g, Cpu& c, const LayoutState& st) {
    const uint32_t hdc = c.arg(0u);
    if (!dc_known(g, hdc)) return fail(g, kErrInvalidHandle, kGdiError);
    const auto it = st.layouts.find(hdc);
    return it == st.layouts.end() ? kLayoutLtr : it->second;
}

inline uint32_t set_layout(Guest& g, Cpu& c, LayoutState& st) {
    const uint32_t hdc = c.arg(0u), layout = c.arg(1u);
    if (!dc_known(g, hdc)) return fail(g, kErrInvalidHandle, kGdiError);
    if ((layout & ~kLayoutMask) != 0u) return fail(g, kErrInvalidParameter, kGdiError);
    const auto existing = st.layouts.find(hdc);
    if (existing != st.layouts.end()) {
        const uint32_t prev = existing->second;
        existing->second = layout;
        return prev;
    }
    if (st.layouts.size() >= kMaxDcStates) {
        for (auto it = st.layouts.begin(); it != st.layouts.end();) {
            it = dc_known(g, it->first) ? std::next(it) : st.layouts.erase(it);
        }
        if (st.layouts.size() >= kMaxDcStates) return fail(g, kErrNotEnoughMemory, kGdiError);
    }
    st.layouts[hdc] = layout;
    return kLayoutLtr;
}

inline uint32_t get_text_extent_point_w(Guest& g, Cpu& c) {
    const uint32_t hdc = c.arg(0u), text = c.arg(1u), count_raw = c.arg(2u), out = c.arg(3u);
    const int32_t count = static_cast<int32_t>(count_raw);
    const auto dc_it = g.gdi_dcs.find(hdc);
    if (dc_it == g.gdi_dcs.end()) return fail(g, kErrInvalidHandle, kFalse);
    if (count < 0 || !writable(g.mem, out, 8u)) return fail(g, kErrInvalidParameter, kFalse);
    if (count > 0) {
        const uint64_t bytes = uint64_t(static_cast<uint32_t>(count)) * 2ull;
        if (bytes > 0xFFFFFFFFull || !readable(g.mem, text, static_cast<uint32_t>(bytes))) {
            return fail(g, kErrInvalidParameter, kFalse);
        }
    }
    if (const auto ret = call_route(g, c, "gdi32.dll", "GetTextExtentPoint32W", {hdc, text, count_raw, out})) {
        return *ret;
    }
    // Fallback fixed-cell font math matching Guest::register_all() when GetTextExtentPoint32W is unbound.
    uint32_t height = 0u, width = 0u;
    const auto obj_it = g.gdi_objects.find(dc_it->second.font);
    if (obj_it != g.gdi_objects.end() && obj_it->second.kind == 3u) {
        height = obj_it->second.height;
        width = obj_it->second.width;
    }
    if (height == 0u) height = 16u;
    if (width == 0u) width = std::max(1u, height / 2u);
    const uint64_t cx = uint64_t(static_cast<uint32_t>(count)) * width;
    if (cx > 0x7FFFFFFFull || height > 0x7FFFFFFFu) return fail(g, kErrInvalidParameter, kFalse);
    g.mem.w32(out, static_cast<uint32_t>(cx));
    g.mem.w32(addr_add(out, 4u), height);
    return kTrue;
}

inline uint32_t create_pen_indirect(Guest& g, Cpu& c) {
    const uint32_t p = c.arg(0u);
    if (!readable(g.mem, p, kLogPenBytes)) return fail(g, kErrInvalidParameter, 0u);
    const uint32_t style = g.mem.r32(p), width = g.mem.r32(addr_add(p, 4u)), color = g.mem.r32(addr_add(p, 12u));
    const auto ret = call_route(g, c, "gdi32.dll", "CreatePen", {style, width, color});
    return ret ? *ret : not_implemented(g, 0u);
}

inline uint32_t create_bitmap_indirect(Guest& g, Cpu& c) {
    const uint32_t p = c.arg(0u);
    if (!readable(g.mem, p, kBitmapBytes)) return fail(g, kErrInvalidParameter, 0u);
    const int32_t w = static_cast<int32_t>(g.mem.r32(addr_add(p, 4u)));
    const int32_t h = static_cast<int32_t>(g.mem.r32(addr_add(p, 8u)));
    const uint32_t planes = g.mem.r(addr_add(p, 16u), 2u);
    const uint32_t bpp = g.mem.r(addr_add(p, 18u), 2u);
    const uint32_t bits = g.mem.r32(addr_add(p, 20u));
    const bool valid_bpp = bpp == 1u || bpp == 4u || bpp == 8u || bpp == 16u || bpp == 24u || bpp == 32u;
    if (w <= 0 || h <= 0 || w > 16384 || h > 16384 || planes != 1u || !valid_bpp) {
        return fail(g, kErrInvalidParameter, 0u);
    }
    const uint32_t uw = static_cast<uint32_t>(w), uh = static_cast<uint32_t>(h);
    const uint32_t pitch = static_cast<uint32_t>(((uint64_t(uw) * bpp + 15ull) / 16ull) * 2ull);
    const uint64_t bytes = uint64_t(pitch) * uh;
    if (bytes > 0x4000000ull) return fail(g, kErrInvalidParameter, 0u);
    if (bits != 0u && !readable(g.mem, bits, static_cast<uint32_t>(bytes))) {
        return fail(g, kErrInvalidParameter, 0u);
    }
    const auto ret = call_route(g, c, "gdi32.dll", "CreateBitmap", {uw, uh, planes, bpp, bits});
    return ret ? *ret : not_implemented(g, 0u);
}

inline uint32_t set_pixel_v(Guest& g, Cpu& c) {
    const uint32_t hdc = c.arg(0u);
    if (!dc_known(g, hdc)) return fail(g, kErrInvalidHandle, kFalse);
    const auto ret = call_route(g, c, "gdi32.dll", "SetPixel", {hdc, c.arg(1u), c.arg(2u), c.arg(3u)});
    if (!ret) return not_implemented(g, kFalse);
    return *ret != kClrInvalid ? kTrue : kFalse;
}

inline uint32_t get_text_character_extra(Guest& g, Cpu& c) {
    if (!dc_known(g, c.arg(0u))) return fail(g, kErrInvalidHandle, kCharExtraError);
    return 0u;
}

// ---- gdiplus.dll ----

inline uint32_t gdip_draw_image_i(Guest& g, Cpu& c) {
    const uint32_t gfx = c.arg(0u), img = c.arg(1u), x = c.arg(2u), y = c.arg(3u);
    if (gfx == 0u || img == 0u) return kGdipInvalidParameter;
    if (!bound(g, "gdiplus.dll", "GdipGetImageWidth") || !bound(g, "gdiplus.dll", "GdipGetImageHeight") ||
        !bound(g, "gdiplus.dll", "GdipDrawImageRectI")) {
        return kGdipNotImplemented;
    }
    HeapTemp scratch(g.heap, 8u);
    if (scratch.addr == 0u) return kGdipOutOfMemory;
    const auto w_ret = call_route(g, c, "gdiplus.dll", "GdipGetImageWidth", {img, scratch.addr});
    if (!w_ret) return kGdipNotImplemented;
    if (*w_ret != kGdipOk) return *w_ret;
    const auto h_ret = call_route(g, c, "gdiplus.dll", "GdipGetImageHeight", {img, addr_add(scratch.addr, 4u)});
    if (!h_ret) return kGdipNotImplemented;
    if (*h_ret != kGdipOk) return *h_ret;
    const uint32_t w = g.mem.r32(scratch.addr), h = g.mem.r32(addr_add(scratch.addr, 4u));
    const auto d_ret = call_route(g, c, "gdiplus.dll", "GdipDrawImageRectI", {gfx, img, x, y, w, h});
    return d_ret ? *d_ret : kGdipNotImplemented;
}

inline uint32_t gdip_get_image_pixel_format(Guest& g, Cpu& c) {
    const uint32_t img = c.arg(0u), out = c.arg(1u);
    zero_bytes(g.mem, out, kPointerBytes);
    if (img == 0u || !writable(g.mem, out, kPointerBytes)) return kGdipInvalidParameter;
    if (!bound(g, "gdiplus.dll", "GdipGetImageWidth")) return kGdipNotImplemented;
    HeapTemp scratch(g.heap, 4u);
    if (scratch.addr == 0u) return kGdipOutOfMemory;
    const auto ret = call_route(g, c, "gdiplus.dll", "GdipGetImageWidth", {img, scratch.addr});
    if (!ret) return kGdipNotImplemented;
    if (*ret != kGdipOk) return *ret;
    return kGdipNotImplemented;
}

// ---- kernel32.dll: GlobalGetAtomNameW ----

inline std::u16string format_int_atom(uint16_t id) {
    std::string digits = std::to_string(id);
    std::u16string out;
    out.reserve(digits.size() + 1u);
    out.push_back(u'#');
    for (char ch : digits) out.push_back(static_cast<char16_t>(static_cast<unsigned char>(ch)));
    return out;
}

inline uint32_t global_get_atom_name_w(Guest& g, Cpu& c, const GlobalAtomMirror& mirror) {
    const uint16_t id = static_cast<uint16_t>(c.arg(0u) & 0xFFFFu);
    const uint32_t buf = c.arg(1u);
    const int32_t size = static_cast<int32_t>(c.arg(2u));
    std::u16string name;
    if (id == 0u) return fail(g, kErrInvalidHandle, 0u);
    if (id <= kIntAtomMax) {
        name = format_int_atom(id);
    } else {
        if (mirror.ansi_ids.count(id) != 0) return fail(g, kErrFileNotFound, 0u);
        const auto it = mirror.entries.find(id);
        if (it == mirror.entries.end()) return fail(g, kErrInvalidHandle, 0u);
        name = it->second.name;
    }
    if (size <= 0) return fail(g, kErrMoreData, 0u);
    const uint32_t room = static_cast<uint32_t>(size) - 1u;
    const uint32_t copy = std::min(static_cast<uint32_t>(name.size()), room);
    const uint32_t need_bytes = (copy + 1u) * 2u;
    if (!writable(g.mem, buf, need_bytes)) return fail(g, kErrInvalidParameter, 0u);
    for (uint32_t i = 0u; i < copy; ++i) g.mem.w(addr_add(buf, uint64_t(i) * 2ull), static_cast<uint32_t>(name[i]), 2u);
    g.mem.w(addr_add(buf, uint64_t(copy) * 2ull), 0u, 2u);
    return copy == name.size() ? fail(g, kErrSuccess, copy) : fail(g, kErrMoreData, copy);
}

// ---- ole32.dll ----

inline uint32_t create_bind_ctx(Guest& g, Cpu& c) {
    const uint32_t reserved = c.arg(0u), out = c.arg(1u);
    zero_bytes(g.mem, out, kPointerBytes);
    if (reserved != 0u) return kHrInvalidArg;
    if (out == 0u) return kHrPointer;
    if (!writable(g.mem, out, kPointerBytes)) return kHrInvalidArg;
    return kHrNotImplemented;
}

inline uint32_t is_accelerator(Guest& g, Cpu& c) {
    const uint32_t haccel = c.arg(0u), msg = c.arg(2u);
    const int32_t count = static_cast<int32_t>(c.arg(1u));
    if (count <= 0 || !readable(g.mem, msg, kMsgBytes)) return fail(g, kErrInvalidParameter, 0u);
    return haccel == 0u ? bad_handle(g, 0u) : not_implemented(g, 0u);
}

inline uint32_t ole_create(Guest& g, Cpu& c) {
    const uint32_t out = c.arg(6u);
    zero_bytes(g.mem, out, kPointerBytes);
    if (out == 0u) return kHrPointer;
    if (!writable(g.mem, out, kPointerBytes)) return kHrInvalidArg;
    return kHrNotImplemented;
}

// ---- shell32.dll ----

inline uint32_t sh_get_desktop_folder(Guest& g, Cpu& c) {
    const uint32_t out = c.arg(0u);
    zero_bytes(g.mem, out, kPointerBytes);
    return writable(g.mem, out, kPointerBytes) ? kHrNotImplemented : kHrInvalidArg;
}

inline uint32_t sh_get_disk_free_space_ex_w(Guest& g, Cpu& c) {
    const uint32_t dir = c.arg(0u);
    if (dir != 0u) {
        std::u16string text;
        if (!read_wide(g.mem, dir, kMaxWideChars, text)) return fail(g, kErrInvalidParameter, 0u);
    }
    for (unsigned i = 1u; i <= 3u; ++i) {
        const uint32_t out = c.arg(i);
        if (out != 0u && !writable(g.mem, out, 8u)) return fail(g, kErrInvalidParameter, 0u);
    }
    const auto ret = call_route(g, c, "kernel32.dll", "GetDiskFreeSpaceExW", {dir, c.arg(1u), c.arg(2u), c.arg(3u)});
    return ret ? *ret : not_implemented(g, 0u);
}

inline uint32_t shell_execute_ex_w(Guest& g, Cpu& c) {
    const uint32_t info = c.arg(0u);
    if (info == 0u) return fail(g, kErrInvalidParameter, 0u);
    if (!readable(g.mem, info, kPointerBytes)) return fail(g, kErrNoAccess, 0u);
    if (g.mem.r32(info) >= kShellExecInfoBytes && writable(g.mem, info, kShellExecInfoBytes)) {
        g.mem.w32(addr_add(info, kShellExecHInstAppOffset), kErrAccessDenied);
        g.mem.w32(addr_add(info, kShellExecHProcessOffset), 0u);
    }
    return fail(g, kErrAccessDenied, 0u);
}

// ---- shlwapi.dll ----

inline bool is_ascii_alpha(uint8_t ch) {
    return (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z');
}

inline uint32_t path_skip_root_a(Guest& g, Cpu& c) {
    const uint32_t path = c.arg(0u);
    if (path == 0u) return 0u;
    const auto read_byte = [&g, path](uint32_t off, uint8_t& out) -> bool {
        if (uint64_t(path) + off + 1ull > 0x100000000ull) return false;
        const uint32_t at = addr_add(path, off);
        if (!readable(g.mem, at, 1u)) return false;
        out = g.mem.r8(at);
        return true;
    };
    uint8_t c0 = 0u, c1 = 0u, c2 = 0u;
    if (!read_byte(0u, c0) || c0 == 0u) return 0u;
    if (c0 == '\\') {
        if (!read_byte(1u, c1)) return 0u;
        if (c1 != '\\') return addr_add(path, 1u);
        uint32_t i = 2u;
        for (;;) {
            if (i >= kMaxPathChars) return 0u;
            uint8_t ch = 0u;
            if (!read_byte(i, ch) || ch == 0u) return 0u;
            if (ch == '\\') break;
            ++i;
        }
        if (i == 2u) return 0u;
        ++i;
        const uint32_t share_start = i;
        for (;;) {
            if (i >= kMaxPathChars) return 0u;
            uint8_t ch = 0u;
            if (!read_byte(i, ch)) return 0u;
            if (ch == 0u || ch == '\\') {
                if (i == share_start) return 0u;
                return ch == '\\' ? addr_add(path, i + 1u) : addr_add(path, i);
            }
            ++i;
        }
    }
    if (is_ascii_alpha(c0)) {
        if (!read_byte(1u, c1) || c1 != ':') return 0u;
        if (!read_byte(2u, c2)) return 0u;
        return c2 == '\\' ? addr_add(path, 3u) : addr_add(path, 2u);
    }
    return 0u;
}

// ---- urlmon.dll ----

inline uint32_t copy_stg_medium(Guest& g, Cpu& c) {
    const uint32_t src = c.arg(0u), dst = c.arg(1u);
    if (src == 0u || dst == 0u) return kHrPointer;
    if (!readable(g.mem, src, kStgMediumBytes) || !writable(g.mem, dst, kStgMediumBytes)) return kHrInvalidArg;
    const uint32_t tymed = g.mem.r32(src), punk = g.mem.r32(addr_add(src, 8u));
    zero_bytes(g.mem, dst, kStgMediumBytes);
    return (tymed == 0u && punk == 0u) ? kHrOk : kHrNotImplemented;
}

// ---- user32.dll ----

inline uint8_t unicode_to_oem(uint32_t u) {
    if (u < 0x80u) return static_cast<uint8_t>(u);
    for (uint32_t i = 0u; i < 128u; ++i) {
        if (kOem437[i] == u) return static_cast<uint8_t>(0x80u + i);
    }
    if (u >= 0xC0u && u <= 0xFFu) return static_cast<uint8_t>(kLatinFit[u - 0xC0u]);
    switch (u) {
        case 0x20ACu: return 'E';
        case 0x201Au: return ',';
        case 0x201Eu: case 0x201Cu: case 0x201Du: return '"';
        case 0x2026u: return '.';
        case 0x2020u: return '+';
        case 0x2018u: case 0x2019u: return '\'';
        case 0x2013u: case 0x2014u: return '-';
        case 0x0160u: return 'S';
        case 0x0161u: return 's';
        case 0x0152u: return 'O';
        case 0x0153u: return 'o';
        case 0x017Du: return 'Z';
        case 0x017Eu: return 'z';
        case 0x0178u: return 'Y';
        case 0x02C6u: return '^';
        case 0x02DCu: return '~';
        case 0x2122u: return 'T';
        case 0x2039u: return '<';
        case 0x203Au: return '>';
        case 0x2022u: return '.';
        case 0x2030u: return '%';
        default: return '?';
    }
}

inline uint32_t char_to_oem_w(Guest& g, Cpu& c) {
    const uint32_t src = c.arg(0u), dst = c.arg(1u);
    std::u16string text;
    if (!read_wide(g.mem, src, kMaxWideChars, text)) return fail(g, kErrInvalidParameter, kFalse);
    const uint32_t bytes = static_cast<uint32_t>(text.size()) + 1u;
    if (!writable(g.mem, dst, bytes)) return fail(g, kErrInvalidParameter, kFalse);
    std::vector<uint8_t> out;
    out.reserve(bytes);
    for (char16_t unit : text) out.push_back(unicode_to_oem(static_cast<uint32_t>(unit)));
    out.push_back(0u);
    g.mem.write_bytes(dst, out.data(), bytes);
    return kTrue;
}

inline uint32_t def_frame_proc_w(Guest& g, Cpu& c) {
    if (c.arg(1u) != 0u) return not_implemented(g, 0u);
    const auto ret = call_route(g, c, "user32.dll", "DefWindowProcW", {c.arg(0u), c.arg(2u), c.arg(3u), c.arg(4u)});
    return ret ? *ret : not_implemented(g, 0u);
}

inline uint32_t flash_window(Guest& g, Cpu& c) {
    return window_known(g, c.arg(0u)) ? 0u : fail(g, kErrInvalidWindowHandle, 0u);
}

inline uint32_t dde_initialize_w(Guest& g, Cpu& c) {
    const uint32_t pid = c.arg(0u), reserved = c.arg(3u);
    if (reserved != 0u || !writable(g.mem, pid, kPointerBytes)) return kDmlerrInvalidParameter;
    g.mem.w32(pid, 0u);
    return kDmlerrSysError;
}

// ---- winhttp.dll ----

inline uint32_t winhttp_crack_url(Guest& g, Cpu& c) {
    const uint32_t url = c.arg(0u), comps = c.arg(3u);
    if (url == 0u || !readable(g.mem, comps, kUrlComponentsBytes) || g.mem.r32(comps) != kUrlComponentsBytes) {
        return fail(g, kErrInvalidParameter, 0u);
    }
    return not_implemented(g, 0u);
}

inline uint32_t winhttp_set_option(Guest& g, Cpu& c) {
    const uint32_t handle = c.arg(0u), buf = c.arg(2u), len = c.arg(3u);
    if (handle != 0u) return bad_handle(g, 0u);
    if (len != 0u && !readable(g.mem, buf, len)) return fail(g, kErrInvalidParameter, 0u);
    return not_implemented(g, 0u);
}

// ---- winmm.dll ----

inline uint32_t joy_get_threshold(Guest& g, Cpu& c) {
    const uint32_t out = c.arg(1u);
    if (c.arg(0u) >= kMaxJoyId || !writable(g.mem, out, kPointerBytes)) return kJoyErrParms;
    g.mem.w32(out, 0u);
    return kJoyErrUnplugged;
}

inline uint32_t mixer_get_dev_caps_a(Guest& g, Cpu& c) {
    const uint32_t caps = c.arg(1u), size = c.arg(2u);
    if (size == 0u || !writable(g.mem, caps, size)) return kMmsysInvalParam;
    return kMmsysBadDeviceId;
}

inline uint32_t mixer_get_id(Guest& g, Cpu& c) {
    const uint32_t out = c.arg(1u), flags = c.arg(2u);
    if (!writable(g.mem, out, kPointerBytes)) return kMmsysInvalParam;
    g.mem.w32(out, 0u);
    return (flags & kMixerObjectfHandle) != 0u ? kMmsysInvalHandle : kMmsysBadDeviceId;
}

// ---- winspool.drv ----

inline uint32_t open_printer_a(Guest& g, Cpu& c) {
    const uint32_t out = c.arg(1u);
    if (!writable(g.mem, out, kPointerBytes)) return fail(g, kErrInvalidParameter, 0u);
    g.mem.w32(out, 0u);
    return fail(g, kErrInvalidPrinterName, 0u);
}

}  // namespace wave16

// Registers the 105 route names with their verified stdcall slot counts. Names already bound are skipped.
inline void register_wave16_routes(Guest& g) {
    using wave16::bind_route;
    auto layouts = std::make_shared<wave16::LayoutState>();

    const auto unsupported = [&g](uint32_t value) -> std::function<uint32_t(Cpu&)> {
        return [&g, value](Cpu&) -> uint32_t { return wave16::not_implemented(g, value); };
    };
    const auto invalid_handle = [&g](uint32_t value) -> std::function<uint32_t(Cpu&)> {
        return [&g, value](Cpu&) -> uint32_t { return wave16::bad_handle(g, value); };
    };
    const auto dc_unsupported = [&g](uint32_t value) -> std::function<uint32_t(Cpu&)> {
        return [&g, value](Cpu& c) -> uint32_t { return wave16::dc_not_implemented(g, c.arg(0u), value); };
    };
    const auto win_unsupported = [&g](uint32_t value) -> std::function<uint32_t(Cpu&)> {
        return [&g, value](Cpu& c) -> uint32_t { return wave16::window_not_implemented(g, c.arg(0u), value); };
    };
    const auto constant = [](uint32_t value) -> std::function<uint32_t(Cpu&)> {
        return [value](Cpu&) -> uint32_t { return value; };
    };

    // advapi32.dll (3)
    bind_route(g, Conv::Stdcall, "advapi32.dll", "ConvertStringSecurityDescriptorToSecurityDescriptorW", 4u,
               [&g](Cpu& c) -> uint32_t {
                   wave16::zero_bytes(g.mem, c.arg(2u), wave16::kPointerBytes);
                   wave16::zero_bytes(g.mem, c.arg(3u), wave16::kPointerBytes);
                   return wave16::not_implemented(g);
               });
    bind_route(g, Conv::Stdcall, "advapi32.dll", "GetSecurityDescriptorSacl", 4u,
               [&g](Cpu& c) -> uint32_t { return wave16::get_security_descriptor_sacl(g, c); });
    bind_route(g, Conv::Stdcall, "advapi32.dll", "InitializeAcl", 3u,
               [&g](Cpu& c) -> uint32_t { return wave16::initialize_acl(g, c); });

    // comdlg32.dll (4)
    bind_route(g, Conv::Stdcall, "comdlg32.dll", "FindTextW", 1u,
               [&g](Cpu& c) -> uint32_t { return wave16::find_or_replace_text_w(g, c); });
    bind_route(g, Conv::Stdcall, "comdlg32.dll", "GetFileTitleA", 3u,
               [&g](Cpu& c) -> uint32_t { return wave16::get_file_title_a(g, c); });
    bind_route(g, Conv::Stdcall, "comdlg32.dll", "PageSetupDlgW", 1u,
               [&g](Cpu& c) -> uint32_t { return wave16::page_setup_dlg_w(g, c); });
    bind_route(g, Conv::Stdcall, "comdlg32.dll", "ReplaceTextW", 1u,
               [&g](Cpu& c) -> uint32_t { return wave16::find_or_replace_text_w(g, c); });

    // crypt32.dll (11)
    bind_route(g, Conv::Stdcall, "crypt32.dll", "CertAddStoreToCollection", 4u, unsupported(0u));
    bind_route(g, Conv::Stdcall, "crypt32.dll", "CertCompareCertificate", 3u, unsupported(0u));
    bind_route(g, Conv::Stdcall, "crypt32.dll", "CertCreateCertificateContext", 3u, unsupported(0u));
    bind_route(g, Conv::Stdcall, "crypt32.dll", "CertFindRDNAttr", 2u, unsupported(0u));
    bind_route(g, Conv::Stdcall, "crypt32.dll", "CertNameToStrW", 5u, unsupported(0u));
    bind_route(g, Conv::Stdcall, "crypt32.dll", "CertVerifyRevocation", 7u, unsupported(0u));
    bind_route(g, Conv::Stdcall, "crypt32.dll", "CertVerifySubjectCertificateContext", 3u, unsupported(0u));
    bind_route(g, Conv::Stdcall, "crypt32.dll", "CertVerifyTimeValidity", 2u, unsupported(wave16::kFail));
    bind_route(g, Conv::Stdcall, "crypt32.dll", "CryptEncodeObjectEx", 7u, unsupported(0u));
    bind_route(g, Conv::Stdcall, "crypt32.dll", "CryptGetMessageCertificates", 5u, unsupported(0u));
    bind_route(g, Conv::Stdcall, "crypt32.dll", "CryptVerifyMessageSignature", 7u, [&g](Cpu& c) -> uint32_t {
        wave16::zero_bytes(g.mem, c.arg(6u), wave16::kPointerBytes);
        return wave16::not_implemented(g);
    });

    // gdi32.dll (23)
    bind_route(g, Conv::Stdcall, "gdi32.dll", "CopyEnhMetaFileW", 2u, invalid_handle(0u));
    bind_route(g, Conv::Stdcall, "gdi32.dll", "CreateBitmapIndirect", 1u,
               [&g](Cpu& c) -> uint32_t { return wave16::create_bitmap_indirect(g, c); });
    bind_route(g, Conv::Stdcall, "gdi32.dll", "CreatePenIndirect", 1u,
               [&g](Cpu& c) -> uint32_t { return wave16::create_pen_indirect(g, c); });
    bind_route(g, Conv::Stdcall, "gdi32.dll", "CreateRoundRectRgn", 6u, unsupported(0u));
    bind_route(g, Conv::Stdcall, "gdi32.dll", "ExtFloodFill", 5u, dc_unsupported(0u));
    bind_route(g, Conv::Stdcall, "gdi32.dll", "FillPath", 1u, dc_unsupported(0u));
    bind_route(g, Conv::Stdcall, "gdi32.dll", "FillRgn", 3u, invalid_handle(0u));
    bind_route(g, Conv::Stdcall, "gdi32.dll", "FrameRgn", 5u, invalid_handle(0u));
    bind_route(g, Conv::Stdcall, "gdi32.dll", "GetBoundsRect", 3u, dc_unsupported(0u));
    bind_route(g, Conv::Stdcall, "gdi32.dll", "GetDIBColorTable", 4u, dc_unsupported(0u));
    bind_route(g, Conv::Stdcall, "gdi32.dll", "GetICMProfileA", 3u, dc_unsupported(0u));
    bind_route(g, Conv::Stdcall, "gdi32.dll", "GetLayout", 1u,
               [&g, layouts](Cpu& c) -> uint32_t { return wave16::get_layout(g, c, *layouts); });
    bind_route(g, Conv::Stdcall, "gdi32.dll", "GetMetaFileBitsEx", 3u, invalid_handle(0u));
    bind_route(g, Conv::Stdcall, "gdi32.dll", "GetRegionData", 3u, invalid_handle(0u));
    bind_route(g, Conv::Stdcall, "gdi32.dll", "GetTextCharacterExtra", 1u,
               [&g](Cpu& c) -> uint32_t { return wave16::get_text_character_extra(g, c); });
    bind_route(g, Conv::Stdcall, "gdi32.dll", "GetTextExtentPointW", 4u,
               [&g](Cpu& c) -> uint32_t { return wave16::get_text_extent_point_w(g, c); });
    bind_route(g, Conv::Stdcall, "gdi32.dll", "GetWinMetaFileBits", 5u, invalid_handle(0u));
    bind_route(g, Conv::Stdcall, "gdi32.dll", "PtInRegion", 3u, invalid_handle(0u));
    bind_route(g, Conv::Stdcall, "gdi32.dll", "RoundRect", 7u, dc_unsupported(0u));
    bind_route(g, Conv::Stdcall, "gdi32.dll", "SetLayout", 2u,
               [&g, layouts](Cpu& c) -> uint32_t { return wave16::set_layout(g, c, *layouts); });
    bind_route(g, Conv::Stdcall, "gdi32.dll", "SetMetaFileBitsEx", 2u, unsupported(0u));
    bind_route(g, Conv::Stdcall, "gdi32.dll", "SetPixelV", 4u,
               [&g](Cpu& c) -> uint32_t { return wave16::set_pixel_v(g, c); });
    bind_route(g, Conv::Stdcall, "gdi32.dll", "SetWinMetaFileBits", 4u, unsupported(0u));

    // gdiplus.dll (10)
    bind_route(g, Conv::Stdcall, "gdiplus.dll", "GdipBitmapLockBits", 5u, [&g](Cpu& c) -> uint32_t {
        const uint32_t out = c.arg(4u);
        wave16::zero_bytes(g.mem, out, wave16::kBitmapDataBytes);
        if (c.arg(0u) == 0u || !wave16::writable(g.mem, out, wave16::kBitmapDataBytes)) {
            return wave16::kGdipInvalidParameter;
        }
        return wave16::kGdipNotImplemented;
    });
    bind_route(g, Conv::Stdcall, "gdiplus.dll", "GdipBitmapUnlockBits", 2u, [](Cpu& c) -> uint32_t {
        return (c.arg(0u) == 0u || c.arg(1u) == 0u) ? wave16::kGdipInvalidParameter : wave16::kGdipNotImplemented;
    });
    bind_route(g, Conv::Stdcall, "gdiplus.dll", "GdipCreateBitmapFromHBITMAP", 3u, [&g](Cpu& c) -> uint32_t {
        const uint32_t out = c.arg(2u);
        wave16::zero_bytes(g.mem, out, wave16::kPointerBytes);
        if (c.arg(0u) == 0u || !wave16::writable(g.mem, out, wave16::kPointerBytes)) {
            return wave16::kGdipInvalidParameter;
        }
        return wave16::kGdipNotImplemented;
    });
    bind_route(g, Conv::Stdcall, "gdiplus.dll", "GdipCreateBitmapFromStream", 2u, [&g](Cpu& c) -> uint32_t {
        const uint32_t out = c.arg(1u);
        wave16::zero_bytes(g.mem, out, wave16::kPointerBytes);
        if (c.arg(0u) == 0u || !wave16::writable(g.mem, out, wave16::kPointerBytes)) {
            return wave16::kGdipInvalidParameter;
        }
        return wave16::kGdipNotImplemented;
    });
    bind_route(g, Conv::Stdcall, "gdiplus.dll", "GdipCreateFromHDC", 2u, [&g](Cpu& c) -> uint32_t {
        const uint32_t out = c.arg(1u);
        wave16::zero_bytes(g.mem, out, wave16::kPointerBytes);
        if (c.arg(0u) == 0u || !wave16::writable(g.mem, out, wave16::kPointerBytes)) {
            return wave16::kGdipInvalidParameter;
        }
        return wave16::kGdipNotImplemented;
    });
    bind_route(g, Conv::Stdcall, "gdiplus.dll", "GdipDrawImageI", 4u,
               [&g](Cpu& c) -> uint32_t { return wave16::gdip_draw_image_i(g, c); });
    bind_route(g, Conv::Stdcall, "gdiplus.dll", "GdipGetImagePalette", 3u, [&g](Cpu& c) -> uint32_t {
        const int32_t size = static_cast<int32_t>(c.arg(2u));
        if (c.arg(0u) == 0u || size <= 0 || !wave16::writable(g.mem, c.arg(1u), static_cast<uint32_t>(size))) {
            return wave16::kGdipInvalidParameter;
        }
        return wave16::kGdipNotImplemented;
    });
    bind_route(g, Conv::Stdcall, "gdiplus.dll", "GdipGetImagePaletteSize", 2u, [&g](Cpu& c) -> uint32_t {
        const uint32_t out = c.arg(1u);
        wave16::zero_bytes(g.mem, out, wave16::kPointerBytes);
        if (c.arg(0u) == 0u || !wave16::writable(g.mem, out, wave16::kPointerBytes)) {
            return wave16::kGdipInvalidParameter;
        }
        return wave16::kGdipNotImplemented;
    });
    bind_route(g, Conv::Stdcall, "gdiplus.dll", "GdipGetImagePixelFormat", 2u,
               [&g](Cpu& c) -> uint32_t { return wave16::gdip_get_image_pixel_format(g, c); });
    bind_route(g, Conv::Stdcall, "gdiplus.dll", "GdipSetInterpolationMode", 2u, [](Cpu& c) -> uint32_t {
        const int32_t mode = static_cast<int32_t>(c.arg(1u));
        if (c.arg(0u) == 0u || mode < 0 || mode > 7) return wave16::kGdipInvalidParameter;
        return wave16::kGdipNotImplemented;
    });

    // hid.dll (6)
    bind_route(g, Conv::Stdcall, "hid.dll", "HidD_GetAttributes", 2u, invalid_handle(0u));
    bind_route(g, Conv::Stdcall, "hid.dll", "HidD_GetIndexedString", 4u, invalid_handle(0u));
    bind_route(g, Conv::Stdcall, "hid.dll", "HidD_GetManufacturerString", 3u, invalid_handle(0u));
    bind_route(g, Conv::Stdcall, "hid.dll", "HidP_InitializeReportForID", 5u,
               constant(wave16::kHidStatusInvalidPreparsedData));
    bind_route(g, Conv::Stdcall, "hid.dll", "HidP_SetUsageValue", 8u,
               constant(wave16::kHidStatusInvalidPreparsedData));
    bind_route(g, Conv::Stdcall, "hid.dll", "HidP_SetUsageValueArray", 9u,
               constant(wave16::kHidStatusInvalidPreparsedData));

    // kernel32.dll (1): wrap GlobalAddAtomW, GlobalAddAtomA and GlobalDeleteAtom only when binding GlobalGetAtomNameW.
    if (!wave16::bound(g, "kernel32.dll", "GlobalGetAtomNameW")) {
        auto atoms = std::make_shared<wave16::GlobalAtomMirror>();
        if (auto add_a_it = g.reg.map.find({"kernel32.dll", Registry::key_sym("GlobalAddAtomA")});
            add_a_it != g.reg.map.end()) {
            add_a_it->second.fn = [atoms, inner = add_a_it->second.fn](Cpu& c) -> uint32_t {
                const uint32_t atom = inner(c);
                if (atom >= wave16::kStringAtomFirst && atom <= wave16::kStringAtomLast) {
                    atoms->ansi_ids.insert(static_cast<uint16_t>(atom));
                }
                return atom;
            };
        }
        if (auto add_it = g.reg.map.find({"kernel32.dll", Registry::key_sym("GlobalAddAtomW")});
            add_it != g.reg.map.end()) {
            add_it->second.fn = [&g, atoms, inner = add_it->second.fn](Cpu& c) -> uint32_t {
                const uint32_t ptr = c.arg(0u);
                std::u16string name;
                const bool have_name =
                    (ptr & 0xFFFF0000u) != 0u && wave16::read_wide(g.mem, ptr, wave16::kAtomNameChars, name);
                const uint32_t atom = inner(c);
                if (have_name && atom >= wave16::kStringAtomFirst && atom <= wave16::kStringAtomLast) {
                    const uint16_t id = static_cast<uint16_t>(atom);
                    auto entry = atoms->entries.find(id);
                    if (entry != atoms->entries.end()) {
                        ++entry->second.refs;
                    } else {
                        atoms->entries[id] = wave16::GlobalAtomEntry{name, 1u};
                    }
                }
                return atom;
            };
        }
        if (auto del_it = g.reg.map.find({"kernel32.dll", Registry::key_sym("GlobalDeleteAtom")});
            del_it != g.reg.map.end()) {
            del_it->second.fn = [atoms, inner = del_it->second.fn](Cpu& c) -> uint32_t {
                const uint16_t id = static_cast<uint16_t>(c.arg(0u) & 0xFFFFu);
                const uint32_t ret = inner(c);
                if (ret == 0u && id >= wave16::kStringAtomFirst) {
                    const auto entry = atoms->entries.find(id);
                    if (entry != atoms->entries.end() && --entry->second.refs == 0u) {
                        atoms->entries.erase(entry);
                    }
                }
                return ret;
            };
        }
        bind_route(g, Conv::Stdcall, "kernel32.dll", "GlobalGetAtomNameW", 3u,
                   [&g, atoms](Cpu& c) -> uint32_t { return wave16::global_get_atom_name_w(g, c, *atoms); });
    }

    // ole32.dll (7)
    bind_route(g, Conv::Stdcall, "ole32.dll", "CreateBindCtx", 2u,
               [&g](Cpu& c) -> uint32_t { return wave16::create_bind_ctx(g, c); });
    bind_route(g, Conv::Stdcall, "ole32.dll", "IsAccelerator", 4u,
               [&g](Cpu& c) -> uint32_t { return wave16::is_accelerator(g, c); });
    bind_route(g, Conv::Stdcall, "ole32.dll", "OleCreate", 7u,
               [&g](Cpu& c) -> uint32_t { return wave16::ole_create(g, c); });
    bind_route(g, Conv::Stdcall, "ole32.dll", "OleCreateMenuDescriptor", 2u, unsupported(0u));
    bind_route(g, Conv::Stdcall, "ole32.dll", "OleDestroyMenuDescriptor", 1u, [](Cpu& c) -> uint32_t {
        return c.arg(0u) == 0u ? wave16::kHrInvalidArg : wave16::kHrHandle;
    });
    bind_route(g, Conv::Stdcall, "ole32.dll", "OleSetContainedObject", 2u, [](Cpu& c) -> uint32_t {
        return c.arg(0u) == 0u ? wave16::kHrInvalidArg : wave16::kHrNotImplemented;
    });
    bind_route(g, Conv::Stdcall, "ole32.dll", "OleTranslateAccelerator", 3u, [](Cpu& c) -> uint32_t {
        return (c.arg(0u) == 0u || c.arg(1u) == 0u || c.arg(2u) == 0u) ? wave16::kHrInvalidArg
                                                                       : wave16::kHrNotImplemented;
    });

    // secur32.dll (1)
    bind_route(g, Conv::Stdcall, "secur32.dll", "QueryContextAttributesA", 3u,
               constant(wave16::kSecUnsupportedFunction));

    // shell32.dll (5)
    bind_route(g, Conv::Stdcall, "shell32.dll", "SHGetDesktopFolder", 1u,
               [&g](Cpu& c) -> uint32_t { return wave16::sh_get_desktop_folder(g, c); });
    bind_route(g, Conv::Stdcall, "shell32.dll", "SHGetDiskFreeSpaceExW", 4u,
               [&g](Cpu& c) -> uint32_t { return wave16::sh_get_disk_free_space_ex_w(g, c); });
    bind_route(g, Conv::Stdcall, "shell32.dll", "SHGetFileInfoA", 5u, unsupported(0u));
    bind_route(g, Conv::Stdcall, "shell32.dll", "SHGetFileInfoW", 5u, unsupported(0u));
    bind_route(g, Conv::Stdcall, "shell32.dll", "ShellExecuteExW", 1u,
               [&g](Cpu& c) -> uint32_t { return wave16::shell_execute_ex_w(g, c); });

    // shlwapi.dll (1)
    bind_route(g, Conv::Stdcall, "shlwapi.dll", "PathSkipRootA", 1u,
               [&g](Cpu& c) -> uint32_t { return wave16::path_skip_root_a(g, c); });

    // urlmon.dll (1)
    bind_route(g, Conv::Stdcall, "urlmon.dll", "CopyStgMedium", 2u,
               [&g](Cpu& c) -> uint32_t { return wave16::copy_stg_medium(g, c); });

    // user32.dll (22)
    bind_route(g, Conv::Stdcall, "user32.dll", "CharToOemW", 2u,
               [&g](Cpu& c) -> uint32_t { return wave16::char_to_oem_w(g, c); });
    bind_route(g, Conv::Stdcall, "user32.dll", "ChildWindowFromPoint", 3u, win_unsupported(0u));
    bind_route(g, Conv::Stdcall, "user32.dll", "ChildWindowFromPointEx", 4u, win_unsupported(0u));
    bind_route(g, Conv::Stdcall, "user32.dll", "DdeClientTransaction", 8u, [&g](Cpu& c) -> uint32_t {
        wave16::zero_bytes(g.mem, c.arg(7u), wave16::kPointerBytes);
        return 0u;
    });
    bind_route(g, Conv::Stdcall, "user32.dll", "DdeConnect", 4u, constant(0u));
    bind_route(g, Conv::Stdcall, "user32.dll", "DdeCreateDataHandle", 7u, constant(0u));
    bind_route(g, Conv::Stdcall, "user32.dll", "DdeCreateStringHandleA", 3u, constant(0u));
    bind_route(g, Conv::Stdcall, "user32.dll", "DdeCreateStringHandleW", 3u, constant(0u));
    bind_route(g, Conv::Stdcall, "user32.dll", "DdeDisconnect", 1u, constant(0u));
    bind_route(g, Conv::Stdcall, "user32.dll", "DdeFreeDataHandle", 1u, constant(0u));
    bind_route(g, Conv::Stdcall, "user32.dll", "DdeFreeStringHandle", 2u, constant(0u));
    bind_route(g, Conv::Stdcall, "user32.dll", "DdeGetData", 4u, constant(0u));
    bind_route(g, Conv::Stdcall, "user32.dll", "DdeGetLastError", 1u, constant(wave16::kDmlerrDllNotInitialized));
    bind_route(g, Conv::Stdcall, "user32.dll", "DdeInitializeW", 4u,
               [&g](Cpu& c) -> uint32_t { return wave16::dde_initialize_w(g, c); });
    bind_route(g, Conv::Stdcall, "user32.dll", "DdeNameService", 4u, constant(0u));
    bind_route(g, Conv::Stdcall, "user32.dll", "DdePostAdvise", 3u, constant(0u));
    bind_route(g, Conv::Stdcall, "user32.dll", "DdeQueryStringW", 5u, constant(0u));
    bind_route(g, Conv::Stdcall, "user32.dll", "DdeUninitialize", 1u, constant(0u));
    bind_route(g, Conv::Stdcall, "user32.dll", "DefFrameProcW", 5u,
               [&g](Cpu& c) -> uint32_t { return wave16::def_frame_proc_w(g, c); });
    bind_route(g, Conv::Stdcall, "user32.dll", "DragDetect", 3u, win_unsupported(0u));
    bind_route(g, Conv::Stdcall, "user32.dll", "FlashWindow", 2u,
               [&g](Cpu& c) -> uint32_t { return wave16::flash_window(g, c); });
    bind_route(g, Conv::Stdcall, "user32.dll", "SetCaretBlinkTime", 1u, unsupported(0u));

    // winhttp.dll (2)
    bind_route(g, Conv::Stdcall, "winhttp.dll", "WinHttpCrackUrl", 4u,
               [&g](Cpu& c) -> uint32_t { return wave16::winhttp_crack_url(g, c); });
    bind_route(g, Conv::Stdcall, "winhttp.dll", "WinHttpSetOption", 4u,
               [&g](Cpu& c) -> uint32_t { return wave16::winhttp_set_option(g, c); });

    // winmm.dll (6)
    bind_route(g, Conv::Stdcall, "winmm.dll", "joyGetThreshold", 2u,
               [&g](Cpu& c) -> uint32_t { return wave16::joy_get_threshold(g, c); });
    bind_route(g, Conv::Stdcall, "winmm.dll", "joyReleaseCapture", 1u, [](Cpu& c) -> uint32_t {
        return c.arg(0u) >= wave16::kMaxJoyId ? wave16::kJoyErrParms : wave16::kJoyErrUnplugged;
    });
    bind_route(g, Conv::Stdcall, "winmm.dll", "joySetCapture", 4u, [&g](Cpu& c) -> uint32_t {
        return (c.arg(1u) >= wave16::kMaxJoyId || !wave16::window_known(g, c.arg(0u))) ? wave16::kJoyErrParms
                                                                                       : wave16::kJoyErrUnplugged;
    });
    bind_route(g, Conv::Stdcall, "winmm.dll", "joySetThreshold", 2u, [](Cpu& c) -> uint32_t {
        return c.arg(0u) >= wave16::kMaxJoyId ? wave16::kJoyErrParms : wave16::kJoyErrUnplugged;
    });
    bind_route(g, Conv::Stdcall, "winmm.dll", "mixerGetDevCapsA", 3u,
               [&g](Cpu& c) -> uint32_t { return wave16::mixer_get_dev_caps_a(g, c); });
    bind_route(g, Conv::Stdcall, "winmm.dll", "mixerGetID", 3u,
               [&g](Cpu& c) -> uint32_t { return wave16::mixer_get_id(g, c); });

    // winspool.drv (2)
    bind_route(g, Conv::Stdcall, "winspool.drv", "DocumentPropertiesA", 6u, invalid_handle(wave16::kFail));
    bind_route(g, Conv::Stdcall, "winspool.drv", "OpenPrinterA", 3u,
               [&g](Cpu& c) -> uint32_t { return wave16::open_printer_a(g, c); });
}

}  // namespace x86
