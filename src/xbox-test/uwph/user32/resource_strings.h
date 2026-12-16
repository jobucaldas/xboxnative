#pragma once
// SPDX-License-Identifier: GPL-3.0-or-later
// Bounds-checked PE32+ RT_STRING resource table reader for LoadStringA/W and MessageBoxIndirect
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>

namespace u32c_resources {

struct StringView {
    const std::uint8_t* bytes = nullptr;
    std::size_t length = 0;
};

inline std::uint16_t read_u16(const std::uint8_t* p) {
    std::uint16_t v = 0;
    std::memcpy(&v, p, sizeof(v));
    return v;
}

inline std::uint32_t read_u32(const std::uint8_t* p) {
    std::uint32_t v = 0;
    std::memcpy(&v, p, sizeof(v));
    return v;
}

inline bool find_dir_entry(const std::uint8_t* base, std::size_t imageSize, std::size_t rva,
                           std::uint16_t wantedId, bool anyId,
                           bool& isDir, std::size_t& offset) {
    constexpr std::size_t dirSize = 16;
    constexpr std::size_t entrySize = 8;
    if (rva > imageSize || imageSize - rva < dirSize) return false;
    const std::uint16_t namedCount = read_u16(base + rva + 12);
    const std::uint16_t idCount = read_u16(base + rva + 14);
    const std::size_t count = std::size_t(namedCount) + idCount;
    if ((imageSize - rva - dirSize) / entrySize < count) return false;
    for (std::size_t i = 0; i < count; ++i) {
        const std::uint8_t* entry = base + rva + dirSize + i * entrySize;
        const std::uint32_t nameOrId = read_u32(entry);
        const std::uint32_t value = read_u32(entry + 4);
        if (nameOrId & 0x80000000u) continue;
        if (!anyId && (nameOrId & 0xffffu) != wantedId) continue;
        isDir = (value & 0x80000000u) != 0;
        offset = value & 0x7fffffffu;
        return true;
    }
    return false;
}

inline bool find_string_in(const std::uint8_t* base, std::size_t maxBytes, std::uint32_t id, StringView& out) {
    out = {};
    if (!base || id > 0xffffu || maxBytes < 64) return false;
    if (read_u16(base) != 0x5a4du) return false;
    const std::int32_t lfanewSigned = static_cast<std::int32_t>(read_u32(base + 60));
    if (lfanewSigned < 0x40 || lfanewSigned > 0x10000) return false;
    const std::size_t lfanew = static_cast<std::size_t>(lfanewSigned);
    // PE signature (4) + COFF header (20) + PE32+ optional header fixed part (112) = 136 bytes
    if (maxBytes < lfanew + 136) return false;
    if (read_u32(base + lfanew) != 0x00004550u) return false;
    const std::uint16_t optSize = read_u16(base + lfanew + 20);
    if (optSize < 136u) return false;
    const std::size_t opt = lfanew + 24;
    if (read_u16(base + opt) != 0x020bu) return false;
    const std::size_t peImageSize = read_u32(base + opt + 56);
    const std::size_t imageSize = (std::min)(peImageSize, maxBytes);
    const std::uint32_t dirCount = read_u32(base + opt + 108);
    if (dirCount <= 2 || imageSize < opt + 136u) return false;
    const std::size_t root = read_u32(base + opt + 112 + 2 * 8);
    if (!root || root >= imageSize) return false;

    bool isDir = false;
    std::size_t offset = 0;
    if (!find_dir_entry(base, imageSize, root, 6u /* RT_STRING */, false, isDir, offset) || !isDir) return false;
    if (offset > imageSize - root) return false;
    const std::size_t blockRva = root + offset;
    const std::uint16_t blockId = static_cast<std::uint16_t>((id >> 4) + 1);
    if (!find_dir_entry(base, imageSize, blockRva, blockId, false, isDir, offset) || !isDir) return false;
    if (offset > imageSize - root) return false;
    const std::size_t langRva = root + offset;

    if (!find_dir_entry(base, imageSize, langRva, 0, false, isDir, offset) &&
        !find_dir_entry(base, imageSize, langRva, 0x409u, false, isDir, offset) &&
        !find_dir_entry(base, imageSize, langRva, 0, true, isDir, offset)) {
        return false;
    }
    if (isDir || offset > imageSize - root) return false;
    const std::size_t dataEntryRva = root + offset;
    if (imageSize - dataEntryRva < 16) return false;
    const std::size_t dataRva = read_u32(base + dataEntryRva);
    const std::size_t dataBytes = read_u32(base + dataEntryRva + 4);
    if (dataRva > imageSize || dataBytes > imageSize - dataRva) return false;

    std::size_t pos = dataRva;
    const std::size_t end = dataRva + dataBytes;
    const std::uint32_t slot = id & 15u;
    for (std::uint32_t i = 0; i <= slot; ++i) {
        if (pos > end || end - pos < 2) return false;
        const std::size_t len = read_u16(base + pos);
        pos += 2;
        if (len > (end - pos) / 2) return false;
        if (i == slot) {
            out.bytes = base + pos;
            out.length = len;
            return true;
        }
        pos += len * 2;
    }
    return false;
}

inline bool find_string(const std::uint8_t* base, std::uint32_t id, StringView& out) {
    return find_string_in(base, ~std::size_t(0), id, out);
}

inline bool find_module_string(const void* moduleHandle, std::uint32_t id, StringView& out) {
    const std::uintptr_t raw = reinterpret_cast<std::uintptr_t>(moduleHandle);
    const auto* base = reinterpret_cast<const std::uint8_t*>(raw & ~std::uintptr_t(3));
    return find_string(base, id, out);
}

inline std::u16string to_u16string(const StringView& sv) {
    std::u16string out(sv.length, u'\0');
    if (sv.length) std::memcpy(&out[0], sv.bytes, sv.length * 2);
    return out;
}

} // namespace u32c_resources
