// SPDX-License-Identifier: GPL-3.0-or-later
// PE32 x3daudio1_7 marshalling against the shared core, and the mfplat and
// physxloader refusals.
#include <cmath>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <limits>
#include "../host/x86/x86_guest.h"
#include "../host/x86/x86_x3daudio.h"
using namespace x86;
namespace core = x3daudio_core;

static int checks, failures;
#define CHECK(value) do { ++checks; if (!(value)) { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #value); } } while (0)

static uint32_t bits(float value) { uint32_t v; std::memcpy(&v, &value, 4); return v; }
static float number(uint32_t value) { float v; std::memcpy(&v, &value, 4); return v; }

int main() {
    Memory mem;
    mem.map(0x1000, 0x30000, PROT_R | PROT_W);
    mem.map(0x40000, 0x1000, PROT_R);
    ThunkTable table;
    Registry reg;
    register_x3daudio(reg);
    Cpu cpu(mem, table);
    cpu.reg[ESP] = 0x2f000;
    auto call = [&](const char* dll, const char* name, std::initializer_list<uint32_t> args) -> uint32_t {
        auto it = reg.map.find({dll, Registry::key_sym(name)});
        CHECK(it != reg.map.end());
        if (it == reg.map.end()) return 0xdeadbeefu;
        CHECK(it->second.argc == args.size());
        unsigned index = 0;
        for (uint32_t value : args) mem.w32(cpu.reg[ESP] + 4 + 4 * index++, value);
        return it->second.fn(cpu);
    };
    auto words = [&](uint32_t at, std::initializer_list<uint32_t> values) {
        for (uint32_t value : values) { mem.w32(at, value); at += 4; }
    };
    auto floats = [&](uint32_t at, std::initializer_list<float> values) {
        for (float value : values) { mem.w32(at, bits(value)); at += 4; }
    };
    auto faults = [&](auto fn) {
        try { fn(); } catch (const Fault&) { return true; }
        return false;
    };

    for (const auto* name : {"x3daudioinitialize", "x3daudiocalculate"})
        CHECK(reg.map.at({"x3daudio1_7.dll", name}).conv == Conv::Cdecl);

    const char* x3d = "x3daudio1_7.dll";
    constexpr uint32_t handle = 0x2000, listener = 0x2100, emitter = 0x2200, settings = 0x2300, matrix = 0x2400,
        azimuths = 0x2800, cone = 0x2900, curve = 0x2a00, points = 0x2a40, listener_cone = 0x2b00;
    auto initialize = [&](uint32_t mask) { return call(x3d, "X3DAudioInitialize", {mask, bits(343.5f), handle}); };
    CHECK(initialize(0x1234) == 0x80070057u && mem.r32(handle) == 0);
    CHECK(call(x3d, "X3DAudioInitialize", {0x3f, bits(343.5f), 0}) == 0x80070057u);
    CHECK(initialize(0x3f) == 0 && mem.r32(handle) == core::handle_magic && mem.r32(handle + 4) == 0x3f);

    // Listener at the origin, mono emitter to the right
    auto mono = [&] {
        floats(listener, {0, 0, 1, 0, 1, 0, 0, 0, 0, 0, 0, 0});
        mem.w32(listener + 48, 0);
        words(emitter, {0});
        floats(emitter + 4, {0, 0, 1, 0, 1, 0, 1, 0, 0, 0, 0, 0, 0, 0});
        mem.w32(emitter + 60, 1);
        floats(emitter + 64, {0});
        words(emitter + 68, {0, 0, 0, 0, 0, 0});
        floats(emitter + 92, {1, 1});
    };
    auto reset = [&](uint32_t sources) {
        words(settings, {matrix, 0, sources, 6});
        for (unsigned i = 4; i < 12; ++i) mem.w32(settings + 4 * i, bits(-7));
        for (unsigned i = 0; i < 24; ++i) mem.w32(matrix + 4 * i, bits(9));
    };
    auto calculate = [&](uint32_t flags) {
        call(x3d, "X3DAudioCalculate", {handle, listener, emitter, flags, settings});
    };
    auto untouched = [&] { return mem.r32(settings + 36) == bits(-7) && mem.r32(matrix) == bits(9); };

    mono(); reset(1); calculate(core::calculate_matrix);
    auto half = [&](uint32_t at) { return std::fabs(number(mem.r32(at)) - .5f) < 1e-5f; };
    CHECK(half(matrix + 4) && half(matrix + 20) && mem.r32(matrix) == 0);
    CHECK(mem.r32(matrix + 24) == bits(9) && number(mem.r32(settings + 36)) == 1.0f);
    CHECK(mem.r32(settings) == matrix && mem.r32(settings + 4) == 0 && mem.r32(settings + 8) == 1);
    CHECK(mem.r32(settings + 16) == bits(-7) && mem.r32(settings + 28) == bits(-7));

    // Every field at once, compared with the same scene built from host structures
    {
        const float channel_azimuths[] = {4.7f, 1.2f, core::two_pi};
        const core::Point host_points[] = {{0, .9f}, {.4f, .6f}, {1, .2f}};
        const core::Curve host_curve{host_points, 3};
        const core::Cone host_cone{1, 3, 1.2f, .4f, .8f, .3f, .7f, .2f};
        for (unsigned sources : {1u, 3u}) {
            core::Listener l{{1, 0, 0}, {0, 1, 0}, {.5f, .25f, -1}, {10, 2, 3}, &host_cone};
            core::Emitter e{};
            e.front = {0, 0, -1}; e.top = {0, 1, 0}; e.position = {2, 1, 3}; e.velocity = {-40, 5, -60};
            e.inner_radius = 6; e.inner_radius_angle = .1f; e.channels = sources; e.channel_radius = .75f;
            e.azimuths = sources > 1 ? channel_azimuths : nullptr;
            e.cone = &host_cone;
            e.volume = e.lfe = e.lpf_direct = e.lpf_reverb = e.reverb = &host_curve;
            e.curve_scaler = 8; e.doppler_scaler = 2;

            floats(listener, {1, 0, 0, 0, 1, 0, .5f, .25f, -1, 10, 2, 3});
            mem.w32(listener + 48, listener_cone);
            floats(listener_cone, {1, 3, 1.2f, .4f, .8f, .3f, .7f, .2f});
            floats(cone, {1, 3, 1.2f, .4f, .8f, .3f, .7f, .2f});
            mem.w32(emitter, cone);
            floats(emitter + 4, {0, 0, -1, 0, 1, 0, 2, 1, 3, -40, 5, -60, 6, .1f});
            mem.w32(emitter + 60, sources);
            floats(emitter + 64, {.75f});
            words(emitter + 68, {azimuths, curve, curve, curve, curve, curve});
            floats(emitter + 92, {8, 2});
            floats(azimuths, {4.7f, 1.2f, core::two_pi});
            words(curve, {points, 3});
            floats(points, {0, .9f, .4f, .6f, 1, .2f});

            constexpr uint32_t all = 0x7f | core::calculate_redirect_to_lfe;
            uint8_t host_handle[core::handle_size];
            CHECK(core::initialize(0x3f, 343.5f, host_handle) == 0);
            core::Settings expected{};
            float expected_matrix[24] = {};
            expected.matrix = expected_matrix; expected.src_channels = sources; expected.dst_channels = 6;
            CHECK(core::calculate(host_handle, &l, &e, all, &expected));

            reset(sources);
            calculate(all);
            for (unsigned i = 0; i < sources * 6; ++i) CHECK(mem.r32(matrix + 4 * i) == bits(expected_matrix[i]));
            const float want[] = {expected.lpf_direct, expected.lpf_reverb, expected.reverb, expected.doppler,
                                  expected.emitter_angle, expected.distance, expected.emitter_velocity,
                                  expected.listener_velocity};
            for (unsigned i = 0; i < 8; ++i) CHECK(mem.r32(settings + 16 + 4 * i) == bits(want[i]));
        }
    }

    // Unused pointers aren't followed
    mono(); reset(1);
    mem.w32(emitter, 0xdead0000u);
    words(emitter + 68, {0xdead0000u, 0xdead0000u, 0xdead0000u, 0xdead0000u, 0xdead0000u, 0xdead0000u});
    calculate(core::calculate_doppler);
    CHECK(number(mem.r32(settings + 28)) == 1.0f && mem.r32(matrix) == bits(9));

    // Refusals write nothing
    mono(); reset(1); mem.w32(settings, 0); calculate(core::calculate_matrix); CHECK(untouched());
    mono(); reset(1); mem.w32(settings + 12, 2); calculate(core::calculate_matrix); CHECK(untouched());
    mono(); reset(1); mem.w32(emitter + 60, 0xffffffffu); calculate(core::calculate_matrix); CHECK(untouched());
    for (uint32_t count : {0u, 1u, x3daudio_max_points + 1, 0xffffffffu}) {
        mono(); reset(1); words(curve, {points, count}); mem.w32(emitter + 72, curve);
        calculate(core::calculate_matrix); CHECK(untouched());
    }
    mono(); reset(1); mem.w32(handle, 0); calculate(core::calculate_matrix); CHECK(untouched());
    for (uint32_t mask : {0u, 0x8u, 0x7ffu, 0xffffffffu}) {  // forged in guest memory
        CHECK(initialize(0x3f) == 0);
        mem.w32(handle + 4, mask);
        mono(); reset(1); calculate(core::calculate_matrix); CHECK(untouched());
    }
    // Forged speed_of_sound, non-finite curve_scaler, and step curves
    for (float bad_speed : {0.0f, -1.0f, std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity()}) {
        CHECK(initialize(0x3f) == 0);
        mem.w32(handle + 8, bits(bad_speed));
        mono(); reset(1); calculate(core::calculate_doppler); CHECK(untouched());
    }
    {
        uint8_t bad_handle[core::handle_size] = {};
        CHECK(core::initialize(0x3f, 343.5f, bad_handle) == 0);
        core::Listener l{}; l.front = {0, 0, 1}; l.top = {0, 1, 0};
        core::Emitter e{}; e.front = {0, 0, 1}; e.top = {0, 1, 0}; e.position = {0, 0, 1};
        e.channels = 1; e.curve_scaler = std::numeric_limits<float>::infinity();
        core::Settings s{};
        CHECK(!core::calculate(bad_handle, &l, &e, core::calculate_doppler, &s));
        e.curve_scaler = 2.0f;
        const core::Point step[] = {{0.5f, 0.2f}, {0.5f, 0.9f}, {1.0f, 0.4f}};
        const core::Curve step_curve{step, 3};
        e.volume = &step_curve;
        float out[6] = {};
        s.matrix = out; s.src_channels = 1; s.dst_channels = 6;
        CHECK(core::calculate(bad_handle, &l, &e, core::calculate_matrix, &s));
        for (float v : out) CHECK(std::isfinite(v));
    }
    CHECK(initialize(0x3f) == 0);
    for (unsigned missing : {0u, 1u, 2u, 4u}) {
        uint32_t args[] = {handle, listener, emitter, core::calculate_matrix, settings};
        args[missing] = 0;
        mono(); reset(1);
        call(x3d, "X3DAudioCalculate", {args[0], args[1], args[2], args[3], args[4]});
        CHECK(untouched());
    }

    // Bad guest pointers fault before any output is written
    mono(); reset(1);
    CHECK(faults([&] { call(x3d, "X3DAudioCalculate", {handle, listener, 0xdead0000u, 1, settings}); }));
    CHECK(untouched());
    mem.w32(settings, 0x40000);  // read-only matrix
    CHECK(faults([&] { calculate(core::calculate_matrix); }));
    CHECK(mem.r32(settings + 36) == bits(-7));

    const char* mf = "mfplat.dll";
    constexpr uint32_t out = 0x3000;
    mem.w32(out, 0x1234); CHECK(call(mf, "MFCreateAlignedMemoryBuffer", {64, 15, out}) == 0x80004001u && !mem.r32(out));
    mem.w32(out, 0x1234); CHECK(call(mf, "MFCreateMediaType", {out}) == 0x80004001u && !mem.r32(out));
    mem.w32(out, 0x1234); CHECK(call(mf, "MFCreateSample", {out}) == 0x80004001u && !mem.r32(out));
    CHECK(call(mf, "MFCreateAlignedMemoryBuffer", {64, 15, 0}) == 0x80004003u);
    CHECK(call(mf, "MFCreateMediaType", {0}) == 0x80004003u && call(mf, "MFCreateSample", {0}) == 0x80004003u);
    CHECK(call(mf, "MFStartup", {0x20070, 0}) == 0x80004001u);
    CHECK(call(mf, "MFShutdown", {}) == 0xC00D36B0u);
    CHECK(reg.map.at({mf, "mfcreatesample"}).conv == Conv::Stdcall);

    const char* physx = "physxloader.dll";
    mem.w32(out, 0); CHECK(call(physx, "NxCreatePhysicsSDK", {0x02080400, 0, 0, 0, out}) == 0 && mem.r32(out) == 1);
    CHECK(call(physx, "NxCreatePhysicsSDK", {0x02080400, 0, 0, 0, 0}) == 0);
    CHECK(call(physx, "NxGetUtilLib", {}) == 0);
    CHECK(reg.map.at({physx, "nxcreatephysicssdk"}).conv == Conv::Cdecl);

    std::printf("x86-x3daudio: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
