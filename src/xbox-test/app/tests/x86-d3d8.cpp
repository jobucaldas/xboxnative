// SPDX-License-Identifier: GPL-3.0-or-later
// Portable contract test for the D3D8 bridge: guest layouts, the D3D9 to D3D8 conversions, the render state
// translation, the resource layouts, the sampler state split, the per-device state and the vtable arity tables.
#include <cstdio>
#include <iterator>
#include <map>
#include <tuple>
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

constexpr Slot kResource[] = {
    {"QueryInterface", 3}, {"AddRef", 1}, {"Release", 1}, {"GetDevice", 2}, {"SetPrivateData", 5},
    {"GetPrivateData", 4}, {"FreePrivateData", 2}, {"SetPriority", 2}, {"GetPriority", 1}, {"PreLoad", 1}, {"GetType", 1}};
constexpr Slot kTexture[] = {
    {"QueryInterface", 3}, {"AddRef", 1}, {"Release", 1}, {"GetDevice", 2}, {"SetPrivateData", 5},
    {"GetPrivateData", 4}, {"FreePrivateData", 2}, {"SetPriority", 2}, {"GetPriority", 1}, {"PreLoad", 1}, {"GetType", 1},
    {"SetLOD", 2}, {"GetLOD", 1}, {"GetLevelCount", 1}, {"GetLevelDesc", 3}, {"GetSurfaceLevel", 3}, {"LockRect", 5},
    {"UnlockRect", 2}, {"AddDirtyRect", 2}};
constexpr Slot kCubeTexture[] = {
    {"QueryInterface", 3}, {"AddRef", 1}, {"Release", 1}, {"GetDevice", 2}, {"SetPrivateData", 5},
    {"GetPrivateData", 4}, {"FreePrivateData", 2}, {"SetPriority", 2}, {"GetPriority", 1}, {"PreLoad", 1}, {"GetType", 1},
    {"SetLOD", 2}, {"GetLOD", 1}, {"GetLevelCount", 1}, {"GetLevelDesc", 3}, {"GetCubeMapSurface", 4}, {"LockRect", 6},
    {"UnlockRect", 3}, {"AddDirtyRect", 3}};
constexpr Slot kVolumeTexture[] = {
    {"QueryInterface", 3}, {"AddRef", 1}, {"Release", 1}, {"GetDevice", 2}, {"SetPrivateData", 5},
    {"GetPrivateData", 4}, {"FreePrivateData", 2}, {"SetPriority", 2}, {"GetPriority", 1}, {"PreLoad", 1}, {"GetType", 1},
    {"SetLOD", 2}, {"GetLOD", 1}, {"GetLevelCount", 1}, {"GetLevelDesc", 3}, {"GetVolumeLevel", 3}, {"LockBox", 5},
    {"UnlockBox", 2}, {"AddDirtyBox", 2}};
constexpr Slot kVolume[] = {
    {"QueryInterface", 3}, {"AddRef", 1}, {"Release", 1}, {"GetDevice", 2}, {"SetPrivateData", 5},
    {"GetPrivateData", 4}, {"FreePrivateData", 2}, {"GetContainer", 3}, {"GetDesc", 2}, {"LockBox", 4}, {"UnlockBox", 1}};
constexpr Slot kVertexBuffer[] = {
    {"QueryInterface", 3}, {"AddRef", 1}, {"Release", 1}, {"GetDevice", 2}, {"SetPrivateData", 5},
    {"GetPrivateData", 4}, {"FreePrivateData", 2}, {"SetPriority", 2}, {"GetPriority", 1}, {"PreLoad", 1}, {"GetType", 1},
    {"Lock", 5}, {"Unlock", 1}, {"GetDesc", 2}};
constexpr Slot kIndexBuffer[] = {
    {"QueryInterface", 3}, {"AddRef", 1}, {"Release", 1}, {"GetDevice", 2}, {"SetPrivateData", 5},
    {"GetPrivateData", 4}, {"FreePrivateData", 2}, {"SetPriority", 2}, {"GetPriority", 1}, {"PreLoad", 1}, {"GetType", 1},
    {"Lock", 5}, {"Unlock", 1}, {"GetDesc", 2}};
constexpr Slot kSwapChain[] = {
    {"QueryInterface", 3}, {"AddRef", 1}, {"Release", 1}, {"Present", 5}, {"GetBackBuffer", 4}};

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
    CHECK((out.caps & 0x00000800u) == 0u && out.caps == (0xFFFFFFFFu & ~0x00000800u));  // D3DCAPS_OVERLAY is D3D9 only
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

void phase_8b_layouts() {
    CHECK(sizeof(x86::D3dVolumeDesc8) == 32u && offsetof(x86::D3dVolumeDesc8, size) == 16u && offsetof(x86::D3dVolumeDesc8, depth) == 28u);
    CHECK(sizeof(x86::D3dVolumeDesc9) == 28u && offsetof(x86::D3dVolumeDesc9, width) == 16u);
    CHECK(sizeof(x86::D3dVertexBufferDesc) == 24u && offsetof(x86::D3dVertexBufferDesc, fvf) == 20u);
    CHECK(sizeof(x86::D3dIndexBufferDesc) == 20u && offsetof(x86::D3dIndexBufferDesc, size) == 16u);
    CHECK(sizeof(x86::D3dBox) == 24u && sizeof(x86::D3dClipStatus8) == 8u && sizeof(x86::D3d8Rect) == 16u && sizeof(x86::D3d8Point) == 8u);
    CHECK(sizeof(x86::D3dLockedBox) == 12u && offsetof(x86::D3dLockedBox, bits) == 8u);  // 32-bit guest pointer, not the host's
    CHECK(sizeof(x86::D3dLockedRect) == 8u && offsetof(x86::D3dLockedRect, bits) == 4u);

    const x86::D3dVolumeDesc8 out = x86::d3d8_volume_desc({22, 4, 1, 2, 8, 4, 3});
    CHECK(out.format == 22u && out.type == 4u && out.usage == 1u && out.pool == 2u);
    CHECK(out.size == 8u * 4u * 4u * 3u && out.width == 8u && out.height == 4u && out.depth == 3u);
    CHECK(x86::d3d8_volume_desc({0x31545844u, 4, 0, 1, 8, 8, 2}).size == 32u * 2u);  // DXT1 blocks
    CHECK(x86::d3d8_volume_desc({22, 4, 0, 1, 0xFFFFu, 0xFFFFu, 0xFFFFu}).size == 0xFFFFFFFFu);  // saturates
}

void box_bytes() {
    // 4 x 2 x 3 A8R8G8B8 with row pitch 16 and slice pitch 32: the last row and slice are not padded.
    CHECK(x86::d3d8_box_lock_bytes(1, 4, 4, 2, 3, 16, 32) == 32u * 2u + 16u * 1u + 4u * 4u);
    CHECK(x86::d3d8_box_lock_bytes(4, 8, 8, 8, 2, 16, 64) == 64u + 16u + 16u);  // DXT1: 2x2 blocks, 8 bytes each
    CHECK(x86::d3d8_box_lock_bytes(1, 0, 4, 2, 3, 16, 32) == 96u);  // unknown format: whole slices
    CHECK(x86::d3d8_box_lock_bytes(1, 4, 4, 2, 3, 0, 32) == 0u && x86::d3d8_box_lock_bytes(1, 4, 4, 2, 3, 16, 0) == 0u);
    CHECK(x86::d3d8_box_lock_bytes(1, 4, 0, 2, 3, 16, 32) == 0u && x86::d3d8_box_lock_bytes(1, 4, 4, 2, 0, 16, 32) == 0u);
}

void stage_states() {
    // Every sampler state D3D8 keeps among the stage states, with its D3D9 sampler state.
    const std::pair<uint32_t, uint32_t> samplers[] = {{13, 1}, {14, 2}, {25, 3}, {15, 4}, {16, 5}, {17, 6}, {18, 7}, {19, 8}, {20, 9}, {21, 10}};
    for (const auto& [d3d8, d3d9] : samplers) {
        const auto mapped = x86::d3d8_stage_state(d3d8);
        CHECK(mapped.kind == x86::D3d8StageState::Sampler && mapped.state == d3d9);
    }
    // The genuine stage states pass through unchanged.
    for (uint32_t type : {1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u, 9u, 10u, 11u, 22u, 23u, 24u, 26u, 27u, 28u}) {
        const auto mapped = x86::d3d8_stage_state(type);
        CHECK(mapped.kind == x86::D3d8StageState::Stage && mapped.state == type);
    }
    for (uint32_t type : {0u, 12u, 29u, 30u, 0xFFFFFFFFu}) CHECK(x86::d3d8_stage_state(type).kind == x86::D3d8StageState::Invalid);

    std::vector<std::tuple<char, uint32_t, uint32_t, uint32_t>> calls;
    auto set_stage = [&](uint32_t stage, uint32_t state, uint32_t value) -> uint32_t { calls.emplace_back('t', stage, state, value); return 0x41u; };
    auto set_sampler = [&](uint32_t stage, uint32_t state, uint32_t value) -> uint32_t { calls.emplace_back('s', stage, state, value); return 0x42u; };
    CHECK(x86::d3d8_set_stage_state(3, 16, 2, set_stage, set_sampler) == 0x42u && calls.back() == std::make_tuple('s', 3u, 5u, 2u));
    CHECK(x86::d3d8_set_stage_state(1, 4, 7, set_stage, set_sampler) == 0x41u && calls.back() == std::make_tuple('t', 1u, 4u, 7u));
    const std::size_t made = calls.size();
    CHECK(x86::d3d8_set_stage_state(0, 12, 1, set_stage, set_sampler) == 0u && x86::d3d8_set_stage_state(0, 99, 1, set_stage, set_sampler) == 0u);
    CHECK(calls.size() == made);

    auto get_stage = [](uint32_t stage, uint32_t state, uint32_t& value) -> uint32_t { value = 100u + stage * 10u + state; return 0x51u; };
    auto get_sampler = [](uint32_t stage, uint32_t state, uint32_t& value) -> uint32_t { value = 200u + stage * 10u + state; return 0x52u; };
    uint32_t value = 9;
    CHECK(x86::d3d8_get_stage_state(2, 21, value, get_stage, get_sampler) == 0x52u && value == 200u + 20u + 10u);
    CHECK(x86::d3d8_get_stage_state(2, 11, value, get_stage, get_sampler) == 0x51u && value == 100u + 20u + 11u);
    value = 9;
    CHECK(x86::d3d8_get_stage_state(2, 0, value, get_stage, get_sampler) == 0u && value == 9u);  // unknown: untouched
}

void vertex_shader_handles() {
    CHECK(x86::d3d8_is_fvf_handle(0u) && x86::d3d8_is_fvf_handle(0x112u) && x86::d3d8_is_fvf_handle(0xF0000000u));
    CHECK(!x86::d3d8_is_fvf_handle(0xF0000001u) && !x86::d3d8_is_fvf_handle(0xFFFFFFFFu));
    CHECK(x86::d3d8_get_info(0) == 0x80004005u && x86::d3d8_get_info(3) == 0x80004005u && x86::d3d8_get_info(4) == 1u);
}

void device_state() {
    int released = 0;
    {
        x86::D3d8DeviceState<int> state;
        state.release = [&](int& block) { ++released; block = 0; };
        CHECK(state.base_vertex_index == 0u && !state.recording);

        // BaseVertexIndex follows SetIndices and is cleared by Reset.
        state.set_base_vertex_index(7);
        CHECK(state.base_vertex_index == 7u);
        state.reset();
        CHECK(state.base_vertex_index == 0u);

        // A recording takes the SetIndices base into the block instead of the device.
        state.set_base_vertex_index(5);
        CHECK(!state.recording && state.begin_recording() && state.recording && !state.begin_recording());
        state.set_base_vertex_index(9);
        CHECK(state.base_vertex_index == 5u);
        uint32_t recorded = 0;
        CHECK(state.end_recording(11, recorded) && recorded != 0u && !state.recording);
        uint32_t none = 0;
        CHECK(!state.end_recording(12, none) && none == 0u);
        state.set_base_vertex_index(1);
        CHECK(state.find(recorded) && state.find(recorded)->has_base && state.find(recorded)->base_vertex_index == 9u);
        state.applied(*state.find(recorded));
        CHECK(state.base_vertex_index == 9u);

        // A recording that never touched the indices keeps the device's base.
        CHECK(state.begin_recording());
        uint32_t plain = 0;
        CHECK(state.end_recording(13, plain) && plain != recorded && state.find(plain) && !state.find(plain)->has_base);
        state.set_base_vertex_index(4);
        state.applied(*state.find(plain));
        CHECK(state.base_vertex_index == 4u);

        // CreateStateBlock: only an ALL block carries the base; Capture refreshes it.
        const uint32_t all = state.create(14, true), pixel = state.create(15, false);
        CHECK(all != 0u && pixel != 0u && all != pixel && all != recorded && all != plain && state.blocks.size() == 4u);
        state.set_base_vertex_index(20);
        state.captured(*state.find(all));
        state.captured(*state.find(pixel));
        state.set_base_vertex_index(2);
        state.applied(*state.find(pixel));
        CHECK(state.base_vertex_index == 2u);
        state.applied(*state.find(all));
        CHECK(state.base_vertex_index == 20u);

        // Tokens: never 0, unknown tokens fail, delete releases exactly once.
        CHECK(state.find(0) == nullptr && state.find(0xDEADu) == nullptr);
        CHECK(!state.remove(0) && !state.remove(0xDEADu) && released == 0);
        CHECK(state.remove(pixel) && released == 1 && state.find(pixel) == nullptr && !state.remove(pixel) && released == 1);
        const uint32_t again = state.create(16, false);
        CHECK(again != pixel && again != 0u);  // tokens are not reused while counting up

        // Reset keeps the blocks.
        state.reset();
        CHECK(state.base_vertex_index == 0u && state.find(all) != nullptr);
    }
    CHECK(released == 1 + 4);  // the four blocks still held are released with the device
}

void token_allocation_skips_taken() {
    x86::D3d8DeviceState<int> state;
    uint32_t last = 0;
    for (int i = 0; i < 100; ++i) {
        const uint32_t token = state.create(i, false);
        CHECK(token != 0u && token > last);
        last = token;
    }
    CHECK(state.blocks.size() == 100u);
}

void copy_rects() {
    std::vector<x86::D3d8CopyOp> ops;
    // No lists: the whole surface, which must fit the destination.
    CHECK(x86::d3d8_copy_plan(8, 4, 8, 4, 0, nullptr, nullptr, ops) && ops.size() == 1u);
    CHECK(ops[0].src.left == 0 && ops[0].src.top == 0 && ops[0].src.right == 8 && ops[0].src.bottom == 4 && ops[0].dst_x == 0 && ops[0].dst_y == 0);
    CHECK(x86::d3d8_copy_is_whole(ops[0], 8, 4, 8, 4) && !x86::d3d8_copy_is_whole(ops[0], 8, 4, 16, 4));
    CHECK(!x86::d3d8_copy_plan(8, 4, 7, 4, 0, nullptr, nullptr, ops) && ops.empty());
    // A zero count with a list copies nothing.
    const x86::D3d8Rect rects[] = {{0, 0, 2, 2}, {4, 1, 8, 3}};
    const x86::D3d8Point points[] = {{6, 2}, {0, 0}};
    CHECK(x86::d3d8_copy_plan(8, 4, 8, 4, 0, rects, nullptr, ops) && ops.empty());
    CHECK(x86::d3d8_copy_plan(8, 4, 8, 4, 0, nullptr, points, ops) && ops.empty());
    // No points: every rectangle lands at the origin; with points each lands at its point.
    CHECK(x86::d3d8_copy_plan(8, 4, 4, 4, 2, rects, nullptr, ops) && ops.size() == 2u && ops[1].dst_x == 0 && ops[1].dst_y == 0);
    CHECK(x86::d3d8_copy_plan(8, 4, 8, 4, 2, rects, points, ops) && ops[0].dst_x == 6 && ops[0].dst_y == 2 && ops[1].src.left == 4 && ops[1].dst_x == 0);
    // Bounds: counted rectangles need a list, stay inside the source, and their destination inside the destination.
    CHECK(!x86::d3d8_copy_plan(8, 4, 8, 4, 2, nullptr, points, ops));
    CHECK(!x86::d3d8_copy_plan(4, 4, 8, 4, 2, rects, points, ops));   // second rectangle leaves the source
    CHECK(!x86::d3d8_copy_plan(8, 4, 7, 4, 2, rects, points, ops));   // first destination 6 + 2 > 7
    const x86::D3d8Rect empty[] = {{2, 2, 2, 3}}, negative[] = {{-1, 0, 2, 2}};
    CHECK(!x86::d3d8_copy_plan(8, 4, 8, 4, 1, empty, nullptr, ops) && !x86::d3d8_copy_plan(8, 4, 8, 4, 1, negative, nullptr, ops));
    const x86::D3d8Point behind[] = {{-1, 0}};
    CHECK(!x86::d3d8_copy_plan(8, 4, 8, 4, 1, rects, behind, ops));

    // The host calls to try, by pool: 0 DEFAULT, 1 MANAGED, 2 SYSTEMMEM.
    x86::D3d8CopyPath order[2]{};
    CHECK(x86::d3d8_copy_order(2, 0, false, order) == 2u && order[0] == x86::D3d8CopyPath::UpdateSurface && order[1] == x86::D3d8CopyPath::LockCopy);
    CHECK(x86::d3d8_copy_order(0, 2, true, order) == 2u && order[0] == x86::D3d8CopyPath::RenderTargetData && order[1] == x86::D3d8CopyPath::LockCopy);
    CHECK(x86::d3d8_copy_order(0, 2, false, order) == 1u && order[0] == x86::D3d8CopyPath::LockCopy);
    CHECK(x86::d3d8_copy_order(0, 0, true, order) == 2u && order[0] == x86::D3d8CopyPath::StretchRect && order[1] == x86::D3d8CopyPath::LockCopy);
    CHECK(x86::d3d8_copy_order(1, 1, true, order) == 1u && order[0] == x86::D3d8CopyPath::LockCopy);
    CHECK(x86::d3d8_copy_order(2, 2, true, order) == 1u && order[0] == x86::D3d8CopyPath::LockCopy);

    // The locked copy: 4 byte pixels, source pitch 16 (4 wide) into a destination of pitch 24 (6 wide).
    std::vector<uint8_t> from(16 * 4), into(24 * 4, 0xEE);
    for (std::size_t i = 0; i < from.size(); ++i) from[i] = uint8_t(i);
    CHECK(x86::d3d8_copy_rows(into.data(), 24, from.data(), 16, 1, 4, {{1, 1, 3, 3}, 2, 0}));
    CHECK(into[0 * 24 + 2 * 4] == from[1 * 16 + 1 * 4] && into[1 * 24 + 3 * 4 + 3] == from[2 * 16 + 2 * 4 + 3] && into[0] == 0xEEu && into[0 * 24 + 4 * 4] == 0xEEu);
    CHECK(!x86::d3d8_copy_rows(into.data(), 24, from.data(), 16, 1, 0, {{0, 0, 1, 1}, 0, 0}));  // unknown format
    // DXT: 8 byte blocks, rectangles on block boundaries, sizes rounded up to whole blocks.
    std::vector<uint8_t> blocks(2 * 2 * 8), target(2 * 2 * 8, 0);
    for (std::size_t i = 0; i < blocks.size(); ++i) blocks[i] = uint8_t(i + 1);
    CHECK(x86::d3d8_copy_rows(target.data(), 16, blocks.data(), 16, 4, 8, {{4, 0, 6, 5}, 0, 0}));  // one block column, two block rows
    CHECK(target[0] == blocks[8] && target[7] == blocks[15] && target[16] == blocks[24] && target[8] == 0u && target[24] == 0u);
    CHECK(!x86::d3d8_copy_rows(target.data(), 16, blocks.data(), 16, 4, 8, {{1, 0, 5, 4}, 0, 0}));  // misaligned
    CHECK(!x86::d3d8_copy_rows(target.data(), 16, blocks.data(), 16, 4, 8, {{0, 0, 4, 4}, 0, 2}));  // misaligned destination
}
}  // namespace

int main() {
    layouts_and_identifier();
    caps();
    present_parameters();
    display_modes();
    surfaces();
    render_states();
    phase_8b_layouts();
    box_bytes();
    stage_states();
    vertex_shader_handles();
    device_state();
    token_allocation_skips_taken();
    copy_rects();
    check_arities("IDirect3D8", kD3d8, x86::kD3d8Arities, std::size(x86::kD3d8Arities));
    check_arities("IDirect3DDevice8", kDevice, x86::kD3d8DeviceArities, std::size(x86::kD3d8DeviceArities));
    check_arities("IDirect3DSurface8", kSurface, x86::kD3d8SurfaceArities, std::size(x86::kD3d8SurfaceArities));
    check_arities("IDirect3DTexture8", kTexture, x86::kD3d8TextureArities, std::size(x86::kD3d8TextureArities));
    check_arities("IDirect3DCubeTexture8", kCubeTexture, x86::kD3d8CubeTextureArities, std::size(x86::kD3d8CubeTextureArities));
    check_arities("IDirect3DVolumeTexture8", kVolumeTexture, x86::kD3d8VolumeTextureArities, std::size(x86::kD3d8VolumeTextureArities));
    check_arities("IDirect3DVolume8", kVolume, x86::kD3d8VolumeArities, std::size(x86::kD3d8VolumeArities));
    check_arities("IDirect3DVertexBuffer8", kVertexBuffer, x86::kD3d8VertexBufferArities, std::size(x86::kD3d8VertexBufferArities));
    check_arities("IDirect3DIndexBuffer8", kIndexBuffer, x86::kD3d8IndexBufferArities, std::size(x86::kD3d8IndexBufferArities));
    check_arities("IDirect3DSwapChain8", kSwapChain, x86::kD3d8SwapChainArities, std::size(x86::kD3d8SwapChainArities));
    // The resource base is the same prefix of every resource interface.
    for (const unsigned* table : {x86::kD3d8TextureArities, x86::kD3d8CubeTextureArities, x86::kD3d8VolumeTextureArities, x86::kD3d8VertexBufferArities, x86::kD3d8IndexBufferArities})
        for (std::size_t slot = 0; slot < std::size(kResource); ++slot) CHECK(table[slot] == kResource[slot].argc);
    static_assert(std::size(kTexture) == 19 && std::size(kCubeTexture) == 19 && std::size(kVolumeTexture) == 19 && std::size(kVolume) == 11 &&
                  std::size(kVertexBuffer) == 14 && std::size(kIndexBuffer) == 14 && std::size(kSwapChain) == 5, "expected tables");
    static_assert(std::size(kD3d8) == 16 && std::size(kDevice) == 97 && std::size(kSurface) == 11, "expected tables");
    if (failures) { std::fprintf(stderr, "x86-d3d8: %d failures\n", failures); return 1; }
    std::puts("x86-d3d8: PASS");
    return 0;
}
