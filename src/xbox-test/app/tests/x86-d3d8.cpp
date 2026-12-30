// SPDX-License-Identifier: GPL-3.0-or-later
// Portable contract test for the D3D8 bridge: guest layouts, the D3D9 to D3D8 conversions, the render state
// translation, the resource layouts, the sampler state split, the per-device state and the vtable arity tables.
#include <cstdio>
#include <cstring>
#include <iterator>
#include <map>
#include <string>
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

// ---- Phase 8C: vertex and pixel shaders over a mock host D3D9 device ----
// Host objects count themselves, so a test can show every reference the bridge took was given back.
template<int Tag> struct MockObject {
    static int& live_count() { static int n = 0; return n; }
    int refs = 1;
    MockObject() { ++live_count(); }
    void AddRef() { ++refs; }
    void Release() { if (--refs == 0) { --live_count(); delete this; } }
};
using MockDecl = MockObject<0>;
using MockVertexShader = MockObject<1>;
using MockPixelShader = MockObject<2>;
using ShaderState = x86::D3d8DeviceState<int, MockDecl, MockVertexShader, MockPixelShader>;

struct MockHost {
    std::vector<std::string> log;
    MockDecl* decl = nullptr;
    MockVertexShader* vs = nullptr;
    MockPixelShader* ps = nullptr;
    uint32_t fvf = 0;
    std::vector<x86::D3dVertexElement9> elements;
    std::vector<uint32_t> vs_tokens, ps_tokens;
    float constants[256 * 4] = {};
    bool fail_vertex_shader = false, fail_pixel_shader = false;

    MockHost() = default;
    MockHost(const MockHost&) = delete;
    MockHost& operator=(const MockHost&) = delete;
    ~MockHost() {
        if (decl) decl->Release();
        if (vs) vs->Release();
        if (ps) ps->Release();
    }
    template<class T> static void rebind(T*& slot, T* object) {
        if (object) object->AddRef();
        if (slot) slot->Release();
        slot = object;
    }
    template<class T> static void hand_out(T* slot, T*& out) { out = slot; if (out) out->AddRef(); }

    int32_t create_vertex_declaration(const x86::D3dVertexElement9* list, MockDecl*& out) {
        log.push_back("CreateVertexDeclaration");
        elements.clear();
        for (const x86::D3dVertexElement9* e = list;; ++e) { elements.push_back(*e); if (e->stream == 0xFFu) break; }
        out = new MockDecl;
        return 0;
    }
    int32_t create_vertex_shader(const uint32_t* tokens, MockVertexShader*& out) {
        log.push_back("CreateVertexShader");
        if (fail_vertex_shader) return int32_t(x86::kD3d8ErrInvalidCall);
        vs_tokens.clear();
        for (const uint32_t* t = tokens;; ++t) { vs_tokens.push_back(*t); if (*t == 0x0000FFFFu) break; }
        out = new MockVertexShader;
        return 0;
    }
    int32_t create_pixel_shader(const uint32_t* tokens, MockPixelShader*& out) {
        log.push_back("CreatePixelShader");
        if (fail_pixel_shader) return int32_t(x86::kD3d8ErrInvalidCall);
        ps_tokens.clear();
        for (const uint32_t* t = tokens;; ++t) { ps_tokens.push_back(*t); if (*t == 0x0000FFFFu) break; }
        out = new MockPixelShader;
        return 0;
    }
    int32_t set_vertex_declaration(MockDecl* object) { log.push_back("SetVertexDeclaration"); rebind(decl, object); return 0; }
    int32_t set_vertex_shader(MockVertexShader* object) { log.push_back(object ? "SetVertexShader" : "SetVertexShader(NULL)"); rebind(vs, object); return 0; }
    int32_t set_pixel_shader(MockPixelShader* object) { log.push_back(object ? "SetPixelShader" : "SetPixelShader(NULL)"); rebind(ps, object); return 0; }
    int32_t set_fvf(uint32_t value) {  // D3D9 derives a declaration from the FVF
        log.push_back("SetFVF");
        fvf = value;
        rebind(decl, static_cast<MockDecl*>(nullptr));
        return 0;
    }
    int32_t set_vertex_constants(uint32_t reg, const float* data, uint32_t count) {
        log.push_back("SetVertexShaderConstantF");
        for (uint32_t i = 0; i < count * 4u; ++i) constants[reg * 4u + i] = data[i];
        return 0;
    }
    int32_t get_vertex_declaration(MockDecl*& out) { hand_out(decl, out); return 0; }
    int32_t get_vertex_shader(MockVertexShader*& out) { hand_out(vs, out); return 0; }
    int32_t get_pixel_shader(MockPixelShader*& out) { hand_out(ps, out); return 0; }
    int32_t get_fvf(uint32_t& out) { out = fvf; return 0; }
};

template<class Tokens> auto fetch_from(const Tokens& tokens) {
    return [&tokens](uint32_t index, uint32_t& token) { if (index >= tokens.size()) return false; token = tokens[index]; return true; };
}
uint32_t float_bits(float value) { uint32_t bits = 0; std::memcpy(&bits, &value, sizeof bits); return bits; }
constexpr uint32_t vsd_stream(uint32_t n) { return 0x20000000u | n; }
constexpr uint32_t vsd_reg(uint32_t reg, uint32_t type) { return 0x40000000u | (type << 16) | reg; }
constexpr uint32_t vsd_skip(uint32_t dwords) { return 0x40000000u | 0x10000000u | (dwords << 16); }
constexpr uint32_t vsd_const(uint32_t address, uint32_t count) { return 0x80000000u | (count << 25) | address; }
constexpr uint32_t kVsdEnd = 0xFFFFFFFFu;
// D3DVSDE_ registers and D3DVSDT_ types.
constexpr uint32_t kPosition = 0, kBlendWeight = 1, kNormal = 3, kDiffuse = 5, kTex0 = 7;
constexpr uint32_t kFloat1 = 0, kFloat2 = 1, kFloat3 = 2, kD3dColor = 4;

bool same_element(const x86::D3dVertexElement9& e, unsigned stream, unsigned offset, unsigned type, unsigned usage, unsigned index) {
    return e.stream == stream && e.offset == offset && e.type == type && e.method == 0 && e.usage == usage && e.usage_index == index;
}

// Two streams, a skip and an inline constant block: the declaration the tests below share.
const std::vector<uint32_t> kDeclaration = {
    vsd_stream(0), vsd_reg(kPosition, kFloat3), vsd_reg(kNormal, kFloat3), vsd_skip(1), vsd_reg(kDiffuse, kD3dColor),
    vsd_stream(1), vsd_reg(kBlendWeight, kFloat1), vsd_reg(kTex0, kFloat2),
    vsd_const(4, 2), float_bits(1.f), float_bits(2.f), float_bits(3.f), float_bits(4.f),
    float_bits(5.f), float_bits(6.f), float_bits(7.f), float_bits(8.f), kVsdEnd};
// vs_1_1: mov oPos, v0
const std::vector<uint32_t> kVertexFunction = {0xFFFE0101u, 0x00000001u, 0xC00F0000u, 0x90E40000u, 0x0000FFFFu};
// ps_1_1: mov r0, c0
const std::vector<uint32_t> kPixelFunction = {0xFFFF0101u, 0x00000001u, 0x800F0000u, 0xA0E40000u, 0x0000FFFFu};

void declaration_translation() {
    x86::D3d8Declaration d;
    CHECK(x86::d3d8_parse_declaration(fetch_from(kDeclaration), d));
    CHECK(d.tokens == kDeclaration);
    CHECK(d.elements.size() == 6);
    if (d.elements.size() == 6) {
        CHECK(same_element(d.elements[0], 0, 0, 2, 0, 0));    // POSITION float3
        CHECK(same_element(d.elements[1], 0, 12, 2, 3, 0));   // NORMAL float3
        CHECK(same_element(d.elements[2], 0, 28, 4, 10, 0));  // COLOR0 D3DCOLOR after a one DWORD skip
        CHECK(same_element(d.elements[3], 1, 0, 0, 1, 0));    // BLENDWEIGHT float1 on stream 1
        CHECK(same_element(d.elements[4], 1, 4, 1, 5, 0));    // TEXCOORD0 float2
        CHECK(d.elements[5].stream == 0xFFu && d.elements[5].type == 17u);  // D3DDECL_END
    }
    CHECK(d.inputs.size() == 5 && d.inputs[0].reg == 0 && d.inputs[4].reg == 7);
    CHECK(d.constants.size() == 1 && d.constants[0].address == 4 && d.constants[0].data.size() == 8 && d.constants[0].data[0] == 1.f && d.constants[0].data[7] == 8.f);

    // Every D3DVSDE register maps to its D3D9 semantic.
    const unsigned expect[17][2] = {{0, 0}, {1, 0}, {2, 0}, {3, 0}, {4, 0}, {10, 0}, {10, 1}, {5, 0}, {5, 1}, {5, 2}, {5, 3}, {5, 4}, {5, 5}, {5, 6}, {5, 7}, {0, 1}, {3, 1}};
    for (uint32_t reg = 0; reg < 17; ++reg) {
        uint8_t usage = 99, index = 99;
        CHECK(x86::d3d8_input_usage(reg, usage, index) && usage == expect[reg][0] && index == expect[reg][1]);
    }
    uint8_t usage = 0, index = 0;
    CHECK(!x86::d3d8_input_usage(17, usage, index));

    // Types that are not vertex buffer data: a tessellator stream, NOPs, EXT payloads and a skip outside any stream's data.
    const std::vector<uint32_t> tess = {0u, vsd_stream(0), vsd_reg(kPosition, kFloat3), vsd_stream(1u) | 0x10000000u, vsd_reg(kNormal, kFloat3), 0x60000000u,
        0xA0000000u | (2u << 24), 0x11111111u, 0x22222222u, kVsdEnd};
    CHECK(x86::d3d8_parse_declaration(fetch_from(tess), d));
    CHECK(d.elements.size() == 2 && same_element(d.elements[0], 0, 0, 2, 0, 0));

    // Malformed declarations.
    auto bad = [&](std::vector<uint32_t> tokens) { return !x86::d3d8_parse_declaration(fetch_from(tokens), d); };
    CHECK(bad({}));
    CHECK(bad({vsd_stream(0), vsd_reg(kPosition, kFloat3)}));                       // no END
    CHECK(bad({vsd_stream(0), vsd_reg(kPosition, 9), kVsdEnd}));                    // unknown type
    CHECK(bad({vsd_stream(0), vsd_reg(17, kFloat3), kVsdEnd}));                     // unknown register
    CHECK(bad({vsd_stream(0), vsd_const(4, 2), 0, 0, 0, 0, kVsdEnd}));              // truncated constants
    {
        std::vector<uint32_t> top{vsd_const(127, 15)};  // the address field is 7 bits, the count 4: the largest block still fits c0..c255
        top.insert(top.end(), 60, 0u);
        top.push_back(kVsdEnd);
        CHECK(!bad(top) && d.constants.size() == 1 && d.constants[0].address == 127 && d.constants[0].data.size() == 60);
    }
    CHECK(bad({0xC0000000u, kVsdEnd}));                                              // reserved token type
    CHECK(bad({0xFFFFFFFEu}));                                                       // type 7 other than END
    std::vector<uint32_t> many{vsd_stream(0)};
    for (int i = 0; i < 64; ++i) many.push_back(vsd_reg(kPosition, kFloat1));
    many.push_back(kVsdEnd);
    CHECK(bad(many));                                                                // more elements than D3D9 holds
    many.erase(many.begin() + 1, many.begin() + 2);
    CHECK(!bad(many));                                                               // 63 elements fit
}

void bytecode_conversion() {
    x86::D3d8Declaration d;
    CHECK(x86::d3d8_parse_declaration(fetch_from(kDeclaration), d));
    std::vector<uint32_t> function;
    CHECK(x86::d3d8_scan_function(fetch_from(kVertexFunction), false, function) && function == kVertexFunction);
    // One dcl per input register, ascending, between the version and the first instruction.
    const std::vector<uint32_t> converted = x86::d3d8_vertex_function_to_d3d9(function, d);
    const std::vector<uint32_t> expect = {
        0xFFFE0101u,
        0x0000001Fu, 0x80000000u | 0u, 0x900F0000u | 0u,                // dcl_position v0
        0x0000001Fu, 0x80000000u | 1u, 0x900F0000u | 1u,                // dcl_blendweight v1
        0x0000001Fu, 0x80000000u | 3u, 0x900F0000u | 3u,                // dcl_normal v3
        0x0000001Fu, 0x80000000u | 10u, 0x900F0000u | 5u,               // dcl_color v5
        0x0000001Fu, 0x80000000u | 5u, 0x900F0000u | 7u,                // dcl_texcoord v7
        0x00000001u, 0xC00F0000u, 0x90E40000u, 0x0000FFFFu};
    CHECK(converted == expect);

    // The walker takes comments and DEF payloads for data, not for the end token.
    std::vector<uint32_t> out;
    const std::vector<uint32_t> comment = {0xFFFE0101u, 0x0001FFFEu, 0x0000FFFFu, 0x0000FFFFu};
    CHECK(x86::d3d8_scan_function(fetch_from(comment), false, out) && out == comment);
    const std::vector<uint32_t> def = {0xFFFE0101u, 0x00000051u, 0xA00F0000u, 0x0000FFFFu, 0x0000FFFFu, 0x0000FFFFu, 0x0000FFFFu, 0x00000001u, 0xC00F0000u, 0x90E40000u, 0x0000FFFFu};
    CHECK(x86::d3d8_scan_function(fetch_from(def), false, out) && out == def);
    // Tokens after the end are not part of the shader.
    std::vector<uint32_t> trailing = kVertexFunction;
    trailing.push_back(0x12345678u);
    CHECK(x86::d3d8_scan_function(fetch_from(trailing), false, out) && out == kVertexFunction);

    auto rejected = [&](std::vector<uint32_t> tokens, bool pixel) { return !x86::d3d8_scan_function(fetch_from(tokens), pixel, out); };
    CHECK(rejected({}, false));
    CHECK(rejected(kPixelFunction, false));                                              // a pixel shader is not a vertex shader
    CHECK(rejected(kVertexFunction, true));
    CHECK(rejected({0xFFFE0200u, 0x0000FFFFu}, false));                                  // vs_2_0 is D3D9
    CHECK(rejected({0xFFFE0102u, 0x0000FFFFu}, false));                                  // there is no vs_1_2
    CHECK(rejected({0xFFFF0200u, 0x0000FFFFu}, true));
    CHECK(rejected({0xFFFF0105u, 0x0000FFFFu}, true));
    CHECK(rejected({0xFFFE0101u, 0x00000001u, 0xC00F0000u}, false));                     // truncated operands
    CHECK(rejected({0xFFFE0101u, 0x00000001u, 0xC00F0000u, 0x90E40000u}, false));        // no end token
    CHECK(rejected({0xFFFE0101u, 0x0000007Fu, 0x0000FFFFu}, false));                     // unknown opcode
    CHECK(rejected({0xFFFE0101u, 0x00000040u, 0xB00F0000u, 0x0000FFFFu}, false));        // texcoord is pixel only
    CHECK(!rejected({0xFFFF0104u, 0x00000042u, 0x800F0000u, 0xB0E40000u, 0x0000FFFFu}, true));  // ps_1_4 texld takes two operands
    CHECK(!rejected({0xFFFF0101u, 0x00000042u, 0xB00F0000u, 0x0000FFFFu}, true));        // ps_1_1 tex takes one
}

void helper_contracts() {
    CHECK(x86::d3d8_constant_range_ok(0, 256, 256) && x86::d3d8_constant_range_ok(255, 1, 256) && x86::d3d8_constant_range_ok(256, 0, 256));
    CHECK(!x86::d3d8_constant_range_ok(255, 2, 256) && !x86::d3d8_constant_range_ok(257, 0, 256) && !x86::d3d8_constant_range_ok(0, 257, 256));
    CHECK(!x86::d3d8_constant_range_ok(0xFFFFFFFFu, 2, 256) && !x86::d3d8_constant_range_ok(0, 0xFFFFFFFFu, 256));
    CHECK(x86::d3d8_constant_range_ok(7, 1, 8) && !x86::d3d8_constant_range_ok(7, 2, 8));

    x86::D3d8BlobAnswer a = x86::d3d8_blob_answer(20, false, 0);  // no buffer: the size query
    CHECK(a.hr == 0 && a.size == 20 && !a.copy);
    a = x86::d3d8_blob_answer(20, true, 19);
    CHECK(a.hr == x86::kD3d8ErrMoreData && a.size == 20 && !a.copy);
    a = x86::d3d8_blob_answer(20, true, 20);
    CHECK(a.hr == 0 && a.size == 20 && a.copy);
    a = x86::d3d8_blob_answer(0, true, 0);
    CHECK(a.hr == 0 && a.size == 0 && a.copy);
}

void vertex_shader_lifecycle() {
    {
        ShaderState state;
        MockHost host;
        x86::D3d8Declaration d;
        CHECK(x86::d3d8_parse_declaration(fetch_from(kDeclaration), d));
        std::vector<uint32_t> function;
        CHECK(x86::d3d8_scan_function(fetch_from(kVertexFunction), false, function));

        uint32_t handle = 0;
        CHECK(x86::d3d8_create_vertex_shader(state, host, d, &function, 0, handle) == 0);
        CHECK(handle > 0xF0000000u && !x86::d3d8_is_fvf_handle(handle));
        CHECK(host.elements.size() == 6 && same_element(host.elements[2], 0, 28, 4, 10, 0));
        CHECK(host.vs_tokens == x86::d3d8_vertex_function_to_d3d9(function, d));
        CHECK(host.log.size() == 2 && host.log[0] == "CreateVertexDeclaration" && host.log[1] == "CreateVertexShader");
        CHECK(MockDecl::live_count() == 1 && MockVertexShader::live_count() == 1);
        // Creating binds nothing and loads no constants.
        CHECK(host.vs == nullptr && host.constants[16] == 0.f);

        // SetVertexShader binds the declaration and shader, then loads the declaration's constants.
        host.log.clear();
        CHECK(x86::d3d8_set_vertex_shader(state, host, handle) == 0);
        CHECK(host.log == std::vector<std::string>({"SetVertexDeclaration", "SetVertexShader", "SetVertexShaderConstantF"}));
        CHECK(host.vs != nullptr && host.decl != nullptr);
        CHECK(host.constants[16] == 1.f && host.constants[19] == 4.f && host.constants[20] == 5.f && host.constants[23] == 8.f && host.constants[24] == 0.f);
        uint32_t current = 0;
        CHECK(x86::d3d8_get_vertex_shader(state, host, current) == 0 && current == handle);
        CHECK(MockVertexShader::live_count() == 1 && host.vs->refs == 2);  // the Get gave its reference back

        // Back to an FVF: the host leaves programmable shading before it takes the FVF.
        host.log.clear();
        CHECK(x86::d3d8_set_vertex_shader(state, host, 0x112u) == 0);
        CHECK(host.log == std::vector<std::string>({"SetVertexShader(NULL)", "SetFVF"}));
        CHECK(host.vs == nullptr && host.fvf == 0x112u);
        CHECK(x86::d3d8_get_vertex_shader(state, host, current) == 0 && current == 0x112u);
        host.log.clear();
        CHECK(x86::d3d8_set_vertex_shader(state, host, 0) == 0);
        CHECK(host.log == std::vector<std::string>({"SetVertexShader(NULL)", "SetFVF"}) && host.fvf == 0);
        CHECK(x86::d3d8_get_vertex_shader(state, host, current) == 0 && current == 0);

        // Deleting the current shader unbinds it first; every host reference is gone.
        CHECK(x86::d3d8_set_vertex_shader(state, host, handle) == 0);
        CHECK(x86::d3d8_delete_vertex_shader(state, host, handle) == 0);
        CHECK(host.vs == nullptr && MockVertexShader::live_count() == 0 && MockDecl::live_count() == 0);
        CHECK(x86::d3d8_get_vertex_shader(state, host, current) == 0 && current == 0);

        // Use after delete.
        CHECK(x86::d3d8_set_vertex_shader(state, host, handle) == x86::kD3d8ErrInvalidCall);
        CHECK(x86::d3d8_delete_vertex_shader(state, host, handle) == x86::kD3d8ErrInvalidCall);
        CHECK(state.find_vertex_shader(handle) == nullptr);
        // An unknown handle above the FVF range is not an FVF.
        CHECK(x86::d3d8_set_vertex_shader(state, host, 0xF0001234u) == x86::kD3d8ErrInvalidCall);

        // Handles are not reused.
        uint32_t second = 0, third = 0;
        CHECK(x86::d3d8_create_vertex_shader(state, host, d, &function, 0, second) == 0);
        CHECK(x86::d3d8_create_vertex_shader(state, host, d, &function, 0, third) == 0);
        CHECK(second != handle && third != second && third > 0xF0000000u);

        // A declaration only handle (no function) is fixed function: it binds the declaration and no shader.
        uint32_t fixed = 0;
        CHECK(x86::d3d8_create_vertex_shader(state, host, d, nullptr, 0, fixed) == 0);
        CHECK(MockVertexShader::live_count() == 2 && MockDecl::live_count() == 3);
        host.log.clear();
        CHECK(x86::d3d8_set_vertex_shader(state, host, fixed) == 0);
        CHECK(host.vs == nullptr && host.decl != nullptr);
        CHECK(host.log == std::vector<std::string>({"SetVertexDeclaration", "SetVertexShader(NULL)", "SetVertexShaderConstantF"}));
        CHECK(x86::d3d8_get_vertex_shader(state, host, current) == 0 && current == fixed);
        CHECK(state.find_vertex_shader(fixed)->function.empty() && state.find_vertex_shader(fixed)->declaration == kDeclaration);

        // Switching between handles reports the one bound.
        CHECK(x86::d3d8_set_vertex_shader(state, host, third) == 0);
        CHECK(x86::d3d8_get_vertex_shader(state, host, current) == 0 && current == third);

        // A host that refuses the shader leaves nothing behind and issues no handle.
        host.fail_vertex_shader = true;
        const int decls = MockDecl::live_count(), shaders = MockVertexShader::live_count();
        uint32_t refused = 0;
        CHECK(x86::d3d8_create_vertex_shader(state, host, d, &function, 0, refused) == x86::kD3d8ErrInvalidCall && refused == 0);
        CHECK(MockDecl::live_count() == decls && MockVertexShader::live_count() == shaders);
        // The shaders still alive here go with the state.
    }
    CHECK(MockDecl::live_count() == 0 && MockVertexShader::live_count() == 0);
}

void vertex_shader_blobs_and_constants() {
    ShaderState state;
    MockHost host;
    x86::D3d8Declaration d;
    CHECK(x86::d3d8_parse_declaration(fetch_from(kDeclaration), d));
    uint32_t with = 0, without = 0;
    CHECK(x86::d3d8_create_vertex_shader(state, host, d, &kVertexFunction, 0x1u, with) == 0);
    CHECK(x86::d3d8_create_vertex_shader(state, host, d, nullptr, 0, without) == 0);
    ShaderState::VertexShader* a = state.find_vertex_shader(with);
    ShaderState::VertexShader* b = state.find_vertex_shader(without);
    CHECK(a && b);
    if (!a || !b) return;
    CHECK(a->usage == 0x1u && a->declaration == kDeclaration && a->function == kVertexFunction);
    // The size is a byte count and the guest gets back the tokens it supplied, not the D3D9 conversion.
    CHECK(x86::d3d8_blob_answer(a->declaration.size() * 4u, false, 0).size == kDeclaration.size() * 4u);
    CHECK(x86::d3d8_blob_answer(a->function.size() * 4u, false, 0).size == kVertexFunction.size() * 4u);
    CHECK(x86::d3d8_blob_answer(a->function.size() * 4u, true, uint32_t(a->function.size() * 4u - 4u)).hr == x86::kD3d8ErrMoreData);
    CHECK(x86::d3d8_blob_answer(b->function.size() * 4u, false, 0).size == 0);  // a declaration only handle has no function

    // Constants go straight to the host in registers 0..255; each block is bounds checked first.
    const float values[8] = {1.f, 2.f, 3.f, 4.f, 5.f, 6.f, 7.f, 8.f};
    CHECK(x86::d3d8_constant_range_ok(254, 2, x86::kD3d8VertexConstants));
    CHECK(host.set_vertex_constants(254, values, 2) == 0 && host.constants[254 * 4] == 1.f && host.constants[255 * 4 + 3] == 8.f);
    CHECK(!x86::d3d8_constant_range_ok(255, 2, x86::kD3d8VertexConstants));
}

void pixel_shader_lifecycle() {
    {
        ShaderState state;
        MockHost host;
        std::vector<uint32_t> function;
        CHECK(x86::d3d8_scan_function(fetch_from(kPixelFunction), true, function) && function == kPixelFunction);

        uint32_t handle = 0, current = 99;
        CHECK(x86::d3d8_get_pixel_shader(state, host, current) == 0 && current == 0);  // none bound
        CHECK(x86::d3d8_create_pixel_shader(state, host, function, handle) == 0 && handle != 0);
        CHECK(host.ps_tokens == kPixelFunction && MockPixelShader::live_count() == 1);
        CHECK(state.find_pixel_shader(handle)->function == kPixelFunction);
        CHECK(host.ps == nullptr);

        CHECK(x86::d3d8_set_pixel_shader(state, host, handle) == 0 && host.ps != nullptr);
        CHECK(x86::d3d8_get_pixel_shader(state, host, current) == 0 && current == handle);
        CHECK(host.ps->refs == 2);
        CHECK(x86::d3d8_set_pixel_shader(state, host, 0) == 0 && host.ps == nullptr);
        CHECK(host.log.back() == "SetPixelShader(NULL)");
        CHECK(x86::d3d8_get_pixel_shader(state, host, current) == 0 && current == 0);
        CHECK(x86::d3d8_set_pixel_shader(state, host, handle + 100) == x86::kD3d8ErrInvalidCall);

        // Deleting the current shader clears the host binding and invalidates the handle.
        CHECK(x86::d3d8_set_pixel_shader(state, host, handle) == 0);
        CHECK(x86::d3d8_delete_pixel_shader(state, host, handle) == 0);
        CHECK(host.ps == nullptr && MockPixelShader::live_count() == 0);
        CHECK(x86::d3d8_set_pixel_shader(state, host, handle) == x86::kD3d8ErrInvalidCall);
        CHECK(x86::d3d8_delete_pixel_shader(state, host, handle) == x86::kD3d8ErrInvalidCall);
        CHECK(x86::d3d8_delete_pixel_shader(state, host, 0) == x86::kD3d8ErrInvalidCall);

        // Deleting one that is not current leaves the binding alone; handles are not reused.
        uint32_t a = 0, b = 0;
        CHECK(x86::d3d8_create_pixel_shader(state, host, function, a) == 0 && x86::d3d8_create_pixel_shader(state, host, function, b) == 0);
        CHECK(a != handle && b != a && a != 0 && b != 0);
        CHECK(x86::d3d8_set_pixel_shader(state, host, a) == 0 && x86::d3d8_delete_pixel_shader(state, host, b) == 0);
        CHECK(x86::d3d8_get_pixel_shader(state, host, current) == 0 && current == a);

        // A refused shader issues no handle and leaks nothing.
        host.fail_pixel_shader = true;
        uint32_t refused = 0;
        CHECK(x86::d3d8_create_pixel_shader(state, host, function, refused) == x86::kD3d8ErrInvalidCall && refused == 0 && MockPixelShader::live_count() == 1);
        CHECK(state.pixel_shaders.size() == 1);
    }
    CHECK(MockPixelShader::live_count() == 0);
}

void shader_teardown_balance() {
    {
        MockHost host;
        {
            ShaderState state;
            x86::D3d8Declaration d;
            CHECK(x86::d3d8_parse_declaration(fetch_from(kDeclaration), d));
            uint32_t v1 = 0, v2 = 0, p1 = 0, p2 = 0;
            CHECK(x86::d3d8_create_vertex_shader(state, host, d, &kVertexFunction, 0, v1) == 0);
            CHECK(x86::d3d8_create_vertex_shader(state, host, d, nullptr, 0, v2) == 0);
            CHECK(x86::d3d8_create_pixel_shader(state, host, kPixelFunction, p1) == 0);
            CHECK(x86::d3d8_create_pixel_shader(state, host, kPixelFunction, p2) == 0);
            CHECK(x86::d3d8_set_vertex_shader(state, host, v1) == 0 && x86::d3d8_set_pixel_shader(state, host, p1) == 0);
            CHECK(MockDecl::live_count() == 2 && MockVertexShader::live_count() == 1 && MockPixelShader::live_count() == 2);
        }
        // The device state released its references; only the host's own bindings are left, and they go with the host.
        CHECK(MockDecl::live_count() == 1 && MockVertexShader::live_count() == 1 && MockPixelShader::live_count() == 1);
    }
    CHECK(MockDecl::live_count() == 0 && MockVertexShader::live_count() == 0 && MockPixelShader::live_count() == 0);

    // clear_shaders releases everything and invalidates every handle.
    MockHost host;
    ShaderState state;
    uint32_t v = 0, p = 0;
    x86::D3d8Declaration d;
    CHECK(x86::d3d8_parse_declaration(fetch_from(kDeclaration), d));
    CHECK(x86::d3d8_create_vertex_shader(state, host, d, &kVertexFunction, 0, v) == 0 && x86::d3d8_create_pixel_shader(state, host, kPixelFunction, p) == 0);
    state.clear_shaders();
    CHECK(MockDecl::live_count() == 0 && MockVertexShader::live_count() == 0 && MockPixelShader::live_count() == 0);
    CHECK(x86::d3d8_set_vertex_shader(state, host, v) == x86::kD3d8ErrInvalidCall && x86::d3d8_set_pixel_shader(state, host, p) == x86::kD3d8ErrInvalidCall);

    // Reset ends a recording; shaders and blocks survive it.
    ShaderState reset_state;
    CHECK(reset_state.begin_recording() && reset_state.recording);
    reset_state.reset();
    CHECK(!reset_state.recording);
    CHECK(reset_state.begin_recording());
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
    declaration_translation();
    bytecode_conversion();
    helper_contracts();
    vertex_shader_lifecycle();
    vertex_shader_blobs_and_constants();
    pixel_shader_lifecycle();
    shader_teardown_balance();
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
