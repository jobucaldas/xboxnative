#pragma once
#include <cfloat>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <initializer_list>

// X3DAudio 1.7 math shared by the x64 route and the PE32 marshaller. No OS calls
// and no state: everything comes from the caller's structures and the handle.
// Field order and offsets match X3DAudio.h.
namespace x3daudio_core {
struct Vector { float x, y, z; };
struct Cone {
    float inner_angle, outer_angle, inner_volume, outer_volume;
    float inner_lpf, outer_lpf, inner_reverb, outer_reverb;
};
struct Point { float distance, setting; };
struct Curve { const Point* points; uint32_t count; };
struct Listener { Vector front, top, position, velocity; const Cone* cone; };
struct Emitter {
    const Cone* cone;
    Vector front, top, position, velocity;
    float inner_radius, inner_radius_angle;
    uint32_t channels;
    float channel_radius;
    const float* azimuths;
    const Curve *volume, *lfe, *lpf_direct, *lpf_reverb, *reverb;
    float curve_scaler, doppler_scaler;
};
struct Settings {
    float *matrix, *delay;
    uint32_t src_channels, dst_channels;
    float lpf_direct, lpf_reverb, reverb, doppler, emitter_angle, distance;
    float emitter_velocity, listener_velocity;
};

constexpr uint32_t calculate_matrix = 0x1, calculate_delay = 0x2, calculate_lpf_direct = 0x4,
    calculate_lpf_reverb = 0x8, calculate_reverb = 0x10, calculate_doppler = 0x20,
    calculate_emitter_angle = 0x40, calculate_zerocenter = 0x10000, calculate_redirect_to_lfe = 0x20000;
constexpr size_t handle_size = 20;
constexpr uint32_t max_channels = 64;  // XAUDIO2_MAX_AUDIO_CHANNELS
constexpr uint32_t max_speakers = 8;
constexpr uint32_t handle_magic = 0x41443358u;  // "X3DA"
constexpr float pi = 3.14159265358979323846f;
constexpr float two_pi = 2.0f * pi;

struct Handle { uint32_t magic, mask; float speed_of_sound; uint32_t reserved[2]; };
static_assert(sizeof(Handle) == handle_size);

// mono, stereo, 2.1, surround, quad, 4.1, 5.1, 7.1, 5.1 side, 7.1 side
inline bool known_layout(uint32_t mask) {
    for (uint32_t layout : {0x4, 0x3, 0xb, 0x107, 0x33, 0x3b, 0x3f, 0xff, 0x60f, 0x63f})
        if (mask == layout) return true;
    return false;
}

inline int32_t initialize(uint32_t mask, float speed_of_sound, void* handle) {
    constexpr int32_t ok = 0, invalid = int32_t(0x80070057u);
    if (!handle) return invalid;
    Handle h{};
    std::memcpy(handle, &h, sizeof(h));
    if (!known_layout(mask) || !std::isfinite(speed_of_sound) || !(speed_of_sound >= FLT_MIN)) return invalid;
    h = {handle_magic, mask, speed_of_sound, {0, 0}};
    std::memcpy(handle, &h, sizeof(h));
    return ok;
}

namespace detail {
inline float clamp(float v, float low, float high) { return v < low ? low : v > high ? high : v; }
inline float dot(Vector a, Vector b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline float length(Vector a) { return std::sqrt(dot(a, a)); }
inline Vector add(Vector a, Vector b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline Vector sub(Vector a, Vector b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline Vector scale(Vector a, float s) { return {a.x * s, a.y * s, a.z * s}; }
inline Vector cross(Vector a, Vector b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
inline float wrap(float angle) {
    angle = std::fmod(angle, two_pi);
    return angle < 0 ? angle + two_pi : angle;
}

// Angle between two directions, `fallback` when either has no length
inline float angle_between(Vector a, Vector b, float fallback) {
    const float scale_by = length(a) * length(b);
    return scale_by > 0 ? std::acos(clamp(dot(a, b) / scale_by, -1.0f, 1.0f)) : fallback;
}

inline float cone_value(float angle, const Cone& cone, float inner, float outer) {
    const float in = cone.inner_angle / 2, out = cone.outer_angle / 2;
    if (angle <= in) return inner;
    if (angle < out) return inner + (outer - inner) * (angle - in) / (out - in);
    return outer;
}

inline bool usable(const Curve* curve) { return !curve || (curve->points && curve->count >= 2); }

// Piecewise linear, held at the last point
inline float evaluate(const Curve& curve, float distance) {
    if (!(distance > curve.points[0].distance)) return curve.points[0].setting;
    for (uint32_t i = 1; i < curve.count; ++i) {
        const Point a = curve.points[i - 1], b = curve.points[i];
        if (distance >= b.distance) continue;
        const float span = b.distance - a.distance;
        if (!(span > 0.0f)) return a.setting;
        const float t = clamp((distance - a.distance) / span, 0.0f, 1.0f);
        return a.setting + (b.setting - a.setting) * t;
    }
    return curve.points[curve.count - 1].setting;
}

struct Speaker { uint32_t index; float azimuth; };
struct Layout {
    Speaker ring[max_speakers];  // non-LFE speakers, azimuth clockwise from front
    uint32_t ring_count = 0, count = 0;
    int lfe = -1;
};

inline Layout layout_of(uint32_t mask, bool zero_center) {
    // Degrees per speaker bit: FL FR FC LFE BL BR FLC FRC BC SL SR
    constexpr float degrees[] = {315, 45, 0, 0, 225, 135, 337.5f, 22.5f, 180, 270, 90};
    const bool stereo = (mask & ~0x8u) == 0x3;
    Layout layout;
    for (uint32_t bit = 0; bit < 11; ++bit) {
        if (!(mask & (1u << bit))) continue;
        const uint32_t index = layout.count++;
        if (bit == 3) { layout.lfe = int(index); continue; }
        if (bit == 2 && zero_center && mask != 0x4) continue;
        const float azimuth = stereo ? (bit ? 90.0f : 270.0f) : degrees[bit];
        layout.ring[layout.ring_count++] = {index, azimuth * pi / 180};
    }
    return layout;
}

// Linear pan between the two ring speakers around `azimuth`
inline void pan(const Layout& layout, float azimuth, float gain, float (&out)[max_speakers]) {
    Speaker before = layout.ring[0], after = layout.ring[0];
    float gap_before = two_pi, gap_after = two_pi;
    for (uint32_t i = 0; i < layout.ring_count; ++i) {
        const float behind = wrap(azimuth - layout.ring[i].azimuth), ahead = wrap(layout.ring[i].azimuth - azimuth);
        if (behind <= gap_before) { gap_before = behind; before = layout.ring[i]; }
        if (ahead <= gap_after) { gap_after = ahead; after = layout.ring[i]; }
    }
    const float span = gap_before + gap_after;
    const float t = span > 0 ? gap_before / span : 0;
    out[before.index] += gain * (1 - t);
    out[after.index] += gain * t;
}

// One source channel at `offset` from the listener. Inside the inner radius the
// energy moves to the opposite side, then to every speaker.
inline void spread(const Layout& layout, Vector front, Vector right, Vector top, Vector offset,
                   float inner_radius, float gain, float (&out)[max_speakers]) {
    const float top_squared = dot(top, top);
    if (top_squared > 0) offset = sub(offset, scale(top, dot(offset, top) / top_squared));
    const float radial = length(offset);
    float all = 1, matching = 0, opposite = 0;
    if (radial > 1e-7f) {
        const float ratio = inner_radius > 0 ? clamp(radial / inner_radius, 0.0f, 1.0f) : 1.0f;
        constexpr float half = 0.70710678f;
        if (ratio >= 0.5f) {
            all = 0;
            matching = half + (1 - half) * (2 * ratio - 1);
            opposite = 1 - matching;
        } else {
            all = 1 - 2 * ratio;
            matching = 2 * ratio * half;
            opposite = 2 * ratio * (1 - half);
        }
    }
    for (uint32_t i = 0; i < layout.ring_count; ++i)
        out[layout.ring[i].index] += gain * all / float(layout.ring_count);
    if (radial > 1e-7f) {
        const float azimuth = std::atan2(dot(offset, right), dot(offset, front));
        pan(layout, wrap(azimuth), gain * matching, out);
        pan(layout, wrap(azimuth + pi), gain * opposite, out);
    }
}
}  // namespace detail

// Writes only the outputs named by `flags`, plus the distance. Returns false and
// writes nothing for arguments it can't evaluate. calculate_delay leaves
// Settings::delay untouched and inner_radius_angle doesn't shape the matrix.
inline bool calculate(const void* handle, const Listener* listener, const Emitter* emitter,
                      uint32_t flags, Settings* settings) {
    using namespace detail;
    if (!handle || !listener || !emitter || !settings) return false;
    Handle h{};
    std::memcpy(&h, handle, sizeof(h));
    const uint32_t sources = emitter->channels;
    // The handle lives in guest memory: the mask sizes every speaker array below
    if (h.magic != handle_magic || !known_layout(h.mask) ||
        !std::isfinite(h.speed_of_sound) || !(h.speed_of_sound >= FLT_MIN) ||
        !sources || sources > max_channels) return false;
    if (!std::isfinite(emitter->curve_scaler) || !(emitter->curve_scaler >= FLT_MIN)) return false;

    const bool want_matrix = flags & calculate_matrix, want_direct = flags & calculate_lpf_direct;
    const bool want_reverb_lpf = flags & calculate_lpf_reverb, want_reverb = flags & calculate_reverb;
    if ((want_matrix && (!usable(emitter->volume) || !usable(emitter->lfe))) ||
        (want_direct && !usable(emitter->lpf_direct)) ||
        (want_reverb_lpf && !usable(emitter->lpf_reverb)) ||
        (want_reverb && !usable(emitter->reverb))) return false;

    const Layout layout = layout_of(h.mask, flags & calculate_zerocenter);
    if (want_matrix && (!settings->matrix || settings->src_channels != sources ||
        settings->dst_channels != layout.count || (sources > 1 && !emitter->azimuths))) return false;

    const Vector to_listener = sub(listener->position, emitter->position);
    const Vector to_emitter = scale(to_listener, -1);
    const float distance = length(to_listener);
    if (!std::isfinite(distance)) return false;
    const float normalized = distance / emitter->curve_scaler;

    // Cone scalers. The emitter cone applies to single channel emitters only
    float emitter_volume = 1, listener_volume = 1, lpf_scale = 1, reverb_scale = 1;
    if (const Cone* cone = sources == 1 ? emitter->cone : nullptr) {
        const float angle = angle_between(emitter->front, to_listener, 0);
        emitter_volume = cone_value(angle, *cone, cone->inner_volume, cone->outer_volume);
        lpf_scale *= cone_value(angle, *cone, cone->inner_lpf, cone->outer_lpf);
        reverb_scale *= cone_value(angle, *cone, cone->inner_reverb, cone->outer_reverb);
    }
    if (const Cone* cone = listener->cone) {
        const float angle = angle_between(listener->front, to_emitter, 0);
        listener_volume = cone_value(angle, *cone, cone->inner_volume, cone->outer_volume);
        lpf_scale *= cone_value(angle, *cone, cone->inner_lpf, cone->outer_lpf);
        reverb_scale *= cone_value(angle, *cone, cone->inner_reverb, cone->outer_reverb);
    }

    const float inverse = normalized > 1 ? 1 / normalized : 1;  // default volume and LFE curve
    const float ramp = normalized < 1 ? normalized : 1;
    settings->distance = distance;

    if (want_matrix) {
        const float gain = (emitter->volume ? evaluate(*emitter->volume, normalized) : inverse)
            * emitter_volume * listener_volume;
        const float lfe_gain = (emitter->lfe ? evaluate(*emitter->lfe, normalized) : inverse) * listener_volume;
        const Vector front = listener->front, top = listener->top, right = cross(top, front);
        const Vector emitter_right = cross(emitter->top, emitter->front);
        std::memset(settings->matrix, 0, sizeof(float) * sources * layout.count);
        for (uint32_t source = 0; source < sources; ++source) {
            Vector offset = to_emitter;
            if (sources > 1) {
                const float azimuth = emitter->azimuths[source];
                if (std::fabs(azimuth - two_pi) < 1e-5f) {  // LFE source channel
                    if (layout.lfe >= 0) settings->matrix[size_t(layout.lfe) * sources + source] = lfe_gain;
                    continue;
                }
                offset = add(offset, add(scale(emitter->front, emitter->channel_radius * std::cos(azimuth)),
                                         scale(emitter_right, emitter->channel_radius * std::sin(azimuth))));
            }
            float out[max_speakers] = {};
            spread(layout, front, right, top, offset, emitter->inner_radius, gain, out);
            if ((flags & calculate_redirect_to_lfe) && layout.lfe >= 0) out[layout.lfe] = lfe_gain / float(sources);
            for (uint32_t speaker = 0; speaker < layout.count; ++speaker)
                settings->matrix[size_t(speaker) * sources + source] = out[speaker];
        }
    }

    if (want_direct)
        settings->lpf_direct = (emitter->lpf_direct ? evaluate(*emitter->lpf_direct, normalized)
                                                    : 1 - 0.25f * ramp) * lpf_scale;
    if (want_reverb_lpf)
        settings->lpf_reverb = (emitter->lpf_reverb ? evaluate(*emitter->lpf_reverb, normalized) : 0.75f) * lpf_scale;
    if (want_reverb)
        settings->reverb = (emitter->reverb ? evaluate(*emitter->reverb, normalized) : 1 - ramp) * reverb_scale;

    if (flags & calculate_doppler) {
        float emitter_speed = 0, listener_speed = 0, factor = 1;
        if (distance > 0) {
            // Both speeds are projected on the emitter to listener direction
            emitter_speed = dot(emitter->velocity, to_listener) / distance;
            listener_speed = dot(listener->velocity, to_listener) / distance;
            const float scaler = emitter->doppler_scaler, c = h.speed_of_sound;
            if (scaler > 0) {
                const float limit = c / scaler;
                const float up = c - scaler * clamp(listener_speed, -limit, limit);
                const float down = c - scaler * clamp(emitter_speed, -limit, limit);
                if (down > 0.0f) factor = clamp((up > 0.0f ? up : 0.0f) / down, 0.5f, 4.0f);
                else factor = up > 0.0f ? 4.0f : 1.0f;
            }
        }
        settings->doppler = factor;
        settings->emitter_velocity = emitter_speed;
        settings->listener_velocity = listener_speed;
    }

    if (flags & calculate_emitter_angle)
        settings->emitter_angle = angle_between(emitter->front, to_listener, pi / 2);
    return true;
}
}
