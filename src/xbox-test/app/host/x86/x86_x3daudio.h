// SPDX-License-Identifier: GPL-3.0-or-later
// PE32 routes for x3daudio1_7, marshalled onto uwph/x3daudio/core.h, and the
// mfplat and physxloader refusals: there's no media platform or PhysX SDK here,
// so creators clear their outputs and fail.
#pragma once
#include <cstring>
#include <vector>
#include "x86_pe.h"
#include "../../../uwph/x3daudio/core.h"

namespace x86 {
inline constexpr uint32_t x3daudio_max_points = 4096;  // longer curves are refused, not copied

inline void x3daudio_read(Memory& mem, uint32_t address, void* out, uint32_t size) {
    const auto bytes = mem.read_bytes(address, size);
    std::memcpy(out, bytes.data(), size);
}
struct X3daudioCurve {
    std::vector<x3daudio_core::Point> points;
    x3daudio_core::Curve curve{};
};
// A null guest curve selects the default. A malformed one stays empty, which core.h refuses
inline const x3daudio_core::Curve* x3daudio_curve(Memory& mem, uint32_t address, X3daudioCurve& host) {
    if (!address) return nullptr;
    const uint32_t points = mem.r32(address), count = mem.r32(address + 4);
    if (points && count >= 2 && count <= x3daudio_max_points) {
        host.points.resize(count);
        x3daudio_read(mem, points, host.points.data(), count * uint32_t(sizeof(x3daudio_core::Point)));
        host.curve = {host.points.data(), count};
    }
    return &host.curve;
}
inline const x3daudio_core::Cone* x3daudio_cone(Memory& mem, uint32_t address, x3daudio_core::Cone& host) {
    if (!address) return nullptr;
    x3daudio_read(mem, address, &host, sizeof(host));
    return &host;
}

inline uint32_t x3daudio_initialize(Cpu& c) {
    const uint32_t out = c.arg(2), bits = c.arg(1);
    if (!out) return 0x80070057u;  // E_INVALIDARG
    float speed_of_sound;
    std::memcpy(&speed_of_sound, &bits, 4);
    uint8_t handle[x3daudio_core::handle_size];
    const uint32_t result = uint32_t(x3daudio_core::initialize(c.arg(0), speed_of_sound, handle));
    c.mem.write_bytes(out, handle, sizeof(handle));
    return result;
}

// Only what `flags` needs is read, so unused guest pointers are never followed
inline uint32_t x3daudio_calculate(Cpu& c) {
    using namespace x3daudio_core;
    const uint32_t handle_at = c.arg(0), listener_at = c.arg(1), emitter_at = c.arg(2);
    const uint32_t flags = c.arg(3), settings_at = c.arg(4);
    if (!handle_at || !listener_at || !emitter_at || !settings_at) return 0;
    Memory& mem = c.mem;
    uint8_t handle[handle_size];
    x3daudio_read(mem, handle_at, handle, sizeof(handle));

    const bool matrix_wanted = flags & calculate_matrix;
    const bool cones_wanted = flags & (calculate_matrix | calculate_lpf_direct | calculate_lpf_reverb |
                                       calculate_reverb);

    uint32_t l[13];  // X3DAUDIO_LISTENER: four vectors, pCone
    x3daudio_read(mem, listener_at, l, sizeof(l));
    Listener listener{};
    std::memcpy(&listener, l, 4 * sizeof(Vector));
    Cone listener_cone{}, emitter_cone{};
    if (cones_wanted) listener.cone = x3daudio_cone(mem, l[12], listener_cone);

    uint32_t e[25];  // X3DAUDIO_EMITTER
    x3daudio_read(mem, emitter_at, e, sizeof(e));
    Emitter emitter{};
    std::memcpy(&emitter.front, e + 1, sizeof(Vector));
    std::memcpy(&emitter.top, e + 4, sizeof(Vector));
    std::memcpy(&emitter.position, e + 7, sizeof(Vector));
    std::memcpy(&emitter.velocity, e + 10, sizeof(Vector));
    std::memcpy(&emitter.inner_radius, e + 13, 4);
    std::memcpy(&emitter.inner_radius_angle, e + 14, 4);
    emitter.channels = e[15];
    std::memcpy(&emitter.channel_radius, e + 16, 4);
    std::memcpy(&emitter.curve_scaler, e + 23, 4);
    std::memcpy(&emitter.doppler_scaler, e + 24, 4);
    if (cones_wanted && emitter.channels == 1) emitter.cone = x3daudio_cone(mem, e[0], emitter_cone);

    float azimuths[max_channels];
    if (matrix_wanted && emitter.channels > 1 && emitter.channels <= max_channels && e[17]) {
        x3daudio_read(mem, e[17], azimuths, emitter.channels * 4);
        emitter.azimuths = azimuths;
    }
    X3daudioCurve volume, lfe, lpf_direct, lpf_reverb, reverb;
    if (matrix_wanted) {
        emitter.volume = x3daudio_curve(mem, e[18], volume);
        emitter.lfe = x3daudio_curve(mem, e[19], lfe);
    }
    if (flags & calculate_lpf_direct) emitter.lpf_direct = x3daudio_curve(mem, e[20], lpf_direct);
    if (flags & calculate_lpf_reverb) emitter.lpf_reverb = x3daudio_curve(mem, e[21], lpf_reverb);
    if (flags & calculate_reverb) emitter.reverb = x3daudio_curve(mem, e[22], reverb);

    uint32_t s[12];  // X3DAUDIO_DSP_SETTINGS: two pointers, two counts, eight floats
    x3daudio_read(mem, settings_at, s, sizeof(s));
    static_assert(offsetof(Settings, listener_velocity) - offsetof(Settings, lpf_direct) == 28);
    char results[32];
    std::memcpy(results, s + 4, sizeof(results));
    Settings settings{};
    float matrix[max_channels * max_speakers];
    settings.matrix = s[0] ? matrix : nullptr;
    settings.src_channels = s[2];
    settings.dst_channels = s[3];
    char* const fields = reinterpret_cast<char*>(&settings) + offsetof(Settings, lpf_direct);
    std::memcpy(fields, results, sizeof(results));
    if (!calculate(handle, &listener, &emitter, flags, &settings)) return 0;

    if (matrix_wanted) mem.write_bytes(s[0], matrix, emitter.channels * settings.dst_channels * 4);
    mem.write_bytes(settings_at + 16, fields, sizeof(results));
    return 0;
}

inline void register_x3daudio(Registry& reg) {
    reg.add("x3daudio1_7.dll", "X3DAudioInitialize", Conv::Cdecl, 3, x3daudio_initialize);
    reg.add("x3daudio1_7.dll", "X3DAudioCalculate", Conv::Cdecl, 5, x3daudio_calculate);

    auto refuse = [&reg](const char* name, unsigned argc, unsigned out_arg) {
        reg.add("mfplat.dll", name, Conv::Stdcall, argc, [out_arg](Cpu& c) -> uint32_t {
            const uint32_t out = c.arg(out_arg);
            if (!out) return 0x80004003u;  // E_POINTER
            c.mem.w32(out, 0);
            return 0x80004001u;  // E_NOTIMPL
        });
    };
    refuse("MFCreateAlignedMemoryBuffer", 3, 2);
    refuse("MFCreateMediaType", 1, 0);
    refuse("MFCreateSample", 1, 0);
    reg.add("mfplat.dll", "MFStartup", Conv::Stdcall, 2, [](Cpu&) -> uint32_t { return 0x80004001u; });
    reg.add("mfplat.dll", "MFShutdown", Conv::Stdcall, 0, [](Cpu&) -> uint32_t {
        return 0xC00D36B0u;  // MF_E_PLATFORM_NOT_INITIALIZED, since MFStartup never succeeds
    });

    reg.add("physxloader.dll", "NxCreatePhysicsSDK", Conv::Cdecl, 5, [](Cpu& c) -> uint32_t {
        if (c.arg(4)) c.mem.w32(c.arg(4), 1);  // NXCE_PHYSX_NOT_FOUND
        return 0;
    });
    reg.add("physxloader.dll", "NxGetUtilLib", Conv::Cdecl, 0, [](Cpu&) -> uint32_t { return 0; });
}
}
