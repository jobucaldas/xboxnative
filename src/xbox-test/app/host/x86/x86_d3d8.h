// SPDX-License-Identifier: GPL-3.0-or-later
// PE32 Direct3DCreate8 and the D3D8 COM proxies, marshalled onto the host Direct3D 9 factory. The guest layouts
// and conversions come first and are portable; the COM bridge is Windows only.
#pragma once
#include <cstddef>
#include <cstdint>
#include <algorithm>
#include <array>
#include <cstring>
#include <functional>
#include <initializer_list>
#include <map>
#include <tuple>
#include <type_traits>
#include <vector>
namespace x86 {
struct Registry;
struct Host;

// ---- 32-bit guest layouts. Every member is 4-byte aligned, as under the SDK's pack(4). ----
struct D3d8DisplayMode { uint32_t width, height, refresh_rate, format; };
struct D3d8AdapterIdentifier {
    char driver[512], description[512];
    uint32_t driver_version_low, driver_version_high, vendor_id, device_id, subsys_id, revision;
    uint8_t device_identifier[16];
    uint32_t whql_level;
};
struct D3d9AdapterIdentifier32 {
    char driver[512], description[512], device_name[32];
    uint32_t driver_version_low, driver_version_high, vendor_id, device_id, subsys_id, revision;
    uint8_t device_identifier[16];
    uint32_t whql_level;
};
struct D3dCaps8 {
    uint32_t device_type, adapter_ordinal, caps, caps2, caps3, presentation_intervals, cursor_caps, dev_caps,
        primitive_misc_caps, raster_caps, z_cmp_caps, src_blend_caps, dest_blend_caps, alpha_cmp_caps, shade_caps,
        texture_caps, texture_filter_caps, cube_texture_filter_caps, volume_texture_filter_caps, texture_address_caps,
        volume_texture_address_caps, line_caps, max_texture_width, max_texture_height, max_volume_extent,
        max_texture_repeat, max_texture_aspect_ratio, max_anisotropy;
    float max_vertex_w, guard_band_left, guard_band_top, guard_band_right, guard_band_bottom, extents_adjust;
    uint32_t stencil_caps, fvf_caps, texture_op_caps, max_texture_blend_stages, max_simultaneous_textures,
        vertex_processing_caps, max_active_lights, max_user_clip_planes, max_vertex_blend_matrices,
        max_vertex_blend_matrix_index;
    float max_point_size;
    uint32_t max_primitive_count, max_vertex_index, max_streams, max_stream_stride, vertex_shader_version,
        max_vertex_shader_const, pixel_shader_version;
    float max_pixel_shader_value;
};
// D3DCAPS9 starts with the D3DCAPS8 fields; the rest is D3D9 only.
struct D3dCaps9 { D3dCaps8 base; uint32_t d3d9_only[23]; };
struct D3dPresentParameters8 {
    uint32_t back_buffer_width, back_buffer_height, back_buffer_format, back_buffer_count, multisample_type,
        swap_effect, device_window, windowed, enable_auto_depth_stencil, auto_depth_stencil_format, flags,
        fullscreen_refresh_rate, fullscreen_presentation_interval;
};
struct D3dPresentParameters9 {
    uint32_t back_buffer_width, back_buffer_height, back_buffer_format, back_buffer_count, multisample_type,
        multisample_quality, swap_effect, device_window, windowed, enable_auto_depth_stencil,
        auto_depth_stencil_format, flags, fullscreen_refresh_rate, presentation_interval;
};
struct D3dSurfaceDesc8 { uint32_t format, type, usage, pool, size, multisample_type, width, height; };
struct D3dSurfaceDesc9 { uint32_t format, type, usage, pool, multisample_type, multisample_quality, width, height; };
// D3DVOLUME_DESC8 adds the byte Size that D3DVOLUME_DESC dropped.
struct D3dVolumeDesc8 { uint32_t format, type, usage, pool, size, width, height, depth; };
struct D3dVolumeDesc9 { uint32_t format, type, usage, pool, width, height, depth; };
struct D3dBox { uint32_t left, top, front, right, bottom, back; };
// The guest's D3DLOCKED_BOX and D3DLOCKED_RECT hold a 32-bit pBits.
struct D3dLockedBox { int32_t row_pitch, slice_pitch; uint32_t bits; };
struct D3dLockedRect { int32_t pitch; uint32_t bits; };
struct D3dVertexBufferDesc { uint32_t format, type, usage, pool, size, fvf; };
struct D3dIndexBufferDesc { uint32_t format, type, usage, pool, size; };
struct D3dClipStatus8 { uint32_t clip_union, clip_intersection; };
struct D3d8Rect { int32_t left, top, right, bottom; };
struct D3d8Point { int32_t x, y; };

static_assert(sizeof(D3d8DisplayMode) == 16, "D3DDISPLAYMODE");
static_assert(sizeof(D3d8AdapterIdentifier) == 1068 && offsetof(D3d8AdapterIdentifier, driver_version_low) == 1024 &&
              offsetof(D3d8AdapterIdentifier, device_identifier) == 1048 && offsetof(D3d8AdapterIdentifier, whql_level) == 1064, "D3DADAPTER_IDENTIFIER8");
static_assert(sizeof(D3d9AdapterIdentifier32) == 1100 && offsetof(D3d9AdapterIdentifier32, driver_version_low) == 1056, "D3DADAPTER_IDENTIFIER9");
static_assert(sizeof(D3dCaps8) == 212 && offsetof(D3dCaps8, raster_caps) == 36 && offsetof(D3dCaps8, vertex_shader_version) == 196 &&
              offsetof(D3dCaps8, pixel_shader_version) == 204, "D3DCAPS8");
static_assert(sizeof(D3dCaps9) == 304, "D3DCAPS9");
static_assert(sizeof(D3dPresentParameters8) == 52 && offsetof(D3dPresentParameters8, swap_effect) == 20 &&
              offsetof(D3dPresentParameters8, fullscreen_presentation_interval) == 48, "D3DPRESENT_PARAMETERS8");
static_assert(sizeof(D3dPresentParameters9) == 56 && offsetof(D3dPresentParameters9, swap_effect) == 24, "D3DPRESENT_PARAMETERS9");
static_assert(sizeof(D3dSurfaceDesc8) == 32 && offsetof(D3dSurfaceDesc8, size) == 16 && offsetof(D3dSurfaceDesc8, width) == 24, "D3DSURFACE_DESC8");
static_assert(sizeof(D3dSurfaceDesc9) == 32, "D3DSURFACE_DESC9");
static_assert(sizeof(D3dVolumeDesc8) == 32 && offsetof(D3dVolumeDesc8, size) == 16 && offsetof(D3dVolumeDesc8, width) == 20 &&
              offsetof(D3dVolumeDesc8, depth) == 28, "D3DVOLUME_DESC8");
static_assert(sizeof(D3dVolumeDesc9) == 28 && offsetof(D3dVolumeDesc9, width) == 16, "D3DVOLUME_DESC9");
static_assert(sizeof(D3dBox) == 24 && offsetof(D3dBox, back) == 20, "D3DBOX");
static_assert(sizeof(D3dLockedBox) == 12 && offsetof(D3dLockedBox, slice_pitch) == 4 && offsetof(D3dLockedBox, bits) == 8, "D3DLOCKED_BOX");
static_assert(sizeof(D3dLockedRect) == 8 && offsetof(D3dLockedRect, bits) == 4, "D3DLOCKED_RECT");
static_assert(sizeof(D3dVertexBufferDesc) == 24 && offsetof(D3dVertexBufferDesc, size) == 16 && offsetof(D3dVertexBufferDesc, fvf) == 20, "D3DVERTEXBUFFER_DESC");
static_assert(sizeof(D3dIndexBufferDesc) == 20 && offsetof(D3dIndexBufferDesc, size) == 16, "D3DINDEXBUFFER_DESC");
static_assert(sizeof(D3dClipStatus8) == 8 && offsetof(D3dClipStatus8, clip_intersection) == 4, "D3DCLIPSTATUS8");
static_assert(sizeof(D3d8Rect) == 16 && sizeof(D3d8Point) == 8, "RECT and POINT");

// ---- Conversions ----
inline D3d8AdapterIdentifier d3d8_adapter_identifier(const D3d9AdapterIdentifier32& in) {
    D3d8AdapterIdentifier out{};
    std::memcpy(out.driver, in.driver, sizeof out.driver);
    std::memcpy(out.description, in.description, sizeof out.description);
    out.driver_version_low = in.driver_version_low;
    out.driver_version_high = in.driver_version_high;
    out.vendor_id = in.vendor_id;
    out.device_id = in.device_id;
    out.subsys_id = in.subsys_id;
    out.revision = in.revision;
    std::memcpy(out.device_identifier, in.device_identifier, sizeof out.device_identifier);
    out.whql_level = in.whql_level;
    return out;
}
// D3D8 passes D3DENUM_NO_WHQL_LEVEL (2) to skip the WHQL query; D3D9 passes D3DENUM_WHQL_LEVEL (2) to ask for it.
inline uint32_t d3d8_identifier_flags(uint32_t flags) { return flags ^ 2u; }

// Clears the capability bits D3D8 does not define, restores the two it has that D3D9 dropped (ZBIAS, translated to
// DEPTHBIAS below, and windowed rendering), and limits the shader versions to the D3D8 ones.
inline D3dCaps8 d3d8_caps(const D3dCaps9& in) {
    D3dCaps8 out = in.base;
    out.caps &= ~0x00000800u;                               // D3DCAPS_OVERLAY, which D3D8 never defined
    out.caps2 = (out.caps2 & ~0xC0000000u) | 0x00080000u;  // -AUTOGENMIPMAP -SHARERESOURCE +CANRENDERWINDOWED
    out.caps3 &= ~0x00000F80u;                              // sRGB present, copy-to-memory, DXVA-HD
    out.primitive_misc_caps &= ~0x003FC000u;
    const bool depth_bias = (out.raster_caps & 0x04000000u) != 0u;
    out.raster_caps &= ~0x0F000000u;                        // scissor, depth bias, multisample toggle
    if (depth_bias) out.raster_caps |= 0x00004000u;         // D3DPRASTERCAPS_ZBIAS
    out.src_blend_caps &= ~0x0000E000u;
    out.dest_blend_caps &= ~0x0000E000u;
    out.texture_caps &= ~0x00200000u;
    constexpr uint32_t d3d9_filters = 0x18041800u;          // convolution, pyramidal and gaussian quad
    out.texture_filter_caps &= ~d3d9_filters;
    out.cube_texture_filter_caps &= ~d3d9_filters;
    out.volume_texture_filter_caps &= ~d3d9_filters;
    out.line_caps &= ~0x00000020u;
    out.stencil_caps &= ~0x00000100u;
    out.vertex_processing_caps &= ~0x00000300u;
    if (out.vertex_shader_version > 0xFFFE0101u) out.vertex_shader_version = 0xFFFE0101u;
    if (out.pixel_shader_version > 0xFFFF0104u) out.pixel_shader_version = 0xFFFF0104u;
    return out;
}

inline D3dPresentParameters9 d3d8_present_parameters(const D3dPresentParameters8& in) {
    D3dPresentParameters9 out{in.back_buffer_width, in.back_buffer_height, in.back_buffer_format, in.back_buffer_count,
        in.multisample_type, 0u, in.swap_effect, in.device_window, in.windowed, in.enable_auto_depth_stencil,
        in.auto_depth_stencil_format, in.flags, in.fullscreen_refresh_rate, in.fullscreen_presentation_interval};
    if (out.windowed) {
        out.fullscreen_refresh_rate = 0u;
        // Windowed D3D9 takes only DEFAULT, ONE and IMMEDIATE.
        if (out.presentation_interval != 1u && out.presentation_interval != 0x80000000u) out.presentation_interval = 0u;
    } else if (out.fullscreen_refresh_rate == 0x7FFFFFFFu) {
        out.fullscreen_refresh_rate = 0u;  // D3DPRESENT_RATE_UNLIMITED has no D3D9 value
    }
    if (out.swap_effect == 4u) {  // D3DSWAPEFFECT_COPY_VSYNC is COPY with a one-interval wait in D3D9
        out.swap_effect = 3u;
        out.presentation_interval = 1u;
    }
    return out;
}

// The display formats whose D3D9 mode lists make up the one format-less D3D8 list, in this order.
inline constexpr uint32_t kD3d8ModeFormats[] = {22u /* X8R8G8B8 */, 23u /* R5G6B5 */, 24u /* X1R5G5B5 */, 35u /* A2R10G10B10 */};
// `count(format)` is the D3D9 GetAdapterModeCount of one format.
template<class Count> inline uint32_t d3d8_mode_count(Count count) {
    uint32_t total = 0;
    for (uint32_t format : kD3d8ModeFormats) total += count(format);
    return total;
}
// Resolves a D3D8 mode index to the D3D9 format and index within it. False when the index is out of range.
template<class Count> inline bool d3d8_mode_at(Count count, uint32_t index, uint32_t& format, uint32_t& format_index) {
    for (uint32_t candidate : kD3d8ModeFormats) {
        const uint32_t modes = count(candidate);
        if (index < modes) { format = candidate; format_index = index; return true; }
        index -= modes;
    }
    return false;
}

// The byte size D3D8 reports for one surface; 0 for a format with no known layout.
inline uint32_t d3d8_surface_size(uint32_t format, uint32_t width, uint32_t height) {
    uint64_t columns = width, rows = height, bytes = 0;
    switch (format) {
    case 0x31545844u:  // DXT1
        bytes = 8; break;
    case 0x32545844u: case 0x33545844u: case 0x34545844u: case 0x35545844u:  // DXT2..DXT5
        bytes = 16; break;
    case 116: bytes = 16; break;
    case 36: case 113: case 115: bytes = 8; break;
    case 21: case 22: case 31: case 32: case 33: case 34: case 35: case 62: case 63: case 64: case 67: case 71:
    case 75: case 77: case 79: case 82: case 83: case 112: case 114: bytes = 4; break;
    case 20: bytes = 3; break;
    case 23: case 24: case 25: case 26: case 29: case 30: case 40: case 51: case 60: case 61: case 70: case 73:
    case 80: case 81: case 111: bytes = 2; break;
    case 27: case 28: case 41: case 50: case 52: bytes = 1; break;
    default: return 0u;
    }
    if (format > 0xFFFFu) { columns = (columns + 3) / 4; rows = (rows + 3) / 4; }  // FourCC block formats
    const uint64_t size = columns * rows * bytes;
    return size > 0xFFFFFFFFu ? 0xFFFFFFFFu : uint32_t(size);
}
inline D3dSurfaceDesc8 d3d8_surface_desc(const D3dSurfaceDesc9& in) {
    return {in.format, in.type, in.usage, in.pool, d3d8_surface_size(in.format, in.width, in.height), in.multisample_type, in.width, in.height};
}

// D3D9 dropped the Size from D3DVOLUME_DESC; D3D8 reports the whole volume's byte size.
inline D3dVolumeDesc8 d3d8_volume_desc(const D3dVolumeDesc9& in) {
    const uint64_t size = uint64_t(d3d8_surface_size(in.format, in.width, in.height)) * in.depth;
    return {in.format, in.type, in.usage, in.pool, size > 0xFFFFFFFFu ? 0xFFFFFFFFu : uint32_t(size), in.width, in.height, in.depth};
}
// The bytes the guest must see behind a locked box: the last slice and row are not padded out to their pitch.
// `edge` and `bytes` are the format's block edge and block size; an unknown format (bytes 0) maps whole slices.
inline uint64_t d3d8_box_lock_bytes(uint32_t edge, uint32_t bytes, uint32_t width, uint32_t height, uint32_t depth,
                                    int32_t row_pitch, int32_t slice_pitch) {
    if (row_pitch <= 0 || slice_pitch <= 0 || !width || !height || !depth) return 0;
    if (!bytes) return uint64_t(uint32_t(slice_pitch)) * depth;
    const uint64_t columns = edge == 4u ? (uint64_t(width) + 3u) / 4u : width;
    const uint64_t rows = edge == 4u ? (uint64_t(height) + 3u) / 4u : height;
    return uint64_t(uint32_t(slice_pitch)) * (depth - 1u) + uint64_t(uint32_t(row_pitch)) * (rows - 1u) + columns * bytes;
}

// ---- Texture stage and sampler states ----
// D3D8 keeps the sampler states in the texture stage state space; D3D9 moved them to SetSamplerState.
struct D3d8StageState {
    enum Kind : uint32_t { Invalid, Stage, Sampler } kind;
    uint32_t state;  // the D3DTEXTURESTAGESTATETYPE or D3DSAMPLERSTATETYPE on the host
};
inline D3d8StageState d3d8_stage_state(uint32_t type) {
    switch (type) {
    case 13u: return {D3d8StageState::Sampler, 1u};   // ADDRESSU
    case 14u: return {D3d8StageState::Sampler, 2u};   // ADDRESSV
    case 25u: return {D3d8StageState::Sampler, 3u};   // ADDRESSW
    case 15u: return {D3d8StageState::Sampler, 4u};   // BORDERCOLOR
    case 16u: return {D3d8StageState::Sampler, 5u};   // MAGFILTER
    case 17u: return {D3d8StageState::Sampler, 6u};   // MINFILTER
    case 18u: return {D3d8StageState::Sampler, 7u};   // MIPFILTER
    case 19u: return {D3d8StageState::Sampler, 8u};   // MIPMAPLODBIAS
    case 20u: return {D3d8StageState::Sampler, 9u};   // MAXMIPLEVEL
    case 21u: return {D3d8StageState::Sampler, 10u};  // MAXANISOTROPY
    case 0u: case 12u: return {D3d8StageState::Invalid, 0u};
    default: return type <= 28u ? D3d8StageState{D3d8StageState::Stage, type} : D3d8StageState{D3d8StageState::Invalid, 0u};
    }
}
// An unknown type is ignored and answers D3D_OK, as D3D8 does. `set_stage` and `set_sampler` take (stage, host state, value).
template<class SetStage, class SetSampler> inline uint32_t d3d8_set_stage_state(uint32_t stage, uint32_t type, uint32_t value, SetStage set_stage, SetSampler set_sampler) {
    const D3d8StageState mapped = d3d8_stage_state(type);
    if (mapped.kind == D3d8StageState::Invalid) return 0u;
    return mapped.kind == D3d8StageState::Sampler ? set_sampler(stage, mapped.state, value) : set_stage(stage, mapped.state, value);
}
// `get_stage` and `get_sampler` take (stage, host state, value&); an unknown type leaves `value` alone.
template<class GetStage, class GetSampler> inline uint32_t d3d8_get_stage_state(uint32_t stage, uint32_t type, uint32_t& value, GetStage get_stage, GetSampler get_sampler) {
    const D3d8StageState mapped = d3d8_stage_state(type);
    if (mapped.kind == D3d8StageState::Invalid) return 0u;
    return mapped.kind == D3d8StageState::Sampler ? get_sampler(stage, mapped.state, value) : get_stage(stage, mapped.state, value);
}

// A D3D8 vertex shader handle is an FVF up to 0xF0000000 (this includes 0, no shader); anything above is a shader.
inline bool d3d8_is_fvf_handle(uint32_t handle) { return handle <= 0xF0000000u; }
// IDirect3DDevice8::GetInfo has no diagnostics to report: E_FAIL for the four defined ids, S_FALSE after them.
inline uint32_t d3d8_get_info(uint32_t id) { return id < 4u ? 0x80004005u : 1u; }

// ---- Vertex shader declarations and shader bytecode ----
inline constexpr uint32_t kD3d8ErrInvalidCall = 0x8876086Cu;  // D3DERR_INVALIDCALL
inline constexpr uint32_t kD3d8ErrMoreData = 0x88760867u;     // D3DERR_MOREDATA
inline constexpr uint32_t kD3d8VertexConstants = 256u;
inline constexpr uint32_t kD3d8PixelConstants = 8u;
inline constexpr uint32_t kD3d8DeclMaxTokens = 4096u;
inline constexpr uint32_t kD3d8ShaderMaxTokens = 65536u;
inline constexpr uint32_t kD3d8DeclMaxElements = 63u;  // D3D9 allows 64 including D3DDECL_END

// D3DVERTEXELEMENT9.
struct D3dVertexElement9 { uint16_t stream, offset; uint8_t type, method, usage, usage_index; };
static_assert(sizeof(D3dVertexElement9) == 8 && offsetof(D3dVertexElement9, type) == 4 && offsetof(D3dVertexElement9, usage) == 6, "D3DVERTEXELEMENT9");
// A D3D8 input register and the D3D9 semantic it is declared with.
struct D3d8Input { uint32_t reg; uint8_t usage, usage_index; };
// A D3DVSD_CONST block: `data` holds four floats per register from `address`.
struct D3d8ConstBlock { uint32_t address; std::vector<float> data; };
struct D3d8Declaration {
    std::vector<uint32_t> tokens;  // as the guest wrote them, up to and including D3DVSD_END
    std::vector<D3dVertexElement9> elements;  // D3DDECL_END terminated
    std::vector<D3d8Input> inputs;
    std::vector<D3d8ConstBlock> constants;
};

// D3DVSDE_POSITION .. D3DVSDE_NORMAL2 as D3DDECLUSAGE (0 POSITION, 1 BLENDWEIGHT, 2 BLENDINDICES, 3 NORMAL, 4 PSIZE,
// 5 TEXCOORD, 10 COLOR) and usage index. False for a register past D3DVSDE_NORMAL2.
inline bool d3d8_input_usage(uint32_t reg, uint8_t& usage, uint8_t& index) {
    static constexpr uint8_t table[17][2] = {{0, 0}, {1, 0}, {2, 0}, {3, 0}, {4, 0}, {10, 0}, {10, 1},
        {5, 0}, {5, 1}, {5, 2}, {5, 3}, {5, 4}, {5, 5}, {5, 6}, {5, 7}, {0, 1}, {3, 1}};
    if (reg >= 17u) return false;
    usage = table[reg][0];
    index = table[reg][1];
    return true;
}
// Parses a D3D8 declaration token stream. `fetch(index, token&)` supplies the tokens and answers false past the end of
// the source. False for a stream without D3DVSD_END, a reserved token type, an unknown data type or register, a
// truncated payload, or more elements than D3D9 holds. Tessellator streams describe no vertex buffer data, so they
// translate to nothing.
template<class Fetch> inline bool d3d8_parse_declaration(Fetch fetch, D3d8Declaration& out) {
    out = {};
    static constexpr uint8_t sizes[8] = {4, 8, 12, 16, 4, 4, 4, 8};  // D3DVSDT_FLOAT1 .. D3DVSDT_SHORT4, which D3DDECLTYPE shares
    uint32_t offsets[16] = {};
    uint32_t stream = 0;
    bool tess = false;
    auto take = [&](uint32_t index, uint32_t& token) {
        if (index >= kD3d8DeclMaxTokens || !fetch(index, token)) return false;
        out.tokens.push_back(token);
        return true;
    };
    for (uint32_t i = 0;; ++i) {
        uint32_t t = 0;
        if (!take(i, t)) return false;
        switch (t >> 29) {
        case 0: case 3: break;  // D3DVSD_NOP, D3DVSD_TESSNORMAL and D3DVSD_TESSUV
        case 1:
            tess = (t & 0x10000000u) != 0;
            stream = t & 0xFu;
            break;
        case 2:
            if (t & 0x10000000u) {  // D3DVSD_SKIP counts DWORDs
                if (!tess) offsets[stream] += ((t >> 16) & 0xFu) * 4u;
                break;
            }
            if (tess) break;
            {
                const uint32_t reg = t & 0x1Fu, type = (t >> 16) & 0xFu;
                D3d8Input input{reg, 0, 0};
                if (type > 7u || !d3d8_input_usage(reg, input.usage, input.usage_index) || out.elements.size() >= kD3d8DeclMaxElements) return false;
                out.elements.push_back({uint16_t(stream), uint16_t(offsets[stream]), uint8_t(type), 0, input.usage, input.usage_index});
                out.inputs.push_back(input);
                offsets[stream] += sizes[type];
            }
            break;
        case 4: {
            const uint32_t count = (t >> 25) & 0xFu, address = t & 0x7Fu;
            if (address + count > kD3d8VertexConstants) return false;
            D3d8ConstBlock block{address, std::vector<float>(count * 4u)};
            for (uint32_t k = 0; k < count * 4u; ++k) {
                uint32_t bits = 0;
                if (!take(i + 1u + k, bits)) return false;
                std::memcpy(&block.data[k], &bits, sizeof bits);
            }
            i += count * 4u;
            if (count) out.constants.push_back(std::move(block));
            break;
        }
        case 5: {  // D3DVSD_TOKEN_EXT carries an opaque payload
            const uint32_t extra = (t >> 24) & 0x1Fu;
            for (uint32_t k = 0; k < extra; ++k) {
                uint32_t skipped = 0;
                if (!take(i + 1u + k, skipped)) return false;
            }
            i += extra;
            break;
        }
        case 7:
            if (t != 0xFFFFFFFFu) return false;
            out.elements.push_back({0xFFu, 0, 17u /* D3DDECLTYPE_UNUSED */, 0, 0, 0});
            return true;
        default: return false;  // type 6 is reserved
        }
    }
}

// The operand count of a 1.x instruction (the instruction length bits only exist from 2.0). False for an opcode the
// version does not have.
inline bool d3d8_instruction_params(uint32_t opcode, bool pixel, uint32_t minor, uint32_t& params) {
    if (opcode <= 24u) {
        static constexpr uint8_t table[25] = {0, 2, 3, 3, 4, 3, 2, 2, 3, 3, 3, 3, 3, 3, 2, 2, 2, 3, 4, 2, 3, 3, 3, 3, 3};
        params = table[opcode];
        return true;
    }
    switch (opcode) {
    case 78: case 79: params = 2; return true;  // EXPP, LOGP
    case 81: params = 5; return true;           // DEF: a register and four floats
    default: break;
    }
    if (!pixel) return false;
    switch (opcode) {
    case 64: case 66: params = minor >= 4u ? 2u : 1u; return true;  // TEXCOORD, TEX: the 1.4 forms take a source too
    case 65: case 87: params = 1; return true;                      // TEXKILL, TEXDEPTH
    case 67: case 68: case 69: case 70: case 71: case 72: case 73: case 74: case 77: case 82: case 83: case 84: case 85: case 86:
        params = 2; return true;
    case 76: case 89: params = 3; return true;  // TEXM3x3SPEC, BEM
    case 80: case 88: params = 4; return true;  // CND, CMP
    default: return false;
    }
}
// Reads one shader's token stream, up to and including the end token. Instructions are walked, so a comment or a DEF
// constant that happens to hold 0x0000FFFF is not taken for the end. False for another shader type, a version D3D8
// does not have (vs_1_0 and vs_1_1, ps_1_0 to ps_1_4), an unknown opcode, or a stream that ends early.
template<class Fetch> inline bool d3d8_scan_function(Fetch fetch, bool pixel, std::vector<uint32_t>& out) {
    out.clear();
    uint32_t version = 0;
    auto take = [&](uint32_t index, uint32_t& token) {
        if (index >= kD3d8ShaderMaxTokens || !fetch(index, token)) return false;
        out.push_back(token);
        return true;
    };
    if (!take(0, version) || (version >> 16) != (pixel ? 0xFFFFu : 0xFFFEu) || ((version >> 8) & 0xFFu) != 1u) return false;
    const uint32_t minor = version & 0xFFu;
    if (minor > (pixel ? 4u : 1u)) return false;
    for (uint32_t i = 1;;) {
        uint32_t t = 0;
        if (!take(i, t)) return false;
        const uint32_t opcode = t & 0xFFFFu;
        uint32_t extra = 0;
        if (opcode == 0xFFFFu) return t == 0x0000FFFFu;
        if (opcode == 0xFFFEu) extra = (t >> 16) & 0x7FFFu;  // a comment's length
        else if (opcode == 0xFFFDu && pixel) extra = 0;      // PHASE
        else if (!d3d8_instruction_params(opcode, pixel, minor, extra)) return false;
        for (uint32_t k = 0; k < extra; ++k) {
            uint32_t operand = 0;
            if (!take(i + 1u + k, operand)) return false;
        }
        i += 1u + extra;
    }
}
// D3D9 vs_1_x declares its inputs with dcl; D3D8 took them from the declaration. Rewrites a D3D8 vertex shader as
// vs_1_1 with one dcl per declared input register, right after the version token.
inline std::vector<uint32_t> d3d8_vertex_function_to_d3d9(const std::vector<uint32_t>& function, const D3d8Declaration& declaration) {
    std::vector<D3d8Input> inputs = declaration.inputs;
    std::sort(inputs.begin(), inputs.end(), [](const D3d8Input& a, const D3d8Input& b) { return a.reg < b.reg; });
    std::vector<uint32_t> out{0xFFFE0101u};
    uint32_t previous = 0xFFFFFFFFu;
    for (const D3d8Input& input : inputs) {
        if (input.reg == previous) continue;
        previous = input.reg;
        out.push_back(0x0000001Fu);                                                       // dcl
        out.push_back(0x80000000u | input.usage | (uint32_t(input.usage_index) << 16));   // the semantic
        out.push_back(0x900F0000u | input.reg);                                           // v#.xyzw
    }
    out.insert(out.end(), function.begin() + 1, function.end());
    return out;
}
// A shader constant range within `limit` registers; `count` may be 0.
inline bool d3d8_constant_range_ok(uint32_t reg, uint32_t count, uint32_t limit) { return count <= limit && reg <= limit - count; }

// GetVertexShaderDeclaration, GetVertexShaderFunction and GetPixelShaderFunction share one reply: no buffer asks the
// size, a buffer that is too small reports the size with D3DERR_MOREDATA, anything else copies.
struct D3d8BlobAnswer { uint32_t hr; uint32_t size; bool copy; };
inline D3d8BlobAnswer d3d8_blob_answer(std::size_t bytes, bool has_buffer, uint32_t capacity) {
    const uint32_t size = uint32_t(bytes);
    if (!has_buffer) return {0u, size, false};
    if (capacity < size) return {kD3d8ErrMoreData, size, false};
    return {0u, size, true};
}

// ---- Per-device state ----
// An object type that holds nothing, for a device state that tracks no shaders.
struct D3d8NoObject { void Release() {} };

// D3D9 has no BaseVertexIndex device state (it is a DrawIndexedPrimitive argument) and no integer state block tokens,
// so the D3D8 device keeps both. `Block` is the host state block, released through `release`. D3D8 shader handles are
// DWORDs, so the device also keeps the host vertex declaration, vertex shader and pixel shader behind each handle.
template<class Block, class Decl = D3d8NoObject, class VShader = D3d8NoObject, class PShader = D3d8NoObject> struct D3d8DeviceState {
    using HostDecl = Decl;
    using HostVertexShader = VShader;
    using HostPixelShader = PShader;
    struct Entry { Block block{}; uint32_t base_vertex_index = 0; bool has_base = false; };
    // A vertex shader handle. `shader` is null for a fixed function handle, one made without a function.
    struct VertexShader {
        std::vector<uint32_t> declaration, function;
        std::vector<D3d8ConstBlock> constants;
        Decl* decl = nullptr;
        VShader* shader = nullptr;
        uint32_t usage = 0;
    };
    struct PixelShader { std::vector<uint32_t> function; PShader* shader = nullptr; };
    std::function<void(Block&)> release;
    std::map<uint32_t, Entry> blocks;
    std::map<uint32_t, VertexShader> vertex_shaders;
    std::map<uint32_t, PixelShader> pixel_shaders;
    uint32_t base_vertex_index = 0;
    bool recording = false;

    D3d8DeviceState() = default;
    D3d8DeviceState(const D3d8DeviceState&) = delete;
    D3d8DeviceState& operator=(const D3d8DeviceState&) = delete;
    ~D3d8DeviceState() { clear(); clear_shaders(); }

    // Vertex shader handles live above 0xF0000000 so they never collide with an FVF code (see d3d8_is_fvf_handle).
    uint32_t add_vertex_shader(VertexShader shader) {
        while (next_vertex_ <= 0xF0000000u || next_vertex_ == 0xFFFFFFFFu || vertex_shaders.count(next_vertex_)) {
            if (next_vertex_ <= 0xF0000000u || next_vertex_ == 0xFFFFFFFFu) next_vertex_ = 0xF0000001u;
            else ++next_vertex_;
        }
        const uint32_t handle = next_vertex_++;
        vertex_shaders[handle] = std::move(shader);
        return handle;
    }
    VertexShader* find_vertex_shader(uint32_t handle) {
        const auto it = vertex_shaders.find(handle);
        return it == vertex_shaders.end() ? nullptr : &it->second;
    }
    bool remove_vertex_shader(uint32_t handle) {
        const auto it = vertex_shaders.find(handle);
        if (it == vertex_shaders.end()) return false;
        release_vertex(it->second);
        vertex_shaders.erase(it);
        return true;
    }
    // The handle behind a host object, 0 when the host's current object is not one of ours.
    uint32_t vertex_handle_for_decl(const Decl* decl) const {
        for (const auto& [handle, shader] : vertex_shaders) if (decl && shader.decl == decl) return handle;
        return 0;
    }
    uint32_t vertex_handle_for_shader(const VShader* object) const {
        for (const auto& [handle, shader] : vertex_shaders) if (object && shader.shader == object) return handle;
        return 0;
    }
    uint32_t add_pixel_shader(PixelShader shader) {
        while (next_pixel_ == 0u || pixel_shaders.count(next_pixel_)) ++next_pixel_;
        const uint32_t handle = next_pixel_++;
        pixel_shaders[handle] = std::move(shader);
        return handle;
    }
    PixelShader* find_pixel_shader(uint32_t handle) {
        const auto it = pixel_shaders.find(handle);
        return it == pixel_shaders.end() ? nullptr : &it->second;
    }
    bool remove_pixel_shader(uint32_t handle) {
        const auto it = pixel_shaders.find(handle);
        if (it == pixel_shaders.end()) return false;
        if (it->second.shader) it->second.shader->Release();
        pixel_shaders.erase(it);
        return true;
    }
    uint32_t pixel_handle_for_shader(const PShader* object) const {
        for (const auto& [handle, shader] : pixel_shaders) if (object && shader.shader == object) return handle;
        return 0;
    }
    // Releases every host shader object. The host device must still be alive.
    void clear_shaders() {
        for (auto& [handle, shader] : vertex_shaders) release_vertex(shader);
        for (auto& [handle, shader] : pixel_shaders) if (shader.shader) shader.shader->Release();
        vertex_shaders.clear();
        pixel_shaders.clear();
    }

    // SetIndices: while a block records, the index buffer goes into the block and the device keeps its own.
    void set_base_vertex_index(uint32_t base) {
        if (recording) { recorded_base_ = base; recorded_has_base_ = true; }
        else base_vertex_index = base;
    }
    // Reset puts the device back to its default state: no index buffer, so base 0, and no recording in progress (the host
    // drops it). Blocks and shaders survive.
    void reset() { base_vertex_index = 0; recording = false; }
    bool begin_recording() {
        if (recording) return false;
        recording = true; recorded_has_base_ = false; recorded_base_ = 0;
        return true;
    }
    // Ends the recording and gives the block a token (never 0). False when nothing was recording.
    bool end_recording(Block block, uint32_t& token) {
        if (!recording) return false;
        recording = false;
        token = add(std::move(block), recorded_has_base_, recorded_base_);
        return true;
    }
    // CreateStateBlock: only an ALL block includes the index buffer, so only it restores the base.
    uint32_t create(Block block, bool includes_indices) { return add(std::move(block), includes_indices, base_vertex_index); }
    Entry* find(uint32_t token) {
        const auto it = blocks.find(token);
        return it == blocks.end() ? nullptr : &it->second;
    }
    // Called after the host applied or captured the block.
    void applied(const Entry& entry) { if (entry.has_base) base_vertex_index = entry.base_vertex_index; }
    void captured(Entry& entry) { if (entry.has_base) entry.base_vertex_index = base_vertex_index; }
    bool remove(uint32_t token) {
        const auto it = blocks.find(token);
        if (it == blocks.end()) return false;
        if (release) release(it->second.block);
        blocks.erase(it);
        return true;
    }
    void clear() {
        if (release) for (auto& [token, entry] : blocks) release(entry.block);
        blocks.clear();
    }

private:
    void release_vertex(VertexShader& shader) {
        if (shader.shader) shader.shader->Release();
        if (shader.decl) shader.decl->Release();
        shader.shader = nullptr;
        shader.decl = nullptr;
    }
    uint32_t add(Block block, bool has_base, uint32_t base) {
        while (next_token_ == 0u || blocks.count(next_token_)) ++next_token_;
        const uint32_t token = next_token_++;
        blocks[token] = Entry{std::move(block), base, has_base};
        return token;
    }
    uint32_t next_token_ = 1u;
    uint32_t next_vertex_ = 0xF0000001u;
    uint32_t next_pixel_ = 1u;
    uint32_t recorded_base_ = 0;
    bool recorded_has_base_ = false;
};

// ---- Shader operations over a host device ----
// `Host` is the host D3D9 device as these calls (HRESULTs as int32_t, negative for failure): create_vertex_declaration(
// const D3dVertexElement9*, Decl*&), create_vertex_shader(const uint32_t*, VShader*&), create_pixel_shader(const
// uint32_t*, PShader*&), set_vertex_declaration, set_vertex_shader, set_pixel_shader, set_fvf, set_vertex_constants(reg,
// const float*, count), get_vertex_declaration(Decl*&), get_vertex_shader(VShader*&), get_pixel_shader(PShader*&)
// (each Get hands out a reference) and get_fvf(uint32_t&).

// CreateVertexShader over a parsed declaration. `function` is the scanned D3D8 bytecode, null for a fixed function handle.
template<class State, class Host> inline uint32_t d3d8_create_vertex_shader(State& state, Host& host, const D3d8Declaration& declaration,
                                                                           const std::vector<uint32_t>* function, uint32_t usage, uint32_t& handle) {
    typename State::VertexShader shader;
    int32_t hr = host.create_vertex_declaration(declaration.elements.data(), shader.decl);
    if (hr < 0 || !shader.decl) return hr < 0 ? uint32_t(hr) : kD3d8ErrInvalidCall;
    if (function) {
        const std::vector<uint32_t> converted = d3d8_vertex_function_to_d3d9(*function, declaration);
        hr = host.create_vertex_shader(converted.data(), shader.shader);
        if (hr < 0 || !shader.shader) {
            shader.decl->Release();
            return hr < 0 ? uint32_t(hr) : kD3d8ErrInvalidCall;
        }
        shader.function = *function;
    }
    shader.declaration = declaration.tokens;
    shader.constants = declaration.constants;
    shader.usage = usage;
    handle = state.add_vertex_shader(std::move(shader));
    return 0u;
}
// SetVertexShader. An FVF code (or 0) leaves programmable shading; a handle binds its declaration and shader, then loads
// the constants its declaration carried.
template<class State, class Host> inline uint32_t d3d8_set_vertex_shader(State& state, Host& host, uint32_t handle) {
    if (d3d8_is_fvf_handle(handle)) {
        const int32_t hr = host.set_vertex_shader(nullptr);
        return uint32_t(hr < 0 ? hr : host.set_fvf(handle));
    }
    typename State::VertexShader* shader = state.find_vertex_shader(handle);
    if (!shader) return kD3d8ErrInvalidCall;
    int32_t hr = host.set_vertex_declaration(shader->decl);
    if (hr >= 0) hr = host.set_vertex_shader(shader->shader);
    for (const D3d8ConstBlock& block : shader->constants) {
        if (hr < 0) break;
        hr = host.set_vertex_constants(block.address, block.data.data(), uint32_t(block.data.size() / 4u));
    }
    return uint32_t(hr);
}
// GetVertexShader: the handle whose objects the host has bound, else the host's FVF. Asking the host keeps this right
// after a state block changed the binding behind the device's back.
template<class State, class Host> inline uint32_t d3d8_get_vertex_shader(State& state, Host& host, uint32_t& handle) {
    typename State::HostVertexShader* shader = nullptr;
    int32_t hr = host.get_vertex_shader(shader);
    if (hr < 0) return uint32_t(hr);
    uint32_t found = 0;
    if (shader) { found = state.vertex_handle_for_shader(shader); shader->Release(); }
    if (!found) {
        typename State::HostDecl* decl = nullptr;
        hr = host.get_vertex_declaration(decl);
        if (hr < 0) return uint32_t(hr);
        if (decl) { found = state.vertex_handle_for_decl(decl); decl->Release(); }
    }
    if (found) { handle = found; return 0u; }
    uint32_t fvf = 0;
    hr = host.get_fvf(fvf);
    if (hr >= 0) handle = fvf;
    return uint32_t(hr);
}
// DeleteVertexShader. The handle stops being current first, as the host would otherwise keep drawing with it.
template<class State, class Host> inline uint32_t d3d8_delete_vertex_shader(State& state, Host& host, uint32_t handle) {
    if (!state.find_vertex_shader(handle)) return kD3d8ErrInvalidCall;
    uint32_t current = 0;
    if (d3d8_get_vertex_shader(state, host, current) == 0u && current == handle) d3d8_set_vertex_shader(state, host, 0u);
    state.remove_vertex_shader(handle);
    return 0u;
}
template<class State, class Host> inline uint32_t d3d8_create_pixel_shader(State& state, Host& host, const std::vector<uint32_t>& function, uint32_t& handle) {
    typename State::PixelShader shader;
    const int32_t hr = host.create_pixel_shader(function.data(), shader.shader);
    if (hr < 0 || !shader.shader) return hr < 0 ? uint32_t(hr) : kD3d8ErrInvalidCall;
    shader.function = function;
    handle = state.add_pixel_shader(std::move(shader));
    return 0u;
}
template<class State, class Host> inline uint32_t d3d8_set_pixel_shader(State& state, Host& host, uint32_t handle) {
    if (!handle) return uint32_t(host.set_pixel_shader(nullptr));
    typename State::PixelShader* shader = state.find_pixel_shader(handle);
    return shader ? uint32_t(host.set_pixel_shader(shader->shader)) : kD3d8ErrInvalidCall;
}
// GetPixelShader: 0 when no shader of this device is bound.
template<class State, class Host> inline uint32_t d3d8_get_pixel_shader(State& state, Host& host, uint32_t& handle) {
    typename State::HostPixelShader* shader = nullptr;
    const int32_t hr = host.get_pixel_shader(shader);
    if (hr < 0) return uint32_t(hr);
    handle = shader ? state.pixel_handle_for_shader(shader) : 0u;
    if (shader) shader->Release();
    return 0u;
}
template<class State, class Host> inline uint32_t d3d8_delete_pixel_shader(State& state, Host& host, uint32_t handle) {
    if (!state.find_pixel_shader(handle)) return kD3d8ErrInvalidCall;
    uint32_t current = 0;
    if (d3d8_get_pixel_shader(state, host, current) == 0u && current == handle) host.set_pixel_shader(nullptr);
    state.remove_pixel_shader(handle);
    return 0u;
}

// ---- CopyRects ----
struct D3d8CopyOp { D3d8Rect src; int32_t dst_x, dst_y; };
// Turns CopyRects' arguments into copies. Neither list and a zero count copy the whole surface; a missing point list
// copies every rectangle to the origin. False when a rectangle or its destination leaves either surface.
inline bool d3d8_copy_plan(uint32_t src_width, uint32_t src_height, uint32_t dst_width, uint32_t dst_height, uint32_t count,
                           const D3d8Rect* rects, const D3d8Point* points, std::vector<D3d8CopyOp>& ops) {
    ops.clear();
    if (!count && !rects && !points) {
        if (src_width > dst_width || src_height > dst_height || src_width > 0x7FFFFFFFu || src_height > 0x7FFFFFFFu) return false;
        ops.push_back({{0, 0, int32_t(src_width), int32_t(src_height)}, 0, 0});
        return true;
    }
    if (!count) return true;
    if (!rects) return false;
    for (uint32_t i = 0; i < count; ++i) {
        const D3d8Rect r = rects[i];
        const D3d8Point to = points ? points[i] : D3d8Point{0, 0};
        if (r.left < 0 || r.top < 0 || r.left >= r.right || r.top >= r.bottom || int64_t(r.right) > int64_t(src_width) ||
            int64_t(r.bottom) > int64_t(src_height) || to.x < 0 || to.y < 0) return false;
        if (int64_t(to.x) + (int64_t(r.right) - r.left) > int64_t(dst_width) ||
            int64_t(to.y) + (int64_t(r.bottom) - r.top) > int64_t(dst_height)) return false;
        ops.push_back({r, to.x, to.y});
    }
    return true;
}
// True when the single copy moves one whole surface onto an equally sized one.
inline bool d3d8_copy_is_whole(const D3d8CopyOp& op, uint32_t src_width, uint32_t src_height, uint32_t dst_width, uint32_t dst_height) {
    return op.src.left == 0 && op.src.top == 0 && op.dst_x == 0 && op.dst_y == 0 && src_width == dst_width && src_height == dst_height &&
           uint32_t(op.src.right) == src_width && uint32_t(op.src.bottom) == src_height;
}
enum class D3d8CopyPath { UpdateSurface, RenderTargetData, StretchRect, LockCopy };
// The host calls that can do one copy, in the order to try them, by D3DPOOL (0 DEFAULT, 1 MANAGED, 2 SYSTEMMEM, 3 SCRATCH).
inline unsigned d3d8_copy_order(uint32_t src_pool, uint32_t dst_pool, bool whole, D3d8CopyPath (&order)[2]) {
    if (src_pool == 2u && dst_pool == 0u) { order[0] = D3d8CopyPath::UpdateSurface; order[1] = D3d8CopyPath::LockCopy; return 2u; }
    if (src_pool == 0u && dst_pool == 2u && whole) { order[0] = D3d8CopyPath::RenderTargetData; order[1] = D3d8CopyPath::LockCopy; return 2u; }
    if (src_pool == 0u && dst_pool == 0u) { order[0] = D3d8CopyPath::StretchRect; order[1] = D3d8CopyPath::LockCopy; return 2u; }
    order[0] = D3d8CopyPath::LockCopy;
    return 1u;
}
// Copies one rectangle between two locked surfaces. `edge` is the format's block edge (4 for the compressed formats, so
// the rectangle must sit on block boundaries) and `bytes` its block size. False for an unknown format or a misaligned block copy.
inline bool d3d8_copy_rows(uint8_t* dst, ptrdiff_t dst_pitch, const uint8_t* src, ptrdiff_t src_pitch, uint32_t edge, uint32_t bytes, const D3d8CopyOp& op) {
    if (!bytes || op.src.left < 0 || op.src.top < 0 || op.dst_x < 0 || op.dst_y < 0 || op.src.right <= op.src.left || op.src.bottom <= op.src.top) return false;
    const int64_t width = int64_t(op.src.right) - op.src.left, height = int64_t(op.src.bottom) - op.src.top;
    int64_t columns = width, rows = height;
    int64_t sx = op.src.left, sy = op.src.top, dx = op.dst_x, dy = op.dst_y;
    if (edge == 4u) {
        if ((sx | sy | dx | dy) & 3) return false;
        columns = (width + 3) / 4; rows = (height + 3) / 4;
        sx /= 4; sy /= 4; dx /= 4; dy /= 4;
    }
    for (int64_t row = 0; row < rows; ++row)
        std::memcpy(dst + (dy + row) * dst_pitch + dx * int64_t(bytes), src + (sy + row) * src_pitch + sx * int64_t(bytes), size_t(columns) * bytes);
    return true;
}

// ---- Render states ----
// D3DRS_ZBIAS (0..16, larger is closer) is D3DRS_DEPTHBIAS (a float, negative is closer) in D3D9.
inline uint32_t d3d8_zbias_to_depth_bias(uint32_t zbias) {
    const float bias = zbias ? -static_cast<float>(zbias) * 1e-5f : 0.0f;
    uint32_t bits = 0;
    std::memcpy(&bits, &bias, sizeof bits);
    return bits;
}
inline uint32_t d3d8_depth_bias_to_zbias(uint32_t bits) {
    float bias = 0.0f;
    std::memcpy(&bias, &bits, sizeof bias);
    const float zbias = -bias / 1e-5f;
    if (!(zbias > 0.0f)) return 0u;  // also NaN
    return zbias < 1e9f ? static_cast<uint32_t>(zbias + 0.5f) : 1000000000u;
}
// LINEPATTERN, ZVISIBLE, EDGEANTIALIAS and PATCHSEGMENTS have no D3D9 state: a set is ignored and a get answers the
// D3D8 default.
inline bool d3d8_render_state_removed(uint32_t state) { return state == 10u || state == 30u || state == 40u || state == 164u; }
// `set(state, value)` is the D3D9 SetRenderState; `software(on)` is SetSoftwareVertexProcessing, which D3D8 exposes
// as render state 153.
template<class Set, class Software> inline uint32_t d3d8_set_render_state(uint32_t state, uint32_t value, Set set, Software software) {
    if (d3d8_render_state_removed(state)) return 0u;
    if (state == 47u) return set(195u, d3d8_zbias_to_depth_bias(value));
    if (state == 153u) return software(value != 0u);
    return set(state, value);
}
// `get(state, value)` is the D3D9 GetRenderState; `software()` is GetSoftwareVertexProcessing.
template<class Get, class Software> inline uint32_t d3d8_get_render_state(uint32_t state, uint32_t& value, Get get, Software software) {
    if (d3d8_render_state_removed(state)) { value = state == 164u ? 0x3F800000u /* 1.0f */ : 0u; return 0u; }
    if (state == 153u) { value = software() ? 1u : 0u; return 0u; }
    if (state != 47u) return get(state, value);
    const uint32_t hr = get(195u, value);
    value = d3d8_depth_bias_to_zbias(value);
    return hr;
}

// ---- Vtable stack-dword counts (this included), by slot, in d3d8.h order ----
inline constexpr unsigned kD3d8Arities[] = {3,1,1,2,1,4,2,4,3,6,7,6,6,4,2,7};
inline constexpr unsigned kD3d8DeviceArities[] = {
    3,1,1,1,1,2,2,2,2,2,  4,4,2,3,2,5,4,2,3,2,  8,9,7,6,6,7,6,5,6,3,  2,3,2,2,1,1,7,3,3,3,  2,2,2,2,3,3,3,3,3,3,
    3,3,1,2,2,2,2,3,2,2,  3,3,4,4,2,4,3,3,2,2,  4,6,5,9,6,5,2,2,2,4,  4,4,4,4,4,3,3,3,2,2,  2,4,4,4,4,4,2};
inline constexpr unsigned kD3d8SurfaceArities[] = {3,1,1,2,5,4,2,3,2,4,1};
// The resource base (GetDevice .. GetType) is slots 3..10 of every IDirect3DResource8.
inline constexpr unsigned kD3d8TextureArities[] = {3,1,1,2,5,4,2,2,1,1,1,  2,1,1,3,3,5,2,2};
inline constexpr unsigned kD3d8CubeTextureArities[] = {3,1,1,2,5,4,2,2,1,1,1,  2,1,1,3,4,6,3,3};
inline constexpr unsigned kD3d8VolumeTextureArities[] = {3,1,1,2,5,4,2,2,1,1,1,  2,1,1,3,3,5,2,2};
inline constexpr unsigned kD3d8VolumeArities[] = {3,1,1,2,5,4,2,3,2,4,1};
inline constexpr unsigned kD3d8VertexBufferArities[] = {3,1,1,2,5,4,2,2,1,1,1,  5,1,2};
inline constexpr unsigned kD3d8IndexBufferArities[] = {3,1,1,2,5,4,2,2,1,1,1,  5,1,2};
inline constexpr unsigned kD3d8SwapChainArities[] = {3,1,1,5,4};
static_assert(sizeof kD3d8Arities / sizeof *kD3d8Arities == 16, "IDirect3D8 slots");
static_assert(sizeof kD3d8DeviceArities / sizeof *kD3d8DeviceArities == 97, "IDirect3DDevice8 slots");
static_assert(sizeof kD3d8SurfaceArities / sizeof *kD3d8SurfaceArities == 11, "IDirect3DSurface8 slots");
static_assert(sizeof kD3d8TextureArities / sizeof *kD3d8TextureArities == 19 && sizeof kD3d8CubeTextureArities / sizeof *kD3d8CubeTextureArities == 19 &&
              sizeof kD3d8VolumeTextureArities / sizeof *kD3d8VolumeTextureArities == 19, "IDirect3D*Texture8 slots");
static_assert(sizeof kD3d8VolumeArities / sizeof *kD3d8VolumeArities == 11, "IDirect3DVolume8 slots");
static_assert(sizeof kD3d8VertexBufferArities / sizeof *kD3d8VertexBufferArities == 14 && sizeof kD3d8IndexBufferArities / sizeof *kD3d8IndexBufferArities == 14, "IDirect3D*Buffer8 slots");
static_assert(sizeof kD3d8SwapChainArities / sizeof *kD3d8SwapChainArities == 5, "IDirect3DSwapChain8 slots");
}  // namespace x86

#if defined(_WIN32)
#include "x86_win32.h"
#include "x86_d3d9.h"
namespace x86 {
static_assert(sizeof(D3DCAPS9) == sizeof(D3dCaps9) && sizeof(D3DSURFACE_DESC) == sizeof(D3dSurfaceDesc9) &&
              sizeof(D3DDISPLAYMODE) == sizeof(D3d8DisplayMode), "host D3D9 layouts");
static_assert(sizeof(D3DVOLUME_DESC) == sizeof(D3dVolumeDesc9) && sizeof(D3DBOX) == sizeof(D3dBox) &&
              sizeof(D3DVERTEXBUFFER_DESC) == sizeof(D3dVertexBufferDesc) && sizeof(D3DINDEXBUFFER_DESC) == sizeof(D3dIndexBufferDesc) &&
              sizeof(D3DCLIPSTATUS9) == sizeof(D3dClipStatus8) && sizeof(RECT) == sizeof(D3d8Rect) && sizeof(POINT) == sizeof(D3d8Point),
              "host D3D9 resource layouts");

inline constexpr GUID D3D8_IID_DEVICE = {0x7385E5DF, 0x8FE8, 0x41D5, {0x86, 0xB6, 0xD7, 0xB4, 0x85, 0x47, 0xB6, 0xCF}};
inline constexpr GUID D3D8_IID_RESOURCE = {0x1B36BB7B, 0x09B7, 0x410A, {0xB4, 0x45, 0x7D, 0x14, 0x30, 0xD7, 0xB3, 0x3F}};
inline constexpr GUID D3D8_IID_BASETEXTURE = {0xB4211CFA, 0x51B9, 0x4A9F, {0xAB, 0x78, 0xDB, 0x99, 0xB2, 0xBB, 0x67, 0x8E}};
inline constexpr GUID D3D8_IID_TEXTURE = {0xE4CDD575, 0x2866, 0x4F01, {0xB1, 0x2E, 0x7E, 0xEC, 0xE1, 0xEC, 0x93, 0x58}};
inline constexpr GUID D3D8_IID_CUBETEXTURE = {0x3EE5B968, 0x2ACA, 0x4C34, {0x8B, 0xB5, 0x7E, 0x0C, 0x3D, 0x19, 0xB7, 0x50}};
inline constexpr GUID D3D8_IID_VOLUMETEXTURE = {0x4B8AAAFA, 0x140F, 0x42BA, {0x91, 0x31, 0x59, 0x7E, 0xAF, 0xAA, 0x2E, 0xAD}};

// The per-device D3D8 state (BaseVertexIndex, state block tokens) lives in ComSpace::host_state, keyed by the host device.
using D3d8State = D3d8DeviceState<IDirect3DStateBlock9*, IDirect3DVertexDeclaration9, IDirect3DVertexShader9, IDirect3DPixelShader9>;
static_assert(sizeof(D3DVERTEXELEMENT9) == sizeof(D3dVertexElement9) && offsetof(D3DVERTEXELEMENT9, Type) == offsetof(D3dVertexElement9, type) &&
              offsetof(D3DVERTEXELEMENT9, Usage) == offsetof(D3dVertexElement9, usage), "host D3DVERTEXELEMENT9");
static_assert(uint32_t(D3DERR_INVALIDCALL) == kD3d8ErrInvalidCall && uint32_t(D3DERR_MOREDATA) == kD3d8ErrMoreData, "host D3DERR codes");
// The host device as the shader operations above call it.
struct D3d8Host {
    IDirect3DDevice9* device;
    int32_t create_vertex_declaration(const D3dVertexElement9* elements, IDirect3DVertexDeclaration9*& out) {
        out = nullptr;
        return int32_t(device->CreateVertexDeclaration(reinterpret_cast<const D3DVERTEXELEMENT9*>(elements), &out));
    }
    int32_t create_vertex_shader(const uint32_t* tokens, IDirect3DVertexShader9*& out) { out = nullptr; return int32_t(device->CreateVertexShader(reinterpret_cast<const DWORD*>(tokens), &out)); }
    int32_t create_pixel_shader(const uint32_t* tokens, IDirect3DPixelShader9*& out) { out = nullptr; return int32_t(device->CreatePixelShader(reinterpret_cast<const DWORD*>(tokens), &out)); }
    int32_t set_vertex_declaration(IDirect3DVertexDeclaration9* decl) { return int32_t(device->SetVertexDeclaration(decl)); }
    int32_t set_vertex_shader(IDirect3DVertexShader9* shader) { return int32_t(device->SetVertexShader(shader)); }
    int32_t set_pixel_shader(IDirect3DPixelShader9* shader) { return int32_t(device->SetPixelShader(shader)); }
    int32_t set_fvf(uint32_t fvf) { return int32_t(device->SetFVF(fvf)); }
    int32_t set_vertex_constants(uint32_t reg, const float* data, uint32_t count) { return int32_t(device->SetVertexShaderConstantF(reg, data, count)); }
    int32_t get_vertex_declaration(IDirect3DVertexDeclaration9*& out) { out = nullptr; return int32_t(device->GetVertexDeclaration(&out)); }
    int32_t get_vertex_shader(IDirect3DVertexShader9*& out) { out = nullptr; return int32_t(device->GetVertexShader(&out)); }
    int32_t get_pixel_shader(IDirect3DPixelShader9*& out) { out = nullptr; return int32_t(device->GetPixelShader(&out)); }
    int32_t get_fvf(uint32_t& out) { DWORD fvf = 0; const HRESULT hr = device->GetFVF(&fvf); out = fvf; return int32_t(hr); }
};
inline D3d8State& d3d8_state(ComSpace& space, IDirect3DDevice9* device) {
    auto& entry = space.host_state[device];
    if (!entry) {
        auto state = std::make_shared<D3d8State>();
        state->release = [](IDirect3DStateBlock9*& block) { if (block) { block->Release(); block = nullptr; } };
        entry = state;
    }
    return *static_cast<D3d8State*>(entry.get());
}

// Creates (or finds) the device proxy and consumes the caller's COM reference. The device's D3D8 state goes with its
// last proxy (state blocks first, while the device is alive), unless the focus reference still keeps the host device
// for a later GetDevice.
inline uint32_t d3d8_device_proxy(ComSpace& space, Cpu& c, IDirect3DDevice9* object) {
    auto release = [&space, object]() {
        const auto focus = space.d3d9_focus_windows.find(object);
        if (focus == space.d3d9_focus_windows.end() || !focus->second.host_release) {
            const auto state = space.host_state.find(object);
            if (state != space.host_state.end()) {
                const std::shared_ptr<void> doomed = std::move(state->second);
                space.host_state.erase(state);
            }
        }
        object->Release();
    };
    const uint32_t guest = space.create(c, "IDirect3DDevice8", object, [object]() { object->AddRef(); }, release);
    object->Release();
    return guest;
}
// As d3d9_wrap_device: a device proxy recreated by GetDevice gets its focus window back.
inline uint32_t d3d8_wrap_device(ComSpace& space, Cpu& c, IDirect3DDevice9* object) {
    if (!object) return 0;
    const bool live = space.has_proxy_for(object);
    const uint32_t guest = d3d8_device_proxy(space, c, object);
    auto focus = space.d3d9_focus_windows.find(object);
    if (focus != space.d3d9_focus_windows.end()) {
        space.by_guest(guest).d3d9_focus_window = focus->second.focus_window;
        if (!live && focus->second.host_release) {
            focus->second.host_release();
            focus->second.host_release = {};
        }
    }
    return guest;
}
inline D3DPRESENT_PARAMETERS d3d8_host_present_parameters(Host& h, Cpu& c, uint32_t guest) {
    const D3dPresentParameters9 p = d3d8_present_parameters(d3d9_read_struct<D3dPresentParameters8>(c, guest));
    D3DPRESENT_PARAMETERS out{};
    out.BackBufferWidth = p.back_buffer_width; out.BackBufferHeight = p.back_buffer_height;
    out.BackBufferFormat = D3DFORMAT(p.back_buffer_format); out.BackBufferCount = p.back_buffer_count;
    out.MultiSampleType = D3DMULTISAMPLE_TYPE(p.multisample_type); out.MultiSampleQuality = p.multisample_quality;
    out.SwapEffect = D3DSWAPEFFECT(p.swap_effect);
    out.hDeviceWindow = reinterpret_cast<HWND>(h.d3d9_window ? h.d3d9_window(p.device_window) : 0);
    out.Windowed = BOOL(p.windowed); out.EnableAutoDepthStencil = BOOL(p.enable_auto_depth_stencil);
    out.AutoDepthStencilFormat = D3DFORMAT(p.auto_depth_stencil_format); out.Flags = p.flags;
    out.FullScreen_RefreshRateInHz = p.fullscreen_refresh_rate; out.PresentationInterval = p.presentation_interval;
    return out;
}
// Only the back buffer fields are outputs; the rest of the guest struct stays as the guest wrote it.
inline void d3d8_write_back_buffer(Cpu& c, uint32_t guest, const D3DPRESENT_PARAMETERS& p) {
    c.mem.w32(guest, p.BackBufferWidth); c.mem.w32(guest + 4, p.BackBufferHeight);
    c.mem.w32(guest + 8, uint32_t(p.BackBufferFormat)); c.mem.w32(guest + 12, p.BackBufferCount);
}

// Resolves a guest pointer to the host object behind a proxy of the named interface. Null stays null; a proxy of
// another interface is false, which callers answer with D3DERR_INVALIDCALL.
template<class T> inline bool d3d8_resolve(ComSpace& space, uint32_t guest, const char* iface, T*& out) {
    out = nullptr;
    if (!guest) return true;
    Proxy& p = space.by_guest(guest);
    if (std::strcmp(p.iface, iface) != 0) return false;
    out = static_cast<T*>(p.host);
    return true;
}
// Any of the three texture interfaces, as the host base texture.
inline bool d3d8_resolve_texture(ComSpace& space, uint32_t guest, IDirect3DBaseTexture9*& out) {
    out = nullptr;
    if (!guest) return true;
    Proxy& p = space.by_guest(guest);
    if (!std::strcmp(p.iface, "IDirect3DTexture8")) out = static_cast<IDirect3DTexture9*>(p.host);
    else if (!std::strcmp(p.iface, "IDirect3DCubeTexture8")) out = static_cast<IDirect3DCubeTexture9*>(p.host);
    else if (!std::strcmp(p.iface, "IDirect3DVolumeTexture8")) out = static_cast<IDirect3DVolumeTexture9*>(p.host);
    else return false;
    return true;
}
// Wraps a host base texture as the D3D8 interface of its type and consumes the reference; 0 for an unknown type.
inline uint32_t d3d8_wrap_texture(ComSpace& space, Cpu& c, IDirect3DBaseTexture9* texture) {
    if (!texture) return 0;
    switch (texture->GetType()) {
    case D3DRTYPE_TEXTURE: return d3d9_wrap(space, c, "IDirect3DTexture8", static_cast<IDirect3DTexture9*>(texture));
    case D3DRTYPE_CUBETEXTURE: return d3d9_wrap(space, c, "IDirect3DCubeTexture8", static_cast<IDirect3DCubeTexture9*>(texture));
    case D3DRTYPE_VOLUMETEXTURE: return d3d9_wrap(space, c, "IDirect3DVolumeTexture8", static_cast<IDirect3DVolumeTexture9*>(texture));
    default: texture->Release(); return 0;
    }
}
inline bool d3d8_iid_is(const GUID& iid, std::initializer_list<const GUID*> accepted) {
    for (const GUID* g : accepted) if (IsEqualGUID(iid, *g)) return true;
    return false;
}

// Copies a locked box back to the host (unless it was locked read only), unlocks and forgets it.
template<class Unlock> inline uint32_t d3d8_unlock(Host& h, Cpu& c, uint32_t guest, uint32_t key, Unlock unlock) {
    const auto it = h.d3d9_locks.find({guest, key});
    if (it != h.d3d9_locks.end() && std::get<0>(it->second) && std::get<1>(it->second)) {
        const auto bytes = c.mem.read_bytes(std::get<2>(it->second), std::get<1>(it->second));
        std::memcpy(std::get<0>(it->second), bytes.data(), bytes.size());
    }
    const HRESULT hr = unlock();
    h.d3d9_locks.erase({guest, key});
    return uint32_t(hr);
}
// Locks a volume (or a box of one) and gives the guest a copy in the lock arena, as the D3D9 surface lock does.
// The guest's D3DLOCKED_BOX holds a 32-bit pointer, so it is written field by field rather than copied from the host's.
template<class Lock, class Unlock> inline uint32_t d3d8_lock_box(Host& h, Cpu& c, uint32_t guest, uint32_t key, const D3DVOLUME_DESC& desc,
                                                                uint32_t out_addr, uint32_t box_addr, uint32_t flags, Lock lock, Unlock unlock) {
    D3DBOX box{};
    const D3DBOX* region = nullptr;
    uint32_t width = desc.Width, height = desc.Height, depth = desc.Depth;
    if (box_addr) {
        const D3dBox in = d3d9_read_struct<D3dBox>(c, box_addr);
        if (in.left >= in.right || in.top >= in.bottom || in.front >= in.back) return uint32_t(D3DERR_INVALIDCALL);
        std::memcpy(&box, &in, sizeof box);
        region = &box;
        width = in.right - in.left; height = in.bottom - in.top; depth = in.back - in.front;
    }
    D3DLOCKED_BOX x{};
    const HRESULT hr = lock(x, region, flags);
    if (FAILED(hr)) return uint32_t(hr);
    uint32_t edge = 1, bytes = 0;
    d3d9_format_block(desc.Format, edge, bytes);
    const uint64_t total = d3d8_box_lock_bytes(edge, bytes, width, height, depth, x.RowPitch, x.SlicePitch);
    if (!x.pBits || !total || total > D3D9_GUEST_SIZE) { unlock(); return uint32_t(D3DERR_INVALIDCALL); }
    const uint32_t size = uint32_t(total), at = d3d9_guest_buffer(h, c, size);
    c.mem.write_bytes(at, x.pBits, size);
    const bool read_only = (flags & D3DLOCK_READONLY) != 0;
    h.d3d9_locks[{guest, key}] = {read_only ? nullptr : x.pBits, read_only ? 0u : size, at};
    const D3dLockedBox guest_box{int32_t(x.RowPitch), int32_t(x.SlicePitch), at};
    c.mem.write_bytes(out_addr, &guest_box, sizeof guest_box);
    return uint32_t(hr);
}

// One CopyRects path over the planned copies; D3DERR_INVALIDCALL when the host cannot do it that way.
inline HRESULT d3d8_copy_path(IDirect3DDevice9* dev, D3d8CopyPath path, IDirect3DSurface9* src, IDirect3DSurface9* dst,
                              const D3DSURFACE_DESC& src_desc, const std::vector<D3d8CopyOp>& ops) {
    switch (path) {
    case D3d8CopyPath::UpdateSurface:
        for (const D3d8CopyOp& op : ops) {
            const RECT rect{op.src.left, op.src.top, op.src.right, op.src.bottom};
            const POINT to{op.dst_x, op.dst_y};
            const HRESULT hr = dev->UpdateSurface(src, &rect, dst, &to);
            if (FAILED(hr)) return hr;
        }
        return S_OK;
    case D3d8CopyPath::RenderTargetData:
        return dev->GetRenderTargetData(src, dst);
    case D3d8CopyPath::StretchRect:
        for (const D3d8CopyOp& op : ops) {
            const RECT rect{op.src.left, op.src.top, op.src.right, op.src.bottom};
            const RECT to{op.dst_x, op.dst_y, op.dst_x + (op.src.right - op.src.left), op.dst_y + (op.src.bottom - op.src.top)};
            const HRESULT hr = dev->StretchRect(src, &rect, dst, &to, D3DTEXF_NONE);
            if (FAILED(hr)) return hr;
        }
        return S_OK;
    case D3d8CopyPath::LockCopy: {
        D3DLOCKED_RECT from{}, into{};
        HRESULT hr = src->LockRect(&from, nullptr, D3DLOCK_READONLY);
        if (FAILED(hr)) return hr;
        hr = dst->LockRect(&into, nullptr, 0);
        if (FAILED(hr)) { src->UnlockRect(); return hr; }
        uint32_t edge = 1, bytes = 0;
        d3d9_format_block(src_desc.Format, edge, bytes);
        bool ok = from.pBits && into.pBits;
        for (const D3d8CopyOp& op : ops)
            if (ok) ok = d3d8_copy_rows(static_cast<uint8_t*>(into.pBits), into.Pitch, static_cast<const uint8_t*>(from.pBits), from.Pitch, edge, bytes, op);
        dst->UnlockRect();
        src->UnlockRect();
        return ok ? S_OK : D3DERR_INVALIDCALL;
    }
    }
    return D3DERR_INVALIDCALL;
}
// IDirect3DDevice8::CopyRects over the D3D9 copy calls that suit the two pools, then a locked copy as the fallback.
inline uint32_t d3d8_copy_rects(Cpu& c, IDirect3DDevice9* dev, IDirect3DSurface9* src, uint32_t rects_addr, uint32_t count,
                                IDirect3DSurface9* dst, uint32_t points_addr) {
    constexpr uint32_t invalid = uint32_t(D3DERR_INVALIDCALL);
    if (!src || !dst || src == dst || count > (1u << 20)) return invalid;
    D3DSURFACE_DESC sd{}, dd{};
    if (FAILED(src->GetDesc(&sd)) || FAILED(dst->GetDesc(&dd))) return invalid;
    if (sd.Format != dd.Format || (sd.Usage & D3DUSAGE_DEPTHSTENCIL) || (dd.Usage & D3DUSAGE_DEPTHSTENCIL)) return invalid;
    if (!count && (rects_addr || points_addr)) return 0;  // an empty list copies nothing
    std::vector<D3d8Rect> rects;
    std::vector<D3d8Point> points;
    if (count && rects_addr) {
        const auto raw = c.mem.read_bytes(rects_addr, count * uint32_t(sizeof(D3d8Rect)));
        rects.resize(count);
        std::memcpy(rects.data(), raw.data(), raw.size());
    }
    if (count && points_addr) {
        const auto raw = c.mem.read_bytes(points_addr, count * uint32_t(sizeof(D3d8Point)));
        points.resize(count);
        std::memcpy(points.data(), raw.data(), raw.size());
    }
    std::vector<D3d8CopyOp> ops;
    // A non-zero count without rectangles is invalid, as is any rectangle or point outside its surface.
    if (!d3d8_copy_plan(sd.Width, sd.Height, dd.Width, dd.Height, count, rects_addr ? rects.data() : nullptr,
                        points_addr ? points.data() : nullptr, ops)) return invalid;
    if (ops.empty()) return 0;
    const bool whole = ops.size() == 1 && d3d8_copy_is_whole(ops[0], sd.Width, sd.Height, dd.Width, dd.Height);
    D3d8CopyPath order[2]{};
    const unsigned paths = d3d8_copy_order(sd.Pool, dd.Pool, whole, order);
    HRESULT hr = D3DERR_INVALIDCALL;
    for (unsigned i = 0; i < paths; ++i) {
        hr = d3d8_copy_path(dev, order[i], src, dst, sd, ops);
        if (SUCCEEDED(hr)) break;
    }
    return uint32_t(hr);
}

// Needs register_d3d9_com first: slots whose D3D9 signature and structures are identical reuse its marshallers.
inline void register_d3d8_com(ComSpace& s, Host& h) {
    s.interface_("IDirect3D8", 16);
    s.interface_("IDirect3DDevice8", 97);
    s.interface_("IDirect3DSurface8", 11);
    s.interface_("IDirect3DTexture8", 19);
    s.interface_("IDirect3DCubeTexture8", 19);
    s.interface_("IDirect3DVolumeTexture8", 19);
    s.interface_("IDirect3DVolume8", 11);
    s.interface_("IDirect3DVertexBuffer8", 14);
    s.interface_("IDirect3DIndexBuffer8", 14);
    s.interface_("IDirect3DSwapChain8", 5);
    auto arity = [](const char* iface, unsigned slot) -> unsigned {
        struct Table { const char* name; const unsigned* argc; };
        static const Table tables[] = {
            {"IDirect3D8", kD3d8Arities}, {"IDirect3DDevice8", kD3d8DeviceArities}, {"IDirect3DSurface8", kD3d8SurfaceArities},
            {"IDirect3DTexture8", kD3d8TextureArities}, {"IDirect3DCubeTexture8", kD3d8CubeTextureArities},
            {"IDirect3DVolumeTexture8", kD3d8VolumeTextureArities}, {"IDirect3DVolume8", kD3d8VolumeArities},
            {"IDirect3DVertexBuffer8", kD3d8VertexBufferArities}, {"IDirect3DIndexBuffer8", kD3d8IndexBufferArities},
            {"IDirect3DSwapChain8", kD3d8SwapChainArities}};
        for (const Table& t : tables) if (!std::strcmp(iface, t.name)) return t.argc[slot];
        throw std::logic_error("unknown D3D8 interface");
    };
    auto method = [&](const char* iface, unsigned slot, Marshaller fn) {
        if (s.ifaces.at(iface).methods.count(slot)) throw std::logic_error("duplicate D3D8 COM slot registration");
        s.method(iface, slot, arity(iface, slot), std::move(fn));
    };
    auto from9 = [&](const char* iface, unsigned slot, const char* iface9, unsigned slot9) {
        method(iface, slot, s.ifaces.at(iface9).methods.at(slot9).fn);
    };
    auto d3d = [](Proxy& p) { return static_cast<IDirect3D9*>(p.host); };
    auto dev = [](Proxy& p) { return static_cast<IDirect3DDevice9*>(p.host); };
    constexpr uint32_t invalid = uint32_t(D3DERR_INVALIDCALL);

    // IDirect3D8: GetAdapterCount, CheckDeviceType, CheckDeviceFormat, CheckDepthStencilMatch,
    // GetAdapterMonitor.
    for (const auto& [slot, slot9] : {std::pair{4u, 4u}, {9u, 9u}, {10u, 10u}, {12u, 12u}, {14u, 15u}})
        from9("IDirect3D8", slot, "IDirect3D9", slot9);
    method("IDirect3D8", 8, [d3d](Proxy& p, Cpu& c) -> uint32_t {
        if (!c.arg(2)) return invalid;
        D3DDISPLAYMODE m{};
        const HRESULT hr = d3d(p)->GetAdapterDisplayMode(c.arg(1), &m);
        if (SUCCEEDED(hr)) c.mem.write_bytes(c.arg(2), &m, sizeof m);
        return uint32_t(hr);
    });
    method("IDirect3D8", 5, [d3d](Proxy& p, Cpu& c) -> uint32_t {
        if (!c.arg(3)) return invalid;
        D3DADAPTER_IDENTIFIER9 x{};
        const HRESULT hr = d3d(p)->GetAdapterIdentifier(c.arg(1), d3d8_identifier_flags(c.arg(2)), &x);
        if (SUCCEEDED(hr)) {
            D3d9AdapterIdentifier32 in{};
            std::memcpy(&in, &x, sizeof in);
            const D3d8AdapterIdentifier out = d3d8_adapter_identifier(in);
            c.mem.write_bytes(c.arg(3), &out, sizeof out);
        }
        return uint32_t(hr);
    });
    method("IDirect3D8", 6, [d3d](Proxy& p, Cpu& c) -> uint32_t {
        return d3d8_mode_count([&](uint32_t format) { return d3d(p)->GetAdapterModeCount(c.arg(1), D3DFORMAT(format)); });
    });
    method("IDirect3D8", 7, [d3d](Proxy& p, Cpu& c) -> uint32_t {
        uint32_t format = 0, index = 0;
        auto count = [&](uint32_t f) { return d3d(p)->GetAdapterModeCount(c.arg(1), D3DFORMAT(f)); };
        if (!c.arg(3) || !d3d8_mode_at(count, c.arg(2), format, index)) return invalid;
        D3DDISPLAYMODE m{};
        const HRESULT hr = d3d(p)->EnumAdapterModes(c.arg(1), D3DFORMAT(format), index, &m);
        if (SUCCEEDED(hr)) c.mem.write_bytes(c.arg(3), &m, sizeof m);
        return uint32_t(hr);
    });
    method("IDirect3D8", 11, [d3d](Proxy& p, Cpu& c) -> uint32_t {
        return uint32_t(d3d(p)->CheckDeviceMultiSampleType(c.arg(1), D3DDEVTYPE(c.arg(2)), D3DFORMAT(c.arg(3)), BOOL(c.arg(4)), D3DMULTISAMPLE_TYPE(c.arg(5)), nullptr));
    });
    method("IDirect3D8", 13, [d3d](Proxy& p, Cpu& c) -> uint32_t {
        if (!c.arg(3)) return invalid;
        D3DCAPS9 x{};
        const HRESULT hr = d3d(p)->GetDeviceCaps(c.arg(1), D3DDEVTYPE(c.arg(2)), &x);
        if (SUCCEEDED(hr)) {
            D3dCaps9 in{};
            std::memcpy(&in, &x, sizeof in);
            const D3dCaps8 out = d3d8_caps(in);
            c.mem.write_bytes(c.arg(3), &out, sizeof out);
        }
        return uint32_t(hr);
    });
    method("IDirect3D8", 15, [d3d, &s, &h](Proxy& p, Cpu& c) -> uint32_t {
        if (!c.arg(6)) return invalid;
        c.mem.w32(c.arg(6), 0);
        if (!c.arg(5)) return invalid;
        D3DPRESENT_PARAMETERS pp = d3d8_host_present_parameters(h, c, c.arg(5));
        IDirect3DDevice9* object = nullptr;
        HWND focus = reinterpret_cast<HWND>(h.d3d9_window ? h.d3d9_window(c.arg(3)) : 0);
        const HRESULT hr = d3d(p)->CreateDevice(c.arg(1), D3DDEVTYPE(c.arg(2)), focus, c.arg(4), &pp, &object);
        d3d8_write_back_buffer(c, c.arg(5), pp);
        if (SUCCEEDED(hr) && object) {
            object->AddRef();
            s.d3d9_focus_windows[object] = {c.arg(3), [object]() { object->Release(); }};
            const uint32_t guest = d3d8_device_proxy(s, c, object);
            s.by_guest(guest).d3d9_focus_window = c.arg(3);
            c.mem.w32(c.arg(6), guest);
        }
        return uint32_t(hr);
    });

    // IDirect3DDevice8 {slot, IDirect3DDevice9 slot}: TestCooperativeLevel, GetAvailableTextureMem,
    // ResourceManagerDiscardBytes (the byte count is unused), GetCreationParameters, Present, BeginScene, EndScene,
    // Clear, the transform, viewport, material, light and clip plane calls.
    for (const auto& [slot, slot9] : {std::pair{3u, 3u}, {4u, 4u}, {5u, 5u}, {9u, 9u}, {15u, 17u}, {34u, 41u}, {35u, 42u},
             {36u, 43u}, {37u, 44u}, {38u, 45u}, {39u, 46u}, {40u, 47u}, {41u, 48u}, {42u, 49u}, {43u, 50u}, {44u, 51u},
             {45u, 52u}, {46u, 53u}, {47u, 54u}, {48u, 55u}, {49u, 56u}})
        from9("IDirect3DDevice8", slot, "IDirect3DDevice9", slot9);
    method("IDirect3DDevice8", 6, [dev, &s](Proxy& p, Cpu& c) -> uint32_t {
        if (!c.arg(1)) return invalid;
        IDirect3D9* x = nullptr;
        const HRESULT hr = dev(p)->GetDirect3D(&x);
        c.mem.w32(c.arg(1), SUCCEEDED(hr) ? d3d9_wrap(s, c, "IDirect3D8", x) : 0);
        return uint32_t(hr);
    });
    method("IDirect3DDevice8", 7, [dev](Proxy& p, Cpu& c) -> uint32_t {
        if (!c.arg(1)) return invalid;
        D3DCAPS9 x{};
        const HRESULT hr = dev(p)->GetDeviceCaps(&x);
        if (SUCCEEDED(hr)) {
            D3dCaps9 in{};
            std::memcpy(&in, &x, sizeof in);
            const D3dCaps8 out = d3d8_caps(in);
            c.mem.write_bytes(c.arg(1), &out, sizeof out);
        }
        return uint32_t(hr);
    });
    method("IDirect3DDevice8", 8, [dev](Proxy& p, Cpu& c) -> uint32_t {
        if (!c.arg(1)) return invalid;
        D3DDISPLAYMODE m{};
        const HRESULT hr = dev(p)->GetDisplayMode(0, &m);
        if (SUCCEEDED(hr)) c.mem.write_bytes(c.arg(1), &m, sizeof m);
        return uint32_t(hr);
    });
    method("IDirect3DDevice8", 14, [dev, &h, &s](Proxy& p, Cpu& c) -> uint32_t {
        if (!c.arg(1)) return invalid;
        D3DPRESENT_PARAMETERS pp = d3d8_host_present_parameters(h, c, c.arg(1));
        const HRESULT hr = dev(p)->Reset(&pp);
        if (SUCCEEDED(hr)) d3d8_state(s, dev(p)).reset();  // the index buffer, and so its base, and any recording are gone
        d3d8_write_back_buffer(c, c.arg(1), pp);
        return uint32_t(hr);
    });
    method("IDirect3DDevice8", 16, [dev, &s](Proxy& p, Cpu& c) -> uint32_t {
        if (!c.arg(3)) return invalid;
        IDirect3DSurface9* x = nullptr;
        const HRESULT hr = dev(p)->GetBackBuffer(0, c.arg(1), D3DBACKBUFFER_TYPE(c.arg(2)), &x);
        c.mem.w32(c.arg(3), SUCCEEDED(hr) ? d3d9_wrap(s, c, "IDirect3DSurface8", x) : 0);
        return uint32_t(hr);
    });
    method("IDirect3DDevice8", 17, [dev](Proxy& p, Cpu& c) -> uint32_t {
        if (!c.arg(1)) return invalid;
        D3DRASTER_STATUS x{};
        const HRESULT hr = dev(p)->GetRasterStatus(0, &x);
        if (SUCCEEDED(hr)) c.mem.write_bytes(c.arg(1), &x, sizeof x);
        return uint32_t(hr);
    });
    method("IDirect3DDevice8", 18, [dev](Proxy& p, Cpu& c) -> uint32_t {
        if (!c.arg(2)) return 0;
        const D3DGAMMARAMP ramp = d3d9_read_struct<D3DGAMMARAMP>(c, c.arg(2));
        dev(p)->SetGammaRamp(0, c.arg(1), &ramp);
        return 0;
    });
    method("IDirect3DDevice8", 19, [dev](Proxy& p, Cpu& c) -> uint32_t {
        if (!c.arg(1)) return 0;
        D3DGAMMARAMP ramp{};
        dev(p)->GetGammaRamp(0, &ramp);
        c.mem.write_bytes(c.arg(1), &ramp, sizeof ramp);
        return 0;
    });
    method("IDirect3DDevice8", 50, [dev](Proxy& p, Cpu& c) -> uint32_t {
        return d3d8_set_render_state(c.arg(1), c.arg(2),
            [&](uint32_t state, uint32_t value) { return uint32_t(dev(p)->SetRenderState(D3DRENDERSTATETYPE(state), value)); },
            [&](bool on) { return uint32_t(dev(p)->SetSoftwareVertexProcessing(on)); });
    });
    method("IDirect3DDevice8", 51, [dev](Proxy& p, Cpu& c) -> uint32_t {
        if (!c.arg(2)) return invalid;
        uint32_t value = 0;
        const uint32_t hr = d3d8_get_render_state(c.arg(1), value,
            [&](uint32_t state, uint32_t& out) {
                DWORD x = 0;
                const HRESULT result = dev(p)->GetRenderState(D3DRENDERSTATETYPE(state), &x);
                out = x;
                return uint32_t(result);
            },
            [&] { return dev(p)->GetSoftwareVertexProcessing() != FALSE; });
        if (SUCCEEDED(HRESULT(hr))) c.mem.w32(c.arg(2), value);
        return hr;
    });

    method("IDirect3DSurface8", 8, [](Proxy& p, Cpu& c) -> uint32_t {
        if (!c.arg(1)) return invalid;
        D3DSURFACE_DESC x{};
        const HRESULT hr = static_cast<IDirect3DSurface9*>(p.host)->GetDesc(&x);
        if (SUCCEEDED(hr)) {
            D3dSurfaceDesc9 in{};
            std::memcpy(&in, &x, sizeof in);
            const D3dSurfaceDesc8 out = d3d8_surface_desc(in);
            c.mem.write_bytes(c.arg(1), &out, sizeof out);
        }
        return uint32_t(hr);
    });
    from9("IDirect3DSurface8", 9, "IDirect3DSurface9", 13);   // LockRect
    from9("IDirect3DSurface8", 10, "IDirect3DSurface9", 14);  // UnlockRect


    // ---- Phase 8B ----
    auto st = [&s, dev](Proxy& p) -> D3d8State& { return d3d8_state(s, dev(p)); };
    // Writes the wrapped object (or null) to the guest's out pointer and passes the host result through.
    auto publish = [&s](Cpu& c, uint32_t out, HRESULT hr, const char* iface, IUnknown* object) -> uint32_t {
        c.mem.w32(out, SUCCEEDED(hr) ? d3d9_wrap(s, c, iface, object) : 0);
        return uint32_t(hr);
    };
    // Registers a creation call: the out pointer is argument `out_arg`; `make` calls the host and returns its object.
    auto create = [&](unsigned slot, unsigned out_arg, const char* iface, auto make) {
        method("IDirect3DDevice8", slot, [=](Proxy& p, Cpu& c) -> uint32_t {
            if (!c.arg(out_arg)) return invalid;
            c.mem.w32(c.arg(out_arg), 0);
            IUnknown* object = nullptr;
            const HRESULT hr = make(dev(p), c, object);
            return publish(c, c.arg(out_arg), hr, iface, object);
        });
    };

    // GetDevice, SetPrivateData, GetPrivateData and FreePrivateData: slots 3 to 6 of every resource, and of the volume.
    auto common8 = [&](const char* iface, auto* tag) {
        using T = std::remove_pointer_t<decltype(tag)>;
        method(iface, 3, [&s](Proxy& p, Cpu& c) -> uint32_t {
            if (!c.arg(1)) return invalid;
            IDirect3DDevice9* x = nullptr;
            const HRESULT hr = static_cast<T*>(p.host)->GetDevice(&x);
            c.mem.w32(c.arg(1), SUCCEEDED(hr) ? d3d8_wrap_device(s, c, x) : 0);
            return uint32_t(hr);
        });
        method(iface, 4, [](Proxy& p, Cpu& c) -> uint32_t {
            const uint32_t size = c.arg(3);
            if (!c.arg(1) || (size && !c.arg(2))) return invalid;
            const GUID key = d3d9_read_struct<GUID>(c, c.arg(1));
            const auto bytes = size ? c.mem.read_bytes(c.arg(2), size) : std::vector<uint8_t>{};
            return uint32_t(static_cast<T*>(p.host)->SetPrivateData(key, size ? bytes.data() : nullptr, size, c.arg(4)));
        });
        method(iface, 5, [](Proxy& p, Cpu& c) -> uint32_t {
            if (!c.arg(1) || !c.arg(3)) return invalid;
            const GUID key = d3d9_read_struct<GUID>(c, c.arg(1));
            const DWORD requested = c.mem.r32(c.arg(3));
            DWORD size = requested;
            std::vector<uint8_t> bytes(requested);
            const HRESULT hr = static_cast<T*>(p.host)->GetPrivateData(key, requested ? bytes.data() : nullptr, &size);
            if (c.arg(2) && size && requested) c.mem.write_bytes(c.arg(2), bytes.data(), std::min<DWORD>(size, requested));
            c.mem.w32(c.arg(3), size);
            return uint32_t(hr);
        });
        method(iface, 6, [](Proxy& p, Cpu& c) -> uint32_t {
            if (!c.arg(1)) return invalid;
            return uint32_t(static_cast<T*>(p.host)->FreePrivateData(d3d9_read_struct<GUID>(c, c.arg(1))));
        });
    };
    // The IDirect3DResource8 base: slots 3 to 10.
    auto resource8 = [&](const char* iface, auto* tag) {
        using T = std::remove_pointer_t<decltype(tag)>;
        common8(iface, tag);
        auto res = [](Proxy& p) { return static_cast<IDirect3DResource9*>(static_cast<T*>(p.host)); };
        method(iface, 7, [res](Proxy& p, Cpu& c) -> uint32_t { return res(p)->SetPriority(c.arg(1)); });
        method(iface, 8, [res](Proxy& p, Cpu&) -> uint32_t { return res(p)->GetPriority(); });
        method(iface, 9, [res](Proxy& p, Cpu&) -> uint32_t { res(p)->PreLoad(); return 0u; });
        method(iface, 10, [res](Proxy& p, Cpu&) -> uint32_t { return uint32_t(res(p)->GetType()); });
    };
    // The IDirect3DBaseTexture8 base: resource slots plus SetLOD, GetLOD and GetLevelCount (slots 11 to 13).
    auto texture8 = [&](const char* iface, auto* tag) {
        using T = std::remove_pointer_t<decltype(tag)>;
        resource8(iface, tag);
        auto base = [](Proxy& p) { return static_cast<IDirect3DBaseTexture9*>(static_cast<T*>(p.host)); };
        method(iface, 11, [base](Proxy& p, Cpu& c) -> uint32_t { return base(p)->SetLOD(c.arg(1)); });
        method(iface, 12, [base](Proxy& p, Cpu&) -> uint32_t { return base(p)->GetLOD(); });
        method(iface, 13, [base](Proxy& p, Cpu&) -> uint32_t { return base(p)->GetLevelCount(); });
    };

    // Surfaces: GetDevice and the private data (GetDesc and LockRect are above), and GetContainer.
    common8("IDirect3DSurface8", static_cast<IDirect3DSurface9*>(nullptr));
    method("IDirect3DSurface8", 7, [&s](Proxy& p, Cpu& c) -> uint32_t {
        if (!c.arg(1) || !c.arg(2)) return invalid;
        const GUID iid = d3d9_read_struct<GUID>(c, c.arg(1));
        c.mem.w32(c.arg(2), 0);
        const GUID unknown = __uuidof(IUnknown);
        auto* surface = static_cast<IDirect3DSurface9*>(p.host);
        void* raw = nullptr;
        if (SUCCEEDED(surface->GetContainer(__uuidof(IDirect3DBaseTexture9), &raw)) && raw) {
            auto* texture = static_cast<IDirect3DBaseTexture9*>(raw);
            const D3DRESOURCETYPE type = texture->GetType();
            const GUID* own = type == D3DRTYPE_TEXTURE ? &D3D8_IID_TEXTURE : type == D3DRTYPE_CUBETEXTURE ? &D3D8_IID_CUBETEXTURE :
                              type == D3DRTYPE_VOLUMETEXTURE ? &D3D8_IID_VOLUMETEXTURE : nullptr;
            if (!own || !d3d8_iid_is(iid, {&unknown, &D3D8_IID_RESOURCE, &D3D8_IID_BASETEXTURE, own})) { texture->Release(); return 0x80004002u; }
            c.mem.w32(c.arg(2), d3d8_wrap_texture(s, c, texture));
            return 0;
        }
        if (!d3d8_iid_is(iid, {&unknown, &D3D8_IID_DEVICE})) return 0x80004002u;
        IDirect3DDevice9* device = nullptr;
        const HRESULT hr = surface->GetDevice(&device);
        c.mem.w32(c.arg(2), SUCCEEDED(hr) ? d3d8_wrap_device(s, c, device) : 0);
        return uint32_t(hr);
    });

    // Textures.
    texture8("IDirect3DTexture8", static_cast<IDirect3DTexture9*>(nullptr));
    texture8("IDirect3DCubeTexture8", static_cast<IDirect3DCubeTexture9*>(nullptr));
    texture8("IDirect3DVolumeTexture8", static_cast<IDirect3DVolumeTexture9*>(nullptr));
    auto level_desc = [](auto* tag) {
        using T = std::remove_pointer_t<decltype(tag)>;
        return [](Proxy& p, Cpu& c) -> uint32_t {
            if (!c.arg(2)) return invalid;
            D3DSURFACE_DESC x{};
            const HRESULT hr = static_cast<T*>(p.host)->GetLevelDesc(c.arg(1), &x);
            if (SUCCEEDED(hr)) {
                D3dSurfaceDesc9 in{};
                std::memcpy(&in, &x, sizeof in);
                const D3dSurfaceDesc8 out = d3d8_surface_desc(in);
                c.mem.write_bytes(c.arg(2), &out, sizeof out);
            }
            return uint32_t(hr);
        };
    };
    method("IDirect3DTexture8", 14, level_desc(static_cast<IDirect3DTexture9*>(nullptr)));
    method("IDirect3DCubeTexture8", 14, level_desc(static_cast<IDirect3DCubeTexture9*>(nullptr)));
    method("IDirect3DTexture8", 15, [publish](Proxy& p, Cpu& c) -> uint32_t {
        if (!c.arg(2)) return invalid;
        IDirect3DSurface9* x = nullptr;
        const HRESULT hr = static_cast<IDirect3DTexture9*>(p.host)->GetSurfaceLevel(c.arg(1), &x);
        return publish(c, c.arg(2), hr, "IDirect3DSurface8", x);
    });
    method("IDirect3DCubeTexture8", 15, [publish](Proxy& p, Cpu& c) -> uint32_t {
        if (!c.arg(3)) return invalid;
        IDirect3DSurface9* x = nullptr;
        const HRESULT hr = static_cast<IDirect3DCubeTexture9*>(p.host)->GetCubeMapSurface(D3DCUBEMAP_FACES(c.arg(1)), c.arg(2), &x);
        return publish(c, c.arg(3), hr, "IDirect3DSurface8", x);
    });
    for (const auto& [slot, slot9] : {std::pair{16u, 19u}, {17u, 20u}, {18u, 21u}}) {  // LockRect, UnlockRect, AddDirtyRect
        from9("IDirect3DTexture8", slot, "IDirect3DTexture9", slot9);
        from9("IDirect3DCubeTexture8", slot, "IDirect3DCubeTexture9", slot9);
    }
    method("IDirect3DVolumeTexture8", 14, [](Proxy& p, Cpu& c) -> uint32_t {
        if (!c.arg(2)) return invalid;
        D3DVOLUME_DESC x{};
        const HRESULT hr = static_cast<IDirect3DVolumeTexture9*>(p.host)->GetLevelDesc(c.arg(1), &x);
        if (SUCCEEDED(hr)) {
            D3dVolumeDesc9 in{};
            std::memcpy(&in, &x, sizeof in);
            const D3dVolumeDesc8 out = d3d8_volume_desc(in);
            c.mem.write_bytes(c.arg(2), &out, sizeof out);
        }
        return uint32_t(hr);
    });
    method("IDirect3DVolumeTexture8", 15, [publish](Proxy& p, Cpu& c) -> uint32_t {
        if (!c.arg(2)) return invalid;
        IDirect3DVolume9* x = nullptr;
        const HRESULT hr = static_cast<IDirect3DVolumeTexture9*>(p.host)->GetVolumeLevel(c.arg(1), &x);
        return publish(c, c.arg(2), hr, "IDirect3DVolume8", x);
    });
    method("IDirect3DVolumeTexture8", 16, [&h](Proxy& p, Cpu& c) -> uint32_t {
        if (!c.arg(2)) return invalid;
        auto* texture = static_cast<IDirect3DVolumeTexture9*>(p.host);
        D3DVOLUME_DESC desc{};
        if (FAILED(texture->GetLevelDesc(c.arg(1), &desc))) return invalid;
        return d3d8_lock_box(h, c, p.guest, c.arg(1), desc, c.arg(2), c.arg(3), c.arg(4),
            [&](D3DLOCKED_BOX& x, const D3DBOX* box, DWORD flags) { return texture->LockBox(c.arg(1), &x, box, flags); },
            [&] { return texture->UnlockBox(c.arg(1)); });
    });
    method("IDirect3DVolumeTexture8", 17, [&h](Proxy& p, Cpu& c) -> uint32_t {
        auto* texture = static_cast<IDirect3DVolumeTexture9*>(p.host);
        return d3d8_unlock(h, c, p.guest, c.arg(1), [&] { return texture->UnlockBox(c.arg(1)); });
    });
    method("IDirect3DVolumeTexture8", 18, [](Proxy& p, Cpu& c) -> uint32_t {
        D3DBOX box{};
        if (c.arg(1)) { const D3dBox in = d3d9_read_struct<D3dBox>(c, c.arg(1)); std::memcpy(&box, &in, sizeof box); }
        return uint32_t(static_cast<IDirect3DVolumeTexture9*>(p.host)->AddDirtyBox(c.arg(1) ? &box : nullptr));
    });

    // Volumes.
    common8("IDirect3DVolume8", static_cast<IDirect3DVolume9*>(nullptr));
    method("IDirect3DVolume8", 7, [&s](Proxy& p, Cpu& c) -> uint32_t {
        if (!c.arg(1) || !c.arg(2)) return invalid;
        const GUID iid = d3d9_read_struct<GUID>(c, c.arg(1));
        c.mem.w32(c.arg(2), 0);
        const GUID unknown = __uuidof(IUnknown);
        if (!d3d8_iid_is(iid, {&unknown, &D3D8_IID_RESOURCE, &D3D8_IID_BASETEXTURE, &D3D8_IID_VOLUMETEXTURE})) return 0x80004002u;
        void* raw = nullptr;
        const HRESULT hr = static_cast<IDirect3DVolume9*>(p.host)->GetContainer(__uuidof(IDirect3DVolumeTexture9), &raw);
        c.mem.w32(c.arg(2), SUCCEEDED(hr) ? d3d9_wrap(s, c, "IDirect3DVolumeTexture8", static_cast<IDirect3DVolumeTexture9*>(raw)) : 0);
        return uint32_t(hr);
    });
    method("IDirect3DVolume8", 8, [](Proxy& p, Cpu& c) -> uint32_t {
        if (!c.arg(1)) return invalid;
        D3DVOLUME_DESC x{};
        const HRESULT hr = static_cast<IDirect3DVolume9*>(p.host)->GetDesc(&x);
        if (SUCCEEDED(hr)) {
            D3dVolumeDesc9 in{};
            std::memcpy(&in, &x, sizeof in);
            const D3dVolumeDesc8 out = d3d8_volume_desc(in);
            c.mem.write_bytes(c.arg(1), &out, sizeof out);
        }
        return uint32_t(hr);
    });
    method("IDirect3DVolume8", 9, [&h](Proxy& p, Cpu& c) -> uint32_t {
        if (!c.arg(1)) return invalid;
        auto* volume = static_cast<IDirect3DVolume9*>(p.host);
        D3DVOLUME_DESC desc{};
        if (FAILED(volume->GetDesc(&desc))) return invalid;
        return d3d8_lock_box(h, c, p.guest, 0, desc, c.arg(1), c.arg(2), c.arg(3),
            [&](D3DLOCKED_BOX& x, const D3DBOX* box, DWORD flags) { return volume->LockBox(&x, box, flags); },
            [&] { return volume->UnlockBox(); });
    });
    method("IDirect3DVolume8", 10, [&h](Proxy& p, Cpu& c) -> uint32_t {
        auto* volume = static_cast<IDirect3DVolume9*>(p.host);
        return d3d8_unlock(h, c, p.guest, 0, [&] { return volume->UnlockBox(); });
    });

    // Vertex and index buffers: Lock, Unlock and GetDesc share the D3D9 signatures and descriptor layouts.
    resource8("IDirect3DVertexBuffer8", static_cast<IDirect3DVertexBuffer9*>(nullptr));
    resource8("IDirect3DIndexBuffer8", static_cast<IDirect3DIndexBuffer9*>(nullptr));
    for (unsigned slot = 11; slot <= 13; ++slot) {
        from9("IDirect3DVertexBuffer8", slot, "IDirect3DVertexBuffer9", slot);
        from9("IDirect3DIndexBuffer8", slot, "IDirect3DIndexBuffer9", slot);
    }

    // Swap chains: Present has no flags here, and GetBackBuffer no swap chain index.
    method("IDirect3DSwapChain8", 3, [&h](Proxy& p, Cpu& c) -> uint32_t {
        if (c.arg(4)) {
            if (h.tee) h.tee("x86 D3D8 gap: IDirect3DSwapChain8::Present dirty-region");
            return D3D9_E_NOTIMPL;
        }
        RECT src{}, dst{};
        if (c.arg(1)) src = d3d9_read_struct<RECT>(c, c.arg(1));
        if (c.arg(2)) dst = d3d9_read_struct<RECT>(c, c.arg(2));
        const HWND window = reinterpret_cast<HWND>(h.d3d9_window ? h.d3d9_window(c.arg(3)) : 0);
        return uint32_t(static_cast<IDirect3DSwapChain9*>(p.host)->Present(c.arg(1) ? &src : nullptr, c.arg(2) ? &dst : nullptr, window, nullptr, 0));
    });
    method("IDirect3DSwapChain8", 4, [publish](Proxy& p, Cpu& c) -> uint32_t {
        if (!c.arg(3)) return invalid;
        IDirect3DSurface9* x = nullptr;
        const HRESULT hr = static_cast<IDirect3DSwapChain9*>(p.host)->GetBackBuffer(c.arg(1), D3DBACKBUFFER_TYPE(c.arg(2)), &x);
        return publish(c, c.arg(3), hr, "IDirect3DSurface8", x);
    });

    // Device: cursor, swap chain, resource creation.
    from9("IDirect3DDevice8", 11, "IDirect3DDevice9", 11);  // SetCursorPosition(X, Y, Flags)
    from9("IDirect3DDevice8", 12, "IDirect3DDevice9", 12);  // ShowCursor
    method("IDirect3DDevice8", 10, [dev, &s](Proxy& p, Cpu& c) -> uint32_t {
        IDirect3DSurface9* bitmap = nullptr;
        if (!c.arg(3) || !d3d8_resolve(s, c.arg(3), "IDirect3DSurface8", bitmap)) return invalid;
        return uint32_t(dev(p)->SetCursorProperties(c.arg(1), c.arg(2), bitmap));
    });
    method("IDirect3DDevice8", 13, [dev, &h, publish](Proxy& p, Cpu& c) -> uint32_t {
        if (!c.arg(1) || !c.arg(2)) return invalid;
        c.mem.w32(c.arg(2), 0);
        D3DPRESENT_PARAMETERS pp = d3d8_host_present_parameters(h, c, c.arg(1));
        IDirect3DSwapChain9* x = nullptr;
        const HRESULT hr = dev(p)->CreateAdditionalSwapChain(&pp, &x);
        if (SUCCEEDED(hr)) d3d8_write_back_buffer(c, c.arg(1), pp);
        return publish(c, c.arg(2), hr, "IDirect3DSwapChain8", x);
    });
    create(20, 7, "IDirect3DTexture8", [](IDirect3DDevice9* d, Cpu& c, IUnknown*& out) {
        IDirect3DTexture9* x = nullptr;
        const HRESULT hr = d->CreateTexture(c.arg(1), c.arg(2), c.arg(3), c.arg(4), D3DFORMAT(c.arg(5)), D3DPOOL(c.arg(6)), &x, nullptr);
        out = x;
        return hr;
    });
    create(21, 8, "IDirect3DVolumeTexture8", [](IDirect3DDevice9* d, Cpu& c, IUnknown*& out) {
        IDirect3DVolumeTexture9* x = nullptr;
        const HRESULT hr = d->CreateVolumeTexture(c.arg(1), c.arg(2), c.arg(3), c.arg(4), c.arg(5), D3DFORMAT(c.arg(6)), D3DPOOL(c.arg(7)), &x, nullptr);
        out = x;
        return hr;
    });
    create(22, 6, "IDirect3DCubeTexture8", [](IDirect3DDevice9* d, Cpu& c, IUnknown*& out) {
        IDirect3DCubeTexture9* x = nullptr;
        const HRESULT hr = d->CreateCubeTexture(c.arg(1), c.arg(2), c.arg(3), D3DFORMAT(c.arg(4)), D3DPOOL(c.arg(5)), &x, nullptr);
        out = x;
        return hr;
    });
    create(23, 5, "IDirect3DVertexBuffer8", [](IDirect3DDevice9* d, Cpu& c, IUnknown*& out) {
        IDirect3DVertexBuffer9* x = nullptr;
        const HRESULT hr = d->CreateVertexBuffer(c.arg(1), c.arg(2), c.arg(3), D3DPOOL(c.arg(4)), &x, nullptr);
        out = x;
        return hr;
    });
    create(24, 5, "IDirect3DIndexBuffer8", [](IDirect3DDevice9* d, Cpu& c, IUnknown*& out) {
        IDirect3DIndexBuffer9* x = nullptr;
        const HRESULT hr = d->CreateIndexBuffer(c.arg(1), c.arg(2), D3DFORMAT(c.arg(3)), D3DPOOL(c.arg(4)), &x, nullptr);
        out = x;
        return hr;
    });
    // D3D9 added the multisample quality, the shared handle and (for depth) the discard flag.
    create(25, 6, "IDirect3DSurface8", [](IDirect3DDevice9* d, Cpu& c, IUnknown*& out) {
        IDirect3DSurface9* x = nullptr;
        const HRESULT hr = d->CreateRenderTarget(c.arg(1), c.arg(2), D3DFORMAT(c.arg(3)), D3DMULTISAMPLE_TYPE(c.arg(4)), 0, c.arg(5) != 0, &x, nullptr);
        out = x;
        return hr;
    });
    create(26, 5, "IDirect3DSurface8", [](IDirect3DDevice9* d, Cpu& c, IUnknown*& out) {
        IDirect3DSurface9* x = nullptr;
        const HRESULT hr = d->CreateDepthStencilSurface(c.arg(1), c.arg(2), D3DFORMAT(c.arg(3)), D3DMULTISAMPLE_TYPE(c.arg(4)), 0, FALSE, &x, nullptr);
        out = x;
        return hr;
    });
    create(27, 4, "IDirect3DSurface8", [](IDirect3DDevice9* d, Cpu& c, IUnknown*& out) {
        IDirect3DSurface9* x = nullptr;
        const HRESULT hr = d->CreateOffscreenPlainSurface(c.arg(1), c.arg(2), D3DFORMAT(c.arg(3)), D3DPOOL_SYSTEMMEM, &x, nullptr);
        out = x;
        return hr;
    });

    // Device: copies and render targets.
    method("IDirect3DDevice8", 28, [dev, &s](Proxy& p, Cpu& c) -> uint32_t {
        IDirect3DSurface9 *src = nullptr, *dst = nullptr;
        if (!d3d8_resolve(s, c.arg(1), "IDirect3DSurface8", src) || !d3d8_resolve(s, c.arg(4), "IDirect3DSurface8", dst)) return invalid;
        return d3d8_copy_rects(c, dev(p), src, c.arg(2), c.arg(3), dst, c.arg(5));
    });
    method("IDirect3DDevice8", 29, [dev, &s](Proxy& p, Cpu& c) -> uint32_t {
        IDirect3DBaseTexture9 *src = nullptr, *dst = nullptr;
        if (!d3d8_resolve_texture(s, c.arg(1), src) || !d3d8_resolve_texture(s, c.arg(2), dst) || !src || !dst) return invalid;
        return uint32_t(dev(p)->UpdateTexture(src, dst));
    });
    method("IDirect3DDevice8", 30, [dev, &s](Proxy& p, Cpu& c) -> uint32_t {
        IDirect3DSurface9* destination = nullptr;
        if (!d3d8_resolve(s, c.arg(1), "IDirect3DSurface8", destination) || !destination) return invalid;
        return uint32_t(dev(p)->GetFrontBufferData(0, destination));
    });
    method("IDirect3DDevice8", 31, [dev, &s](Proxy& p, Cpu& c) -> uint32_t {
        IDirect3DDevice9* d = dev(p);
        IDirect3DSurface9 *target = nullptr, *depth = nullptr;
        if (!d3d8_resolve(s, c.arg(1), "IDirect3DSurface8", target) || !d3d8_resolve(s, c.arg(2), "IDirect3DSurface8", depth)) return invalid;
        if (depth) {
            // The depth surface must cover the target (the new one, or else the current one) with the same multisampling.
            IDirect3DSurface9* current = nullptr;
            IDirect3DSurface9* reference = target;
            if (!reference) {
                if (FAILED(d->GetRenderTarget(0, &current)) || !current) return uint32_t(D3DERR_NOTFOUND);
                reference = current;
            }
            D3DSURFACE_DESC rd{}, zd{};
            reference->GetDesc(&rd);
            depth->GetDesc(&zd);
            if (current) current->Release();
            if (zd.Width < rd.Width || zd.Height < rd.Height || zd.MultiSampleType != rd.MultiSampleType || zd.MultiSampleQuality != rd.MultiSampleQuality)
                return invalid;
        }
        IDirect3DSurface9* original = nullptr;
        d->GetDepthStencilSurface(&original);
        HRESULT hr = d->SetDepthStencilSurface(depth);  // no depth surface means none, as in D3D8
        if (SUCCEEDED(hr) && target) {
            hr = d->SetRenderTarget(0, target);
            if (FAILED(hr)) d->SetDepthStencilSurface(original);
        }
        if (original) original->Release();
        return uint32_t(hr);
    });
    method("IDirect3DDevice8", 32, [dev, publish](Proxy& p, Cpu& c) -> uint32_t {
        if (!c.arg(1)) return invalid;
        IDirect3DSurface9* x = nullptr;
        const HRESULT hr = dev(p)->GetRenderTarget(0, &x);
        return publish(c, c.arg(1), hr, "IDirect3DSurface8", x);
    });
    method("IDirect3DDevice8", 33, [dev, publish](Proxy& p, Cpu& c) -> uint32_t {
        if (!c.arg(1)) return invalid;
        IDirect3DSurface9* x = nullptr;
        const HRESULT hr = dev(p)->GetDepthStencilSurface(&x);
        return publish(c, c.arg(1), hr, "IDirect3DSurface8", x);
    });

    // Device: state blocks, tokens into the per-device table.
    method("IDirect3DDevice8", 52, [dev, st](Proxy& p, Cpu&) -> uint32_t {
        D3d8State& state = st(p);
        if (!state.begin_recording()) return invalid;
        const HRESULT hr = dev(p)->BeginStateBlock();
        if (FAILED(hr)) state.recording = false;
        return uint32_t(hr);
    });
    method("IDirect3DDevice8", 53, [dev, st](Proxy& p, Cpu& c) -> uint32_t {
        D3d8State& state = st(p);
        if (!c.arg(1) || !state.recording) return invalid;
        IDirect3DStateBlock9* block = nullptr;
        const HRESULT hr = dev(p)->EndStateBlock(&block);
        uint32_t token = 0;
        if (FAILED(hr) || !block) { state.recording = false; return uint32_t(FAILED(hr) ? hr : D3DERR_INVALIDCALL); }
        state.end_recording(block, token);
        c.mem.w32(c.arg(1), token);
        return uint32_t(hr);
    });
    method("IDirect3DDevice8", 54, [st](Proxy& p, Cpu& c) -> uint32_t {
        D3d8State& state = st(p);
        if (!c.arg(1)) return 0;
        D3d8State::Entry* entry = state.find(c.arg(1));
        if (state.recording || !entry) return invalid;
        const HRESULT hr = entry->block->Apply();
        if (SUCCEEDED(hr)) state.applied(*entry);
        return uint32_t(hr);
    });
    method("IDirect3DDevice8", 55, [st](Proxy& p, Cpu& c) -> uint32_t {
        D3d8State& state = st(p);
        D3d8State::Entry* entry = state.find(c.arg(1));
        if (state.recording || !entry) return invalid;
        const HRESULT hr = entry->block->Capture();
        if (SUCCEEDED(hr)) state.captured(*entry);
        return uint32_t(hr);
    });
    method("IDirect3DDevice8", 56, [st](Proxy& p, Cpu& c) -> uint32_t { return st(p).remove(c.arg(1)) ? 0u : invalid; });
    method("IDirect3DDevice8", 57, [dev, st](Proxy& p, Cpu& c) -> uint32_t {
        D3d8State& state = st(p);
        if (!c.arg(2) || state.recording || c.arg(1) < 1u || c.arg(1) > 3u) return invalid;
        IDirect3DStateBlock9* block = nullptr;
        const HRESULT hr = dev(p)->CreateStateBlock(D3DSTATEBLOCKTYPE(c.arg(1)), &block);
        if (FAILED(hr) || !block) return uint32_t(FAILED(hr) ? hr : D3DERR_INVALIDCALL);
        c.mem.w32(c.arg(2), state.create(block, c.arg(1) == 1u));  // only D3DSBT_ALL includes the indices
        return uint32_t(hr);
    });

    // Device: clip status, textures and texture stage states.
    method("IDirect3DDevice8", 58, [dev](Proxy& p, Cpu& c) -> uint32_t {
        if (!c.arg(1)) return invalid;
        const D3DCLIPSTATUS9 x = d3d9_read_struct<D3DCLIPSTATUS9>(c, c.arg(1));
        return uint32_t(dev(p)->SetClipStatus(&x));
    });
    method("IDirect3DDevice8", 59, [dev](Proxy& p, Cpu& c) -> uint32_t {
        if (!c.arg(1)) return invalid;
        D3DCLIPSTATUS9 x{};
        const HRESULT hr = dev(p)->GetClipStatus(&x);
        if (SUCCEEDED(hr)) c.mem.write_bytes(c.arg(1), &x, sizeof x);
        return uint32_t(hr);
    });
    method("IDirect3DDevice8", 60, [dev, &s](Proxy& p, Cpu& c) -> uint32_t {
        if (!c.arg(2)) return invalid;
        c.mem.w32(c.arg(2), 0);
        if (c.arg(1) >= 8u) return 0;  // D3D8 has eight stages and answers no texture for the rest
        IDirect3DBaseTexture9* x = nullptr;
        const HRESULT hr = dev(p)->GetTexture(c.arg(1), &x);
        if (FAILED(hr) || !x) return uint32_t(hr);
        const uint32_t guest = d3d8_wrap_texture(s, c, x);
        c.mem.w32(c.arg(2), guest);
        return guest ? uint32_t(hr) : invalid;
    });
    method("IDirect3DDevice8", 61, [dev, &s](Proxy& p, Cpu& c) -> uint32_t {
        IDirect3DBaseTexture9* texture = nullptr;
        if (!d3d8_resolve_texture(s, c.arg(2), texture)) return invalid;
        return uint32_t(dev(p)->SetTexture(c.arg(1), texture));
    });
    method("IDirect3DDevice8", 62, [dev](Proxy& p, Cpu& c) -> uint32_t {
        if (!c.arg(3)) return invalid;
        uint32_t value = c.mem.r32(c.arg(3));  // an unknown type leaves the guest's value alone
        const uint32_t hr = d3d8_get_stage_state(c.arg(1), c.arg(2), value,
            [&](uint32_t stage, uint32_t state, uint32_t& out) {
                DWORD x = 0;
                const HRESULT result = dev(p)->GetTextureStageState(stage, D3DTEXTURESTAGESTATETYPE(state), &x);
                out = x;
                return uint32_t(result);
            },
            [&](uint32_t stage, uint32_t state, uint32_t& out) {
                DWORD x = 0;
                const HRESULT result = dev(p)->GetSamplerState(stage, D3DSAMPLERSTATETYPE(state), &x);
                out = x;
                return uint32_t(result);
            });
        if (SUCCEEDED(HRESULT(hr))) c.mem.w32(c.arg(3), value);
        return hr;
    });
    method("IDirect3DDevice8", 63, [dev](Proxy& p, Cpu& c) -> uint32_t {
        return d3d8_set_stage_state(c.arg(1), c.arg(2), c.arg(3),
            [&](uint32_t stage, uint32_t state, uint32_t value) { return uint32_t(dev(p)->SetTextureStageState(stage, D3DTEXTURESTAGESTATETYPE(state), value)); },
            [&](uint32_t stage, uint32_t state, uint32_t value) { return uint32_t(dev(p)->SetSamplerState(stage, D3DSAMPLERSTATETYPE(state), value)); });
    });
    method("IDirect3DDevice8", 64, [dev](Proxy& p, Cpu& c) -> uint32_t {
        if (!c.arg(1)) return invalid;
        DWORD passes = 0;
        HRESULT hr = dev(p)->ValidateDevice(&passes);
        if (hr == D3DERR_UNSUPPORTEDTEXTUREFILTER) { passes = 1; hr = S_OK; }  // the D3D8 answer for a filter D3D9 refuses
        if (SUCCEEDED(hr)) c.mem.w32(c.arg(1), passes);
        return uint32_t(hr);
    });
    method("IDirect3DDevice8", 65, [](Proxy&, Cpu& c) -> uint32_t { return d3d8_get_info(c.arg(1)); });
    // Palettes: D3D9 dropped them. Setting is accepted and ignored; there is nothing to read back.
    method("IDirect3DDevice8", 66, [](Proxy&, Cpu&) -> uint32_t { return 0u; });
    method("IDirect3DDevice8", 67, [](Proxy&, Cpu&) -> uint32_t { return invalid; });
    method("IDirect3DDevice8", 68, [](Proxy&, Cpu&) -> uint32_t { return 0u; });
    method("IDirect3DDevice8", 69, [](Proxy&, Cpu&) -> uint32_t { return invalid; });

    // Device: drawing. Only the indexed call needs the BaseVertexIndex the D3D8 device remembers.
    from9("IDirect3DDevice8", 70, "IDirect3DDevice9", 81);  // DrawPrimitive
    method("IDirect3DDevice8", 71, [dev, st](Proxy& p, Cpu& c) -> uint32_t {
        IDirect3DIndexBuffer9* indices = nullptr;
        dev(p)->GetIndices(&indices);
        if (!indices) return 0;  // nothing to draw from, which D3D8 answers with success
        indices->Release();
        return uint32_t(dev(p)->DrawIndexedPrimitive(D3DPRIMITIVETYPE(c.arg(1)), int32_t(st(p).base_vertex_index), c.arg(2), c.arg(3), c.arg(4), c.arg(5)));
    });
    // DrawPrimitiveUP and DrawIndexedPrimitiveUP: {slot, D3D9 slot, primitive count argument, stride argument}.
    for (const auto& entry : {std::array<unsigned, 4>{72u, 83u, 2u, 4u}, {73u, 84u, 4u, 8u}}) {
        const unsigned slot = entry[0], count_arg = entry[2], stride_arg = entry[3];
        const Marshaller draw = s.ifaces.at("IDirect3DDevice9").methods.at(entry[1]).fn;
        method("IDirect3DDevice8", slot, [draw, count_arg, stride_arg](Proxy& p, Cpu& c) -> uint32_t {
            return !c.arg(count_arg) || !c.arg(stride_arg) ? 0u : draw(p, c);  // nothing to draw is not an error in D3D8
        });
    }
    method("IDirect3DDevice8", 74, [dev, &s](Proxy& p, Cpu& c) -> uint32_t {
        IDirect3DVertexBuffer9* destination = nullptr;
        if (!d3d8_resolve(s, c.arg(4), "IDirect3DVertexBuffer8", destination) || !destination) return invalid;
        return uint32_t(dev(p)->ProcessVertices(c.arg(1), c.arg(2), c.arg(3), destination, nullptr, c.arg(5)));
    });

    // Device: vertex shaders. A handle above 0xF0000000 is a shader of the per-device table; anything else is an FVF code.
    auto guest_tokens = [](Cpu& c, uint32_t base) {
        return [&c, base](uint32_t index, uint32_t& token) { token = c.mem.r32(base + index * 4u); return true; };
    };
    method("IDirect3DDevice8", 75, [dev, st, guest_tokens](Proxy& p, Cpu& c) -> uint32_t {
        if (!c.arg(1) || !c.arg(3)) return invalid;
        c.mem.w32(c.arg(3), 0);
        D3d8Declaration declaration;
        std::vector<uint32_t> function;
        if (!d3d8_parse_declaration(guest_tokens(c, c.arg(1)), declaration)) return invalid;
        const bool programmable = c.arg(2) != 0;
        if (programmable && !d3d8_scan_function(guest_tokens(c, c.arg(2)), false, function)) return invalid;
        D3d8Host host{dev(p)};
        uint32_t handle = 0;
        const uint32_t hr = d3d8_create_vertex_shader(st(p), host, declaration, programmable ? &function : nullptr, c.arg(4), handle);
        if (!FAILED(HRESULT(hr))) c.mem.w32(c.arg(3), handle);
        return hr;
    });
    method("IDirect3DDevice8", 76, [dev, st](Proxy& p, Cpu& c) -> uint32_t {
        D3d8Host host{dev(p)};
        return d3d8_set_vertex_shader(st(p), host, c.arg(1));
    });
    method("IDirect3DDevice8", 77, [dev, st](Proxy& p, Cpu& c) -> uint32_t {
        if (!c.arg(1)) return invalid;
        D3d8Host host{dev(p)};
        uint32_t handle = 0;
        const uint32_t hr = d3d8_get_vertex_shader(st(p), host, handle);
        if (!FAILED(HRESULT(hr))) c.mem.w32(c.arg(1), handle);
        return hr;
    });
    method("IDirect3DDevice8", 78, [dev, st](Proxy& p, Cpu& c) -> uint32_t {
        D3d8Host host{dev(p)};
        return d3d8_delete_vertex_shader(st(p), host, c.arg(1));
    });
    method("IDirect3DDevice8", 79, [dev](Proxy& p, Cpu& c) -> uint32_t {
        const uint32_t reg = c.arg(1), count = c.arg(3);
        if (!d3d8_constant_range_ok(reg, count, kD3d8VertexConstants) || (count && !c.arg(2))) return invalid;
        if (!count) return 0u;
        const auto bytes = c.mem.read_bytes(c.arg(2), count * 16u);
        std::vector<float> data(count * 4u);
        std::memcpy(data.data(), bytes.data(), bytes.size());
        return uint32_t(dev(p)->SetVertexShaderConstantF(reg, data.data(), count));
    });
    method("IDirect3DDevice8", 80, [dev](Proxy& p, Cpu& c) -> uint32_t {
        const uint32_t reg = c.arg(1), count = c.arg(3);
        if (!d3d8_constant_range_ok(reg, count, kD3d8VertexConstants) || (count && !c.arg(2))) return invalid;
        if (!count) return 0u;
        std::vector<float> data(count * 4u);
        const HRESULT hr = dev(p)->GetVertexShaderConstantF(reg, data.data(), count);
        if (SUCCEEDED(hr)) c.mem.write_bytes(c.arg(2), data.data(), count * 16u);
        return uint32_t(hr);
    });
    // GetVertexShaderDeclaration and GetVertexShaderFunction (slots 81 and 82): the tokens as the guest created them.
    // A fixed function handle has no function, which answers size 0.
    for (const unsigned slot : {81u, 82u})
        method("IDirect3DDevice8", slot, [st, slot](Proxy& p, Cpu& c) -> uint32_t {
            if (!c.arg(3)) return invalid;
            D3d8State::VertexShader* shader = st(p).find_vertex_shader(c.arg(1));
            if (!shader) return invalid;
            const std::vector<uint32_t>& tokens = slot == 81u ? shader->declaration : shader->function;
            const D3d8BlobAnswer answer = d3d8_blob_answer(tokens.size() * 4u, c.arg(2) != 0, c.mem.r32(c.arg(3)));
            if (answer.copy && answer.size) c.mem.write_bytes(c.arg(2), tokens.data(), answer.size);
            if (answer.hr == 0u || answer.hr == kD3d8ErrMoreData) c.mem.w32(c.arg(3), answer.size);
            return answer.hr;
        });

    // Device: streams and indices.
    method("IDirect3DDevice8", 83, [dev, &s](Proxy& p, Cpu& c) -> uint32_t {
        IDirect3DVertexBuffer9* buffer = nullptr;
        if (!d3d8_resolve(s, c.arg(2), "IDirect3DVertexBuffer8", buffer)) return invalid;
        return uint32_t(dev(p)->SetStreamSource(c.arg(1), buffer, 0, buffer ? c.arg(3) : 0u));
    });
    method("IDirect3DDevice8", 84, [dev, publish](Proxy& p, Cpu& c) -> uint32_t {
        if (!c.arg(2)) return invalid;
        IDirect3DVertexBuffer9* buffer = nullptr;
        UINT offset = 0, stride = 0;
        const HRESULT hr = dev(p)->GetStreamSource(c.arg(1), &buffer, &offset, &stride);
        if (SUCCEEDED(hr) && c.arg(3)) c.mem.w32(c.arg(3), stride);
        return publish(c, c.arg(2), hr, "IDirect3DVertexBuffer8", buffer);
    });
    method("IDirect3DDevice8", 85, [dev, st, &s](Proxy& p, Cpu& c) -> uint32_t {
        IDirect3DIndexBuffer9* indices = nullptr;
        if (!d3d8_resolve(s, c.arg(1), "IDirect3DIndexBuffer8", indices)) return invalid;
        const HRESULT hr = dev(p)->SetIndices(indices);
        if (SUCCEEDED(hr)) st(p).set_base_vertex_index(c.arg(2));
        return uint32_t(hr);
    });
    method("IDirect3DDevice8", 86, [dev, st, publish](Proxy& p, Cpu& c) -> uint32_t {
        if (!c.arg(1)) return invalid;
        IDirect3DIndexBuffer9* indices = nullptr;
        const HRESULT hr = dev(p)->GetIndices(&indices);
        if (SUCCEEDED(hr) && c.arg(2)) c.mem.w32(c.arg(2), st(p).base_vertex_index);
        return publish(c, c.arg(1), hr, "IDirect3DIndexBuffer8", indices);
    });

    // Device: pixel shaders. Handle 0 is no shader; any other handle is an entry of the per-device table.
    method("IDirect3DDevice8", 87, [dev, st, guest_tokens](Proxy& p, Cpu& c) -> uint32_t {
        if (!c.arg(1) || !c.arg(2)) return invalid;
        c.mem.w32(c.arg(2), 0);
        std::vector<uint32_t> function;
        if (!d3d8_scan_function(guest_tokens(c, c.arg(1)), true, function)) return invalid;
        D3d8Host host{dev(p)};
        uint32_t handle = 0;
        const uint32_t hr = d3d8_create_pixel_shader(st(p), host, function, handle);
        if (!FAILED(HRESULT(hr))) c.mem.w32(c.arg(2), handle);
        return hr;
    });
    method("IDirect3DDevice8", 88, [dev, st](Proxy& p, Cpu& c) -> uint32_t {
        D3d8Host host{dev(p)};
        return d3d8_set_pixel_shader(st(p), host, c.arg(1));
    });
    method("IDirect3DDevice8", 89, [dev, st](Proxy& p, Cpu& c) -> uint32_t {
        if (!c.arg(1)) return invalid;
        D3d8Host host{dev(p)};
        uint32_t handle = 0;
        const uint32_t hr = d3d8_get_pixel_shader(st(p), host, handle);
        if (!FAILED(HRESULT(hr))) c.mem.w32(c.arg(1), handle);
        return hr;
    });
    method("IDirect3DDevice8", 90, [dev, st](Proxy& p, Cpu& c) -> uint32_t {
        D3d8Host host{dev(p)};
        return d3d8_delete_pixel_shader(st(p), host, c.arg(1));
    });
    method("IDirect3DDevice8", 91, [dev](Proxy& p, Cpu& c) -> uint32_t {
        const uint32_t reg = c.arg(1), count = c.arg(3);
        if (!d3d8_constant_range_ok(reg, count, kD3d8PixelConstants) || (count && !c.arg(2))) return invalid;
        if (!count) return 0u;
        const auto bytes = c.mem.read_bytes(c.arg(2), count * 16u);
        std::vector<float> data(count * 4u);
        std::memcpy(data.data(), bytes.data(), bytes.size());
        return uint32_t(dev(p)->SetPixelShaderConstantF(reg, data.data(), count));
    });
    method("IDirect3DDevice8", 92, [dev](Proxy& p, Cpu& c) -> uint32_t {
        const uint32_t reg = c.arg(1), count = c.arg(3);
        if (!d3d8_constant_range_ok(reg, count, kD3d8PixelConstants) || (count && !c.arg(2))) return invalid;
        if (!count) return 0u;
        std::vector<float> data(count * 4u);
        const HRESULT hr = dev(p)->GetPixelShaderConstantF(reg, data.data(), count);
        if (SUCCEEDED(hr)) c.mem.write_bytes(c.arg(2), data.data(), count * 16u);
        return uint32_t(hr);
    });
    method("IDirect3DDevice8", 93, [st](Proxy& p, Cpu& c) -> uint32_t {
        if (!c.arg(3)) return invalid;
        D3d8State::PixelShader* shader = st(p).find_pixel_shader(c.arg(1));
        if (!shader) return invalid;
        const D3d8BlobAnswer answer = d3d8_blob_answer(shader->function.size() * 4u, c.arg(2) != 0, c.mem.r32(c.arg(3)));
        if (answer.copy && answer.size) c.mem.write_bytes(c.arg(2), shader->function.data(), answer.size);
        if (answer.hr == 0u || answer.hr == kD3d8ErrMoreData) c.mem.w32(c.arg(3), answer.size);
        return answer.hr;
    });

    for (const char* iface : {"IDirect3D8", "IDirect3DDevice8", "IDirect3DSurface8", "IDirect3DTexture8", "IDirect3DCubeTexture8",
                              "IDirect3DVolumeTexture8", "IDirect3DVolume8", "IDirect3DVertexBuffer8", "IDirect3DIndexBuffer8",
                              "IDirect3DSwapChain8"})
        for (unsigned slot = 3; slot < s.ifaces.at(iface).slots; ++slot) {
            if (s.ifaces.at(iface).methods.count(slot)) continue;
            method(iface, slot, [&h, slot](Proxy& p, Cpu&) -> uint32_t {
                char line[96];
                snprintf(line, sizeof line, "x86 D3D8 gap: %s::slot %u", p.iface, slot);
                if (h.tee) h.tee(line);
                return D3D9_E_NOTIMPL;
            });
        }
}
inline void register_d3d8(Registry& r, Host& h) {
    register_d3d8_com(h.com, h);
    r.add("d3d8.dll", "Direct3DCreate8", Conv::Stdcall, 1, [&h](Cpu& c) -> uint32_t {
        if (!h.d3d9_factory) { c.mem.w32(c.fs_base + 0x34, 120u /* ERROR_CALL_NOT_IMPLEMENTED */); return 0; }
        uintptr_t result = 0;
        h.d3d9_factory(false, D3D_SDK_VERSION, &result);
        return result ? d3d9_wrap(h.com, c, "IDirect3D8", reinterpret_cast<IUnknown*>(result)) : 0;
    });
}
}  // namespace x86
#else
namespace x86 {
// No host Direct3D off Windows: the wave 6 route keeps answering d3d8.dll!Direct3DCreate8.
inline void register_d3d8(Registry&, Host&) {}
}  // namespace x86
#endif
