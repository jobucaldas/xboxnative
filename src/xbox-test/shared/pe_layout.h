// SPDX-License-Identifier: GPL-3.0-or-later
// Pure PE image layout rules shared by the Play mapper and its offline tests.
// No Windows headers: everything works on bytes, so ASan/UBSan can run it.
#pragma once
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
namespace wxl::pe_layout {
constexpr uint32_t pageSize = 0x1000;
constexpr uint32_t scnExecute = 0x20000000, scnRead = 0x40000000, scnWrite = 0x80000000;
// Windows maps sections on SectionAlignment boundaries, which may exceed a page
// (managed assemblies commonly use 0x2000). Smaller values are not supported.
inline bool validAlignment(uint32_t a) { return a >= pageSize && !(a & (a - 1)); }
inline uint64_t alignUp(uint64_t v, uint32_t a) { return (v + a - 1) & ~uint64_t(a - 1); }
inline bool inRange(uint64_t off, uint64_t n, uint64_t size) { return off <= size && n <= size - off; }
struct Header {
    uint32_t alignment = 0, imageSize = 0, headers = 0, limit = 0;
    uint64_t sectionTableEnd = 0, fileSize = 0;
};
struct Section {
    uint32_t rva = 0, virtualSize = 0, rawPointer = 0, rawSize = 0, characteristics = 0;
    char name[8] = {};
};
inline std::string format(const char* fmt, ...) {
    char text[256]; va_list args; va_start(args, fmt); vsnprintf(text, sizeof text, fmt, args); va_end(args);
    return text;
}
// Empty string when the header fields are acceptable, else the reason.
inline std::string checkHeader(const Header& h) {
    if (!validAlignment(h.alignment)) return format("SectionAlignment 0x%x is not a power of two >= 0x1000", h.alignment);
    if (!h.imageSize) return "SizeOfImage is zero";
    if (h.imageSize > h.limit) return format("SizeOfImage 0x%x exceeds limit 0x%x", h.imageSize, h.limit);
    if (h.imageSize % h.alignment) return format("SizeOfImage 0x%x not 0x%x-aligned", h.imageSize, h.alignment);
    if (h.headers < h.sectionTableEnd) return format("SizeOfHeaders 0x%x < section table end 0x%llx", h.headers, (unsigned long long)h.sectionTableEnd);
    if (h.headers > h.fileSize) return format("SizeOfHeaders 0x%x > file size 0x%llx", h.headers, (unsigned long long)h.fileSize);
    if (alignUp(h.headers, h.alignment) > h.imageSize) return format("headers span 0x%llx > SizeOfImage 0x%x", (unsigned long long)alignUp(h.headers, h.alignment), h.imageSize);
    return {};
}
// Starting value for the running section end: headers rounded to the alignment.
inline uint64_t firstSectionEnd(const Header& h) { return alignUp(h.headers, h.alignment); }
// Checks one section and advances `end` past its aligned span. Sections must be
// ascending, aligned, inside SizeOfImage, backed by the file, and never W+X
// (unless the caller maps the section non-executable and says so).
inline std::string checkSection(const Header& h, const Section& s, unsigned i, uint64_t& end, bool allowWriteExecute = false) {
    uint64_t n = s.virtualSize > s.rawSize ? s.virtualSize : s.rawSize;
    uint64_t span = alignUp(n, h.alignment);
    if (!n) return format("section %u '%.8s' has zero virtual/raw size", i, s.name);
    if (s.rva % h.alignment) return format("section %u '%.8s' RVA 0x%x not 0x%x-aligned", i, s.name, s.rva, h.alignment);
    if (s.rva < end) return format("section %u '%.8s' RVA 0x%x < prior end 0x%llx", i, s.name, s.rva, (unsigned long long)end);
    if (!inRange(s.rva, span, h.imageSize)) return format("section %u '%.8s' RVA 0x%x span 0x%llx past SizeOfImage 0x%x", i, s.name, s.rva, (unsigned long long)span, h.imageSize);
    if (s.rawSize && !inRange(s.rawPointer, s.rawSize, h.fileSize)) return format("section %u '%.8s' raw 0x%x+0x%x past EOF 0x%llx", i, s.name, s.rawPointer, s.rawSize, (unsigned long long)h.fileSize);
    if (!allowWriteExecute && (s.characteristics & scnExecute) && (s.characteristics & scnWrite)) return format("section %u '%.8s' is writable and executable (characteristics 0x%x)", i, s.name, s.characteristics);
    end = s.rva + span;
    return {};
}
// IL-only AnyCPU PE32 CLR assembly. The host never runs it: CoreCLR reads the
// IL and metadata as data, so the loader neither binds imports nor relocates
// nor calls the entry point (the x86 _CorDllMain stub is skipped, as Windows
// skips it for IL-only images).
constexpr uint32_t comImageIlOnly = 0x1, comImage32BitRequired = 0x2, cor20Size = 72;
struct IlOnlyPe32 {
    Header header;
    std::vector<Section> sections;
    uint32_t corFlags = 0;
};
inline uint32_t le(const uint8_t* f, size_t off, unsigned n) {
    uint32_t v = 0; for (unsigned i = 0; i < n; ++i) v |= uint32_t(f[off + i]) << (8 * i); return v;
}
// True when the file is a PE32 (magic 0x10b), whatever else is wrong with it.
inline bool isPe32(const uint8_t* f, size_t size) {
    if (size < 0x40 || le(f, 0, 2) != 0x5a4d) return false;
    uint64_t nt = le(f, 0x3c, 4);
    return inRange(nt, 26, size) && le(f, nt, 4) == 0x4550 && le(f, nt + 24, 2) == 0x10b;
}
// Reads IMAGE_COR20_HEADER.Flags from the CLR header the COM descriptor
// directory names. The header must sit inside a readable, file-backed section.
inline std::string readCorFlags(const uint8_t* f, size_t size, const std::vector<Section>& sections, uint32_t rva, uint32_t dirSize, uint32_t& flags) {
    if (!rva || dirSize < cor20Size) return "no usable COM descriptor directory";
    for (auto& s : sections) {
        if (rva < s.rva || !(s.characteristics & scnRead)) continue;
        uint64_t within = rva - s.rva;
        if (!inRange(within, dirSize, s.rawSize) || !inRange(s.rawPointer + within, cor20Size, size)) continue;
        size_t at = s.rawPointer + within;
        if (le(f, at, 4) < cor20Size) return "IMAGE_COR20_HEADER cb is too small";
        flags = le(f, at + 16, 4);
        return {};
    }
    return "COM descriptor is not in a readable file-backed section";
}
// IL-only means no native code: ILONLY set and 32BITREQUIRED clear.
inline std::string ilOnlyError(uint32_t flags) {
    if (!(flags & comImageIlOnly)) return format("CLR image is not IL-only (COR flags 0x%x)", flags);
    if (flags & comImage32BitRequired) return format("CLR image requires 32-bit (COR flags 0x%x)", flags);
    return {};
}
inline std::string parseIlOnlyPe32(const uint8_t* f, size_t size, uint32_t limit, IlOnlyPe32& out) {
    out = {};
    if (!isPe32(f, size)) return "not a PE32 image";
    size_t nt = le(f, 0x3c, 4), opt = nt + 24;
    if (!inRange(nt, 24 + 0xe0, size)) return "NT header past EOF";
    unsigned count = le(f, nt + 6, 2);
    if (le(f, nt + 4, 2) != 0x14c) return "Machine is not i386";
    if (!(le(f, nt + 22, 2) & 0x2000)) return "not a DLL";
    if (le(f, nt + 20, 2) != 0xe0 || le(f, opt + 92, 4) != 16) return "unsupported optional header size or directory count";
    size_t sectionTable = opt + 0xe0;
    if (!count || count > 96 || !inRange(sectionTable, size_t(count) * 40, size)) return "section table out of bounds";
    Header& h = out.header;
    h.alignment = le(f, opt + 32, 4); h.imageSize = le(f, opt + 56, 4); h.headers = le(f, opt + 60, 4);
    h.limit = limit; h.sectionTableEnd = sectionTable + count * 40ull; h.fileSize = size;
    if (auto why = checkHeader(h); !why.empty()) return why;
    uint64_t end = firstSectionEnd(h);
    for (unsigned i = 0; i < count; ++i) {
        size_t at = sectionTable + 40 * i; Section s;
        memcpy(s.name, f + at, 8);
        s.virtualSize = le(f, at + 8, 4); s.rva = le(f, at + 12, 4); s.rawSize = le(f, at + 16, 4);
        s.rawPointer = le(f, at + 20, 4); s.characteristics = le(f, at + 36, 4);
        if (auto why = checkSection(h, s, i, end); !why.empty()) return why;
        out.sections.push_back(s);
    }
    if (auto why = readCorFlags(f, size, out.sections, le(f, opt + 96 + 14 * 8, 4), le(f, opt + 96 + 14 * 8 + 4, 4), out.corFlags); !why.empty()) return why;
    return ilOnlyError(out.corFlags);
}
// Play mapper policy for an IL-only managed PE32+ image: a DLL is inert data, and
// an executable is refused with the same message the PE32 path gives.
inline std::string ilOnlyPe32PlusError(bool dll) {
    return dll ? std::string() : std::string("managed (CLR) image: needs a .NET runtime host");
}
// A non-DLL executable jumps to base+entry, so entry RVA 0 can only fault.
inline std::string exeEntryError(bool dll, uint32_t entry) {
    return !dll && !entry ? std::string("EXE entry RVA 0 is not an entry point") : std::string();
}
// Final page protection for a section of an IL-only image: data only, never
// executable. 0 = no access, 1 = read-only, 2 = read-write.
inline int ilOnlyAccess(uint32_t characteristics) {
    return (characteristics & scnWrite) ? 2 : (characteristics & scnRead) ? 1 : 0;
}
}
