// SPDX-License-Identifier: GPL-3.0-or-later
// XAudio2 2.0 to 2.7 COM stand-in for PE32 guests (issue #574).
//
// There is no audio device behind this. CoCreateInstance hands out an IXAudio2 engine for every XAudio2 2.0 to 2.7
// release and debug class. Each engine serves the vtable of its own version, taken from the XAUDIO2_VER <= 7 branches
// of Wine's xaudio2.idl:
//  - voice interfaces have 17 slots before 2.4 and 19 from 2.4 on (filter output methods)
//  - source voices gain SetSourceSampleRate from 2.4 on
//  - GetPerformanceData is 60 bytes in 2.0 to 2.2 and 64 bytes from 2.3 on
//  - CreateMasteringVoice takes a device index where later versions take a device id
// Voice interfaces have no IUnknown. Slots 0, 1 and 2 are GetVoiceDetails, SetOutputVoices and SetEffectChain.
//
// The null renderer does no processing:
//  - SubmitSourceBuffer consumes the buffer at once. GetState then reports BuffersQueued 0, and SamplesPlayed grows by
//    AudioBytes / nBlockAlign, which is the frame count for PCM. Voice callbacks are accepted and never called.
//  - Start, Stop, FlushSourceBuffers, Discontinuity, ExitLoop, StartEngine and CommitChanges return S_OK.
//  - Volume and frequency ratio are stored and read back. The output matrix is validated and reads back as zeros.
//  - Effect, filter, send and channel volume setters return E_NOTIMPL. Their getters report the default values.
//  - GetPerformanceData reports zero counters.
//  - The one device is "default": 48 kHz, 2 channels, 16-bit PCM. Zero channels or zero rate picks those values.
//
// Every slot is bound with its exact stdcall stack-dword count (this included), so a refused call keeps ESP balanced.
// At most 16 engines are alive at once, 256 voices per engine, and 4096 voices in total. The total counts voices whose
// engine was already released. Past a cap, creation returns E_OUTOFMEMORY.
// Every XAudio2 failure zeroes the out pointer when it is writable. A class this file does not serve returns
// REGDB_E_CLASSNOTREG and also zeroes its out pointer, as CoCreateInstance does on failure.
#pragma once
#include <atomic>
#include <cstdint>
#include <cstring>
#include <functional>
#include <memory>
#include <vector>
#include "x86com.h"

namespace x86 {
namespace xaudio2 {

// A GUID in memory order: Data1 to Data3 little endian, Data4 as written
struct Guid { uint8_t bytes[16]; };

constexpr uint8_t hex_digit(char c) {
    return c <= '9' ? static_cast<uint8_t>(c - '0') : static_cast<uint8_t>((c | 0x20) - 'a' + 10);
}

// Parses the text form at compile time, so each GUID below reads exactly as the IDL writes it
constexpr Guid guid(const char* text) {
    uint8_t text_order[16] = {};
    int digits = 0;
    for (int i = 0; text[i] != '\0'; ++i) {
        if (text[i] == '-') continue;
        const int byte = digits / 2;
        const uint8_t nibble = hex_digit(text[i]);
        text_order[byte] = static_cast<uint8_t>(digits % 2 == 0 ? nibble << 4 : text_order[byte] | nibble);
        ++digits;
    }
    Guid g{};
    for (int i = 0; i < 4; ++i) g.bytes[i] = text_order[3 - i];
    g.bytes[4] = text_order[5];
    g.bytes[5] = text_order[4];
    g.bytes[6] = text_order[7];
    g.bytes[7] = text_order[6];
    for (int i = 8; i < 16; ++i) g.bytes[i] = text_order[i];
    return g;
}

inline constexpr Guid iid_unknown = guid("00000000-0000-0000-c000-000000000046");
inline constexpr Guid iid_xaudio2 = guid("8bcf1f58-9fe7-4583-8ac6-e2adc465c8bb");
inline constexpr Guid pcm_subformat = guid("00000001-0000-0010-8000-00aa00389b71");

// Release and debug classes of XAudio2 2.0 to 2.7, indexed by minor version (XAUDIO2_VER in the IDL)
inline constexpr unsigned versions = 8;
inline constexpr Guid release_clsid[versions] = {
    guid("fac23f48-31f5-45a8-b49b-5225d61401aa"),
    guid("e21a7345-eb21-468e-be50-804db97cf708"),
    guid("b802058a-464a-42db-bc10-b650d6f2586a"),
    guid("4c5e637a-16c7-4de3-9c46-5ed22181962d"),
    guid("03219e78-5bc3-44d1-b92e-f63d89cc6526"),
    guid("4c9b6dde-6809-46e6-a278-9b6a97588670"),
    guid("3eda9b49-2085-498b-9bb2-39a6778493de"),
    guid("5a508685-a254-4fba-9b82-9a24b00306af"),
};
inline constexpr Guid debug_clsid[versions] = {
    guid("fac23f48-31f5-45a8-b49b-5225d61401db"),
    guid("f7a76c21-53d4-46bb-ac53-8b459cae46bd"),
    guid("97dfb7e7-5161-4015-87a9-c79e6a1952cc"),
    guid("ef0aa05d-8075-4e5d-bead-45be0c3ccbb3"),
    guid("4256535c-1ea4-4d4b-8ad5-f9db762eca9e"),
    guid("715bdd1a-aa82-436b-b0fa-6acea39bd0a1"),
    guid("47199894-7cc2-444d-9873-ced2562cc60e"),
    guid("db05ea35-0329-4d4b-a53a-6dead03d3852"),
};

inline constexpr uint32_t s_ok = 0u;
inline constexpr uint32_t e_pointer = 0x80004003u, e_nointerface = 0x80004002u, e_notimpl = 0x80004001u;
inline constexpr uint32_t e_invalidarg = 0x80070057u, e_outofmemory = 0x8007000Eu;
inline constexpr uint32_t class_not_registered = 0x80040154u, no_aggregation = 0x80040110u;
inline constexpr uint32_t invalid_call = 0x88960001u;  // XAUDIO2_E_INVALID_CALL

inline constexpr unsigned max_engines = 16, max_voices = 256, max_channels = 64;
inline constexpr unsigned min_rate = 1000, max_rate = 200000, default_rate = 48000, default_channels = 2;
inline constexpr float min_freq_ratio = 1.0f / 1024.0f, max_freq_ratio = 1024.0f, max_volume = 16777216.0f;
inline constexpr uint32_t max_buffer_bytes = 0x80000000u;
inline constexpr uint32_t device_details_size = 1068, voice_details_size = 12, voice_state_size = 16;
inline constexpr uint32_t buffer_size = 36, format_size = 18, perf_size_v2 = 60, perf_size = 64;
inline constexpr uint32_t global_default_role = 0xFu, wave_format_extensible = 0xFFFEu;

// Guest memory checks. Every pointer is checked before use, and a range past 4 GiB is refused.
inline bool readable(Memory& mem, uint32_t addr, uint64_t size) {
    return addr != 0 && size != 0 && static_cast<uint64_t>(addr) + size <= 0x100000000ull &&
           mem.range_accessible(addr, static_cast<uint32_t>(size), PROT_R);
}
inline bool writable(Memory& mem, uint32_t addr, uint64_t size) {
    return addr != 0 && size != 0 && static_cast<uint64_t>(addr) + size <= 0x100000000ull &&
           mem.range_accessible(addr, static_cast<uint32_t>(size), PROT_W);
}
inline bool read_guid(Memory& mem, uint32_t addr, uint8_t* out) {
    if (!readable(mem, addr, 16)) return false;
    const auto bytes = mem.read_bytes(addr, 16);
    std::memcpy(out, bytes.data(), 16);
    return true;
}
inline bool same_guid(const uint8_t* value, const Guid& expected) { return std::memcmp(value, expected.bytes, 16) == 0; }
inline void store(Memory& mem, uint32_t at, const std::vector<uint8_t>& bytes) {
    mem.write_bytes(at, bytes.data(), static_cast<uint32_t>(bytes.size()));
}

// Little endian fields of a byte image
inline void put_le(std::vector<uint8_t>& out, size_t at, uint64_t value, unsigned bytes) {
    for (unsigned i = 0; i < bytes; ++i) out[at + i] = static_cast<uint8_t>(value >> (8 * i));
}
inline uint32_t get_le(const std::vector<uint8_t>& in, size_t at, unsigned bytes) {
    uint32_t value = 0;
    for (unsigned i = 0; i < bytes; ++i) value |= static_cast<uint32_t>(in[at + i]) << (8 * i);
    return value;
}
inline void put_text(std::vector<uint8_t>& out, size_t at, const char* text) {
    for (size_t i = 0; text[i] != '\0'; ++i) put_le(out, at + 2 * i, static_cast<uint8_t>(text[i]), 2);
}
inline std::vector<uint8_t> zeros(uint64_t n) { return std::vector<uint8_t>(static_cast<size_t>(n), 0); }
inline uint32_t float_bits(float value) {
    uint32_t bits;
    std::memcpy(&bits, &value, sizeof bits);
    return bits;
}
inline float bits_float(uint32_t bits) {
    float value;
    std::memcpy(&value, &bits, sizeof value);
    return value;
}
inline bool valid_channels(uint32_t n) { return n >= 1 && n <= max_channels; }
inline bool valid_rate(uint32_t rate) { return rate >= min_rate && rate <= max_rate; }

// Live object counts for the caps and the teardown check. Process wide, like the engine count in x86_xact.h.
inline std::atomic<unsigned>& live_engine_count() { static std::atomic<unsigned> n{0}; return n; }
inline std::atomic<unsigned>& live_voice_count() { static std::atomic<unsigned> n{0}; return n; }
inline unsigned live_engines() { return live_engine_count().load(); }
inline unsigned live_voices() { return live_voice_count().load(); }

// Voices charged to one engine. Each voice holds the charge, so a released engine keeps counting its voices until they
// are destroyed. A new engine starts at zero, which is why make_voice also checks the total.
struct Charge { unsigned voices = 0; };

struct Engine {
    explicit Engine(unsigned minor_version) : minor(minor_version), charge(std::make_shared<Charge>()) { ++live_engine_count(); }
    ~Engine() { --live_engine_count(); }
    Engine(const Engine&) = delete;
    Engine& operator=(const Engine&) = delete;
    unsigned minor;
    std::shared_ptr<Charge> charge;
};

struct Voice {
    explicit Voice(std::shared_ptr<Charge> owner) : charge(std::move(owner)) { ++charge->voices; ++live_voice_count(); }
    ~Voice() { --charge->voices; --live_voice_count(); }
    Voice(const Voice&) = delete;
    Voice& operator=(const Voice&) = delete;
    std::shared_ptr<Charge> charge;
    uint32_t creation_flags = 0;
    uint32_t channels = 0;
    uint32_t sample_rate = 0;
    uint32_t block_align = 0;  // bytes per frame, source voices only
    float max_ratio = 0.0f;
    float ratio = 1.0f;
    float volume = 1.0f;
    uint64_t samples_played = 0;
};

inline Engine& engine_of(Proxy& p) { return *static_cast<Engine*>(p.host); }
inline Voice& voice_of(Proxy& p) { return *static_cast<Voice*>(p.host); }

inline uint32_t wrap_engine(ComSpace& space, Cpu& cpu, Engine* engine) {
    return space.create(cpu, "IXAudio2", engine, [] {}, [engine] { delete engine; });
}

enum class Kind { source, submix, mastering };

// Voice interface for a minor version. Versions 2.0 to 2.3 use the pre-2.4 layout.
inline const char* voice_iface(unsigned minor, Kind kind) {
    const bool modern = minor >= 4;
    switch (kind) {
        case Kind::source: return modern ? "IXAudio2SourceVoice" : "IXAudio2SourceVoice.pre24";
        case Kind::submix: return modern ? "IXAudio2SubmixVoice" : "IXAudio2SubmixVoice.pre24";
        case Kind::mastering: break;
    }
    return modern ? "IXAudio2MasteringVoice" : "IXAudio2MasteringVoice.pre24";
}

struct VoiceSpec {
    Kind kind;
    uint32_t channels;
    uint32_t sample_rate;
    uint32_t flags;
    uint32_t block_align;
    float max_ratio;
};

// Hands out a voice owned by its proxy. The caller has zeroed the out pointer.
inline uint32_t publish_voice(ComSpace& space, Cpu& cpu, uint32_t out, const char* iface, std::unique_ptr<Voice> voice) {
    Voice* raw = voice.get();
    const uint32_t guest = space.create(cpu, iface, raw, [] {}, [raw] { delete raw; });
    voice.release();
    cpu.mem.w32(out, guest);
    return s_ok;
}

inline uint32_t make_voice(Proxy& p, Cpu& c, uint32_t out, const VoiceSpec& spec) {
    Engine& engine = engine_of(p);
    if (engine.charge->voices >= max_voices || live_voices() >= max_engines * max_voices) return e_outofmemory;
    auto voice = std::make_unique<Voice>(engine.charge);
    voice->creation_flags = spec.flags;
    voice->channels = spec.channels;
    voice->sample_rate = spec.sample_rate;
    voice->block_align = spec.block_align;
    voice->max_ratio = spec.max_ratio;
    return publish_voice(*p.space, c, out, voice_iface(engine.minor, spec.kind), std::move(voice));
}

// Shared handlers
inline uint32_t refuse(Proxy&, Cpu&) { return e_notimpl; }

// IXAudio2 (16 slots)

inline uint32_t engine_query_interface(Proxy& p, Cpu& c) {
    const uint32_t out = c.arg(2);
    if (!writable(c.mem, out, 4)) return e_pointer;
    c.mem.w32(out, 0);
    uint8_t iid[16];
    if (!read_guid(c.mem, c.arg(1), iid)) return e_pointer;
    if (!same_guid(iid, iid_unknown) && !same_guid(iid, iid_xaudio2)) return e_nointerface;
    c.mem.w32(out, wrap_engine(*p.space, c, &engine_of(p)));  // create() dedupes: the same engine, one more reference
    return s_ok;
}

// GetDeviceCount(this, pCount)
inline uint32_t get_device_count(Proxy&, Cpu& c) {
    const uint32_t out = c.arg(1);
    if (!writable(c.mem, out, 4)) return e_invalidarg;
    c.mem.w32(out, 1);
    return s_ok;
}

// GetDeviceDetails(this, index, pDetails). The 32-bit XAUDIO2_DEVICE_DETAILS is 1068 bytes:
// DeviceID at 0, DisplayName at 512, Role at 1024, and a WAVEFORMATEXTENSIBLE OutputFormat at 1028.
inline uint32_t get_device_details(Proxy&, Cpu& c) {
    if (c.arg(1) != 0) return invalid_call;
    const uint32_t out = c.arg(2);
    if (!writable(c.mem, out, device_details_size)) return e_invalidarg;
    std::vector<uint8_t> d(device_details_size, 0);
    put_text(d, 0, "default");
    put_text(d, 512, "Default audio device");
    put_le(d, 1024, global_default_role, 4);
    put_le(d, 1028, wave_format_extensible, 2);
    put_le(d, 1030, default_channels, 2);
    put_le(d, 1032, default_rate, 4);
    put_le(d, 1036, default_rate * 4, 4);
    put_le(d, 1040, 4, 2);
    put_le(d, 1042, 16, 2);
    put_le(d, 1044, 22, 2);
    put_le(d, 1046, 16, 2);
    put_le(d, 1048, 0x3, 4);
    std::memcpy(d.data() + 1052, pcm_subformat.bytes, 16);
    store(c.mem, out, d);
    return s_ok;
}

// Initialize(this, flags, processor)
inline uint32_t initialize(Proxy&, Cpu&) { return s_ok; }

// RegisterForCallbacks(this, pCallback): engine callbacks never fire, so only a null pointer is refused
inline uint32_t register_for_callbacks(Proxy&, Cpu& c) { return c.arg(1) != 0 ? s_ok : e_invalidarg; }

inline uint32_t unregister_for_callbacks(Proxy&, Cpu&) { return 0; }

// CreateSourceVoice(this, ppSourceVoice, pSourceFormat, Flags, MaxFrequencyRatio, pCallback, pSendList, pEffectChain)
inline uint32_t create_source_voice(Proxy& p, Cpu& c) {
    const uint32_t out = c.arg(1);
    if (!writable(c.mem, out, 4)) return e_invalidarg;
    c.mem.w32(out, 0);
    if (!readable(c.mem, c.arg(2), format_size)) return e_invalidarg;
    const auto format = c.mem.read_bytes(c.arg(2), format_size);
    const uint32_t channels = get_le(format, 2, 2);
    const uint32_t rate = get_le(format, 4, 4);
    const uint32_t block = get_le(format, 12, 2);
    const float max_ratio = bits_float(c.arg(4));
    if (!valid_channels(channels) || !valid_rate(rate) || block == 0) return e_invalidarg;
    if (!(max_ratio >= min_freq_ratio && max_ratio <= max_freq_ratio)) return e_invalidarg;
    return make_voice(p, c, out, VoiceSpec{Kind::source, channels, rate, c.arg(3), block, max_ratio});
}

// CreateSubmixVoice(this, ppSubmixVoice, InputChannels, InputSampleRate, Flags, ProcessingStage, pSendList, pEffectChain)
inline uint32_t create_submix_voice(Proxy& p, Cpu& c) {
    const uint32_t out = c.arg(1);
    if (!writable(c.mem, out, 4)) return e_invalidarg;
    c.mem.w32(out, 0);
    if (!valid_channels(c.arg(2)) || !valid_rate(c.arg(3))) return e_invalidarg;
    return make_voice(p, c, out, VoiceSpec{Kind::submix, c.arg(2), c.arg(3), c.arg(4), 0, 0.0f});
}

// CreateMasteringVoice(this, ppMasteringVoice, InputChannels, InputSampleRate, Flags, index, pEffectChain).
// Zero channels or zero rate takes the default device format. Only device index 0 exists.
inline uint32_t create_mastering_voice(Proxy& p, Cpu& c) {
    const uint32_t out = c.arg(1);
    if (!writable(c.mem, out, 4)) return e_invalidarg;
    c.mem.w32(out, 0);
    if (c.arg(5) != 0) return invalid_call;
    const uint32_t channels = c.arg(2) != 0 ? c.arg(2) : default_channels;
    const uint32_t rate = c.arg(3) != 0 ? c.arg(3) : default_rate;
    if (!valid_channels(channels) || !valid_rate(rate)) return e_invalidarg;
    return make_voice(p, c, out, VoiceSpec{Kind::mastering, channels, rate, c.arg(4), 0, 0.0f});
}

inline uint32_t start_engine(Proxy&, Cpu&) { return s_ok; }
inline uint32_t stop_engine(Proxy&, Cpu&) { return 0; }
inline uint32_t commit_changes(Proxy&, Cpu&) { return s_ok; }

// GetPerformanceData(this, pPerfData): the null renderer processes nothing, so every counter is zero
inline uint32_t get_performance_data(Proxy& p, Cpu& c) {
    const uint32_t size = engine_of(p).minor <= 2 ? perf_size_v2 : perf_size;
    if (writable(c.mem, c.arg(1), size)) store(c.mem, c.arg(1), zeros(size));
    return 0;
}

inline uint32_t set_debug_configuration(Proxy&, Cpu&) { return 0; }

// Voice methods shared by every voice interface

// GetVoiceDetails(this, pVoiceDetails): CreationFlags, InputChannels and InputSampleRate, 12 bytes
inline uint32_t get_voice_details(Proxy& p, Cpu& c) {
    const uint32_t out = c.arg(1);
    if (!writable(c.mem, out, voice_details_size)) return 0;
    const Voice& v = voice_of(p);
    std::vector<uint8_t> d(voice_details_size, 0);
    put_le(d, 0, v.creation_flags, 4);
    put_le(d, 4, v.channels, 4);
    put_le(d, 8, v.sample_rate, 4);
    store(c.mem, out, d);
    return 0;
}

inline uint32_t get_effect_state(Proxy&, Cpu& c) {  // GetEffectState(this, EffectIndex, pEnabled): no effects, so FALSE
    if (writable(c.mem, c.arg(2), 4)) c.mem.w32(c.arg(2), 0);
    return 0;
}

// Writes the default XAUDIO2_FILTER_PARAMETERS: LowPassFilter, frequency 1.0, OneOverQ 1.0
inline void store_default_filter(Memory& mem, uint32_t at) {
    std::vector<uint8_t> d(12, 0);
    put_le(d, 4, float_bits(1.0f), 4);
    put_le(d, 8, float_bits(1.0f), 4);
    store(mem, at, d);
}
inline uint32_t get_filter_parameters(Proxy&, Cpu& c) {  // GetFilterParameters(this, pParameters)
    if (writable(c.mem, c.arg(1), 12)) store_default_filter(c.mem, c.arg(1));
    return 0;
}
inline uint32_t get_output_filter_parameters(Proxy&, Cpu& c) {  // GetOutputFilterParameters(this, pDest, pParameters)
    if (writable(c.mem, c.arg(2), 12)) store_default_filter(c.mem, c.arg(2));
    return 0;
}

inline uint32_t set_volume(Proxy& p, Cpu& c) {  // SetVolume(this, Volume, OperationSet)
    const float volume = bits_float(c.arg(1));
    if (!(volume >= 0.0f && volume <= max_volume)) return e_invalidarg;
    voice_of(p).volume = volume;
    return s_ok;
}
inline uint32_t get_volume(Proxy& p, Cpu& c) {  // GetVolume(this, pVolume)
    if (writable(c.mem, c.arg(1), 4)) c.mem.w32(c.arg(1), float_bits(voice_of(p).volume));
    return 0;
}

// GetChannelVolumes(this, Channels, pVolumes): channel volumes are never changed from their default of 1.0
inline uint32_t get_channel_volumes(Proxy&, Cpu& c) {
    const uint32_t channels = c.arg(1);
    if (!valid_channels(channels) || !writable(c.mem, c.arg(2), static_cast<uint64_t>(channels) * 4)) return 0;
    std::vector<uint8_t> d(static_cast<size_t>(channels) * 4, 0);
    for (uint32_t i = 0; i < channels; ++i) put_le(d, 4 * static_cast<size_t>(i), float_bits(1.0f), 4);
    store(c.mem, c.arg(2), d);
    return 0;
}

// SetOutputMatrix(this, pDestinationVoice, SourceChannels, DestinationChannels, pLevelMatrix, OperationSet).
// The matrix is validated and dropped.
inline uint32_t set_output_matrix(Proxy&, Cpu& c) {
    const uint32_t src = c.arg(2), dst = c.arg(3), matrix = c.arg(4);
    if (!valid_channels(src) || !valid_channels(dst)) return e_invalidarg;
    if (!readable(c.mem, matrix, static_cast<uint64_t>(src) * dst * 4)) return e_invalidarg;
    return s_ok;
}
// GetOutputMatrix(this, pDestinationVoice, SourceChannels, DestinationChannels, pLevelMatrix): reads back as zeros
inline uint32_t get_output_matrix(Proxy&, Cpu& c) {
    const uint32_t src = c.arg(2), dst = c.arg(3), matrix = c.arg(4);
    if (!valid_channels(src) || !valid_channels(dst)) return 0;
    const uint64_t size = static_cast<uint64_t>(src) * dst * 4;
    if (writable(c.mem, matrix, size)) store(c.mem, matrix, zeros(size));
    return 0;
}

// DestroyVoice(this): the voice proxy holds the only reference, so this frees the voice
inline uint32_t destroy_voice(Proxy& p, Cpu&) {
    p.space->guest_release(p);
    return s_ok;
}

// Source voice methods

inline uint32_t submit_source_buffer(Proxy& p, Cpu& c) {  // SubmitSourceBuffer(this, pBuffer, pBufferWMA)
    const uint32_t buffer = c.arg(1);
    if (!readable(c.mem, buffer, buffer_size)) return e_invalidarg;
    if (c.arg(2) != 0) return invalid_call;  // WMA packet tables need a WMA voice
    const auto b = c.mem.read_bytes(buffer, buffer_size);
    const uint32_t bytes = get_le(b, 4, 4);
    const uint32_t data = get_le(b, 8, 4);
    Voice& v = voice_of(p);
    if (bytes == 0 || bytes > max_buffer_bytes || bytes % v.block_align != 0) return invalid_call;
    if (!readable(c.mem, data, bytes)) return e_invalidarg;
    v.samples_played += bytes / v.block_align;
    return s_ok;
}

// GetState(this, pVoiceState): nothing is ever queued, and BuffersQueued and pCurrentBufferContext stay zero
inline uint32_t get_state(Proxy& p, Cpu& c) {
    if (!writable(c.mem, c.arg(1), voice_state_size)) return 0;
    std::vector<uint8_t> s(voice_state_size, 0);
    put_le(s, 8, voice_of(p).samples_played, 8);
    store(c.mem, c.arg(1), s);
    return 0;
}

inline uint32_t set_frequency_ratio(Proxy& p, Cpu& c) {  // SetFrequencyRatio(this, Ratio, OperationSet)
    const float ratio = bits_float(c.arg(1));
    Voice& v = voice_of(p);
    if (!(ratio >= min_freq_ratio && ratio <= v.max_ratio)) return e_invalidarg;
    v.ratio = ratio;
    return s_ok;
}
inline uint32_t get_frequency_ratio(Proxy& p, Cpu& c) {  // GetFrequencyRatio(this, pRatio)
    if (writable(c.mem, c.arg(1), 4)) c.mem.w32(c.arg(1), float_bits(voice_of(p).ratio));
    return 0;
}

// Binding. Bind keeps the slot order in one place: each call takes the next slot.
inline void bind_iface(ComSpace& space, const char* iface, unsigned slots) {
    if (!space.ifaces.count(iface)) space.interface_(iface, slots);  // keeps an already built vtable on a second call
}

// Dispatch finds a proxy by its guest this pointer alone, so a slot of one interface can run on a proxy of another.
// Every slot checks the proxy's interface first and refuses a mismatch before it reads p.host. Void slots also get
// XAUDIO2_E_INVALID_CALL, which their callers ignore.
struct Bind {
    ComSpace& space;
    const char* iface;
    unsigned next;
    void operator()(unsigned argc, Marshaller fn) {
        const char* name = iface;
        space.method(iface, next++, argc, [name, fn](Proxy& p, Cpu& c) -> uint32_t {
            if (std::strcmp(p.iface, name) != 0) return invalid_call;
            return fn(p, c);
        });
    }
};

inline void bind_engine(ComSpace& space) {
    bind_iface(space, "IXAudio2", 16);
    Bind m{space, "IXAudio2", 0};
    m(3, [](Proxy& p, Cpu& c) { return engine_query_interface(p, c); });
    m(1, [](Proxy& p, Cpu&) -> uint32_t { return ++p.guest_refs; });
    m(1, [](Proxy& p, Cpu&) -> uint32_t { return p.space->guest_release(p); });
    m(2, get_device_count);
    m(3, get_device_details);
    m(3, initialize);
    m(2, register_for_callbacks);
    m(2, unregister_for_callbacks);
    m(8, create_source_voice);
    m(8, create_submix_voice);
    m(7, create_mastering_voice);
    m(1, start_engine);
    m(1, stop_engine);
    m(2, commit_changes);
    m(2, get_performance_data);
    m(3, set_debug_configuration);
}

// Voice interface. Slots 0 to 18 are the IXAudio2Voice methods. Modern (2.4 and up) adds the filter output pair,
// and a source voice adds its own methods after them, with SetSourceSampleRate only from 2.4 on.
inline void bind_voice(ComSpace& space, const char* iface, bool modern, bool source) {
    const unsigned slots = (modern ? 19u : 17u) + (source ? (modern ? 10u : 9u) : 0u);
    bind_iface(space, iface, slots);
    Bind m{space, iface, 0};
    m(2, get_voice_details);
    m(2, refuse);                 // SetOutputVoices
    m(2, refuse);                 // SetEffectChain
    m(3, refuse);                 // EnableEffect
    m(3, refuse);                 // DisableEffect
    m(3, get_effect_state);
    m(5, refuse);                 // SetEffectParameters
    m(4, refuse);                 // GetEffectParameters
    m(3, refuse);                 // SetFilterParameters
    m(2, get_filter_parameters);
    if (modern) {
        m(4, refuse);             // SetOutputFilterParameters
        m(3, get_output_filter_parameters);
    }
    m(3, set_volume);
    m(2, get_volume);
    m(4, refuse);                 // SetChannelVolumes
    m(3, get_channel_volumes);
    m(6, set_output_matrix);
    m(5, get_output_matrix);
    m(1, destroy_voice);
    if (!source) return;
    m(3, [](Proxy&, Cpu&) -> uint32_t { return s_ok; });  // Start
    m(3, [](Proxy&, Cpu&) -> uint32_t { return s_ok; });  // Stop
    m(3, submit_source_buffer);
    m(1, [](Proxy&, Cpu&) -> uint32_t { return s_ok; });  // FlushSourceBuffers
    m(1, [](Proxy&, Cpu&) -> uint32_t { return s_ok; });  // Discontinuity
    m(2, [](Proxy&, Cpu&) -> uint32_t { return s_ok; });  // ExitLoop
    m(2, get_state);
    m(3, set_frequency_ratio);
    m(2, get_frequency_ratio);
    if (modern) m(2, refuse);  // SetSourceSampleRate
}

inline void register_com(ComSpace& space) {
    bind_engine(space);
    bind_voice(space, "IXAudio2SourceVoice", true, true);
    bind_voice(space, "IXAudio2SourceVoice.pre24", false, true);
    bind_voice(space, "IXAudio2SubmixVoice", true, false);
    bind_voice(space, "IXAudio2SubmixVoice.pre24", false, false);
    bind_voice(space, "IXAudio2MasteringVoice", true, false);
    bind_voice(space, "IXAudio2MasteringVoice.pre24", false, false);
}

// Returns the XAudio2 version of a release or debug class
inline bool class_version(const uint8_t* clsid, unsigned& minor) {
    for (unsigned v = 0; v < versions; ++v) {
        if (same_guid(clsid, release_clsid[v]) || same_guid(clsid, debug_clsid[v])) {
            minor = v;
            return true;
        }
    }
    return false;
}

// CoCreateInstance(rclsid, pUnkOuter, dwClsContext, riid, ppv). A class this file does not serve returns
// REGDB_E_CLASSNOTREG, so the caller can try its next route.
inline uint32_t cocreate(ComSpace& space, Cpu& cpu) {
    const uint32_t out = cpu.arg(4);
    uint8_t clsid[16];
    unsigned minor = 0;
    if (!read_guid(cpu.mem, cpu.arg(0), clsid) || !class_version(clsid, minor)) {
        if (writable(cpu.mem, out, 4)) cpu.mem.w32(out, 0);
        return class_not_registered;
    }
    if (!writable(cpu.mem, out, 4)) return e_pointer;
    cpu.mem.w32(out, 0);
    if (cpu.arg(1) != 0) return no_aggregation;
    uint8_t iid[16];
    if (!read_guid(cpu.mem, cpu.arg(3), iid)) return e_pointer;
    if (!same_guid(iid, iid_unknown) && !same_guid(iid, iid_xaudio2)) return e_nointerface;
    if (live_engines() >= max_engines) return e_outofmemory;
    auto engine = std::make_unique<Engine>(minor);
    const uint32_t guest = wrap_engine(space, cpu, engine.get());
    engine.release();  // the proxy owns it now and deletes it at the last Release
    cpu.mem.w32(out, guest);
    return s_ok;
}

}  // namespace xaudio2
}  // namespace x86
