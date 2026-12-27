// SPDX-License-Identifier: GPL-3.0-or-later
// Sweep #12 PE32 routes (issue #566): 99 names in 21 DLLs that Guest::register_all() does not bind. They span advapi32, comdlg32,
// dbghelp, dnsapi, imm32, kernel32, msimg32, ole32, opengl32, powrprof, psapi, secur32, shell32, shlwapi, user32, winhttp, winmm,
// wininet, ws2_32, and the x3daudio1_2 and x3daudio1_6 DLLs. register_wave12_routes() skips every name that is already bound, so a
// second call changes nothing.
//
// Calling conventions come from the Wine headers, and every export was checked against the Wine 11.23 PE32 export tables. Every name is stdcall, except the x3daudio1_6 names, which are cdecl as Wine's x3daudio.h declares them. The
// x3daudio1_2 names are the decorated stdcall exports _X3DAudioInitialize@12 and _X3DAudioCalculate@20. SymGetLineFromAddr64 takes a
// DWORD64, which is two dwords, so it has five. shell32 ordinal 74 is SHCreateStdEnumFmtEtc in the Wine 11.23 table, so the route is
// bound by name and the ordinal is mapped to it.
//
// Each route does one of these:
//  - Does the work: the atom table (AddAtomA, FindAtomA, GetAtomNameA, DeleteAtom) is per Guest and case-insensitive, with reference
//    counts. Names take atoms from 0xC000 up, and integer atoms 1..0xBFFF pass through. RegisterClipboardFormatW and
//    GetClipboardFormatNameW share the same kind of table. PathCanonicalizeW and PathStripPathW work on guest strings. The
//    privilege table of LookupPrivilegeValueA holds 35 privilege names, each with its own LUID from 2 to 36. wvsprintfW uses the wave 11 printf
//    engine. The rest answer from fixed host state: one processor on one NUMA node, an empty clipboard, no pending drag, no
//    cookies, no security package, and no IME context.
//  - Forwards to a route that is bound: the x3daudio1_2 and x3daudio1_6 names forward to x3daudio1_7, CloseWindow to ShowWindow,
//    FindWindowExW to FindWindowW, DefMDIChildProcW to DefWindowProcW, _llseek to SetFilePointer, _lopen to CreateFileA, _lread
//    and _lwrite to ReadFile and WriteFile, CopyFileExW to CopyFileW, FatalAppExitW to ExitProcess(1), WSASendDisconnect to
//    shutdown(SD_SEND).
//  - Fails closed with the Win32, HRESULT, SSPI, NTE, MMSYSERR or wininet code for the surface: ERROR_CALL_NOT_IMPLEMENTED where no
//    backend exists, ERROR_INVALID_HANDLE where no handle of that kind can exist here, and ERROR_INVALID_PARAMETER for bad
//    arguments. Nothing is shut down, logged off, rebooted, or written to a profile or the registry.
//  - Checks every guest range before use, with the wave 11 readable and writable helpers. A range that ends past 4 GiB is refused.
//
// Where this header differs from Wine 11.23:
//  - PathCanonicalizeW: Wine returns "\z" for "x\..\y\..\z" where this header returns "z". For "foo\.." and "a\..\.." Wine's output
//    is not defined (it reads uninitialized memory), while this header returns "\" and "..". For "\\server\share\.." Wine returns
//    "\\server" and this header does the same.
//  - GetActivePwrScheme: Wine returns FALSE when no power scheme exists. This header answers scheme 0 and TRUE.
//  - GetClipboardFormatNameW copies count - 1 characters. Wine 11.23 copies fewer.
//  - SHCreateStdEnumFmtEtc: Wine returns S_OK with an enumerator for a zero count. This header returns E_NOTIMPL.
//  - GetNumaNodeProcessorMask: Wine 11.23 reports every processor of the machine it runs on. This header reports one, to match
//    GetSystemInfo.
//
// Known limits, each also stated at its route: no mailslot, file lock, change notification, mixer, tray icon, drag source, OLE
// clipboard, SSPI context or credential, cookie jar, menu, desktop, IME context, Internet session, GL share group, socket send,
// symbol module or DNS record exists. Dialogs are never shown, so the common dialogs fail with ERROR_CALL_NOT_IMPLEMENTED, and
// recursive registry deletion through SHDeleteKey is not modeled.
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>
#include "x86_wave11_routes.h"

namespace x86 {
namespace wave12 {

// The helpers of the wave 11 routes are used as they are, so a name is checked and forwarded the same way in both sweeps.
using wave11::addr_add;
using wave11::bad_handle;
using wave11::bind_route;
using wave11::call_route;
using wave11::dc_known;
using wave11::fail;
using wave11::forward;
using wave11::not_implemented;
using wave11::read_ansi;
using wave11::read_wide;
using wave11::readable;
using wave11::WideText;
using wave11::window_known;
using wave11::writable;
using wave11::wformat;

// Win32, HRESULT, SSPI, NTE, MMSYSERR, wininet and dialog codes (winerror.h, ole2.h, sspi.h, mmsystem.h, wininet.h, cderr.h).
constexpr uint32_t kErrFileNotFound = 2u, kErrInvalidHandle = 6u, kErrNotEnoughMemory = 8u, kErrInvalidParameter = 87u;
constexpr uint32_t kErrBufferOverflow = 111u, kErrCallNotImplemented = 120u, kErrInsufficientBuffer = 122u, kErrInvalidName = 123u;
constexpr uint32_t kErrMoreData = 234u, kErrNoAccess = 998u, kErrNoMoreItems = 259u, kErrInvalidWindow = 1400u;
constexpr uint32_t kErrInvalidMenu = 1401u, kErrNoSuchPrivilege = 1313u, kErrRpcServerUnavailable = 1722u;
constexpr uint32_t kErrInternetCannotConnect = 12029u;
constexpr uint32_t kHrOk = 0u, kHrNotImplemented = 0x80004001u, kHrInvalidArg = 0x80070057u;
constexpr uint32_t kHrDragNotRegistered = 0x80040100u, kHrDragInvalidHwnd = 0x80040102u;
constexpr uint32_t kSecOk = 0u, kSecInsufficientMemory = 0x80090300u, kSecInvalidHandle = 0x80090301u, kSecSecPkgNotFound = 0x80090305u;
constexpr uint32_t kNteBadHash = 0x80090002u;
constexpr uint32_t kMmsysInvalParam = 11u, kMmsysNoDriver = 6u;

// Fixed values: the -1 failure values, struct sizes, flags and the answers of this host.
constexpr uint32_t kFail = 0xFFFFFFFFu;  // -1: INVALID_HANDLE_VALUE, HFILE_ERROR, INVALID_FILE_SIZE, a failed UINT or a socket error
constexpr uint32_t kMaxPathChars = 260u, kMaxTextChars = 0x8000u, kAtomNameChars = 255u, kMaxFormats = 0x1000u;
constexpr uint32_t kAtomFirst = 0xC000u, kAtomLast = 0xFFFFu, kIntAtomMax = 0xBFFFu;
constexpr uint32_t kCopyFailIfExists = 0x1u, kHandleFlagsMask = 0x3u, kHostProcessors = 1u;
constexpr uint32_t kGenericRead = 0x80000000u, kGenericWrite = 0x40000000u, kOpenExisting = 3u, kFileShareReadWrite = 3u;
constexpr uint32_t kFileAttributeNormal = 0x80u, kOfKnownBits = 0x73u, kSdSend = 1u, kSwMinimize = 6u, kNimSetVersion = 4u;
constexpr uint32_t kIaceKnownBits = 0x31u, kLuidBytes = 8u, kCredHandleBytes = 8u, kOverlappedBytes = 20u;
constexpr uint32_t kChooseColorBytes = 36u, kChooseFontBytes = 60u, kPrintDlgBytes = 66u, kFormatEtcBytes = 20u;
constexpr uint32_t kX3DAudioHandleBytes = 20u, kWinHttpProxyBytes = 16u, kImagehlpLine64Bytes = 24u;

// Folds an ASCII capital to lower case. Atom names and clipboard format names compare this way.
template <class Unit>
inline Unit fold_ascii(Unit ch) {
    return (ch >= static_cast<Unit>('A') && ch <= static_cast<Unit>('Z')) ? static_cast<Unit>(ch + 32) : ch;
}
inline std::string fold_name(const std::string& text) {
    std::string out(text);
    for (char& ch : out) ch = fold_ascii(ch);
    return out;
}
inline std::u16string fold_wide(const std::u16string& text) {
    std::u16string out(text);
    for (char16_t& ch : out) ch = fold_ascii(ch);
    return out;
}

// ---- atoms and clipboard format names (per Guest, held in shared_ptr state) ----

struct Atom {
    std::string name;  // as first added, so GetAtomNameA returns the first casing
    uint32_t refs = 0u;
};
struct AtomTable {
    std::map<std::string, uint32_t> ids;  // folded name to atom
    std::map<uint32_t, Atom> atoms;       // atom to name and reference count
};
struct FormatTable {
    std::map<std::u16string, uint32_t> ids;    // folded name to format
    std::map<uint32_t, std::u16string> names;  // format to the name as first registered
};

// The lowest id from kAtomFirst that the map does not hold. The map is keyed by id and sorted, so the first gap is the lowest free id.
template <class Map>
inline uint32_t lowest_free_id(const Map& held) {
    uint32_t id = kAtomFirst;
    for (const auto& entry : held) {
        if (entry.first != id) break;
        ++id;
    }
    return id;
}

// Adds a string atom, or counts another reference to one that exists. The name is 1 to 255 characters.
inline uint32_t add_string_atom(Guest& g, AtomTable& table, const std::string& name) {
    if (name.empty()) return fail(g, kErrInvalidName);
    if (name.size() > kAtomNameChars) return fail(g, kErrInvalidParameter);
    const std::string key = fold_name(name);
    const auto found = table.ids.find(key);
    if (found != table.ids.end()) {
        ++table.atoms[found->second].refs;
        return fail(g, 0u, found->second);
    }
    const uint32_t atom = lowest_free_id(table.atoms);
    if (atom > kAtomLast) return fail(g, kErrNotEnoughMemory);
    table.ids[key] = atom;
    table.atoms[atom] = Atom{name, 1u};
    return fail(g, 0u, atom);
}

// A value below 0x10000 is an integer atom, not a pointer. 1..0xBFFF passes through. 0 (NULL) and anything higher are
// ERROR_INVALID_PARAMETER.
inline uint32_t integer_atom_arg(Guest& g, uint32_t value) {
    if (value == 0u) return fail(g, kErrInvalidParameter);
    if (value <= kIntAtomMax) return fail(g, 0u, value);
    return fail(g, kErrInvalidParameter);
}

inline uint32_t add_atom_a(Guest& g, Cpu& c, AtomTable& table) {
    const uint32_t p = c.arg(0u);
    if (p < 0x10000u) return integer_atom_arg(g, p);
    std::string name;
    if (!read_ansi(g.mem, p, kAtomNameChars, name)) return fail(g, kErrInvalidParameter);
    return add_string_atom(g, table, name);
}

// A found name returns its atom and its count is unchanged. A name that is not in the table is ERROR_FILE_NOT_FOUND.
inline uint32_t find_atom_a(Guest& g, Cpu& c, const AtomTable& table) {
    const uint32_t p = c.arg(0u);
    if (p < 0x10000u) return integer_atom_arg(g, p);
    std::string name;
    if (!read_ansi(g.mem, p, kAtomNameChars, name)) return fail(g, kErrInvalidParameter);
    if (name.empty()) return fail(g, kErrInvalidName);
    const auto found = table.ids.find(fold_name(name));
    if (found == table.ids.end()) return fail(g, kErrFileNotFound);
    return fail(g, 0u, found->second);
}

// An integer atom is named "#" and its decimal value. A name that does not fit nSize characters with its NUL is cut to nSize - 1, the
// count is that length, and the error is ERROR_MORE_DATA. An unknown atom is ERROR_INVALID_HANDLE.
inline uint32_t get_atom_name_a(Guest& g, Cpu& c, const AtomTable& table) {
    const uint32_t atom = c.arg(0u), buf = c.arg(1u);
    const int32_t size = static_cast<int32_t>(c.arg(2u));
    std::string name;
    if (atom >= 1u && atom <= kIntAtomMax) {
        name = "#" + std::to_string(atom);
    } else {
        const auto found = table.atoms.find(atom);
        if (found == table.atoms.end()) return fail(g, kErrInvalidHandle);
        name = found->second.name;
    }
    if (size <= 0) return fail(g, kErrMoreData);
    const uint32_t room = static_cast<uint32_t>(size) - 1u;
    const uint32_t copy = std::min(static_cast<uint32_t>(name.size()), room);
    if (!writable(g.mem, buf, copy + 1u)) return fail(g, kErrInvalidParameter);
    if (copy != 0u) g.mem.write_bytes(buf, name.data(), copy);
    g.mem.w8(addr_add(buf, copy), 0u);
    return copy == name.size() ? fail(g, 0u, copy) : fail(g, kErrMoreData, copy);
}

// An integer atom is a success with no table entry. A string atom loses one reference, and its entry goes at zero. An unknown atom is
// ERROR_INVALID_HANDLE and returns the atom itself. The success value is 0.
inline uint32_t delete_atom(Guest& g, Cpu& c, AtomTable& table) {
    const uint32_t atom = c.arg(0u);
    if (atom >= 1u && atom <= kIntAtomMax) return fail(g, 0u, 0u);
    const auto found = table.atoms.find(atom);
    if (found == table.atoms.end()) return fail(g, kErrInvalidHandle, atom);
    if (--found->second.refs == 0u) {
        table.ids.erase(fold_name(found->second.name));
        table.atoms.erase(found);
    }
    return fail(g, 0u, 0u);
}

// A name is 1 to 255 characters. A name that is already registered returns its format, whatever its case.
inline uint32_t register_clipboard_format_w(Guest& g, Cpu& c, FormatTable& table) {
    std::u16string name;
    if (read_wide(g.mem, c.arg(0u), kAtomNameChars + 1u, name) != WideText::ok) return fail(g, kErrInvalidParameter);
    if (name.empty()) return fail(g, kErrInvalidName);
    const std::u16string key = fold_wide(name);
    const auto found = table.ids.find(key);
    if (found != table.ids.end()) return fail(g, 0u, found->second);
    const uint32_t format = lowest_free_id(table.names);
    if (format > kAtomLast) return fail(g, kErrNotEnoughMemory);
    table.ids[key] = format;
    table.names[format] = name;
    return fail(g, 0u, format);
}

// Copies count - 1 characters and returns the number copied. A count of 1 or less is ERROR_INSUFFICIENT_BUFFER. An unregistered id
// in the registered range is ERROR_INVALID_HANDLE, and any other id is ERROR_INVALID_PARAMETER.
inline uint32_t get_clipboard_format_name_w(Guest& g, Cpu& c, const FormatTable& table) {
    const uint32_t format = c.arg(0u), buf = c.arg(1u);
    const int32_t count = static_cast<int32_t>(c.arg(2u));
    const auto found = table.names.find(format);
    if (found == table.names.end()) {
        return (format >= kAtomFirst && format <= kAtomLast) ? fail(g, kErrInvalidHandle) : fail(g, kErrInvalidParameter);
    }
    if (count <= 1) return fail(g, kErrInsufficientBuffer);
    const uint32_t room = static_cast<uint32_t>(count) - 1u;
    const uint32_t copy = std::min(static_cast<uint32_t>(found->second.size()), room);
    if (!writable(g.mem, buf, (copy + 1u) * 2u)) return fail(g, kErrInvalidParameter);
    for (uint32_t i = 0u; i < copy; ++i) g.mem.w(addr_add(buf, 2u * i), static_cast<uint32_t>(found->second[i]), 2u);
    g.mem.w(addr_add(buf, 2u * copy), 0u, 2u);
    return fail(g, 0u, copy);
}

// ---- kernel32.dll ----

// GetComputerNameW reports the host name the GetComputerNameA route reports. A buffer short by the name and its NUL is
// ERROR_BUFFER_OVERFLOW, and the size is set to the length needed.
inline uint32_t get_computer_name_w(Guest& g, Cpu& c) {
    static constexpr char16_t kName[] = u"XBOXNATIVE";
    constexpr uint32_t kLen = 10u;
    const uint32_t buf = c.arg(0u), size_ptr = c.arg(1u);
    if (!writable(g.mem, size_ptr, 4u)) return fail(g, kErrInvalidParameter);
    if (g.mem.r32(size_ptr) < kLen + 1u) {
        g.mem.w32(size_ptr, kLen + 1u);
        return fail(g, kErrBufferOverflow);
    }
    if (!writable(g.mem, buf, (kLen + 1u) * 2u)) return fail(g, kErrInvalidParameter);
    for (uint32_t i = 0u; i < kLen; ++i) g.mem.w(addr_add(buf, 2u * i), static_cast<uint32_t>(kName[i]), 2u);
    g.mem.w(addr_add(buf, 2u * kLen), 0u, 2u);
    g.mem.w32(size_ptr, kLen);
    return 1u;
}

// No console input buffer exists, so every handle is ERROR_INVALID_HANDLE.
inline uint32_t flush_console_input_buffer(Guest& g) { return bad_handle(g); }

// The host has one processor on node 0. Node 0 is the only node and processor 0 the only processor.
inline uint32_t get_numa_node_processor_mask(Guest& g, Cpu& c) {
    const uint32_t node = c.arg(0u) & 0xFFu, mask = c.arg(1u);
    if (node != 0u || !writable(g.mem, mask, 8u)) return fail(g, kErrInvalidParameter);
    g.mem.w32(mask, (1u << kHostProcessors) - 1u);
    g.mem.w32(addr_add(mask, 4u), 0u);
    return 1u;
}

inline uint32_t get_numa_processor_node(Guest& g, Cpu& c) {
    const uint32_t proc = c.arg(0u) & 0xFFu, node = c.arg(1u);
    if (proc != 0u || !writable(g.mem, node, 1u)) return fail(g, kErrInvalidParameter);
    g.mem.w8(node, 0u);
    return 1u;
}

// Both paths are read first. The file is not replaced, so a valid call is ERROR_CALL_NOT_IMPLEMENTED.
inline uint32_t replace_file_w(Guest& g, Cpu& c) {
    std::u16string replaced, replacement;
    if (read_wide(g.mem, c.arg(0u), kMaxPathChars, replaced) != WideText::ok) return fail(g, kErrInvalidParameter);
    if (read_wide(g.mem, c.arg(1u), kMaxPathChars, replacement) != WideText::ok) return fail(g, kErrInvalidParameter);
    return not_implemented(g);
}

// Forwards to CopyFileW with COPY_FILE_FAIL_IF_EXISTS. A progress routine, a cancel flag or any other flag is not modeled.
inline uint32_t copy_file_ex_w(Guest& g, Cpu& c) {
    const uint32_t progress = c.arg(2u), cancel = c.arg(4u), flags = c.arg(5u);
    if (progress != 0u || cancel != 0u || (flags & ~kCopyFailIfExists) != 0u) return not_implemented(g);
    return forward(g, c, "kernel32.dll", "CopyFileW", {c.arg(0u), c.arg(1u), flags & kCopyFailIfExists});
}

// No mailslot is created, so every handle is INVALID_HANDLE_VALUE.
inline uint32_t create_mailslot_a(Guest& g, Cpu& c) {
    std::string name;
    if (!read_ansi(g.mem, c.arg(0u), kMaxPathChars, name)) return fail(g, kErrInvalidParameter, kFail);
    return not_implemented(g, kFail);
}

// The message is not shown. The process ends through ExitProcess(1), as a fatal exit ends it.
inline uint32_t fatal_app_exit_w(Guest& g, Cpu& c) { return forward(g, c, "kernel32.dll", "ExitProcess", {1u}); }

// No change notification is created, so every handle is INVALID_HANDLE_VALUE.
inline uint32_t find_first_change_notification_a(Guest& g, Cpu& c) {
    std::string path;
    if (!read_ansi(g.mem, c.arg(0u), kMaxPathChars, path)) return fail(g, kErrInvalidParameter, kFail);
    return not_implemented(g, kFail);
}

// Sizes are not read from the file system here, so a valid path is not implemented.
inline uint32_t get_compressed_file_size_a(Guest& g, Cpu& c) {
    std::string path;
    if (!read_ansi(g.mem, c.arg(0u), kMaxPathChars, path)) return fail(g, kErrInvalidParameter, kFail);
    return not_implemented(g, kFail);
}

// No mailslot handle exists, so every handle is ERROR_INVALID_HANDLE.
inline uint32_t get_mailslot_info(Guest& g) { return bad_handle(g); }

// No number format is formatted here, so a valid value string is not implemented.
inline uint32_t get_number_format_w(Guest& g, Cpu& c) {
    std::u16string value;
    if (read_wide(g.mem, c.arg(2u), kMaxTextChars, value) != WideText::ok) return fail(g, kErrInvalidParameter);
    return not_implemented(g);
}

// The profile file is not read, so the default string is returned, as GetProfileStringA does here. It is cut to size - 1 units and
// NUL-terminated. A string that cannot be read or a buffer that cannot be written is ERROR_NOACCESS.
inline uint32_t get_profile_string_w(Guest& g, Cpu& c) {
    const uint32_t app = c.arg(0u), key = c.arg(1u), def = c.arg(2u), buf = c.arg(3u), size = c.arg(4u);
    std::u16string text, scratch;
    if (app != 0u && read_wide(g.mem, app, kMaxTextChars, scratch) != WideText::ok) return fail(g, kErrNoAccess);
    if (key != 0u && read_wide(g.mem, key, kMaxTextChars, scratch) != WideText::ok) return fail(g, kErrNoAccess);
    if (def != 0u && read_wide(g.mem, def, kMaxTextChars, text) != WideText::ok) return fail(g, kErrNoAccess);
    if (size == 0u) return 0u;
    const uint32_t copy = static_cast<uint32_t>(std::min<size_t>(text.size(), size_t(size - 1u)));
    if (!writable(g.mem, buf, (copy + 1u) * 2u)) return fail(g, kErrNoAccess);
    for (uint32_t i = 0u; i < copy; ++i) g.mem.w(addr_add(buf, 2u * i), static_cast<uint32_t>(text[i]), 2u);
    g.mem.w(addr_add(buf, 2u * copy), 0u, 2u);
    return copy;
}

// Locks need a file this host has opened. A valid lock is not implemented, since byte-range locks are not modeled.
inline uint32_t lock_file_ex(Guest& g, Cpu& c) {
    if (g.file_handles.count(c.arg(0u)) == 0u) return bad_handle(g);
    if (!readable(g.mem, c.arg(5u), kOverlappedBytes)) return fail(g, kErrInvalidParameter);
    return not_implemented(g);
}

// NULL or an empty string clears the extra search directory. Any other is recorded for the bare-name DLL search in load_guest_dll,
// which only follows it when it lies inside the app root. A character outside ASCII becomes '?', which no search accepts.
inline uint32_t set_dll_directory_w(Guest& g, Cpu& c) {
    if (c.arg(0u) == 0u) { g.dll_directory.clear(); return 1u; }
    std::u16string dir;
    if (read_wide(g.mem, c.arg(0u), kMaxPathChars, dir) != WideText::ok) return fail(g, kErrInvalidParameter);
    g.dll_directory.clear();
    for (char16_t ch : dir) g.dll_directory.push_back(ch < 0x80 ? char(ch) : '?');
    return 1u;
}

// The flags are the two handle flags. A handle this host holds as a file is not implemented, and any other handle is invalid.
inline uint32_t set_handle_information(Guest& g, Cpu& c) {
    if (g.file_handles.count(c.arg(0u)) == 0u) return bad_handle(g);
    if ((c.arg(1u) & ~kHandleFlagsMask) != 0u) return fail(g, kErrInvalidParameter);
    return not_implemented(g);
}

// LCID 0 is not a locale. Any other is not implemented, since the thread locale is not changed here.
inline uint32_t set_thread_locale(Guest& g, Cpu& c) {
    if (c.arg(0u) == 0u) return fail(g, kErrInvalidParameter);
    return not_implemented(g);
}

// The profile file is not written. Each string that is given must be readable.
inline uint32_t write_profile_string_w(Guest& g, Cpu& c) {
    std::u16string text;
    for (unsigned i = 0u; i < 3u; ++i) {
        if (c.arg(i) != 0u && read_wide(g.mem, c.arg(i), kMaxTextChars, text) != WideText::ok) return fail(g, kErrInvalidParameter);
    }
    return not_implemented(g);
}

// _llseek is SetFilePointer with a NULL high word. The origin is 0, 1 or 2, and anything else is ERROR_INVALID_PARAMETER.
inline uint32_t llseek(Guest& g, Cpu& c) {
    if (c.arg(2u) > 2u) return fail(g, kErrInvalidParameter, kFail);
    return forward(g, c, "kernel32.dll", "SetFilePointer", {c.arg(0u), c.arg(1u), 0u, c.arg(2u)}, kFail);
}

// _lopen is CreateFileA with the OF_ access bits, shared for read and write and opened only when it exists. OF_READWRITE is 2.
// Bits outside the access and share bits are ERROR_INVALID_PARAMETER.
inline uint32_t lopen(Guest& g, Cpu& c) {
    const uint32_t path = c.arg(0u), mode = c.arg(1u);
    std::string text;
    if (!read_ansi(g.mem, path, kMaxPathChars, text)) return fail(g, kErrInvalidParameter, kFail);
    const uint32_t access_mode = mode & 0x3u;
    if (access_mode == 3u || (mode & ~kOfKnownBits) != 0u) return fail(g, kErrInvalidParameter, kFail);
    const uint32_t access = access_mode == 0u ? kGenericRead : access_mode == 1u ? kGenericWrite : (kGenericRead | kGenericWrite);
    return forward(g, c, "kernel32.dll", "CreateFileA",
                   {path, access, kFileShareReadWrite, 0u, kOpenExisting, kFileAttributeNormal, 0u}, kFail);
}

// _lread and _lwrite are ReadFile and WriteFile. The byte count comes back through a dword in the guest heap, since ReadFile and
// WriteFile report it that way. A failed call is -1 with the error the forwarded call set.
inline uint32_t hfile_transfer(Guest& g, Cpu& c, const char* api, bool reading) {
    const uint32_t h = c.arg(0u), buf = c.arg(1u), count = c.arg(2u);
    if (count != 0u && !(reading ? writable(g.mem, buf, count) : readable(g.mem, buf, count))) {
        return fail(g, kErrInvalidParameter, kFail);
    }
    const uint32_t done = g.heap.try_alloc(4u);
    if (done == 0u) return fail(g, kErrNotEnoughMemory, kFail);
    g.mem.w32(done, 0u);
    const auto ret = call_route(g, c, "kernel32.dll", api, {h, buf, count, done, 0u});
    const uint32_t moved = g.mem.r32(done);
    g.heap.release(done);
    if (!ret) return fail(g, kErrCallNotImplemented, kFail);
    if (*ret == 0u) return kFail;
    return moved;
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

// The source is read first. The result and its NUL must fit in a writable destination, and a result of MAX_PATH characters or more
// is refused.
inline uint32_t path_canonicalize_w(Guest& g, Cpu& c) {
    const uint32_t dst = c.arg(0u), src = c.arg(1u);
    std::u16string text;
    if (read_wide(g.mem, src, kMaxPathChars, text) != WideText::ok) return fail(g, kErrInvalidParameter);
    const std::u16string out = canonicalize_path(text);
    if (out.size() >= kMaxPathChars) return fail(g, kErrInvalidParameter);
    if (dst == 0u || !writable(g.mem, dst, static_cast<uint32_t>((out.size() + 1u) * 2u))) return fail(g, kErrInvalidParameter);
    for (size_t i = 0u; i < out.size(); ++i) g.mem.w(addr_add(dst, 2u * i), static_cast<uint32_t>(out[i]), 2u);
    g.mem.w(addr_add(dst, 2u * out.size()), 0u, 2u);
    return 1u;
}

// The index of the file name: the character after the last separator that is followed by a character other than a separator. A
// backslash, a slash or a colon is a separator. A path with none is 0.
inline size_t last_name_start(const std::u16string& s) {
    size_t last = 0u;
    for (size_t i = 0u; i + 1u < s.size(); ++i) {
        const char16_t ch = s[i], next = s[i + 1u];
        const bool separator = ch == u'\\' || ch == u'/' || ch == u':';
        if (separator && next != u'\\' && next != u'/') last = i + 1u;
    }
    return last;
}

// The file name is moved to the start of the buffer. The buffer must be writable, and a path with no name is left as it is.
inline uint32_t path_strip_path_w(Guest& g, Cpu& c) {
    const uint32_t path = c.arg(0u);
    std::u16string text;
    if (read_wide(g.mem, path, kMaxTextChars, text) != WideText::ok) return 0u;
    const size_t start = last_name_start(text);
    if (start == 0u) return 0u;
    const uint32_t units = static_cast<uint32_t>(text.size() - start);
    if (!writable(g.mem, path, (units + 1u) * 2u)) return 0u;
    for (uint32_t i = 0u; i < units; ++i) g.mem.w(addr_add(path, 2u * i), static_cast<uint32_t>(text[start + i]), 2u);
    g.mem.w(addr_add(path, 2u * units), 0u, 2u);
    return 0u;
}

// SHDeleteKey deletes a registry tree, which is not modeled. A NULL or unreadable subkey is ERROR_INVALID_PARAMETER, and a valid one
// is ERROR_CALL_NOT_IMPLEMENTED. Both are returned as the LSTATUS, not through GetLastError.
inline uint32_t sh_delete_key_a(Guest& g, Cpu& c) {
    std::string subkey;
    if (!read_ansi(g.mem, c.arg(1u), kMaxTextChars, subkey)) return kErrInvalidParameter;
    return kErrCallNotImplemented;
}
inline uint32_t sh_delete_key_w(Guest& g, Cpu& c) {
    std::u16string subkey;
    if (read_wide(g.mem, c.arg(1u), kMaxTextChars, subkey) != WideText::ok) return kErrInvalidParameter;
    return kErrCallNotImplemented;
}

// ---- powrprof.dll ----

// The active scheme is always scheme 0, which is written to a writable PUINT. A NULL or unwritable pointer is FALSE.
inline uint32_t get_active_pwr_scheme(Guest& g, Cpu& c) {
    const uint32_t scheme = c.arg(0u);
    if (!writable(g.mem, scheme, 4u)) return fail(g, kErrInvalidParameter);
    g.mem.w32(scheme, 0u);
    return 1u;
}

// ---- x3daudio1_6.dll and x3daudio1_2.dll ----

// The instance block must be writable, and it is 20 bytes. The call forwards to the x3daudio1_7.dll route, which takes the same
// dwords. Unbound, it is E_NOTIMPL.
inline uint32_t x3daudio_initialize(Guest& g, Cpu& c) {
    if (!writable(g.mem, c.arg(2u), kX3DAudioHandleBytes)) return kHrInvalidArg;
    const auto ret = call_route(g, c, "x3daudio1_7.dll", "X3DAudioInitialize", {c.arg(0u), c.arg(1u), c.arg(2u)});
    return ret ? *ret : kHrNotImplemented;
}

// The calculation forwards to the x3daudio1_7.dll route, which has the same five dwords. Unbound, it does nothing, as the void
// function does.
inline uint32_t x3daudio_calculate(Guest& g, Cpu& c) {
    static_cast<void>(g);
    static_cast<void>(call_route(g, c, "x3daudio1_7.dll", "X3DAudioCalculate",
                                 {c.arg(0u), c.arg(1u), c.arg(2u), c.arg(3u), c.arg(4u)}));
    return 0u;
}

// ---- dbghelp.dll ----

// No symbol module is loaded, so no address has a line. A NULL or unwritable line or displacement is ERROR_INVALID_PARAMETER, and a
// valid request is ERROR_CALL_NOT_IMPLEMENTED. The address is DWORD64, two dwords, so the arguments are five dwords in all.
inline uint32_t sym_get_line_from_addr64(Guest& g, Cpu& c) {
    const uint32_t disp = c.arg(3u), line = c.arg(4u);
    if (disp != 0u && !writable(g.mem, disp, 4u)) return fail(g, kErrInvalidParameter);
    if (!writable(g.mem, line, kImagehlpLine64Bytes)) return fail(g, kErrInvalidParameter);
    return not_implemented(g);
}

// Names are not demangled. A name that begins with a decoration character (?, _ or @) is not implemented. Any other name is copied
// as it is, with its length returned. A buffer too small for it and its NUL is ERROR_INSUFFICIENT_BUFFER.
inline uint32_t undecorate_symbol_name(Guest& g, Cpu& c) {
    const uint32_t out = c.arg(1u), size = c.arg(2u);
    std::string name;
    if (!read_ansi(g.mem, c.arg(0u), kMaxTextChars, name) || name.empty()) return fail(g, kErrInvalidParameter);
    if (name[0] == '?' || name[0] == '_' || name[0] == '@') return not_implemented(g);
    const uint32_t length = static_cast<uint32_t>(name.size());
    if (size <= length) return fail(g, kErrInsufficientBuffer);
    if (!writable(g.mem, out, length + 1u)) return fail(g, kErrInvalidParameter);
    g.mem.write_bytes(out, name.c_str(), length + 1u);
    return fail(g, 0u, length);
}

// ---- advapi32.dll ----

// No event source is issued. A NULL source is ERROR_INVALID_PARAMETER, and a valid one is not implemented.
inline uint32_t register_event_source_a(Guest& g, Cpu& c) {
    std::string server, source;
    if (c.arg(0u) != 0u && !read_ansi(g.mem, c.arg(0u), kMaxTextChars, server)) return fail(g, kErrInvalidParameter);
    if (!read_ansi(g.mem, c.arg(1u), kMaxTextChars, source)) return fail(g, kErrInvalidParameter);
    return not_implemented(g);
}

// No event source handle exists, so every handle is ERROR_INVALID_HANDLE.
inline uint32_t report_event_a(Guest& g) { return bad_handle(g); }

// No hash object is verified here. A NULL hash is NTE_BAD_HASH, and a valid one is not implemented.
inline uint32_t crypt_verify_signature_a(Guest& g, Cpu& c) {
    if (c.arg(0u) == 0u) return fail(g, kNteBadHash);
    return not_implemented(g);
}

struct Privilege {
    const char* name;
    uint32_t luid;
};
inline constexpr Privilege kPrivileges[] = {
    {"SeCreateTokenPrivilege", 2u}, {"SeAssignPrimaryTokenPrivilege", 3u}, {"SeLockMemoryPrivilege", 4u},
    {"SeIncreaseQuotaPrivilege", 5u}, {"SeMachineAccountPrivilege", 6u},
    {"SeTcbPrivilege", 7u}, {"SeSecurityPrivilege", 8u}, {"SeTakeOwnershipPrivilege", 9u}, {"SeLoadDriverPrivilege", 10u},
    {"SeSystemProfilePrivilege", 11u}, {"SeSystemtimePrivilege", 12u}, {"SeProfileSingleProcessPrivilege", 13u},
    {"SeIncreaseBasePriorityPrivilege", 14u}, {"SeCreatePagefilePrivilege", 15u}, {"SeCreatePermanentPrivilege", 16u},
    {"SeBackupPrivilege", 17u}, {"SeRestorePrivilege", 18u}, {"SeShutdownPrivilege", 19u}, {"SeDebugPrivilege", 20u},
    {"SeAuditPrivilege", 21u}, {"SeSystemEnvironmentPrivilege", 22u}, {"SeChangeNotifyPrivilege", 23u},
    {"SeRemoteShutdownPrivilege", 24u}, {"SeUndockPrivilege", 25u}, {"SeSyncAgentPrivilege", 26u},
    {"SeEnableDelegationPrivilege", 27u},
    {"SeManageVolumePrivilege", 28u}, {"SeImpersonatePrivilege", 29u}, {"SeCreateGlobalPrivilege", 30u},
    {"SeTrustedCredManAccessPrivilege", 31u}, {"SeRelabelPrivilege", 32u}, {"SeIncreaseWorkingSetPrivilege", 33u},
    {"SeTimeZonePrivilege", 34u}, {"SeCreateSymbolicLinkPrivilege", 35u}, {"SeDelegateSessionUserImpersonatePrivilege", 36u},
};

// The LUID of a privilege name, compared without case. 0 when the name is not a privilege.
inline uint32_t privilege_luid(const std::string& name) {
    const std::string key = fold_name(name);
    for (const Privilege& p : kPrivileges) {
        if (fold_name(p.name) == key) return p.luid;
    }
    return 0u;
}

// The local system is the empty name. Any other system is RPC_S_SERVER_UNAVAILABLE. The LUID is 8 bytes, high dword 0.
inline uint32_t lookup_privilege_value_a(Guest& g, Cpu& c) {
    const uint32_t system = c.arg(0u), luid = c.arg(2u);
    std::string system_name, name;
    if (system != 0u && !read_ansi(g.mem, system, kMaxTextChars, system_name)) return fail(g, kErrInvalidParameter);
    if (!read_ansi(g.mem, c.arg(1u), kMaxTextChars, name)) return fail(g, kErrNoSuchPrivilege);
    const uint32_t value = privilege_luid(name);
    if (value == 0u) return fail(g, kErrNoSuchPrivilege);
    if (!system_name.empty()) return fail(g, kErrRpcServerUnavailable);
    if (!writable(g.mem, luid, kLuidBytes)) return fail(g, kErrInvalidParameter);
    g.mem.w32(luid, value);
    g.mem.w32(addr_add(luid, 4u), 0u);
    return 1u;
}

// ---- dnsapi.dll ----

// No DNS query is answered. The result pointer is set to NULL when it is writable. A NULL name is ERROR_INVALID_PARAMETER, and a
// valid name is ERROR_CALL_NOT_IMPLEMENTED. Both are returned as the DNS status.
inline uint32_t dns_query_a(Guest& g, Cpu& c) {
    const uint32_t result = c.arg(4u);
    if (writable(g.mem, result, 4u)) g.mem.w32(result, 0u);
    std::string name;
    if (!read_ansi(g.mem, c.arg(0u), kMaxTextChars, name) || name.empty()) return kErrInvalidParameter;
    return kErrCallNotImplemented;
}

// DnsQuery_A never returns records, so there is nothing to free.
inline uint32_t dns_free() { return 0u; }

// ---- winhttp.dll ----

// The configuration is cleared: no auto-detect, no PAC URL and no proxy. The structure is 16 bytes. An unwritable pointer is
// ERROR_INVALID_PARAMETER.
inline uint32_t winhttp_get_ie_proxy_config(Guest& g, Cpu& c) {
    const uint32_t cfg = c.arg(0u);
    if (!writable(g.mem, cfg, kWinHttpProxyBytes)) return fail(g, kErrInvalidParameter);
    const uint8_t zeros[kWinHttpProxyBytes] = {};
    g.mem.write_bytes(cfg, zeros, kWinHttpProxyBytes);
    return 1u;
}

// ---- opengl32.dll ----

// A NULL context is ERROR_INVALID_HANDLE. A valid pair is not implemented, since share groups are not modeled.
inline uint32_t wgl_share_lists(Guest& g, Cpu& c) {
    if (c.arg(0u) == 0u || c.arg(1u) == 0u) return fail(g, kErrInvalidHandle);
    return not_implemented(g);
}

// ---- msimg32.dll ----

// The source and the destination are both DCs, and neither has a state model. A DC this host does not hold is ERROR_INVALID_HANDLE.
inline uint32_t transparent_blt(Guest& g, Cpu& c) {
    if (!dc_known(g, c.arg(0u)) || !dc_known(g, c.arg(5u))) return bad_handle(g);
    return not_implemented(g);
}

// ---- psapi.dll ----

// No mapped file name is answered. A NULL process is ERROR_INVALID_HANDLE, and any other is not implemented.
inline uint32_t get_mapped_file_name_w(Guest& g, Cpu& c) {
    if (c.arg(0u) == 0u) return bad_handle(g);
    return not_implemented(g);
}

// ---- ws2_32.dll ----

// The send side is shut down through the bound shutdown route with SD_SEND. The disconnect data buffer is not read.
inline uint32_t wsa_send_disconnect(Guest& g, Cpu& c) {
    return forward(g, c, "ws2_32.dll", "shutdown", {c.arg(0u), kSdSend}, kFail);
}

// ---- imm32.dll ----

// A window with no context is associated with no context. Any other context is ERROR_INVALID_HANDLE, since none exists here.
inline uint32_t imm_associate_context_ex(Guest& g, Cpu& c) {
    const uint32_t hwnd = c.arg(0u), himc = c.arg(1u), flags = c.arg(2u);
    if ((flags & ~kIaceKnownBits) != 0u) return fail(g, kErrInvalidParameter);
    if (!window_known(g, hwnd)) return fail(g, kErrInvalidWindow);
    if (himc != 0u) return fail(g, kErrInvalidHandle);
    return 1u;
}

// No IME context is created, so the call is not implemented and returns NULL.
inline uint32_t imm_create_context(Guest& g) { return not_implemented(g); }

// No context exists, so every context handle is ERROR_INVALID_HANDLE.
inline uint32_t imm_destroy_context(Guest& g) { return bad_handle(g); }

// ---- comdlg32.dll ----

// The common dialogs are not shown. A structure that cannot be read, or whose lStructSize is not its own size, is
// ERROR_INVALID_PARAMETER. Any other is not implemented, and returns FALSE.
inline uint32_t common_dialog(Guest& g, Cpu& c, uint32_t size) {
    const uint32_t p = c.arg(0u);
    if (!readable(g.mem, p, size) || g.mem.r32(p) != size) return fail(g, kErrInvalidParameter);
    return not_implemented(g);
}

// ---- shell32.dll ----

// Icons are not read from files. The icon outputs are cleared when they are writable. The result is -1, and the call is not
// implemented. A NULL or unreadable path is ERROR_INVALID_PARAMETER.
inline uint32_t extract_icon_ex_w(Guest& g, Cpu& c) {
    std::u16string path;
    if (read_wide(g.mem, c.arg(0u), kMaxPathChars, path) != WideText::ok) return fail(g, kErrInvalidParameter, kFail);
    for (unsigned i = 2u; i <= 3u; ++i) {
        if (writable(g.mem, c.arg(i), 4u)) g.mem.w32(c.arg(i), 0u);
    }
    return not_implemented(g, kFail);
}

// The tray is not modeled. An unknown message is ERROR_INVALID_PARAMETER, and so is a data block that cannot be read. A valid call is
// not implemented.
inline uint32_t shell_notify_icon_a(Guest& g, Cpu& c) {
    if (c.arg(0u) > kNimSetVersion) return fail(g, kErrInvalidParameter);
    if (!readable(g.mem, c.arg(1u), 4u)) return fail(g, kErrInvalidParameter);
    return not_implemented(g);
}

// No format enumerator is issued. The output is cleared when it is writable, and a count above kMaxFormats or an unreadable format
// array is E_INVALIDARG. A valid call is E_NOTIMPL.
inline uint32_t sh_create_std_enum_fmt_etc(Guest& g, Cpu& c) {
    const uint32_t count = c.arg(0u), formats = c.arg(1u), out = c.arg(2u);
    if (!writable(g.mem, out, 4u)) return kHrInvalidArg;
    g.mem.w32(out, 0u);
    if (count > kMaxFormats) return kHrInvalidArg;
    if (count != 0u && !readable(g.mem, formats, count * kFormatEtcBytes)) return kHrInvalidArg;
    return kHrNotImplemented;
}

// ---- winmm.dll ----

// No mixer device exists. A NULL or unreadable details pointer is MMSYSERR_INVALPARAM, and any other is MMSYSERR_NODRIVER.
inline uint32_t mixer_with_details(Guest& g, Cpu& c) {
    if (!readable(g.mem, c.arg(1u), 4u)) return kMmsysInvalParam;
    return kMmsysNoDriver;
}

// ---- ole32.dll ----

// The forwarded COM call needs an object. A NULL object is E_INVALIDARG, and any other is not implemented.
inline uint32_t co_lock_object_external(Cpu& c) {
    if (c.arg(0u) == 0u) return kHrInvalidArg;
    return kHrNotImplemented;
}

// A window with a drop target never exists here, since RegisterDragDrop is not implemented. An unknown window is
// DRAGDROP_E_INVALIDHWND, and a known one is DRAGDROP_E_NOTREGISTERED.
inline uint32_t revoke_drag_drop(Guest& g, Cpu& c) {
    if (!window_known(g, c.arg(0u))) return kHrDragInvalidHwnd;
    return kHrDragNotRegistered;
}

// No drag is run here. The effect is cleared when it is writable. A NULL data object or source is E_INVALIDARG, and any other is not
// implemented.
inline uint32_t do_drag_drop(Guest& g, Cpu& c) {
    const uint32_t data = c.arg(0u), source = c.arg(1u), effect = c.arg(3u);
    if (writable(g.mem, effect, 4u)) g.mem.w32(effect, 0u);
    if (data == 0u || source == 0u) return kHrInvalidArg;
    return kHrNotImplemented;
}

// Nothing is ever set on the OLE clipboard, so there is nothing to flush and the call succeeds.
inline uint32_t ole_flush_clipboard() { return kHrOk; }

// The output is cleared when it is writable. An unwritable output is E_INVALIDARG, and a valid one is not implemented.
inline uint32_t ole_get_clipboard(Guest& g, Cpu& c) {
    const uint32_t out = c.arg(0u);
    if (!writable(g.mem, out, 4u)) return kHrInvalidArg;
    g.mem.w32(out, 0u);
    return kHrNotImplemented;
}

// A NULL object is E_INVALIDARG, and any other is not implemented.
inline uint32_t ole_run(Cpu& c) {
    if (c.arg(0u) == 0u) return kHrInvalidArg;
    return kHrNotImplemented;
}

// The OLE clipboard is not modeled, so the call is not implemented.
inline uint32_t ole_set_clipboard() { return kHrNotImplemented; }

// ---- secur32.dll ----

// No security package is installed, so every package name is SEC_E_SECPKG_NOT_FOUND. The credential handle is cleared when it is
// writable.
inline uint32_t acquire_credentials_handle_a(Guest& g, Cpu& c) {
    const uint32_t handle = c.arg(7u);
    if (writable(g.mem, handle, kCredHandleBytes)) {
        g.mem.w32(handle, 0u);
        g.mem.w32(addr_add(handle, 4u), 0u);
    }
    return kSecSecPkgNotFound;
}

// No security context or credential handle is ever issued, so every handle is SEC_E_INVALID_HANDLE.
inline uint32_t sec_invalid_handle() { return kSecInvalidHandle; }

// FreeContextBuffer with NULL does nothing. A non-NULL buffer was not issued by this host, so it is SEC_E_INVALID_HANDLE.
inline uint32_t free_context_buffer(Cpu& c) { return c.arg(0u) == 0u ? kSecOk : kSecInvalidHandle; }

// ---- wininet.dll ----

// No network session or request handle is ever issued. A NULL handle is ERROR_INVALID_HANDLE, and any other is
// ERROR_INTERNET_CANNOT_CONNECT.
inline uint32_t no_connection(Guest& g, uint32_t handle, uint32_t value = 0u) {
    return fail(g, handle != 0u ? kErrInternetCannotConnect : kErrInvalidHandle, value);
}

// No cookie is stored, so the lookup finds none. The size is set to 0, and the error is ERROR_NO_MORE_ITEMS. A NULL or unreadable URL and
// an unwritable size are ERROR_INVALID_PARAMETER.
inline uint32_t internet_get_cookie_a(Guest& g, Cpu& c) {
    std::string url;
    const uint32_t size = c.arg(3u);
    if (!read_ansi(g.mem, c.arg(0u), kMaxTextChars, url)) return fail(g, kErrInvalidParameter);
    if (!writable(g.mem, size, 4u)) return fail(g, kErrInvalidParameter);
    g.mem.w32(size, 0u);
    return fail(g, kErrNoMoreItems);
}

// No cookie is stored here. A NULL or unreadable URL is ERROR_INVALID_PARAMETER, and a valid one is not implemented.
inline uint32_t internet_set_cookie_a(Guest& g, Cpu& c) {
    std::string url;
    if (!read_ansi(g.mem, c.arg(0u), kMaxTextChars, url)) return fail(g, kErrInvalidParameter);
    return not_implemented(g);
}

// No read handle is ever issued, so every handle is ERROR_INVALID_HANDLE.
inline uint32_t internet_read_file_ex_a(Guest& g) { return bad_handle(g); }

// A non-NULL buffer must be readable for its length. A valid option is not implemented.
inline uint32_t internet_set_option_w(Guest& g, Cpu& c) {
    const uint32_t buf = c.arg(2u), len = c.arg(3u);
    if (buf != 0u && len != 0u && !readable(g.mem, buf, len)) return fail(g, kErrInvalidParameter);
    return not_implemented(g);
}

// ---- user32.dll ----

// No menu exists, so every menu is ERROR_INVALID_MENU_HANDLE.
inline uint32_t no_menu(Guest& g) { return fail(g, kErrInvalidMenu); }

// An MDI child is handled by DefWindowProcW, since no MDI client is modeled. An unknown window is ERROR_INVALID_WINDOW_HANDLE.
inline uint32_t def_mdi_child_proc_w(Guest& g, Cpu& c) {
    const uint32_t hwnd = c.arg(0u);
    if (!window_known(g, hwnd)) return fail(g, kErrInvalidWindow);
    return forward(g, c, "user32.dll", "DefWindowProcW", {hwnd, c.arg(1u), c.arg(2u), c.arg(3u)});
}

// No desktop exists, so no thread has one, and the call is not implemented.
inline uint32_t get_thread_desktop(Guest& g) { return not_implemented(g); }

// No desktop or window station exists, so every handle is ERROR_INVALID_HANDLE.
inline uint32_t bad_user_object(Guest& g) { return bad_handle(g); }

// The format is the wide printf of the wave 11 routes. The output is the length in characters, and -1 when it fails or the output
// cannot be written.
inline uint32_t wvsprintf_w(Guest& g, Cpu& c) {
    const uint32_t out = c.arg(0u), fmt = c.arg(1u), ap = c.arg(2u);
    std::u16string text;
    if (!wformat(g, fmt, ap, text)) return kFail;
    const uint32_t length = static_cast<uint32_t>(text.size());
    if (out == 0u || !writable(g.mem, out, (length + 1u) * 2u)) return kFail;
    for (uint32_t i = 0u; i < length; ++i) g.mem.w(addr_add(out, 2u * i), static_cast<uint32_t>(text[i]), 2u);
    g.mem.w(addr_add(out, 2u * length), 0u, 2u);
    return length;
}

// No desktop is opened. A NULL name is ERROR_INVALID_PARAMETER, and a valid one is not implemented.
inline uint32_t open_desktop_a(Guest& g, Cpu& c) {
    std::string name;
    if (!read_ansi(g.mem, c.arg(0u), kMaxTextChars, name)) return fail(g, kErrInvalidParameter);
    return not_implemented(g);
}

// No desktop exists, so every desktop handle is ERROR_INVALID_HANDLE.
inline uint32_t bad_desktop(Guest& g) { return bad_handle(g); }

// A top-level search forwards to FindWindowW. A parent or a child is not modeled, so a known parent or any child is not implemented,
// and an unknown parent is ERROR_INVALID_WINDOW_HANDLE.
inline uint32_t find_window_ex_w(Guest& g, Cpu& c) {
    const uint32_t parent = c.arg(0u), child = c.arg(1u);
    if (parent != 0u && !window_known(g, parent)) return fail(g, kErrInvalidWindow);
    if (parent != 0u || child != 0u) return not_implemented(g);
    return forward(g, c, "user32.dll", "FindWindowW", {c.arg(2u), c.arg(3u)});
}

// The clipboard never holds a format, so the enumeration is empty.
inline uint32_t enum_clipboard_formats() { return 0u; }

// CloseWindow minimizes the window through ShowWindow. The result is TRUE when the route is bound, whatever the previous state was.
inline uint32_t close_window(Guest& g, Cpu& c) {
    const uint32_t hwnd = c.arg(0u);
    if (!window_known(g, hwnd)) return fail(g, kErrInvalidWindow);
    if (!call_route(g, c, "user32.dll", "ShowWindow", {hwnd, kSwMinimize})) return not_implemented(g);
    return 1u;
}

// No shutdown, logoff or reboot is performed. A valid call is not implemented.
inline uint32_t exit_windows_ex(Guest& g) { return not_implemented(g); }

// No IME exists to enable, so the call is not implemented.
inline uint32_t winnls_enable_ime(Guest& g) { return not_implemented(g); }

// ---- ws2_32, shell32 ordinal and misc ----

}  // namespace wave12

// Registers the 99 route names with their slot counts and calling conventions. Names that are already bound are skipped, and so
// is the shell32 ordinal when it is mapped already.
inline void register_wave12_routes(Guest& g) {
    using wave12::bind_route;
    auto atoms = std::make_shared<wave12::AtomTable>();
    auto formats = std::make_shared<wave12::FormatTable>();
    // kernel32.dll (26)
    bind_route(g, Conv::Stdcall, "kernel32.dll", "FindAtomA", 1u, [&g, atoms](Cpu& c) -> uint32_t { return wave12::find_atom_a(g, c, *atoms); });
    bind_route(g, Conv::Stdcall, "kernel32.dll", "AddAtomA", 1u, [&g, atoms](Cpu& c) -> uint32_t { return wave12::add_atom_a(g, c, *atoms); });
    bind_route(g, Conv::Stdcall, "kernel32.dll", "GetAtomNameA", 3u, [&g, atoms](Cpu& c) -> uint32_t { return wave12::get_atom_name_a(g, c, *atoms); });
    bind_route(g, Conv::Stdcall, "kernel32.dll", "DeleteAtom", 1u, [&g, atoms](Cpu& c) -> uint32_t { return wave12::delete_atom(g, c, *atoms); });
    bind_route(g, Conv::Stdcall, "kernel32.dll", "GetComputerNameW", 2u, [&g](Cpu& c) -> uint32_t { return wave12::get_computer_name_w(g, c); });
    bind_route(g, Conv::Stdcall, "kernel32.dll", "FlushConsoleInputBuffer", 1u, [&g](Cpu&) -> uint32_t { return wave12::flush_console_input_buffer(g); });
    bind_route(g, Conv::Stdcall, "kernel32.dll", "GetNumaNodeProcessorMask", 2u, [&g](Cpu& c) -> uint32_t { return wave12::get_numa_node_processor_mask(g, c); });
    bind_route(g, Conv::Stdcall, "kernel32.dll", "ReplaceFileW", 6u, [&g](Cpu& c) -> uint32_t { return wave12::replace_file_w(g, c); });
    bind_route(g, Conv::Stdcall, "kernel32.dll", "CopyFileExW", 6u, [&g](Cpu& c) -> uint32_t { return wave12::copy_file_ex_w(g, c); });
    bind_route(g, Conv::Stdcall, "kernel32.dll", "CreateMailslotA", 4u, [&g](Cpu& c) -> uint32_t { return wave12::create_mailslot_a(g, c); });
    bind_route(g, Conv::Stdcall, "kernel32.dll", "FatalAppExitW", 2u, [&g](Cpu& c) -> uint32_t { return wave12::fatal_app_exit_w(g, c); });
    bind_route(g, Conv::Stdcall, "kernel32.dll", "FindFirstChangeNotificationA", 3u, [&g](Cpu& c) -> uint32_t { return wave12::find_first_change_notification_a(g, c); });
    bind_route(g, Conv::Stdcall, "kernel32.dll", "GetCompressedFileSizeA", 2u, [&g](Cpu& c) -> uint32_t { return wave12::get_compressed_file_size_a(g, c); });
    bind_route(g, Conv::Stdcall, "kernel32.dll", "GetMailslotInfo", 5u, [&g](Cpu&) -> uint32_t { return wave12::get_mailslot_info(g); });
    bind_route(g, Conv::Stdcall, "kernel32.dll", "GetNumaProcessorNode", 2u, [&g](Cpu& c) -> uint32_t { return wave12::get_numa_processor_node(g, c); });
    bind_route(g, Conv::Stdcall, "kernel32.dll", "GetNumberFormatW", 6u, [&g](Cpu& c) -> uint32_t { return wave12::get_number_format_w(g, c); });
    bind_route(g, Conv::Stdcall, "kernel32.dll", "GetProfileStringW", 5u, [&g](Cpu& c) -> uint32_t { return wave12::get_profile_string_w(g, c); });
    bind_route(g, Conv::Stdcall, "kernel32.dll", "LockFileEx", 6u, [&g](Cpu& c) -> uint32_t { return wave12::lock_file_ex(g, c); });
    bind_route(g, Conv::Stdcall, "kernel32.dll", "SetDllDirectoryW", 1u, [&g](Cpu& c) -> uint32_t { return wave12::set_dll_directory_w(g, c); });
    bind_route(g, Conv::Stdcall, "kernel32.dll", "SetHandleInformation", 3u, [&g](Cpu& c) -> uint32_t { return wave12::set_handle_information(g, c); });
    bind_route(g, Conv::Stdcall, "kernel32.dll", "SetThreadLocale", 1u, [&g](Cpu& c) -> uint32_t { return wave12::set_thread_locale(g, c); });
    bind_route(g, Conv::Stdcall, "kernel32.dll", "WriteProfileStringW", 3u, [&g](Cpu& c) -> uint32_t { return wave12::write_profile_string_w(g, c); });
    bind_route(g, Conv::Stdcall, "kernel32.dll", "_llseek", 3u, [&g](Cpu& c) -> uint32_t { return wave12::llseek(g, c); });
    bind_route(g, Conv::Stdcall, "kernel32.dll", "_lopen", 2u, [&g](Cpu& c) -> uint32_t { return wave12::lopen(g, c); });
    bind_route(g, Conv::Stdcall, "kernel32.dll", "_lread", 3u, [&g](Cpu& c) -> uint32_t { return wave12::hfile_transfer(g, c, "ReadFile", true); });
    bind_route(g, Conv::Stdcall, "kernel32.dll", "_lwrite", 3u, [&g](Cpu& c) -> uint32_t { return wave12::hfile_transfer(g, c, "WriteFile", false); });
    // shlwapi.dll (4)
    bind_route(g, Conv::Stdcall, "shlwapi.dll", "PathCanonicalizeW", 2u, [&g](Cpu& c) -> uint32_t { return wave12::path_canonicalize_w(g, c); });
    bind_route(g, Conv::Stdcall, "shlwapi.dll", "PathStripPathW", 1u, [&g](Cpu& c) -> uint32_t { return wave12::path_strip_path_w(g, c); });
    bind_route(g, Conv::Stdcall, "shlwapi.dll", "SHDeleteKeyA", 2u, [&g](Cpu& c) -> uint32_t { return wave12::sh_delete_key_a(g, c); });
    bind_route(g, Conv::Stdcall, "shlwapi.dll", "SHDeleteKeyW", 2u, [&g](Cpu& c) -> uint32_t { return wave12::sh_delete_key_w(g, c); });
    // powrprof.dll (1)
    bind_route(g, Conv::Stdcall, "powrprof.dll", "GetActivePwrScheme", 1u, [&g](Cpu& c) -> uint32_t { return wave12::get_active_pwr_scheme(g, c); });
    // x3daudio1_6.dll (2, cdecl, forwarded to x3daudio1_7)
    bind_route(g, Conv::Cdecl, "x3daudio1_6.dll", "X3DAudioInitialize", 3u, [&g](Cpu& c) -> uint32_t { return wave12::x3daudio_initialize(g, c); });
    bind_route(g, Conv::Cdecl, "x3daudio1_6.dll", "X3DAudioCalculate", 5u, [&g](Cpu& c) -> uint32_t { return wave12::x3daudio_calculate(g, c); });
    // x3daudio1_2.dll (2, decorated stdcall, forwarded to x3daudio1_7)
    bind_route(g, Conv::Stdcall, "x3daudio1_2.dll", "_X3DAudioInitialize@12", 3u, [&g](Cpu& c) -> uint32_t { return wave12::x3daudio_initialize(g, c); });
    bind_route(g, Conv::Stdcall, "x3daudio1_2.dll", "_X3DAudioCalculate@20", 5u, [&g](Cpu& c) -> uint32_t { return wave12::x3daudio_calculate(g, c); });
    // dbghelp.dll (2)
    bind_route(g, Conv::Stdcall, "dbghelp.dll", "SymGetLineFromAddr64", 5u, [&g](Cpu& c) -> uint32_t { return wave12::sym_get_line_from_addr64(g, c); });
    bind_route(g, Conv::Stdcall, "dbghelp.dll", "UnDecorateSymbolName", 4u, [&g](Cpu& c) -> uint32_t { return wave12::undecorate_symbol_name(g, c); });
    // advapi32.dll (4)
    bind_route(g, Conv::Stdcall, "advapi32.dll", "RegisterEventSourceA", 2u, [&g](Cpu& c) -> uint32_t { return wave12::register_event_source_a(g, c); });
    bind_route(g, Conv::Stdcall, "advapi32.dll", "ReportEventA", 9u, [&g](Cpu&) -> uint32_t { return wave12::report_event_a(g); });
    bind_route(g, Conv::Stdcall, "advapi32.dll", "CryptVerifySignatureA", 6u, [&g](Cpu& c) -> uint32_t { return wave12::crypt_verify_signature_a(g, c); });
    bind_route(g, Conv::Stdcall, "advapi32.dll", "LookupPrivilegeValueA", 3u, [&g](Cpu& c) -> uint32_t { return wave12::lookup_privilege_value_a(g, c); });
    // dnsapi.dll (2)
    bind_route(g, Conv::Stdcall, "dnsapi.dll", "DnsQuery_A", 6u, [&g](Cpu& c) -> uint32_t { return wave12::dns_query_a(g, c); });
    bind_route(g, Conv::Stdcall, "dnsapi.dll", "DnsFree", 2u, [](Cpu&) -> uint32_t { return wave12::dns_free(); });
    // winhttp.dll (1)
    bind_route(g, Conv::Stdcall, "winhttp.dll", "WinHttpGetIEProxyConfigForCurrentUser", 1u, [&g](Cpu& c) -> uint32_t { return wave12::winhttp_get_ie_proxy_config(g, c); });
    // opengl32.dll (1)
    bind_route(g, Conv::Stdcall, "opengl32.dll", "wglShareLists", 2u, [&g](Cpu& c) -> uint32_t { return wave12::wgl_share_lists(g, c); });
    // msimg32.dll (1)
    bind_route(g, Conv::Stdcall, "msimg32.dll", "TransparentBlt", 11u, [&g](Cpu& c) -> uint32_t { return wave12::transparent_blt(g, c); });
    // psapi.dll (1)
    bind_route(g, Conv::Stdcall, "psapi.dll", "GetMappedFileNameW", 4u, [&g](Cpu& c) -> uint32_t { return wave12::get_mapped_file_name_w(g, c); });
    // ws2_32.dll (1)
    bind_route(g, Conv::Stdcall, "ws2_32.dll", "WSASendDisconnect", 2u, [&g](Cpu& c) -> uint32_t { return wave12::wsa_send_disconnect(g, c); });
    // imm32.dll (3)
    bind_route(g, Conv::Stdcall, "imm32.dll", "ImmAssociateContextEx", 3u, [&g](Cpu& c) -> uint32_t { return wave12::imm_associate_context_ex(g, c); });
    bind_route(g, Conv::Stdcall, "imm32.dll", "ImmCreateContext", 0u, [&g](Cpu&) -> uint32_t { return wave12::imm_create_context(g); });
    bind_route(g, Conv::Stdcall, "imm32.dll", "ImmDestroyContext", 1u, [&g](Cpu&) -> uint32_t { return wave12::imm_destroy_context(g); });
    // comdlg32.dll (3)
    bind_route(g, Conv::Stdcall, "comdlg32.dll", "ChooseColorW", 1u, [&g](Cpu& c) -> uint32_t { return wave12::common_dialog(g, c, wave12::kChooseColorBytes); });
    bind_route(g, Conv::Stdcall, "comdlg32.dll", "ChooseFontW", 1u, [&g](Cpu& c) -> uint32_t { return wave12::common_dialog(g, c, wave12::kChooseFontBytes); });
    bind_route(g, Conv::Stdcall, "comdlg32.dll", "PrintDlgW", 1u, [&g](Cpu& c) -> uint32_t { return wave12::common_dialog(g, c, wave12::kPrintDlgBytes); });
    // shell32.dll (3, and ordinal 74)
    bind_route(g, Conv::Stdcall, "shell32.dll", "ExtractIconExW", 5u, [&g](Cpu& c) -> uint32_t { return wave12::extract_icon_ex_w(g, c); });
    bind_route(g, Conv::Stdcall, "shell32.dll", "Shell_NotifyIconA", 2u, [&g](Cpu& c) -> uint32_t { return wave12::shell_notify_icon_a(g, c); });
    bind_route(g, Conv::Stdcall, "shell32.dll", "SHCreateStdEnumFmtEtc", 3u, [&g](Cpu& c) -> uint32_t { return wave12::sh_create_std_enum_fmt_etc(g, c); });
    if (g.reg.ordinals.count({std::string("shell32.dll"), static_cast<uint16_t>(74u)}) == 0u) {
        g.reg.add_ordinal("shell32.dll", static_cast<uint16_t>(74u), "SHCreateStdEnumFmtEtc");
    }
    // winmm.dll (3)
    bind_route(g, Conv::Stdcall, "winmm.dll", "mixerGetControlDetailsW", 3u, [&g](Cpu& c) -> uint32_t { return wave12::mixer_with_details(g, c); });
    bind_route(g, Conv::Stdcall, "winmm.dll", "mixerGetLineControlsW", 3u, [&g](Cpu& c) -> uint32_t { return wave12::mixer_with_details(g, c); });
    bind_route(g, Conv::Stdcall, "winmm.dll", "mixerGetLineInfoW", 3u, [&g](Cpu& c) -> uint32_t { return wave12::mixer_with_details(g, c); });
    // ole32.dll (7)
    bind_route(g, Conv::Stdcall, "ole32.dll", "CoLockObjectExternal", 3u, [](Cpu& c) -> uint32_t { return wave12::co_lock_object_external(c); });
    bind_route(g, Conv::Stdcall, "ole32.dll", "RevokeDragDrop", 1u, [&g](Cpu& c) -> uint32_t { return wave12::revoke_drag_drop(g, c); });
    bind_route(g, Conv::Stdcall, "ole32.dll", "DoDragDrop", 4u, [&g](Cpu& c) -> uint32_t { return wave12::do_drag_drop(g, c); });
    bind_route(g, Conv::Stdcall, "ole32.dll", "OleFlushClipboard", 0u, [](Cpu&) -> uint32_t { return wave12::ole_flush_clipboard(); });
    bind_route(g, Conv::Stdcall, "ole32.dll", "OleGetClipboard", 1u, [&g](Cpu& c) -> uint32_t { return wave12::ole_get_clipboard(g, c); });
    bind_route(g, Conv::Stdcall, "ole32.dll", "OleRun", 1u, [](Cpu& c) -> uint32_t { return wave12::ole_run(c); });
    bind_route(g, Conv::Stdcall, "ole32.dll", "OleSetClipboard", 1u, [](Cpu&) -> uint32_t { return wave12::ole_set_clipboard(); });
    // secur32.dll (7)
    bind_route(g, Conv::Stdcall, "secur32.dll", "AcquireCredentialsHandleA", 9u, [&g](Cpu& c) -> uint32_t { return wave12::acquire_credentials_handle_a(g, c); });
    bind_route(g, Conv::Stdcall, "secur32.dll", "ApplyControlToken", 2u, [](Cpu&) -> uint32_t { return wave12::sec_invalid_handle(); });
    bind_route(g, Conv::Stdcall, "secur32.dll", "DecryptMessage", 4u, [](Cpu&) -> uint32_t { return wave12::sec_invalid_handle(); });
    bind_route(g, Conv::Stdcall, "secur32.dll", "DeleteSecurityContext", 1u, [](Cpu&) -> uint32_t { return wave12::sec_invalid_handle(); });
    bind_route(g, Conv::Stdcall, "secur32.dll", "EncryptMessage", 4u, [](Cpu&) -> uint32_t { return wave12::sec_invalid_handle(); });
    bind_route(g, Conv::Stdcall, "secur32.dll", "FreeContextBuffer", 1u, [](Cpu& c) -> uint32_t { return wave12::free_context_buffer(c); });
    bind_route(g, Conv::Stdcall, "secur32.dll", "FreeCredentialsHandle", 1u, [](Cpu&) -> uint32_t { return wave12::sec_invalid_handle(); });
    // wininet.dll (8)
    bind_route(g, Conv::Stdcall, "wininet.dll", "HttpOpenRequestW", 8u, [&g](Cpu& c) -> uint32_t { return wave12::no_connection(g, c.arg(0u)); });
    bind_route(g, Conv::Stdcall, "wininet.dll", "HttpQueryInfoW", 5u, [&g](Cpu& c) -> uint32_t { return wave12::no_connection(g, c.arg(0u)); });
    bind_route(g, Conv::Stdcall, "wininet.dll", "HttpSendRequestW", 5u, [&g](Cpu& c) -> uint32_t { return wave12::no_connection(g, c.arg(0u)); });
    bind_route(g, Conv::Stdcall, "wininet.dll", "InternetConnectW", 8u, [&g](Cpu& c) -> uint32_t { return wave12::no_connection(g, c.arg(0u)); });
    bind_route(g, Conv::Stdcall, "wininet.dll", "InternetGetCookieA", 4u, [&g](Cpu& c) -> uint32_t { return wave12::internet_get_cookie_a(g, c); });
    bind_route(g, Conv::Stdcall, "wininet.dll", "InternetReadFileExA", 4u, [&g](Cpu&) -> uint32_t { return wave12::internet_read_file_ex_a(g); });
    bind_route(g, Conv::Stdcall, "wininet.dll", "InternetSetCookieA", 3u, [&g](Cpu& c) -> uint32_t { return wave12::internet_set_cookie_a(g, c); });
    bind_route(g, Conv::Stdcall, "wininet.dll", "InternetSetOptionW", 4u, [&g](Cpu& c) -> uint32_t { return wave12::internet_set_option_w(g, c); });
    // user32.dll (17)
    bind_route(g, Conv::Stdcall, "user32.dll", "CheckMenuRadioItem", 5u, [&g](Cpu&) -> uint32_t { return wave12::no_menu(g); });
    bind_route(g, Conv::Stdcall, "user32.dll", "DefMDIChildProcW", 4u, [&g](Cpu& c) -> uint32_t { return wave12::def_mdi_child_proc_w(g, c); });
    bind_route(g, Conv::Stdcall, "user32.dll", "GetThreadDesktop", 1u, [&g](Cpu&) -> uint32_t { return wave12::get_thread_desktop(g); });
    bind_route(g, Conv::Stdcall, "user32.dll", "GetUserObjectInformationA", 5u, [&g](Cpu&) -> uint32_t { return wave12::bad_user_object(g); });
    bind_route(g, Conv::Stdcall, "user32.dll", "SetMenuItemInfoA", 4u, [&g](Cpu&) -> uint32_t { return wave12::no_menu(g); });
    bind_route(g, Conv::Stdcall, "user32.dll", "SetMenuItemInfoW", 4u, [&g](Cpu&) -> uint32_t { return wave12::no_menu(g); });
    bind_route(g, Conv::Stdcall, "user32.dll", "wvsprintfW", 3u, [&g](Cpu& c) -> uint32_t { return wave12::wvsprintf_w(g, c); });
    bind_route(g, Conv::Stdcall, "user32.dll", "OpenDesktopA", 4u, [&g](Cpu& c) -> uint32_t { return wave12::open_desktop_a(g, c); });
    bind_route(g, Conv::Stdcall, "user32.dll", "EnumDesktopWindows", 3u, [&g](Cpu&) -> uint32_t { return wave12::bad_desktop(g); });
    bind_route(g, Conv::Stdcall, "user32.dll", "CloseDesktop", 1u, [&g](Cpu&) -> uint32_t { return wave12::bad_desktop(g); });
    bind_route(g, Conv::Stdcall, "user32.dll", "FindWindowExW", 4u, [&g](Cpu& c) -> uint32_t { return wave12::find_window_ex_w(g, c); });
    bind_route(g, Conv::Stdcall, "user32.dll", "RegisterClipboardFormatW", 1u, [&g, formats](Cpu& c) -> uint32_t { return wave12::register_clipboard_format_w(g, c, *formats); });
    bind_route(g, Conv::Stdcall, "user32.dll", "GetClipboardFormatNameW", 3u, [&g, formats](Cpu& c) -> uint32_t { return wave12::get_clipboard_format_name_w(g, c, *formats); });
    bind_route(g, Conv::Stdcall, "user32.dll", "EnumClipboardFormats", 1u, [](Cpu&) -> uint32_t { return wave12::enum_clipboard_formats(); });
    bind_route(g, Conv::Stdcall, "user32.dll", "CloseWindow", 1u, [&g](Cpu& c) -> uint32_t { return wave12::close_window(g, c); });
    bind_route(g, Conv::Stdcall, "user32.dll", "ExitWindowsEx", 2u, [&g](Cpu&) -> uint32_t { return wave12::exit_windows_ex(g); });
    bind_route(g, Conv::Stdcall, "user32.dll", "WINNLSEnableIME", 2u, [&g](Cpu&) -> uint32_t { return wave12::winnls_enable_ime(g); });
}

}  // namespace x86
