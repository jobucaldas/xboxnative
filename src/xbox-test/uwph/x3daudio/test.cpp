#include "route.h"
#include <cstdio>
#include <initializer_list>
#if __has_include(<x3daudio.h>)
#include <x3daudio.h>
#define HAS_SDK_HEADER 1
#endif
using namespace x3daudio_core;
#define CHECK(x) do { if (!(x)) { printf("FAIL %d: %s\n", __LINE__, #x); return 1; } } while (0)

#ifdef HAS_SDK_HEADER
#define SAME(ours, field, sdk, name) static_assert(offsetof(ours, field) == offsetof(sdk, name))
SAME(Listener, position, X3DAUDIO_LISTENER, Position);
SAME(Listener, cone, X3DAUDIO_LISTENER, pCone);
SAME(Emitter, channels, X3DAUDIO_EMITTER, ChannelCount);
SAME(Emitter, azimuths, X3DAUDIO_EMITTER, pChannelAzimuths);
SAME(Emitter, reverb, X3DAUDIO_EMITTER, pReverbCurve);
SAME(Emitter, doppler_scaler, X3DAUDIO_EMITTER, DopplerScaler);
SAME(Settings, src_channels, X3DAUDIO_DSP_SETTINGS, SrcChannelCount);
SAME(Settings, listener_velocity, X3DAUDIO_DSP_SETTINGS, ListenerVelocityComponent);
SAME(Curve, count, X3DAUDIO_DISTANCE_CURVE, PointCount);
static_assert(sizeof(Cone) == sizeof(X3DAUDIO_CONE) && handle_size == X3DAUDIO_HANDLE_BYTESIZE);
static_assert(calculate_redirect_to_lfe == X3DAUDIO_CALCULATE_REDIRECT_TO_LFE);
static_assert(calculate_zerocenter == X3DAUDIO_CALCULATE_ZEROCENTER);
static_assert(calculate_emitter_angle == X3DAUDIO_CALCULATE_EMITTER_ANGLE);
#endif

using Initialize = decltype(&initialize_export);
using Calculate = decltype(&calculate_export);
static Initialize init;
static Calculate calc;

static bool close(float a, float b) { return std::fabs(a - b) < 1e-4f; }
static bool matches(const float* got, std::initializer_list<float> want) {
    size_t i = 0;
    for (float value : want) if (!close(got[i++], value)) return false;
    return true;
}
static Vector at(float degrees, float radius, float height = 0) {
    const float a = degrees * pi / 180;
    return {radius * std::sin(a), height, radius * std::cos(a)};
}
static Listener listener_at_origin() { return {{0, 0, 1}, {0, 1, 0}, {0, 0, 0}, {0, 0, 0}, nullptr}; }
static Emitter mono_emitter(Vector position) {
    Emitter e{};
    e.front = {0, 0, 1}; e.top = {0, 1, 0}; e.position = position;
    e.channels = 1; e.curve_scaler = 1; e.doppler_scaler = 1;
    return e;
}

// Runs one call on a fresh handle. The matrix starts poisoned
static float matrix[max_channels * max_speakers];
static Settings run(uint32_t mask, const Listener& l, const Emitter& e, uint32_t flags) {
    BYTE handle[handle_size];
    init(mask, 343.5f, handle);
    Settings s{};
    s.matrix = matrix;
    s.src_channels = e.channels;
    for (uint32_t m = mask; m; m >>= 1) s.dst_channels += m & 1;
    for (float& v : matrix) v = 9;
    s.lpf_direct = s.lpf_reverb = s.reverb = s.doppler = s.emitter_angle = s.distance = -7;
    calc(handle, &l, &e, flags, &s);
    return s;
}

static int routes() {
    CHECK(!resolve(nullptr, "X3DAudioCalculate") && !resolve("x3daudio1_7.dll", nullptr));
    CHECK(!resolve("x3daudio1_6.dll", "X3DAudioCalculate"));
    CHECK(!resolve("x3daudio1_7.dll", "x3daudiocalculate"));
    init = reinterpret_cast<Initialize>(resolve("X3DAudio1_7.dll", "X3DAudioInitialize"));
    calc = reinterpret_cast<Calculate>(resolve("x3daudio1_7.dll", "X3DAudioCalculate"));
    CHECK(init && calc);
    BYTE handle[handle_size];
    for (uint32_t mask : {0x4u, 0x3u, 0xbu, 0x107u, 0x33u, 0x3bu, 0x3fu, 0xffu, 0x60fu, 0x63fu})
        CHECK(init(mask, 343.5f, handle) == S_OK);
    for (uint32_t mask : {0u, 1u, 0x7u, 0x80000000u}) {
        memset(handle, 0xa5, sizeof(handle));
        CHECK(init(mask, 343.5f, handle) == E_INVALIDARG);
        for (BYTE b : handle) CHECK(!b);
    }
    for (float speed : {0.0f, -1.0f, std::nanf(""), HUGE_VALF}) CHECK(init(0x3, speed, handle) == E_INVALIDARG);
    CHECK(init(0x3, 343.5f, nullptr) == E_INVALIDARG);
    return 0;
}

static int panning() {
    const Listener l = listener_at_origin();
    run(0x3f, l, mono_emitter(at(90, 1)), calculate_matrix);
    CHECK(matches(matrix, {0, .5f, 0, 0, 0, .5f, 9}));
    run(0x3f, l, mono_emitter(at(60, 2)), calculate_matrix);
    CHECK(matches(matrix, {0, .41667f, 0, 0, 0, .08333f}));
    run(0x60f, l, mono_emitter(at(90, 1)), calculate_matrix);
    CHECK(matches(matrix, {0, 0, 0, 0, 0, 1}));
    run(0xff, l, mono_emitter(at(15, 1)), calculate_matrix);
    CHECK(matches(matrix, {0, 0, .33333f, 0, 0, 0, 0, .66667f}));
    run(0x3, l, mono_emitter(at(0, 1)), calculate_matrix);
    CHECK(matches(matrix, {.5f, .5f}));
    run(0x3, l, mono_emitter(at(270, 1)), calculate_matrix);
    CHECK(matches(matrix, {1, 0}));
    run(0x4, l, mono_emitter(at(123, 2)), calculate_matrix);
    CHECK(matches(matrix, {.5f}));
    // On top of the listener every speaker gets the same share
    run(0x3f, l, mono_emitter({0, 0, 0}), calculate_matrix);
    CHECK(matches(matrix, {.2f, .2f, .2f, 0, .2f, .2f}));

    Emitter e = mono_emitter(at(90, .25f));
    e.inner_radius = 1;
    run(0x3f, l, e, calculate_matrix);
    CHECK(matches(matrix, {.17322f, .27678f, .1f, 0, .17322f, .27678f}));
    e.position = at(90, .75f);
    run(0x3f, l, e, calculate_matrix);
    CHECK(matches(matrix, {.07322f, .42678f, 0, 0, .07322f, .42678f}));
    // Elevation attenuates by the full distance and pans by the planar direction
    run(0x3f, l, mono_emitter(at(60, .5f, 1)), calculate_matrix);
    CHECK(matches(matrix, {0, .74536f, 0, 0, 0, .14907f}));

    run(0x3f, l, mono_emitter(at(0, 2)), calculate_matrix | calculate_zerocenter);
    CHECK(matches(matrix, {.25f, .25f, 0, 0, 0, 0}));
    run(0x3f, l, mono_emitter(at(0, 2)), calculate_matrix | calculate_redirect_to_lfe);
    CHECK(matches(matrix, {0, 0, .5f, .5f, 0, 0}));

    const float azimuths[] = {270 * pi / 180, 90 * pi / 180, two_pi};
    Emitter multi = mono_emitter(at(0, 2));
    multi.channels = 3; multi.azimuths = azimuths; multi.channel_radius = 1;
    run(0x3f, l, multi, calculate_matrix | calculate_redirect_to_lfe);
    CHECK(matches(matrix, {.29517f, 0, 0,   0, .29517f, 0,   .20483f, .20483f, 0,
                           .16667f, .16667f, .5f,   0, 0, 0,   0, 0, 0,   9}));
    // A layout without an LFE speaker drops the LFE source channel
    run(0x3, l, multi, calculate_matrix);
    CHECK(close(matrix[2], 0) && close(matrix[5], 0) && matrix[6] == 9);
    return 0;
}

static int dsp() {
    Listener l = listener_at_origin();
    constexpr uint32_t scalars = calculate_lpf_direct | calculate_lpf_reverb | calculate_reverb;
    Settings s = run(0x4, l, mono_emitter(at(0, .5f)), scalars);
    CHECK(close(s.lpf_direct, .875f) && close(s.lpf_reverb, .75f) && close(s.reverb, .5f));
    CHECK(close(s.distance, .5f) && s.doppler == -7 && s.emitter_angle == -7 && matrix[0] == 9);

    const Point points[] = {{0, 2}, {.5f, .5f}, {1, .25f}};
    const Curve curve{points, 3};
    Emitter e = mono_emitter(at(0, 1));
    e.curve_scaler = 4;
    e.volume = e.lpf_direct = e.lpf_reverb = e.reverb = &curve;
    s = run(0x4, l, e, calculate_matrix | scalars);
    CHECK(close(matrix[0], 1.25f) && close(s.lpf_direct, 1.25f) && close(s.lpf_reverb, 1.25f) && close(s.reverb, 1.25f));
    e.position = at(0, 40);
    s = run(0x4, l, e, calculate_matrix);
    CHECK(close(matrix[0], .25f));

    const Cone cone{pi / 2, pi, 1, .2f, .9f, .3f, .8f, .1f};
    e = mono_emitter(at(120, 2));
    e.cone = &cone;
    run(0x4, l, e, calculate_matrix);
    CHECK(close(matrix[0], .36667f));
    e = mono_emitter(at(0, .5f));
    e.cone = &cone;  // the emitter faces away from the listener
    s = run(0x4, l, e, calculate_matrix | scalars);
    CHECK(close(matrix[0], .2f));
    CHECK(close(s.lpf_direct, .875f * .3f) && close(s.lpf_reverb, .75f * .3f) && close(s.reverb, .5f * .1f));
    l.cone = &cone;
    run(0x4, l, mono_emitter(at(0, 2)), calculate_matrix);
    CHECK(close(matrix[0], .5f));
    s = run(0x4, l, mono_emitter(at(180, .5f)), calculate_matrix | scalars);
    CHECK(close(matrix[0], .2f) && close(s.lpf_direct, .875f * .3f) && close(s.reverb, .5f * .1f));
    l.cone = nullptr;

    struct Case { float emitter_z, listener_z, scaler, factor; };
    for (const Case& c : {Case{100, 0, 1, .77452f}, Case{-100, 0, 1, 1.41068f}, Case{0, 100, 1, 1.29112f},
                          Case{0, -100, 1, .70888f}, Case{-500, 0, 1, 4}, Case{500, 0, 1, .5f},
                          Case{0, 500, 1, 2}, Case{-100, 0, 4, 4}, Case{-100, 0, 3.5f, 4},
                          Case{-1000, 0, 0, 1}, Case{400, 400, 1, 1}}) {
        e = mono_emitter(at(0, 10));
        e.velocity = {0, 0, c.emitter_z}; e.doppler_scaler = c.scaler;
        l.velocity = {0, 0, c.listener_z};
        s = run(0x4, l, e, calculate_doppler);
        CHECK(close(s.doppler, c.factor));
        CHECK(close(s.emitter_velocity, -c.emitter_z) && close(s.listener_velocity, -c.listener_z));
    }
    s = run(0x4, l, mono_emitter({0, 0, 0}), calculate_doppler | calculate_emitter_angle);
    CHECK(s.doppler == 1 && s.emitter_velocity == 0 && s.listener_velocity == 0 && close(s.emitter_angle, pi / 2));
    l.velocity = {};
    s = run(0x4, l, mono_emitter(at(45, 2)), calculate_emitter_angle);
    CHECK(close(s.emitter_angle, 3 * pi / 4));
    return 0;
}

static int rejected() {
    const Listener l = listener_at_origin();
    const Point point{0, 1};
    const Curve shortened{&point, 1};
    auto untouched = [&](const Emitter& e, uint32_t flags) {
        const Settings s = run(0x3f, l, e, flags);
        return s.distance == -7 && matrix[0] == 9;
    };
    Emitter e = mono_emitter(at(0, 1));
    e.curve_scaler = 0;
    CHECK(untouched(e, calculate_matrix));
    e = mono_emitter(at(0, 1)); e.channels = 0;
    CHECK(untouched(e, calculate_matrix));
    e = mono_emitter(at(0, 1)); e.channels = max_channels + 1;
    CHECK(untouched(e, calculate_matrix));
    e = mono_emitter(at(0, 1)); e.channels = 2;
    CHECK(untouched(e, calculate_matrix));  // no channel azimuths
    e = mono_emitter(at(0, 1)); e.volume = &shortened;
    CHECK(untouched(e, calculate_matrix));
    CHECK(!untouched(e, calculate_doppler));  // the unused curve isn't read
    e = mono_emitter({std::nanf(""), 0, 0});
    CHECK(untouched(e, calculate_matrix));

    BYTE handle[handle_size]{};
    e = mono_emitter(at(0, 1));
    Settings s{}; s.matrix = matrix; s.src_channels = 1; s.dst_channels = 6; s.distance = -7;
    matrix[0] = 9;
    calc(handle, &l, &e, calculate_matrix, &s);
    CHECK(s.distance == -7 && matrix[0] == 9);
    CHECK(init(0x3f, 343.5f, handle) == S_OK);
    s.dst_channels = 2;
    calc(handle, &l, &e, calculate_matrix, &s);
    CHECK(s.distance == -7 && matrix[0] == 9);
    calc(handle, nullptr, &e, calculate_matrix, &s);
    calc(handle, &l, nullptr, calculate_matrix, &s);
    calc(handle, &l, &e, calculate_matrix, nullptr);
    calc(nullptr, &l, &e, calculate_matrix, &s);
    CHECK(s.distance == -7 && matrix[0] == 9);
    return 0;
}

// Random geometry against Wine's x3daudio1_7 (FAudio). Left out, because Wine
// differs from X3DAudio.h there: listener cones, cone LPF and reverb scalers, and
// LFE source channels on layouts without an LFE speaker
static uint32_t seed = 1;
static float random(float low, float high) {
    seed = seed * 1664525u + 1013904223u;
    return low + (high - low) * float(seed >> 8) / float(0x1000000);
}
static int differential() {
    HMODULE library = LoadLibraryW(L"x3daudio1_7.dll");
    CHECK(library);
    auto native_init = reinterpret_cast<Initialize>(reinterpret_cast<uintptr_t>(GetProcAddress(library, "X3DAudioInitialize")));
    auto native_calc = reinterpret_cast<Calculate>(reinterpret_cast<uintptr_t>(GetProcAddress(library, "X3DAudioCalculate")));
    CHECK(native_init && native_calc);
    unsigned cases = 0;
    for (uint32_t mask : {0x4u, 0x3u, 0xbu, 0x107u, 0x33u, 0x3bu, 0x3fu, 0xffu, 0x60fu, 0x63fu}) {
        BYTE ours[handle_size], theirs[handle_size];
        CHECK(init(mask, 343.5f, ours) == S_OK);
        native_init(mask, 343.5f, theirs);
        uint32_t speakers = 0;
        for (uint32_t m = mask; m; m >>= 1) speakers += m & 1;
        for (int i = 0; i < 2000; ++i, ++cases) {
            const float yaw = random(0, two_pi), pitch = random(-1, 1);
            Listener l = listener_at_origin();
            l.front = {std::sin(yaw) * std::cos(pitch), std::sin(pitch), std::cos(yaw) * std::cos(pitch)};
            l.top = {-std::sin(yaw) * std::sin(pitch), std::cos(pitch), -std::cos(yaw) * std::sin(pitch)};
            l.position = {random(-2, 2), random(-2, 2), random(-2, 2)};
            l.velocity = {random(-100, 100), random(-100, 100), random(-100, 100)};
            Emitter e = mono_emitter({random(-5, 5), random(-3, 3), random(-5, 5)});
            const float turn = random(0, two_pi);
            e.front = {std::sin(turn), 0, std::cos(turn)};
            e.velocity = {random(-100, 100), random(-100, 100), random(-100, 100)};
            e.curve_scaler = random(.5f, 6); e.doppler_scaler = random(0, 1.5f);
            e.inner_radius = i % 2 ? random(0, 8) : 0;
            float azimuths[4] = {};
            if (i % 3 == 0) {
                e.channels = 2 + uint32_t(i / 3 % 3);
                e.azimuths = azimuths; e.channel_radius = random(0, 2);
                for (float& azimuth : azimuths) azimuth = random(0, two_pi - .01f);
                if ((mask & 0x8) && i % 2) azimuths[1] = two_pi;
            }
            const Cone cone{random(0, 3), random(3, two_pi), random(0, 1.5f), random(0, 1.5f), 1, 1, 1, 1};
            if (i % 5 == 0) e.cone = &cone;
            const Point points[] = {{0, random(0, 1)}, {random(.1f, .9f), random(0, 1)}, {1, random(0, 1)}};
            const Curve curve{points, 3};
            if (i % 7 == 0) e.volume = e.lfe = e.lpf_direct = e.lpf_reverb = e.reverb = &curve;
            uint32_t flags = calculate_matrix | calculate_lpf_direct | calculate_lpf_reverb | calculate_reverb |
                             calculate_doppler | calculate_emitter_angle;
            if ((mask & 0x4) && speakers > 1 && i % 4 == 1) flags |= calculate_zerocenter;
            if ((mask & 0x8) && i % 4 == 2) flags |= calculate_redirect_to_lfe;

            float a[4 * max_speakers] = {}, b[4 * max_speakers] = {};
            Settings x{}, y{};
            x.matrix = a; y.matrix = b;
            x.src_channels = y.src_channels = e.channels;
            x.dst_channels = y.dst_channels = speakers;
            calc(ours, &l, &e, flags, &x);
            native_calc(theirs, &l, &e, flags, &y);
            bool same = close(x.distance, y.distance) && close(x.doppler, y.doppler) &&
                        close(x.emitter_angle, y.emitter_angle) && close(x.lpf_direct, y.lpf_direct) &&
                        close(x.lpf_reverb, y.lpf_reverb) && close(x.reverb, y.reverb) &&
                        std::fabs(x.emitter_velocity - y.emitter_velocity) < 1e-2f &&
                        std::fabs(x.listener_velocity - y.listener_velocity) < 1e-2f;
            for (uint32_t k = 0; k < e.channels * speakers; ++k) same &= close(a[k], b[k]);
            if (!same) {
                printf("FAIL differential mask=%#x case=%d doppler %f/%f angle %f/%f\n", unsigned(mask), i,
                       x.doppler, y.doppler, x.emitter_angle, y.emitter_angle);
                for (uint32_t k = 0; k < e.channels * speakers; ++k) printf(" %f/%f", a[k], b[k]);
                puts("");
                return 1;
            }
        }
    }
    FreeLibrary(library);
    printf("X3DAUDIO differential: %u cases match\n", cases);
    return 0;
}

int main() {
    if (routes() || panning() || dsp() || rejected() || differential()) return 1;
    puts("X3DAUDIO OFFDEVICE PASS");
}
