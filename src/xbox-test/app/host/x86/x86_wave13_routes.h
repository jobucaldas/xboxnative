// SPDX-License-Identifier: GPL-3.0-or-later
// PE32 routes (issue #570): 56 names in 16 DLLs that Guest::register_all() does not bind, and one ordinal that maps to a
// route already bound by name. They span advapi32, comctl32, dbghelp, gdi32, gdiplus, hid, imagehlp, imm32, kernel32, ole32,
// oleaut32, powrprof, shell32, shlwapi, user32 and x3daudio1_4. register_wave13_routes() skips every name that is already bound, so
// a second call changes nothing.
//
// Calling conventions and dword counts come from the Wine 11.23 headers and export tables. Every name is stdcall, except the
// x3daudio1_4 names, which are cdecl. A DWORD64 or ULONG64 argument is two dwords. A 64-bit result is returned in EDX:EAX, so EDX
// is cleared. The ordinals follow the same tables: OleLoadPicture is oleaut32 ordinal 418, and wsock32 ordinal 113 is
// WSACancelBlockingCall, which the wave 6 routes bind by name.
//
// Each route does one of these:
//  - Does the work: ImageList_Create, ImageList_Destroy and ImageList_ReplaceIcon keep a per-Guest table of image counts.
//    CreateBrushIndirect adds a brush to the GDI object table, with the handle serial the DCs use. SetDCBrushColor keeps a colour
//    per DC, starting at white. SetCriticalSectionSpinCount reads and writes the SpinCount field at offset 20, which is where the
//    guest's own critical section code keeps it. The icon lookups read a GRPICONDIR. PathCanonicalizeA, GetTabbedTextExtentW,
//    CharPrevA and SHAppBarMessage work on guest values. MakeSureDirectoryPathExists creates each directory through the file
//    host, behind the destructive file guard.
//  - Forwards to a route that is bound: CreateICW to CreateDCW, and the x3daudio1_4 names to x3daudio1_7.
//  - Answers from fixed host state: no module is loaded into the symbol engine, no HID device is open, no picture, moniker or
//    error object exists, there is no IME, and the active power scheme is always 0.
//  - Fails closed with the Win32, HRESULT, GDI+ or NTSTATUS code for the surface: ERROR_CALL_NOT_IMPLEMENTED where no backend
//    exists, ERROR_INVALID_HANDLE where no handle of that kind can exist here, and ERROR_INVALID_PARAMETER for bad arguments.
//  - Checks every guest range before use. A range that ends past 4 GiB is refused.
//
// Where this header differs from Wine 11.23 (checked on Wine 11.23 unless noted):
//  - CheckTokenMembership: a NULL SID is ERROR_INVALID_PARAMETER and FALSE here. Wine returns TRUE.
//  - SetEntriesInAclW: a NULL output is ERROR_INVALID_PARAMETER here, and a valid call is ERROR_CALL_NOT_IMPLEMENTED. Wine returns 0
//    for both.
//  - ImageList_Destroy: a NULL handle is FALSE here, as Wine returns it.
//  - GetGeoInfoA: an unknown type is ERROR_INVALID_FLAGS, as Wine returns it. Other types and other GEOIDs are not implemented.
//  - GdipGetImageEncodersSize: no encoders are reported here. Wine reports five encoders in 520 bytes.
//  - CreateClassMoniker and CreateErrorInfo: E_NOTIMPL here. Wine returns S_OK with an object.
//  - GetRunningObjectTable: a nonzero reserved value is E_UNEXPECTED, as Wine returns it. This
//    header also clears *pprot, which Wine leaves as it was.
//  - ReadPwrScheme and SetActivePwrScheme: TRUE here for scheme 0. Wine's stubs return FALSE with ERROR_FILE_NOT_FOUND.
//  - SetProcessWorkingSetSize: an unknown process handle is ERROR_INVALID_HANDLE and FALSE here. Wine returns TRUE.
//  - SetMenuDefaultItem: ERROR_INVALID_MENU_HANDLE here. Wine returns FALSE with no error.
//  - GetTabbedTextExtentW: text is measured in 8 by 16 cells, since no font is held here. Wine measures with the DC's font.
//  - SymEnumTypes, SymGetModuleBase64, SymGetModuleInfo64, SymGetSymFromAddr64, SymFunctionTableAccess64 and SymGetTypeInfo:
//    ERROR_MOD_NOT_FOUND, which is what Wine returns for an address with no module.
//  - MaskBlt: an unknown source DC is ERROR_INVALID_HANDLE and FALSE here. Wine 11.23 checks only the destination and returns TRUE.
//  - OleLoadPicture: a NULL output is E_POINTER here. Wine returns E_NOINTERFACE and does not write the output.
//    A valid picture request is not implemented here, and it was not checked against Wine.
//
// Known limits, each also stated at its route: no mask, image, font, icon, menu, picture, moniker, IME, HID device, security token,
// symbol module or UNC share exists. Directories are created only through the file host, one at a time, and a UNC root is not
// modeled.
#pragma once
#include <cstdint>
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
namespace wave13 {

// Win32, HRESULT, GDI+, NTSTATUS and menu codes (winerror.h, winnls.h, ole2.h, gdiplustypes.h, hidpi.h, winuser.h).
constexpr uint32_t kErrAccessDenied = 5u, kErrFileNotFound = 2u, kErrPathNotFound = 3u, kErrInvalidHandle = 6u, kErrInvalidParameter = 87u;
constexpr uint32_t kErrInsufficientBuffer = 122u, kErrInvalidName = 123u, kErrCallNotImplemented = 120u, kErrModNotFound = 126u;
constexpr uint32_t kErrAlreadyExists = 183u, kErrInvalidFlags = 1004u, kErrInvalidMenuHandle = 1401u, kErrMenuItemNotFound = 1456u;
constexpr uint32_t kHrOk = 0u, kHrFalse = 1u, kHrNotImplemented = 0x80004001u, kHrPointer = 0x80004003u;
constexpr uint32_t kHrInvalidArg = 0x80070057u, kHrUnexpected = 0x8000FFFFu;
constexpr uint32_t kGdipOk = 0u, kGdipInvalidParameter = 2u, kGdipNotImplemented = 6u;
constexpr uint32_t kHidStatusInvalidPreparsedData = 0xC0110001u;

// Fixed values: the -1 failure value, struct sizes, flags and the answers of this host.
constexpr uint32_t kFail = 0xFFFFFFFFu;  // -1: an ImageList_ReplaceIcon failure
constexpr uint32_t kMaxPathChars = 260u, kMaxTextChars = 0x8000u, kMaxTabStops = 0x1000u, kMaxImageLists = 0x10000u;
constexpr uint32_t kCurrentProcess = 0xFFFFFFFFu, kImageListBase = 0x7B000000u, kGdiHandleBase = 0x72000000u;
constexpr uint32_t kDefaultDcBrushColor = 0x00FFFFFFu, kClrInvalid = 0xFFFFFFFFu, kLogBrushBytes = 12u, kBsHollow = 1u;
constexpr uint32_t kCriticalSectionBytes = 24u, kSpinCountOffset = 20u, kPowerPolicyBytes = 144u, kGlobalPowerPolicyBytes = 192u;
constexpr uint32_t kDefaultScheme = 0u, kAppBarDataBytes = 36u, kAbmGetState = 4u, kAbmGetTaskbarPos = 5u, kAbeBottom = 3u;
constexpr uint32_t kGeoidUs = 244u, kGeoNation = 1u, kGeoIso2 = 4u, kGeoIso3 = 5u, kGeoTypeLast = 16u;
constexpr uint32_t kIconDirBytes = 6u, kIconEntryBytes = 14u, kIconDefaultSize = 32u, kLrMonochrome = 1u;
constexpr uint32_t kSidHeaderBytes = 8u, kX3DAudioHandleBytes = 20u, kCellHeight = 16u;
constexpr int32_t kTaskbarPixels = 40, kScreenWidth = 1280, kScreenHeight = 720;
constexpr int64_t kCellPixels = 8, kTabPixels = 64;

// ---- helpers, the same contracts as the wave 11 and wave 12 helpers, so this header does not depend on them ----

// Guest pointers are checked before use. A range that ends past 4 GiB is refused.
inline bool readable(const Memory& mem, uint32_t addr, uint32_t size) {
    return addr != 0 && size != 0 && uint64_t(addr) + size <= 0x100000000ull && mem.range_accessible(addr, size, PROT_R);
}
inline bool writable(const Memory& mem, uint32_t addr, uint32_t size) {
    return addr != 0 && size != 0 && uint64_t(addr) + size <= 0x100000000ull && mem.range_accessible(addr, size, PROT_W);
}
// The address `off` bytes past `base`, for a range the caller has already checked, so it cannot wrap.
inline uint32_t addr_add(uint32_t base, uint64_t off) { return static_cast<uint32_t>(uint64_t(base) + off); }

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

// ---- advapi32.dll ----

// The SID is read for its 8-byte header and the membership output is written. A NULL or unreadable SID, or an unwritable output, is
// ERROR_INVALID_PARAMETER and FALSE. No token is modeled, so the membership is cleared and the result is TRUE.
inline uint32_t check_token_membership(Guest& g, Cpu& c) {
    const uint32_t sid = c.arg(1u), member = c.arg(2u);
    if (!readable(g.mem, sid, kSidHeaderBytes) || !writable(g.mem, member, 4u)) return fail(g, kErrInvalidParameter);
    g.mem.w32(member, 0u);
    return 1u;
}

// The output ACL is cleared when it is writable. A NULL or unwritable output is ERROR_INVALID_PARAMETER, returned as the code. A
// valid call is ERROR_CALL_NOT_IMPLEMENTED, since no ACL is built here.
inline uint32_t set_entries_in_acl_w(Guest& g, Cpu& c) {
    const uint32_t new_acl = c.arg(3u);
    if (!writable(g.mem, new_acl, 4u)) return kErrInvalidParameter;
    g.mem.w32(new_acl, 0u);
    return kErrCallNotImplemented;
}

// ---- comctl32.dll ----

// The image lists are a per-Guest table from handle to image count. Each handle comes from a serial, so a destroyed handle is not
// reused.
struct ImageListTable {
    std::map<uint32_t, uint32_t> counts;
    uint32_t serial = 0u;
};

// A list needs a positive size, and the table has a fixed capacity. Either limit is ERROR_INVALID_PARAMETER and a NULL result.
inline uint32_t image_list_create(Guest& g, Cpu& c, ImageListTable& table) {
    const int32_t cx = static_cast<int32_t>(c.arg(0u)), cy = static_cast<int32_t>(c.arg(1u));
    if (cx <= 0 || cy <= 0 || table.counts.size() >= kMaxImageLists) return fail(g, kErrInvalidParameter);
    const uint32_t himl = kImageListBase + (++table.serial);
    table.counts[himl] = 0u;
    return fail(g, 0u, himl);
}

// A list this host created is removed and TRUE is returned. A NULL or unknown handle is FALSE, as Wine returns it.
inline uint32_t image_list_destroy(Cpu& c, ImageListTable& table) {
    return table.counts.erase(c.arg(0u)) != 0u ? 1u : 0u;
}

// The image goes at index i, or at the end when i is -1, and the index is returned. Any other index outside the list, and an
// unknown handle, is -1.
inline uint32_t image_list_replace_icon(Cpu& c, ImageListTable& table) {
    const auto found = table.counts.find(c.arg(0u));
    if (found == table.counts.end()) return kFail;
    const int32_t slot = static_cast<int32_t>(c.arg(1u));
    if (slot == -1) {
        if (found->second >= kMaxImageLists) return kFail;
        return found->second++;
    }
    if (slot < 0 || static_cast<uint32_t>(slot) >= found->second) return kFail;
    return static_cast<uint32_t>(slot);
}

// ---- dbghelp.dll ----

// No module is loaded into the symbol engine, so every module, symbol and type lookup is ERROR_MOD_NOT_FOUND, as Wine reports it.
inline uint32_t no_module(Guest& g, uint32_t value = 0u) { return fail(g, kErrModNotFound, value); }

// The 64-bit result is zero in EDX:EAX. The lookup is ERROR_MOD_NOT_FOUND, as in no_module.
inline uint32_t sym_get_module_base64(Guest& g, Cpu& c) {
    c.reg[EDX] = 0u;
    return no_module(g);
}

// With no image and no module name, the load is ERROR_INVALID_NAME, as Wine reports it. Any other load is not implemented. The
// 64-bit result is zero in EDX:EAX.
inline uint32_t sym_load_module64(Guest& g, Cpu& c) {
    c.reg[EDX] = 0u;
    if (c.arg(2u) == 0u && c.arg(3u) == 0u) return fail(g, kErrInvalidName);
    return not_implemented(g);
}

// The stack walk needs a process with memory and modules, so it is not implemented and returns FALSE.
inline uint32_t stack_walk64(Guest& g) { return not_implemented(g); }

// ---- gdi32.dll ----

// LOGBRUSH is 12 bytes: the style, the colour and the hatch. A solid or hollow brush is a GDI brush object with the colour, and its
// handle comes from the serial the DCs use, so the two ranges do not overlap. Hatched and pattern brushes are not implemented. A
// NULL or unreadable structure is ERROR_INVALID_PARAMETER.
inline uint32_t create_brush_indirect(Guest& g, Cpu& c) {
    const uint32_t logbrush = c.arg(0u);
    if (!readable(g.mem, logbrush, kLogBrushBytes)) return fail(g, kErrInvalidParameter);
    const uint32_t style = g.mem.r32(logbrush), color = g.mem.r32(addr_add(logbrush, 4u));
    if (style > kBsHollow) return not_implemented(g);
    const uint32_t brush = kGdiHandleBase + (++g.gdi_serial);
    g.gdi_objects[brush] = Guest::GdiObject{2u, 0u, 0u, 0u, 0u, color};
    return fail(g, 0u, brush);
}

// An information context is a display DC here, which CreateDCW makes. The call forwards with the same four dwords. Unbound, it is
// ERROR_CALL_NOT_IMPLEMENTED and a NULL handle.
inline uint32_t create_icw(Guest& g, Cpu& c) {
    return forward(g, c, "gdi32.dll", "CreateDCW", {c.arg(0u), c.arg(1u), c.arg(2u), c.arg(3u)});
}

// No font resource is registered, so the call is not implemented and returns FALSE.
inline uint32_t create_scalable_font_resource_w(Guest& g) { return not_implemented(g); }

// The destination and the source DCs must both be known, as SetDCBrushColor requires. A NULL or unknown DC is ERROR_INVALID_HANDLE and
// FALSE. No mask is read and no pixel is copied, so a valid pair is TRUE.
inline uint32_t mask_blt(Guest& g, Cpu& c) {
    if (!dc_known(g, c.arg(0u)) || !dc_known(g, c.arg(5u))) return bad_handle(g);
    return 1u;
}

// A NULL or empty name is ERROR_PATH_NOT_FOUND, and an unreadable name is ERROR_INVALID_PARAMETER, as Wine returns them. No font can be
// loaded here, since AddFontResourceW is ERROR_NOT_SUPPORTED, so every other name is absent: FALSE with ERROR_FILE_NOT_FOUND.
inline uint32_t remove_font_resource_ex_a(Guest& g, Cpu& c) {
    std::string path;
    if (c.arg(0u) == 0u) return fail(g, kErrPathNotFound);
    if (!read_ansi(g.mem, c.arg(0u), kMaxPathChars, path)) return fail(g, kErrInvalidParameter);
    if (path.empty()) return fail(g, kErrPathNotFound);
    return fail(g, kErrFileNotFound);
}

// The DC's brush colour is kept per Guest, starting at white. The previous colour is returned. An unknown DC, including NULL, is
// CLR_INVALID with ERROR_INVALID_HANDLE.
inline uint32_t set_dc_brush_color(Guest& g, Cpu& c, std::map<uint32_t, uint32_t>& colors) {
    const uint32_t hdc = c.arg(0u), color = c.arg(1u);
    if (!dc_known(g, hdc)) return fail(g, kErrInvalidHandle, kClrInvalid);
    const auto found = colors.find(hdc);
    const uint32_t previous = found == colors.end() ? kDefaultDcBrushColor : found->second;
    colors[hdc] = color;
    return previous;
}

// ---- gdiplus.dll ----

// Both outputs must be writable, or the call is GDI+ InvalidParameter. A valid call writes zero encoders and a zero size.
inline uint32_t gdip_get_image_encoders_size(Guest& g, Cpu& c) {
    const uint32_t count = c.arg(0u), size = c.arg(1u);
    if (!writable(g.mem, count, 4u) || !writable(g.mem, size, 4u)) return kGdipInvalidParameter;
    g.mem.w32(count, 0u);
    g.mem.w32(size, 0u);
    return kGdipOk;
}

// There are no encoders, so a request for none and no buffer is Ok. Any other request is GDI+ InvalidParameter, since no encoder
// can be copied out.
inline uint32_t gdip_get_image_encoders(Cpu& c) {
    return (c.arg(0u) == 0u && c.arg(1u) == 0u) ? kGdipOk : kGdipInvalidParameter;
}

// A NULL image or file name is GDI+ InvalidParameter. A valid call is not implemented, since no encoder exists.
inline uint32_t gdip_save_image_to_file(Cpu& c) {
    return (c.arg(0u) == 0u || c.arg(1u) == 0u) ? kGdipInvalidParameter : kGdipNotImplemented;
}

// ---- hid.dll ----

// No HID device is ever opened, so the free call succeeds for any data.
inline uint32_t hidd_free_preparsed_data() { return 1u; }

// No device handle is valid, so the preparsed data pointer is cleared when it is writable, and the result is FALSE with
// ERROR_INVALID_HANDLE.
inline uint32_t hidd_get_preparsed_data(Guest& g, Cpu& c) {
    const uint32_t preparsed = c.arg(1u);
    if (writable(g.mem, preparsed, 4u)) g.mem.w32(preparsed, 0u);
    return bad_handle(g);
}

// No device handle is valid, so the product string is FALSE with ERROR_INVALID_HANDLE.
inline uint32_t hidd_get_product_string(Guest& g) { return bad_handle(g); }

// No preparsed data is ever issued, so every HidP call that reads it is HIDP_STATUS_INVALID_PREPARSED_DATA.
inline uint32_t hidp_invalid_preparsed_data() { return kHidStatusInvalidPreparsedData; }

// No preparsed data exists, so the data list length is zero.
inline uint32_t hidp_max_data_list_length() { return 0u; }

// ---- imagehlp.dll ----

// A prefix is a directory to create when it is not empty, does not end at a drive colon or a backslash, and is not a bare UNC server
// name, which is two backslashes with no other.
inline bool is_creatable_prefix(const std::string& dir) {
    if (dir.empty() || dir.back() == ':' || dir.back() == '\\') return false;
    if (dir.size() > 2u && dir[0] == '\\' && dir[1] == '\\' && dir.find('\\', 2u) == std::string::npos) return false;
    return true;
}

// Creates one directory the way SHCreateDirectoryExA does. The destructive file guard sees the directory first, and a missing guard
// or a denial is ERROR_ACCESS_DENIED, so nothing is created without it. A directory that already exists is success.
inline bool create_directory_guarded(Guest& g, const std::string& dir) {
    std::u16string wide;
    wide.reserve(dir.size());
    for (char ch : dir) wide.push_back(static_cast<char16_t>(static_cast<unsigned char>(ch)));
    if (!g.host.destructive_file_guard || !g.host.destructive_file_guard("MakeSureDirectoryPathExists", wide)) {
        g.set_last_error(kErrAccessDenied);
        return false;
    }
    if (!g.host.file_call) {
        g.set_last_error(kErrCallNotImplemented);
        return false;
    }
    Host::FileCall q{Host::FileCall::Kind::AttributesA};
    q.operation = Host::FileCall::Operation::CreateDirectoryA;
    q.path_a = dir;
    g.host.file_call(q);
    if (q.succeeded || q.error == kErrAlreadyExists) return true;
    g.set_last_error(q.error != 0u ? q.error : kErrCallNotImplemented);
    return false;
}

// Defined with the shlwapi routes below.
inline std::u16string canonicalize_path(const std::u16string& s);

// Whether a component is "..". A canonical path keeps one only when it is relative and climbs above its start.
inline bool has_parent_component(const std::u16string& s) {
    size_t start = 0u;
    for (size_t i = 0u; i <= s.size(); ++i) {
        if (i == s.size() || s[i] == u'\\') {
            if (s.compare(start, i - start, u"..") == 0) return true;
            start = i + 1u;
        }
    }
    return false;
}

// The path is read first and canonicalized, so the guard and the file host see only the resolved path. A NULL, unreadable or empty path
// is ERROR_INVALID_PARAMETER, and so is a canonical path of MAX_PATH characters or more. A relative path that still climbs above its
// start is ERROR_ACCESS_DENIED. Each directory before a backslash is created in turn, so a trailing backslash creates the last directory
// too. The name after the final backslash is a file, so it is not created. The first refused directory is FALSE.
inline uint32_t make_sure_directory_path_exists(Guest& g, Cpu& c) {
    std::string raw;
    if (!read_ansi(g.mem, c.arg(0u), kMaxPathChars, raw) || raw.empty()) return fail(g, kErrInvalidParameter);
    std::u16string units;
    for (char ch : raw) units.push_back(static_cast<char16_t>(static_cast<unsigned char>(ch)));
    const std::u16string canonical = canonicalize_path(units);
    if (canonical.size() >= kMaxPathChars) return fail(g, kErrInvalidParameter);
    if (has_parent_component(canonical)) return fail(g, kErrAccessDenied);
    std::string path;
    for (char16_t unit : canonical) path.push_back(static_cast<char>(static_cast<uint8_t>(unit)));
    for (size_t i = 0u; i < path.size(); ++i) {
        if (path[i] != '\\') continue;
        const std::string dir = path.substr(0u, i);
        if (!is_creatable_prefix(dir)) continue;
        if (!create_directory_guarded(g, dir)) return 0u;
    }
    return 1u;
}

// ---- imm32.dll ----

// No IME exists, so no message is a UI message for one.
inline uint32_t imm_is_ui_message_w() { return 0u; }

// ---- kernel32.dll ----

// The geographic ID 244 is the United States. GEO_NATION is "244", GEO_ISO2 is "US" and GEO_ISO3 is "USA". A zero capacity asks for the
// length, which includes the NUL. A buffer too short is ERROR_INSUFFICIENT_BUFFER. A type outside the GEOTYPE range is
// ERROR_INVALID_FLAGS, as Wine returns it. Other types and other GEOIDs are not implemented.
inline uint32_t get_geo_info_a(Guest& g, Cpu& c) {
    const uint32_t geoid = c.arg(0u), type = c.arg(1u), out = c.arg(2u);
    const int32_t capacity = static_cast<int32_t>(c.arg(3u));
    if (type == 0u || type > kGeoTypeLast) return fail(g, kErrInvalidFlags);
    if (geoid != kGeoidUs || (type != kGeoNation && type != kGeoIso2 && type != kGeoIso3)) return not_implemented(g);
    const std::string text = type == kGeoNation ? "244" : type == kGeoIso2 ? "US" : "USA";
    const uint32_t need = static_cast<uint32_t>(text.size()) + 1u;
    if (capacity < 0) return fail(g, kErrInvalidParameter);
    if (capacity == 0) return need;
    if (static_cast<uint32_t>(capacity) < need) return fail(g, kErrInsufficientBuffer);
    if (!writable(g.mem, out, need)) return fail(g, kErrInvalidParameter);
    g.mem.write_bytes(out, text.c_str(), need);
    return need;
}

// The spin count is the SpinCount field at offset 20 of the critical section, as the guest's own critical section code writes it. The
// field is read, written and the previous count returned. An unwritable section is ERROR_INVALID_PARAMETER and 0.
inline uint32_t set_critical_section_spin_count(Guest& g, Cpu& c) {
    const uint32_t section = c.arg(0u), count = c.arg(1u);
    if (!writable(g.mem, section, kCriticalSectionBytes)) return fail(g, kErrInvalidParameter);
    const uint32_t spin = addr_add(section, kSpinCountOffset);
    const uint32_t previous = g.mem.r32(spin);
    g.mem.w32(spin, count);
    return previous;
}

// The current process is the pseudo handle, or a process handle OpenProcess issued. The sizes are not applied. Any other handle is
// ERROR_INVALID_HANDLE and FALSE.
inline uint32_t set_process_working_set_size(Guest& g, Cpu& c) {
    const uint32_t process = c.arg(0u);
    if (process != kCurrentProcess && g.process_handles.count(process) == 0u) return bad_handle(g);
    return 1u;
}

// ---- ole32.dll ----

// The moniker output is cleared when it is writable. A NULL output is E_POINTER, and any other is not implemented.
inline uint32_t create_class_moniker(Guest& g, Cpu& c) {
    const uint32_t out = c.arg(1u);
    if (writable(g.mem, out, 4u)) g.mem.w32(out, 0u);
    if (out == 0u) return kHrPointer;
    return kHrNotImplemented;
}

// The table output is cleared when it is writable. A NULL output is E_POINTER, a nonzero reserved value is E_UNEXPECTED as Wine returns
// it, and any other call is not implemented.
inline uint32_t get_running_object_table(Guest& g, Cpu& c) {
    const uint32_t reserved = c.arg(0u), out = c.arg(1u);
    if (writable(g.mem, out, 4u)) g.mem.w32(out, 0u);
    if (out == 0u) return kHrPointer;
    if (reserved != 0u) return kHrUnexpected;
    return kHrNotImplemented;
}

// ---- oleaut32.dll ----

// No SAFEARRAY is issued here, so only NULL is destroyed. NULL is S_OK, and any other array is E_INVALIDARG.
inline uint32_t safe_array_destroy(Cpu& c) { return c.arg(0u) == 0u ? kHrOk : kHrInvalidArg; }

// No error object is ever set, so the output is cleared and the result is S_FALSE. An unwritable output is E_INVALIDARG.
inline uint32_t get_error_info(Guest& g, Cpu& c) {
    const uint32_t out = c.arg(1u);
    if (!writable(g.mem, out, 4u)) return kHrInvalidArg;
    g.mem.w32(out, 0u);
    return kHrFalse;
}

// Nothing is ever set, so clearing the error information succeeds.
inline uint32_t set_error_info() { return kHrOk; }

// The output is cleared when it is writable. An unwritable output is E_INVALIDARG, and a valid one is not implemented.
inline uint32_t create_error_info(Guest& g, Cpu& c) {
    const uint32_t out = c.arg(0u);
    if (!writable(g.mem, out, 4u)) return kHrInvalidArg;
    g.mem.w32(out, 0u);
    return kHrNotImplemented;
}

// The output is cleared when it is writable. A NULL output is E_POINTER, and a valid call is not implemented.
inline uint32_t ole_load_picture(Guest& g, Cpu& c) {
    const uint32_t out = c.arg(4u);
    if (out == 0u) return kHrPointer;
    if (writable(g.mem, out, 4u)) g.mem.w32(out, 0u);
    return kHrNotImplemented;
}

// ---- powrprof.dll ----

// The active scheme is kept per Guest. A non-NULL global or power policy must be readable for its size, which is 192 and 144 bytes.
// A bad policy is ERROR_INVALID_PARAMETER, and a valid call is TRUE.
struct PowerState {
    uint32_t active = kDefaultScheme;
};
inline uint32_t set_active_pwr_scheme(Guest& g, Cpu& c, PowerState& power) {
    const uint32_t scheme = c.arg(0u), global = c.arg(1u), policy = c.arg(2u);
    if ((global != 0u && !readable(g.mem, global, kGlobalPowerPolicyBytes)) ||
        (policy != 0u && !readable(g.mem, policy, kPowerPolicyBytes))) {
        return fail(g, kErrInvalidParameter);
    }
    power.active = scheme;
    return 1u;
}

// Scheme 0 is the only scheme, and the policy is cleared when it is writable. Any other scheme is ERROR_FILE_NOT_FOUND. A NULL or
// unwritable policy is ERROR_INVALID_PARAMETER.
inline uint32_t read_pwr_scheme(Guest& g, Cpu& c) {
    const uint32_t scheme = c.arg(0u), policy = c.arg(1u);
    if (!writable(g.mem, policy, kPowerPolicyBytes)) return fail(g, kErrInvalidParameter);
    if (scheme != kDefaultScheme) return fail(g, kErrFileNotFound);
    const uint8_t zeros[kPowerPolicyBytes] = {};
    g.mem.write_bytes(policy, zeros, kPowerPolicyBytes);
    return 1u;
}

// ---- shell32.dll ----

// ABM_GETSTATE is 0, which is no auto-hide. ABM_GETTASKBARPOS fills the bottom edge of the screen, 40 pixels tall, and is TRUE. Any other
// message is FALSE. The APPBARDATA block must be readable for its 36 bytes, with a cbSize of at least 36, or the call is
// ERROR_INVALID_PARAMETER.
inline uint32_t sh_app_bar_message(Guest& g, Cpu& c) {
    const uint32_t msg = c.arg(0u), data = c.arg(1u);
    if (!readable(g.mem, data, kAppBarDataBytes) || g.mem.r32(data) < kAppBarDataBytes) return fail(g, kErrInvalidParameter);
    if (msg == kAbmGetState) return 0u;
    if (msg != kAbmGetTaskbarPos) return 0u;
    if (!writable(g.mem, data, kAppBarDataBytes)) return fail(g, kErrInvalidParameter);
    int32_t width = kScreenWidth, height = kScreenHeight;
    if (g.host.system_metrics) {
        g.host.system_metrics(0, width);
        g.host.system_metrics(1, height);
    }
    if (width <= 0) width = kScreenWidth;
    if (height <= 0) height = kScreenHeight;
    const int32_t top = height > kTaskbarPixels ? height - kTaskbarPixels : 0;
    // APPBARDATA: cbSize, hWnd, uCallbackMessage, uEdge at 12, rc at 16 (left, top, right, bottom), lParam.
    g.mem.w32(addr_add(data, 12u), kAbeBottom);
    g.mem.w32(addr_add(data, 16u), 0u);
    g.mem.w32(addr_add(data, 20u), static_cast<uint32_t>(top));
    g.mem.w32(addr_add(data, 24u), static_cast<uint32_t>(width));
    g.mem.w32(addr_add(data, 28u), static_cast<uint32_t>(height));
    return 1u;
}

// ---- shlwapi.dll ----

inline bool is_drive_letter(char16_t ch) { return (ch >= u'A' && ch <= u'Z') || (ch >= u'a' && ch <= u'z'); }

// Canonicalizes a path. The root is "X:\", "X:" (drive relative), "\" or nothing. A "." is dropped unless it is the last component
// of a path with no trailing backslash. A ".." removes the component before it. At an absolute root a ".." is dropped, and on a
// relative path it is kept. An empty path is "\", and a bare drive gets its backslash. A trailing backslash is kept.
inline std::u16string canonicalize_path(const std::u16string& s) {
    const char16_t bs = u'\\';
    std::u16string head;
    size_t pos = 0u;
    if (s.size() >= 2u && is_drive_letter(s[0]) && s[1] == u':') {
        head = s.substr(0u, 2u);
        pos = 2u;
        if (s.size() >= 3u && s[2] == bs) {
            head += bs;
            pos = 3u;
        }
    } else if (!s.empty() && s[0] == bs) {
        head = std::u16string(1u, bs);
        pos = 1u;
    }
    const bool absolute = !head.empty() && head.back() == bs;
    const bool trailing = s.size() > pos && s.back() == bs;
    std::vector<std::u16string> parts;
    if (pos < s.size()) {
        size_t start = pos;
        for (size_t i = pos; i <= s.size(); ++i) {
            if (i == s.size() || s[i] == bs) {
                parts.push_back(s.substr(start, i - start));
                start = i + 1u;
            }
        }
        if (trailing) parts.pop_back();
    }
    std::vector<std::u16string> stack;
    for (size_t i = 0u; i < parts.size(); ++i) {
        const std::u16string& part = parts[i];
        if (part == u".") {
            if (i + 1u == parts.size() && !trailing) stack.push_back(part);
        } else if (part == u"..") {
            if (!stack.empty() && stack.back() != u"..") {
                stack.pop_back();
            } else if (!absolute) {
                stack.push_back(part);
            }
        } else {
            stack.push_back(part);
        }
    }
    std::u16string out = head;
    for (size_t i = 0u; i < stack.size(); ++i) {
        if (i > 0u) out += bs;
        out += stack[i];
    }
    if (trailing && (out.empty() || out.back() != bs)) out += bs;
    if (out.empty() || (out.size() == 2u && out[1] == u':')) out += bs;
    return out;
}

// The source is read first, one byte to a unit. The result and its NUL must fit in a writable destination, and a result of MAX_PATH
// characters or more is refused. A NULL or unreadable path is ERROR_INVALID_PARAMETER.
inline uint32_t path_canonicalize_a(Guest& g, Cpu& c) {
    const uint32_t dst = c.arg(0u), src = c.arg(1u);
    std::string text;
    if (!read_ansi(g.mem, src, kMaxPathChars, text)) return fail(g, kErrInvalidParameter);
    std::u16string units;
    for (char ch : text) units.push_back(static_cast<char16_t>(static_cast<unsigned char>(ch)));
    const std::u16string out = canonicalize_path(units);
    if (out.size() >= kMaxPathChars) return fail(g, kErrInvalidParameter);
    if (dst == 0u || !writable(g.mem, dst, static_cast<uint32_t>(out.size() + 1u))) return fail(g, kErrInvalidParameter);
    for (size_t i = 0u; i < out.size(); ++i) g.mem.w8(addr_add(dst, i), static_cast<uint8_t>(out[i]));
    g.mem.w8(addr_add(dst, out.size()), 0u);
    return 1u;
}

// ---- user32.dll ----

// The previous byte, or the start when cur is at the start. A NULL pointer is 0. The step is one byte, so this is not DBCS aware.
inline uint32_t char_prev_a(Cpu& c) {
    const uint32_t start = c.arg(0u), cur = c.arg(1u);
    if (start == 0u || cur == 0u) return 0u;
    return cur > start ? cur - 1u : start;
}

// No drawing surface exists, so the call is not implemented and returns FALSE.
inline uint32_t draw_state_w(Guest& g) { return not_implemented(g); }

// No menu exists, so no item is found and the call is ERROR_MENU_ITEM_NOT_FOUND and FALSE.
inline uint32_t get_menu_item_info_w(Guest& g) { return fail(g, kErrMenuItemNotFound); }

// Text is measured in 8 by 16 cells, since no font is loaded. A tab goes to the next stop. With no stops the next stop is the next
// multiple of 64 pixels. With one stop it is the next multiple of that spacing. With more, it is the first stop past the position, or
// 64 pixels past it when none is. A NULL text is 0. The result is the height in the high word and the width in the low word.
inline int64_t next_tab_stop(int64_t x, const std::vector<int32_t>& stops) {
    if (stops.empty()) return (x / kTabPixels + 1) * kTabPixels;
    if (stops.size() == 1u) {
        const int64_t spacing = stops[0] > 0 ? stops[0] : kTabPixels;
        return (x / spacing + 1) * spacing;
    }
    for (int32_t stop : stops) {
        if (stop > x) return stop;
    }
    return x + kTabPixels;
}
inline uint32_t get_tabbed_text_extent_w(Guest& g, Cpu& c) {
    const uint32_t text = c.arg(1u), stops_ptr = c.arg(4u);
    const int32_t count = static_cast<int32_t>(c.arg(2u)), stop_count = static_cast<int32_t>(c.arg(3u));
    if (text == 0u) return 0u;
    if (count < 0 || static_cast<uint32_t>(count) > kMaxTextChars || stop_count < 0 ||
        static_cast<uint32_t>(stop_count) > kMaxTabStops) {
        return fail(g, kErrInvalidParameter);
    }
    const uint32_t units = static_cast<uint32_t>(count), slots = static_cast<uint32_t>(stop_count);
    if (units != 0u && !readable(g.mem, text, 2u * units)) return fail(g, kErrInvalidParameter);
    std::vector<int32_t> stops;
    if (slots != 0u) {
        if (!readable(g.mem, stops_ptr, 4u * slots)) return fail(g, kErrInvalidParameter);
        for (uint32_t i = 0u; i < slots; ++i) stops.push_back(static_cast<int32_t>(g.mem.r32(addr_add(stops_ptr, 4u * i))));
    }
    int64_t x = 0;
    for (uint32_t i = 0u; i < units; ++i) {
        if (g.mem.r(addr_add(text, 2u * i), 2u) == 9u) {
            x = next_tab_stop(x, stops);
        } else {
            x += kCellPixels;
        }
    }
    const uint32_t width = static_cast<uint32_t>(x) & 0xFFFFu;
    return (kCellHeight << 16) | width;
}

// The icon directory is GRPICONDIR: a reserved word, a type of 1 for icons or 2 for cursors, and a count. Each entry is 14 bytes, and
// its ID is the word at offset 12. A width or height byte of 0 is 256. The entry with the least distance to the desired size is chosen,
// and a monochrome request prefers one bit entries. A tie goes to the deeper entry, then to the first. fIcon is not used to choose,
// since the directory's own type decides. Zero means nothing matched. A NULL or malformed directory is ERROR_INVALID_PARAMETER.
inline int64_t abs64(int64_t v) { return v < 0 ? -v : v; }
inline uint32_t lookup_icon_id(Guest& g, uint32_t dir, uint32_t desired_w, uint32_t desired_h, uint32_t flags) {
    if (!readable(g.mem, dir, kIconDirBytes)) return fail(g, kErrInvalidParameter);
    const uint32_t type = g.mem.r(addr_add(dir, 2u), 2u), count = g.mem.r(addr_add(dir, 4u), 2u);
    if (type != 1u && type != 2u) return fail(g, kErrInvalidParameter);
    if (count == 0u) return 0u;
    if (!readable(g.mem, dir, kIconDirBytes + kIconEntryBytes * count)) return fail(g, kErrInvalidParameter);
    const int64_t want_w = desired_w, want_h = desired_h;
    bool have = false;
    int64_t best_mismatch = 0, best_distance = 0;
    uint32_t best_bits = 0u, best_id = 0u;
    for (uint32_t i = 0u; i < count; ++i) {
        const uint32_t entry = addr_add(dir, kIconDirBytes + kIconEntryBytes * i);
        const int64_t w = g.mem.r8(entry) == 0u ? 256 : static_cast<int64_t>(g.mem.r8(entry));
        const int64_t h = g.mem.r8(addr_add(entry, 1u)) == 0u ? 256 : static_cast<int64_t>(g.mem.r8(addr_add(entry, 1u)));
        const uint32_t bits = g.mem.r(addr_add(entry, 6u), 2u), id = g.mem.r(addr_add(entry, 12u), 2u);
        const int64_t mismatch = ((flags & kLrMonochrome) != 0u && bits != 1u) ? 1 : 0;
        const int64_t distance = abs64(w - want_w) + abs64(h - want_h);
        const bool better = !have || mismatch < best_mismatch ||
                            (mismatch == best_mismatch && (distance < best_distance || (distance == best_distance && bits > best_bits)));
        if (better) {
            have = true;
            best_mismatch = mismatch;
            best_distance = distance;
            best_bits = bits;
            best_id = id;
        }
    }
    return best_id;
}

// The system icon size, 32 pixels, is the size wanted.
inline uint32_t lookup_icon_id_from_directory(Guest& g, Cpu& c) {
    return lookup_icon_id(g, c.arg(0u), kIconDefaultSize, kIconDefaultSize, 0u);
}

// A zero desired size is the system icon size, 32 pixels.
inline uint32_t lookup_icon_id_from_directory_ex(Guest& g, Cpu& c) {
    const uint32_t w = c.arg(2u) == 0u ? kIconDefaultSize : c.arg(2u), h = c.arg(3u) == 0u ? kIconDefaultSize : c.arg(3u);
    return lookup_icon_id(g, c.arg(0u), w, h, c.arg(4u));
}

// No menu exists, so the default item is ERROR_INVALID_MENU_HANDLE and FALSE.
inline uint32_t set_menu_default_item(Guest& g) { return fail(g, kErrInvalidMenuHandle); }

// ---- x3daudio1_4.dll ----

// The instance block must be writable, and it is 20 bytes. The call forwards to the x3daudio1_7.dll route, which takes the same dwords.
// Unbound, it is E_NOTIMPL.
inline uint32_t x3daudio_initialize(Guest& g, Cpu& c) {
    if (!writable(g.mem, c.arg(2u), kX3DAudioHandleBytes)) return kHrInvalidArg;
    const auto ret = call_route(g, c, "x3daudio1_7.dll", "X3DAudioInitialize", {c.arg(0u), c.arg(1u), c.arg(2u)});
    return ret ? *ret : kHrNotImplemented;
}

// The calculation forwards to the x3daudio1_7.dll route, which has the same five dwords. Unbound, it does nothing, as the void
// function does.
inline void x3daudio_calculate(Guest& g, Cpu& c) {
    static_cast<void>(call_route(g, c, "x3daudio1_7.dll", "X3DAudioCalculate", {c.arg(0u), c.arg(1u), c.arg(2u), c.arg(3u), c.arg(4u)}));
}

}  // namespace wave13

// Registers the 56 route names with their slot counts and calling conventions, and six ordinals. Names that are already
// bound are skipped, and so is an ordinal that is mapped already.
inline void register_wave13_routes(Guest& g) {
    using wave13::bind_route;
    auto images = std::make_shared<wave13::ImageListTable>();
    auto dc_colors = std::make_shared<std::map<uint32_t, uint32_t>>();
    auto power = std::make_shared<wave13::PowerState>();
    // advapi32.dll (2)
    bind_route(g, Conv::Stdcall, "advapi32.dll", "CheckTokenMembership", 3u, [&g](Cpu& c) -> uint32_t { return wave13::check_token_membership(g, c); });
    bind_route(g, Conv::Stdcall, "advapi32.dll", "SetEntriesInAclW", 4u, [&g](Cpu& c) -> uint32_t { return wave13::set_entries_in_acl_w(g, c); });
    // comctl32.dll (3)
    bind_route(g, Conv::Stdcall, "comctl32.dll", "ImageList_Create", 5u, [&g, images](Cpu& c) -> uint32_t { return wave13::image_list_create(g, c, *images); });
    bind_route(g, Conv::Stdcall, "comctl32.dll", "ImageList_Destroy", 1u, [images](Cpu& c) -> uint32_t { return wave13::image_list_destroy(c, *images); });
    bind_route(g, Conv::Stdcall, "comctl32.dll", "ImageList_ReplaceIcon", 3u, [images](Cpu& c) -> uint32_t { return wave13::image_list_replace_icon(c, *images); });
    // dbghelp.dll (9)
    bind_route(g, Conv::Stdcall, "dbghelp.dll", "StackWalk64", 9u, [&g](Cpu&) -> uint32_t { return wave13::stack_walk64(g); });
    bind_route(g, Conv::Stdcall, "dbghelp.dll", "SymEnumTypes", 5u, [&g](Cpu&) -> uint32_t { return wave13::no_module(g); });
    bind_route(g, Conv::Stdcall, "dbghelp.dll", "SymFunctionTableAccess64", 3u, [&g](Cpu&) -> uint32_t { return wave13::no_module(g); });
    bind_route(g, Conv::Stdcall, "dbghelp.dll", "SymGetModuleBase64", 3u, [&g](Cpu& c) -> uint32_t { return wave13::sym_get_module_base64(g, c); });
    bind_route(g, Conv::Stdcall, "dbghelp.dll", "SymGetModuleInfo64", 4u, [&g](Cpu&) -> uint32_t { return wave13::no_module(g); });
    bind_route(g, Conv::Stdcall, "dbghelp.dll", "SymGetModuleInfoW64", 4u, [&g](Cpu&) -> uint32_t { return wave13::no_module(g); });
    bind_route(g, Conv::Stdcall, "dbghelp.dll", "SymGetSymFromAddr64", 5u, [&g](Cpu&) -> uint32_t { return wave13::no_module(g); });
    bind_route(g, Conv::Stdcall, "dbghelp.dll", "SymGetTypeInfo", 6u, [&g](Cpu&) -> uint32_t { return wave13::no_module(g); });
    bind_route(g, Conv::Stdcall, "dbghelp.dll", "SymLoadModule64", 7u, [&g](Cpu& c) -> uint32_t { return wave13::sym_load_module64(g, c); });
    // gdi32.dll (6)
    bind_route(g, Conv::Stdcall, "gdi32.dll", "CreateBrushIndirect", 1u, [&g](Cpu& c) -> uint32_t { return wave13::create_brush_indirect(g, c); });
    bind_route(g, Conv::Stdcall, "gdi32.dll", "CreateICW", 4u, [&g](Cpu& c) -> uint32_t { return wave13::create_icw(g, c); });
    bind_route(g, Conv::Stdcall, "gdi32.dll", "CreateScalableFontResourceW", 4u, [&g](Cpu&) -> uint32_t { return wave13::create_scalable_font_resource_w(g); });
    bind_route(g, Conv::Stdcall, "gdi32.dll", "MaskBlt", 12u, [&g](Cpu& c) -> uint32_t { return wave13::mask_blt(g, c); });
    bind_route(g, Conv::Stdcall, "gdi32.dll", "RemoveFontResourceExA", 3u, [&g](Cpu& c) -> uint32_t { return wave13::remove_font_resource_ex_a(g, c); });
    bind_route(g, Conv::Stdcall, "gdi32.dll", "SetDCBrushColor", 2u, [&g, dc_colors](Cpu& c) -> uint32_t { return wave13::set_dc_brush_color(g, c, *dc_colors); });
    // gdiplus.dll (3)
    bind_route(g, Conv::Stdcall, "gdiplus.dll", "GdipGetImageEncodersSize", 2u, [&g](Cpu& c) -> uint32_t { return wave13::gdip_get_image_encoders_size(g, c); });
    bind_route(g, Conv::Stdcall, "gdiplus.dll", "GdipGetImageEncoders", 3u, [](Cpu& c) -> uint32_t { return wave13::gdip_get_image_encoders(c); });
    bind_route(g, Conv::Stdcall, "gdiplus.dll", "GdipSaveImageToFile", 4u, [](Cpu& c) -> uint32_t { return wave13::gdip_save_image_to_file(c); });
    // hid.dll (8)
    bind_route(g, Conv::Stdcall, "hid.dll", "HidD_FreePreparsedData", 1u, [](Cpu&) -> uint32_t { return wave13::hidd_free_preparsed_data(); });
    bind_route(g, Conv::Stdcall, "hid.dll", "HidD_GetPreparsedData", 2u, [&g](Cpu& c) -> uint32_t { return wave13::hidd_get_preparsed_data(g, c); });
    bind_route(g, Conv::Stdcall, "hid.dll", "HidD_GetProductString", 3u, [&g](Cpu&) -> uint32_t { return wave13::hidd_get_product_string(g); });
    bind_route(g, Conv::Stdcall, "hid.dll", "HidP_GetButtonCaps", 4u, [](Cpu&) -> uint32_t { return wave13::hidp_invalid_preparsed_data(); });
    bind_route(g, Conv::Stdcall, "hid.dll", "HidP_GetCaps", 2u, [](Cpu&) -> uint32_t { return wave13::hidp_invalid_preparsed_data(); });
    bind_route(g, Conv::Stdcall, "hid.dll", "HidP_GetData", 6u, [](Cpu&) -> uint32_t { return wave13::hidp_invalid_preparsed_data(); });
    bind_route(g, Conv::Stdcall, "hid.dll", "HidP_GetValueCaps", 4u, [](Cpu&) -> uint32_t { return wave13::hidp_invalid_preparsed_data(); });
    bind_route(g, Conv::Stdcall, "hid.dll", "HidP_MaxDataListLength", 2u, [](Cpu&) -> uint32_t { return wave13::hidp_max_data_list_length(); });
    // imagehlp.dll (1)
    bind_route(g, Conv::Stdcall, "imagehlp.dll", "MakeSureDirectoryPathExists", 1u, [&g](Cpu& c) -> uint32_t { return wave13::make_sure_directory_path_exists(g, c); });
    // imm32.dll (1)
    bind_route(g, Conv::Stdcall, "imm32.dll", "ImmIsUIMessageW", 4u, [](Cpu&) -> uint32_t { return wave13::imm_is_ui_message_w(); });
    // kernel32.dll (3)
    bind_route(g, Conv::Stdcall, "kernel32.dll", "GetGeoInfoA", 5u, [&g](Cpu& c) -> uint32_t { return wave13::get_geo_info_a(g, c); });
    bind_route(g, Conv::Stdcall, "kernel32.dll", "SetCriticalSectionSpinCount", 2u, [&g](Cpu& c) -> uint32_t { return wave13::set_critical_section_spin_count(g, c); });
    bind_route(g, Conv::Stdcall, "kernel32.dll", "SetProcessWorkingSetSize", 3u, [&g](Cpu& c) -> uint32_t { return wave13::set_process_working_set_size(g, c); });
    // ole32.dll (2)
    bind_route(g, Conv::Stdcall, "ole32.dll", "CreateClassMoniker", 2u, [&g](Cpu& c) -> uint32_t { return wave13::create_class_moniker(g, c); });
    bind_route(g, Conv::Stdcall, "ole32.dll", "GetRunningObjectTable", 2u, [&g](Cpu& c) -> uint32_t { return wave13::get_running_object_table(g, c); });
    // oleaut32.dll (5, each with an ordinal)
    bind_route(g, Conv::Stdcall, "oleaut32.dll", "SafeArrayDestroy", 1u, [](Cpu& c) -> uint32_t { return wave13::safe_array_destroy(c); });
    bind_route(g, Conv::Stdcall, "oleaut32.dll", "GetErrorInfo", 2u, [&g](Cpu& c) -> uint32_t { return wave13::get_error_info(g, c); });
    bind_route(g, Conv::Stdcall, "oleaut32.dll", "SetErrorInfo", 2u, [](Cpu&) -> uint32_t { return wave13::set_error_info(); });
    bind_route(g, Conv::Stdcall, "oleaut32.dll", "CreateErrorInfo", 1u, [&g](Cpu& c) -> uint32_t { return wave13::create_error_info(g, c); });
    bind_route(g, Conv::Stdcall, "oleaut32.dll", "OleLoadPicture", 5u, [&g](Cpu& c) -> uint32_t { return wave13::ole_load_picture(g, c); });
    // powrprof.dll (2)
    bind_route(g, Conv::Stdcall, "powrprof.dll", "ReadPwrScheme", 2u, [&g](Cpu& c) -> uint32_t { return wave13::read_pwr_scheme(g, c); });
    bind_route(g, Conv::Stdcall, "powrprof.dll", "SetActivePwrScheme", 3u, [&g, power](Cpu& c) -> uint32_t { return wave13::set_active_pwr_scheme(g, c, *power); });
    // shell32.dll (1)
    bind_route(g, Conv::Stdcall, "shell32.dll", "SHAppBarMessage", 2u, [&g](Cpu& c) -> uint32_t { return wave13::sh_app_bar_message(g, c); });
    // shlwapi.dll (1)
    bind_route(g, Conv::Stdcall, "shlwapi.dll", "PathCanonicalizeA", 2u, [&g](Cpu& c) -> uint32_t { return wave13::path_canonicalize_a(g, c); });
    // user32.dll (7)
    bind_route(g, Conv::Stdcall, "user32.dll", "CharPrevA", 2u, [](Cpu& c) -> uint32_t { return wave13::char_prev_a(c); });
    bind_route(g, Conv::Stdcall, "user32.dll", "DrawStateW", 10u, [&g](Cpu&) -> uint32_t { return wave13::draw_state_w(g); });
    bind_route(g, Conv::Stdcall, "user32.dll", "GetMenuItemInfoW", 4u, [&g](Cpu&) -> uint32_t { return wave13::get_menu_item_info_w(g); });
    bind_route(g, Conv::Stdcall, "user32.dll", "GetTabbedTextExtentW", 5u, [&g](Cpu& c) -> uint32_t { return wave13::get_tabbed_text_extent_w(g, c); });
    bind_route(g, Conv::Stdcall, "user32.dll", "LookupIconIdFromDirectory", 2u, [&g](Cpu& c) -> uint32_t { return wave13::lookup_icon_id_from_directory(g, c); });
    bind_route(g, Conv::Stdcall, "user32.dll", "LookupIconIdFromDirectoryEx", 5u, [&g](Cpu& c) -> uint32_t { return wave13::lookup_icon_id_from_directory_ex(g, c); });
    bind_route(g, Conv::Stdcall, "user32.dll", "SetMenuDefaultItem", 3u, [&g](Cpu&) -> uint32_t { return wave13::set_menu_default_item(g); });
    // x3daudio1_4.dll (2, cdecl, forwarded to x3daudio1_7)
    bind_route(g, Conv::Cdecl, "x3daudio1_4.dll", "X3DAudioInitialize", 3u, [&g](Cpu& c) -> uint32_t { return wave13::x3daudio_initialize(g, c); });
    bind_route(g, Conv::Cdecl, "x3daudio1_4.dll", "X3DAudioCalculate", 5u, [&g](Cpu& c) -> uint32_t {
        wave13::x3daudio_calculate(g, c);
        return 0u;
    });
    // The ordinals of the two DLLs, as the Wine export tables have them. A mapping that exists is kept.
    const auto ordinal = [&g](const char* dll, uint16_t number, const char* name) {
        if (g.reg.ordinals.count({std::string(dll), number}) == 0u) g.reg.add_ordinal(dll, number, name);
    };
    ordinal("oleaut32.dll", 16u, "SafeArrayDestroy");
    ordinal("oleaut32.dll", 200u, "GetErrorInfo");
    ordinal("oleaut32.dll", 201u, "SetErrorInfo");
    ordinal("oleaut32.dll", 202u, "CreateErrorInfo");
    ordinal("oleaut32.dll", 418u, "OleLoadPicture");
    ordinal("wsock32.dll", 113u, "WSACancelBlockingCall");
}

}  // namespace x86
