#include "route.h"
#include <climits>
#include <cstdio>
#include <cstddef>
#include <initializer_list>
#include <string>
#include <type_traits>
#define CHECK(x) do { if (!(x)) { std::printf("FAIL line %d: %s\n", __LINE__, #x); return 1; } } while (0)
static_assert(gdi32_core::kTransparent == TRANSPARENT && gdi32_core::kOpaque == OPAQUE, "BkMode constants");
static_assert(gdi32_core::kClrInvalid == CLR_INVALID && gdi32_core::kGdiError == GDI_ERROR, "GDI error constants");
static_assert(gdi32_core::kTaLeft == TA_LEFT && gdi32_core::kPsSolid == PS_SOLID &&
              gdi32_core::kPsNull == PS_NULL && gdi32_core::kPsInsideFrame == PS_INSIDEFRAME, "Pen/TextAlign constants");
static_assert(sizeof(gdi32_core::LogPen) == sizeof(LOGPEN) &&
              offsetof(gdi32_core::LogPen, lopnStyle) == offsetof(LOGPEN, lopnStyle) &&
              offsetof(gdi32_core::LogPen, lopnWidth) == offsetof(LOGPEN, lopnWidth) &&
              offsetof(gdi32_core::LogPen, lopnColor) == offsetof(LOGPEN, lopnColor), "LOGPEN layout");
static_assert(std::is_same<decltype(&gdi32_core::set_bk_mode), decltype(&::SetBkMode)>::value, "SetBkMode");
static_assert(std::is_same<decltype(&gdi32_core::get_bk_mode), decltype(&::GetBkMode)>::value, "GetBkMode");
static_assert(std::is_same<decltype(&gdi32_core::set_bk_color), decltype(&::SetBkColor)>::value, "SetBkColor");
static_assert(std::is_same<decltype(&gdi32_core::get_bk_color), decltype(&::GetBkColor)>::value, "GetBkColor");
static_assert(std::is_same<decltype(&gdi32_core::set_text_color), decltype(&::SetTextColor)>::value, "SetTextColor");
static_assert(std::is_same<decltype(&gdi32_core::get_text_color), decltype(&::GetTextColor)>::value, "GetTextColor");
static_assert(std::is_same<decltype(&gdi32_core::set_text_align), decltype(&::SetTextAlign)>::value, "SetTextAlign");
static_assert(std::is_same<decltype(&gdi32_core::get_text_align), decltype(&::GetTextAlign)>::value, "GetTextAlign");
static_assert(std::is_same<decltype(&gdi32_core::create_pen), decltype(&::CreatePen)>::value, "CreatePen");
static_assert(std::is_same<decltype(&gdi32_core::rectangle), decltype(&::Rectangle)>::value, "Rectangle");
static_assert(std::is_same<decltype(&gdi32_core::polyline), decltype(&::Polyline)>::value, "Polyline");
static_assert(std::is_same<decltype(&gdi32_core::create_round_rect_rgn), decltype(&::CreateRoundRectRgn)>::value, "CreateRoundRectRgn");
static_assert(std::is_same<decltype(&gdi32_core::pt_in_region), decltype(&::PtInRegion)>::value, "PtInRegion");
static_assert(std::is_same<decltype(&gdi32_core::text_out_w), decltype(&::TextOutW)>::value, "TextOutW");
static_assert(std::is_same<decltype(&gdi32_core::ext_text_out_w), decltype(&::ExtTextOutW)>::value, "ExtTextOutW");
static_assert(std::is_same<decltype(&gdi32_core::select_palette), decltype(&::SelectPalette)>::value, "SelectPalette");
static_assert(std::is_same<decltype(&gdi32_core::realize_palette), decltype(&::RealizePalette)>::value, "RealizePalette");
static_assert(std::is_same<decltype(&gdi32_core::create_font_w), decltype(&::CreateFontW)>::value, "CreateFontW");
static_assert(std::is_same<decltype(&gdi32_core::create_font_indirect_a), decltype(&::CreateFontIndirectA)>::value, "CreateFontIndirectA");
namespace {
// Stands in for a mapped OpenGL implementation's exports (Mesa's opengl32.dll under Play).
int WINAPI fake_choose(HDC, const PIXELFORMATDESCRIPTOR*) { return 7; }
BOOL WINAPI fake_set(HDC, int format, const PIXELFORMATDESCRIPTOR*) { return format == 7; }
int WINAPI fake_get(HDC) { return 7; }
int WINAPI fake_describe(HDC, int format, UINT, void*) { return format == 1 ? 3 : 0; }
BOOL WINAPI fake_swap(HDC) { return TRUE; }
uintptr_t fake_lookup(const char* name) {
    if (!strcmp(name, "wglChoosePixelFormat")) return reinterpret_cast<uintptr_t>(&fake_choose);
    if (!strcmp(name, "wglSetPixelFormat")) return reinterpret_cast<uintptr_t>(&fake_set);
    if (!strcmp(name, "wglGetPixelFormat")) return reinterpret_cast<uintptr_t>(&fake_get);
    if (!strcmp(name, "wglDescribePixelFormat")) return reinterpret_cast<uintptr_t>(&fake_describe);
    if (!strcmp(name, "wglSwapBuffers")) return reinterpret_cast<uintptr_t>(&fake_swap);
    return 0;
}
template <class Fn> Fn fn_cast(FARPROC p) {
    return reinterpret_cast<Fn>(reinterpret_cast<uintptr_t>(p));
}
}
int main() {
    using Function = int (WINAPI*)(HGDIOBJ, int, void*);
    auto call = reinterpret_cast<Function>(gdi32_core::resolve("GDI32.DLL", "GetObjectA"));
    HMODULE oracle = LoadLibraryW(L"gdi32.dll");
    CHECK(call && oracle);
    auto reference = fn_cast<Function>(GetProcAddress(oracle, "GetObjectA"));
    CHECK(reference);
    unsigned cases = 0;
    for (UINT_PTR value : {UINT_PTR(0), UINT_PTR(1), UINT_PTR(-1), UINT_PTR(0x123456789ULL)})
    for (int size : {-1, 0, 1, 16, 60, 0x7fffffff})
    for (bool null_output : {false, true}) {
        unsigned char buffer[128], expected[128];
        memset(buffer, 0xa5, sizeof(buffer));
        memcpy(expected, buffer, sizeof(buffer));
        auto handle = reinterpret_cast<HGDIOBJ>(value);
        SetLastError(0xdead);
        int result = reference(handle, size, null_output ? nullptr : expected);
        CHECK(result == 0 && GetLastError() == 0xdead);
        CHECK(call(handle, size, null_output ? nullptr : buffer) == result);
        CHECK(GetLastError() == 0xdead);
        CHECK(!memcmp(buffer, expected, sizeof(buffer)));
        for (unsigned char byte : buffer) CHECK(byte == 0xa5);
        ++cases;
    }
    CHECK(!gdi32_core::resolve(nullptr, "GetObjectA"));
    CHECK(!gdi32_core::resolve("gdi32.dll", nullptr));
    CHECK(!gdi32_core::resolve("user32.dll", "GetObjectA"));
    CHECK(!gdi32_core::resolve("gdi32.dll", "getobjecta"));
    CHECK(!gdi32_core::resolve("gdi32.dll", "#1"));
    CHECK(!gdi32_core::resolve("gdi32.dll", "CreatePalette"));
    {   // Mesa's software winsys imports StretchDIBits: it resolves and fails cleanly (no GDI surface).
        auto stretch = reinterpret_cast<int (WINAPI*)(HDC,int,int,int,int,int,int,int,int,const void*,const void*,UINT,DWORD)>(
            gdi32_core::resolve("gdi32.dll", "StretchDIBits"));
        CHECK(stretch);
        SetLastError(0);
        CHECK(stretch(nullptr,0,0,1,1,0,0,1,1,nullptr,nullptr,0,SRCCOPY) == 0 && GetLastError() == ERROR_NOT_SUPPORTED);
    }  // unimplemented names stay unresolved
    auto set_format = reinterpret_cast<BOOL (WINAPI*)(HDC, int, const PIXELFORMATDESCRIPTOR*)>(
        gdi32_core::resolve("GDI32.DLL", "SetPixelFormat"));
    auto swap = reinterpret_cast<BOOL (WINAPI*)(HDC)>(
        gdi32_core::resolve("GDI32.DLL", "SwapBuffers"));
    CHECK(set_format && swap);
    auto choose = reinterpret_cast<int (WINAPI*)(HDC, const PIXELFORMATDESCRIPTOR*)>(
        gdi32_core::resolve("GDI32.DLL", "ChoosePixelFormat"));
    CHECK(choose);
    unsigned choose_cases = 0;
    // No formats means no matching format, independent of requested format.
    // Use readable descriptors: Wine tracing may inspect their fields.
    for (UINT_PTR value : {UINT_PTR(0), UINT_PTR(1), UINT_PTR(-1), UINT_PTR(0x123456789ULL)})
    for (DWORD flags : {DWORD(0), DWORD(PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER), DWORD(-1)})
    for (BYTE type : {BYTE(PFD_TYPE_RGBA), BYTE(PFD_TYPE_COLORINDEX), BYTE(255)}) {
        PIXELFORMATDESCRIPTOR request{};
        request.nSize = sizeof(request);
        request.nVersion = 1;
        request.dwFlags = flags;
        request.iPixelType = type;
        request.cColorBits = 32;
        request.cDepthBits = 24;
        request.cStencilBits = 8;
        auto before = request;
        SetLastError(0xdead);
        CHECK(choose(reinterpret_cast<HDC>(value), &request) == 0);
        CHECK(GetLastError() == 0xdead);
        CHECK(!memcmp(&request, &before, sizeof(request)));
        ++choose_cases;
    }
    CHECK(!gdi32_core::resolve("user32.dll", "ChoosePixelFormat"));
    CHECK(!gdi32_core::resolve("gdi32.dll", "choosepixelformat"));
    std::printf("GDI32 OFFDEVICE PASS %u null-driver format selection cases\n", choose_cases);
    // Wine's null OpenGL driver is the oracle for this backend, rather than
    // the host Wine display driver (which may expose real pixel formats).
    PIXELFORMATDESCRIPTOR descriptor{};
    descriptor.nSize = sizeof(descriptor);
    descriptor.nVersion = 1;
    for (UINT_PTR value : {UINT_PTR(0), UINT_PTR(1), UINT_PTR(-1), UINT_PTR(0x123456789ULL)}) {
        auto dc = reinterpret_cast<HDC>(value);
        for (int format : {-1, 0, 1, 0x7fffffff}) {
            for (auto pfd : {static_cast<const PIXELFORMATDESCRIPTOR*>(nullptr),
                             static_cast<const PIXELFORMATDESCRIPTOR*>(&descriptor),
                             reinterpret_cast<const PIXELFORMATDESCRIPTOR*>(UINT_PTR(1))}) {
                SetLastError(0xdead);
                CHECK(!set_format(dc, format, pfd));
                CHECK(GetLastError() == 0xdead);
            }
        }
        SetLastError(0xdead);
        CHECK(!swap(dc));
        CHECK(GetLastError() == 0xdead);
    }
    CHECK(descriptor.nSize == sizeof(descriptor) && descriptor.nVersion == 1);
    CHECK(!gdi32_core::resolve("user32.dll", "SetPixelFormat"));
    CHECK(!gdi32_core::resolve("gdi32.dll", "swapbuffers"));
    {   // Stock objects are stable, survive DeleteObject; palettes are not provided.
        auto stock = reinterpret_cast<HGDIOBJ (WINAPI*)(int)>(gdi32_core::resolve("gdi32.dll", "GetStockObject"));
        CHECK(stock);
        HGDIOBJ white = stock(WHITE_BRUSH);
        CHECK(white && stock(WHITE_BRUSH) == white && stock(BLACK_BRUSH) && stock(BLACK_BRUSH) != white);
        CHECK(stock(SYSTEM_FONT) && stock(DEFAULT_GUI_FONT) && stock(NULL_BRUSH));
        CHECK(stock(WHITE_PEN) && stock(BLACK_PEN) && stock(NULL_PEN) && stock(DC_PEN));
        CHECK(stock(BLACK_PEN) == stock(BLACK_PEN) && stock(WHITE_PEN) != stock(BLACK_PEN));
        CHECK(gdi32_core::delete_object(white) && stock(WHITE_BRUSH) == white);
        CHECK(gdi32_core::delete_object(stock(BLACK_PEN)) && stock(BLACK_PEN));
        CHECK(!stock(DEFAULT_PALETTE) && !stock(-1) && !stock(20));
        auto dc = gdi32_core::create_compatible_dc(nullptr);   // a new DC holds WHITE_BRUSH, BLACK_PEN, SYSTEM_FONT
        CHECK(dc && gdi32_core::select_object(dc, stock(BLACK_BRUSH)) == white);
        CHECK(gdi32_core::select_object(dc, stock(WHITE_PEN)) == stock(BLACK_PEN));
        CHECK(gdi32_core::select_object(dc, stock(DEFAULT_GUI_FONT)) == stock(SYSTEM_FONT) && gdi32_core::delete_dc(dc));
    }
    {
        using Gamma = BOOL (WINAPI*)(HDC, void*);
        auto get = reinterpret_cast<Gamma>(gdi32_core::resolve("gdi32.dll", "GetDeviceGammaRamp"));
        auto set = reinterpret_cast<Gamma>(gdi32_core::resolve("gdi32.dll", "SetDeviceGammaRamp"));
        CHECK(get && set);
        static WORD ramp[3][256];
        HDC record = reinterpret_cast<HDC>(UINT_PTR(0x1234));
        CHECK(get(record, ramp) && ramp[0][0] == 0 && ramp[1][128] == 128 * 257 && ramp[2][255] == 0xffff);
        SetLastError(0); CHECK(!get(nullptr, ramp) && GetLastError() == ERROR_INVALID_PARAMETER);
        SetLastError(0); CHECK(!set(record, ramp) && GetLastError() == ERROR_NOT_SUPPORTED);
        SetLastError(0); CHECK(!set(record, nullptr) && GetLastError() == ERROR_INVALID_PARAMETER);
    }
    {   // StretchBlt (Mesa's dzn WSI imports it): SRCCOPY between memory DCs,
        // nearest neighbour, and a window DC still has no surface.
        auto stretch = reinterpret_cast<BOOL (WINAPI*)(HDC,int,int,int,int,HDC,int,int,int,int,DWORD)>(
            gdi32_core::resolve("gdi32.dll", "StretchBlt"));
        CHECK(stretch);
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = 2; info.bmiHeader.biHeight = -2;
        info.bmiHeader.biPlanes = 1; info.bmiHeader.biBitCount = 32; info.bmiHeader.biCompression = BI_RGB;
        void* source_bits = nullptr; void* target_bits = nullptr;
        HBITMAP source = gdi32_core::create_dib_section(nullptr, &info, 0, &source_bits, nullptr, 0);
        HBITMAP target = gdi32_core::create_dib_section(nullptr, &info, 0, &target_bits, nullptr, 0);
        CHECK(source && target && source_bits && target_bits);
        HDC source_dc = gdi32_core::create_compatible_dc(nullptr);
        HDC target_dc = gdi32_core::create_compatible_dc(nullptr);
        CHECK(source_dc && target_dc);
        CHECK(gdi32_core::select_object(source_dc, source) && gdi32_core::select_object(target_dc, target));
        gdi32_core::set_pixel(source_dc, 1, 0, RGB(0x11, 0x22, 0x33));
        CHECK(stretch(target_dc, 0, 0, 2, 2, source_dc, 0, 0, 2, 2, SRCCOPY));
        CHECK(((DWORD*)target_bits)[1] == 0x00112233);   // top-down rows: (1,0) is index 1
        CHECK(((DWORD*)target_bits)[0] == 0);
        SetLastError(0);
        CHECK(!stretch(target_dc, 0, 0, 2, 2, source_dc, 0, 0, 2, 2, NOTSRCCOPY) && GetLastError() == ERROR_NOT_SUPPORTED);
        SetLastError(0);
        CHECK(!stretch(reinterpret_cast<HDC>(UINT_PTR(0x1234)), 0, 0, 2, 2, source_dc, 0, 0, 2, 2, SRCCOPY) &&
              GetLastError() == ERROR_NOT_SUPPORTED);
        CHECK(gdi32_core::delete_dc(source_dc) && gdi32_core::delete_dc(target_dc));
        CHECK(gdi32_core::delete_object(source) && gdi32_core::delete_object(target));
    }
    {   // With a mapped OpenGL implementation, gdi32 forwards to its wgl* entry points.
        auto describe = reinterpret_cast<int (WINAPI*)(HDC, int, UINT, void*)>(gdi32_core::resolve("gdi32.dll", "DescribePixelFormat"));
        auto get_format = reinterpret_cast<int (WINAPI*)(HDC)>(gdi32_core::resolve("gdi32.dll", "GetPixelFormat"));
        CHECK(describe && get_format);
        gdi32_core::gl_lookup.store(&fake_lookup);
        PIXELFORMATDESCRIPTOR request{};
        HDC dc = reinterpret_cast<HDC>(UINT_PTR(0x1234));
        CHECK(choose(dc, &request) == 7 && set_format(dc, 7, nullptr) && !set_format(dc, 6, nullptr));
        CHECK(swap(dc) && get_format(dc) == 7 && describe(dc, 1, sizeof request, &request) == 3);
        gdi32_core::gl_lookup.store([](const char*) -> uintptr_t { return 0; });   // a module without these exports
        CHECK(choose(dc, &request) == 0 && !set_format(dc, 7, nullptr) && !swap(dc) && describe(dc, 1, sizeof request, &request) == 0);
        SetLastError(0); CHECK(get_format(dc) == 0 && GetLastError() == ERROR_INVALID_PIXEL_FORMAT);
        gdi32_core::gl_lookup.store(nullptr);
        CHECK(choose(dc, &request) == 0 && !swap(dc));
        std::puts("GDI32 OFFDEVICE PASS pixel format/SwapBuffers forward to a mapped OpenGL module and fail cleanly without one");
    }
    {   // Stateful DC text/background/pen attributes + Wine differential.
        auto set_bk_mode = reinterpret_cast<decltype(&::SetBkMode)>(gdi32_core::resolve("gdi32.dll", "SetBkMode"));
        auto get_bk_mode = reinterpret_cast<decltype(&::GetBkMode)>(gdi32_core::resolve("gdi32.dll", "GetBkMode"));
        auto set_bk_color = reinterpret_cast<decltype(&::SetBkColor)>(gdi32_core::resolve("gdi32.dll", "SetBkColor"));
        auto get_bk_color = reinterpret_cast<decltype(&::GetBkColor)>(gdi32_core::resolve("gdi32.dll", "GetBkColor"));
        auto set_text_color = reinterpret_cast<decltype(&::SetTextColor)>(gdi32_core::resolve("gdi32.dll", "SetTextColor"));
        auto get_text_color = reinterpret_cast<decltype(&::GetTextColor)>(gdi32_core::resolve("gdi32.dll", "GetTextColor"));
        auto set_text_align = reinterpret_cast<decltype(&::SetTextAlign)>(gdi32_core::resolve("gdi32.dll", "SetTextAlign"));
        auto get_text_align = reinterpret_cast<decltype(&::GetTextAlign)>(gdi32_core::resolve("gdi32.dll", "GetTextAlign"));
        CHECK(set_bk_mode && get_bk_mode && set_bk_color && get_bk_color &&
              set_text_color && get_text_color && set_text_align && get_text_align);

        auto w_create_dc = fn_cast<decltype(&::CreateCompatibleDC)>(GetProcAddress(oracle, "CreateCompatibleDC"));
        auto w_delete_dc = fn_cast<decltype(&::DeleteDC)>(GetProcAddress(oracle, "DeleteDC"));
        auto w_set_bk_mode = fn_cast<decltype(&::SetBkMode)>(GetProcAddress(oracle, "SetBkMode"));
        auto w_get_bk_mode = fn_cast<decltype(&::GetBkMode)>(GetProcAddress(oracle, "GetBkMode"));
        auto w_set_bk_color = fn_cast<decltype(&::SetBkColor)>(GetProcAddress(oracle, "SetBkColor"));
        auto w_get_bk_color = fn_cast<decltype(&::GetBkColor)>(GetProcAddress(oracle, "GetBkColor"));
        auto w_set_text_color = fn_cast<decltype(&::SetTextColor)>(GetProcAddress(oracle, "SetTextColor"));
        auto w_get_text_color = fn_cast<decltype(&::GetTextColor)>(GetProcAddress(oracle, "GetTextColor"));
        auto w_set_text_align = fn_cast<decltype(&::SetTextAlign)>(GetProcAddress(oracle, "SetTextAlign"));
        auto w_get_text_align = fn_cast<decltype(&::GetTextAlign)>(GetProcAddress(oracle, "GetTextAlign"));
        CHECK(w_create_dc && w_delete_dc && w_set_bk_mode && w_get_bk_mode &&
              w_set_bk_color && w_get_bk_color && w_set_text_color && w_get_text_color &&
              w_set_text_align && w_get_text_align);

        HDC dc = gdi32_core::create_compatible_dc(nullptr);
        HDC disp = gdi32_core::create_dc_w(L"DISPLAY", nullptr, nullptr, nullptr);
        HDC wdc = w_create_dc(nullptr);
        CHECK(dc && disp && wdc);

        CHECK(get_bk_mode(dc) == w_get_bk_mode(wdc) && get_bk_mode(dc) == OPAQUE);
        CHECK(get_bk_color(dc) == w_get_bk_color(wdc) && get_bk_color(dc) == RGB(255, 255, 255));
        CHECK(get_text_color(dc) == w_get_text_color(wdc) && get_text_color(dc) == RGB(0, 0, 0));
        CHECK(get_text_align(dc) == w_get_text_align(wdc) && get_text_align(dc) == TA_LEFT);
        CHECK(get_bk_mode(disp) == OPAQUE && get_bk_color(disp) == RGB(255, 255, 255) &&
              get_text_color(disp) == RGB(0, 0, 0) && get_text_align(disp) == TA_LEFT);

        CHECK(set_bk_mode(dc, TRANSPARENT) == w_set_bk_mode(wdc, TRANSPARENT));
        CHECK(get_bk_mode(dc) == w_get_bk_mode(wdc) && get_bk_mode(dc) == TRANSPARENT);
        SetLastError(0); CHECK(set_bk_mode(dc, 0) == 0 && GetLastError() == ERROR_INVALID_PARAMETER && get_bk_mode(dc) == TRANSPARENT);
        SetLastError(0); CHECK(!set_bk_mode(dc, 99) && GetLastError() == ERROR_INVALID_PARAMETER);

        CHECK(set_bk_color(dc, RGB(12, 34, 56)) == w_set_bk_color(wdc, RGB(12, 34, 56)));
        CHECK(get_bk_color(dc) == w_get_bk_color(wdc) && get_bk_color(dc) == RGB(12, 34, 56));
        CHECK(set_text_color(dc, RGB(98, 76, 54)) == w_set_text_color(wdc, RGB(98, 76, 54)));
        CHECK(get_text_color(dc) == w_get_text_color(wdc) && get_text_color(dc) == RGB(98, 76, 54));
        CHECK(set_text_align(dc, TA_CENTER | TA_BASELINE) == w_set_text_align(wdc, TA_CENTER | TA_BASELINE));
        CHECK(get_text_align(dc) == w_get_text_align(wdc) && get_text_align(dc) == (TA_CENTER | TA_BASELINE));

        SetLastError(0); CHECK(get_bk_mode(nullptr) == 0 && GetLastError() == ERROR_INVALID_HANDLE);
        SetLastError(0); CHECK(set_bk_mode(nullptr, TRANSPARENT) == 0 && GetLastError() == ERROR_INVALID_HANDLE);
        SetLastError(0); CHECK(get_bk_color(nullptr) == CLR_INVALID && GetLastError() == ERROR_INVALID_HANDLE);
        SetLastError(0); CHECK(set_bk_color(nullptr, 0) == CLR_INVALID && GetLastError() == ERROR_INVALID_HANDLE);
        SetLastError(0); CHECK(get_text_color(nullptr) == CLR_INVALID && GetLastError() == ERROR_INVALID_HANDLE);
        SetLastError(0); CHECK(set_text_color(nullptr, 0) == CLR_INVALID && GetLastError() == ERROR_INVALID_HANDLE);
        SetLastError(0); CHECK(get_text_align(nullptr) == GDI_ERROR && GetLastError() == ERROR_INVALID_HANDLE);
        SetLastError(0); CHECK(set_text_align(nullptr, TA_LEFT) == GDI_ERROR && GetLastError() == ERROR_INVALID_HANDLE);
        CHECK(get_bk_mode(nullptr) == w_get_bk_mode(nullptr) && get_bk_color(nullptr) == w_get_bk_color(nullptr));
        // Wine GetTextColor(NULL)/GetTextAlign(NULL) return 0 while SetTextColor/SetTextAlign return CLR_INVALID/GDI_ERROR
        CHECK(set_text_color(nullptr, 0) == w_set_text_color(nullptr, 0) &&
              set_text_align(nullptr, TA_LEFT) == w_set_text_align(nullptr, TA_LEFT));

        CHECK(gdi32_core::delete_dc(dc) && gdi32_core::delete_dc(disp) && w_delete_dc(wdc));
    }
    {   // SetMapMode/GetMapMode: default MM_TEXT, previous mode returned, bad mode or DC refused.
        auto set_map_mode = reinterpret_cast<decltype(&::SetMapMode)>(gdi32_core::resolve("gdi32.dll", "SetMapMode"));
        auto get_map_mode = reinterpret_cast<decltype(&::GetMapMode)>(gdi32_core::resolve("gdi32.dll", "GetMapMode"));
        CHECK(set_map_mode && get_map_mode);
        HDC dc = gdi32_core::create_compatible_dc(nullptr);
        CHECK(dc && get_map_mode(dc) == MM_TEXT);
        CHECK(set_map_mode(dc, MM_ANISOTROPIC) == MM_TEXT && get_map_mode(dc) == MM_ANISOTROPIC);
        SetLastError(0); CHECK(set_map_mode(dc, 0) == 0 && GetLastError() == 0);   // Wine: bad mode fails, last error untouched
        SetLastError(0); CHECK(set_map_mode(dc, MM_ANISOTROPIC + 1) == 0 && GetLastError() == 0);
        CHECK(get_map_mode(dc) == MM_ANISOTROPIC);
        SetLastError(0); CHECK(set_map_mode(nullptr, MM_TEXT) == 0 && GetLastError() == ERROR_INVALID_HANDLE);
        CHECK(gdi32_core::delete_dc(dc));
    }
    {   // CreatePen + LOGPEN GetObject + SelectObject + Wine differential.
        auto create_pen = reinterpret_cast<decltype(&::CreatePen)>(gdi32_core::resolve("gdi32.dll", "CreatePen"));
        auto w_create_pen = fn_cast<decltype(&::CreatePen)>(GetProcAddress(oracle, "CreatePen"));
        auto w_get_obj_a = fn_cast<int (WINAPI*)(HGDIOBJ, int, void*)>(GetProcAddress(oracle, "GetObjectA"));
        auto w_del_obj = fn_cast<decltype(&::DeleteObject)>(GetProcAddress(oracle, "DeleteObject"));
        CHECK(create_pen && w_create_pen && w_get_obj_a && w_del_obj);

        struct { int style, width; COLORREF color; } pen_cases[] = {
            {PS_SOLID, 1, RGB(10, 20, 30)},
            {PS_DASH, -3, RGB(40, 50, 60)},
            {PS_DOT, 2, RGB(70, 80, 90)},
        };
        for (auto tc : pen_cases) {
            HPEN ours = create_pen(tc.style, tc.width, tc.color);
            HPEN theirs = w_create_pen(tc.style, tc.width, tc.color);
            CHECK(ours && theirs);
            LOGPEN lp_ours{}, lp_theirs{};
            CHECK(gdi32_core::get_object_a(ours, 0, nullptr) == sizeof(LOGPEN));
            CHECK(gdi32_core::get_object_a(ours, sizeof(LOGPEN) - 1, &lp_ours) == 0);
            CHECK(gdi32_core::get_object_a(ours, sizeof(LOGPEN), &lp_ours) == sizeof(LOGPEN));
            CHECK(w_get_obj_a(theirs, sizeof(LOGPEN), &lp_theirs) == sizeof(LOGPEN));
            CHECK(lp_ours.lopnStyle == lp_theirs.lopnStyle &&
                  lp_ours.lopnWidth.x == lp_theirs.lopnWidth.x &&
                  lp_ours.lopnColor == lp_theirs.lopnColor);
            CHECK(gdi32_core::delete_object(ours) && w_del_obj(theirs));
        }
        {
            HPEN null_pen = create_pen(PS_NULL, 5, RGB(70, 80, 90));
            HPEN w_null_pen = w_create_pen(PS_NULL, 5, RGB(70, 80, 90));
            HPEN fallback_pen = create_pen(99, 2, RGB(11, 22, 33));
            HPEN w_fallback_pen = w_create_pen(99, 2, RGB(11, 22, 33));
            CHECK(null_pen && w_null_pen && fallback_pen && w_fallback_pen);
            LOGPEN lp_null{}, lp_w_null{}, lp_fallback{}, lp_w_fallback{};
            CHECK(gdi32_core::get_object_a(null_pen, sizeof(LOGPEN), &lp_null) == sizeof(LOGPEN));
            CHECK(w_get_obj_a(w_null_pen, sizeof(LOGPEN), &lp_w_null) == sizeof(LOGPEN));
            CHECK(lp_null.lopnStyle == lp_w_null.lopnStyle && lp_null.lopnStyle == PS_NULL &&
                  lp_null.lopnWidth.x == 0 && lp_null.lopnColor == 0);
            CHECK(gdi32_core::get_object_a(fallback_pen, sizeof(LOGPEN), &lp_fallback) == sizeof(LOGPEN));
            CHECK(w_get_obj_a(w_fallback_pen, sizeof(LOGPEN), &lp_w_fallback) == sizeof(LOGPEN));
            CHECK(lp_fallback.lopnStyle == lp_w_fallback.lopnStyle && lp_fallback.lopnStyle == PS_SOLID &&
                  lp_fallback.lopnWidth.x == lp_w_fallback.lopnWidth.x &&
                  lp_fallback.lopnColor == lp_w_fallback.lopnColor);
            CHECK(gdi32_core::delete_object(null_pen) && w_del_obj(w_null_pen) &&
                  gdi32_core::delete_object(fallback_pen) && w_del_obj(w_fallback_pen));
        }
        {   // Non-stock HPEN cannot be deleted while selected into a DC
            HDC pen_dc = gdi32_core::create_compatible_dc(nullptr);
            HPEN held = create_pen(PS_SOLID, 1, RGB(1, 2, 3));
            HPEN next = create_pen(PS_SOLID, 1, RGB(4, 5, 6));
            CHECK(pen_dc && held && next);
            CHECK(gdi32_core::select_object(pen_dc, held) == gdi32_core::get_stock_object(BLACK_PEN));
            CHECK(!gdi32_core::delete_object(held));
            CHECK(gdi32_core::select_object(pen_dc, next) == held);
            CHECK(gdi32_core::delete_object(held));
            CHECK(!gdi32_core::delete_object(next));
            CHECK(gdi32_core::delete_dc(pen_dc));
            CHECK(gdi32_core::delete_object(next));
        }
    }
    {   // CreateRoundRectRgn + PtInRegion Wine differential + CombineRgn integration.
        auto create_rr = reinterpret_cast<decltype(&::CreateRoundRectRgn)>(gdi32_core::resolve("gdi32.dll", "CreateRoundRectRgn"));
        auto pt_in = reinterpret_cast<decltype(&::PtInRegion)>(gdi32_core::resolve("gdi32.dll", "PtInRegion"));
        auto w_create_rr = fn_cast<decltype(&::CreateRoundRectRgn)>(GetProcAddress(oracle, "CreateRoundRectRgn"));
        auto w_pt_in = fn_cast<decltype(&::PtInRegion)>(GetProcAddress(oracle, "PtInRegion"));
        auto w_del_obj = fn_cast<decltype(&::DeleteObject)>(GetProcAddress(oracle, "DeleteObject"));
        CHECK(create_rr && pt_in && w_create_rr && w_pt_in && w_del_obj);

        struct { int l, t, r, b, w, h; } rgn_cases[] = {
            {0, 0, 10, 10, 0, 0},
            {0, 0, 20, 20, 6, 6},
            {0, 0, 20, 20, 4, 10},
            {0, 0, 20, 20, 10, 4},
            {24, 18, 0, 0, 8, 8},
            {0, 0, 1, 1, 2, 2},
            {2, 3, 22, 17, 6, 8},
            {0, 0, 20, 20, 20, 20},
        };
        for (auto tc : rgn_cases) {
            HRGN ours = create_rr(tc.l, tc.t, tc.r, tc.b, tc.w, tc.h);
            HRGN theirs = w_create_rr(tc.l, tc.t, tc.r, tc.b, tc.w, tc.h);
            CHECK(ours && theirs);
            const int x0 = (tc.l < tc.r ? tc.l : tc.r) - 1;
            const int x1 = (tc.l < tc.r ? tc.r : tc.l) + 1;
            const int y0 = (tc.t < tc.b ? tc.t : tc.b) - 1;
            const int y1 = (tc.t < tc.b ? tc.b : tc.t) + 1;
            for (int y = y0; y <= y1; ++y)
                for (int x = x0; x <= x1; ++x)
                    CHECK(pt_in(ours, x, y) == w_pt_in(theirs, x, y));
            CHECK(gdi32_core::delete_object(ours) && w_del_obj(theirs));
        }
        // Empty input rectangle produces an empty region without Wine's (-1,-1,0,0) underflow,
        // and narrow ellipse width (w=2, h=10) avoids Wine's uninitialized top/bottom scanline rows.
        HRGN empty_rgn = create_rr(0, 0, 0, 0, 4, 4);
        CHECK(empty_rgn && !pt_in(empty_rgn, -1, -1) && !pt_in(empty_rgn, 0, 0));
        CHECK(gdi32_core::combine_rgn(empty_rgn, empty_rgn, nullptr, RGN_COPY) == NULLREGION);
        CHECK(gdi32_core::delete_object(empty_rgn));
        HRGN narrow_rgn = create_rr(0, 0, 20, 20, 2, 10);
        CHECK(narrow_rgn && pt_in(narrow_rgn, 10, 10) && pt_in(narrow_rgn, 10, 0) &&
              pt_in(narrow_rgn, 10, 18) && pt_in(narrow_rgn, 0, 9) && pt_in(narrow_rgn, 18, 9));
        CHECK(!pt_in(narrow_rgn, 0, 0) && !pt_in(narrow_rgn, 18, 0) &&
              !pt_in(narrow_rgn, 0, 18) && !pt_in(narrow_rgn, 18, 18) &&
              !pt_in(narrow_rgn, 19, 10) && !pt_in(narrow_rgn, 10, 19));
        HRGN rect_rgn = gdi32_core::create_rect_rgn(5, 5, 15, 15);
        CHECK(gdi32_core::combine_rgn(rect_rgn, narrow_rgn, rect_rgn, RGN_AND) != ERROR);
        CHECK(pt_in(rect_rgn, 10, 10) && !pt_in(rect_rgn, 2, 10));
        // INT_MIN and extreme bounds never overflow or allocate huge scanline tables
        HRGN int_min_ell = create_rr(0, 0, 20, 20, INT_MIN, 10);
        HRGN huge_rgn = create_rr(0, 0, 100000000, 100000000, INT_MIN, INT_MIN);
        CHECK(int_min_ell && huge_rgn);
        CHECK(pt_in(int_min_ell, 10, 10) && pt_in(huge_rgn, 50000000, 50000000) && !pt_in(huge_rgn, 99999999, 99999999));
        CHECK(!pt_in(nullptr, 0, 0) && !pt_in(reinterpret_cast<HRGN>(gdi32_core::get_stock_object(WHITE_BRUSH)), 0, 0));
        CHECK(gdi32_core::delete_object(narrow_rgn) && gdi32_core::delete_object(rect_rgn) &&
              gdi32_core::delete_object(int_min_ell) && gdi32_core::delete_object(huge_rgn));
    }
    {   // Rectangle, Polyline, TextOutW on MemoryDC vs DisplayDC / window DC / invalid args.
        auto rect_fn = reinterpret_cast<decltype(&::Rectangle)>(gdi32_core::resolve("gdi32.dll", "Rectangle"));
        auto poly_fn = reinterpret_cast<decltype(&::Polyline)>(gdi32_core::resolve("gdi32.dll", "Polyline"));
        auto text_fn = reinterpret_cast<decltype(&::TextOutW)>(gdi32_core::resolve("gdi32.dll", "TextOutW"));
        auto create_pen = reinterpret_cast<decltype(&::CreatePen)>(gdi32_core::resolve("gdi32.dll", "CreatePen"));
        CHECK(rect_fn && poly_fn && text_fn && create_pen);

        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = 8; info.bmiHeader.biHeight = -8;
        info.bmiHeader.biPlanes = 1; info.bmiHeader.biBitCount = 32; info.bmiHeader.biCompression = BI_RGB;
        void* bits = nullptr;
        HBITMAP bm = gdi32_core::create_dib_section(nullptr, &info, 0, &bits, nullptr, 0);
        HDC dc = gdi32_core::create_compatible_dc(nullptr);
        HDC disp = gdi32_core::create_dc_w(L"DISPLAY", nullptr, nullptr, nullptr);
        CHECK(bm && bits && dc && disp && gdi32_core::select_object(dc, bm));
        DWORD* px = static_cast<DWORD*>(bits);

        HPEN red_pen = create_pen(PS_SOLID, 1, RGB(0xaa, 0x00, 0x00));
        HBRUSH blue_brush = gdi32_core::create_solid_brush(RGB(0x00, 0x00, 0xbb));
        CHECK(red_pen && blue_brush);
        gdi32_core::select_object(dc, red_pen);
        gdi32_core::select_object(dc, blue_brush);
        CHECK(rect_fn(dc, 1, 1, 5, 5));
        // Border is red (0x00aa0000), interior is blue (0x000000bb), outside untouched (0)
        CHECK(px[1 * 8 + 1] == 0x00aa0000u && px[4 * 8 + 4] == 0x00aa0000u);
        CHECK(px[2 * 8 + 2] == 0x000000bbu && px[3 * 8 + 3] == 0x000000bbu);
        CHECK(px[0] == 0u && px[5 * 8 + 5] == 0u);
        // NULL_PEN + NULL_BRUSH is a no-op; empty rect is a no-op
        gdi32_core::select_object(dc, gdi32_core::get_stock_object(NULL_PEN));
        gdi32_core::select_object(dc, gdi32_core::get_stock_object(NULL_BRUSH));
        CHECK(rect_fn(dc, 0, 0, 8, 8) && px[0] == 0u);
        CHECK(rect_fn(dc, 2, 2, 2, 4));

        // Polyline draws segments with selected pen and clips safely
        HPEN green_pen = create_pen(PS_SOLID, 1, RGB(0x00, 0xcc, 0x00));
        gdi32_core::select_object(dc, green_pen);
        POINT pts[] = {{-4, 0}, {12, 0}, {7, 7}};
        CHECK(poly_fn(dc, pts, 2));
        CHECK(px[0] == 0x0000cc00u && px[7] == 0x0000cc00u);
        SetLastError(0); CHECK(!poly_fn(dc, pts, 1) && GetLastError() == ERROR_INVALID_PARAMETER);
        SetLastError(0); CHECK(!poly_fn(dc, nullptr, 2) && GetLastError() == ERROR_INVALID_PARAMETER);

        // TextOutW validates memory DCs honestly and refuses window/display DCs
        CHECK(text_fn(dc, 0, 0, L"Hi", 2));
        CHECK(text_fn(dc, 0, 0, nullptr, 0));
        SetLastError(0); CHECK(!text_fn(dc, 0, 0, L"Hi", -1) && GetLastError() == ERROR_INVALID_PARAMETER);
        SetLastError(0); CHECK(!text_fn(dc, 0, 0, nullptr, 1) && GetLastError() == ERROR_INVALID_PARAMETER);

        HDC win_dc = reinterpret_cast<HDC>(UINT_PTR(0x1234));
        for (HDC bad_surface : {disp, win_dc}) {
            SetLastError(0); CHECK(!rect_fn(bad_surface, 0, 0, 2, 2) && GetLastError() == ERROR_NOT_SUPPORTED);
            SetLastError(0); CHECK(!poly_fn(bad_surface, pts, 2) && GetLastError() == ERROR_NOT_SUPPORTED);
            SetLastError(0); CHECK(!text_fn(bad_surface, 0, 0, L"x", 1) && GetLastError() == ERROR_NOT_SUPPORTED);
        }
        SetLastError(0); CHECK(!rect_fn(nullptr, 0, 0, 2, 2) && GetLastError() == ERROR_INVALID_HANDLE);
        SetLastError(0); CHECK(!poly_fn(nullptr, pts, 2) && GetLastError() == ERROR_INVALID_HANDLE);
        SetLastError(0); CHECK(!text_fn(nullptr, 0, 0, L"x", 1) && GetLastError() == ERROR_INVALID_HANDLE);

        CHECK(gdi32_core::delete_dc(dc) && gdi32_core::delete_dc(disp));
        CHECK(gdi32_core::delete_object(bm) && gdi32_core::delete_object(red_pen) &&
              gdi32_core::delete_object(green_pen) && gdi32_core::delete_object(blue_brush));
    }
    {   // CreateFontIndirectA converts CP_ACP LOGFONTA -> LOGFONTW, matching Wine GetObjectW/A.
        auto create_a = reinterpret_cast<decltype(&::CreateFontIndirectA)>(gdi32_core::resolve("gdi32.dll", "CreateFontIndirectA"));
        auto w_create_a = fn_cast<decltype(&::CreateFontIndirectA)>(GetProcAddress(oracle, "CreateFontIndirectA"));
        auto w_get_obj_w = fn_cast<int (WINAPI*)(HGDIOBJ, int, void*)>(GetProcAddress(oracle, "GetObjectW"));
        auto w_del_obj = fn_cast<decltype(&::DeleteObject)>(GetProcAddress(oracle, "DeleteObject"));
        CHECK(create_a && w_create_a && w_get_obj_w && w_del_obj);

        SetLastError(0); CHECK(!create_a(nullptr) && GetLastError() == ERROR_INVALID_PARAMETER);
        LOGFONTA req{};
        req.lfHeight = -18; req.lfWeight = 700; req.lfItalic = 1; req.lfCharSet = ANSI_CHARSET;
        memcpy(req.lfFaceName, "Tahoma", 7);
        HFONT ours = create_a(&req);
        HFONT theirs = w_create_a(&req);
        CHECK(ours && theirs);
        LOGFONTW got_ours{}, got_theirs{};
        CHECK(gdi32_core::get_object_w(ours, sizeof(LOGFONTW), &got_ours) == sizeof(LOGFONTW));
        CHECK(w_get_obj_w(theirs, sizeof(LOGFONTW), &got_theirs) == sizeof(LOGFONTW));
        CHECK(got_ours.lfHeight == got_theirs.lfHeight && got_ours.lfWeight == got_theirs.lfWeight &&
              got_ours.lfItalic == got_theirs.lfItalic && !wcscmp(got_ours.lfFaceName, got_theirs.lfFaceName));
        LOGFONTA max_face{};
        memset(max_face.lfFaceName, 'A', LF_FACESIZE);
        HFONT bounded = create_a(&max_face);
        HFONT w_bounded = w_create_a(&max_face);
        CHECK(bounded && w_bounded);
        LOGFONTW got_bounded{}, got_w_bounded{};
        CHECK(gdi32_core::get_object_w(bounded, sizeof(LOGFONTW), &got_bounded) == sizeof(LOGFONTW));
        CHECK(w_get_obj_w(w_bounded, sizeof(LOGFONTW), &got_w_bounded) == sizeof(LOGFONTW));
        CHECK(wcsnlen(got_bounded.lfFaceName, LF_FACESIZE) == size_t(LF_FACESIZE - 1));
        CHECK(got_bounded.lfFaceName[0] == L'A' && got_bounded.lfFaceName[LF_FACESIZE - 2] == L'A');
        CHECK(!wcscmp(got_bounded.lfFaceName, got_w_bounded.lfFaceName));
        LOGFONTW wide_max{};
        for (size_t i = 0; i < LF_FACESIZE; ++i) wide_max.lfFaceName[i] = L'B';
        HFONT w_capped = gdi32_core::create_font_indirect_w(&wide_max);
        CHECK(w_capped);
        LOGFONTA got_ansi{};
        CHECK(gdi32_core::get_object_a(w_capped, sizeof(LOGFONTA), &got_ansi) == sizeof(LOGFONTA));
        CHECK(strnlen(got_ansi.lfFaceName, LF_FACESIZE) == size_t(LF_FACESIZE - 1));
        CHECK(got_ansi.lfFaceName[0] == 'B' && got_ansi.lfFaceName[LF_FACESIZE - 2] == 'B');
        CHECK(gdi32_core::delete_object(ours) && gdi32_core::delete_object(bounded) &&
              gdi32_core::delete_object(w_capped) && w_del_obj(theirs) && w_del_obj(w_bounded));
    }
    {   // CreateFontW matches Wine's CreateFontW/GetObjectW; the face name is capped at LF_FACESIZE - 1.
        auto create_w = reinterpret_cast<decltype(&::CreateFontW)>(gdi32_core::resolve("gdi32.dll", "CreateFontW"));
        auto w_create_w = fn_cast<decltype(&::CreateFontW)>(GetProcAddress(oracle, "CreateFontW"));
        auto w_get_obj_w = fn_cast<int (WINAPI*)(HGDIOBJ, int, void*)>(GetProcAddress(oracle, "GetObjectW"));
        auto w_del_obj = fn_cast<decltype(&::DeleteObject)>(GetProcAddress(oracle, "DeleteObject"));
        CHECK(create_w && w_create_w && w_get_obj_w && w_del_obj);

        HFONT ours = create_w(-18, 0, 0, 0, 700, 1, 0, 0, ANSI_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY, DEFAULT_PITCH, L"Tahoma");
        HFONT theirs = w_create_w(-18, 0, 0, 0, 700, 1, 0, 0, ANSI_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY, DEFAULT_PITCH, L"Tahoma");
        CHECK(ours && theirs);
        LOGFONTW got_ours{}, got_theirs{};
        CHECK(gdi32_core::get_object_w(ours, sizeof(LOGFONTW), &got_ours) == sizeof(LOGFONTW));
        CHECK(w_get_obj_w(theirs, sizeof(LOGFONTW), &got_theirs) == sizeof(LOGFONTW));
        CHECK(got_ours.lfHeight == got_theirs.lfHeight && got_ours.lfWeight == got_theirs.lfWeight &&
              got_ours.lfItalic == got_theirs.lfItalic && got_ours.lfCharSet == got_theirs.lfCharSet &&
              !wcscmp(got_ours.lfFaceName, got_theirs.lfFaceName));
        std::wstring long_face(LF_FACESIZE + 8, L'C');
        HFONT capped = create_w(-12, 0, 0, 0, 400, 0, 0, 0, DEFAULT_CHARSET, 0, 0, 0, 0, long_face.c_str());
        LOGFONTW got_capped{};
        CHECK(capped && gdi32_core::get_object_w(capped, sizeof(LOGFONTW), &got_capped) == sizeof(LOGFONTW));
        CHECK(wcsnlen(got_capped.lfFaceName, LF_FACESIZE) == size_t(LF_FACESIZE - 1) && got_capped.lfFaceName[LF_FACESIZE - 2] == L'C');
        CHECK(gdi32_core::delete_object(ours) && gdi32_core::delete_object(capped) && w_del_obj(theirs));
        std::puts("GDI32 OFFDEVICE PASS CreateFontW: 14 arguments, wide face name, Wine GetObjectW parity, face cap");
    }
    {   // ExtTextOutW validates the DC as TextOutW does and draws no glyphs; ETO_OPAQUE fills the
        // clipped rectangle with the background colour. SelectPalette/RealizePalette validate the DC.
        auto ext_fn = reinterpret_cast<decltype(&::ExtTextOutW)>(gdi32_core::resolve("gdi32.dll", "ExtTextOutW"));
        auto select_pal = reinterpret_cast<decltype(&::SelectPalette)>(gdi32_core::resolve("gdi32.dll", "SelectPalette"));
        auto realize_pal = reinterpret_cast<decltype(&::RealizePalette)>(gdi32_core::resolve("gdi32.dll", "RealizePalette"));
        CHECK(ext_fn && select_pal && realize_pal);

        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = 8; info.bmiHeader.biHeight = -8;
        info.bmiHeader.biPlanes = 1; info.bmiHeader.biBitCount = 32; info.bmiHeader.biCompression = BI_RGB;
        void* bits = nullptr;
        HBITMAP bm = gdi32_core::create_dib_section(nullptr, &info, 0, &bits, nullptr, 0);
        HDC dc = gdi32_core::create_compatible_dc(nullptr);
        HDC other = gdi32_core::create_compatible_dc(nullptr);
        HDC disp = gdi32_core::create_dc_w(L"DISPLAY", nullptr, nullptr, nullptr);
        CHECK(bm && bits && dc && other && disp && gdi32_core::select_object(dc, bm));
        DWORD* px = static_cast<DWORD*>(bits);
        HDC win_dc = reinterpret_cast<HDC>(UINT_PTR(0x1234));

        gdi32_core::set_bk_color(dc, RGB(0x11, 0x22, 0x33));
        RECT fill{-2, 1, 3, 3};   // clipped to x 0..2, y 1..2
        CHECK(ext_fn(dc, 0, 0, ETO_OPAQUE, &fill, L"Hi", 2, nullptr));
        CHECK(px[1 * 8 + 0] == 0x00112233u && px[2 * 8 + 2] == 0x00112233u);
        CHECK(px[1 * 8 + 3] == 0u && px[0] == 0u && px[3 * 8 + 0] == 0u);
        RECT away{5, 5, 7, 7};   // without ETO_OPAQUE nothing is filled
        CHECK(ext_fn(dc, 0, 0, 0, &away, L"Hi", 2, nullptr) && px[5 * 8 + 5] == 0u && px[6 * 8 + 6] == 0u);
        CHECK(ext_fn(dc, 0, 0, 0, nullptr, nullptr, 0, nullptr));
        SetLastError(0); CHECK(!ext_fn(dc, 0, 0, 0, nullptr, nullptr, 1, nullptr) && GetLastError() == ERROR_INVALID_PARAMETER);
        for (HDC bad_surface : {disp, win_dc}) {
            SetLastError(0); CHECK(!ext_fn(bad_surface, 0, 0, ETO_OPAQUE, &fill, L"x", 1, nullptr) && GetLastError() == ERROR_NOT_SUPPORTED);
        }
        SetLastError(0); CHECK(!ext_fn(nullptr, 0, 0, 0, nullptr, L"x", 1, nullptr) && GetLastError() == ERROR_INVALID_HANDLE);

        // SelectPalette: a bad DC or a handle that is not a palette is NULL with ERROR_INVALID_HANDLE.
        HBRUSH not_palette = gdi32_core::create_solid_brush(RGB(1, 2, 3));
        SetLastError(0); CHECK(!select_pal(nullptr, nullptr, FALSE) && GetLastError() == ERROR_INVALID_HANDLE);
        SetLastError(0); CHECK(!select_pal(dc, nullptr, FALSE) && GetLastError() == ERROR_INVALID_HANDLE);
        SetLastError(0); CHECK(!select_pal(dc, reinterpret_cast<HPALETTE>(not_palette), FALSE) && GetLastError() == ERROR_INVALID_HANDLE);
        // CreatePalette is not routed, so the palette is a registry object made here to test the per-DC choice.
        auto palette = std::make_unique<gdi32_core::Object>();
        palette->kind = gdi32_core::Kind::Palette;
        HPALETTE pal = reinterpret_cast<HPALETTE>(gdi32_core::add(std::move(palette)));
        CHECK(pal);
        CHECK(select_pal(dc, pal, FALSE) == nullptr);   // no palette is selected by default
        CHECK(select_pal(dc, pal, TRUE) == pal);        // the previous palette is returned
        CHECK(select_pal(other, pal, FALSE) == nullptr);   // the choice is per DC

        // RealizePalette: a valid DC maps no entries; a bad DC is GDI_ERROR with ERROR_INVALID_HANDLE.
        CHECK(realize_pal(dc) == 0 && realize_pal(disp) == 0);
        SetLastError(0); CHECK(realize_pal(nullptr) == gdi32_core::kGdiError && GetLastError() == ERROR_INVALID_HANDLE);
        SetLastError(0); CHECK(realize_pal(win_dc) == gdi32_core::kGdiError && GetLastError() == ERROR_INVALID_HANDLE);

        CHECK(gdi32_core::delete_dc(dc) && gdi32_core::delete_dc(other) && gdi32_core::delete_dc(disp));
        CHECK(gdi32_core::delete_object(bm) && gdi32_core::delete_object(not_palette) && gdi32_core::delete_object(pal));
        std::puts("GDI32 OFFDEVICE PASS ExtTextOutW: DC validation, ETO_OPAQUE clipped fill; SelectPalette/RealizePalette per-DC choice and DC validation");
    }
    {   // ExtEscape and glyph queries: no driver or rasterizer, so every valid call
        // fails cleanly and no output is written. Wine is compared on return values
        // only; last error is this backend's own contract (it varies by Wine version).
        static_assert(gdi32_core::kGgoGlyphIndex == GGO_GLYPH_INDEX && gdi32_core::kGgoUnhinted == GGO_UNHINTED, "GGO flags");
        auto esc = reinterpret_cast<decltype(&::ExtEscape)>(gdi32_core::resolve("gdi32.dll", "ExtEscape"));
        auto gi = reinterpret_cast<decltype(&::GetGlyphIndicesW)>(gdi32_core::resolve("gdi32.dll", "GetGlyphIndicesW"));
        auto goa = reinterpret_cast<decltype(&::GetGlyphOutlineA)>(gdi32_core::resolve("gdi32.dll", "GetGlyphOutlineA"));
        auto gow = reinterpret_cast<decltype(&::GetGlyphOutlineW)>(gdi32_core::resolve("gdi32.dll", "GetGlyphOutlineW"));
        auto w_esc = fn_cast<decltype(&::ExtEscape)>(GetProcAddress(oracle, "ExtEscape"));
        auto w_gi = fn_cast<decltype(&::GetGlyphIndicesW)>(GetProcAddress(oracle, "GetGlyphIndicesW"));
        auto w_goa = fn_cast<decltype(&::GetGlyphOutlineA)>(GetProcAddress(oracle, "GetGlyphOutlineA"));
        auto w_gow = fn_cast<decltype(&::GetGlyphOutlineW)>(GetProcAddress(oracle, "GetGlyphOutlineW"));
        auto w_create_dc = fn_cast<decltype(&::CreateCompatibleDC)>(GetProcAddress(oracle, "CreateCompatibleDC"));
        auto w_delete_dc = fn_cast<decltype(&::DeleteDC)>(GetProcAddress(oracle, "DeleteDC"));
        CHECK(esc && gi && goa && gow && w_esc && w_gi && w_goa && w_gow && w_create_dc && w_delete_dc);
        CHECK(!gdi32_core::resolve("gdi32.dll", "extescape") && !gdi32_core::resolve("gdi32.dll", "GetGlyphOutline"));

        HDC mem = gdi32_core::create_compatible_dc(nullptr);
        HDC disp = gdi32_core::create_dc_w(L"DISPLAY", nullptr, nullptr, nullptr);
        HDC window = reinterpret_cast<HDC>(UINT_PTR(0x1234));   // an unknown handle may be a user32 window DC
        HDC wdc = w_create_dc(nullptr);
        HGDIOBJ brush = gdi32_core::create_solid_brush(RGB(1, 2, 3));   // registry object, not a DC
        CHECK(mem && disp && wdc && brush);
        GLYPHMETRICS gm;
        MAT2 mat{};
        mat.eM11.value = 1; mat.eM22.value = 1;
        WCHAR text[] = {L'A', L'B', L'C', 0};   // plain WCHAR array, no wide literals
        WORD idx[3];
        char buf[64];
        int query = GETTECHNOLOGY;
        auto reset = [&] { memset(&gm, 0xa5, sizeof gm); memset(idx, 0xa5, sizeof idx); memset(buf, 0xa5, sizeof buf); };
        auto clean = [&]() -> bool {
            for (size_t i = 0; i < sizeof gm; ++i) if (reinterpret_cast<unsigned char*>(&gm)[i] != 0xa5) return false;
            for (WORD w : idx) if (w != 0xa5a5) return false;
            for (char c : buf) if (static_cast<unsigned char>(c) != 0xa5) return false;
            return true;
        };
        const LPCSTR in = reinterpret_cast<LPCSTR>(&query);

        for (HDC bad : {HDC(nullptr), reinterpret_cast<HDC>(brush)}) {   // not a DC
            reset();
            SetLastError(0xdead);
            CHECK(esc(bad, QUERYESCSUPPORT, sizeof query, in, 0, nullptr) == 0 && GetLastError() == ERROR_INVALID_HANDLE);
            SetLastError(0xdead);
            CHECK(gi(bad, text, 3, idx, 0) == GDI_ERROR && GetLastError() == 0xdead);
            SetLastError(0xdead);
            CHECK(gow(bad, L'A', GGO_METRICS, &gm, 0, nullptr, &mat) == GDI_ERROR && GetLastError() == 0xdead);
            SetLastError(0xdead);   // only the A call, without GGO_GLYPH_INDEX, reports the handle
            CHECK(goa(bad, 'A', GGO_METRICS, &gm, 0, nullptr, &mat) == GDI_ERROR && GetLastError() == ERROR_INVALID_HANDLE);
            SetLastError(0xdead);
            CHECK(goa(bad, 'A', GGO_METRICS | GGO_GLYPH_INDEX, &gm, 0, nullptr, &mat) == GDI_ERROR && GetLastError() == 0xdead);
            CHECK(clean());
        }
        reset();   // Wine agrees on a null DC
        CHECK(w_esc(nullptr, QUERYESCSUPPORT, sizeof query, in, 0, nullptr) == 0);
        CHECK(w_gi(nullptr, text, 3, idx, 0) == GDI_ERROR);
        CHECK(w_gow(nullptr, L'A', GGO_METRICS, &gm, 0, nullptr, &mat) == GDI_ERROR);
        CHECK(w_goa(nullptr, 'A', GGO_METRICS, &gm, 0, nullptr, &mat) == GDI_ERROR);
        CHECK(clean());

        for (HDC dc : {mem, disp, window}) {
            reset();
            for (int code : {0x7777, int(GETTECHNOLOGY), int(NEXTBAND), int(SETABORTPROC), int(QUERYESCSUPPORT)}) {
                SetLastError(0xdead);   // unsupported escape: 0, last error untouched, output untouched
                CHECK(esc(dc, code, sizeof query, in, 16, buf) == 0 && GetLastError() == 0xdead);
            }
            SetLastError(0xdead);
            CHECK(esc(dc, QUERYESCSUPPORT, 0, nullptr, 0, nullptr) == 0 && GetLastError() == 0xdead);
            SetLastError(0xdead);
            CHECK(gi(dc, text, 0, idx, 0) == 0 && GetLastError() == 0xdead);
            SetLastError(0xdead);
            CHECK(gi(dc, text, -1, idx, 0) == GDI_ERROR && GetLastError() == 0xdead);
            SetLastError(0xdead);
            CHECK(gi(dc, nullptr, 3, idx, 0) == GDI_ERROR && GetLastError() == ERROR_INVALID_PARAMETER);
            SetLastError(0xdead);
            CHECK(gi(dc, text, 3, nullptr, 0) == GDI_ERROR && GetLastError() == ERROR_INVALID_PARAMETER);
            for (DWORD flags : {DWORD(0), DWORD(GGI_MARK_NONEXISTING_GLYPHS), DWORD(0xffffffff)}) {
                SetLastError(0xdead);   // no font: indices cannot be produced
                CHECK(gi(dc, text, 3, idx, flags) == GDI_ERROR && GetLastError() == ERROR_NOT_SUPPORTED);
            }
            for (UINT format = 0; format <= 6; ++format)
            for (UINT flags : {UINT(0), UINT(GGO_GLYPH_INDEX), UINT(GGO_UNHINTED), UINT(GGO_GLYPH_INDEX | GGO_UNHINTED)}) {
                SetLastError(0xdead);
                CHECK(gow(dc, L'A', format | flags, &gm, 64, buf, &mat) == GDI_ERROR && GetLastError() == ERROR_NOT_SUPPORTED);
                SetLastError(0xdead);
                CHECK(goa(dc, 'A', format | flags, &gm, 0, nullptr, &mat) == GDI_ERROR && GetLastError() == ERROR_NOT_SUPPORTED);
            }
            for (UINT format : {UINT(7), UINT(0xff), UINT(0x10000)}) {   // unknown formats, both calls
                SetLastError(0xdead);
                CHECK(gow(dc, L'A', format, &gm, 0, nullptr, &mat) == GDI_ERROR && GetLastError() == 0xdead);
                SetLastError(0xdead);
                CHECK(goa(dc, 'A', format, &gm, 0, nullptr, &mat) == GDI_ERROR && GetLastError() == 0xdead);
            }
            SetLastError(0xdead);
            CHECK(gow(dc, L'A', GGO_METRICS, &gm, 0, nullptr, nullptr) == GDI_ERROR && GetLastError() == 0xdead);
            SetLastError(0xdead);
            CHECK(gow(dc, L'A', GGO_METRICS, nullptr, 0, nullptr, &mat) == GDI_ERROR && GetLastError() == ERROR_INVALID_PARAMETER);
            CHECK(clean());
        }
        reset();   // Wine agrees on a real memory DC for the cases it defines without a font
        for (int code : {0x7777, int(GETTECHNOLOGY), int(QUERYESCSUPPORT)})
            CHECK(w_esc(wdc, code, sizeof query, in, 0, nullptr) == 0);
        CHECK(w_gow(wdc, L'A', GGO_METRICS, &gm, 0, nullptr, nullptr) == GDI_ERROR);
        CHECK(w_gow(wdc, L'A', 0xff, &gm, 0, nullptr, &mat) == GDI_ERROR);
        CHECK(w_gow(wdc, L'A', 0x10000, &gm, 0, nullptr, &mat) == GDI_ERROR);
        CHECK(clean());
        CHECK(gdi32_core::delete_dc(mem) && gdi32_core::delete_dc(disp) && w_delete_dc(wdc) && gdi32_core::delete_object(brush));
        std::puts("GDI32 OFFDEVICE PASS ExtEscape and glyph queries: DC and argument validation, unsupported escapes, no faked glyph data, Wine return values");
    }
    {   // CreateDCA, GetPixel, SetStretchBltMode: Wine is compared on return values;
        // last error is checked against this backend's contract.
        static_assert(BLACKONWHITE == 1 && WHITEONBLACK == 2 && COLORONCOLOR == 3 && HALFTONE == 4 &&
                      STRETCH_ANDSCANS == BLACKONWHITE && STRETCH_ORSCANS == WHITEONBLACK &&
                      STRETCH_DELETESCANS == COLORONCOLOR && STRETCH_HALFTONE == HALFTONE &&
                      gdi32_core::kBlackOnWhite == BLACKONWHITE && gdi32_core::kMaxStretchMode == HALFTONE, "stretch modes");
        using CreateDc = HDC (WINAPI*)(LPCSTR, LPCSTR, LPCSTR, const void*);
        auto resolve = [](const char* name) { return gdi32_core::resolve("gdi32.dll", name); };
        auto create_a = reinterpret_cast<CreateDc>(resolve("CreateDCA"));
        auto get_px = reinterpret_cast<decltype(&::GetPixel)>(resolve("GetPixel"));
        auto set_px = reinterpret_cast<decltype(&::SetPixel)>(resolve("SetPixel"));
        auto set_mode = reinterpret_cast<decltype(&::SetStretchBltMode)>(resolve("SetStretchBltMode"));
        CHECK(create_a && get_px && set_px && set_mode);
        CHECK(!resolve("createdca") && !resolve("getpixel") && !resolve("SetStretchBltmode") && !resolve("GetPixelV"));
        auto w_create_a = fn_cast<CreateDc>(GetProcAddress(oracle, "CreateDCA"));
        auto w_create_dc = fn_cast<decltype(&::CreateCompatibleDC)>(GetProcAddress(oracle, "CreateCompatibleDC"));
        auto w_delete_dc = fn_cast<decltype(&::DeleteDC)>(GetProcAddress(oracle, "DeleteDC"));
        auto w_get_px = fn_cast<decltype(&::GetPixel)>(GetProcAddress(oracle, "GetPixel"));
        auto w_set_px = fn_cast<decltype(&::SetPixel)>(GetProcAddress(oracle, "SetPixel"));
        auto w_set_mode = fn_cast<decltype(&::SetStretchBltMode)>(GetProcAddress(oracle, "SetStretchBltMode"));
        auto w_dib = fn_cast<decltype(&::CreateDIBSection)>(GetProcAddress(oracle, "CreateDIBSection"));
        auto w_select = fn_cast<decltype(&::SelectObject)>(GetProcAddress(oracle, "SelectObject"));
        auto w_del_obj = fn_cast<decltype(&::DeleteObject)>(GetProcAddress(oracle, "DeleteObject"));
        CHECK(w_create_a && w_create_dc && w_delete_dc && w_get_px && w_set_px && w_set_mode &&
              w_dib && w_select && w_del_obj);

        // CreateDCA accepts and refuses what CreateDCW does; Wine agrees on success vs failure.
        struct { const char* driver; const char* device; const char* port; } dc_cases[] = {
            {"DISPLAY", nullptr, nullptr}, {"display", nullptr, nullptr}, {nullptr, "\\\\.\\DISPLAY1", nullptr},
            {"DISPLAY", "\\\\.\\DISPLAY1", "port"}, {nullptr, nullptr, nullptr},
            {"bogus", nullptr, nullptr}, {nullptr, "bogus", nullptr},
        };
        for (auto& c : dc_cases) {
            SetLastError(0xdead);
            HDC ours = create_a(c.driver, c.device, c.port, nullptr);
            DWORD error = GetLastError();
            HDC theirs = w_create_a(c.driver, c.device, c.port, nullptr);
            CHECK((ours != nullptr) == (theirs != nullptr));
            if (ours) {
                CHECK(error == 0xdead && gdi32_core::any(ours)->kind == gdi32_core::Kind::DisplayDc);
                CHECK(gdi32_core::delete_dc(ours) && w_delete_dc(theirs));
            } else {
                CHECK(error == ERROR_INVALID_PARAMETER);
            }
        }
        {
            const std::string long_name(5000, 'A');
            const char* refused[] = {"", "DISPLAY\xe9", long_name.c_str()};   // never matches "DISPLAY" after widening
            for (const char* name : refused) {
                SetLastError(0);
                CHECK(!create_a(name, nullptr, nullptr, nullptr) && GetLastError() == ERROR_INVALID_PARAMETER);
            }
            // The port and DEVMODE are ignored, never dereferenced.
            HDC first = create_a("DISPLAY", nullptr, "LPT1:", reinterpret_cast<const void*>(UINT_PTR(1)));
            HDC second = create_a("DISPLAY", nullptr, nullptr, nullptr);
            CHECK(first && second && first != second);
            CHECK(gdi32_core::delete_dc(first) && gdi32_core::delete_dc(second));
        }

        // GetPixel reads back SetPixel on top-down and bottom-up DIB sections, as Wine does.
        for (int height : {-3, 3}) {
            BITMAPINFO info{};
            info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            info.bmiHeader.biWidth = 4; info.bmiHeader.biHeight = height;
            info.bmiHeader.biPlanes = 1; info.bmiHeader.biBitCount = 32; info.bmiHeader.biCompression = BI_RGB;
            void* bits = nullptr; void* wbits = nullptr;
            HBITMAP bm = gdi32_core::create_dib_section(nullptr, &info, 0, &bits, nullptr, 0);
            HDC dc = gdi32_core::create_compatible_dc(nullptr);
            HDC wdc = w_create_dc(nullptr);
            HBITMAP wbm = w_dib(wdc, &info, DIB_RGB_COLORS, &wbits, nullptr, 0);
            CHECK(bm && bits && dc && wdc && wbm && wbits && gdi32_core::select_object(dc, bm) && w_select(wdc, wbm));
            for (int y = 0; y < 3; ++y)
                for (int x = 0; x < 4; ++x) CHECK(get_px(dc, x, y) == 0 && w_get_px(wdc, x, y) == 0);   // a new surface is black
            for (int y = 0; y < 3; ++y)
                for (int x = 0; x < 4; ++x) {
                    COLORREF color = RGB(10 + x * 40, 20 + y * 60, 200 - x * 10 - y * 20);
                    CHECK(set_px(dc, x, y, color) == color);
                    w_set_px(wdc, x, y, color);
                }
            for (int y = -1; y <= 3; ++y)
                for (int x = -1; x <= 4; ++x) {
                    const bool inside = x >= 0 && x < 4 && y >= 0 && y < 3;
                    COLORREF expected = inside ? RGB(10 + x * 40, 20 + y * 60, 200 - x * 10 - y * 20) : CLR_INVALID;
                    SetLastError(0xdead);
                    CHECK(get_px(dc, x, y) == expected && GetLastError() == 0xdead);
                    CHECK(get_px(dc, x, y) == w_get_px(wdc, x, y));
                }
            for (int x : {INT_MIN, -1, 4, INT_MAX})
                for (int y : {INT_MIN, 0, 3, INT_MAX}) CHECK(get_px(dc, x, y) == CLR_INVALID);
            // The pixel is the BGRX dword SetPixel stored, found by the bitmap's row order; the top byte is ignored.
            const int row = height < 0 ? 0 : 2;   // pixel (2,0) is the first row top-down, the last bottom-up
            DWORD* raw = static_cast<DWORD*>(bits);
            CHECK(raw[row * 4 + 2] == ((DWORD(90) << 16) | (DWORD(20) << 8) | DWORD(180)));
            raw[row * 4 + 2] = 0xff223344u;
            CHECK(get_px(dc, 2, 0) == RGB(0x22, 0x33, 0x44));
            // A blit carries pixels, and the DC reads whatever bitmap is selected.
            HDC copy = gdi32_core::create_compatible_dc(nullptr);
            HBITMAP other = gdi32_core::create_compatible_bitmap(nullptr, 2, 2);
            CHECK(copy && other && gdi32_core::select_object(copy, other));
            CHECK(gdi32_core::bit_blt(copy, 0, 0, 2, 2, dc, 1, 0, SRCCOPY));
            CHECK(get_px(copy, 1, 0) == RGB(0x22, 0x33, 0x44) && get_px(copy, 2, 0) == CLR_INVALID);
            CHECK(gdi32_core::delete_dc(copy));
            CHECK(gdi32_core::select_object(dc, other) == bm);
            CHECK(get_px(dc, 1, 0) == RGB(0x22, 0x33, 0x44) && get_px(dc, 3, 0) == CLR_INVALID);
            CHECK(gdi32_core::select_object(dc, bm) == other && get_px(dc, 2, 0) == RGB(0x22, 0x33, 0x44));
            CHECK(gdi32_core::delete_dc(dc) && w_delete_dc(wdc));
            CHECK(gdi32_core::delete_object(other) && gdi32_core::delete_object(bm) && w_del_obj(wbm));
        }

        // SetStretchBltMode: previous mode returned, per-DC state, Wine return values.
        HGDIOBJ brush = gdi32_core::create_solid_brush(RGB(1, 2, 3));   // a registry object, not a DC
        HDC disp = gdi32_core::create_dc_w(L"DISPLAY", nullptr, nullptr, nullptr);
        HDC mem = gdi32_core::create_compatible_dc(nullptr);
        HDC mem2 = gdi32_core::create_compatible_dc(nullptr);
        HDC wdc = w_create_dc(nullptr);
        HDC deleted = gdi32_core::create_compatible_dc(nullptr);
        CHECK(brush && disp && mem && mem2 && wdc && deleted);
        int expected_previous = BLACKONWHITE;   // every new DC starts here, Wine's memory DC included
        for (int mode : {int(BLACKONWHITE), int(WHITEONBLACK), int(COLORONCOLOR), int(HALFTONE), int(HALFTONE), int(BLACKONWHITE), int(COLORONCOLOR)}) {
            SetLastError(0xdead);
            int previous = set_mode(mem, mode);
            CHECK(previous == expected_previous && previous == w_set_mode(wdc, mode) && GetLastError() == 0xdead);
            expected_previous = mode;
        }
        CHECK(set_mode(mem2, STRETCH_ORSCANS) == BLACKONWHITE && set_mode(disp, STRETCH_HALFTONE) == BLACKONWHITE);   // independent of mem
        CHECK(set_mode(disp, STRETCH_ANDSCANS) == HALFTONE && set_mode(mem2, STRETCH_DELETESCANS) == WHITEONBLACK);
        for (int mode : {0, -1, 5, 0x100, INT_MIN, INT_MAX}) {
            SetLastError(0xdead);
            CHECK(set_mode(mem, mode) == 0 && GetLastError() == ERROR_INVALID_PARAMETER);
            CHECK(w_set_mode(wdc, mode) == 0);
            CHECK(set_mode(mem, COLORONCOLOR) == COLORONCOLOR);   // a refused mode left the DC's mode alone
        }
        CHECK(gdi32_core::delete_dc(deleted));   // nothing registers an object until the handles below are checked
        for (HDC bad : {HDC(nullptr), reinterpret_cast<HDC>(brush), reinterpret_cast<HDC>(UINT_PTR(0x1234)), deleted, reinterpret_cast<HDC>(UINT_PTR(-1))})
            for (int mode : {int(BLACKONWHITE), int(HALFTONE), 0, 99}) {
                SetLastError(0xdead);
                const DWORD want_error = (mode < BLACKONWHITE || mode > HALFTONE) ? ERROR_INVALID_PARAMETER : 0xdead;
                CHECK(set_mode(bad, mode) == 0 && GetLastError() == want_error);
            }
        CHECK(w_set_mode(nullptr, BLACKONWHITE) == 0 && w_set_mode(nullptr, 99) == 0);
        CHECK(w_set_mode(reinterpret_cast<HDC>(UINT_PTR(0x1234)), HALFTONE) == 0);
        for (HDC bad : {HDC(nullptr), reinterpret_cast<HDC>(brush), reinterpret_cast<HDC>(UINT_PTR(0x1234)), deleted, disp, reinterpret_cast<HDC>(UINT_PTR(-1))}) {
            SetLastError(0xdead);   // no surface here (display DC) or no DC at all
            CHECK(get_px(bad, 0, 0) == CLR_INVALID && GetLastError() == 0xdead);
        }
        CHECK(w_get_px(nullptr, 0, 0) == CLR_INVALID && w_get_px(reinterpret_cast<HDC>(UINT_PTR(0x1234)), 0, 0) == CLR_INVALID);
        // A memory DC that never selected a bitmap holds the stock 1x1 bitmap, as Wine's does.
        CHECK(get_px(mem2, 0, 0) == w_get_px(wdc, 0, 0) && get_px(mem2, 1, 0) == w_get_px(wdc, 1, 0) && get_px(mem2, 1, 0) == CLR_INVALID);
        CHECK(gdi32_core::delete_dc(disp) && gdi32_core::delete_dc(mem) && gdi32_core::delete_dc(mem2) && w_delete_dc(wdc));
        CHECK(gdi32_core::delete_object(brush));
        std::puts("GDI32 OFFDEVICE PASS CreateDCA, GetPixel and SetStretchBltMode: CreateDCW parity, SetPixel round trip, bounds, previous mode, invalid DC and mode, Wine return values");
    }
    {   // 29 D3DKMT WDDM thunks: one pointer in, NTSTATUS out. No adapter or driver exists, so a null block is
    // STATUS_INVALID_PARAMETER and any other is STATUS_NOT_SUPPORTED, with the block and last error untouched.
        static const char* const names[] = {
            "D3DKMTCreateAllocation2", "D3DKMTCreateContext", "D3DKMTCreateDevice",
            "D3DKMTCreateSynchronizationObject", "D3DKMTCreateSynchronizationObject2",
            "D3DKMTDestroyAllocation", "D3DKMTDestroyContext", "D3DKMTDestroyDevice",
            "D3DKMTDestroyKeyedMutex", "D3DKMTDestroySynchronizationObject", "D3DKMTEscape",
            "D3DKMTGetDeviceState", "D3DKMTGetMultisampleMethodList", "D3DKMTLock",
            "D3DKMTOpenResource", "D3DKMTPresent", "D3DKMTQueryAdapterInfo",
            "D3DKMTQueryAllocationResidency", "D3DKMTQueryResourceInfo", "D3DKMTRender",
            "D3DKMTSetAllocationPriority", "D3DKMTSetContextSchedulingPriority",
            "D3DKMTSetDisplayPrivateDriverFormat", "D3DKMTSetQueuedLimit",
            "D3DKMTSignalSynchronizationObject", "D3DKMTSignalSynchronizationObject2",
            "D3DKMTUnlock", "D3DKMTWaitForSynchronizationObject", "D3DKMTWaitForSynchronizationObject2",
        };
        constexpr size_t kCount = sizeof(names) / sizeof(names[0]);
        static_assert(kCount == 29, "29 thunks");
        static_assert(sizeof(gdi32_core::kD3dkmtNames) / sizeof(gdi32_core::kD3dkmtNames[0]) == kCount, "route table size");
        using Thunk = LONG (WINAPI*)(void*);
        const LONG invalid_parameter = static_cast<LONG>(0xC000000Du), not_supported = static_cast<LONG>(0xC00000BBu);
        static_assert(sizeof(LONG) == 4, "NTSTATUS is 32 bits");
        unsigned wine_exports = 0;
        for (size_t i = 0; i < kCount; ++i) {
            const char* name = names[i];
            for (size_t j = i + 1; j < kCount; ++j) CHECK(strcmp(name, names[j]) != 0);
            auto thunk = reinterpret_cast<Thunk>(gdi32_core::resolve("gdi32.dll", name));
            CHECK(thunk && gdi32_core::resolve("GDI32.DLL", name));
            unsigned char block[256], before[256];
            memset(block, 0xa5, sizeof block);
            memcpy(before, block, sizeof block);
            SetLastError(0xdead);
            CHECK(thunk(nullptr) == invalid_parameter && GetLastError() == 0xdead);
            CHECK(thunk(block) == not_supported && GetLastError() == 0xdead && !memcmp(block, before, sizeof block));
            CHECK(thunk(reinterpret_cast<void*>(UINT_PTR(1))) == not_supported);   // a non-null block is never read
            CHECK(thunk(nullptr) == invalid_parameter && GetLastError() == 0xdead);
            std::string lower(name);
            for (auto& ch : lower) ch = static_cast<char>(ch | 0x20);
            CHECK(!gdi32_core::resolve("gdi32.dll", lower.c_str()) && !gdi32_core::resolve("user32.dll", name) &&
                  !gdi32_core::resolve("d3d11.dll", name) && !gdi32_core::resolve(nullptr, name));
            // Wine exports only some of these; where it does, a null block is a failure status there too.
            if (auto wine = fn_cast<Thunk>(GetProcAddress(oracle, name))) {
                CHECK(wine(nullptr) < 0);
                ++wine_exports;
            }
        }
        for (const char* other : {"D3DKMTCreateAllocation", "D3DKMTCloseAdapter", "D3DKMTOpenAdapterFromHdc", "D3DKMT", "D3DKMTCreateContextVirtual"})
            CHECK(!gdi32_core::resolve("gdi32.dll", other));   // other D3DKMT names stay unrouted
        std::printf("GDI32 OFFDEVICE PASS %u D3DKMT thunks: resolver lookup, null is STATUS_INVALID_PARAMETER, non-null is STATUS_NOT_SUPPORTED, block and last error untouched (%u also exported by this Wine)\n",
                    unsigned(kCount), wine_exports);
    }
    {   // MoveToEx, GetCharABCWidthsW, AddFontMemResourceEx: state, argument guards, honest refusals
        static_assert(std::is_same<decltype(&gdi32_core::move_to_ex), decltype(&::MoveToEx)>::value, "MoveToEx");
        static_assert(std::is_same<decltype(&gdi32_core::add_font_mem_resource_ex), decltype(&::AddFontMemResourceEx)>::value, "AddFontMemResourceEx");
        auto move = reinterpret_cast<decltype(&::MoveToEx)>(gdi32_core::resolve("gdi32.dll", "MoveToEx"));
        auto abc_widths = reinterpret_cast<BOOL (WINAPI*)(HDC, UINT, UINT, void*)>(gdi32_core::resolve("gdi32.dll", "GetCharABCWidthsW"));
        auto add_font = reinterpret_cast<decltype(&::AddFontMemResourceEx)>(gdi32_core::resolve("gdi32.dll", "AddFontMemResourceEx"));
        CHECK(move && abc_widths && add_font && !gdi32_core::resolve("gdi32.dll", "movetoex") && !gdi32_core::resolve("user32.dll", "MoveToEx"));
        HDC mem = gdi32_core::create_compatible_dc(nullptr);
        HDC disp = gdi32_core::create_dc_w(L"DISPLAY", nullptr, nullptr, nullptr);
        CHECK(mem && disp);
        POINT old = {-1, -1};
        CHECK(move(mem, 5, 6, &old) && old.x == 0 && old.y == 0);   // a new DC starts at the origin
        CHECK(move(mem, -7, 8, &old) && old.x == 5 && old.y == 6);
        CHECK(move(mem, 1, 2, nullptr) && move(mem, 3, 4, &old) && old.x == 1 && old.y == 2);
        CHECK(move(disp, 9, 9, &old) && old.x == 0 && old.y == 0 && move(mem, 0, 0, &old) && old.x == 3 && old.y == 4);   // per DC
        old = {-1, -1};
        SetLastError(0); CHECK(!move(nullptr, 1, 1, &old) && GetLastError() == ERROR_INVALID_HANDLE && old.x == -1 && old.y == -1);
        SetLastError(0); CHECK(!move(reinterpret_cast<HDC>(UINT_PTR(0x1234)), 1, 1, &old) && GetLastError() == ERROR_INVALID_HANDLE && old.x == -1);
        SetLastError(0); CHECK(!move(reinterpret_cast<HDC>(gdi32_core::get_stock_object(WHITE_BRUSH)), 1, 1, &old) && GetLastError() == ERROR_INVALID_HANDLE);

        unsigned char abc[64];
        memset(abc, 0xa5, sizeof abc);
        SetLastError(0); CHECK(!abc_widths(nullptr, 0, 1, abc) && GetLastError() == ERROR_INVALID_HANDLE);
        SetLastError(0); CHECK(!abc_widths(reinterpret_cast<HDC>(UINT_PTR(0x1234)), 0, 1, abc) && GetLastError() == ERROR_INVALID_HANDLE);
        SetLastError(0); CHECK(!abc_widths(mem, 0, 1, nullptr) && GetLastError() == ERROR_INVALID_PARAMETER);
        SetLastError(0); CHECK(!abc_widths(mem, 2, 1, abc) && GetLastError() == ERROR_INVALID_PARAMETER);
        SetLastError(0); CHECK(!abc_widths(mem, 0x41, 0x41, abc) && GetLastError() == ERROR_NOT_SUPPORTED);
        SetLastError(0); CHECK(!abc_widths(disp, 0, 0xffff, abc) && GetLastError() == ERROR_NOT_SUPPORTED);
        for (unsigned char byte : abc) CHECK(byte == 0xa5);   // never written

        static const unsigned char image[16] = {1, 2, 3};
        DWORD count = 0x77;
        SetLastError(0); CHECK(add_font(nullptr, sizeof image, nullptr, &count) == nullptr && GetLastError() == ERROR_INVALID_PARAMETER);
        SetLastError(0); CHECK(add_font(const_cast<unsigned char*>(image), 0, nullptr, &count) == nullptr && GetLastError() == ERROR_INVALID_PARAMETER);
        SetLastError(0); CHECK(add_font(const_cast<unsigned char*>(image), sizeof image, nullptr, nullptr) == nullptr && GetLastError() == ERROR_INVALID_PARAMETER);
        SetLastError(0); CHECK(add_font(const_cast<unsigned char*>(image), sizeof image, nullptr, &count) == nullptr && GetLastError() == ERROR_NOT_SUPPORTED && count == 0x77);
        // Wine 10 agrees on the argument errors (its success path needs a real font, so only these are compared).
        auto w_add = fn_cast<decltype(&::AddFontMemResourceEx)>(GetProcAddress(oracle, "AddFontMemResourceEx"));
        if (w_add) {
            SetLastError(0); CHECK(w_add(nullptr, sizeof image, nullptr, &count) == nullptr && GetLastError() == ERROR_INVALID_PARAMETER);
            SetLastError(0); CHECK(w_add(const_cast<unsigned char*>(image), 0, nullptr, &count) == nullptr && GetLastError() == ERROR_INVALID_PARAMETER);
            SetLastError(0); CHECK(w_add(const_cast<unsigned char*>(image), sizeof image, nullptr, nullptr) == nullptr && GetLastError() == ERROR_INVALID_PARAMETER);
        }
        CHECK(gdi32_core::delete_dc(mem) && gdi32_core::delete_dc(disp));
    }
    FreeLibrary(oracle);
    std::puts("GDI32 OFFDEVICE PASS null-driver pixel format/presentation failures, descriptor guards, last error");
    std::printf("GDI32 OFFDEVICE PASS %u invalid-object cases, Wine differential, output guards, last error, resolver isolation\n", cases);
}
