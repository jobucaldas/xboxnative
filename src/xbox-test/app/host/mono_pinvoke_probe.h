// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "mono_pinvoke_x86.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <utility>

// Portable pieces of the wrong-arch P/Invoke bridge: the check that decides whether an
// app-local DLL is a 32-bit x86 image worth handing to the x86 library session, and the
// ThunkPool backend that forwards a thunk call to that session. Neither depends on Win32.

namespace mono_pinvoke_probe {

using Log = std::function<void(const std::string&)>;

// Longest fault or log text forwarded from a thunk call. Guest fault text can carry a stack dump.
static constexpr size_t kMaxNoteChars = 256;

namespace detail {
// Callers have already checked that the bytes are in range.
inline uint32_t le16(const uint8_t* p) { return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8); }
inline uint32_t le32(const uint8_t* p) { return le16(p) | (le16(p + 2) << 16); }
}  // namespace detail

// A PE32 image for i386: DOS magic, a PE signature at e_lfanew, COFF Machine 0x014C, a SizeOfOptionalHeader
// that holds the magic, and an optional header magic of 0x010B (PE32). Everything is bounds-checked
// against size, so a truncated or hostile buffer is refused.
inline bool is_pe32_i386_header(const uint8_t* bytes, size_t size) {
    constexpr size_t kDosHeaderBytes = 64;
    constexpr size_t kLfanewOffset = 0x3C;
    constexpr uint32_t kMachineI386 = 0x014C;
    constexpr uint32_t kMagicPe32 = 0x010B;
    if (!bytes || size < kDosHeaderBytes) return false;
    if (bytes[0] != 'M' || bytes[1] != 'Z') return false;
    const uint32_t lfanew = detail::le32(bytes + kLfanewOffset);
    // The signature, COFF header and the optional header magic (offset 24 plus 2 bytes) must all fit.
    if (lfanew < 4 || static_cast<uint64_t>(lfanew) + 26 > size) return false;
    const uint8_t* nt = bytes + lfanew;
    if (nt[0] != 'P' || nt[1] != 'E' || nt[2] != 0 || nt[3] != 0) return false;
    if (detail::le16(nt + 4) != kMachineI386) return false;
    if (detail::le16(nt + 20) < 2) return false;
    return detail::le16(nt + 24) == kMagicPe32;
}

namespace detail {
enum class ClrDirectory { None, Present, Unreadable };

// Classifies data directory 14 (the CLR runtime header) of an image that is_pe32_i386_header has accepted.
// PE32 data directories start at optional header offset 96; NumberOfRvaAndSizes sits at offset 92.
inline ClrDirectory clr_directory(const uint8_t* bytes, size_t size) {
    constexpr uint64_t kClrDirectory = 96 + 14 * 8;
    const uint64_t nt = le32(bytes + 0x3C);
    const uint64_t optional = nt + 24;
    if (le16(bytes + nt + 20) < kClrDirectory + 8) return ClrDirectory::None;
    if (optional + 96 > size) return ClrDirectory::Unreadable;
    if (le32(bytes + optional + 92) <= 14) return ClrDirectory::None;
    if (optional + kClrDirectory + 8 > size) return ClrDirectory::Unreadable;
    const uint8_t* clr = bytes + optional + kClrDirectory;
    return (le32(clr) != 0 && le32(clr + 4) != 0) ? ClrDirectory::Present : ClrDirectory::None;
}
}  // namespace detail

// A PE32 image that carries a CLR runtime header (data directory 14). An AnyCPU managed assembly is a PE32 i386
// image too, but it is not a native library a P/Invoke can bind to.
inline bool has_clr_header(const uint8_t* bytes, size_t size) {
    return is_pe32_i386_header(bytes, size) && detail::clr_directory(bytes, size) == detail::ClrDirectory::Present;
}

// A truncated image may still be managed, so a CLR directory that cannot be read makes the image not native.
inline bool is_native_pe32_i386(const uint8_t* bytes, size_t size) {
    return is_pe32_i386_header(bytes, size) && detail::clr_directory(bytes, size) == detail::ClrDirectory::None;
}

// Whether the bridge may serve a normalized module key (lowercase leaf with ".dll"). app_local_allowed is the
// host's app-local policy for the key. That policy refuses steam_api.dll because the launcher stages a provider
// for it, but a game that P/Invokes its own 32-bit copy needs it. Steam client, API set, runtime donor and
// host-served system names stay refused. The caller still checks the file itself.
inline bool is_bridgeable_dll_key(const std::string& key, bool app_local_allowed) {
    return key == "steam_api.dll" || app_local_allowed;
}

inline std::string bounded_note(std::string text) {
    if (text.size() > kMaxNoteChars) {
        text.resize(kMaxNoteChars);
        text += "...";
    }
    return text;
}

// The ThunkPool backend for a library session (x86::LibrarySession, or any type with the same
// call, write_scratch_bytes and scratch_reset members). The session must outlive every call
// through the returned backend, so a caller deactivates the pool before it shuts the session down.
//
// - call: the session restores the caller's stack for cdecl and stdcall alike, so conv is not
//   needed here. ok, eax and edx map one to one. A fault string is bounded before it is logged.
// - alloc_scratch: copies the bytes into the guest scratch arena, so the guest never sees a host
//   pointer. A zero guest address means the copy failed.
// - reset_scratch: releases the whole arena after a call that copied strings.
template <class Session>
mono_pinvoke_x86::ThunkPool::Backend make_library_backend(Session& session, Log log) {
    mono_pinvoke_x86::ThunkPool::Backend backend;
    backend.call = [&session](uint32_t fn, mono_pinvoke_x86::CallConv, const uint32_t* args, size_t argc,
                              uint32_t& eax, uint32_t& edx, std::string& fault) {
        auto result = session.call(fn, args, argc);
        eax = result.ok ? result.eax : 0;
        edx = result.ok ? result.edx : 0;
        fault = result.ok ? std::string() : bounded_note(std::move(result.fault));
        return result.ok;
    };
    backend.alloc_scratch = [&session](const char* data, size_t bytes, uint32_t& guest_addr) {
        guest_addr = session.write_scratch_bytes(data, bytes, 1);
        return guest_addr != 0;
    };
    backend.reset_scratch = [&session] { session.scratch_reset(); };
    backend.log = [log = std::move(log)](const std::string& text) {
        if (log) log(bounded_note(text));
    };
    return backend;
}

}  // namespace mono_pinvoke_probe
