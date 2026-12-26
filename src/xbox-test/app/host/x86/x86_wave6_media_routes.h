// SPDX-License-Identifier: GPL-3.0-or-later
// Sweep #6 media and graphics routes (issue #526): 52 exports, 23 from gdiplus.dll, 23 from winmm.dll and 6 from msacm32.dll.
// register_wave6_media_routes() runs after the earlier route sets and skips every name that is already bound, so a second
// call changes nothing. Each stdcall argc is the dword count of its Wine prototype (gdiplusmem.h, gdiplusflat.h, mmsystem.h
// and msacm.h). The test checks all 52 against those headers.
//
//  - gdiplus.dll: a bitmap is 32-bit ARGB in host memory. Its rows are copied from scan0, or it starts zeroed when scan0 is
//    NULL, so later guest writes to scan0 are not seen. Width, height, pixel get and set, clone and dispose are real. A
//    graphics object made from a bitmap draws into it with a nearest-neighbour copy and no blending. GdipAlloc and GdipFree
//    use the guest heap. Font families, fonts, brushes and string formats are handles that keep their settings. No font is
//    installed, so only the generic sans-serif family opens. Text layout and drawing are not modeled, so GdipMeasureString
//    and GdipDrawString return NotImplemented once their arguments check out. GdiplusStartup is bound by wave4 and returns
//    NotImplemented, so a program that checks its status stops before these routes.
//  - winmm.dll: no MIDI input, mixer or mmio device exists. Every open fails with the MMSYSERR or MMIOERR code for a missing
//    device, every other handle is invalid, and the device counts are zero.
//  - msacm32.dll: no ACM driver exists. Format suggestion and stream open fail with ACMERR_NOTPOSSIBLE, and every other
//    handle is invalid.
//
// A NULL structure pointer is checked first and fails with MMSYSERR_INVALPARAM. Output words and structures are zeroed when
// they are writable. Guest ranges are checked with wrap-safe arithmetic before they are read or written.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <exception>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>
#include "x86_guest.h"

namespace x86 {
namespace wave6_media {

// GpStatus (gdiplustypes.h), PixelFormat32bppARGB (gdipluspixelformats.h), Unit and TextRenderingHint (gdiplusenums.h).
constexpr uint32_t kGpOk = 0u, kGpInvalidParameter = 2u, kGpOutOfMemory = 3u, kGpNotImplemented = 6u;
constexpr uint32_t kGpFontFamilyNotFound = 14u;
constexpr uint32_t kPixelFormat32bppArgb = 0x0026200Au;
constexpr uint32_t kUnitMillimeter = 6u;            // the last Unit value
constexpr uint32_t kTextHintClearTypeGridFit = 5u;  // the last TextRenderingHint value
constexpr uint32_t kFontStyleMask = 0x0Fu;          // bold, italic, underline and strikeout

// MMSYSERR, MMIOERR and ACMERR results (mmsystem.h, msacm.h), MIDI_MAPPER and the MMIO and ACM structure sizes.
constexpr uint32_t kMmsysErrBadDeviceId = 2u, kMmsysErrInvalHandle = 5u, kMmsysErrNoDriver = 6u;
constexpr uint32_t kMmsysErrBadErrNum = 9u, kMmsysErrInvalParam = 11u;
constexpr uint32_t kMmioErrCannotOpen = 259u;   // MMIOERR_BASE (256) + 3
constexpr uint32_t kMmioFailed = 0xffffffffu;   // (LONG)-1, the failure value of mmioRead and mmioSeek
constexpr uint32_t kAcmErrNotPossible = 512u;   // ACMERR_BASE (512) + 0
constexpr uint32_t kMidiMapper = 0xffffffffu;   // MIDI_MAPPER, (UINT)-1
constexpr uint32_t kMmioInfoSize = 72u, kMmioErrRetOffset = 12u, kMmCkInfoSize = 20u;  // sizeof(MMIOINFO) is 72 on 32-bit

// Limits. Every guest and host size is checked against one of these before it is used.
constexpr uint32_t kMaxBlock = 0x10000000u;       // largest GdipAlloc block
constexpr uint32_t kMaxDim = 0x4000u;             // largest bitmap width or height
constexpr uint32_t kMaxBitmapBytes = 0x1000000u;  // 16 MiB of ARGB pixels for one bitmap
constexpr uint64_t kLiveBitmapBudget = 64u * 1024u * 1024u;  // ARGB bytes that live bitmaps may hold at once
constexpr uint32_t kMaxFamilyChars = 256u;        // longest family name that is read
constexpr uint32_t kMaxStruct = 0x100u;           // largest caller structure that a MIDI, ACM or MMIO call zeroes
constexpr uint32_t kFirstHandle = 0x74000010u, kHandleStep = 0x10u;

// Guest pointers are checked before use: an unmapped access faults the guest. A range that ends past 4 GiB is refused.
inline bool readable(const Memory& mem, uint32_t addr, uint32_t size) {
    return addr != 0 && size != 0 && uint64_t(addr) + size <= 0x100000000ull && mem.range_accessible(addr, size, PROT_R);
}
inline bool writable(const Memory& mem, uint32_t addr, uint32_t size) {
    return addr != 0 && size != 0 && uint64_t(addr) + size <= 0x100000000ull && mem.range_accessible(addr, size, PROT_W);
}

inline void zero_guest(Memory& mem, uint32_t addr, uint32_t size) {
    mem.write_bytes(addr, std::vector<uint8_t>(size, 0).data(), size);
}

// Reads a NUL-terminated UTF-16 string of at most `max` units. False when it is unreadable or has no terminator in range.
inline bool read_wide(Memory& mem, uint32_t p, uint32_t max, std::u16string& out) {
    out.clear();
    for (uint32_t i = 0; i <= max; ++i) {
        const uint64_t at = uint64_t(p) + 2u * uint64_t(i);
        if (at + 2u > 0x100000000ull || !readable(mem, uint32_t(at), 2)) return false;
        const uint32_t unit = mem.r(uint32_t(at), 2);
        if (unit == 0u) return true;
        if (i == max) return false;
        out.push_back(char16_t(unit));
    }
    return false;
}

// Little-endian dword from a byte block at `at`. The caller checks the length.
inline uint32_t load_le32(const std::vector<uint8_t>& bytes, size_t at) {
    return uint32_t(bytes[at]) | (uint32_t(bytes[at + 1]) << 8) | (uint32_t(bytes[at + 2]) << 16) |
           (uint32_t(bytes[at + 3]) << 24);
}

// Host state. A handle is an opaque guest value that only this table resolves.
// Bytes of live bitmap pixels. A bitmap takes its reservation when it is made and gives it back in its destructor. The
// destructor runs once, when the last owner (an image entry or a graphics object) lets go, so no bytes are returned twice.
struct Ledger {
    uint64_t live_bytes = 0u;
};
struct Bitmap {
    Bitmap() = default;
    Bitmap(const Bitmap&) = delete;
    Bitmap& operator=(const Bitmap&) = delete;
    ~Bitmap() {
        if (ledger) ledger->live_bytes -= reserved;
    }
    std::shared_ptr<Ledger> ledger;
    uint64_t reserved = 0u;
    uint32_t width = 0u, height = 0u;
    std::vector<uint32_t> pixels;  // row-major ARGB, width * height entries
};
// Takes `bytes` from the live budget for `bmp`. False when the budget cannot cover them, and nothing is taken then.
inline bool reserve_bitmap(const std::shared_ptr<Ledger>& ledger, Bitmap& bmp, uint64_t bytes) {
    if (bytes > kLiveBitmapBudget || ledger->live_bytes > kLiveBitmapBudget - bytes) return false;
    ledger->live_bytes += bytes;
    bmp.ledger = ledger;
    bmp.reserved = bytes;
    return true;
}
struct Graphics {
    std::shared_ptr<Bitmap> target;
    uint32_t text_hint = 0u;
};
struct Family {
    bool generic = false;
};
struct Font {
    float size = 0.0f;
    uint32_t style = 0u;
    uint32_t unit = 0u;
};
struct Brush {
    uint32_t argb = 0u;
};
struct State {
    std::shared_ptr<Ledger> ledger = std::make_shared<Ledger>();
    uint32_t next = kFirstHandle;
    bool exhausted = false;
    std::map<uint32_t, std::shared_ptr<Bitmap>> images;
    std::map<uint32_t, Graphics> graphics;
    std::map<uint32_t, Family> families;
    std::map<uint32_t, Font> fonts;
    std::map<uint32_t, Brush> brushes;
    uint32_t sans_serif = 0u;   // generic sans-serif family handle, 0 when none is open
    uint32_t typographic = 0u;  // generic typographic string format handle, 0 until it is asked for
    std::set<uint32_t> blocks;  // GdipAlloc blocks the guest still owns
    // The next handle, or 0 once the 32-bit handle space is used up. The last valid handle is issued once and never wraps.
    uint32_t handle() {
        if (exhausted) return 0u;
        const uint32_t h = next;
        if (next > 0xffffffffu - kHandleStep) exhausted = true;
        else next += kHandleStep;
        return h;
    }
};

template <class Map>
inline typename Map::mapped_type* find_in(Map& m, uint32_t h) {
    auto it = m.find(h);
    return it == m.end() ? nullptr : &it->second;
}

template <class Map>
inline uint32_t erase_handle(Map& m, uint32_t h) {
    return m.erase(h) != 0u ? kGpOk : kGpInvalidParameter;
}

// Host allocation can fail while a handle is made. The failure becomes OutOfMemory, never an exception in the guest.
template <class Fn>
inline uint32_t host_step(Fn&& fn) {
    try {
        return fn();
    } catch (const std::exception&) {
        return kGpOutOfMemory;
    }
}

// Zeros an out pointer when it is writable, so a failed call leaves NULL behind.
inline void clear_out(Memory& mem, uint32_t out) {
    if (writable(mem, out, 4)) mem.w32(out, 0u);
}

inline bool in_bounds(const Bitmap& b, int32_t x, int32_t y) {
    return x >= 0 && y >= 0 && uint32_t(x) < b.width && uint32_t(y) < b.height;
}
inline size_t pixel_index(const Bitmap& b, int32_t x, int32_t y) { return size_t(y) * b.width + size_t(x); }

// ---- gdiplus.dll ----

// The guest heap block that GdipAlloc returns. Only blocks from this call are released by GdipFree.
inline uint32_t gdip_alloc(Guest& g, State& st, Cpu& c) {
    const uint32_t size = c.arg(0);
    if (size > kMaxBlock) return 0u;
    const uint32_t block = g.heap.try_alloc(size);
    if (!block) return 0u;
    try {
        st.blocks.insert(block);
    } catch (const std::exception&) {
        g.heap.release(block);
        return 0u;
    }
    return block;
}

// Releases a block that GdipAlloc returned. Any other pointer, and NULL, is ignored.
inline uint32_t gdip_free(Guest& g, State& st, Cpu& c) {
    const uint32_t block = c.arg(0);
    if (block && st.blocks.erase(block)) g.heap.release(block);
    return 0u;
}

// Only 32-bit ARGB is modeled. The rows are copied from scan0 with a stride of at least width * 4. A NULL scan0 gives
// a zeroed bitmap, and the stride is not read in that case.
inline uint32_t gdip_create_bitmap_from_scan0(Guest& g, State& st, Cpu& c) {
    const uint32_t out = c.arg(5);
    clear_out(g.mem, out);
    if (!writable(g.mem, out, 4)) return kGpInvalidParameter;
    const int32_t width = int32_t(c.arg(0)), height = int32_t(c.arg(1)), stride = int32_t(c.arg(2));
    const uint32_t format = c.arg(3), scan0 = c.arg(4);
    if (width <= 0 || height <= 0 || uint32_t(width) > kMaxDim || uint32_t(height) > kMaxDim) return kGpInvalidParameter;
    const uint32_t w = uint32_t(width), h = uint32_t(height);
    if (format != kPixelFormat32bppArgb) return kGpNotImplemented;
    if (uint64_t(w) * uint64_t(h) * 4u > kMaxBitmapBytes) return kGpInvalidParameter;
    const uint32_t row_bytes = w * 4u;
    if (scan0 != 0u && stride < int32_t(row_bytes)) return kGpInvalidParameter;
    const uint32_t stride_u = uint32_t(stride);
    if (scan0 != 0u) {
        for (uint32_t y = 0; y < h; ++y) {
            const uint64_t row = uint64_t(scan0) + uint64_t(y) * uint64_t(stride_u);
            if (row + row_bytes > 0x100000000ull || !readable(g.mem, uint32_t(row), row_bytes)) return kGpInvalidParameter;
        }
    }
    return host_step([&]() -> uint32_t {
        auto bmp = std::make_shared<Bitmap>();
        if (!reserve_bitmap(st.ledger, *bmp, uint64_t(w) * uint64_t(h) * 4u)) return kGpOutOfMemory;
        bmp->width = w;
        bmp->height = h;
        bmp->pixels.assign(size_t(w) * size_t(h), 0u);
        if (scan0 != 0u) {
            for (uint32_t y = 0; y < h; ++y) {
                const uint32_t row = uint32_t(uint64_t(scan0) + uint64_t(y) * uint64_t(stride_u));
                const std::vector<uint8_t> bytes = g.mem.read_bytes(row, row_bytes);
                for (uint32_t x = 0; x < w; ++x) bmp->pixels[size_t(y) * w + x] = load_le32(bytes, size_t(x) * 4u);
            }
        }
        const uint32_t id = st.handle();
        if (id == 0u) return kGpOutOfMemory;
        st.images[id] = bmp;
        g.mem.w32(out, id);
        return kGpOk;
    });
}

// A copy with its own pixels. Later changes to either bitmap do not show in the other.
inline uint32_t gdip_clone_image(Guest& g, State& st, Cpu& c) {
    const uint32_t image = c.arg(0), out = c.arg(1);
    clear_out(g.mem, out);
    auto* src = find_in(st.images, image);
    if (!src || !writable(g.mem, out, 4)) return kGpInvalidParameter;
    const std::shared_ptr<Bitmap> origin = *src;
    return host_step([&]() -> uint32_t {
        auto copy = std::make_shared<Bitmap>();
        if (!reserve_bitmap(st.ledger, *copy, uint64_t(origin->width) * uint64_t(origin->height) * 4u)) return kGpOutOfMemory;
        copy->width = origin->width;
        copy->height = origin->height;
        copy->pixels = origin->pixels;
        const uint32_t id = st.handle();
        if (id == 0u) return kGpOutOfMemory;
        st.images[id] = copy;
        g.mem.w32(out, id);
        return kGpOk;
    });
}

// Width or height of a bitmap, written as a UINT.
inline uint32_t gdip_image_size(Guest& g, State& st, Cpu& c, bool want_width) {
    const uint32_t image = c.arg(0), out = c.arg(1);
    clear_out(g.mem, out);
    auto* img = find_in(st.images, image);
    if (!img || !writable(g.mem, out, 4)) return kGpInvalidParameter;
    g.mem.w32(out, want_width ? (*img)->width : (*img)->height);
    return kGpOk;
}

inline uint32_t gdip_bitmap_get_pixel(Guest& g, State& st, Cpu& c) {
    const uint32_t image = c.arg(0), color = c.arg(3);
    const int32_t x = int32_t(c.arg(1)), y = int32_t(c.arg(2));
    auto* img = find_in(st.images, image);
    if (!img || !writable(g.mem, color, 4)) return kGpInvalidParameter;
    const Bitmap& bmp = **img;
    if (!in_bounds(bmp, x, y)) return kGpInvalidParameter;
    g.mem.w32(color, bmp.pixels[pixel_index(bmp, x, y)]);
    return kGpOk;
}

inline uint32_t gdip_bitmap_set_pixel(State& st, Cpu& c) {
    auto* img = find_in(st.images, c.arg(0));
    const int32_t x = int32_t(c.arg(1)), y = int32_t(c.arg(2));
    if (!img) return kGpInvalidParameter;
    Bitmap& bmp = **img;
    if (!in_bounds(bmp, x, y)) return kGpInvalidParameter;
    bmp.pixels[pixel_index(bmp, x, y)] = c.arg(3);
    return kGpOk;
}

// The graphics object draws into the bitmap it came from. It keeps the bitmap alive after the image is disposed.
inline uint32_t gdip_get_image_graphics_context(Guest& g, State& st, Cpu& c) {
    const uint32_t image = c.arg(0), out = c.arg(1);
    clear_out(g.mem, out);
    auto* img = find_in(st.images, image);
    if (!img || !writable(g.mem, out, 4)) return kGpInvalidParameter;
    const std::shared_ptr<Bitmap> target = *img;
    return host_step([&]() -> uint32_t {
        const uint32_t id = st.handle();
        if (id == 0u) return kGpOutOfMemory;
        st.graphics[id] = Graphics{target, 0u};
        g.mem.w32(out, id);
        return kGpOk;
    });
}

// Copies the source into the target, stretched to the destination rectangle by nearest neighbour and clipped to the target.
// There is no blending. The source is copied first, so drawing a bitmap onto its own graphics reads the original pixels.
inline uint32_t gdip_draw_image_rect_i(State& st, Cpu& c) {
    auto* gfx = find_in(st.graphics, c.arg(0));
    auto* img = find_in(st.images, c.arg(1));
    const int32_t x = int32_t(c.arg(2)), y = int32_t(c.arg(3)), w = int32_t(c.arg(4)), h = int32_t(c.arg(5));
    if (!gfx || !img || w <= 0 || h <= 0) return kGpInvalidParameter;
    return host_step([&]() -> uint32_t {
        Bitmap& dst = *gfx->target;
        const Bitmap& source = **img;
        // Only a draw onto the image's own graphics needs a snapshot, so that no pixel written earlier in the call is read back.
        // Any other source is read in place.
        std::vector<uint32_t> snapshot;
        if (img->get() == gfx->target.get()) snapshot = source.pixels;
        const std::vector<uint32_t>& pixels = snapshot.empty() ? source.pixels : snapshot;
        const int64_t x0 = x, y0 = y, dw = w, dh = h;
        const int64_t i0 = std::max<int64_t>(0, -x0), i1 = std::min<int64_t>(dw, int64_t(dst.width) - x0);
        const int64_t j0 = std::max<int64_t>(0, -y0), j1 = std::min<int64_t>(dh, int64_t(dst.height) - y0);
        for (int64_t j = j0; j < j1; ++j) {
            const uint64_t sy = uint64_t(j) * uint64_t(source.height) / uint64_t(dh);
            for (int64_t i = i0; i < i1; ++i) {
                const uint64_t sx = uint64_t(i) * uint64_t(source.width) / uint64_t(dw);
                dst.pixels[size_t(y0 + j) * dst.width + size_t(x0 + i)] =
                    pixels[size_t(sy) * source.width + size_t(sx)];
            }
        }
        return kGpOk;
    });
}

// No installed font collection exists, so a named family is never found. A collection handle is never valid.
inline uint32_t gdip_create_font_family_from_name(Guest& g, Cpu& c) {
    const uint32_t name = c.arg(0), collection = c.arg(1), out = c.arg(2);
    clear_out(g.mem, out);
    if (!writable(g.mem, out, 4) || collection != 0u) return kGpInvalidParameter;
    std::u16string text;
    if (!read_wide(g.mem, name, kMaxFamilyChars, text)) return kGpInvalidParameter;
    return kGpFontFamilyNotFound;
}

// The generic sans-serif family is the same handle for every call until it is deleted.
inline uint32_t gdip_get_generic_sans_serif(Guest& g, State& st, Cpu& c) {
    const uint32_t out = c.arg(0);
    clear_out(g.mem, out);
    if (!writable(g.mem, out, 4)) return kGpInvalidParameter;
    return host_step([&]() -> uint32_t {
        if (st.sans_serif == 0u) {
            const uint32_t id = st.handle();
            if (id == 0u) return kGpOutOfMemory;
            st.families[id] = Family{true};
            st.sans_serif = id;
        }
        g.mem.w32(out, st.sans_serif);
        return kGpOk;
    });
}

inline uint32_t gdip_delete_font_family(State& st, Cpu& c) {
    const uint32_t family = c.arg(0);
    if (st.families.erase(family) == 0u) return kGpInvalidParameter;
    if (family == st.sans_serif) st.sans_serif = 0u;
    return kGpOk;
}

// The family must be live. The size must be a finite positive float, the style must use only the four style bits, and the
// unit must be a valid Unit.
inline uint32_t gdip_create_font(Guest& g, State& st, Cpu& c) {
    const uint32_t family = c.arg(0), size_bits = c.arg(1), style = c.arg(2), unit = c.arg(3), out = c.arg(4);
    clear_out(g.mem, out);
    if (!writable(g.mem, out, 4)) return kGpInvalidParameter;
    float size = 0.0f;
    std::memcpy(&size, &size_bits, sizeof size);
    if (st.families.count(family) == 0u || !(std::isfinite(size) && size > 0.0f) || (style & ~kFontStyleMask) != 0u ||
        unit > kUnitMillimeter)
        return kGpInvalidParameter;
    return host_step([&]() -> uint32_t {
        const uint32_t id = st.handle();
        if (id == 0u) return kGpOutOfMemory;
        st.fonts[id] = Font{size, style, unit};
        g.mem.w32(out, id);
        return kGpOk;
    });
}

inline uint32_t gdip_create_solid_fill(Guest& g, State& st, Cpu& c) {
    const uint32_t argb = c.arg(0), out = c.arg(1);
    clear_out(g.mem, out);
    if (!writable(g.mem, out, 4)) return kGpInvalidParameter;
    return host_step([&]() -> uint32_t {
        const uint32_t id = st.handle();
        if (id == 0u) return kGpOutOfMemory;
        st.brushes[id] = Brush{argb};
        g.mem.w32(out, id);
        return kGpOk;
    });
}

// The typographic format is one handle with no settings, so it is made once and kept.
inline uint32_t gdip_get_generic_typographic(Guest& g, State& st, Cpu& c) {
    const uint32_t out = c.arg(0);
    clear_out(g.mem, out);
    if (!writable(g.mem, out, 4)) return kGpInvalidParameter;
    if (st.typographic == 0u) st.typographic = st.handle();
    if (st.typographic == 0u) return kGpOutOfMemory;
    g.mem.w32(out, st.typographic);
    return kGpOk;
}

inline uint32_t gdip_set_text_rendering_hint(State& st, Cpu& c) {
    auto* gfx = find_in(st.graphics, c.arg(0));
    const uint32_t hint = c.arg(1);
    if (!gfx || hint > kTextHintClearTypeGridFit) return kGpInvalidParameter;
    gfx->text_hint = hint;
    return kGpOk;
}

// Checks shared by the two text calls: a live graphics object and font, a text pointer, and a format that is NULL or typographic.
inline bool text_args_ok(const State& st, uint32_t graphics, uint32_t text, uint32_t font, uint32_t format) {
    return st.graphics.count(graphics) != 0u && st.fonts.count(font) != 0u && text != 0u &&
           (format == 0u || format == st.typographic);
}

// Text layout is not modeled. The bounding box, the fitted count and the line count are zeroed when writable.
inline uint32_t gdip_measure_string(Guest& g, State& st, Cpu& c) {
    const uint32_t bounds = c.arg(6), fitted = c.arg(7), lines = c.arg(8);
    if (writable(g.mem, bounds, 16)) zero_guest(g.mem, bounds, 16);
    if (writable(g.mem, fitted, 4)) g.mem.w32(fitted, 0u);
    if (writable(g.mem, lines, 4)) g.mem.w32(lines, 0u);
    if (!text_args_ok(st, c.arg(0), c.arg(1), c.arg(3), c.arg(5))) return kGpInvalidParameter;
    return kGpNotImplemented;
}

// Text drawing is not modeled. The brush must be live, as the other arguments must be.
inline uint32_t gdip_draw_string(State& st, Cpu& c) {
    if (!text_args_ok(st, c.arg(0), c.arg(1), c.arg(3), c.arg(5)) || st.brushes.count(c.arg(6)) == 0u)
        return kGpInvalidParameter;
    return kGpNotImplemented;
}

// ---- winmm.dll ----

// No MIDI input device exists.
inline uint32_t zero_count(Cpu&) { return 0u; }

// The capabilities block is zeroed when it is writable. No device exists, so the id is a bad device id, or MIDI_MAPPER has
// no driver.
inline uint32_t midi_in_get_dev_caps_a(Guest& g, Cpu& c) {
    const uint32_t id = c.arg(0), caps = c.arg(1), size = c.arg(2);
    if (size > kMaxStruct || !writable(g.mem, caps, size)) return kMmsysErrInvalParam;
    zero_guest(g.mem, caps, size);
    return id == kMidiMapper ? kMmsysErrNoDriver : kMmsysErrBadDeviceId;
}

// No error text is modeled. Every code is a bad error number, and the text is an empty string when it is writable.
inline uint32_t midi_in_get_error_text_a(Guest& g, Cpu& c) {
    const uint32_t text = c.arg(1), size = c.arg(2);
    if (size == 0u || !writable(g.mem, text, 1)) return kMmsysErrInvalParam;
    g.mem.w8(text, uint8_t(0));
    return kMmsysErrBadErrNum;
}

// The handle is zeroed when it is writable. No MIDI input device exists.
inline uint32_t midi_in_open(Guest& g, Cpu& c) {
    const uint32_t handle = c.arg(0), id = c.arg(1);
    if (!writable(g.mem, handle, 4)) return kMmsysErrInvalParam;
    g.mem.w32(handle, 0u);
    return id == kMidiMapper ? kMmsysErrNoDriver : kMmsysErrBadDeviceId;
}

// A call on a handle that is never open.
inline uint32_t bad_handle(Cpu&) { return kMmsysErrInvalHandle; }

// A call on a handle that is never open, with a structure in argument 1. A NULL structure is an invalid parameter.
inline uint32_t bad_handle_with_struct(Cpu& c) { return c.arg(1) == 0u ? kMmsysErrInvalParam : kMmsysErrInvalHandle; }

// No mixer device exists, so mixerOpen has no driver. The handle is zeroed when it is writable.
inline uint32_t mixer_open(Guest& g, Cpu& c) {
    const uint32_t handle = c.arg(0);
    if (!writable(g.mem, handle, 4)) return kMmsysErrInvalParam;
    g.mem.w32(handle, 0u);
    return kMmsysErrNoDriver;
}

// The MMIO file open cannot succeed, because mmio file I/O is not modeled. The info block is zeroed when writable, and
// its error field is set to MMIOERR_CANNOTOPEN.
inline uint32_t mmio_open_a(Guest& g, Cpu& c) {
    const uint32_t info = c.arg(1);
    if (writable(g.mem, info, kMmioInfoSize)) {
        zero_guest(g.mem, info, kMmioInfoSize);
        g.mem.w32(info + kMmioErrRetOffset, kMmioErrCannotOpen);
    }
    return 0u;
}

// The info block is zeroed when it is writable. No MMIO handle is ever valid.
inline uint32_t mmio_get_info(Guest& g, Cpu& c) {
    const uint32_t info = c.arg(1);
    if (!writable(g.mem, info, kMmioInfoSize)) return kMmsysErrInvalParam;
    zero_guest(g.mem, info, kMmioInfoSize);
    return kMmsysErrInvalHandle;
}

// The chunk block is zeroed when it is writable. No MMIO handle is ever valid.
inline uint32_t mmio_chunk(Guest& g, Cpu& c) {
    const uint32_t chunk = c.arg(1);
    if (!writable(g.mem, chunk, kMmCkInfoSize)) return kMmsysErrInvalParam;
    zero_guest(g.mem, chunk, kMmCkInfoSize);
    return kMmsysErrInvalHandle;
}

// Read and seek fail with -1, which is the failure value of both.
inline uint32_t mmio_failed(Cpu&) { return kMmioFailed; }

// ---- msacm32.dll ----

// No ACM driver exists, so no format can be suggested. The destination is zeroed when it is writable and small enough.
inline uint32_t acm_format_suggest(Guest& g, Cpu& c) {
    const uint32_t src = c.arg(1), dst = c.arg(2), dst_bytes = c.arg(3);
    if (src == 0u || dst == 0u) return kMmsysErrInvalParam;
    if (dst_bytes <= kMaxStruct && writable(g.mem, dst, dst_bytes)) zero_guest(g.mem, dst, dst_bytes);
    return kAcmErrNotPossible;
}

// No ACM driver exists, so no stream can be opened. The stream handle is zeroed when it is writable.
inline uint32_t acm_stream_open(Guest& g, Cpu& c) {
    const uint32_t stream = c.arg(0), src = c.arg(2), dst = c.arg(3);
    if (!writable(g.mem, stream, 4)) return kMmsysErrInvalParam;
    g.mem.w32(stream, 0u);
    if (src == 0u || dst == 0u) return kMmsysErrInvalParam;
    return kAcmErrNotPossible;
}

// Binds a route unless the name is already bound.
inline void bind_route(Guest& g, const char* dll, const char* name, unsigned argc, std::function<uint32_t(Cpu&)> fn) {
    if (g.reg.map.count({std::string(dll), Registry::key_sym(name)})) return;
    g.reg.add(dll, name, Conv::Stdcall, argc, std::move(fn));
}

}  // namespace wave6_media

// Registers the 52 exports above. Names that are already bound are left alone, so a second call changes nothing.
inline void register_wave6_media_routes(Guest& g) {
    auto st = std::make_shared<wave6_media::State>();

    // gdiplus.dll (23)
    wave6_media::bind_route(g, "gdiplus.dll", "GdipAlloc", 1, [&g, st](Cpu& c) -> uint32_t { return wave6_media::gdip_alloc(g, *st, c); });
    wave6_media::bind_route(g, "gdiplus.dll", "GdipFree", 1, [&g, st](Cpu& c) -> uint32_t { return wave6_media::gdip_free(g, *st, c); });
    wave6_media::bind_route(g, "gdiplus.dll", "GdipCreateBitmapFromScan0", 6, [&g, st](Cpu& c) -> uint32_t { return wave6_media::gdip_create_bitmap_from_scan0(g, *st, c); });
    wave6_media::bind_route(g, "gdiplus.dll", "GdipCloneImage", 2, [&g, st](Cpu& c) -> uint32_t { return wave6_media::gdip_clone_image(g, *st, c); });
    wave6_media::bind_route(g, "gdiplus.dll", "GdipDisposeImage", 1, [st](Cpu& c) -> uint32_t { return wave6_media::erase_handle(st->images, c.arg(0)); });
    wave6_media::bind_route(g, "gdiplus.dll", "GdipGetImageWidth", 2, [&g, st](Cpu& c) -> uint32_t { return wave6_media::gdip_image_size(g, *st, c, true); });
    wave6_media::bind_route(g, "gdiplus.dll", "GdipGetImageHeight", 2, [&g, st](Cpu& c) -> uint32_t { return wave6_media::gdip_image_size(g, *st, c, false); });
    wave6_media::bind_route(g, "gdiplus.dll", "GdipBitmapGetPixel", 4, [&g, st](Cpu& c) -> uint32_t { return wave6_media::gdip_bitmap_get_pixel(g, *st, c); });
    wave6_media::bind_route(g, "gdiplus.dll", "GdipBitmapSetPixel", 4, [st](Cpu& c) -> uint32_t { return wave6_media::gdip_bitmap_set_pixel(*st, c); });
    wave6_media::bind_route(g, "gdiplus.dll", "GdipGetImageGraphicsContext", 2, [&g, st](Cpu& c) -> uint32_t { return wave6_media::gdip_get_image_graphics_context(g, *st, c); });
    wave6_media::bind_route(g, "gdiplus.dll", "GdipDeleteGraphics", 1, [st](Cpu& c) -> uint32_t { return wave6_media::erase_handle(st->graphics, c.arg(0)); });
    wave6_media::bind_route(g, "gdiplus.dll", "GdipDrawImageRectI", 6, [st](Cpu& c) -> uint32_t { return wave6_media::gdip_draw_image_rect_i(*st, c); });
    wave6_media::bind_route(g, "gdiplus.dll", "GdipCreateFontFamilyFromName", 3, [&g](Cpu& c) -> uint32_t { return wave6_media::gdip_create_font_family_from_name(g, c); });
    wave6_media::bind_route(g, "gdiplus.dll", "GdipGetGenericFontFamilySansSerif", 1, [&g, st](Cpu& c) -> uint32_t { return wave6_media::gdip_get_generic_sans_serif(g, *st, c); });
    wave6_media::bind_route(g, "gdiplus.dll", "GdipDeleteFontFamily", 1, [st](Cpu& c) -> uint32_t { return wave6_media::gdip_delete_font_family(*st, c); });
    wave6_media::bind_route(g, "gdiplus.dll", "GdipCreateFont", 5, [&g, st](Cpu& c) -> uint32_t { return wave6_media::gdip_create_font(g, *st, c); });
    wave6_media::bind_route(g, "gdiplus.dll", "GdipDeleteFont", 1, [st](Cpu& c) -> uint32_t { return wave6_media::erase_handle(st->fonts, c.arg(0)); });
    wave6_media::bind_route(g, "gdiplus.dll", "GdipCreateSolidFill", 2, [&g, st](Cpu& c) -> uint32_t { return wave6_media::gdip_create_solid_fill(g, *st, c); });
    wave6_media::bind_route(g, "gdiplus.dll", "GdipDeleteBrush", 1, [st](Cpu& c) -> uint32_t { return wave6_media::erase_handle(st->brushes, c.arg(0)); });
    wave6_media::bind_route(g, "gdiplus.dll", "GdipStringFormatGetGenericTypographic", 1, [&g, st](Cpu& c) -> uint32_t { return wave6_media::gdip_get_generic_typographic(g, *st, c); });
    wave6_media::bind_route(g, "gdiplus.dll", "GdipSetTextRenderingHint", 2, [st](Cpu& c) -> uint32_t { return wave6_media::gdip_set_text_rendering_hint(*st, c); });
    wave6_media::bind_route(g, "gdiplus.dll", "GdipMeasureString", 9, [&g, st](Cpu& c) -> uint32_t { return wave6_media::gdip_measure_string(g, *st, c); });
    wave6_media::bind_route(g, "gdiplus.dll", "GdipDrawString", 7, [st](Cpu& c) -> uint32_t { return wave6_media::gdip_draw_string(*st, c); });

    // winmm.dll (23)
    wave6_media::bind_route(g, "winmm.dll", "midiInAddBuffer", 3, [](Cpu& c) -> uint32_t { return wave6_media::bad_handle_with_struct(c); });
    wave6_media::bind_route(g, "winmm.dll", "midiInClose", 1, [](Cpu& c) -> uint32_t { return wave6_media::bad_handle(c); });
    wave6_media::bind_route(g, "winmm.dll", "midiInGetDevCapsA", 3, [&g](Cpu& c) -> uint32_t { return wave6_media::midi_in_get_dev_caps_a(g, c); });
    wave6_media::bind_route(g, "winmm.dll", "midiInGetErrorTextA", 3, [&g](Cpu& c) -> uint32_t { return wave6_media::midi_in_get_error_text_a(g, c); });
    wave6_media::bind_route(g, "winmm.dll", "midiInGetNumDevs", 0, [](Cpu& c) -> uint32_t { return wave6_media::zero_count(c); });
    wave6_media::bind_route(g, "winmm.dll", "midiInOpen", 5, [&g](Cpu& c) -> uint32_t { return wave6_media::midi_in_open(g, c); });
    wave6_media::bind_route(g, "winmm.dll", "midiInPrepareHeader", 3, [](Cpu& c) -> uint32_t { return wave6_media::bad_handle_with_struct(c); });
    wave6_media::bind_route(g, "winmm.dll", "midiInReset", 1, [](Cpu& c) -> uint32_t { return wave6_media::bad_handle(c); });
    wave6_media::bind_route(g, "winmm.dll", "midiInStart", 1, [](Cpu& c) -> uint32_t { return wave6_media::bad_handle(c); });
    wave6_media::bind_route(g, "winmm.dll", "midiInStop", 1, [](Cpu& c) -> uint32_t { return wave6_media::bad_handle(c); });
    wave6_media::bind_route(g, "winmm.dll", "midiInUnprepareHeader", 3, [](Cpu& c) -> uint32_t { return wave6_media::bad_handle_with_struct(c); });
    wave6_media::bind_route(g, "winmm.dll", "mixerClose", 1, [](Cpu& c) -> uint32_t { return wave6_media::bad_handle(c); });
    wave6_media::bind_route(g, "winmm.dll", "mixerGetControlDetailsA", 3, [](Cpu& c) -> uint32_t { return wave6_media::bad_handle_with_struct(c); });
    wave6_media::bind_route(g, "winmm.dll", "mixerGetLineControlsA", 3, [](Cpu& c) -> uint32_t { return wave6_media::bad_handle_with_struct(c); });
    wave6_media::bind_route(g, "winmm.dll", "mixerGetLineInfoA", 3, [](Cpu& c) -> uint32_t { return wave6_media::bad_handle_with_struct(c); });
    wave6_media::bind_route(g, "winmm.dll", "mixerGetNumDevs", 0, [](Cpu& c) -> uint32_t { return wave6_media::zero_count(c); });
    wave6_media::bind_route(g, "winmm.dll", "mixerOpen", 5, [&g](Cpu& c) -> uint32_t { return wave6_media::mixer_open(g, c); });
    wave6_media::bind_route(g, "winmm.dll", "mmioAscend", 3, [&g](Cpu& c) -> uint32_t { return wave6_media::mmio_chunk(g, c); });
    wave6_media::bind_route(g, "winmm.dll", "mmioDescend", 4, [&g](Cpu& c) -> uint32_t { return wave6_media::mmio_chunk(g, c); });
    wave6_media::bind_route(g, "winmm.dll", "mmioGetInfo", 3, [&g](Cpu& c) -> uint32_t { return wave6_media::mmio_get_info(g, c); });
    wave6_media::bind_route(g, "winmm.dll", "mmioOpenA", 3, [&g](Cpu& c) -> uint32_t { return wave6_media::mmio_open_a(g, c); });
    wave6_media::bind_route(g, "winmm.dll", "mmioRead", 3, [](Cpu& c) -> uint32_t { return wave6_media::mmio_failed(c); });
    wave6_media::bind_route(g, "winmm.dll", "mmioSeek", 3, [](Cpu& c) -> uint32_t { return wave6_media::mmio_failed(c); });

    // msacm32.dll (6)
    wave6_media::bind_route(g, "msacm32.dll", "acmFormatSuggest", 5, [&g](Cpu& c) -> uint32_t { return wave6_media::acm_format_suggest(g, c); });
    wave6_media::bind_route(g, "msacm32.dll", "acmStreamClose", 2, [](Cpu& c) -> uint32_t { return wave6_media::bad_handle(c); });
    wave6_media::bind_route(g, "msacm32.dll", "acmStreamConvert", 3, [](Cpu& c) -> uint32_t { return wave6_media::bad_handle_with_struct(c); });
    wave6_media::bind_route(g, "msacm32.dll", "acmStreamOpen", 8, [&g](Cpu& c) -> uint32_t { return wave6_media::acm_stream_open(g, c); });
    wave6_media::bind_route(g, "msacm32.dll", "acmStreamPrepareHeader", 3, [](Cpu& c) -> uint32_t { return wave6_media::bad_handle_with_struct(c); });
    wave6_media::bind_route(g, "msacm32.dll", "acmStreamUnprepareHeader", 3, [](Cpu& c) -> uint32_t { return wave6_media::bad_handle_with_struct(c); });
}

}  // namespace x86
