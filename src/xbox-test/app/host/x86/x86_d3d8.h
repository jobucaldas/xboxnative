// SPDX-License-Identifier: GPL-3.0-or-later
// PE32 Direct3DCreate8 and the D3D8 COM proxies, marshalled onto the host Direct3D 9 factory. The guest layouts
// and conversions come first and are portable; the COM bridge is Windows only.
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>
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
static_assert(sizeof kD3d8Arities / sizeof *kD3d8Arities == 16, "IDirect3D8 slots");
static_assert(sizeof kD3d8DeviceArities / sizeof *kD3d8DeviceArities == 97, "IDirect3DDevice8 slots");
static_assert(sizeof kD3d8SurfaceArities / sizeof *kD3d8SurfaceArities == 11, "IDirect3DSurface8 slots");
}  // namespace x86

#if defined(_WIN32)
#include "x86_win32.h"
#include "x86_d3d9.h"
namespace x86 {
static_assert(sizeof(D3DCAPS9) == sizeof(D3dCaps9) && sizeof(D3DSURFACE_DESC) == sizeof(D3dSurfaceDesc9) &&
              sizeof(D3DDISPLAYMODE) == sizeof(D3d8DisplayMode), "host D3D9 layouts");

// As d3d9_wrap_device: a device proxy recreated by GetDevice gets its focus window back.
inline uint32_t d3d8_wrap_device(ComSpace& space, Cpu& c, IDirect3DDevice9* object) {
    if (!object) return 0;
    const bool live = space.has_proxy_for(object);
    const uint32_t guest = d3d9_wrap(space, c, "IDirect3DDevice8", object);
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

// Needs register_d3d9_com first: slots whose D3D9 signature and structures are identical reuse its marshallers.
inline void register_d3d8_com(ComSpace& s, Host& h) {
    s.interface_("IDirect3D8", 16);
    s.interface_("IDirect3DDevice8", 97);
    s.interface_("IDirect3DSurface8", 11);
    auto arity = [](const char* iface, unsigned slot) {
        if (!std::strcmp(iface, "IDirect3D8")) return kD3d8Arities[slot];
        return !std::strcmp(iface, "IDirect3DDevice8") ? kD3d8DeviceArities[slot] : kD3d8SurfaceArities[slot];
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

    // IDirect3D8: GetAdapterCount, GetAdapterDisplayMode, CheckDeviceType, CheckDeviceFormat, CheckDepthStencilMatch,
    // GetAdapterMonitor.
    for (const auto& [slot, slot9] : {std::pair{4u, 4u}, {8u, 8u}, {9u, 9u}, {10u, 10u}, {12u, 12u}, {14u, 15u}})
        from9("IDirect3D8", slot, "IDirect3D9", slot9);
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
            const uint32_t guest = d3d9_wrap(s, c, "IDirect3DDevice8", object);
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
    method("IDirect3DDevice8", 14, [dev, &h](Proxy& p, Cpu& c) -> uint32_t {
        if (!c.arg(1)) return invalid;
        D3DPRESENT_PARAMETERS pp = d3d8_host_present_parameters(h, c, c.arg(1));
        const HRESULT hr = dev(p)->Reset(&pp);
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

    method("IDirect3DSurface8", 3, [&s](Proxy& p, Cpu& c) -> uint32_t {
        if (!c.arg(1)) return invalid;
        IDirect3DDevice9* x = nullptr;
        const HRESULT hr = static_cast<IDirect3DSurface9*>(p.host)->GetDevice(&x);
        c.mem.w32(c.arg(1), SUCCEEDED(hr) ? d3d8_wrap_device(s, c, x) : 0);
        return uint32_t(hr);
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

    for (const char* iface : {"IDirect3D8", "IDirect3DDevice8", "IDirect3DSurface8"})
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
