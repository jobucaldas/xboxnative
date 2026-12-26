// SPDX-License-Identifier: GPL-3.0-or-later
// Sweep #10 PE32 routes (issue #555): 45 names that Guest::register_all() does not bind. They span advapi32, comctl32, dbghelp,
// gdi32, glu32, imagehlp, imm32, ole32, rasapi32, user32, wininet and x3daudio1_3. register_wave10_routes() skips every name that
// is already bound, so a second call changes nothing.
//
// Calling conventions and stack dword counts come from the Wine headers in /usr/include/wine/windows and the Wine specs. Every
// name is stdcall, except X3DAudioInitialize, which the Wine x3daudio.h declares CDECL with three dwords.
//
// Each route does one of these:
//  - Does the work: RegConnectRegistryA opens the local root key through RegOpenKeyExA, CopyIcon copies through CopyImage,
//    CharUpperA uppercases ASCII letters in place, ReleaseStgMedium frees an HGLOBAL through GlobalFree, GetGuiResources counts
//    the GDI objects the guest tables hold, and X3DAudioInitialize forwards to the x3daudio1_7.dll route.
//  - Returns the fixed answer of this host, as Wine does without a backend: SymGetOptions reports SYMOPT_UNDNAME, ImmGetVirtualKey
//    reports VK_PROCESSKEY (no IME context exists), GetClipboardOwner reports no owner, and RasEnumConnectionsA reports none.
//  - Fails closed with the Win32, HRESULT, GLU or WinINet code for the surface: ERROR_CALL_NOT_IMPLEMENTED where no backend
//    exists, ERROR_INVALID_HANDLE where no handle of that kind can exist here, and the GLU codes for argument checks.
//  - Checks every guest range before use. A range that ends past 4 GiB is refused, so a wrapped pointer fails.
//
// Known limits. SymSetOptions keeps its options in x86_sweep3_routes.h, which this standalone route cannot read, so SymGetOptions
// reports the initial default SYMOPT_UNDNAME (0x2) and does not reflect a later SymSetOptions call.
// GLU has no code for an unsupported call, so a valid mipmap or scale request returns GLU_INVALID_OPERATION and writes nothing.
// No image list, IME context, RAS handle, font resource or window update region is modeled, so those handles are always invalid
// or the call is not implemented. ReleaseStgMedium frees only an HGLOBAL medium with no pUnkForRelease. File and stream media
// are left as they are. GetGuiResources counts guest tables, not the host's own GDI objects.
#pragma once
#include <cstdint>
#include <cstring>
#include <functional>
#include <initializer_list>
#include <optional>
#include <string>
#include <utility>
#include <vector>
#include "x86_guest.h"

namespace x86 {
namespace wave10 {

// Win32, HRESULT, GLU, WinINet and VK codes (winerror.h, ole2.h, winuser.h, wininet.h, GL/glu.h).
constexpr uint32_t kErrInvalidHandle = 6u, kErrNoAccess = 998u, kErrInvalidParameter = 87u;
constexpr uint32_t kErrCallNotImplemented = 120u, kErrInvalidWindowHandle = 1400u, kErrInternetCannotConnect = 12029u;
constexpr uint32_t kHrNotImplemented = 0x80004001u, kHrInvalidArg = 0x80070057u, kHrDragDropInvalidHwnd = 0x80040102u;
constexpr uint32_t kGluInvalidValue = 100901u, kGluInvalidOperation = 100904u;
constexpr uint32_t kVkProcessKey = 0xE5u, kImageIcon = 1u, kKeyAllAccess = 0xF003Fu, kCurrentProcess = 0xFFFFFFFFu;
constexpr uint32_t kGrGdiObjects = 0u, kGrUserObjects = 1u, kTymedHGlobal = 1u;
constexpr uint32_t kStgMediumBytes = 12u, kImageInfoBytes = 32u, kX3DAudioHandleBytes = 20u, kPointBytes = 8u, kRectBytes = 16u;
constexpr uint32_t kMaxPathChars = 260u, kMaxTextChars = 0x8000u, kMaxBlock = 0x10000u, kAtomMax = 0xFFFFu;
constexpr uint32_t kLowerA = 'a', kLowerZ = 'z', kCaseDelta = 32u;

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

// An optional ANSI string: a NULL pointer is the empty string.
inline bool read_optional(Memory& mem, uint32_t p, std::string& out) {
    if (p == 0u) {
        out.clear();
        return true;
    }
    return read_ansi(mem, p, kMaxPathChars, out);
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

// Whether the guest holds this DC: a DC in the guest table or in the host table.
inline bool dc_known(const Guest& g, uint32_t hdc) {
    return hdc != 0u && (g.gdi_dcs.count(hdc) != 0 || g.host.dc_handles.count(hdc) != 0);
}

// A DC route with no state model. A DC this host does not hold is ERROR_INVALID_HANDLE, any other is not implemented.
inline uint32_t no_state(Guest& g, uint32_t hdc, uint32_t value = 0u) {
    return dc_known(g, hdc) ? not_implemented(g, value) : bad_handle(g, value);
}

// A region handle exists only when the GDI table holds it. No route here creates one, so an unknown region is invalid.
inline bool region_known(const Guest& g, uint32_t h) { return h != 0u && g.gdi_objects.count(h) != 0; }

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

// The return code of a route whose result is an error code (registry, RAS). Unbound is ERROR_CALL_NOT_IMPLEMENTED.
inline uint32_t forward_code(Guest& g, Cpu& c, const char* dll, const char* name, std::initializer_list<uint32_t> args) {
    const auto ret = call_route(g, c, dll, name, args);
    return ret ? *ret : kErrCallNotImplemented;
}

// Binds `name` in dll unless it is already bound. A bound name is left as it is.
inline void bind_route(Guest& g, Conv conv, const char* dll, const char* name, unsigned argc, std::function<uint32_t(Cpu&)> fn) {
    if (g.reg.map.count({std::string(dll), Registry::key_sym(name)})) return;
    g.reg.add(dll, name, conv, argc, std::move(fn));
}

// ---- advapi32.dll ----

// No security model. The object name must be readable, the five output pointers are cleared, and the DWORD result is the error code:
// ERROR_INVALID_PARAMETER for a bad name, and ERROR_CALL_NOT_IMPLEMENTED otherwise.
inline uint32_t get_named_security_info_a(Guest& g, Cpu& c) {
    std::string name;
    if (!read_ansi(g.mem, c.arg(0u), kMaxPathChars, name)) return kErrInvalidParameter;
    for (unsigned i = 3u; i <= 7u; ++i) zero_out(g, c.arg(i), 4u);
    return kErrCallNotImplemented;
}

// No account database exists, so no SID maps to a name. The SID must be readable, at least its 8-byte header.
inline uint32_t lookup_account_sid_a(Guest& g, Cpu& c) {
    if (!readable(g.mem, c.arg(1u), 8u)) return fail(g, kErrInvalidParameter);
    return not_implemented(g);
}

// A local connect (NULL or empty machine name) opens hKey again through RegOpenKeyExA with a NULL subkey, which is the root key
// itself. A remote machine is not reachable from here, so the connect is not implemented.
inline uint32_t reg_connect_registry_a(Guest& g, Cpu& c) {
    std::string machine;
    if (!read_optional(g.mem, c.arg(0u), machine)) return kErrInvalidParameter;
    if (!machine.empty()) return kErrCallNotImplemented;
    if (!writable(g.mem, c.arg(2u), 4u)) return kErrInvalidParameter;
    return forward_code(g, c, "advapi32.dll", "RegOpenKeyExA", {c.arg(1u), 0u, 0u, kKeyAllAccess, c.arg(2u)});
}

// ---- comctl32.dll ----

// No image list can be created here (ImageList_Create is not bound), so every list handle is ERROR_INVALID_HANDLE.
inline uint32_t image_list_draw(Guest& g) { return bad_handle(g); }

// The IMAGEINFO is cleared when it is writable, and the list handle is invalid as above.
inline uint32_t image_list_get_image_info(Guest& g, Cpu& c) {
    zero_out(g, c.arg(2u), kImageInfoBytes);
    return bad_handle(g);
}

// ---- dbghelp.dll ----

// SymSetOptions keeps its options in x86_sweep3_routes.h, which this header cannot read. This returns SYMOPT_UNDNAME (0x2), the
// initial dbghelp_options value in Wine's dbghelp.c, which is the default before any SymSetOptions call.
inline uint32_t sym_get_options() { return 0x2u; }

// ---- gdi32.dll ----

// Font resources are not loaded. The memory must be readable, the font count is cleared, and no font handle is minted.
inline uint32_t add_font_mem_resource_ex(Guest& g, Cpu& c) {
    if (!readable(g.mem, c.arg(0u), c.arg(1u))) return fail(g, kErrInvalidParameter);
    zero_out(g, c.arg(3u), 4u);
    return not_implemented(g);
}

// A polygon region needs at least one point, and its points must be readable. No region is modeled, so the call is not implemented.
inline uint32_t create_polygon_rgn(Guest& g, Cpu& c) {
    const uint32_t count = c.arg(1u);
    if (count == 0u || count > kMaxBlock / kPointBytes || !readable(g.mem, c.arg(0u), count * kPointBytes)) {
        return fail(g, kErrInvalidParameter);
    }
    return not_implemented(g);
}

// Both regions must exist. No region can be created here, so this is ERROR_INVALID_HANDLE, and a known pair is not implemented.
inline uint32_t equal_rgn(Guest& g, Cpu& c) {
    if (!region_known(g, c.arg(0u)) || !region_known(g, c.arg(1u))) return bad_handle(g);
    return not_implemented(g);
}

// The region must exist, and the rectangle must be readable. A valid call is not implemented.
inline uint32_t rect_in_region(Guest& g, Cpu& c) {
    if (!region_known(g, c.arg(0u))) return bad_handle(g);
    if (!readable(g.mem, c.arg(1u), kRectBytes)) return fail(g, kErrNoAccess);
    return not_implemented(g);
}

// AddFontMemResourceEx never mints a font handle, so no handle can be removed.
inline uint32_t remove_font_mem_resource_ex(Guest& g) { return bad_handle(g); }

// ---- glu32.dll ----

// GLU answers with a GLU error code, and 0 on success. A size must be at least 1, as a signed GLint.
inline bool glu_size_ok(uint32_t v) { return static_cast<int32_t>(v) >= 1; }

// No mipmap backend exists. The arguments are checked, a bad one is GLU_INVALID_VALUE, and a valid one is GLU_INVALID_OPERATION,
// with no mip level written. The data pointer must be readable (only its first byte is checked, since the size depends on the format).
inline uint32_t glu_build_1d_mipmaps(Guest& g, Cpu& c) {
    if (!glu_size_ok(c.arg(1u)) || !glu_size_ok(c.arg(2u)) || !readable(g.mem, c.arg(5u), 1u)) return kGluInvalidValue;
    return kGluInvalidOperation;
}

// As gluBuild1DMipmaps, with the height as well.
inline uint32_t glu_build_2d_mipmaps(Guest& g, Cpu& c) {
    if (!glu_size_ok(c.arg(1u)) || !glu_size_ok(c.arg(2u)) || !glu_size_ok(c.arg(3u)) || !readable(g.mem, c.arg(6u), 1u)) {
        return kGluInvalidValue;
    }
    return kGluInvalidOperation;
}

// The four sizes must be at least 1, the input must be readable and the output writable. A valid call is not implemented.
inline uint32_t glu_scale_image(Guest& g, Cpu& c) {
    if (!glu_size_ok(c.arg(1u)) || !glu_size_ok(c.arg(2u)) || !glu_size_ok(c.arg(5u)) || !glu_size_ok(c.arg(6u)) ||
        !readable(g.mem, c.arg(4u), 1u) || !writable(g.mem, c.arg(8u), 1u)) {
        return kGluInvalidValue;
    }
    return kGluInvalidOperation;
}

// ---- imagehlp.dll ----

// Images are not loaded. The name must be readable and the path must be too, if given. A valid call is not implemented and returns NULL.
inline uint32_t image_load(Guest& g, Cpu& c) {
    std::string name, path;
    if (!read_ansi(g.mem, c.arg(0u), kMaxPathChars, name) || !read_optional(g.mem, c.arg(1u), path)) {
        return fail(g, kErrInvalidParameter);
    }
    return not_implemented(g);
}

// ImageLoad never returns an image here, so any pointer given to ImageUnload was not issued by this host.
inline uint32_t image_unload(Guest& g) { return fail(g, kErrInvalidParameter); }

// ---- imm32.dll ----

// No IME context exists (ImmGetContext returns NULL), so every input context handle is ERROR_INVALID_HANDLE. The candidate list
// and the composition string calls return 0 for it, as Wine does without composition data.
inline uint32_t imm_no_context(Guest& g) { return bad_handle(g); }

// ImmNotifyIME refuses a NULL context with no error, as Wine does. Any other context is ERROR_INVALID_HANDLE.
inline uint32_t imm_notify_ime(Guest& g, Cpu& c) { return c.arg(0u) == 0u ? fail(g, 0u) : bad_handle(g); }

// No IME is installed, so the file name is empty. The first byte of the caller's buffer is cleared when a length is given.
inline uint32_t imm_get_ime_file_name_a(Guest& g, Cpu& c) {
    if (c.arg(2u) != 0u) zero_out(g, c.arg(1u), 1u);
    return not_implemented(g);
}

// With no IME context attached to the window, ImmGetVirtualKey reports VK_PROCESSKEY, as Wine does.
inline uint32_t imm_get_virtual_key() { return kVkProcessKey; }

// Wine stubs this call, so it fails closed with ERROR_CALL_NOT_IMPLEMENTED and FALSE.
inline uint32_t imm_simulate_hot_key(Guest& g) { return not_implemented(g); }

// ---- ole32.dll ----

// A drop target is required. The window must exist, or the call is DRAGDROP_E_INVALIDHWND. No drop target is registered here,
// so a valid registration is E_NOTIMPL.
inline uint32_t register_drag_drop(Guest& g, Cpu& c) {
    if (c.arg(1u) == 0u) return kHrInvalidArg;
    if (!window_known(g, c.arg(0u))) return kHrDragDropInvalidHwnd;
    return kHrNotImplemented;
}

// A STGMEDIUM is 12 bytes: tymed, a union whose first member at offset 4 is hGlobal, and pUnkForRelease at offset 8. An HGLOBAL
// medium with no pUnkForRelease frees its block through GlobalFree, when the block is live, and then clears tymed to TYMED_NULL so a
// second release of the same medium cannot free a block the heap has since reused. Other media are left as they are.
inline uint32_t release_stg_medium(Guest& g, Cpu& c) {
    const uint32_t medium = c.arg(0u);
    if (!readable(g.mem, medium, kStgMediumBytes)) return 0u;
    const uint32_t tymed = g.mem.r32(medium), hglobal = g.mem.r32(medium + 4u), unk = g.mem.r32(medium + 8u);
    if (tymed == kTymedHGlobal && unk == 0u && hglobal != 0u && g.heap.size_of(hglobal) != 0u) {
        call_route(g, c, "kernel32.dll", "GlobalFree", {hglobal});
        if (writable(g.mem, medium, 4u)) g.mem.w32(medium, 0u);
    }
    return 0u;
}

// ---- rasapi32.dll ----

// The host has no RAS connections, so both outputs are set to 0 as Wine does. Both outputs must be writable.
inline uint32_t ras_enum_connections_a(Guest& g, Cpu& c) {
    if (!writable(g.mem, c.arg(1u), 4u) || !writable(g.mem, c.arg(2u), 4u)) return kErrInvalidParameter;
    g.mem.w32(c.arg(1u), 0u);
    g.mem.w32(c.arg(2u), 0u);
    return 0u;
}

// No RAS connection handle can exist here, so each one is ERROR_INVALID_HANDLE, which is the MSDN error for an unknown handle.
// RAS reports the error through its return value. Wine stubs RasGetConnectStatusA to 0 instead, which this does not copy.
inline uint32_t ras_invalid_handle() { return kErrInvalidHandle; }

// ---- user32.dll ----

// A value with a zero high word is a character, and its low byte is uppercased. Any other value is a string that is uppercased
// in place. Only ASCII letters change, as in the C locale, since no code page is modeled. The string must be readable and writable.
inline uint32_t char_upper_a(Guest& g, Cpu& c) {
    const uint32_t value = c.arg(0u);
    if (value <= kAtomMax) {
        const uint32_t ch = value & 0xFFu;
        return (ch >= kLowerA && ch <= kLowerZ) ? ch - kCaseDelta : ch;
    }
    std::string text;
    if (!read_ansi(g.mem, value, kMaxTextChars, text)) return fail(g, kErrNoAccess);
    const uint32_t need = static_cast<uint32_t>(text.size()) + 1u;
    if (!writable(g.mem, value, need)) return fail(g, kErrNoAccess);
    for (char& ch : text) {
        if (ch >= 'a' && ch <= 'z') ch = static_cast<char>(ch - static_cast<char>(kCaseDelta));
    }
    g.mem.write_bytes(value, text.c_str(), need);
    return value;
}

// CopyIcon is CopyImage for an icon, as Wine implements it. The forward is not bound until CopyImage is.
inline uint32_t copy_icon(Guest& g, Cpu& c) {
    return forward(g, c, "user32.dll", "CopyImage", {c.arg(0u), kImageIcon, 0u, 0u, 0u});
}

// DrawIcon draws into a DC, so the DC route rule applies.
inline uint32_t draw_icon(Guest& g, Cpu& c) { return no_state(g, c.arg(0u)); }

// No clipboard is modeled, so no window owns it. This is the NULL owner Win32 reports.
inline uint32_t get_clipboard_owner() { return 0u; }

// Only the current process exists, so its pseudo-handle is the only one accepted. GR_GDIOBJECTS counts the GDI objects and DCs the
// guest tables hold. GR_USEROBJECTS has no table here, so it is not implemented. Any other flag is ERROR_INVALID_PARAMETER.
inline uint32_t get_gui_resources(Guest& g, Cpu& c) {
    if (c.arg(0u) != kCurrentProcess) return fail(g, kErrInvalidHandle);
    if (c.arg(1u) == kGrGdiObjects) return static_cast<uint32_t>(g.gdi_objects.size() + g.gdi_dcs.size());
    if (c.arg(1u) == kGrUserObjects) return not_implemented(g);
    return fail(g, kErrInvalidParameter);
}

// The window must exist, and no update region is tracked. The region type of an ERROR result is 0.
inline uint32_t get_update_rgn(Guest& g, Cpu& c) {
    if (!window_known(g, c.arg(0u))) return fail(g, kErrInvalidWindowHandle);
    return not_implemented(g);
}

// The window must exist. Validating the update region is not implemented, so a valid window also fails closed.
inline uint32_t validate_rgn(Guest& g, Cpu& c) {
    if (!window_known(g, c.arg(0u))) return fail(g, kErrInvalidWindowHandle);
    return not_implemented(g);
}

// ---- wininet.dll ----

// A nonzero handle can come from InternetOpenA, which this host creates, and the network is not reachable here, so the call reports
// ERROR_INTERNET_CANNOT_CONNECT, as wave 4 does for InternetConnectA. Zero is ERROR_INVALID_HANDLE.
inline uint32_t internet_open_url_a(Guest& g, Cpu& c) {
    return fail(g, c.arg(0u) != 0u ? kErrInternetCannotConnect : kErrInvalidHandle);
}

// ---- x3daudio1_3.dll (cdecl) ----

// The instance block must be writable, and it is 20 bytes. The call forwards to the x3daudio1_7.dll route, which takes the same three
// dwords. Unbound, it is E_NOTIMPL.
inline uint32_t x3daudio_initialize_1_3(Guest& g, Cpu& c) {
    if (!writable(g.mem, c.arg(2u), kX3DAudioHandleBytes)) return kHrInvalidArg;
    const auto ret = call_route(g, c, "x3daudio1_7.dll", "X3DAudioInitialize", {c.arg(0u), c.arg(1u), c.arg(2u)});
    return ret ? *ret : kHrNotImplemented;
}

}  // namespace wave10

// Registers the 45 route names with their slot counts and calling conventions. Names that are already bound are skipped.
inline void register_wave10_routes(Guest& g) {
    using wave10::bind_route;
    // advapi32.dll (3)
    bind_route(g, Conv::Stdcall, "advapi32.dll", "GetNamedSecurityInfoA", 8u, [&g](Cpu& c) -> uint32_t { return wave10::get_named_security_info_a(g, c); });
    bind_route(g, Conv::Stdcall, "advapi32.dll", "LookupAccountSidA", 7u, [&g](Cpu& c) -> uint32_t { return wave10::lookup_account_sid_a(g, c); });
    bind_route(g, Conv::Stdcall, "advapi32.dll", "RegConnectRegistryA", 3u, [&g](Cpu& c) -> uint32_t { return wave10::reg_connect_registry_a(g, c); });
    // comctl32.dll (2)
    bind_route(g, Conv::Stdcall, "comctl32.dll", "ImageList_Draw", 6u, [&g](Cpu&) -> uint32_t { return wave10::image_list_draw(g); });
    bind_route(g, Conv::Stdcall, "comctl32.dll", "ImageList_GetImageInfo", 3u, [&g](Cpu& c) -> uint32_t { return wave10::image_list_get_image_info(g, c); });
    // dbghelp.dll (1)
    bind_route(g, Conv::Stdcall, "dbghelp.dll", "SymGetOptions", 0u, [](Cpu&) -> uint32_t { return wave10::sym_get_options(); });
    // gdi32.dll (12)
    bind_route(g, Conv::Stdcall, "gdi32.dll", "AddFontMemResourceEx", 4u, [&g](Cpu& c) -> uint32_t { return wave10::add_font_mem_resource_ex(g, c); });
    bind_route(g, Conv::Stdcall, "gdi32.dll", "Arc", 9u, [&g](Cpu& c) -> uint32_t { return wave10::no_state(g, c.arg(0u)); });
    bind_route(g, Conv::Stdcall, "gdi32.dll", "CreatePolygonRgn", 3u, [&g](Cpu& c) -> uint32_t { return wave10::create_polygon_rgn(g, c); });
    bind_route(g, Conv::Stdcall, "gdi32.dll", "EnumFontFamiliesA", 4u, [&g](Cpu& c) -> uint32_t { return wave10::no_state(g, c.arg(0u)); });
    bind_route(g, Conv::Stdcall, "gdi32.dll", "EqualRgn", 2u, [&g](Cpu& c) -> uint32_t { return wave10::equal_rgn(g, c); });
    bind_route(g, Conv::Stdcall, "gdi32.dll", "GetCharABCWidthsW", 4u, [&g](Cpu& c) -> uint32_t { return wave10::no_state(g, c.arg(0u)); });
    bind_route(g, Conv::Stdcall, "gdi32.dll", "Pie", 9u, [&g](Cpu& c) -> uint32_t { return wave10::no_state(g, c.arg(0u)); });
    bind_route(g, Conv::Stdcall, "gdi32.dll", "PolyPolygon", 4u, [&g](Cpu& c) -> uint32_t { return wave10::no_state(g, c.arg(0u)); });
    bind_route(g, Conv::Stdcall, "gdi32.dll", "Polyline", 3u, [&g](Cpu& c) -> uint32_t { return wave10::no_state(g, c.arg(0u)); });
    bind_route(g, Conv::Stdcall, "gdi32.dll", "RectInRegion", 2u, [&g](Cpu& c) -> uint32_t { return wave10::rect_in_region(g, c); });
    bind_route(g, Conv::Stdcall, "gdi32.dll", "RemoveFontMemResourceEx", 1u, [&g](Cpu&) -> uint32_t { return wave10::remove_font_mem_resource_ex(g); });
    bind_route(g, Conv::Stdcall, "gdi32.dll", "UpdateColors", 1u, [&g](Cpu& c) -> uint32_t { return wave10::no_state(g, c.arg(0u)); });
    // glu32.dll (3)
    bind_route(g, Conv::Stdcall, "glu32.dll", "gluBuild1DMipmaps", 6u, [&g](Cpu& c) -> uint32_t { return wave10::glu_build_1d_mipmaps(g, c); });
    bind_route(g, Conv::Stdcall, "glu32.dll", "gluBuild2DMipmaps", 7u, [&g](Cpu& c) -> uint32_t { return wave10::glu_build_2d_mipmaps(g, c); });
    bind_route(g, Conv::Stdcall, "glu32.dll", "gluScaleImage", 9u, [&g](Cpu& c) -> uint32_t { return wave10::glu_scale_image(g, c); });
    // imagehlp.dll (2)
    bind_route(g, Conv::Stdcall, "imagehlp.dll", "ImageLoad", 2u, [&g](Cpu& c) -> uint32_t { return wave10::image_load(g, c); });
    bind_route(g, Conv::Stdcall, "imagehlp.dll", "ImageUnload", 1u, [&g](Cpu&) -> uint32_t { return wave10::image_unload(g); });
    // imm32.dll (8)
    bind_route(g, Conv::Stdcall, "imm32.dll", "ImmGetCandidateListA", 4u, [&g](Cpu&) -> uint32_t { return wave10::imm_no_context(g); });
    bind_route(g, Conv::Stdcall, "imm32.dll", "ImmGetCandidateListW", 4u, [&g](Cpu&) -> uint32_t { return wave10::imm_no_context(g); });
    bind_route(g, Conv::Stdcall, "imm32.dll", "ImmGetCompositionStringA", 4u, [&g](Cpu&) -> uint32_t { return wave10::imm_no_context(g); });
    bind_route(g, Conv::Stdcall, "imm32.dll", "ImmGetCompositionStringW", 4u, [&g](Cpu&) -> uint32_t { return wave10::imm_no_context(g); });
    bind_route(g, Conv::Stdcall, "imm32.dll", "ImmGetIMEFileNameA", 3u, [&g](Cpu& c) -> uint32_t { return wave10::imm_get_ime_file_name_a(g, c); });
    bind_route(g, Conv::Stdcall, "imm32.dll", "ImmGetVirtualKey", 1u, [](Cpu&) -> uint32_t { return wave10::imm_get_virtual_key(); });
    bind_route(g, Conv::Stdcall, "imm32.dll", "ImmNotifyIME", 4u, [&g](Cpu& c) -> uint32_t { return wave10::imm_notify_ime(g, c); });
    bind_route(g, Conv::Stdcall, "imm32.dll", "ImmSimulateHotKey", 2u, [&g](Cpu&) -> uint32_t { return wave10::imm_simulate_hot_key(g); });
    // ole32.dll (2)
    bind_route(g, Conv::Stdcall, "ole32.dll", "RegisterDragDrop", 2u, [&g](Cpu& c) -> uint32_t { return wave10::register_drag_drop(g, c); });
    bind_route(g, Conv::Stdcall, "ole32.dll", "ReleaseStgMedium", 1u, [&g](Cpu& c) -> uint32_t { return wave10::release_stg_medium(g, c); });
    // rasapi32.dll (3)
    bind_route(g, Conv::Stdcall, "rasapi32.dll", "RasEnumConnectionsA", 3u, [&g](Cpu& c) -> uint32_t { return wave10::ras_enum_connections_a(g, c); });
    bind_route(g, Conv::Stdcall, "rasapi32.dll", "RasGetConnectStatusA", 2u, [](Cpu&) -> uint32_t { return wave10::ras_invalid_handle(); });
    bind_route(g, Conv::Stdcall, "rasapi32.dll", "RasGetProjectionInfoA", 4u, [](Cpu&) -> uint32_t { return wave10::ras_invalid_handle(); });
    // user32.dll (7)
    bind_route(g, Conv::Stdcall, "user32.dll", "CharUpperA", 1u, [&g](Cpu& c) -> uint32_t { return wave10::char_upper_a(g, c); });
    bind_route(g, Conv::Stdcall, "user32.dll", "CopyIcon", 1u, [&g](Cpu& c) -> uint32_t { return wave10::copy_icon(g, c); });
    bind_route(g, Conv::Stdcall, "user32.dll", "DrawIcon", 4u, [&g](Cpu& c) -> uint32_t { return wave10::draw_icon(g, c); });
    bind_route(g, Conv::Stdcall, "user32.dll", "GetClipboardOwner", 0u, [](Cpu&) -> uint32_t { return wave10::get_clipboard_owner(); });
    bind_route(g, Conv::Stdcall, "user32.dll", "GetGuiResources", 2u, [&g](Cpu& c) -> uint32_t { return wave10::get_gui_resources(g, c); });
    bind_route(g, Conv::Stdcall, "user32.dll", "GetUpdateRgn", 3u, [&g](Cpu& c) -> uint32_t { return wave10::get_update_rgn(g, c); });
    bind_route(g, Conv::Stdcall, "user32.dll", "ValidateRgn", 2u, [&g](Cpu& c) -> uint32_t { return wave10::validate_rgn(g, c); });
    // wininet.dll (1)
    bind_route(g, Conv::Stdcall, "wininet.dll", "InternetOpenUrlA", 6u, [&g](Cpu& c) -> uint32_t { return wave10::internet_open_url_a(g, c); });
    // x3daudio1_3.dll (1, cdecl)
    bind_route(g, Conv::Cdecl, "x3daudio1_3.dll", "X3DAudioInitialize", 3u, [&g](Cpu& c) -> uint32_t { return wave10::x3daudio_initialize_1_3(g, c); });
}

}  // namespace x86
