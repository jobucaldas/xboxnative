// SPDX-License-Identifier: GPL-3.0-or-later
// Offline contract for the mapper's PE layout rules (shared/pe_layout.h):
// SectionAlignment above one page, and IL-only AnyCPU PE32 CLR assemblies.
#include "../../shared/pe_layout.h"
#include <cstdio>
#include <cstdlib>
using namespace wxl::pe_layout;
static int failures = 0;
#define CHECK(cond) do { if(!(cond)) { std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); ++failures; } } while(0)
#define REJECTS(why, text) do { auto w_ = (why); if(w_.find(text) == std::string::npos) { std::fprintf(stderr, "FAIL %s:%d: expected '%s', got '%s'\n", __FILE__, __LINE__, text, w_.c_str()); ++failures; } } while(0)
static Section section(const char* name, uint32_t rva, uint32_t vsize, uint32_t rawPointer, uint32_t rawSize, uint32_t chars) {
    Section s{rva, vsize, rawPointer, rawSize, chars, {}};
    std::memcpy(s.name, name, std::min<size_t>(8, std::strlen(name)));
    return s;
}
constexpr uint32_t text = scnRead | scnExecute | 0x20, rsrc = scnRead | 0x40;
// A 0x2000-aligned managed image: .text at 0x2000, .rsrc after it, 512-byte file alignment.
static Header wide() { return {0x2000, 0x5e000, 0x200, 0x20000000, 0x1b0, 0x59400}; }
static std::string run(const Header& h, std::vector<Section> sections, bool allowWx = false) {
    if (auto why = checkHeader(h); !why.empty()) return why;
    uint64_t end = firstSectionEnd(h); unsigned i = 0;
    for (auto& s : sections) if (auto why = checkSection(h, s, i++, end, allowWx); !why.empty()) return why;
    return {};
}
static void alignment() {
    auto h = wide();
    std::vector<Section> good{section(".text", 0x2000, 0x58c8c, 0x200, 0x58e00, text), section(".rsrc", 0x5c000, 0x3f0, 0x59000, 0x400, rsrc)};
    CHECK(run(h, good).empty());
    // One-page alignment keeps working unchanged.
    Header page{0x1000, 0x5000, 0x400, 0x20000000, 0x1b0, 0x5000};
    CHECK(run(page, {section(".text", 0x1000, 0x1000, 0x400, 0x1000, text), section(".data", 0x2000, 0x10, 0x1400, 0x200, scnRead | scnWrite)}).empty());
    // Malformed alignment, image size, headers.
    for (uint32_t bad : {0u, 1u, 0x200u, 0x800u, 0x1800u, 0x3000u, 0x2001u}) { h = wide(); h.alignment = bad; REJECTS(run(h, good), "SectionAlignment"); }
    h = wide(); h.imageSize = 0x5f000; REJECTS(run(h, good), "not 0x2000-aligned");
    h = wide(); h.imageSize = 0; REJECTS(run(h, good), "zero");
    h = wide(); h.imageSize = 0x20002000; REJECTS(run(h, good), "exceeds limit");
    h = wide(); h.headers = 0x100; REJECTS(run(h, good), "section table end");
    h = wide(); h.headers = 0x60000; h.fileSize = 0x100000; REJECTS(run(h, good), "headers span");
    h = wide(); h.fileSize = 0x100; REJECTS(run(h, good), "file size");
    // Malformed sections.
    h = wide();
    REJECTS(run(h, {section(".text", 0x3000, 0x100, 0x200, 0x200, text)}), "not 0x2000-aligned");
    REJECTS(run(h, {section(".text", 0x2000, 0x3000, 0x200, 0x200, text), section(".b", 0x4000, 0x10, 0x400, 0x200, rsrc)}), "prior end");
    REJECTS(run(h, {section(".text", 0, 0x10, 0x200, 0x200, text)}), "prior end");
    REJECTS(run(h, {section(".text", 0x5c000, 0x2001, 0x200, 0x200, text)}), "past SizeOfImage");
    REJECTS(run(h, {section(".text", 0x2000, 0xffffffffu, 0x200, 0x200, text)}), "past SizeOfImage");
    REJECTS(run(h, {section(".text", 0x2000, 0, 0, 0, text)}), "zero virtual/raw size");
    REJECTS(run(h, {section(".text", 0x2000, 0x10, 0x59200, 0x400, text)}), "past EOF");
    REJECTS(run(h, {section(".text", 0x2000, 0x10, 0xffffff00u, 0x400, text)}), "past EOF");
    REJECTS(run(h, {section(".text", 0x2000, 0x10, 0x200, 0x200, scnRead | scnWrite | scnExecute)}), "writable and executable");
    CHECK(run(h, {section(".textbss", 0x2000, 0x10, 0, 0, scnRead | scnWrite | scnExecute)}, true).empty());
    // Alignment 0x80000000 stays inside 64-bit arithmetic.
    Header huge{0x80000000u, 0x80000000u, 0x200, 0xffffffffu, 0x1b0, 0x1000};
    CHECK(run(huge, {section(".text", 0x80000000u, 0xffffffffu, 0, 0, text)}).find("past SizeOfImage") != std::string::npos);
    CHECK(alignUp(0xffffffffu, 0x80000000u) == 0x100000000ull);
}
// Minimal IL-only AnyCPU PE32 DLL: .text (holds the CLR header at +8), .rsrc, optional .reloc.
struct Fixture {
    std::vector<uint8_t> f = std::vector<uint8_t>(0x1000, 0);
    static constexpr size_t nt = 0x80, opt = nt + 24, table = opt + 0xe0, text = 0x200;
    void put(size_t at, uint32_t v, unsigned n) { for (unsigned i = 0; i < n; ++i) f[at + i] = uint8_t(v >> (8 * i)); }
    Fixture(uint32_t corFlags = comImageIlOnly) {
        put(0, 0x5a4d, 2); put(0x3c, nt, 4); put(nt, 0x4550, 4);
        put(nt + 4, 0x14c, 2); put(nt + 6, 2, 2); put(nt + 20, 0xe0, 2); put(nt + 22, 0x2102, 2);
        put(opt, 0x10b, 2); put(opt + 16, 0x65ea, 4); put(opt + 32, 0x2000, 4); put(opt + 36, 0x200, 4);
        put(opt + 56, 0xc000, 4); put(opt + 60, 0x200, 4); put(opt + 92, 16, 4);
        put(opt + 96 + 14 * 8, 0x2008, 4); put(opt + 96 + 14 * 8 + 4, 72, 4);
        sec(0, ".text", 0x45f0, 0x2000, 0x400, 0x200, 0x60000020);
        sec(1, ".rsrc", 0x35c, 0x8000, 0x200, 0x600, 0x40000040);
        put(text + 8, 72, 4); put(text + 8 + 4, 0x00050002, 4); put(text + 8 + 16, corFlags, 4);
    }
    void sec(unsigned i, const char* name, uint32_t vs, uint32_t va, uint32_t raw, uint32_t ptr, uint32_t chars) {
        size_t at = table + 40 * i; std::memset(&f[at], 0, 40); std::memcpy(&f[at], name, std::strlen(name));
        put(at + 8, vs, 4); put(at + 12, va, 4); put(at + 16, raw, 4); put(at + 20, ptr, 4); put(at + 36, chars, 4);
    }
    std::string parse(IlOnlyPe32& out, size_t size = size_t(-1)) const { return parseIlOnlyPe32(f.data(), std::min(size, f.size()), 0x20000000, out); }
};
static void ilOnly() {
    IlOnlyPe32 plan;
    Fixture good;
    CHECK(isPe32(good.f.data(), good.f.size()));
    CHECK(good.parse(plan).empty());
    CHECK(plan.sections.size() == 2 && plan.header.alignment == 0x2000 && plan.corFlags == comImageIlOnly);
    // Never executable: the x86 .text is read-only data, .rsrc read-only.
    for (auto& s : plan.sections) CHECK(ilOnlyAccess(s.characteristics) == 1);
    CHECK(ilOnlyAccess(scnRead | scnWrite | scnExecute) == 2 && ilOnlyAccess(scnExecute) == 0);
    // Strong-name signed, and AnyCPU "prefer 32-bit", are still IL-only AnyCPU.
    CHECK(Fixture(comImageIlOnly | 0x8).parse(plan).empty());
    CHECK(Fixture(comImageIlOnly | 0x20000).parse(plan).empty());
    // The entry point is never consulted: a garbage entry RVA is accepted.
    { Fixture f; f.put(Fixture::opt + 16, 0xdeadbeef, 4); CHECK(f.parse(plan).empty()); }
    // 32-bit required, or not IL-only: rejected.
    REJECTS(Fixture(comImageIlOnly | comImage32BitRequired).parse(plan), "requires 32-bit");
    REJECTS(Fixture(comImage32BitRequired).parse(plan), "not IL-only");
    REJECTS(Fixture(0).parse(plan), "not IL-only");
    REJECTS(Fixture(0x8).parse(plan), "not IL-only");
    REJECTS(Fixture(0x4).parse(plan), "not IL-only");
    // The same CLR header rules decide whether a PE32+ managed image is IL-only
    // (no native code, so no entry point or relocations are needed).
    { uint32_t flags = 0; CHECK(readCorFlags(good.f.data(), good.f.size(), plan.sections, 0x2008, 72, flags).empty() && flags == comImageIlOnly);
      CHECK(readCorFlags(good.f.data(), good.f.size(), plan.sections, 0, 72, flags).find("COM descriptor") != std::string::npos);
      CHECK(ilOnlyError(0x1).empty() && ilOnlyError(0x9).empty());
      REJECTS(ilOnlyError(0xc), "not IL-only");   // ReadyToRun: native code present
      REJECTS(ilOnlyError(0x3), "requires 32-bit"); }
    // Wrong kind of image.
    { Fixture f; f.put(Fixture::nt + 4, 0x8664, 2); REJECTS(f.parse(plan), "not i386"); }
    { Fixture f; f.put(Fixture::nt + 22, 0x0102, 2); REJECTS(f.parse(plan), "not a DLL"); }
    { Fixture f; f.put(Fixture::opt, 0x20b, 2); CHECK(!isPe32(f.f.data(), f.f.size())); REJECTS(f.parse(plan), "not a PE32"); }
    { Fixture f; f.put(Fixture::nt + 20, 0xf0, 2); REJECTS(f.parse(plan), "optional header"); }
    // COM descriptor problems.
    { Fixture f; f.put(Fixture::opt + 96 + 14 * 8, 0, 4); REJECTS(f.parse(plan), "COM descriptor"); }
    { Fixture f; f.put(Fixture::opt + 96 + 14 * 8 + 4, 71, 4); REJECTS(f.parse(plan), "COM descriptor"); }
    { Fixture f; f.put(Fixture::opt + 96 + 14 * 8, 0x81c0, 4); REJECTS(f.parse(plan), "readable file-backed"); }               // runs past .rsrc raw data (0x200)
    { Fixture f; f.put(Fixture::opt + 96 + 14 * 8, 0x2000 + 0x400 - 8, 4); REJECTS(f.parse(plan), "readable file-backed"); }   // runs past .text raw data (0x400)
    { Fixture f; f.put(Fixture::opt + 96 + 14 * 8, 0x6000, 4); REJECTS(f.parse(plan), "readable file-backed"); }               // in no section
    { Fixture f; f.sec(0, ".text", 0x45f0, 0x2000, 0x400, 0x200, 0x20000020); REJECTS(f.parse(plan), "readable file-backed"); } // section not readable
    { Fixture f; f.put(Fixture::text + 8, 71, 4); REJECTS(f.parse(plan), "cb is too small"); }
    // Layout problems.
    { Fixture f; f.put(Fixture::opt + 32, 0x1800, 4); REJECTS(f.parse(plan), "SectionAlignment"); }
    { Fixture f; f.put(Fixture::opt + 56, 0xd000, 4); REJECTS(f.parse(plan), "not 0x2000-aligned"); }
    { Fixture f; f.sec(1, ".rsrc", 0x35c, 0x3000, 0x200, 0x600, 0x40000040); REJECTS(f.parse(plan), "not 0x2000-aligned"); }
    { Fixture f; f.sec(1, ".rsrc", 0x35c, 0x4000, 0x200, 0x600, 0x40000040); REJECTS(f.parse(plan), "prior end"); }
    { Fixture f; f.sec(0, ".text", 0x45f0, 0x2000, 0x400, 0x200, 0xe0000020); REJECTS(f.parse(plan), "writable and executable"); }
    { Fixture f; f.put(Fixture::nt + 6, 0, 2); REJECTS(f.parse(plan), "section table"); }
    { Fixture f; f.put(Fixture::nt + 6, 97, 2); REJECTS(f.parse(plan), "section table"); }
    // Every truncation, and bit/byte mutations, must fail cleanly under ASan/UBSan.
    for (size_t n = 0; n <= good.f.size(); ++n) {
        std::vector<uint8_t> copy(good.f.begin(), good.f.begin() + n);
        parseIlOnlyPe32(copy.data(), copy.size(), 0x20000000, plan); isPe32(copy.data(), copy.size());
    }
    uint32_t seed = 12345;
    auto next = [&] { seed = seed * 1664525u + 1013904223u; return seed >> 8; };
    for (int i = 0; i < 40000; ++i) {
        Fixture f; unsigned edits = 1 + next() % 4;
        for (unsigned e = 0; e < edits; ++e) f.f[next() % 0x400] = uint8_t(next());
        std::vector<uint8_t> copy(f.f.begin(), f.f.begin() + (next() % 4 ? f.f.size() : next() % f.f.size()));
        if (parseIlOnlyPe32(copy.data(), copy.size(), 0x20000000, plan).empty()) {
            // An accepted plan must be fully inside the image and file, and executable-free.
            for (auto& s : plan.sections) {
                CHECK(s.rva % plan.header.alignment == 0 && inRange(s.rva, alignUp(std::max(s.virtualSize, s.rawSize), plan.header.alignment), plan.header.imageSize));
                CHECK(!s.rawSize || inRange(s.rawPointer, s.rawSize, copy.size()));
                CHECK(!((s.characteristics & scnExecute) && (s.characteristics & scnWrite)));
            }
            CHECK((plan.corFlags & comImageIlOnly) && !(plan.corFlags & comImage32BitRequired));
        }
    }
}
// IL-only PE32+ managed images, as the Play mapper decides them: an IL-only DLL is
// inert data, an IL-only executable is refused, and an executable at entry RVA 0 never runs.
static void managedPe32Plus() {
    // A .text section whose raw data holds an IMAGE_COR20_HEADER at file 0x208 (RVA 0x2008).
    auto cor20 = [](uint32_t flags) {
        std::vector<uint8_t> f(0x400, 0);
        for (unsigned i = 0; i < 4; ++i) { f[0x208 + i] = uint8_t(cor20Size >> (8 * i)); f[0x218 + i] = uint8_t(flags >> (8 * i)); }
        return f;
    };
    auto image = cor20(comImageIlOnly);
    std::vector<Section> sections{section(".text", 0x2000, 0x200, 0x200, 0x200, scnRead | scnExecute)};
    uint32_t flags = 0;
    CHECK(readCorFlags(image.data(), image.size(), sections, 0x2008, cor20Size, flags).empty());
    CHECK(flags == comImageIlOnly && ilOnlyError(flags).empty());
    REJECTS(ilOnlyPe32PlusError(false), "managed (CLR) image: needs a .NET runtime host");
    CHECK(ilOnlyPe32PlusError(true).empty());
    REJECTS(exeEntryError(false, 0), "entry RVA 0");
    CHECK(exeEntryError(false, 0x2000).empty() && exeEntryError(true, 0).empty());
}
int main() {
    alignment();
    ilOnly();
    managedPe32Plus();
    if (failures) { std::fprintf(stderr, "PE-LAYOUT FAIL: %d check(s)\n", failures); return 1; }
    std::puts("PE-LAYOUT PASS: SectionAlignment 0x2000 accepted, malformed layouts rejected, IL-only PE32 accepted as non-executable data, 32-bit-required/non-IL-only rejected");
    return 0;
}
