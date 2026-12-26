// SPDX-License-Identifier: GPL-3.0-or-later
// Offline contract test for the Sweep #6 routes (x86_wave6_media_routes.h). All 52 names must be bound by
// register_wave6_media_routes() with their Wine stdcall argc, a name that is already bound must be left alone, and a second
// call must change nothing. Each route then runs through the registry with a sentinel just past its arguments and is checked
// against its GpStatus, MMSYSERR, MMIOERR or ACMERR result and the guest bytes it writes.
#include <cmath>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <string>
#include <vector>
#include "../host/x86/x86_wave6_media_routes.h"
using namespace x86;

static int checks, failures;
#define CHECK(value) do { ++checks; if (!(value)) { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #value); } } while (0)

struct Expected { const char* dll; const char* name; unsigned argc; };
// Stdcall dword counts from the Wine headers on disk: gdiplusmem.h (GdipAlloc, GdipFree), gdiplusflat.h (the other GDI+
// calls), mmsystem.h (winmm) and msacm.h (msacm32).
static const Expected expected[] = {
    {"gdiplus.dll", "GdipAlloc", 1}, {"gdiplus.dll", "GdipFree", 1}, {"gdiplus.dll", "GdipCreateBitmapFromScan0", 6},
    {"gdiplus.dll", "GdipCloneImage", 2}, {"gdiplus.dll", "GdipDisposeImage", 1}, {"gdiplus.dll", "GdipGetImageWidth", 2},
    {"gdiplus.dll", "GdipGetImageHeight", 2}, {"gdiplus.dll", "GdipBitmapGetPixel", 4}, {"gdiplus.dll", "GdipBitmapSetPixel", 4},
    {"gdiplus.dll", "GdipGetImageGraphicsContext", 2}, {"gdiplus.dll", "GdipDeleteGraphics", 1},
    {"gdiplus.dll", "GdipDrawImageRectI", 6}, {"gdiplus.dll", "GdipCreateFontFamilyFromName", 3},
    {"gdiplus.dll", "GdipGetGenericFontFamilySansSerif", 1}, {"gdiplus.dll", "GdipDeleteFontFamily", 1},
    {"gdiplus.dll", "GdipCreateFont", 5}, {"gdiplus.dll", "GdipDeleteFont", 1}, {"gdiplus.dll", "GdipCreateSolidFill", 2},
    {"gdiplus.dll", "GdipDeleteBrush", 1}, {"gdiplus.dll", "GdipStringFormatGetGenericTypographic", 1},
    {"gdiplus.dll", "GdipSetTextRenderingHint", 2}, {"gdiplus.dll", "GdipMeasureString", 9}, {"gdiplus.dll", "GdipDrawString", 7},
    {"winmm.dll", "midiInAddBuffer", 3}, {"winmm.dll", "midiInClose", 1}, {"winmm.dll", "midiInGetDevCapsA", 3},
    {"winmm.dll", "midiInGetErrorTextA", 3}, {"winmm.dll", "midiInGetNumDevs", 0}, {"winmm.dll", "midiInOpen", 5},
    {"winmm.dll", "midiInPrepareHeader", 3}, {"winmm.dll", "midiInReset", 1}, {"winmm.dll", "midiInStart", 1},
    {"winmm.dll", "midiInStop", 1}, {"winmm.dll", "midiInUnprepareHeader", 3}, {"winmm.dll", "mixerClose", 1},
    {"winmm.dll", "mixerGetControlDetailsA", 3}, {"winmm.dll", "mixerGetLineControlsA", 3},
    {"winmm.dll", "mixerGetLineInfoA", 3}, {"winmm.dll", "mixerGetNumDevs", 0}, {"winmm.dll", "mixerOpen", 5},
    {"winmm.dll", "mmioAscend", 3}, {"winmm.dll", "mmioDescend", 4}, {"winmm.dll", "mmioGetInfo", 3},
    {"winmm.dll", "mmioOpenA", 3}, {"winmm.dll", "mmioRead", 3}, {"winmm.dll", "mmioSeek", 3},
    {"msacm32.dll", "acmFormatSuggest", 5}, {"msacm32.dll", "acmStreamClose", 2}, {"msacm32.dll", "acmStreamConvert", 3},
    {"msacm32.dll", "acmStreamOpen", 8}, {"msacm32.dll", "acmStreamPrepareHeader", 3},
    {"msacm32.dll", "acmStreamUnprepareHeader", 3},
};
static_assert(sizeof expected / sizeof expected[0] == 52, "sweep 6 is 52 names");

// Guest addresses: the stack sits at kStack and grows down, and every buffer comes from the guest heap.
constexpr uint32_t kStack = 0x2f000;
constexpr uint32_t kSentinel = 0xdeadbeefu;
constexpr uint32_t kUnmapped = 0x40000000u, kInvalid = 0xffffffffu, kHandle = 0x1234u;
constexpr uint32_t kGpOk = 0u, kGpInvalid = 2u, kGpOutOfMemory = 3u, kGpNotImplemented = 6u, kGpFamilyNotFound = 14u;
constexpr uint32_t kArgb = 0x0026200Au, kArgbRgb = 0x00022009u;
constexpr uint32_t kMmsysBadDevice = 2u, kMmsysInvalHandle = 5u, kMmsysNoDriver = 6u, kMmsysInvalParam = 11u;
constexpr uint32_t kMmsysBadErrNum = 9u, kMmioCannotOpen = 259u, kMmioFailed = 0xffffffffu, kAcmNotPossible = 512u;
constexpr uint32_t kMidiMapper = 0xffffffffu;
const char* const kGdip = "gdiplus.dll", *const kWinmm = "winmm.dll", *const kAcm = "msacm32.dll";

static uint32_t float_bits(float f) {
    uint32_t bits = 0;
    std::memcpy(&bits, &f, sizeof bits);
    return bits;
}

// Live blocks in the guest heap, so a test can show that a route left no block behind.
static size_t live_blocks(const GuestHeap& heap) {
    size_t n = 0;
    for (const GuestHeap::Block& b : heap.blocks) {
        if (!b.free) ++n;
    }
    return n;
}

int main() {
    Memory mem;
    mem.map(0x1000, 0x30000, PROT_R | PROT_W | PROT_X);
    mem.map(TEB_ADDR, 0x1000, PROT_R | PROT_W);
    ThunkTable table;
    Host host;
    Registry reg;
    Guest guest(mem, host, reg);
    guest.cur_teb = 0x1000;
    Cpu cpu(mem, table);
    cpu.reg[ESP] = kStack;
    cpu.fs_base = 0x1000;

    // Registration. register_all() already binds all 52 routes; a second call adds nothing.
    guest.register_all();
    const size_t before = reg.map.size();
    register_wave6_media_routes(guest);
    CHECK(reg.map.size() == before);
    // On a blank registry, a pre-bound route stays untouched and only the other 51 names are added.
    {
        Registry blank;
        Guest g2(mem, host, blank);
        g2.cur_teb = 0x1000;
        blank.add("winmm.dll", "midiInGetNumDevs", Conv::Stdcall, 0, [](Cpu&) -> uint32_t { return 7u; });
        register_wave6_media_routes(g2);
        CHECK(blank.map.size() == 52);
        auto stub = blank.map.find({std::string("winmm.dll"), Registry::key_sym("midiInGetNumDevs")});
        CHECK(stub != blank.map.end() && stub->second.fn(cpu) == 7u);
    }
    const size_t names = reg.map.size(), ordinals = reg.ordinals.size();
    size_t gdi_bound = 0, winmm_bound = 0, acm_bound = 0;
    for (const Expected& e : expected) {
        auto it = reg.map.find({std::string(e.dll), Registry::key_sym(e.name)});
        CHECK(it != reg.map.end());
        if (it == reg.map.end()) continue;
        CHECK(it->second.argc == e.argc);
        if (std::string(e.dll) == "gdiplus.dll") ++gdi_bound;
        else if (std::string(e.dll) == "winmm.dll") ++winmm_bound;
        else ++acm_bound;
    }
    CHECK(gdi_bound == 23 && winmm_bound == 23 && acm_bound == 6);
    register_wave6_media_routes(guest);
    CHECK(reg.map.size() == names && reg.ordinals.size() == ordinals);

    // Calls dll!name with args in the stack slots. The dword just past the route's argc holds a sentinel that must survive.
    auto call = [&](const char* dll, const char* name, std::initializer_list<uint32_t> args) -> uint32_t {
        auto it = reg.map.find({std::string(dll), Registry::key_sym(name)});
        CHECK(it != reg.map.end());
        if (it == reg.map.end()) return 0u;
        CHECK(args.size() == it->second.argc);
        const uint32_t esp = cpu.reg[ESP];
        uint32_t index = 0;
        for (uint32_t v : args) mem.w32(esp + 4 + 4 * index++, v);
        mem.w32(esp + 4 + 4 * it->second.argc, kSentinel);
        mem.w32(cpu.fs_base + 0x34, 0u);
        const uint32_t ret = it->second.fn(cpu);
        CHECK(mem.r32(esp + 4 + 4 * it->second.argc) == kSentinel);
        return ret;
    };
    auto buf = [&](uint32_t bytes) -> uint32_t {
        const uint32_t p = guest.heap.alloc(bytes);
        const std::vector<uint8_t> zero(bytes, 0);
        mem.write_bytes(p, zero.data(), bytes);
        return p;
    };
    auto fill = [&](uint32_t p, uint32_t bytes, uint8_t value) {
        const std::vector<uint8_t> data(bytes, value);
        mem.write_bytes(p, data.data(), bytes);
    };
    auto put_ansi = [&](const std::string& s) -> uint32_t {
        const uint32_t p = buf(uint32_t(s.size() + 1));
        mem.write_bytes(p, s.c_str(), uint32_t(s.size() + 1));
        return p;
    };
    auto put_wide = [&](const std::u16string& s) -> uint32_t {
        const uint32_t p = buf(uint32_t(2 * (s.size() + 1)));
        for (size_t i = 0; i < s.size(); ++i) mem.w(p + uint32_t(2 * i), s[i], 2);
        return p;
    };
    // Reads the ARGB value at (x, y) of a bitmap through GdipBitmapGetPixel.
    auto pixel = [&](uint32_t image, uint32_t x, uint32_t y) -> uint32_t {
        const uint32_t color = buf(4);
        CHECK(call(kGdip, "GdipBitmapGetPixel", {image, x, y, color}) == kGpOk);
        return mem.r32(color);
    };

    // ---- GdipAlloc and GdipFree: guest heap blocks, released only when GdipAlloc made them ----
    {
        const size_t live = live_blocks(guest.heap);
        const uint32_t block = call(kGdip, "GdipAlloc", {64u});
        CHECK(block != 0u && guest.heap.size_of(block) >= 64u);
        CHECK(live_blocks(guest.heap) == live + 1);
        call(kGdip, "GdipFree", {block});
        CHECK(guest.heap.size_of(block) == 0u && live_blocks(guest.heap) == live);
        // A block from the heap that GdipAlloc did not make is left alone, and NULL is a no-op.
        const uint32_t foreign = guest.heap.alloc(32u);
        call(kGdip, "GdipFree", {foreign});
        CHECK(guest.heap.size_of(foreign) >= 32u);
        call(kGdip, "GdipFree", {0u});
        // A request above the cap gets NULL, and a second free of a released block changes nothing.
        CHECK(call(kGdip, "GdipAlloc", {0x10000001u}) == 0u);
        const uint32_t again = call(kGdip, "GdipAlloc", {16u});
        call(kGdip, "GdipFree", {again});
        call(kGdip, "GdipFree", {again});
        CHECK(live_blocks(guest.heap) == live + 1);  // only the foreign block remains
    }

    // ---- bitmaps: creation, sizes and pixels ----
    const uint32_t out = buf(4);
    CHECK(call(kGdip, "GdipCreateBitmapFromScan0", {3u, 2u, 0u, kArgb, 0u, out}) == kGpOk);
    const uint32_t bmp = mem.r32(out);
    CHECK(bmp != 0u);
    const uint32_t wout = buf(4), hout = buf(4);
    CHECK(call(kGdip, "GdipGetImageWidth", {bmp, wout}) == kGpOk && mem.r32(wout) == 3u);
    CHECK(call(kGdip, "GdipGetImageHeight", {bmp, hout}) == kGpOk && mem.r32(hout) == 2u);
    CHECK(pixel(bmp, 2, 1) == 0u);
    CHECK(call(kGdip, "GdipBitmapSetPixel", {bmp, 1u, 1u, 0xff112233u}) == kGpOk);
    CHECK(pixel(bmp, 1, 1) == 0xff112233u);
    const uint32_t color = buf(4);
    CHECK(call(kGdip, "GdipBitmapGetPixel", {bmp, 3u, 0u, color}) == kGpInvalid);
    CHECK(call(kGdip, "GdipBitmapGetPixel", {bmp, 0u, 2u, color}) == kGpInvalid);
    CHECK(call(kGdip, "GdipBitmapGetPixel", {bmp, kInvalid, 0u, color}) == kGpInvalid);
    CHECK(call(kGdip, "GdipBitmapGetPixel", {bmp, 0u, 0u, 0u}) == kGpInvalid);
    CHECK(call(kGdip, "GdipBitmapSetPixel", {bmp, 3u, 0u, 1u}) == kGpInvalid);
    CHECK(call(kGdip, "GdipBitmapSetPixel", {0u, 0u, 0u, 1u}) == kGpInvalid);
    CHECK(call(kGdip, "GdipGetImageWidth", {0u, wout}) == kGpInvalid);
    CHECK(call(kGdip, "GdipGetImageWidth", {bmp, 0u}) == kGpInvalid);

    // A failed create writes NULL, leaves no guest heap block behind, and names the reason.
    const uint32_t bad = buf(4);
    const uint32_t scan_small = buf(64);
    const size_t live_before_fail = live_blocks(guest.heap);
    mem.w32(bad, kSentinel);
    CHECK(call(kGdip, "GdipCreateBitmapFromScan0", {0u, 2u, 0u, kArgb, 0u, bad}) == kGpInvalid && mem.r32(bad) == 0u);
    CHECK(call(kGdip, "GdipCreateBitmapFromScan0", {0x7fffffffu, 2u, 0u, kArgb, 0u, bad}) == kGpInvalid);
    CHECK(call(kGdip, "GdipCreateBitmapFromScan0", {2u, 0x7fffffffu, 0u, kArgb, 0u, bad}) == kGpInvalid);
    CHECK(call(kGdip, "GdipCreateBitmapFromScan0", {5000u, 5000u, 0u, kArgb, 0u, bad}) == kGpInvalid);  // 100 MB, over the cap
    CHECK(call(kGdip, "GdipCreateBitmapFromScan0", {3u, 2u, 0u, kArgbRgb, 0u, bad}) == kGpNotImplemented);
    CHECK(call(kGdip, "GdipCreateBitmapFromScan0", {3u, 2u, 0u, kArgb, 0u, 0u}) == kGpInvalid);
    CHECK(call(kGdip, "GdipCreateBitmapFromScan0", {3u, 2u, 8u, kArgb, scan_small, bad}) == kGpInvalid);  // stride < width * 4
    CHECK(call(kGdip, "GdipCreateBitmapFromScan0", {3u, 2u, 12u, kArgb, kUnmapped, bad}) == kGpInvalid);  // unmapped
    CHECK(call(kGdip, "GdipCreateBitmapFromScan0", {3u, 2u, 12u, kArgb, 0xfffffff0u, bad}) == kGpInvalid);  // wraps
    CHECK(live_blocks(guest.heap) == live_before_fail);

    // A bitmap made from a scan0 buffer copies its rows, honouring the stride. The padding bytes after each row are skipped.
    const uint32_t scan = buf(24);
    mem.w32(scan + 0, 0x11111111u);
    mem.w32(scan + 4, 0x22222222u);
    mem.w32(scan + 8, 0x99999999u);  // padding
    mem.w32(scan + 12, 0x33333333u);
    mem.w32(scan + 16, 0x44444444u);
    CHECK(call(kGdip, "GdipCreateBitmapFromScan0", {2u, 2u, 12u, kArgb, scan, out}) == kGpOk);
    const uint32_t scan_bmp = mem.r32(out);
    CHECK(pixel(scan_bmp, 0, 0) == 0x11111111u && pixel(scan_bmp, 1, 0) == 0x22222222u);
    CHECK(pixel(scan_bmp, 0, 1) == 0x33333333u && pixel(scan_bmp, 1, 1) == 0x44444444u);
    // Later guest writes to the scan0 buffer do not reach the bitmap, which keeps its own copy.
    mem.w32(scan, 0u);
    CHECK(pixel(scan_bmp, 0, 0) == 0x11111111u);

    // ---- cloning and disposal ----
    const uint32_t clone_out = buf(4);
    CHECK(call(kGdip, "GdipCloneImage", {bmp, clone_out}) == kGpOk);
    const uint32_t clone = mem.r32(clone_out);
    CHECK(clone != 0u && clone != bmp && pixel(clone, 1, 1) == 0xff112233u);
    CHECK(call(kGdip, "GdipBitmapSetPixel", {bmp, 1u, 1u, 0xff00ff00u}) == kGpOk);
    CHECK(pixel(clone, 1, 1) == 0xff112233u && pixel(bmp, 1, 1) == 0xff00ff00u);
    CHECK(call(kGdip, "GdipCloneImage", {0u, clone_out}) == kGpInvalid && mem.r32(clone_out) == 0u);
    CHECK(call(kGdip, "GdipDisposeImage", {clone}) == kGpOk);
    CHECK(call(kGdip, "GdipDisposeImage", {clone}) == kGpInvalid);
    CHECK(call(kGdip, "GdipDisposeImage", {0u}) == kGpInvalid);
    CHECK(call(kGdip, "GdipGetImageWidth", {clone, wout}) == kGpInvalid);

    // ---- live bitmap budget: 64 MiB of ARGB pixels. The bytes come back when the last owner of a bitmap lets go. ----
    {
        const uint32_t big_out = buf(4);
        uint32_t big[3] = {0u, 0u, 0u};
        for (uint32_t i = 0; i < 3; ++i) {
            CHECK(call(kGdip, "GdipCreateBitmapFromScan0", {2048u, 2048u, 0u, kArgb, 0u, big_out}) == kGpOk);
            big[i] = mem.r32(big_out);
        }
        // Three 16 MiB bitmaps hold 48 MiB, so a fourth is over the budget, with the small bitmaps above still counted.
        mem.w32(big_out, kSentinel);
        CHECK(call(kGdip, "GdipCreateBitmapFromScan0", {2048u, 2048u, 0u, kArgb, 0u, big_out}) == kGpOutOfMemory);
        CHECK(mem.r32(big_out) == 0u);
        // A graphics object keeps its bitmap alive, so disposing the image does not give the bytes back.
        const uint32_t big_gfx_out = buf(4);
        CHECK(call(kGdip, "GdipGetImageGraphicsContext", {big[0], big_gfx_out}) == kGpOk);
        const uint32_t big_gfx = mem.r32(big_gfx_out);
        CHECK(call(kGdip, "GdipDisposeImage", {big[0]}) == kGpOk);
        CHECK(call(kGdip, "GdipCreateBitmapFromScan0", {2048u, 2048u, 0u, kArgb, 0u, big_out}) == kGpOutOfMemory);
        // Deleting the graphics object releases the last owner, so a 16 MiB bitmap fits again.
        CHECK(call(kGdip, "GdipDeleteGraphics", {big_gfx}) == kGpOk);
        CHECK(call(kGdip, "GdipCreateBitmapFromScan0", {2048u, 2048u, 0u, kArgb, 0u, big_out}) == kGpOk);
        const uint32_t big_new = mem.r32(big_out);
        // Two originals and the new bitmap hold 48 MiB, so a clone of 16 MiB is over the budget and writes NULL.
        mem.w32(big_out, kSentinel);
        CHECK(call(kGdip, "GdipCloneImage", {big[1], big_out}) == kGpOutOfMemory && mem.r32(big_out) == 0u);
        // Disposing one original restores the room, and the clone fits.
        CHECK(call(kGdip, "GdipDisposeImage", {big[1]}) == kGpOk);
        CHECK(call(kGdip, "GdipCloneImage", {big[2], big_out}) == kGpOk);
        const uint32_t big_clone = mem.r32(big_out);
        CHECK(big_clone != 0u);
        CHECK(call(kGdip, "GdipDisposeImage", {big_clone}) == kGpOk);
        CHECK(call(kGdip, "GdipDisposeImage", {big_new}) == kGpOk);
        CHECK(call(kGdip, "GdipDisposeImage", {big[2]}) == kGpOk);
    }

    // ---- graphics: a graphics object draws into the bitmap it came from ----
    const uint32_t src_out = buf(4), dst_out = buf(4), gfx_out = buf(4);
    CHECK(call(kGdip, "GdipCreateBitmapFromScan0", {1u, 1u, 0u, kArgb, 0u, src_out}) == kGpOk);
    const uint32_t src = mem.r32(src_out);
    CHECK(call(kGdip, "GdipBitmapSetPixel", {src, 0u, 0u, 0xffabcdefu}) == kGpOk);
    CHECK(call(kGdip, "GdipCreateBitmapFromScan0", {4u, 4u, 0u, kArgb, 0u, dst_out}) == kGpOk);
    const uint32_t dst = mem.r32(dst_out);
    CHECK(call(kGdip, "GdipGetImageGraphicsContext", {dst, gfx_out}) == kGpOk);
    const uint32_t gfx = mem.r32(gfx_out);
    CHECK(gfx != 0u);
    CHECK(call(kGdip, "GdipDrawImageRectI", {gfx, src, 0u, 0u, 2u, 2u}) == kGpOk);
    CHECK(pixel(dst, 0, 0) == 0xffabcdefu && pixel(dst, 1, 0) == 0xffabcdefu);
    CHECK(pixel(dst, 0, 1) == 0xffabcdefu && pixel(dst, 1, 1) == 0xffabcdefu);
    CHECK(pixel(dst, 2, 0) == 0u && pixel(dst, 0, 2) == 0u);
    // The rectangle is clipped to the target. Only the column x = 0 of row 3 is inside, and row 4 is off the bitmap.
    CHECK(call(kGdip, "GdipDrawImageRectI", {gfx, src, kInvalid, 3u, 2u, 2u}) == kGpOk);
    CHECK(pixel(dst, 0, 3) == 0xffabcdefu && pixel(dst, 1, 3) == 0u);
    CHECK(call(kGdip, "GdipDrawImageRectI", {gfx, src, 0u, 0u, 0u, 2u}) == kGpInvalid);
    CHECK(call(kGdip, "GdipDrawImageRectI", {0u, src, 0u, 0u, 2u, 2u}) == kGpInvalid);
    CHECK(call(kGdip, "GdipDrawImageRectI", {gfx, 0u, 0u, 0u, 2u, 2u}) == kGpInvalid);
    CHECK(call(kGdip, "GdipDeleteGraphics", {gfx}) == kGpOk);
    CHECK(call(kGdip, "GdipDeleteGraphics", {gfx}) == kGpInvalid);
    CHECK(call(kGdip, "GdipDrawImageRectI", {gfx, src, 0u, 0u, 2u, 2u}) == kGpInvalid);
    CHECK(call(kGdip, "GdipGetImageGraphicsContext", {0u, gfx_out}) == kGpInvalid && mem.r32(gfx_out) == 0u);
    CHECK(call(kGdip, "GdipCreateBitmapFromScan0", {1u, 1u, 0u, kArgb, 0u, out}) == kGpOk);
    CHECK(call(kGdip, "GdipGetImageGraphicsContext", {mem.r32(out), gfx_out}) == kGpOk);
    const uint32_t gfx2 = mem.r32(gfx_out);
    CHECK(call(kGdip, "GdipSetTextRenderingHint", {gfx2, 4u}) == kGpOk);
    CHECK(call(kGdip, "GdipSetTextRenderingHint", {gfx2, 6u}) == kGpInvalid);
    CHECK(call(kGdip, "GdipSetTextRenderingHint", {0u, 4u}) == kGpInvalid);

    // ---- self draw: a bitmap drawn onto its own graphics reads its original pixels ----
    {
        const uint32_t row_out = buf(4), row_gfx_out = buf(4);
        CHECK(call(kGdip, "GdipCreateBitmapFromScan0", {4u, 1u, 0u, kArgb, 0u, row_out}) == kGpOk);
        const uint32_t row = mem.r32(row_out);
        const uint32_t a = 0xff0000aau, b = 0xff00bb00u, c = 0xffcc0000u, d = 0xff0000ddu;
        CHECK(call(kGdip, "GdipBitmapSetPixel", {row, 0u, 0u, a}) == kGpOk);
        CHECK(call(kGdip, "GdipBitmapSetPixel", {row, 1u, 0u, b}) == kGpOk);
        CHECK(call(kGdip, "GdipBitmapSetPixel", {row, 2u, 0u, c}) == kGpOk);
        CHECK(call(kGdip, "GdipBitmapSetPixel", {row, 3u, 0u, d}) == kGpOk);
        CHECK(call(kGdip, "GdipGetImageGraphicsContext", {row, row_gfx_out}) == kGpOk);
        const uint32_t row_gfx = mem.r32(row_gfx_out);
        // Columns 1 to 3 take source columns 0, 1 and 2, stretched from width 4 to width 3. Each reads the original pixel,
        // so the result is a, a, b, c. Reading the pixels written earlier in the same call would give a, a, a, a.
        CHECK(call(kGdip, "GdipDrawImageRectI", {row_gfx, row, 1u, 0u, 3u, 1u}) == kGpOk);
        CHECK(pixel(row, 0, 0) == a && pixel(row, 1, 0) == a && pixel(row, 2, 0) == b && pixel(row, 3, 0) == c);

        // A disposed source is invalid. A disposed target keeps its pixels for the graphics object that draws into it.
        const uint32_t tmp_out = buf(4);
        CHECK(call(kGdip, "GdipCreateBitmapFromScan0", {1u, 1u, 0u, kArgb, 0u, tmp_out}) == kGpOk);
        const uint32_t tmp = mem.r32(tmp_out);
        CHECK(call(kGdip, "GdipDisposeImage", {tmp}) == kGpOk);
        CHECK(call(kGdip, "GdipDrawImageRectI", {row_gfx, tmp, 0u, 0u, 1u, 1u}) == kGpInvalid);
        CHECK(call(kGdip, "GdipCreateBitmapFromScan0", {1u, 1u, 0u, kArgb, 0u, tmp_out}) == kGpOk);
        const uint32_t live_src = mem.r32(tmp_out);
        CHECK(call(kGdip, "GdipDisposeImage", {row}) == kGpOk);
        CHECK(call(kGdip, "GdipDrawImageRectI", {row_gfx, live_src, 0u, 0u, 1u, 1u}) == kGpOk);
        CHECK(call(kGdip, "GdipDisposeImage", {live_src}) == kGpOk);
        CHECK(call(kGdip, "GdipDeleteGraphics", {row_gfx}) == kGpOk);
    }

    // ---- fonts, families, brushes and string formats ----
    const uint32_t fam_out = buf(4);
    CHECK(call(kGdip, "GdipCreateFontFamilyFromName", {put_wide(u"Arial"), 0u, fam_out}) == kGpFamilyNotFound);
    CHECK(mem.r32(fam_out) == 0u);
    CHECK(call(kGdip, "GdipCreateFontFamilyFromName", {0u, 0u, fam_out}) == kGpInvalid);
    CHECK(call(kGdip, "GdipCreateFontFamilyFromName", {put_wide(u"Arial"), 0x1000u, fam_out}) == kGpInvalid);
    CHECK(call(kGdip, "GdipCreateFontFamilyFromName", {kUnmapped, 0u, fam_out}) == kGpInvalid);
    // A name with no terminator within the cap is refused.
    const uint32_t long_name = buf(2 * 258);
    fill(long_name, 2 * 257, 'A');
    CHECK(call(kGdip, "GdipCreateFontFamilyFromName", {long_name, 0u, fam_out}) == kGpInvalid);

    CHECK(call(kGdip, "GdipGetGenericFontFamilySansSerif", {fam_out}) == kGpOk);
    const uint32_t sans = mem.r32(fam_out);
    CHECK(sans != 0u);
    CHECK(call(kGdip, "GdipGetGenericFontFamilySansSerif", {fam_out}) == kGpOk && mem.r32(fam_out) == sans);
    const uint32_t font_out = buf(4);
    CHECK(call(kGdip, "GdipCreateFont", {sans, float_bits(12.0f), 0u, 3u, font_out}) == kGpOk);
    const uint32_t font = mem.r32(font_out);
    CHECK(font != 0u);
    CHECK(call(kGdip, "GdipCreateFont", {sans, float_bits(0.0f), 0u, 3u, font_out}) == kGpInvalid && mem.r32(font_out) == 0u);
    CHECK(call(kGdip, "GdipCreateFont", {sans, float_bits(std::nanf("")), 0u, 3u, font_out}) == kGpInvalid);
    CHECK(call(kGdip, "GdipCreateFont", {sans, float_bits(12.0f), 0x10u, 3u, font_out}) == kGpInvalid);
    CHECK(call(kGdip, "GdipCreateFont", {sans, float_bits(12.0f), 0u, 7u, font_out}) == kGpInvalid);
    CHECK(call(kGdip, "GdipCreateFont", {0x1000u, float_bits(12.0f), 0u, 3u, font_out}) == kGpInvalid);
    CHECK(call(kGdip, "GdipCreateFont", {sans, float_bits(12.0f), 0u, 3u, 0u}) == kGpInvalid);

    const uint32_t brush_out = buf(4);
    CHECK(call(kGdip, "GdipCreateSolidFill", {0xff000000u, brush_out}) == kGpOk);
    const uint32_t brush = mem.r32(brush_out);
    CHECK(brush != 0u);
    CHECK(call(kGdip, "GdipCreateSolidFill", {0xff000000u, 0u}) == kGpInvalid);

    const uint32_t fmt_out = buf(4);
    CHECK(call(kGdip, "GdipStringFormatGetGenericTypographic", {fmt_out}) == kGpOk);
    const uint32_t typo = mem.r32(fmt_out);
    CHECK(typo != 0u);
    CHECK(call(kGdip, "GdipStringFormatGetGenericTypographic", {fmt_out}) == kGpOk && mem.r32(fmt_out) == typo);
    CHECK(call(kGdip, "GdipStringFormatGetGenericTypographic", {0u}) == kGpInvalid);

    // Text layout and drawing: arguments are checked, then NotImplemented. The measure outputs are zeroed.
    const uint32_t text = put_wide(u"Hi");
    const uint32_t bounds = buf(16), fitted = buf(4), lines = buf(4);
    fill(bounds, 16, 0xff);
    mem.w32(fitted, kSentinel);
    mem.w32(lines, kSentinel);
    CHECK(call(kGdip, "GdipMeasureString", {gfx2, text, kInvalid, font, 0u, 0u, bounds, fitted, lines}) == kGpNotImplemented);
    CHECK(mem.r32(bounds) == 0u && mem.r32(bounds + 12) == 0u && mem.r32(fitted) == 0u && mem.r32(lines) == 0u);
    CHECK(call(kGdip, "GdipMeasureString", {gfx2, text, kInvalid, font, 0u, typo, bounds, fitted, lines}) == kGpNotImplemented);
    CHECK(call(kGdip, "GdipMeasureString", {gfx2, text, kInvalid, 0x1000u, 0u, 0u, bounds, fitted, lines}) == kGpInvalid);
    CHECK(call(kGdip, "GdipMeasureString", {gfx2, 0u, kInvalid, font, 0u, 0u, bounds, fitted, lines}) == kGpInvalid);
    CHECK(call(kGdip, "GdipMeasureString", {gfx2, text, kInvalid, font, 0u, 0x5000u, bounds, fitted, lines}) == kGpInvalid);
    CHECK(call(kGdip, "GdipDrawString", {gfx2, text, kInvalid, font, 0u, typo, brush}) == kGpNotImplemented);
    CHECK(call(kGdip, "GdipDrawString", {gfx2, text, kInvalid, font, 0u, typo, 0x1000u}) == kGpInvalid);
    CHECK(call(kGdip, "GdipDrawString", {gfx2, text, kInvalid, font, 0u, typo, 0u}) == kGpInvalid);

    // Deletes: each handle works once. A family, a font and a brush are invalid after their delete.
    CHECK(call(kGdip, "GdipDeleteBrush", {brush}) == kGpOk);
    CHECK(call(kGdip, "GdipDeleteBrush", {brush}) == kGpInvalid);
    CHECK(call(kGdip, "GdipDeleteFont", {font}) == kGpOk);
    CHECK(call(kGdip, "GdipDeleteFont", {font}) == kGpInvalid);
    CHECK(call(kGdip, "GdipDeleteFontFamily", {sans}) == kGpOk);
    CHECK(call(kGdip, "GdipDeleteFontFamily", {sans}) == kGpInvalid);
    CHECK(call(kGdip, "GdipCreateFont", {sans, float_bits(12.0f), 0u, 3u, font_out}) == kGpInvalid);
    CHECK(call(kGdip, "GdipGetGenericFontFamilySansSerif", {fam_out}) == kGpOk && mem.r32(fam_out) != sans);
    CHECK(call(kGdip, "GdipCreateFontFamilyFromName", {put_wide(u"Arial"), 0u, fam_out}) == kGpFamilyNotFound);

    // ---- handles: the last valid handle is issued once, then 0, and the counter never wraps ----
    {
        wave6_media::State spent;
        spent.next = 0xfffffff0u;
        CHECK(spent.handle() == 0xfffffff0u);
        CHECK(spent.handle() == 0u);
        CHECK(spent.handle() == 0u);
        // A call that needs a new handle then fails with OutOfMemory and writes NULL.
        const uint32_t typo_out = buf(4);
        mem.w32(typo_out, kSentinel);
        mem.w32(cpu.reg[ESP] + 4, typo_out);
        CHECK(wave6_media::gdip_get_generic_typographic(guest, spent, cpu) == kGpOutOfMemory && mem.r32(typo_out) == 0u);
    }

    // ---- winmm.dll: no MIDI input, mixer or mmio device exists ----
    CHECK(call(kWinmm, "midiInGetNumDevs", {}) == 0u);
    CHECK(call(kWinmm, "mixerGetNumDevs", {}) == 0u);

    const uint32_t caps = buf(64);
    fill(caps, 64, 0xff);
    CHECK(call(kWinmm, "midiInGetDevCapsA", {0u, caps, 64u}) == kMmsysBadDevice && mem.r32(caps) == 0u && mem.r32(caps + 60) == 0u);
    fill(caps, 64, 0xff);
    CHECK(call(kWinmm, "midiInGetDevCapsA", {kMidiMapper, caps, 64u}) == kMmsysNoDriver && mem.r32(caps) == 0u);
    CHECK(call(kWinmm, "midiInGetDevCapsA", {0u, 0u, 64u}) == kMmsysInvalParam);
    CHECK(call(kWinmm, "midiInGetDevCapsA", {0u, caps, 0u}) == kMmsysInvalParam);
    CHECK(call(kWinmm, "midiInGetDevCapsA", {0u, caps, 0x200u}) == kMmsysInvalParam);
    CHECK(call(kWinmm, "midiInGetDevCapsA", {0u, kUnmapped, 64u}) == kMmsysInvalParam);

    const uint32_t error_text = buf(16);
    mem.w8(error_text, uint8_t('Z'));
    CHECK(call(kWinmm, "midiInGetErrorTextA", {1u, error_text, 16u}) == kMmsysBadErrNum && mem.r(error_text, 1) == 0u);
    CHECK(call(kWinmm, "midiInGetErrorTextA", {1u, 0u, 16u}) == kMmsysInvalParam);
    CHECK(call(kWinmm, "midiInGetErrorTextA", {1u, error_text, 0u}) == kMmsysInvalParam);

    const uint32_t hmi = buf(4);
    mem.w32(hmi, kSentinel);
    CHECK(call(kWinmm, "midiInOpen", {hmi, 0u, 0u, 0u, 0u}) == kMmsysBadDevice && mem.r32(hmi) == 0u);
    mem.w32(hmi, kSentinel);
    CHECK(call(kWinmm, "midiInOpen", {hmi, kMidiMapper, 0u, 0u, 0u}) == kMmsysNoDriver && mem.r32(hmi) == 0u);
    CHECK(call(kWinmm, "midiInOpen", {0u, 0u, 0u, 0u, 0u}) == kMmsysInvalParam);

    const uint32_t hdr = buf(32);
    CHECK(call(kWinmm, "midiInClose", {kHandle}) == kMmsysInvalHandle);
    CHECK(call(kWinmm, "midiInReset", {kHandle}) == kMmsysInvalHandle);
    CHECK(call(kWinmm, "midiInStart", {kHandle}) == kMmsysInvalHandle);
    CHECK(call(kWinmm, "midiInStop", {kHandle}) == kMmsysInvalHandle);
    CHECK(call(kWinmm, "midiInAddBuffer", {kHandle, hdr, 32u}) == kMmsysInvalHandle);
    CHECK(call(kWinmm, "midiInAddBuffer", {kHandle, 0u, 32u}) == kMmsysInvalParam);
    CHECK(call(kWinmm, "midiInPrepareHeader", {kHandle, hdr, 32u}) == kMmsysInvalHandle);
    CHECK(call(kWinmm, "midiInPrepareHeader", {kHandle, 0u, 32u}) == kMmsysInvalParam);
    CHECK(call(kWinmm, "midiInUnprepareHeader", {kHandle, hdr, 32u}) == kMmsysInvalHandle);
    CHECK(call(kWinmm, "midiInUnprepareHeader", {kHandle, 0u, 32u}) == kMmsysInvalParam);

    CHECK(call(kWinmm, "mixerOpen", {hmi, 0u, 0u, 0u, 0u}) == kMmsysNoDriver && mem.r32(hmi) == 0u);
    CHECK(call(kWinmm, "mixerOpen", {0u, 0u, 0u, 0u, 0u}) == kMmsysInvalParam);
    CHECK(call(kWinmm, "mixerClose", {kHandle}) == kMmsysInvalHandle);
    const uint32_t mixer_struct = buf(32);
    CHECK(call(kWinmm, "mixerGetLineControlsA", {kHandle, mixer_struct, 0u}) == kMmsysInvalHandle);
    CHECK(call(kWinmm, "mixerGetLineControlsA", {kHandle, 0u, 0u}) == kMmsysInvalParam);
    CHECK(call(kWinmm, "mixerGetLineInfoA", {kHandle, mixer_struct, 0u}) == kMmsysInvalHandle);
    CHECK(call(kWinmm, "mixerGetLineInfoA", {kHandle, 0u, 0u}) == kMmsysInvalParam);
    CHECK(call(kWinmm, "mixerGetControlDetailsA", {kHandle, mixer_struct, 0u}) == kMmsysInvalHandle);
    CHECK(call(kWinmm, "mixerGetControlDetailsA", {kHandle, 0u, 0u}) == kMmsysInvalParam);

    // mmio: the file open fails with MMIOERR_CANNOTOPEN, and every other handle is invalid.
    // MMIOINFO is 72 bytes on 32-bit Windows (mmsystem.h): hmmio sits at offset 68 and the last dword before it at 64.
    const uint32_t mmi = buf(72);
    fill(mmi, 72, 0xff);
    CHECK(call(kWinmm, "mmioOpenA", {put_ansi("x.wav"), mmi, 0u}) == 0u);
    CHECK(mem.r32(mmi + 12) == kMmioCannotOpen && mem.r32(mmi) == 0u && mem.r32(mmi + 60) == 0u);
    CHECK(mem.r32(mmi + 64) == 0u && mem.r32(mmi + 68) == 0u);
    CHECK(call(kWinmm, "mmioOpenA", {0u, 0u, 0u}) == 0u);
    fill(mmi, 72, 0xff);
    CHECK(call(kWinmm, "mmioGetInfo", {kHandle, mmi, 0u}) == kMmsysInvalHandle && mem.r32(mmi) == 0u && mem.r32(mmi + 60) == 0u);
    CHECK(mem.r32(mmi + 64) == 0u && mem.r32(mmi + 68) == 0u);
    CHECK(call(kWinmm, "mmioGetInfo", {kHandle, 0u, 0u}) == kMmsysInvalParam);
    const uint32_t chunk = buf(20);
    fill(chunk, 20, 0xff);
    CHECK(call(kWinmm, "mmioDescend", {kHandle, chunk, 0u, 0u}) == kMmsysInvalHandle && mem.r32(chunk) == 0u);
    CHECK(mem.r32(chunk + 16) == 0u);
    CHECK(call(kWinmm, "mmioDescend", {kHandle, 0u, 0u, 0u}) == kMmsysInvalParam);
    fill(chunk, 20, 0xff);
    CHECK(call(kWinmm, "mmioAscend", {kHandle, chunk, 0u}) == kMmsysInvalHandle && mem.r32(chunk + 4) == 0u);
    CHECK(call(kWinmm, "mmioAscend", {kHandle, 0u, 0u}) == kMmsysInvalParam);
    CHECK(call(kWinmm, "mmioRead", {kHandle, buf(4), 4u}) == kMmioFailed);
    CHECK(call(kWinmm, "mmioSeek", {kHandle, 0u, 0u}) == kMmioFailed);

    // ---- msacm32.dll: no ACM driver exists ----
    const uint32_t src_format = buf(18), dst_format = buf(40);
    fill(dst_format, 40, 0xff);
    CHECK(call(kAcm, "acmFormatSuggest", {0u, src_format, dst_format, 40u, 0u}) == kAcmNotPossible);
    CHECK(mem.r32(dst_format) == 0u && mem.r32(dst_format + 36) == 0u);
    CHECK(call(kAcm, "acmFormatSuggest", {0u, 0u, dst_format, 40u, 0u}) == kMmsysInvalParam);
    CHECK(call(kAcm, "acmFormatSuggest", {0u, src_format, 0u, 40u, 0u}) == kMmsysInvalParam);
    const uint32_t stream_out = buf(4);
    mem.w32(stream_out, kSentinel);
    CHECK(call(kAcm, "acmStreamOpen", {stream_out, 0u, src_format, dst_format, 0u, 0u, 0u, 0u}) == kAcmNotPossible);
    CHECK(mem.r32(stream_out) == 0u);
    CHECK(call(kAcm, "acmStreamOpen", {0u, 0u, src_format, dst_format, 0u, 0u, 0u, 0u}) == kMmsysInvalParam);
    CHECK(call(kAcm, "acmStreamOpen", {stream_out, 0u, 0u, dst_format, 0u, 0u, 0u, 0u}) == kMmsysInvalParam);
    CHECK(call(kAcm, "acmStreamClose", {kHandle, 0u}) == kMmsysInvalHandle);
    CHECK(call(kAcm, "acmStreamConvert", {kHandle, hdr, 0u}) == kMmsysInvalHandle);
    CHECK(call(kAcm, "acmStreamConvert", {kHandle, 0u, 0u}) == kMmsysInvalParam);
    CHECK(call(kAcm, "acmStreamPrepareHeader", {kHandle, hdr, 0u}) == kMmsysInvalHandle);
    CHECK(call(kAcm, "acmStreamPrepareHeader", {kHandle, 0u, 0u}) == kMmsysInvalParam);
    CHECK(call(kAcm, "acmStreamUnprepareHeader", {kHandle, hdr, 0u}) == kMmsysInvalHandle);
    CHECK(call(kAcm, "acmStreamUnprepareHeader", {kHandle, 0u, 0u}) == kMmsysInvalParam);

    std::printf("x86-wave6-media-routes: %d checks, %d failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
