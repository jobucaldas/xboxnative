// SPDX-License-Identifier: GPL-3.0-or-later
// Offline ASan+UBSan contract tests for Wave 4D PE32 x86 gdi32, advapi32, and ws2_32 tail routes
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <map>
#include <set>
#include <string>
#include <vector>
#include "../host/x86/x86_guest.h"
#include "../host/x86/x86_gdi_advapi_ws2.h"

using namespace x86;

static int g_checks = 0;
static int g_failures = 0;

#define CHECK(expr) do { \
    ++g_checks; \
    if (!(expr)) { \
        ++g_failures; \
        std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #expr); \
    } \
} while (0)

static std::string to_hex(const std::vector<uint8_t>& v) {
    static const char* kHex = "0123456789abcdef";
    std::string out;
    out.reserve(v.size() * 2);
    for (uint8_t b : v) {
        out.push_back(kHex[b >> 4]);
        out.push_back(kHex[b & 0xf]);
    }
    return out;
}

int main() {
    set_steam_client_registry(1, "steamclient.dll");

    Memory mem;
    mem.map(0x1000, 0x40000, PROT_R | PROT_W | PROT_X);
    mem.map(TEB_ADDR, 0x1000, PROT_R | PROT_W);

    ThunkTable table;
    Host host;
    Registry reg;
    Guest guest(mem, host, reg);
    guest.cur_teb = 0x1000;
    guest.register_all();
    register_gdi_advapi_ws2(guest);

    Cpu cpu(mem, table);
    cpu.reg[ESP] = 0x3f000;
    cpu.fs_base = 0x1000;

    std::set<std::pair<std::string, std::string>> exercised;
    auto call = [&](const char* dll, const char* name, std::initializer_list<uint32_t> args) -> uint32_t {
        const std::string key = Registry::key_sym(name);
        auto it = reg.map.find({dll, key});
        CHECK(it != reg.map.end());
        if (it == reg.map.end()) return 0xdeadbeefu;
        CHECK(it->second.conv == Conv::Stdcall);
        CHECK(it->second.argc == args.size());
        exercised.insert({dll, key});
        unsigned idx = 0;
        for (uint32_t v : args) mem.w32(cpu.reg[ESP] + 4u + 4u * idx++, v);
        mem.w32(cpu.fs_base + 0x34, 0);
        return it->second.fn(cpu);
    };
    auto err = [&]() { return mem.r32(cpu.fs_base + 0x34); };
    auto is_free = [&](uint32_t addr) {
        for (const auto& b : guest.heap.blocks)
            if (addr >= b.addr && addr < b.addr + b.size) return b.free;
        return true;
    };

    // ---- 1. GDI32: CreateDCA, GetCurrentObject, SetPixel/GetPixel, SetStretchBltMode, gamma, escapes ----
    {
        const uint32_t disp = guest.put_str("DISPLAY");
        const uint32_t disp1 = guest.put_str("\\\\.\\DISPLAY1");
        const uint32_t printer = guest.put_str("WINSPOOL");

        CHECK(call("gdi32.dll", "CreateDCA", {0, 0, 0, 0}) == 0 && err() == 87);
        CHECK(call("gdi32.dll", "CreateDCA", {printer, 0, 0, 0}) == 0 && err() == 87);
        CHECK(call("gdi32.dll", "CreateDCA", {0xdead0000u, 0, 0, 0}) == 0 && err() == 87);

        const uint32_t ddc = call("gdi32.dll", "CreateDCA", {disp, 0, 0, 0});
        CHECK(ddc != 0);
        CHECK(call("gdi32.dll", "GetDeviceCaps", {ddc, 12}) == 32); // BITSPIXEL on CreateDCA DC
        const uint32_t ddc2 = call("gdi32.dll", "CreateDCA", {0, disp1, 0, 0});
        CHECK(ddc2 != 0 && ddc2 != ddc);

        const uint32_t mdc = call("gdi32.dll", "CreateCompatibleDC", {0});
        const uint32_t bmp = call("gdi32.dll", "CreateCompatibleBitmap", {mdc, 8, 8});
        CHECK(mdc != 0 && bmp != 0);
        CHECK(call("gdi32.dll", "SelectObject", {ddc, bmp}) == 0 && err() == 6); // display DC refuses bitmap
        const uint32_t old_bmp = call("gdi32.dll", "SelectObject", {mdc, bmp});
        CHECK(old_bmp != 0);

        // GetCurrentObject
        CHECK(call("gdi32.dll", "GetCurrentObject", {0, 7}) == 0 && err() == 6);
        CHECK(call("gdi32.dll", "GetCurrentObject", {mdc, 7}) == bmp);
        CHECK(call("gdi32.dll", "GetCurrentObject", {mdc, 2}) == 0x73001000u);
        CHECK(call("gdi32.dll", "GetCurrentObject", {mdc, 1}) == 0x73001007u);
        CHECK(call("gdi32.dll", "GetCurrentObject", {mdc, 6}) == 0x7300100du);
        CHECK(call("gdi32.dll", "GetCurrentObject", {mdc, 5}) == 0);
        CHECK(call("gdi32.dll", "GetCurrentObject", {mdc, 99}) == 0 && err() == 87);

        // SetPixel / GetPixel
        CHECK(call("gdi32.dll", "SetPixel", {mdc, 3, 4, 0x00112233u}) == 0x00112233u);
        CHECK(call("gdi32.dll", "GetPixel", {mdc, 3, 4}) == 0x00112233u);
        CHECK(call("gdi32.dll", "GetPixel", {mdc, 8, 4}) == 0xffffffffu);
        CHECK(call("gdi32.dll", "SetPixel", {mdc, uint32_t(-1), 0, 0x00ff0000u}) == 0xffffffffu);
        CHECK(call("gdi32.dll", "GetPixel", {ddc, 0, 0}) == 0xffffffffu);

        // SetStretchBltMode
        CHECK(call("gdi32.dll", "SetStretchBltMode", {mdc, 0}) == 0 && err() == 87);
        CHECK(call("gdi32.dll", "SetStretchBltMode", {mdc, 5}) == 0 && err() == 87);
        CHECK(call("gdi32.dll", "SetStretchBltMode", {0x1234, 4}) == 0 && err() == 0);
        CHECK(call("gdi32.dll", "SetStretchBltMode", {mdc, 4}) == 1);
        CHECK(call("gdi32.dll", "SetStretchBltMode", {mdc, 3}) == 4);

        // Gamma ramps
        const uint32_t ramp = 0x10000;
        CHECK(call("gdi32.dll", "GetDeviceGammaRamp", {0, ramp}) == 0 && err() == 87);
        CHECK(call("gdi32.dll", "GetDeviceGammaRamp", {ddc, 0}) == 0 && err() == 87);
        CHECK(call("gdi32.dll", "GetDeviceGammaRamp", {ddc, ramp}) == 1);
        CHECK(mem.r(ramp, 2) == 0 && mem.r(ramp + 2, 2) == 257 && mem.r(ramp + 510, 2) == 65535);
        CHECK(mem.r(ramp + 512 + 20, 2) == 10 * 257);
        CHECK(call("gdi32.dll", "SetDeviceGammaRamp", {ddc, ramp}) == 0 && err() == 50);
        CHECK(call("gdi32.dll", "SetDeviceGammaRamp", {0, ramp}) == 0 && err() == 87);

        // Escape / ExtEscape
        CHECK(call("gdi32.dll", "ExtEscape", {ddc, 8, 0, 0, 0, 0}) == 0 && err() == 0);
        CHECK(call("gdi32.dll", "ExtEscape", {0, 8, 0, 0, 0, 0}) == 0 && err() == 6);
        CHECK(call("gdi32.dll", "Escape", {ddc, 8, 0, 0, 0}) == 0 && err() == 0);
        CHECK(call("gdi32.dll", "Escape", {0, 8, 0, 0, 0}) == 0 && err() == 6);

        // GetPaletteEntries
        CHECK(call("gdi32.dll", "GetPaletteEntries", {0, 0, 16, 0x11000}) == 0 && err() == 6);

        CHECK(call("gdi32.dll", "DeleteDC", {ddc}) == 1);
        CHECK(call("gdi32.dll", "DeleteDC", {ddc2}) == 1);
        CHECK(call("gdi32.dll", "SelectObject", {mdc, old_bmp}) == bmp);
        CHECK(call("gdi32.dll", "DeleteObject", {bmp}) == 1);
        CHECK(call("gdi32.dll", "DeleteDC", {mdc}) == 1);
    }

    // ---- 2. GDI32: SaveDC/RestoreDC, mapping mode, viewport/window org+ext, clipping, paths ----
    {
        const uint32_t dc = call("gdi32.dll", "CreateCompatibleDC", {0});
        const uint32_t bmp = call("gdi32.dll", "CreateCompatibleBitmap", {dc, 10, 10});
        const uint32_t old_bmp = call("gdi32.dll", "SelectObject", {dc, bmp});
        const uint32_t pt = 0x11000, sz = 0x11010, rc = 0x11020;

        CHECK(call("gdi32.dll", "SetMapMode", {0, 8}) == 0 && err() == 6);
        CHECK(call("gdi32.dll", "SetMapMode", {dc, 9}) == 0 && err() == 87);
        CHECK(call("gdi32.dll", "SetMapMode", {dc, 8}) == 1); // MM_TEXT -> MM_ANISOTROPIC

        CHECK(call("gdi32.dll", "SetViewportOrgEx", {dc, 5, uint32_t(-3), pt}) == 1 && mem.r32(pt) == 0 && mem.r32(pt + 4) == 0);
        CHECK(call("gdi32.dll", "OffsetViewportOrgEx", {dc, 2, 7, pt}) == 1 && int32_t(mem.r32(pt)) == 5 && int32_t(mem.r32(pt + 4)) == -3);
        CHECK(call("gdi32.dll", "SetViewportOrgEx", {dc, 0, 0, pt}) == 1 && int32_t(mem.r32(pt)) == 7 && int32_t(mem.r32(pt + 4)) == 4);
        CHECK(call("gdi32.dll", "SetViewportOrgEx", {0, 0, 0, 0}) == 0 && err() == 6);

        CHECK(call("gdi32.dll", "SetViewportExtEx", {dc, 100, 200, sz}) == 1 && mem.r32(sz) == 1 && mem.r32(sz + 4) == 1);
        CHECK(call("gdi32.dll", "SetWindowExtEx", {dc, 50, 40, sz}) == 1 && mem.r32(sz) == 1 && mem.r32(sz + 4) == 1);
        CHECK(call("gdi32.dll", "ScaleViewportExtEx", {dc, 3, 2, 1, 2, sz}) == 1 && mem.r32(sz) == 100 && mem.r32(sz + 4) == 200);
        CHECK(call("gdi32.dll", "ScaleWindowExtEx", {dc, 2, 1, 5, 2, sz}) == 1 && mem.r32(sz) == 50 && mem.r32(sz + 4) == 40);
        CHECK(call("gdi32.dll", "ScaleViewportExtEx", {dc, 1, 0, 1, 1, 0}) == 0 && err() == 87);
        CHECK(call("gdi32.dll", "ScaleWindowExtEx", {dc, 1, 1, 1, 0, 0}) == 0 && err() == 87);

        // SaveDC and RestoreDC
        const uint32_t saved1 = call("gdi32.dll", "SaveDC", {dc});
        CHECK(saved1 == 1);
        CHECK(call("gdi32.dll", "SetViewportExtEx", {dc, 999, 888, sz}) == 1 && mem.r32(sz) == 150 && mem.r32(sz + 4) == 100);
        CHECK(call("gdi32.dll", "SetWindowExtEx", {dc, 777, 666, sz}) == 1 && mem.r32(sz) == 100 && mem.r32(sz + 4) == 100);
        CHECK(call("gdi32.dll", "RestoreDC", {dc, 0}) == 0 && err() == 87);
        CHECK(call("gdi32.dll", "RestoreDC", {dc, 0xffffffffu}) == 1); // -1
        CHECK(call("gdi32.dll", "SetViewportExtEx", {dc, 10, 10, sz}) == 1 && mem.r32(sz) == 150 && mem.r32(sz + 4) == 100);
        CHECK(call("gdi32.dll", "RestoreDC", {dc, 1}) == 0 && err() == 87);

        // Clipping: ExcludeClipRect, GetClipBox, PtVisible, RectVisible
        CHECK(call("gdi32.dll", "GetClipBox", {dc, rc}) == 2); // SIMPLEREGION [0,0,10,10]
        CHECK(mem.r32(rc) == 0 && mem.r32(rc + 4) == 0 && mem.r32(rc + 8) == 10 && mem.r32(rc + 12) == 10);
        CHECK(call("gdi32.dll", "PtVisible", {dc, 5, 5}) == 1);
        CHECK(call("gdi32.dll", "PtVisible", {0, 5, 5}) == 0xffffffffu && err() == 6);
        CHECK(call("gdi32.dll", "ExcludeClipRect", {dc, 2, 2, 8, 8}) == 3); // COMPLEXREGION (4 border bands)
        CHECK(call("gdi32.dll", "PtVisible", {dc, 5, 5}) == 0);
        CHECK(call("gdi32.dll", "PtVisible", {dc, 1, 1}) == 1);
        mem.w32(rc, 3); mem.w32(rc + 4, 3); mem.w32(rc + 8, 7); mem.w32(rc + 12, 7);
        CHECK(call("gdi32.dll", "RectVisible", {dc, rc}) == 0);
        mem.w32(rc, 0); mem.w32(rc + 4, 0); mem.w32(rc + 8, 3); mem.w32(rc + 12, 3);
        CHECK(call("gdi32.dll", "RectVisible", {dc, rc}) == 1);
        CHECK(call("gdi32.dll", "RectVisible", {dc, 0}) == 0 && err() == 87);
        CHECK(call("gdi32.dll", "ExcludeClipRect", {dc, 0, 0, 10, 10}) == 1); // NULLREGION
        CHECK(call("gdi32.dll", "GetClipBox", {dc, rc}) == 1);
        CHECK(call("gdi32.dll", "GetClipBox", {dc, 0}) == 0 && err() == 87);

        // Paths: BeginPath, CloseFigure, EndPath, GetPath, AbortPath
        CHECK(call("gdi32.dll", "EndPath", {dc}) == 0 && err() == 1003);
        CHECK(call("gdi32.dll", "CloseFigure", {dc}) == 0 && err() == 1003);
        CHECK(call("gdi32.dll", "GetPath", {dc, 0, 0, 0}) == 0xffffffffu && err() == 1003);
        CHECK(call("gdi32.dll", "BeginPath", {dc}) == 1);
        CHECK(call("gdi32.dll", "CloseFigure", {dc}) == 1);
        CHECK(call("gdi32.dll", "EndPath", {dc}) == 1);
        CHECK(call("gdi32.dll", "GetPath", {dc, 0, 0, 0}) == 0);
        CHECK(call("gdi32.dll", "GetPath", {dc, 0, 0, 0xffffffffu}) == 0xffffffffu && err() == 87);
        CHECK(call("gdi32.dll", "AbortPath", {dc}) == 1);
        CHECK(call("gdi32.dll", "GetPath", {dc, 0, 0, 0}) == 0xffffffffu && err() == 1003);

        CHECK(call("gdi32.dll", "SelectObject", {dc, old_bmp}) == bmp);
        CHECK(call("gdi32.dll", "DeleteObject", {bmp}) == 1);
        CHECK(call("gdi32.dll", "DeleteDC", {dc}) == 1);
    }

    // ---- 3. GDI32: CreateDIBitmap, SetDIBits, GetBitmapBits, CreatePatternBrush, PatBlt, ExtTextOutW, fonts ----
    {
        const uint32_t dc = call("gdi32.dll", "CreateCompatibleDC", {0});
        const uint32_t bmi = 0x12000;
        const uint32_t src_bits = 0x12100;
        std::vector<uint8_t> zeros(64, 0);
        mem.write_bytes(bmi, zeros.data(), 40);
        mem.w32(bmi + 0, 40); // biSize
        mem.w32(bmi + 4, 2);  // biWidth
        mem.w32(bmi + 8, uint32_t(-2)); // top-down 2x2
        mem.w(bmi + 12, 1, 2); // biPlanes
        mem.w(bmi + 14, 32, 2); // biBitCount
        mem.w32(src_bits + 0, 0x00ff0000u);  // (0,0) red
        mem.w32(src_bits + 4, 0x0000ff00u);  // (1,0) green
        mem.w32(src_bits + 8, 0x000000ffu);  // (0,1) blue
        mem.w32(src_bits + 12, 0x00ffffffu); // (1,1) white

        CHECK(call("gdi32.dll", "CreateDIBitmap", {dc, 0, 0, 0, 0, 0}) == 0 && err() == 87);
        const uint32_t dib = call("gdi32.dll", "CreateDIBitmap", {dc, bmi, 4, src_bits, bmi, 0});
        CHECK(dib != 0);
        const uint32_t old_b = call("gdi32.dll", "SelectObject", {dc, dib});
        CHECK(call("gdi32.dll", "GetPixel", {dc, 0, 0}) == 0x000000ffu); // RGB(255,0,0)
        CHECK(call("gdi32.dll", "GetPixel", {dc, 1, 0}) == 0x0000ff00u); // RGB(0,255,0)
        CHECK(call("gdi32.dll", "GetPixel", {dc, 0, 1}) == 0x00ff0000u); // RGB(0,0,255)

        // GetBitmapBits
        const uint32_t out_bits = 0x12200;
        CHECK(call("gdi32.dll", "GetBitmapBits", {0, 16, out_bits}) == 0 && err() == 6);
        CHECK(call("gdi32.dll", "GetBitmapBits", {dib, 16, out_bits}) == 16);
        CHECK(mem.r32(out_bits) == 0x00ff0000u && mem.r32(out_bits + 12) == 0x00ffffffu);

        // SetDIBits updates row 0
        mem.w32(src_bits + 0, 0x00123456u);
        mem.w32(src_bits + 4, 0x00abcdefu);
        CHECK(call("gdi32.dll", "SetDIBits", {dc, dib, 0, 1, src_bits, bmi, 0}) == 1);
        CHECK(call("gdi32.dll", "GetPixel", {dc, 0, 0}) == 0x00563412u);
        CHECK(call("gdi32.dll", "SetDIBits", {dc, 0, 0, 1, src_bits, bmi, 0}) == 0 && err() == 87);

        // CreatePatternBrush + PatBlt
        CHECK(call("gdi32.dll", "CreatePatternBrush", {0}) == 0 && err() == 6);
        const uint32_t pat = call("gdi32.dll", "CreatePatternBrush", {dib});
        CHECK(pat != 0);
        const uint32_t canvas = call("gdi32.dll", "CreateCompatibleBitmap", {dc, 16, 16});
        CHECK(call("gdi32.dll", "SelectObject", {dc, canvas}) == dib);
        const uint32_t old_br = call("gdi32.dll", "SelectObject", {dc, pat});
        CHECK(call("gdi32.dll", "PatBlt", {dc, 0, 0, 4, 4, 0x00f00021u}) == 1); // PATCOPY
        CHECK(call("gdi32.dll", "GetPixel", {dc, 2, 2}) == 0x00563412u);       // tiled (0,0)
        CHECK(call("gdi32.dll", "PatBlt", {dc, 0, 0, 2, 2, 0x00000042u}) == 1); // BLACKNESS
        CHECK(call("gdi32.dll", "GetPixel", {dc, 0, 0}) == 0x00000000u);
        CHECK(call("gdi32.dll", "PatBlt", {dc, 0, 0, 2, 2, 0x00ff0062u}) == 1); // WHITENESS
        CHECK(call("gdi32.dll", "GetPixel", {dc, 0, 0}) == 0x00ffffffu);
        CHECK(call("gdi32.dll", "PatBlt", {dc, 0, 0, 2, 2, 0x00550009u}) == 1); // DSTINVERT
        CHECK(call("gdi32.dll", "GetPixel", {dc, 0, 0}) == 0x00000000u);
        CHECK(call("gdi32.dll", "PatBlt", {dc, 0, 0, 2, 2, 0x00cc0020u}) == 0 && err() == 50); // unsupported ROP

        // ExtTextOutW with ETO_OPAQUE and glyph rendering
        const uint32_t text_w = guest.put_wstr(u"A");
        const uint32_t text_rc = 0x12300;
        mem.w32(text_rc, 0); mem.w32(text_rc + 4, 0); mem.w32(text_rc + 8, 16); mem.w32(text_rc + 12, 16);
        call("gdi32.dll", "SetBkColor", {dc, 0x00102030u});
        call("gdi32.dll", "SetTextColor", {dc, 0x00ffffffu});
        CHECK(call("gdi32.dll", "ExtTextOutW", {dc, 0, 0, 2 | 4, text_rc, text_w, 1, 0}) == 1);
        CHECK(call("gdi32.dll", "GetPixel", {dc, 0, 0}) == 0x00102030u); // opaque rect background
        CHECK(call("gdi32.dll", "ExtTextOutW", {dc, 0, 0, 0, 0, 0, 1, 0}) == 0 && err() == 87);

        // AddFontResourceW / AddFontResourceExA (honest ERROR_NOT_SUPPORTED)
        CHECK(call("gdi32.dll", "AddFontResourceW", {guest.put_wstr(u"font.ttf")}) == 0 && err() == 50);
        CHECK(call("gdi32.dll", "AddFontResourceW", {0}) == 0 && err() == 87);
        CHECK(call("gdi32.dll", "AddFontResourceExA", {guest.put_str("font.ttf"), 0x10, 0}) == 0 && err() == 50);
        CHECK(call("gdi32.dll", "AddFontResourceExA", {guest.put_str("font.ttf"), 0x10, 1}) == 0 && err() == 87);

        // EnumFontFamiliesW invokes guest stdcall callback(elf, ntm, fontType, lParam)
        const uint32_t cb_addr = 0x12400;
        const uint32_t cb_out = 0x12500;
        // mov eax,[esp+16]; mov [0x12500],eax; mov eax,[esp+12]; mov [0x12504],eax; mov eax,7; ret 16
        const uint8_t enum_cb[] = {
            0x8B, 0x44, 0x24, 0x10, 0xA3, 0x00, 0x25, 0x01, 0x00,
            0x8B, 0x44, 0x24, 0x0C, 0xA3, 0x04, 0x25, 0x01, 0x00,
            0xB8, 0x07, 0x00, 0x00, 0x00, 0xC2, 0x10, 0x00
        };
        mem.write_bytes(cb_addr, enum_cb, sizeof(enum_cb));
        mem.w32(cb_out, 0); mem.w32(cb_out + 4, 0);
        CHECK(call("gdi32.dll", "EnumFontFamiliesW", {dc, 0, cb_addr, 0x55aa1234u}) == 7);
        CHECK(mem.r32(cb_out) == 0x55aa1234u && mem.r32(cb_out + 4) == 1u);
        CHECK(call("gdi32.dll", "EnumFontFamiliesW", {dc, guest.put_wstr(u"NoSuchFont"), cb_addr, 1}) == 1);
        CHECK(call("gdi32.dll", "EnumFontFamiliesW", {0, 0, cb_addr, 0}) == 0 && err() == 6);
        CHECK(call("gdi32.dll", "EnumFontFamiliesW", {dc, 0, 0, 0}) == 0 && err() == 87);

        // GetKerningPairsW, GetTextCharsetInfo, TranslateCharsetInfo
        CHECK(call("gdi32.dll", "GetKerningPairsW", {dc, 0, 0}) == 0);
        CHECK(call("gdi32.dll", "GetKerningPairsW", {dc, 4, 0}) == 0 && err() == 87);
        CHECK(call("gdi32.dll", "GetKerningPairsW", {0, 0, 0}) == 0 && err() == 6);

        const uint32_t sjis_font = call("gdi32.dll", "CreateFontW", {16, 0, 0, 0, 400, 0, 0, 0, 128, 0, 0, 0, 0, guest.put_wstr(u"MS Gothic")});
        const uint32_t old_fn = call("gdi32.dll", "SelectObject", {dc, sjis_font});
        const uint32_t fsig = 0x12600;
        CHECK(call("gdi32.dll", "GetTextCharsetInfo", {dc, fsig, 0}) == 128u);
        CHECK(mem.r32(fsig + 16) == 0x00020000u);
        CHECK(call("gdi32.dll", "GetTextCharsetInfo", {0, fsig, 0}) == 1u && err() == 6);

        const uint32_t csinfo = 0x12700;
        CHECK(call("gdi32.dll", "TranslateCharsetInfo", {128, csinfo, 1}) == 1); // TCI_SRCCHARSET
        CHECK(mem.r32(csinfo) == 128u && mem.r32(csinfo + 4) == 932u && mem.r32(csinfo + 24) == 0x00020000u);
        CHECK(call("gdi32.dll", "TranslateCharsetInfo", {1252, csinfo, 2}) == 1); // TCI_SRCCODEPAGE
        CHECK(mem.r32(csinfo) == 0u && mem.r32(csinfo + 4) == 1252u);
        CHECK(call("gdi32.dll", "TranslateCharsetInfo", {fsig + 16, csinfo, 3}) == 1); // TCI_SRCFONTSIG
        CHECK(mem.r32(csinfo) == 128u && mem.r32(csinfo + 4) == 932u);
        CHECK(call("gdi32.dll", "TranslateCharsetInfo", {999, csinfo, 1}) == 0 && err() == 87);
        CHECK(call("gdi32.dll", "TranslateCharsetInfo", {128, 0, 1}) == 0 && err() == 87);

        call("gdi32.dll", "SelectObject", {dc, old_fn});
        call("gdi32.dll", "SelectObject", {dc, old_br});
        call("gdi32.dll", "SelectObject", {dc, old_b});
        CHECK(call("gdi32.dll", "DeleteObject", {sjis_font}) == 1);
        CHECK(call("gdi32.dll", "DeleteObject", {pat}) == 1);
        CHECK(call("gdi32.dll", "DeleteObject", {canvas}) == 1);
        CHECK(call("gdi32.dll", "DeleteObject", {dib}) == 1);
        CHECK(call("gdi32.dll", "DeleteDC", {dc}) == 1);
    }

    // ---- 4. ADVAPI32: Registry routes ----
    {
        struct MockNode {
            std::map<std::u16string, uintptr_t> subkeys;
            std::map<std::u16string, std::pair<uint32_t, std::vector<uint8_t>>> values;
        };
        std::map<uintptr_t, MockNode> tree;
        uintptr_t next_h = 100;
        tree[0x80000001u] = MockNode{};

        host.registry_call = [&](Host::RegistryCall& q) {
            if (q.kind == Host::RegistryCall::Kind::Create || q.kind == Host::RegistryCall::Kind::Open) {
                auto it = tree.find(q.root);
                if (it == tree.end()) { q.status = 6; return; }
                auto& subs = it->second.subkeys;
                auto si = subs.find(q.subkey);
                if (si == subs.end()) {
                    if (q.kind == Host::RegistryCall::Kind::Open) { q.status = 2; return; }
                    uintptr_t nh = ++next_h;
                    subs[q.subkey] = nh;
                    tree[nh] = MockNode{};
                    q.result_handle = nh;
                    q.disposition = 1;
                    q.status = 0;
                } else {
                    q.result_handle = si->second;
                    q.disposition = 2;
                    q.status = 0;
                }
            } else if (q.kind == Host::RegistryCall::Kind::Set) {
                auto it = tree.find(q.handle);
                if (it == tree.end()) { q.status = 6; return; }
                it->second.values[q.name] = {q.type, q.data};
                q.status = 0;
            } else if (q.kind == Host::RegistryCall::Kind::Query) {
                auto it = tree.find(q.handle);
                if (it == tree.end()) { q.status = 6; return; }
                auto vi = it->second.values.find(q.name);
                if (vi == it->second.values.end()) { q.status = 2; return; }
                q.type = vi->second.first;
                q.data = vi->second.second;
                q.status = 0;
            } else if (q.kind == Host::RegistryCall::Kind::EnumKey) {
                auto it = tree.find(q.handle);
                if (it == tree.end()) { q.status = 6; return; }
                uint32_t idx = 0;
                for (const auto& kv : it->second.subkeys) {
                    if (idx++ == q.index) { q.name = kv.first; q.status = 0; return; }
                }
                q.status = 259;
            } else if (q.kind == Host::RegistryCall::Kind::EnumValue) {
                auto it = tree.find(q.handle);
                if (it == tree.end()) { q.status = 6; return; }
                uint32_t idx = 0;
                for (const auto& kv : it->second.values) {
                    if (idx++ == q.index) {
                        q.name = kv.first;
                        q.type = kv.second.first;
                        q.data = kv.second.second;
                        q.status = 0;
                        return;
                    }
                }
                q.status = 259;
            } else if (q.kind == Host::RegistryCall::Kind::Close) {
                q.status = 0;
            } else {
                q.status = 50;
            }
        };

        const uint32_t hslot = 0x13000;
        const uint32_t sub = guest.put_wstr(u"Software\\TestGame");
        CHECK(call("advapi32.dll", "RegCreateKeyW", {0x80000001u, sub, hslot}) == 0);
        const uint32_t hkey = mem.r32(hslot);
        CHECK(hkey != 0);
        CHECK(call("advapi32.dll", "RegCreateKeyW", {0x80000001u, sub, 0}) == 87);

        // RegFlushKey
        CHECK(call("advapi32.dll", "RegFlushKey", {hkey}) == 0);
        CHECK(call("advapi32.dll", "RegFlushKey", {0xdead}) == 6);

        // Create a child subkey and test RegEnumKeyW
        const uint32_t child_slot = 0x13010;
        CHECK(call("advapi32.dll", "RegCreateKeyW", {hkey, guest.put_wstr(u"Profile"), child_slot}) == 0);
        const uint32_t enum_buf = 0x13100;
        CHECK(call("advapi32.dll", "RegEnumKeyW", {hkey, 0, enum_buf, 32}) == 0 && guest.wstr(enum_buf) == u"Profile");
        CHECK(call("advapi32.dll", "RegEnumKeyW", {hkey, 1, enum_buf, 32}) == 259);

        // RegSetValueW + RegQueryValueW (default REG_SZ value)
        const uint32_t val_str = guest.put_wstr(u"Hello");
        CHECK(call("advapi32.dll", "RegSetValueW", {hkey, 0, 4, val_str, 4}) == 87); // non-REG_SZ rejected
        CHECK(call("advapi32.dll", "RegSetValueW", {hkey, 0, 1, val_str, 0}) == 0);
        const uint32_t qbuf = 0x13200, qlen = 0x13240;
        mem.w32(qlen, 64);
        CHECK(call("advapi32.dll", "RegQueryValueW", {hkey, 0, qbuf, qlen}) == 0);
        CHECK(guest.wstr(qbuf) == u"Hello" && mem.r32(qlen) == 12u);

        // RegGetValueW with type filter and RRF_ZEROONFAILURE
        const uint32_t dw_val = 0x13300;
        mem.w32(dw_val, 0x12345678u);
        CHECK(call("advapi32.dll", "RegSetValueExW", {hkey, guest.put_wstr(u"Version"), 0, 4, dw_val, 4}) == 0);
        const uint32_t rtype = 0x13310, rdata = 0x13320, rlen = 0x13330;
        mem.w32(rlen, 4);
        CHECK(call("advapi32.dll", "RegGetValueW", {0x80000001u, sub, guest.put_wstr(u"Version"), 0x10u, rtype, rdata, rlen}) == 0);
        CHECK(mem.r32(rtype) == 4u && mem.r32(rdata) == 0x12345678u && mem.r32(rlen) == 4u);
        mem.w32(rdata, 0xaabbccddu);
        mem.w32(rlen, 4);
        CHECK(call("advapi32.dll", "RegGetValueW", {0x80000001u, sub, guest.put_wstr(u"Version"), 0x20000002u, rtype, rdata, rlen}) == 1630);
        CHECK(mem.r32(rdata) == 0u); // RRF_ZEROONFAILURE cleared caller buffer

        // RegQueryInfoKeyW
        const uint32_t nsub = 0x13400, msub = 0x13404, nval = 0x13408, mvname = 0x1340c, mvdata = 0x13410;
        CHECK(call("advapi32.dll", "RegQueryInfoKeyW", {hkey, 0, 0, 0, nsub, msub, 0, nval, mvname, mvdata, 0, 0}) == 0);
        CHECK(mem.r32(nsub) == 1u && mem.r32(msub) == 7u && mem.r32(nval) == 2u && mem.r32(mvname) == 7u && mem.r32(mvdata) == 12u);
        CHECK(call("advapi32.dll", "RegQueryInfoKeyW", {0xbad, 0, 0, 0, nsub, 0, 0, 0, 0, 0, 0, 0}) == 6);

        // RegNotifyChangeKeyValue (honest ERROR_NOT_SUPPORTED)
        CHECK(call("advapi32.dll", "RegNotifyChangeKeyValue", {hkey, 0, 1, 0, 0}) == 50);
        CHECK(call("advapi32.dll", "RegNotifyChangeKeyValue", {hkey, 0, 1, 0, 1}) == 87);
        CHECK(call("advapi32.dll", "RegNotifyChangeKeyValue", {0xbad, 0, 1, 0, 0}) == 6);

        call("advapi32.dll", "RegCloseKey", {mem.r32(child_slot)});
        call("advapi32.dll", "RegCloseKey", {hkey});
        host.registry_call = nullptr;
    }

    // ---- 5. ADVAPI32: Crypto / RNG (SystemFunction036, MD5/SHA1/SHA256, RC4) ----
    {
        const uint32_t rbuf = 0x14000;
        CHECK(call("advapi32.dll", "SystemFunction036", {rbuf, 8}) == 0 && err() == 120); // no host RNG
        host.random_bytes = [](uint8_t* out, uint32_t n) {
            for (uint32_t i = 0; i < n; ++i) out[i] = uint8_t(0xa0u + i);
            return true;
        };
        CHECK(call("advapi32.dll", "SystemFunction036", {rbuf, 0}) == 1);
        CHECK(call("advapi32.dll", "SystemFunction036", {0, 4}) == 0 && err() == 87);
        CHECK(call("advapi32.dll", "SystemFunction036", {rbuf, 4}) == 1);
        CHECK(mem.r8(rbuf) == 0xa0 && mem.r8(rbuf + 3) == 0xa3);
        host.random_bytes = nullptr;

        const uint32_t prov_slot = 0x14020;
        CHECK(call("advapi32.dll", "CryptAcquireContextW", {prov_slot, 0, 0, 1, 0xf0000000u}) == 1);
        const uint32_t prov = mem.r32(prov_slot);
        const uint32_t msg = guest.put_str("abc");

        auto check_hash = [&](uint32_t algid, uint32_t want_len, const char* want_hex) {
            const uint32_t hslot = 0x14030, out = 0x14040, lenp = 0x14080;
            CHECK(call("advapi32.dll", "CryptCreateHash", {prov, algid, 0, 0, hslot}) == 1);
            const uint32_t hhash = mem.r32(hslot);
            CHECK(call("advapi32.dll", "CryptHashData", {hhash, msg, 3, 0}) == 1);
            mem.w32(lenp, 4);
            CHECK(call("advapi32.dll", "CryptGetHashParam", {hhash, 4, out, lenp, 0}) == 1); // HP_HASHSIZE
            CHECK(mem.r32(out) == want_len);
            mem.w32(lenp, want_len);
            CHECK(call("advapi32.dll", "CryptGetHashParam", {hhash, 2, out, lenp, 0}) == 1); // HP_HASHVAL
            CHECK(mem.r32(lenp) == want_len);
            CHECK(to_hex(mem.read_bytes(out, want_len)) == want_hex);
            CHECK(call("advapi32.dll", "CryptHashData", {hhash, msg, 1, 0}) == 0 && err() == 0x8009000bu);
            CHECK(call("advapi32.dll", "CryptDestroyHash", {hhash}) == 1);
            CHECK(call("advapi32.dll", "CryptDestroyHash", {hhash}) == 0 && err() == 0x80090002u);
        };
        check_hash(0x8003u, 16, "900150983cd24fb0d6963f7d28e17f72");
        check_hash(0x8004u, 20, "a9993e364706816aba3e25717850c26c9cd0d89d");
        check_hash(0x800cu, 32, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");

        CHECK(call("advapi32.dll", "CryptCreateHash", {0xdead, 0x8003u, 0, 0, 0x14030}) == 0 && err() == 0x80090001u);
        CHECK(call("advapi32.dll", "CryptCreateHash", {prov, 0x9999u, 0, 0, 0x14030}) == 0 && err() == 0x80090008u);

        // CryptImportKey + CryptEncrypt + CryptDestroyKey (RC4 RFC 6229 vector: Key="Key", Plaintext="Plaintext")
        const uint32_t blob = 0x14100;
        mem.w8(blob + 0, 8);  // PLAINTEXTKEYBLOB
        mem.w8(blob + 1, 2);  // CUR_BLOB_VERSION
        mem.w(blob + 2, 0, 2);
        mem.w32(blob + 4, 0x6801u); // CALG_RC4
        mem.w32(blob + 8, 3);
        mem.write_bytes(blob + 12, "Key", 3);
        const uint32_t kslot = 0x14140;
        CHECK(call("advapi32.dll", "CryptImportKey", {prov, blob, 15, 0, 0, kslot}) == 1);
        const uint32_t hkey = mem.r32(kslot);

        const uint32_t pbuf = 0x14160, plen = 0x14180;
        mem.write_bytes(pbuf, "Plaintext", 9);
        mem.w32(plen, 9);
        CHECK(call("advapi32.dll", "CryptEncrypt", {hkey, 0, 1, 0, pbuf, plen, 9}) == 1);
        CHECK(to_hex(mem.read_bytes(pbuf, 9)) == "bbf316e8d940af0ad3");
        // Final reset allows decrypting back by re-applying RC4
        CHECK(call("advapi32.dll", "CryptEncrypt", {hkey, 0, 1, 0, pbuf, plen, 9}) == 1);
        CHECK(std::string(reinterpret_cast<const char*>(mem.read_bytes(pbuf, 9).data()), 9) == "Plaintext");

        mem.w8(blob + 0, 6); // PUBLICKEYBLOB unsupported -> NTE_BAD_TYPE
        CHECK(call("advapi32.dll", "CryptImportKey", {prov, blob, 15, 0, 0, kslot}) == 0 && err() == 0x8009000au);
        CHECK(call("advapi32.dll", "CryptDestroyKey", {hkey}) == 1);
        CHECK(call("advapi32.dll", "CryptDestroyKey", {hkey}) == 0 && err() == 0x80090003u);
        CHECK(call("advapi32.dll", "CryptReleaseContext", {prov, 0}) == 1);
    }

    // ---- 6. ADVAPI32: SID, LUID, Token, Privilege, Security routes ----
    {
        const uint32_t auth = 0x15000, sid_slot = 0x15010;
        const uint8_t nt_auth[6] = {0, 0, 0, 0, 0, 5};
        mem.write_bytes(auth, nt_auth, 6);
        CHECK(call("advapi32.dll", "AllocateAndInitializeSid", {auth, 2, 32, 544, 0, 0, 0, 0, 0, 0, sid_slot}) == 1);
        const uint32_t sid = mem.r32(sid_slot);
        CHECK(sid != 0 && call("advapi32.dll", "GetLengthSid", {sid}) == 16u);
        const uint32_t cnt_ptr = call("advapi32.dll", "GetSidSubAuthorityCount", {sid});
        CHECK(cnt_ptr == sid + 1u && mem.r8(cnt_ptr) == 2);
        const uint32_t sub1_ptr = call("advapi32.dll", "GetSidSubAuthority", {sid, 1});
        CHECK(sub1_ptr == sid + 12u && mem.r32(sub1_ptr) == 544u);
        CHECK(call("advapi32.dll", "GetSidSubAuthority", {sid, 2}) == 0 && err() == 87);

        const uint32_t copy_buf = 0x15040;
        CHECK(call("advapi32.dll", "CopySid", {8, copy_buf, sid}) == 0 && err() == 122);
        CHECK(call("advapi32.dll", "CopySid", {16, copy_buf, sid}) == 1);
        CHECK(mem.read_bytes(copy_buf, 16) == mem.read_bytes(sid, 16));
        CHECK(call("advapi32.dll", "FreeSid", {sid}) == 0 && is_free(sid));
        CHECK(call("advapi32.dll", "FreeSid", {copy_buf}) == copy_buf); // not allocated by AllocateAndInitializeSid

        // AllocateLocallyUniqueId
        const uint32_t luid1 = 0x15080, luid2 = 0x15088;
        CHECK(call("advapi32.dll", "AllocateLocallyUniqueId", {luid1}) == 1);
        CHECK(call("advapi32.dll", "AllocateLocallyUniqueId", {luid2}) == 1);
        CHECK(mem.r32(luid2) == mem.r32(luid1) + 1u);
        CHECK(call("advapi32.dll", "AllocateLocallyUniqueId", {0}) == 0 && err() == 87);

        // MapGenericMask
        const uint32_t mask_p = 0x15090, gm = 0x150a0;
        mem.w32(mask_p, 0xc0000001u); // GENERIC_READ | GENERIC_WRITE | 1
        mem.w32(gm + 0, 0x00120089u);
        mem.w32(gm + 4, 0x00120116u);
        mem.w32(gm + 8, 0x001200a0u);
        mem.w32(gm + 12, 0x001f01ffu);
        call("advapi32.dll", "MapGenericMask", {mask_p, gm});
        CHECK(mem.r32(mask_p) == (0x00120089u | 0x00120116u | 1u));

        // BuildTrusteeWithSidW
        const uint32_t trustee = 0x150c0;
        call("advapi32.dll", "BuildTrusteeWithSidW", {trustee, copy_buf});
        CHECK(mem.r32(trustee + 8) == 0u && mem.r32(trustee + 16) == copy_buf);

        // OpenProcessToken, DuplicateToken, GetTokenInformation, LookupAccountSidW
        const uint32_t tok_slot = 0x15100, dup_slot = 0x15104;
        CHECK(call("advapi32.dll", "OpenProcessToken", {0xdead, 8, tok_slot}) == 0 && err() == 6);
        CHECK(call("advapi32.dll", "OpenProcessToken", {0xffffffffu, 0, tok_slot}) == 0 && err() == 5);
        CHECK(call("advapi32.dll", "OpenProcessToken", {0xffffffffu, 0x0008u, tok_slot}) == 1);
        const uint32_t tok = mem.r32(tok_slot);
        CHECK(call("advapi32.dll", "DuplicateToken", {tok, 2, dup_slot}) == 1);
        const uint32_t dup = mem.r32(dup_slot);
        CHECK(dup != 0 && dup != tok);

        const uint32_t ti_buf = 0x15200, ti_len = 0x15280;
        CHECK(call("advapi32.dll", "GetTokenInformation", {tok, 1, 0, 0, ti_len}) == 0 && err() == 122 && mem.r32(ti_len) == 36u);
        CHECK(call("advapi32.dll", "GetTokenInformation", {tok, 1, ti_buf, 36, ti_len}) == 1);
        const uint32_t user_sid = mem.r32(ti_buf);
        CHECK(user_sid == ti_buf + 8u && call("advapi32.dll", "GetLengthSid", {user_sid}) == 28u);
        CHECK(call("advapi32.dll", "GetTokenInformation", {dup, 9, ti_buf, 4, ti_len}) == 1 && mem.r32(ti_buf) == 2u);
        CHECK(call("advapi32.dll", "GetTokenInformation", {tok, 9, ti_buf, 4, ti_len}) == 0 && err() == 87);
        CHECK(call("advapi32.dll", "GetTokenInformation", {tok, 99, ti_buf, 4, ti_len}) == 0 && err() == 50);

        const uint32_t name_buf = 0x15300, dom_buf = 0x15340, ncap = 0x15380, dcap = 0x15384, use_p = 0x15388;
        mem.w32(ncap, 2); mem.w32(dcap, 2);
        CHECK(call("advapi32.dll", "LookupAccountSidW", {0, user_sid, name_buf, ncap, dom_buf, dcap, use_p}) == 0 && err() == 122);
        CHECK(mem.r32(ncap) == 7u && mem.r32(dcap) == 11u);
        CHECK(call("advapi32.dll", "LookupAccountSidW", {0, user_sid, name_buf, ncap, dom_buf, dcap, use_p}) == 1);
        CHECK(guest.wstr(name_buf) == u"Player" && guest.wstr(dom_buf) == u"XBOXNATIVE" && mem.r32(use_p) == 1u);
        CHECK(mem.r32(ncap) == 6u && mem.r32(dcap) == 10u);
        CHECK(call("advapi32.dll", "LookupAccountSidW", {0, copy_buf, name_buf, ncap, dom_buf, dcap, use_p}) == 0 && err() == 1332);

        // LookupPrivilegeValueW, AdjustTokenPrivileges
        const uint32_t pluid = 0x153a0;
        CHECK(call("advapi32.dll", "LookupPrivilegeValueW", {0, guest.put_wstr(u"SeDebugPrivilege"), pluid}) == 1);
        CHECK(mem.r32(pluid) == 20u && mem.r32(pluid + 4) == 0u);
        CHECK(call("advapi32.dll", "LookupPrivilegeValueW", {0, guest.put_wstr(u"SeNoSuchPriv"), pluid}) == 0 && err() == 1313);
        CHECK(call("advapi32.dll", "AdjustTokenPrivileges", {tok, 1, 0, 0, 0, 0}) == 0 && err() == 5);
        CHECK(call("advapi32.dll", "AdjustTokenPrivileges", {0xbad, 1, 0, 0, 0, 0}) == 0 && err() == 6);

        // Honest unsupported security APIs: GetNamedSecurityInfoW, GetEffectiveRightsFromAclW, AccessCheck, SetFileSecurityW
        const uint32_t sd_out = 0x153c0, rights_out = 0x153c4;
        mem.w32(sd_out, 0x1234);
        CHECK(call("advapi32.dll", "GetNamedSecurityInfoW", {guest.put_wstr(u"C:\\save.dat"), 1, 4, 0, 0, 0, 0, sd_out}) == 50);
        CHECK(mem.r32(sd_out) == 0u);
        CHECK(call("advapi32.dll", "GetNamedSecurityInfoW", {0, 1, 4, 0, 0, 0, 0, sd_out}) == 87);

        mem.w32(rights_out, 0xffff);
        CHECK(call("advapi32.dll", "GetEffectiveRightsFromAclW", {0, trustee, rights_out}) == 50 && mem.r32(rights_out) == 0u);
        CHECK(call("advapi32.dll", "GetEffectiveRightsFromAclW", {0, 0, rights_out}) == 87);

        const uint32_t sd = 0x15400, pset = 0x15420, pset_len = 0x15440, granted = 0x15444, acc_st = 0x15448;
        call("advapi32.dll", "InitializeSecurityDescriptor", {sd, 1});
        mem.w32(pset_len, 20);
        CHECK(call("advapi32.dll", "AccessCheck", {sd, tok, 1, gm, pset, pset_len, granted, acc_st}) == 0 && err() == 1309); // primary token rejected
        CHECK(call("advapi32.dll", "AccessCheck", {sd, dup, 1, gm, pset, pset_len, granted, acc_st}) == 0 && err() == 50);
        CHECK(call("advapi32.dll", "SetFileSecurityW", {guest.put_wstr(u"C:\\save.dat"), 4, sd}) == 0 && err() == 50);
        CHECK(call("advapi32.dll", "SetFileSecurityW", {0, 4, sd}) == 0 && err() == 87);

        CHECK(call("kernel32.dll", "CloseHandle", {dup}) == 1);
        CHECK(call("kernel32.dll", "CloseHandle", {tok}) == 1);
        CHECK(call("advapi32.dll", "DuplicateToken", {tok, 2, dup_slot}) == 0 && err() == 6);
    }

    // ---- 7. WS2_32: Events, WSAEventSelect, WSASend/Recv/SendTo/RecvFrom, Overlapped, WSAIoctl, getnameinfo ----
    {
        // Uninitialized checks before WSAStartup
        CHECK(call("ws2_32.dll", "WSAEventSelect", {1, 0, 0}) == 0xffffffffu && err() == 10093);
        CHECK(call("ws2_32.dll", "getnameinfo", {0, 0, 0, 0, 0, 0, 0}) == 10093 && err() == 10093);

        // Mock host socket layer
        std::vector<uint8_t> last_sent;
        std::vector<uint8_t> last_addr;
        uint32_t last_ioctl_cmd = 0, last_ioctl_val = 0;
        bool select_ready = false;
        host.socket_call = [&](Host::SocketCall& q) {
            q.supported = true;
            switch (q.kind) {
            case Host::SocketCall::Kind::Startup:
                q.result = 0;
                q.data.assign(400, 0);
                break;
            case Host::SocketCall::Kind::Cleanup:
                q.result = 0;
                break;
            case Host::SocketCall::Kind::Socket:
                q.socket = 777;
                q.result = 0;
                break;
            case Host::SocketCall::Kind::CloseSocket:
                q.result = 0;
                break;
            case Host::SocketCall::Kind::IoctlSocket:
                last_ioctl_cmd = q.args[0];
                last_ioctl_val = q.args[1];
                if (q.args[0] == 0x4004667fu) q.args[1] = 42; // FIONREAD
                q.result = 0;
                break;
            case Host::SocketCall::Kind::Select:
                if (select_ready) {
                    q.result = int(q.read_fds.size());
                } else {
                    q.read_fds.clear();
                    q.write_fds.clear();
                    q.except_fds.clear();
                    q.result = 0;
                }
                break;
            case Host::SocketCall::Kind::Send:
            case Host::SocketCall::Kind::SendTo:
                last_sent = q.data;
                last_addr = q.addr;
                q.result = int(q.data.size());
                break;
            case Host::SocketCall::Kind::Recv:
            case Host::SocketCall::Kind::RecvFrom: {
                const std::string reply = "hello-ws2";
                q.data.assign(reply.begin(), reply.end());
                q.result = int(reply.size());
                if (q.has_addr) {
                    q.addr.assign(16, 0);
                    q.addr[0] = 2; q.addr[2] = 0x1f; q.addr[3] = 0x90; // port 8080
                    q.addr[4] = 10; q.addr[5] = 0; q.addr[6] = 0; q.addr[7] = 5;
                    q.args[2] = 16;
                }
                break;
            }
            case Host::SocketCall::Kind::GetHostByAddr:
                if (q.addr.size() == 4 && q.addr[0] == 127 && q.addr[3] == 1) {
                    q.name = "localhost.localdomain";
                    q.result = 0;
                } else {
                    q.result = -1;
                    q.last_error = 11001;
                }
                break;
            default:
                q.supported = false;
                break;
            }
        };

        CHECK(call("ws2_32.dll", "WSAStartup", {0x0202u, 0x16000}) == 0);
        const uint32_t sock = call("ws2_32.dll", "socket", {2, 1, 6});
        CHECK(sock != 0xffffffffu);

        // WSACreateEvent / WSASetEvent / WSAResetEvent / WSAWaitForMultipleEvents / WSAEventSelect / WSACloseEvent
        const uint32_t ev = call("ws2_32.dll", "WSACreateEvent", {});
        CHECK(ev != 0);
        const uint32_t ev_arr = 0x16200;
        mem.w32(ev_arr, ev);
        CHECK(call("ws2_32.dll", "WSAWaitForMultipleEvents", {1, ev_arr, 0, 0, 0}) == 258u); // timeout
        CHECK(call("ws2_32.dll", "WSASetEvent", {ev}) == 1);
        CHECK(call("ws2_32.dll", "WSAWaitForMultipleEvents", {1, ev_arr, 0, 0, 0}) == 0u);
        CHECK(call("ws2_32.dll", "WSAResetEvent", {ev}) == 1);
        CHECK(call("ws2_32.dll", "WSAWaitForMultipleEvents", {1, ev_arr, 0, 0, 0}) == 258u);
        CHECK(call("ws2_32.dll", "WSAWaitForMultipleEvents", {0, ev_arr, 0, 0, 0}) == 0xffffffffu && err() == 87);

        CHECK(call("ws2_32.dll", "WSAEventSelect", {sock, ev, 1}) == 0); // FD_READ sets FIONBIO
        CHECK(last_ioctl_cmd == 0x8004667eu && last_ioctl_val == 1u);
        select_ready = true;
        CHECK(call("ws2_32.dll", "WSAWaitForMultipleEvents", {1, ev_arr, 0, 0, 0}) == 0u); // polled ready
        CHECK(call("ws2_32.dll", "WSAEventSelect", {sock, 0, 0}) == 0);
        CHECK(call("ws2_32.dll", "WSAEventSelect", {sock, ev, 0x8000u}) == 0xffffffffu && err() == 10022);

        // WSASend / WSASendTo / WSARecv / WSARecvFrom + WSAGetOverlappedResult
        const uint32_t wsabufs = 0x16300, b1 = 0x16320, b2 = 0x16330;
        mem.write_bytes(b1, "AB", 2);
        mem.write_bytes(b2, "CDE", 3);
        mem.w32(wsabufs + 0, 2); mem.w32(wsabufs + 4, b1);
        mem.w32(wsabufs + 8, 3); mem.w32(wsabufs + 12, b2);
        const uint32_t sent_p = 0x16340, ov = 0x16350, ov_ev = call("ws2_32.dll", "WSACreateEvent", {});
        std::vector<uint8_t> ov_zero(20, 0);
        mem.write_bytes(ov, ov_zero.data(), 20);
        mem.w32(ov + 16, ov_ev);

        CHECK(call("ws2_32.dll", "WSASend", {sock, wsabufs, 2, sent_p, 0, ov, 0}) == 0);
        CHECK(mem.r32(sent_p) == 5u && std::string(last_sent.begin(), last_sent.end()) == "ABCDE");
        const uint32_t xfer_p = 0x16370, flg_p = 0x16374;
        CHECK(call("ws2_32.dll", "WSAGetOverlappedResult", {sock, ov, xfer_p, 0, flg_p}) == 1 && mem.r32(xfer_p) == 5u);
        CHECK(call("ws2_32.dll", "WSASend", {sock, wsabufs, 2, sent_p, 0, 0, 0x1234}) == 0xffffffffu && err() == 10045);

        const uint32_t dst_sa = 0x16380;
        std::vector<uint8_t> sa_bytes(16, 0);
        sa_bytes[0] = 2; sa_bytes[2] = 0x00; sa_bytes[3] = 80;
        sa_bytes[4] = 192; sa_bytes[5] = 168; sa_bytes[6] = 1; sa_bytes[7] = 2;
        mem.write_bytes(dst_sa, sa_bytes.data(), 16);
        CHECK(call("ws2_32.dll", "WSASendTo", {sock, wsabufs, 2, sent_p, 0, dst_sa, 16, 0, 0}) == 0);
        CHECK(mem.r32(sent_p) == 5u && last_addr.size() == 16 && last_addr[4] == 192);

        const uint32_t rbuf1 = 0x16400, rbuf2 = 0x16410, recvd_p = 0x16430, rflags_p = 0x16434;
        mem.w32(wsabufs + 0, 5); mem.w32(wsabufs + 4, rbuf1);
        mem.w32(wsabufs + 8, 8); mem.w32(wsabufs + 12, rbuf2);
        mem.w32(rflags_p, 0);
        CHECK(call("ws2_32.dll", "WSARecv", {sock, wsabufs, 2, recvd_p, rflags_p, 0, 0}) == 0);
        CHECK(mem.r32(recvd_p) == 9u);
        CHECK(std::string(reinterpret_cast<const char*>(mem.read_bytes(rbuf1, 5).data()), 5) == "hello");
        CHECK(std::string(reinterpret_cast<const char*>(mem.read_bytes(rbuf2, 4).data()), 4) == "-ws2");

        const uint32_t from_sa = 0x16440, from_len = 0x16450;
        mem.w32(from_len, 16);
        CHECK(call("ws2_32.dll", "WSARecvFrom", {sock, wsabufs, 2, recvd_p, rflags_p, from_sa, from_len, 0, 0}) == 0);
        CHECK(mem.r32(recvd_p) == 9u && mem.r32(from_len) == 16u && mem.r8(from_sa + 4) == 10 && mem.r8(from_sa + 7) == 5);
        CHECK(call("ws2_32.dll", "WSAGetOverlappedResult", {sock, 0x16500, xfer_p, 0, flg_p}) == 0 && err() == 996u);

        // WSAIoctl: FIONBIO, FIONREAD, and honest WSAEOPNOTSUPP for extension pointers
        const uint32_t io_in = 0x16600, io_out = 0x16604, io_ret = 0x16608;
        mem.w32(io_in, 0);
        CHECK(call("ws2_32.dll", "WSAIoctl", {sock, 0x8004667eu, io_in, 4, 0, 0, io_ret, 0, 0}) == 0 && mem.r32(io_ret) == 0u);
        CHECK(call("ws2_32.dll", "WSAIoctl", {sock, 0x4004667fu, 0, 0, io_out, 4, io_ret, 0, 0}) == 0 && mem.r32(io_out) == 42u && mem.r32(io_ret) == 4u);
        CHECK(call("ws2_32.dll", "WSAIoctl", {sock, 0xc8000006u, io_in, 4, io_out, 4, io_ret, 0, 0}) == 0xffffffffu && err() == 10045u);

        // getnameinfo: numeric, reverse DNS + NI_NOFQDN, NI_NAMEREQD failure, IPv6 refused
        const uint32_t ni_sa = 0x16700, ni_host = 0x16720, ni_serv = 0x16760;
        std::vector<uint8_t> lo(16, 0);
        lo[0] = 2; lo[2] = 0x01; lo[3] = 0xbb; // 443
        lo[4] = 127; lo[5] = 0; lo[6] = 0; lo[7] = 1;
        mem.write_bytes(ni_sa, lo.data(), 16);
        CHECK(call("ws2_32.dll", "getnameinfo", {ni_sa, 16, ni_host, 64, ni_serv, 16, 2}) == 0); // NI_NUMERICHOST
        CHECK(guest.str(ni_host) == "127.0.0.1" && guest.str(ni_serv) == "443");
        CHECK(call("ws2_32.dll", "getnameinfo", {ni_sa, 16, ni_host, 64, 0, 0, 1}) == 0 && guest.str(ni_host) == "localhost"); // NI_NOFQDN
        mem.w8(ni_sa + 4, 198);
        CHECK(call("ws2_32.dll", "getnameinfo", {ni_sa, 16, ni_host, 64, 0, 0, 4}) == 11001 && err() == 11001); // NI_NAMEREQD
        mem.w(ni_sa, 23, 2); // AF_INET6 unsupported
        CHECK(call("ws2_32.dll", "getnameinfo", {ni_sa, 16, ni_host, 64, 0, 0, 2}) == 10047 && err() == 10047);

        CHECK(call("ws2_32.dll", "WSACloseEvent", {ov_ev}) == 1);
        CHECK(call("ws2_32.dll", "WSACloseEvent", {ev}) == 1);
        CHECK(call("ws2_32.dll", "WSACloseEvent", {ev}) == 0 && err() == 6);
        CHECK(call("ws2_32.dll", "WSASetEvent", {ev}) == 0 && err() == 6);
        CHECK(call("ws2_32.dll", "WSAResetEvent", {ev}) == 0 && err() == 6);
        CHECK(call("ws2_32.dll", "closesocket", {sock}) == 0);
        CHECK(call("ws2_32.dll", "WSACleanup", {}) == 0);
    }

    // Verify all 88 Wave 4D symbols were both registered and exercised
    const std::vector<std::pair<const char*, const char*>> expected = {
        {"gdi32.dll","AbortPath"},{"gdi32.dll","AddFontResourceExA"},{"gdi32.dll","AddFontResourceW"},
        {"gdi32.dll","BeginPath"},{"gdi32.dll","CloseFigure"},{"gdi32.dll","CreateDCA"},
        {"gdi32.dll","CreateDIBitmap"},{"gdi32.dll","CreatePatternBrush"},{"gdi32.dll","EndPath"},
        {"gdi32.dll","EnumFontFamiliesW"},{"gdi32.dll","Escape"},{"gdi32.dll","ExcludeClipRect"},
        {"gdi32.dll","ExtEscape"},{"gdi32.dll","ExtTextOutW"},{"gdi32.dll","GetBitmapBits"},
        {"gdi32.dll","GetClipBox"},{"gdi32.dll","GetCurrentObject"},{"gdi32.dll","GetDeviceGammaRamp"},
        {"gdi32.dll","GetKerningPairsW"},{"gdi32.dll","GetPaletteEntries"},{"gdi32.dll","GetPath"},
        {"gdi32.dll","GetPixel"},{"gdi32.dll","GetTextCharsetInfo"},{"gdi32.dll","OffsetViewportOrgEx"},
        {"gdi32.dll","PatBlt"},{"gdi32.dll","PtVisible"},{"gdi32.dll","RectVisible"},
        {"gdi32.dll","RestoreDC"},{"gdi32.dll","SaveDC"},{"gdi32.dll","ScaleViewportExtEx"},
        {"gdi32.dll","ScaleWindowExtEx"},{"gdi32.dll","SetDIBits"},{"gdi32.dll","SetDeviceGammaRamp"},
        {"gdi32.dll","SetMapMode"},{"gdi32.dll","SetPixel"},{"gdi32.dll","SetStretchBltMode"},
        {"gdi32.dll","SetViewportExtEx"},{"gdi32.dll","SetViewportOrgEx"},{"gdi32.dll","SetWindowExtEx"},
        {"gdi32.dll","TranslateCharsetInfo"},
        {"advapi32.dll","AccessCheck"},{"advapi32.dll","AdjustTokenPrivileges"},{"advapi32.dll","AllocateAndInitializeSid"},
        {"advapi32.dll","AllocateLocallyUniqueId"},{"advapi32.dll","BuildTrusteeWithSidW"},{"advapi32.dll","CopySid"},
        {"advapi32.dll","CryptCreateHash"},{"advapi32.dll","CryptDestroyHash"},{"advapi32.dll","CryptDestroyKey"},
        {"advapi32.dll","CryptEncrypt"},{"advapi32.dll","CryptGetHashParam"},{"advapi32.dll","CryptHashData"},
        {"advapi32.dll","CryptImportKey"},{"advapi32.dll","DuplicateToken"},{"advapi32.dll","FreeSid"},
        {"advapi32.dll","GetEffectiveRightsFromAclW"},{"advapi32.dll","GetLengthSid"},{"advapi32.dll","GetNamedSecurityInfoW"},
        {"advapi32.dll","GetSidSubAuthority"},{"advapi32.dll","GetSidSubAuthorityCount"},{"advapi32.dll","GetTokenInformation"},
        {"advapi32.dll","LookupAccountSidW"},{"advapi32.dll","LookupPrivilegeValueW"},{"advapi32.dll","MapGenericMask"},
        {"advapi32.dll","OpenProcessToken"},{"advapi32.dll","RegCreateKeyW"},{"advapi32.dll","RegEnumKeyW"},
        {"advapi32.dll","RegFlushKey"},{"advapi32.dll","RegGetValueW"},{"advapi32.dll","RegNotifyChangeKeyValue"},
        {"advapi32.dll","RegQueryInfoKeyW"},{"advapi32.dll","RegQueryValueW"},{"advapi32.dll","RegSetValueW"},
        {"advapi32.dll","SetFileSecurityW"},{"advapi32.dll","SystemFunction036"},
        {"ws2_32.dll","WSACloseEvent"},{"ws2_32.dll","WSACreateEvent"},{"ws2_32.dll","WSAEventSelect"},
        {"ws2_32.dll","WSAGetOverlappedResult"},{"ws2_32.dll","WSAIoctl"},{"ws2_32.dll","WSARecv"},
        {"ws2_32.dll","WSARecvFrom"},{"ws2_32.dll","WSAResetEvent"},{"ws2_32.dll","WSASend"},
        {"ws2_32.dll","WSASendTo"},{"ws2_32.dll","WSASetEvent"},{"ws2_32.dll","WSAWaitForMultipleEvents"},
        {"ws2_32.dll","getnameinfo"},
    };
    CHECK(expected.size() == 88u);
    for (const auto& kv : expected)
        CHECK(exercised.count({kv.first, Registry::key_sym(kv.second)}) == 1u);

    std::printf("x86-gdi-advapi-ws2: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
