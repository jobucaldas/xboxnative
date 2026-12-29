// SPDX-License-Identifier: GPL-3.0-or-later
// Portable contract test for the D3D8 bridge: guest layouts, the D3D9 to D3D8 conversions, the render state
// translation and the three vtable arity tables.
#include <cstdio>
#include <iterator>
#include <utility>
#include <vector>
#include "../host/x86/x86_d3d8.h"

namespace {
int failures = 0;
#define CHECK(expr) do { if (!(expr)) { std::fprintf(stderr, "x86-d3d8: line %d: %s\n", __LINE__, #expr); ++failures; } } while (0)

struct Slot { const char* name; unsigned argc; };
// d3d8.h order; argc is the stdcall DWORD count including `this`.
constexpr Slot kD3d8[] = {
    {"QueryInterface", 3}, {"AddRef", 1}, {"Release", 1}, {"RegisterSoftwareDevice", 2}, {"GetAdapterCount", 1},
    {"GetAdapterIdentifier", 4}, {"GetAdapterModeCount", 2}, {"EnumAdapterModes", 4}, {"GetAdapterDisplayMode", 3},
    {"CheckDeviceType", 6}, {"CheckDeviceFormat", 7}, {"CheckDeviceMultiSampleType", 6}, {"CheckDepthStencilMatch", 6},
    {"GetDeviceCaps", 4}, {"GetAdapterMonitor", 2}, {"CreateDevice", 7}};
constexpr Slot kDevice[] = {
    {"QueryInterface", 3}, {"AddRef", 1}, {"Release", 1}, {"TestCooperativeLevel", 1}, {"GetAvailableTextureMem", 1},
    {"ResourceManagerDiscardBytes", 2}, {"GetDirect3D", 2}, {"GetDeviceCaps", 2}, {"GetDisplayMode", 2},
    {"GetCreationParameters", 2}, {"SetCursorProperties", 4}, {"SetCursorPosition", 4}, {"ShowCursor", 2},
    {"CreateAdditionalSwapChain", 3}, {"Reset", 2}, {"Present", 5}, {"GetBackBuffer", 4}, {"GetRasterStatus", 2},
    {"SetGammaRamp", 3}, {"GetGammaRamp", 2}, {"CreateTexture", 8}, {"CreateVolumeTexture", 9},
    {"CreateCubeTexture", 7}, {"CreateVertexBuffer", 6}, {"CreateIndexBuffer", 6}, {"CreateRenderTarget", 7},
    {"CreateDepthStencilSurface", 6}, {"CreateImageSurface", 5}, {"CopyRects", 6}, {"UpdateTexture", 3},
    {"GetFrontBuffer", 2}, {"SetRenderTarget", 3}, {"GetRenderTarget", 2}, {"GetDepthStencilSurface", 2},
    {"BeginScene", 1}, {"EndScene", 1}, {"Clear", 7}, {"SetTransform", 3}, {"GetTransform", 3},
    {"MultiplyTransform", 3}, {"SetViewport", 2}, {"GetViewport", 2}, {"SetMaterial", 2}, {"GetMaterial", 2},
    {"SetLight", 3}, {"GetLight", 3}, {"LightEnable", 3}, {"GetLightEnable", 3}, {"SetClipPlane", 3},
    {"GetClipPlane", 3}, {"SetRenderState", 3}, {"GetRenderState", 3}, {"BeginStateBlock", 1}, {"EndStateBlock", 2},
    {"ApplyStateBlock", 2}, {"CaptureStateBlock", 2}, {"DeleteStateBlock", 2}, {"CreateStateBlock", 3},
    {"SetClipStatus", 2}, {"GetClipStatus", 2}, {"GetTexture", 3}, {"SetTexture", 3}, {"GetTextureStageState", 4},
    {"SetTextureStageState", 4}, {"ValidateDevice", 2}, {"GetInfo", 4}, {"SetPaletteEntries", 3},
    {"GetPaletteEntries", 3}, {"SetCurrentTexturePalette", 2}, {"GetCurrentTexturePalette", 2}, {"DrawPrimitive", 4},
    {"DrawIndexedPrimitive", 6}, {"DrawPrimitiveUP", 5}, {"DrawIndexedPrimitiveUP", 9}, {"ProcessVertices", 6},
    {"CreateVertexShader", 5}, {"SetVertexShader", 2}, {"GetVertexShader", 2}, {"DeleteVertexShader", 2},
    {"SetVertexShaderConstant", 4}, {"GetVertexShaderConstant", 4}, {"GetVertexShaderDeclaration", 4},
    {"GetVertexShaderFunction", 4}, {"SetStreamSource", 4}, {"GetStreamSource", 4}, {"SetIndices", 3},
    {"GetIndices", 3}, {"CreatePixelShader", 3}, {"SetPixelShader", 2}, {"GetPixelShader", 2},
    {"DeletePixelShader", 2}, {"SetPixelShaderConstant", 4}, {"GetPixelShaderConstant", 4},
    {"GetPixelShaderFunction", 4}, {"DrawRectPatch", 4}, {"DrawTriPatch", 4}, {"DeletePatch", 2}};
constexpr Slot kSurface[] = {
    {"QueryInterface", 3}, {"AddRef", 1}, {"Release", 1}, {"GetDevice", 2}, {"SetPrivateData", 5},
    {"GetPrivateData", 4}, {"FreePrivateData", 2}, {"GetContainer", 3}, {"GetDesc", 2}, {"LockRect", 4}, {"UnlockRect", 1}};

template<std::size_t N> void check_arities(const char* iface, const Slot (&expected)[N], const unsigned* actual, std::size_t count) {
    CHECK(count == N);
    for (std::size_t slot = 0; slot < N && slot < count; ++slot)
        if (actual[slot] != expected[slot].argc) {
            std::fprintf(stderr, "x86-d3d8: %s slot %zu %s: argc %u, expected %u\n", iface, slot, expected[slot].name, actual[slot], expected[slot].argc);
            ++failures;
        }
}

void layouts_and_identifier() {
    CHECK(sizeof(x86::D3d8AdapterIdentifier) == 1068u && sizeof(x86::D3dCaps8) == 212u);
    CHECK(sizeof(x86::D3dPresentParameters8) == 52u && sizeof(x86::D3dSurfaceDesc8) == 32u && sizeof(x86::D3d8DisplayMode) == 16u);
    x86::D3d9AdapterIdentifier32 in{};
    std::memset(in.driver, 'd', sizeof in.driver);
    std::memset(in.description, 'e', sizeof in.description);
    std::memset(in.device_name, 'n', sizeof in.device_name);
    in.driver_version_low = 1; in.driver_version_high = 2; in.vendor_id = 3; in.device_id = 4; in.subsys_id = 5; in.revision = 6;
    std::memset(in.device_identifier, 7, sizeof in.device_identifier);
    in.whql_level = 8;
    const auto out = x86::d3d8_adapter_identifier(in);
    CHECK(out.driver[0] == 'd' && out.driver[511] == 'd' && out.description[0] == 'e' && out.description[511] == 'e');
    CHECK(out.driver_version_low == 1u && out.driver_version_high == 2u && out.vendor_id == 3u && out.device_id == 4u);
    CHECK(out.subsys_id == 5u && out.revision == 6u && out.device_identifier[0] == 7u && out.device_identifier[15] == 7u && out.whql_level == 8u);
    CHECK(x86::d3d8_identifier_flags(0u) == 2u && x86::d3d8_identifier_flags(2u) == 0u);
}

void caps() {
    x86::D3dCaps9 in{};
    std::memset(&in, 0xFF, sizeof in);
    in.base.vertex_shader_version = 0xFFFE0300u;
    in.base.pixel_shader_version = 0xFFFF0300u;
    in.base.max_texture_width = 4096u;
    in.base.max_pixel_shader_value = 8.0f;
    auto out = x86::d3d8_caps(in);
    CHECK(out.vertex_shader_version == 0xFFFE0101u && out.pixel_shader_version == 0xFFFF0104u);
    CHECK(out.max_texture_width == 4096u && out.max_pixel_shader_value > 7.9f);
    CHECK(out.caps2 == 0x3FFFFFFFu && out.caps3 == 0xFFFFF07Fu && out.primitive_misc_caps == 0xFFC03FFFu);
    CHECK(out.raster_caps == 0xF0FFFFFFu);  // ZBIAS kept because DEPTHBIAS was reported
    CHECK(out.src_blend_caps == 0xFFFF1FFFu && out.dest_blend_caps == 0xFFFF1FFFu && out.texture_caps == 0xFFDFFFFFu);
    CHECK(out.texture_filter_caps == 0xE7FBE7FFu && out.cube_texture_filter_caps == 0xE7FBE7FFu && out.volume_texture_filter_caps == 0xE7FBE7FFu);
    CHECK(out.line_caps == 0xFFFFFFDFu && out.stencil_caps == 0xFFFFFEFFu && out.vertex_processing_caps == 0xFFFFFCFFu);
    in = {};
    in.base.vertex_shader_version = 0xFFFE0100u;
    in.base.pixel_shader_version = 0xFFFF0101u;
    out = x86::d3d8_caps(in);
    CHECK(out.vertex_shader_version == 0xFFFE0100u && out.pixel_shader_version == 0xFFFF0101u);
    CHECK(out.raster_caps == 0u && out.caps2 == 0x00080000u);  // no ZBIAS without DEPTHBIAS
    in.base.raster_caps = 0x04000000u;
    CHECK(x86::d3d8_caps(in).raster_caps == 0x00004000u);
}

void present_parameters() {
    x86::D3dPresentParameters8 in{640, 480, 22, 1, 0, 1, 0x1234, 0, 1, 75, 1, 60, 0x80000000u};
    auto out = x86::d3d8_present_parameters(in);
    CHECK(out.back_buffer_width == 640u && out.back_buffer_height == 480u && out.back_buffer_format == 22u && out.back_buffer_count == 1u);
    CHECK(out.multisample_type == 0u && out.multisample_quality == 0u && out.swap_effect == 1u && out.device_window == 0x1234u);
    CHECK(out.windowed == 0u && out.enable_auto_depth_stencil == 1u && out.auto_depth_stencil_format == 75u && out.flags == 1u);
    CHECK(out.fullscreen_refresh_rate == 60u && out.presentation_interval == 0x80000000u);
    in.fullscreen_refresh_rate = 0x7FFFFFFFu; in.fullscreen_presentation_interval = 2u;
    out = x86::d3d8_present_parameters(in);
    CHECK(out.fullscreen_refresh_rate == 0u && out.presentation_interval == 2u);
    in.windowed = 1; in.fullscreen_refresh_rate = 60u;
    for (const auto& [guest, host] : {std::pair{0u, 0u}, {1u, 1u}, {0x80000000u, 0x80000000u}, {2u, 0u}}) {
        in.fullscreen_presentation_interval = guest;
        out = x86::d3d8_present_parameters(in);
        CHECK(out.fullscreen_refresh_rate == 0u && out.presentation_interval == host);
    }
    in.swap_effect = 4u; in.fullscreen_presentation_interval = 0u;
    out = x86::d3d8_present_parameters(in);
    CHECK(out.swap_effect == 3u && out.presentation_interval == 1u);
}

void display_modes() {
    // Two X8R8G8B8 modes, no R5G6B5, one X1R5G5B5, three A2R10G10B10.
    auto count = [](uint32_t format) -> uint32_t { return format == 22u ? 2u : format == 24u ? 1u : format == 35u ? 3u : 0u; };
    CHECK(x86::d3d8_mode_count(count) == 6u);
    const std::pair<uint32_t, uint32_t> expected[] = {{22, 0}, {22, 1}, {24, 0}, {35, 0}, {35, 1}, {35, 2}};
    for (uint32_t i = 0; i < std::size(expected); ++i) {
        uint32_t format = 0, index = 99;
        CHECK(x86::d3d8_mode_at(count, i, format, index));
        CHECK(format == expected[i].first && index == expected[i].second);
    }
    uint32_t format = 7, index = 7;
    CHECK(!x86::d3d8_mode_at(count, 6u, format, index) && !x86::d3d8_mode_at(count, 0xFFFFFFFFu, format, index));
    CHECK(format == 7u && index == 7u);
    CHECK(!x86::d3d8_mode_at([](uint32_t) -> uint32_t { return 0u; }, 0u, format, index));
}

void surfaces() {
    const x86::D3dSurfaceDesc9 in{22, 1, 2, 3, 4, 5, 640, 480};
    const auto out = x86::d3d8_surface_desc(in);
    CHECK(out.format == 22u && out.type == 1u && out.usage == 2u && out.pool == 3u);
    CHECK(out.size == 640u * 480u * 4u && out.multisample_type == 4u && out.width == 640u && out.height == 480u);
    CHECK(x86::d3d8_surface_size(23, 3, 5) == 30u && x86::d3d8_surface_size(20, 2, 2) == 12u && x86::d3d8_surface_size(41, 3, 3) == 9u);
    CHECK(x86::d3d8_surface_size(75, 4, 4) == 64u && x86::d3d8_surface_size(116, 2, 1) == 32u);
    CHECK(x86::d3d8_surface_size(0x31545844u, 8, 8) == 32u && x86::d3d8_surface_size(0x31545844u, 1, 1) == 8u);
    for (uint32_t dxt : {0x32545844u, 0x33545844u, 0x34545844u, 0x35545844u}) CHECK(x86::d3d8_surface_size(dxt, 5, 4) == 32u);
    CHECK(x86::d3d8_surface_size(0, 4, 4) == 0u && x86::d3d8_surface_size(0x59565955u, 4, 4) == 0u);
    CHECK(x86::d3d8_surface_size(22, 0xFFFFFFFFu, 2) == 0xFFFFFFFFu);
}

void render_states() {
    std::vector<std::pair<uint32_t, uint32_t>> sets;
    std::vector<bool> software;
    auto set = [&](uint32_t state, uint32_t value) -> uint32_t { sets.emplace_back(state, value); return 0x11u; };
    auto set_software = [&](bool on) -> uint32_t { software.push_back(on); return 0x22u; };
    CHECK(x86::d3d8_set_render_state(7u, 1u, set, set_software) == 0x11u && sets.back() == std::make_pair(7u, 1u));
    CHECK(x86::d3d8_set_render_state(47u, 1u, set, set_software) == 0x11u && sets.back().first == 195u);
    float bias = 0.0f;
    std::memcpy(&bias, &sets.back().second, sizeof bias);
    CHECK(bias < -0.99e-5f && bias > -1.01e-5f);
    CHECK(x86::d3d8_zbias_to_depth_bias(0u) == 0u);
    for (uint32_t z = 0; z <= 16u; ++z) CHECK(x86::d3d8_depth_bias_to_zbias(x86::d3d8_zbias_to_depth_bias(z)) == z);
    CHECK(x86::d3d8_depth_bias_to_zbias(0x3F800000u) == 0u);  // positive bias
    CHECK(x86::d3d8_depth_bias_to_zbias(0x7FC00000u) == 0u);  // NaN
    CHECK(x86::d3d8_depth_bias_to_zbias(0xFF800000u) == 1000000000u);  // -infinity
    CHECK(x86::d3d8_set_render_state(153u, 5u, set, set_software) == 0x22u && software.back());
    const std::size_t forwarded = sets.size();
    for (uint32_t removed : {10u, 30u, 40u, 164u}) CHECK(x86::d3d8_set_render_state(removed, 9u, set, set_software) == 0u);
    CHECK(sets.size() == forwarded && software.size() == 1u);

    std::vector<uint32_t> gets;
    auto get = [&](uint32_t state, uint32_t& value) -> uint32_t { gets.push_back(state); value = state == 195u ? x86::d3d8_zbias_to_depth_bias(3u) : 42u; return 0x33u; };
    auto get_software = [] { return true; };
    uint32_t value = 0;
    CHECK(x86::d3d8_get_render_state(7u, value, get, get_software) == 0x33u && value == 42u && gets.back() == 7u);
    CHECK(x86::d3d8_get_render_state(47u, value, get, get_software) == 0x33u && value == 3u && gets.back() == 195u);
    CHECK(x86::d3d8_get_render_state(153u, value, get, get_software) == 0u && value == 1u);
    const std::size_t asked = gets.size();
    for (uint32_t removed : {10u, 30u, 40u}) { value = 9u; CHECK(x86::d3d8_get_render_state(removed, value, get, get_software) == 0u && value == 0u); }
    CHECK(x86::d3d8_get_render_state(164u, value, get, get_software) == 0u && value == 0x3F800000u);
    CHECK(gets.size() == asked);
}
}  // namespace

int main() {
    layouts_and_identifier();
    caps();
    present_parameters();
    display_modes();
    surfaces();
    render_states();
    check_arities("IDirect3D8", kD3d8, x86::kD3d8Arities, std::size(x86::kD3d8Arities));
    check_arities("IDirect3DDevice8", kDevice, x86::kD3d8DeviceArities, std::size(x86::kD3d8DeviceArities));
    check_arities("IDirect3DSurface8", kSurface, x86::kD3d8SurfaceArities, std::size(x86::kD3d8SurfaceArities));
    static_assert(std::size(kD3d8) == 16 && std::size(kDevice) == 97 && std::size(kSurface) == 11, "expected tables");
    if (failures) { std::fprintf(stderr, "x86-d3d8: %d failures\n", failures); return 1; }
    std::puts("x86-d3d8: PASS");
    return 0;
}
