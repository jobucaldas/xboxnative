// SPDX-License-Identifier: GPL-3.0-or-later
// XAudio2 2.0-2.7 COM stand-in (host/x86/x86_xaudio2.h, issue #574): class and IID dispatch for every release and debug
// class, the IXAudio2 and voice vtables (slot order, stdcall argument counts, ESP balance), the device report, the silent
// null renderer, the engine and voice caps, and leak-free teardown. Every call runs from generated guest code that
// records ESP, so a wrong argument count shows up as a changed ESP.
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <vector>
#include "../host/x86/x86_guest.h"
#include "../host/x86/x86_xaudio2.h"
using namespace x86;
namespace xa = x86::xaudio2;

static int checks, failures;
#define CHECK(value) do { ++checks; if (!(value)) { ++failures; std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #value); } } while (0)

// Stdcall stack dwords per slot, this included, from the XAUDIO2_VER <= 7 declarations in Wine's xaudio2.idl
static const unsigned engine_argc[16] = {3, 1, 1, 2, 3, 3, 2, 2, 8, 8, 7, 1, 1, 2, 2, 3};
static const unsigned voice_base_modern[19] = {2, 2, 2, 3, 3, 3, 5, 4, 3, 2, 4, 3, 3, 2, 4, 3, 6, 5, 1};
static const unsigned voice_base_legacy[17] = {2, 2, 2, 3, 3, 3, 5, 4, 3, 2, 3, 2, 4, 3, 6, 5, 1};
static const unsigned source_modern[10] = {3, 3, 3, 1, 1, 2, 2, 3, 2, 2};
static const unsigned source_legacy[9] = {3, 3, 3, 1, 1, 2, 2, 3, 2};

template <size_t N> static std::vector<unsigned> vec(const unsigned (&a)[N]) { return std::vector<unsigned>(a, a + N); }
static std::vector<unsigned> join(std::vector<unsigned> a, const std::vector<unsigned>& b) {
    a.insert(a.end(), b.begin(), b.end());
    return a;
}

static void expect_layout(ComSpace& com, const char* iface, const std::vector<unsigned>& argc) {
    const ComSpace::Iface& layout = com.by_name(iface);
    CHECK(layout.slots == argc.size() && layout.methods.size() == argc.size());
    for (unsigned s = 0; s < argc.size(); ++s) CHECK(layout.methods.count(s) == 1 && layout.methods.at(s).argc == argc[s]);
}

int main() {
    constexpr uint32_t code_at = 0x40000, esp_before = 0x4300, esp_after = 0x4304;
    constexpr uint32_t clsid_at = 0x4400, iid_at = 0x4420, out_at = 0x4440, scratch = 0x4460;
    constexpr uint32_t format_at = 0x4500, det_at = 0x4600, buffer_at = 0x4700, state_at = 0x4800;
    constexpr uint32_t matrix_at = 0x4900, float_at = 0x4A00, perf_at = 0x4B00, data_at = 0x9000;
    constexpr uint32_t read_only = 0x50000, unmapped = 0x70000000u;
    constexpr uint32_t hr_pointer = 0x80004003u, hr_nointerface = 0x80004002u, hr_notimpl = 0x80004001u;
    constexpr uint32_t hr_invalid = 0x80070057u, hr_nomem = 0x8007000Eu, hr_noclass = 0x80040154u, hr_noagg = 0x80040110u;
    constexpr uint32_t hr_call = 0x88960001u;
    constexpr uint32_t sentinel = 0xdeadbeefu;

    Memory mem; mem.map(0x1000, 0x30000, PROT_R | PROT_W); mem.map(TEB_ADDR, 0x1000, PROT_R | PROT_W);
    mem.map(code_at, 0x1000, PROT_R | PROT_W | PROT_X);
    mem.map(read_only, 0x1000, PROT_R);  // readable, not writable
    ThunkTable table; Host host; Cpu cpu(mem, table); cpu.reg[ESP] = 0x2f000;
    map_thunk_page(mem, table);
    const uint32_t stack_top = cpu.reg[ESP];
    xa::register_com(host.com);

    // Calls `fn` from generated guest code: push the arguments, call, and save ESP around the call. `esp_ok` is set when
    // the callee popped exactly its return address and arguments.
    bool esp_ok = true;
    auto gcall = [&](uint32_t fn, const std::vector<uint32_t>& args) -> uint32_t {
        std::vector<uint8_t> code;
        auto emit32 = [&](uint32_t v) { for (unsigned i = 0; i < 4; ++i) code.push_back(static_cast<uint8_t>(v >> (8 * i))); };
        auto save_esp = [&](uint32_t at) { code.push_back(0x89); code.push_back(0x25); emit32(at); };  // mov [at], esp
        save_esp(esp_before);
        for (size_t i = args.size(); i-- > 0;) { code.push_back(0x68); emit32(args[i]); }               // push imm32
        code.push_back(0xB8); emit32(fn);                                                                 // mov eax, fn
        code.push_back(0xFF); code.push_back(0xD0);                                                       // call eax
        save_esp(esp_after);
        code.push_back(0xC3);                                                                             // ret
        mem.write_bytes(code_at, code.data(), static_cast<uint32_t>(code.size()));
        mem.w32(esp_before, 1); mem.w32(esp_after, 2);
        const uint32_t result = cpu.call(code_at, {});
        esp_ok = mem.r32(esp_before) == mem.r32(esp_after) && cpu.reg[ESP] == stack_top;
        return result;
    };
    auto vslot = [&](uint32_t obj, unsigned slot) { return mem.r32(mem.r32(obj) + slot * 4); };
    auto vcall = [&](uint32_t obj, unsigned slot, const std::vector<uint32_t>& rest) -> uint32_t {
        std::vector<uint32_t> args{obj};
        args.insert(args.end(), rest.begin(), rest.end());
        return gcall(vslot(obj, slot), args);
    };
    auto put = [&](uint32_t at, const uint8_t* bytes) { mem.write_bytes(at, bytes, 16); };
    auto fbits = [](float f) { return xa::float_bits(f); };
    // CoCreateInstance(rclsid, pUnkOuter, dwClsContext, riid, ppv) with the arguments on the guest stack
    auto co_create = [&](uint32_t clsid, uint32_t outer, uint32_t iid, uint32_t out) -> uint32_t {
        const uint32_t args[] = {clsid, outer, 0x17u, iid, out};
        for (unsigned i = 0; i < 5; ++i) mem.w32(cpu.reg[ESP] + 4 + 4 * i, args[i]);
        return xa::cocreate(host.com, cpu);
    };
    auto new_engine = [&](unsigned minor) -> uint32_t {
        put(clsid_at, xa::release_clsid[minor].bytes);
        put(iid_at, xa::iid_xaudio2.bytes);
        mem.w32(out_at, 0);
        CHECK(co_create(clsid_at, 0, iid_at, out_at) == 0);
        return mem.r32(out_at);
    };
    auto set_format = [&](uint32_t tag, uint32_t channels, uint32_t rate, uint32_t block) {
        mem.w(format_at, tag, 2);
        mem.w(format_at + 2, channels, 2);
        mem.w32(format_at + 4, rate);
        mem.w32(format_at + 8, rate * block);
        mem.w(format_at + 12, block, 2);
        mem.w(format_at + 14, 16, 2);
        mem.w(format_at + 16, 0, 2);
    };
    auto write_buffer = [&](uint32_t bytes, uint32_t data) {  // XAUDIO2_BUFFER, 36 bytes
        mem.w32(buffer_at, 0);
        mem.w32(buffer_at + 4, bytes);
        mem.w32(buffer_at + 8, data);
        for (uint32_t at = 12; at < 32; at += 4) mem.w32(buffer_at + at, 0);
        mem.w32(buffer_at + 32, 0x1234);  // pContext, never reported back by GetState
    };

    // 1. Layouts: slot counts and stdcall argument counts per interface.
    expect_layout(host.com, "IXAudio2", vec(engine_argc));
    expect_layout(host.com, "IXAudio2SourceVoice", join(vec(voice_base_modern), vec(source_modern)));
    expect_layout(host.com, "IXAudio2SourceVoice.pre24", join(vec(voice_base_legacy), vec(source_legacy)));
    expect_layout(host.com, "IXAudio2SubmixVoice", vec(voice_base_modern));
    expect_layout(host.com, "IXAudio2SubmixVoice.pre24", vec(voice_base_legacy));
    expect_layout(host.com, "IXAudio2MasteringVoice", vec(voice_base_modern));
    expect_layout(host.com, "IXAudio2MasteringVoice.pre24", vec(voice_base_legacy));

    // GUID bytes in memory order, spot checked against the text form in the IDL
    static const uint8_t iid_expect[16] = {0x58, 0x1f, 0xcf, 0x8b, 0xe7, 0x9f, 0x83, 0x45, 0x8a, 0xc6, 0xe2, 0xad, 0xc4, 0x65, 0xc8, 0xbb};
    static const uint8_t clsid27_expect[16] = {0x85, 0x86, 0x50, 0x5a, 0x54, 0xa2, 0xba, 0x4f, 0x9b, 0x82, 0x9a, 0x24, 0xb0, 0x03, 0x06, 0xaf};
    static const uint8_t debug27_expect[16] = {0x35, 0xea, 0x05, 0xdb, 0x29, 0x03, 0x4b, 0x4d, 0xa5, 0x3a, 0x6d, 0xea, 0xd0, 0x3d, 0x38, 0x52};
    static const uint8_t unknown_expect[16] = {0, 0, 0, 0, 0, 0, 0, 0, 0xc0, 0, 0, 0, 0, 0, 0, 0x46};
    static const uint8_t pcm_expect[16] = {0x01, 0, 0, 0, 0, 0, 0x10, 0, 0x80, 0, 0, 0xaa, 0, 0x38, 0x9b, 0x71};
    CHECK(std::memcmp(xa::iid_xaudio2.bytes, iid_expect, 16) == 0);
    CHECK(std::memcmp(xa::release_clsid[7].bytes, clsid27_expect, 16) == 0);
    CHECK(std::memcmp(xa::debug_clsid[7].bytes, debug27_expect, 16) == 0);
    CHECK(std::memcmp(xa::iid_unknown.bytes, unknown_expect, 16) == 0);
    CHECK(std::memcmp(xa::pcm_subformat.bytes, pcm_expect, 16) == 0);

    // 2. Class and IID dispatch.
    static const uint8_t iid_2_9[16] = {0xcf, 0xe3, 0x02, 0x2b, 0x0b, 0x2e, 0xc3, 0x4e, 0xbe, 0x45, 0x1b, 0x2a, 0x3f, 0xe7, 0x21, 0x0d};
    static const uint8_t xact_clsid[16] = {0xbc, 0x82, 0xc7, 0xbc, 0x92, 0x64, 0x22, 0x4c, 0x8c, 0x35, 0xf5, 0xd7, 0x2f, 0xe7, 0x3c, 0x6e};
    static const uint8_t zero_clsid[16] = {};
    uint8_t near_bytes[16];
    std::memcpy(near_bytes, xa::release_clsid[7].bytes, 16);
    near_bytes[15] ^= 1;
    const uint8_t* others[] = {xact_clsid, zero_clsid, near_bytes};
    const unsigned live_before = xa::live_engines();

    put(iid_at, xa::iid_xaudio2.bytes);
    for (unsigned v = 0; v < xa::versions; ++v) {
        for (const xa::Guid& cls : {xa::release_clsid[v], xa::debug_clsid[v]}) {
            put(clsid_at, cls.bytes);
            mem.w32(out_at, sentinel);
            CHECK(co_create(clsid_at, 0, iid_at, out_at) == 0);
            const uint32_t eng = mem.r32(out_at);
            CHECK(eng != 0 && mem.r32(eng) == host.com.by_name("IXAudio2").vtable);
            CHECK(vcall(eng, 2, {}) == 0 && esp_ok && xa::live_engines() == live_before);
        }
    }
    for (const uint8_t* other : others) {  // not XAudio2: REGDB_E_CLASSNOTREG, out pointer zeroed
        put(clsid_at, other);
        mem.w32(out_at, sentinel);
        CHECK(co_create(clsid_at, 0, iid_at, out_at) == hr_noclass && mem.r32(out_at) == 0);
    }
    put(clsid_at, xa::release_clsid[7].bytes);
    put(iid_at, iid_2_9);  // the 2.8 and later IID is not served
    mem.w32(out_at, sentinel);
    CHECK(co_create(clsid_at, 0, iid_at, out_at) == hr_nointerface && mem.r32(out_at) == 0);
    put(iid_at, xa::iid_unknown.bytes);
    mem.w32(out_at, sentinel);
    CHECK(co_create(clsid_at, 0, iid_at, out_at) == 0 && mem.r32(out_at) != 0);
    CHECK(vcall(mem.r32(out_at), 2, {}) == 0 && esp_ok);
    put(iid_at, xa::iid_xaudio2.bytes);
    mem.w32(out_at, sentinel);
    CHECK(co_create(clsid_at, 0x1234, iid_at, out_at) == hr_noagg && mem.r32(out_at) == 0);
    CHECK(co_create(clsid_at, 0, 0, out_at) == hr_pointer && mem.r32(out_at) == 0);
    CHECK(co_create(clsid_at, 0, iid_at, 0) == hr_pointer);
    CHECK(co_create(clsid_at, 0, iid_at, read_only) == hr_pointer);

    // Caps: 16 live engines, the 17th is refused with the out pointer zeroed
    std::vector<uint32_t> engines;
    for (unsigned i = 0; i < xa::max_engines; ++i) {
        mem.w32(out_at, sentinel);
        CHECK(co_create(clsid_at, 0, iid_at, out_at) == 0);
        engines.push_back(mem.r32(out_at));
    }
    CHECK(xa::live_engines() == xa::max_engines);
    mem.w32(out_at, sentinel);
    CHECK(co_create(clsid_at, 0, iid_at, out_at) == hr_nomem && mem.r32(out_at) == 0);
    for (uint32_t e : engines) CHECK(vcall(e, 2, {}) == 0 && esp_ok);
    CHECK(xa::live_engines() == live_before);

    // 3. IXAudio2 methods on a 2.7 engine. Its creation reference is the one held at the end of this section.
    const uint32_t eng = new_engine(7);
    put(iid_at, xa::iid_unknown.bytes);
    mem.w32(scratch, sentinel);
    CHECK(vcall(eng, 0, {iid_at, scratch}) == 0 && esp_ok && mem.r32(scratch) == eng);
    CHECK(vcall(eng, 1, {}) == 3 && esp_ok);
    CHECK(vcall(eng, 2, {}) == 2 && esp_ok);
    put(iid_at, xa::iid_xaudio2.bytes);
    CHECK(vcall(eng, 0, {iid_at, scratch}) == 0 && esp_ok && mem.r32(scratch) == eng);
    CHECK(vcall(eng, 2, {}) == 2 && esp_ok);
    CHECK(vcall(eng, 2, {}) == 1 && esp_ok);
    put(iid_at, iid_2_9);
    mem.w32(scratch, sentinel);
    CHECK(vcall(eng, 0, {iid_at, scratch}) == hr_nointerface && esp_ok && mem.r32(scratch) == 0);
    CHECK(vcall(eng, 0, {0, scratch}) == hr_pointer && esp_ok);
    CHECK(vcall(eng, 0, {iid_at, 0}) == hr_pointer && esp_ok);
    CHECK(vcall(eng, 0, {iid_at, read_only}) == hr_pointer && esp_ok);

    mem.w32(scratch, sentinel);
    CHECK(vcall(eng, 3, {scratch}) == 0 && esp_ok && mem.r32(scratch) == 1);  // GetDeviceCount
    CHECK(vcall(eng, 3, {0}) == hr_invalid && esp_ok);
    CHECK(vcall(eng, 3, {read_only}) == hr_invalid && esp_ok);

    // GetDeviceDetails: 1068 bytes, with the byte after them left alone
    std::vector<uint8_t> fill(1100, 0xAB);
    mem.write_bytes(det_at, fill.data(), 1100);
    CHECK(vcall(eng, 4, {0, det_at}) == 0 && esp_ok);
    CHECK(mem.r(det_at, 2) == 'd' && mem.r(det_at + 12, 2) == 't' && mem.r(det_at + 14, 2) == 0);
    CHECK(mem.r(det_at + 512, 2) == 'D' && mem.r(det_at + 1024, 4) == 0xF);
    CHECK(mem.r(det_at + 1028, 2) == 0xFFFE && mem.r(det_at + 1030, 2) == 2 && mem.r(det_at + 1032, 4) == 48000);
    CHECK(mem.r(det_at + 1036, 4) == 192000 && mem.r(det_at + 1040, 2) == 4 && mem.r(det_at + 1042, 2) == 16);
    CHECK(mem.r(det_at + 1044, 2) == 22 && mem.r(det_at + 1046, 2) == 16 && mem.r(det_at + 1048, 4) == 3);
    CHECK(mem.r(det_at + 1052, 4) == 1 && mem.r(det_at + 1068, 1) == 0xAB);
    mem.write_bytes(det_at, fill.data(), 1100);
    CHECK(vcall(eng, 4, {1, det_at}) == hr_call && esp_ok && mem.r(det_at, 1) == 0xAB);
    CHECK(vcall(eng, 4, {0, 0}) == hr_invalid && esp_ok);
    CHECK(vcall(eng, 4, {0, read_only}) == hr_invalid && esp_ok);

    CHECK(vcall(eng, 5, {0, 0xFFFFFFFFu}) == 0 && esp_ok);  // Initialize
    CHECK(vcall(eng, 6, {0}) == hr_invalid && esp_ok);       // RegisterForCallbacks
    CHECK(vcall(eng, 6, {0x1234}) == 0 && esp_ok);
    CHECK(vcall(eng, 7, {0x1234}) == 0 && esp_ok);           // UnregisterForCallbacks

    // GetPerformanceData: 64 bytes from 2.3 on. The 2.0 engine below writes 60.
    std::vector<uint8_t> pfill(80, 0xAB);
    mem.write_bytes(perf_at, pfill.data(), 80);
    CHECK(vcall(eng, 14, {perf_at}) == 0 && esp_ok);
    bool perf_zero = true;
    for (uint32_t i = 0; i < 64; ++i) if (mem.r(perf_at + i, 1) != 0) perf_zero = false;
    CHECK(perf_zero && mem.r(perf_at + 64, 1) == 0xAB);
    const uint32_t eng2 = new_engine(2);
    mem.write_bytes(perf_at, pfill.data(), 80);
    CHECK(vcall(eng2, 14, {perf_at}) == 0 && esp_ok);
    perf_zero = true;
    for (uint32_t i = 0; i < 60; ++i) if (mem.r(perf_at + i, 1) != 0) perf_zero = false;
    CHECK(perf_zero && mem.r(perf_at + 60, 1) == 0xAB);
    CHECK(vcall(eng2, 2, {}) == 0 && esp_ok);

    CHECK(vcall(eng, 11, {}) == 0 && esp_ok);                // StartEngine
    CHECK(vcall(eng, 12, {}) == 0 && esp_ok);                // StopEngine
    CHECK(vcall(eng, 13, {0}) == 0 && esp_ok);              // CommitChanges
    CHECK(vcall(eng, 15, {0, 0}) == 0 && esp_ok);           // SetDebugConfiguration

    // 4. Source voices.
    auto src_create = [&](uint32_t engine_obj, uint32_t out, uint32_t fmt, uint32_t flags, uint32_t ratio) {
        return vcall(engine_obj, 8, {out, fmt, flags, ratio, 0, 0, 0});
    };
    set_format(1, 0, 44100, 4);  // zero channels
    mem.w32(out_at, sentinel);
    CHECK(src_create(eng, out_at, format_at, 0, fbits(2.0f)) == hr_invalid && esp_ok && mem.r32(out_at) == 0);
    set_format(1, 2, 999, 4);
    CHECK(src_create(eng, out_at, format_at, 0, fbits(2.0f)) == hr_invalid && esp_ok);
    set_format(1, 2, 200001, 4);
    CHECK(src_create(eng, out_at, format_at, 0, fbits(2.0f)) == hr_invalid && esp_ok);
    set_format(1, 2, 44100, 0);  // zero block align
    CHECK(src_create(eng, out_at, format_at, 0, fbits(2.0f)) == hr_invalid && esp_ok);
    set_format(1, 2, 44100, 4);
    CHECK(src_create(eng, out_at, format_at, 0, fbits(0.0f)) == hr_invalid && esp_ok);
    CHECK(src_create(eng, out_at, format_at, 0, fbits(2000.0f)) == hr_invalid && esp_ok);
    CHECK(src_create(eng, out_at, format_at, 0, 0x7fc00000u) == hr_invalid && esp_ok);  // NaN
    CHECK(src_create(eng, 0, format_at, 0, fbits(2.0f)) == hr_invalid && esp_ok);
    CHECK(src_create(eng, read_only, format_at, 0, fbits(2.0f)) == hr_invalid && esp_ok);
    CHECK(src_create(eng, out_at, 0, 0, fbits(2.0f)) == hr_invalid && esp_ok);
    CHECK(src_create(eng, out_at, unmapped, 0, fbits(2.0f)) == hr_invalid && esp_ok);

    mem.w32(out_at, sentinel);
    CHECK(src_create(eng, out_at, format_at, 0x2, fbits(2.0f)) == 0 && esp_ok);
    const uint32_t voice = mem.r32(out_at);
    CHECK(voice != 0 && mem.r32(voice) == host.com.by_name("IXAudio2SourceVoice").vtable);
    CHECK(src_create(eng, out_at, format_at, 0, fbits(2.0f)) == 0 && esp_ok);
    const uint32_t voice2 = mem.r32(out_at);

    // Slot 0 is GetVoiceDetails, not QueryInterface: 12 bytes of CreationFlags, channels and rate
    mem.w32(det_at + 12, sentinel);
    CHECK(vcall(voice, 0, {det_at}) == 0 && esp_ok);
    CHECK(mem.r32(det_at) == 0x2 && mem.r32(det_at + 4) == 2 && mem.r32(det_at + 8) == 44100);
    CHECK(mem.r32(det_at + 12) == sentinel);  // exactly 12 bytes

    // SubmitSourceBuffer consumes 1024 bytes of 4-byte frames: 256 samples played, nothing queued
    std::vector<uint8_t> pcm(1024, 0x5A);
    mem.write_bytes(data_at, pcm.data(), 1024);
    write_buffer(1024, data_at);
    CHECK(vcall(voice, 21, {buffer_at, 0}) == 0 && esp_ok);
    mem.w32(state_at, sentinel);
    mem.w32(state_at + 16, sentinel);
    CHECK(vcall(voice, 25, {state_at}) == 0 && esp_ok);
    CHECK(mem.r32(state_at) == 0 && mem.r32(state_at + 4) == 0 && mem.r32(state_at + 8) == 256 && mem.r32(state_at + 12) == 0);
    CHECK(mem.r32(state_at + 16) == sentinel);  // exactly 16 bytes

    write_buffer(0, data_at);
    CHECK(vcall(voice, 21, {buffer_at, 0}) == hr_call && esp_ok);
    write_buffer(1023, data_at);
    CHECK(vcall(voice, 21, {buffer_at, 0}) == hr_call && esp_ok);
    write_buffer(0x80000001u, data_at);
    CHECK(vcall(voice, 21, {buffer_at, 0}) == hr_call && esp_ok);
    write_buffer(16, data_at);
    CHECK(vcall(voice, 21, {buffer_at, 0x1234}) == hr_call && esp_ok);  // WMA packet table on a PCM voice
    write_buffer(16, unmapped);
    CHECK(vcall(voice, 21, {buffer_at, 0}) == hr_invalid && esp_ok);
    CHECK(vcall(voice, 21, {0, 0}) == hr_invalid && esp_ok);
    CHECK(vcall(voice, 21, {unmapped, 0}) == hr_invalid && esp_ok);
    CHECK(vcall(voice, 25, {state_at}) == 0 && mem.r32(state_at + 8) == 256);  // refused submits changed nothing

    CHECK(vcall(voice, 19, {0, 0}) == 0 && esp_ok);   // Start
    CHECK(vcall(voice, 20, {0, 0}) == 0 && esp_ok);   // Stop
    CHECK(vcall(voice, 22, {}) == 0 && esp_ok);       // FlushSourceBuffers
    CHECK(vcall(voice, 23, {}) == 0 && esp_ok);       // Discontinuity
    CHECK(vcall(voice, 24, {0}) == 0 && esp_ok);      // ExitLoop

    CHECK(vcall(voice, 12, {fbits(0.5f), 0}) == 0 && esp_ok);
    CHECK(vcall(voice, 13, {float_at}) == 0 && esp_ok && mem.r32(float_at) == fbits(0.5f));
    CHECK(vcall(voice, 12, {fbits(-1.0f), 0}) == hr_invalid && esp_ok);
    CHECK(vcall(voice, 12, {0x7fc00000u, 0}) == hr_invalid && esp_ok);
    CHECK(vcall(voice, 12, {fbits(2.0e7f), 0}) == hr_invalid && esp_ok);
    CHECK(vcall(voice, 13, {float_at}) == 0 && mem.r32(float_at) == fbits(0.5f));

    CHECK(vcall(voice, 26, {fbits(2.0f), 0}) == 0 && esp_ok);          // at the creation maximum
    CHECK(vcall(voice, 27, {float_at}) == 0 && esp_ok && mem.r32(float_at) == fbits(2.0f));
    CHECK(vcall(voice, 26, {fbits(3.0f), 0}) == hr_invalid && esp_ok);
    CHECK(vcall(voice, 26, {fbits(0.0f), 0}) == hr_invalid && esp_ok);
    CHECK(vcall(voice, 26, {fbits(0.5f), 0}) == 0 && esp_ok);
    CHECK(vcall(voice, 27, {float_at}) == 0 && mem.r32(float_at) == fbits(0.5f));

    for (unsigned i = 0; i < 4; ++i) mem.w32(matrix_at + 4 * i, fbits(1.0f));
    CHECK(vcall(voice, 16, {0, 2, 2, matrix_at, 0}) == 0 && esp_ok);
    CHECK(vcall(voice, 16, {0, 0, 2, matrix_at, 0}) == hr_invalid && esp_ok);
    CHECK(vcall(voice, 16, {0, 2, 2, unmapped, 0}) == hr_invalid && esp_ok);
    for (unsigned i = 0; i < 4; ++i) mem.w32(matrix_at + 4 * i, sentinel);
    CHECK(vcall(voice, 17, {0, 2, 2, matrix_at}) == 0 && esp_ok);  // reads back as zeros
    bool matrix_zero = true;
    for (unsigned i = 0; i < 4; ++i) if (mem.r32(matrix_at + 4 * i) != 0) matrix_zero = false;
    CHECK(matrix_zero);

    // Setters the null renderer does not implement refuse with E_NOTIMPL and keep the stack balanced
    CHECK(vcall(voice, 1, {0}) == hr_notimpl && esp_ok);               // SetOutputVoices
    CHECK(vcall(voice, 2, {0}) == hr_notimpl && esp_ok);               // SetEffectChain
    CHECK(vcall(voice, 3, {0, 0}) == hr_notimpl && esp_ok);            // EnableEffect
    CHECK(vcall(voice, 4, {0, 0}) == hr_notimpl && esp_ok);            // DisableEffect
    CHECK(vcall(voice, 6, {0, 0, 0, 0}) == hr_notimpl && esp_ok);      // SetEffectParameters
    CHECK(vcall(voice, 7, {0, 0, 0}) == hr_notimpl && esp_ok);         // GetEffectParameters
    CHECK(vcall(voice, 8, {0, 0}) == hr_notimpl && esp_ok);            // SetFilterParameters
    CHECK(vcall(voice, 10, {0, 0, 0}) == hr_notimpl && esp_ok);        // SetOutputFilterParameters (2.4 and up)
    CHECK(vcall(voice, 14, {2, 0, 0}) == hr_notimpl && esp_ok);        // SetChannelVolumes
    CHECK(vcall(voice, 28, {44100}) == hr_notimpl && esp_ok);          // SetSourceSampleRate (2.4 and up)

    // Getters report the defaults of the values the refused setters would have changed
    CHECK(vcall(voice, 9, {float_at}) == 0 && esp_ok);                 // GetFilterParameters
    CHECK(mem.r32(float_at) == 0 && mem.r32(float_at + 4) == fbits(1.0f) && mem.r32(float_at + 8) == fbits(1.0f));
    CHECK(vcall(voice, 5, {0, float_at}) == 0 && esp_ok && mem.r32(float_at) == 0);  // GetEffectState: FALSE
    CHECK(vcall(voice, 15, {2, float_at}) == 0 && esp_ok);             // GetChannelVolumes
    CHECK(mem.r32(float_at) == fbits(1.0f) && mem.r32(float_at + 4) == fbits(1.0f));
    CHECK(vcall(voice, 11, {0, float_at}) == 0 && esp_ok && mem.r32(float_at + 4) == fbits(1.0f));  // GetOutputFilterParameters

    CHECK(vcall(voice2, 13, {float_at}) == 0 && mem.r32(float_at) == fbits(1.0f));  // a new voice starts at volume 1.0
    CHECK(vcall(voice2, 27, {float_at}) == 0 && mem.r32(float_at) == fbits(1.0f));  // and ratio 1.0

    // DestroyVoice frees the voice. A call through its old stub faults by name instead of touching freed memory.
    const uint32_t stale_stub = vslot(voice2, 0);
    CHECK(vcall(voice2, 18, {}) == 0 && esp_ok);
    bool faulted = false;
    try { cpu.call(stale_stub, {voice2, det_at}); } catch (const Fault&) { faulted = true; }
    cpu.reg[ESP] = stack_top;
    CHECK(faulted);

    // 5. Mastering and submix voices, and the pre-2.4 layout from a 2.0 engine.
    mem.w32(out_at, sentinel);
    CHECK(vcall(eng, 10, {out_at, 0, 0, 0, 0, 0}) == 0 && esp_ok);
    const uint32_t mastering = mem.r32(out_at);
    CHECK(mastering != 0 && mem.r32(mastering) == host.com.by_name("IXAudio2MasteringVoice").vtable);
    CHECK(vcall(mastering, 0, {det_at}) == 0 && esp_ok && mem.r32(det_at + 4) == 2 && mem.r32(det_at + 8) == 48000);
    mem.w32(out_at, sentinel);
    CHECK(vcall(eng, 10, {out_at, 0, 0, 0, 1, 0}) == hr_call && mem.r32(out_at) == 0);  // only device index 0 exists
    CHECK(vcall(eng, 10, {out_at, 65, 0, 0, 0, 0}) == hr_invalid && mem.r32(out_at) == 0);

    CHECK(vcall(eng, 9, {out_at, 2, 48000, 0, 0, 0, 0}) == 0 && esp_ok);
    const uint32_t submix = mem.r32(out_at);
    CHECK(submix != 0 && mem.r32(submix) == host.com.by_name("IXAudio2SubmixVoice").vtable);
    CHECK(vcall(eng, 9, {out_at, 0, 48000, 0, 0, 0, 0}) == hr_invalid && mem.r32(out_at) == 0);
    CHECK(vcall(eng, 9, {out_at, 2, 0, 0, 0, 0, 0}) == hr_invalid && mem.r32(out_at) == 0);

    const uint32_t eng0 = new_engine(0);
    CHECK(vcall(eng0, 8, {out_at, format_at, 0, fbits(2.0f), 0, 0, 0}) == 0 && esp_ok);
    const uint32_t legacy = mem.r32(out_at);
    CHECK(legacy != 0 && mem.r32(legacy) == host.com.by_name("IXAudio2SourceVoice.pre24").vtable);

    // Interface guard: dispatch finds a proxy by its this pointer alone. A slot called on a proxy of another interface is
    // refused without touching the object, so no slot reads the wrong layout.
    const unsigned engines_now = xa::live_engines(), voices_now = xa::live_voices();
    bool refused_all = true;
    auto refuse_all = [&](uint32_t obj, uint32_t other, const std::vector<unsigned>& argc) {
        for (unsigned s = 0; s < argc.size(); ++s) {
            std::vector<uint32_t> args(argc[s], 0u);
            args[0] = other;
            if (gcall(vslot(obj, s), args) != hr_call || !esp_ok) refused_all = false;
        }
    };
    const std::vector<unsigned> source_layout = join(vec(voice_base_modern), vec(source_modern));
    refuse_all(voice, eng, source_layout);                                  // SubmitSourceBuffer, DestroyVoice, ...
    refuse_all(mastering, eng, vec(voice_base_modern));                     // DestroyVoice on a mastering voice
    refuse_all(legacy, eng0, join(vec(voice_base_legacy), vec(source_legacy)));
    refuse_all(voice, mastering, source_layout);                            // a voice of another kind
    refuse_all(eng, voice, vec(engine_argc));                               // QueryInterface, CreateSourceVoice, Release
    refuse_all(eng, mastering, vec(engine_argc));
    CHECK(refused_all);
    mem.w32(state_at, sentinel);
    CHECK(vcall(voice, 25, {state_at}) == 0 && mem.r32(state_at + 8) == 256);  // no submit got through
    CHECK(xa::live_engines() == engines_now && xa::live_voices() == voices_now);
    CHECK(mem.r32(eng) == host.com.by_name("IXAudio2").vtable && mem.r32(voice) == host.com.by_name("IXAudio2SourceVoice").vtable);
    mem.w32(out_at, sentinel);
    CHECK(vcall(eng, 8, {out_at, format_at, 0, fbits(2.0f), 0, 0, 0}) == 0 && mem.r32(out_at) != sentinel);

    // 6. Voice cap: 256 voices per engine, and a destroyed voice frees its slot.
    const uint32_t eng3 = new_engine(7);
    std::vector<uint32_t> capped;
    bool cap_ok = true;
    for (unsigned i = 0; i < xa::max_voices; ++i) {
        mem.w32(out_at, sentinel);
        if (vcall(eng3, 10, {out_at, 0, 0, 0, 0, 0}) != 0) cap_ok = false;
        capped.push_back(mem.r32(out_at));
    }
    CHECK(cap_ok);
    mem.w32(out_at, sentinel);
    CHECK(vcall(eng3, 10, {out_at, 0, 0, 0, 0, 0}) == hr_nomem && mem.r32(out_at) == 0);
    CHECK(vcall(capped[0], 18, {}) == 0 && esp_ok);
    CHECK(vcall(eng3, 10, {out_at, 0, 0, 0, 0, 0}) == 0 && esp_ok);
    capped[0] = mem.r32(out_at);
    bool destroyed_ok = true;
    for (uint32_t v : capped) if (vcall(v, 18, {}) != 0) destroyed_ok = false;
    CHECK(destroyed_ok && vcall(eng3, 2, {}) == 0 && esp_ok);

    // 7. ESP balance across every vtable slot. Each slot runs on a fresh object with exactly the dwords the IDL names.
    bool loop_ok = true;
    for (unsigned s = 0; s < 16; ++s) {
        const unsigned base = xa::live_engines();
        const uint32_t e = new_engine(7);
        std::vector<uint32_t> args(engine_argc[s], 0u);
        args[0] = e;
        gcall(vslot(e, s), args);
        if (!esp_ok) loop_ok = false;
        while (xa::live_engines() > base) vcall(e, 2, {});  // drop the references this slot added
    }
    auto fresh_voice = [&](uint32_t engine_obj, int kind) -> uint32_t {
        mem.w32(out_at, 0);
        if (kind == 0) vcall(engine_obj, 8, {out_at, format_at, 0, fbits(2.0f), 0, 0, 0});
        else if (kind == 1) vcall(engine_obj, 9, {out_at, 2, 48000, 0, 0, 0, 0});
        else vcall(engine_obj, 10, {out_at, 0, 0, 0, 0, 0});
        return mem.r32(out_at);
    };
    auto probe = [&](uint32_t engine_obj, int kind, const std::vector<unsigned>& argc, unsigned destroy) {
        for (unsigned s = 0; s < argc.size(); ++s) {
            const uint32_t v = fresh_voice(engine_obj, kind);
            if (v == 0) { loop_ok = false; continue; }
            std::vector<uint32_t> args(argc[s], 0u);
            args[0] = v;
            gcall(vslot(v, s), args);
            if (!esp_ok) loop_ok = false;
            if (s != destroy) gcall(vslot(v, destroy), {v});
        }
    };
    probe(eng, 0, join(vec(voice_base_modern), vec(source_modern)), 18);
    probe(eng, 1, vec(voice_base_modern), 18);
    probe(eng, 2, vec(voice_base_modern), 18);
    probe(eng0, 0, join(vec(voice_base_legacy), vec(source_legacy)), 16);
    probe(eng0, 1, vec(voice_base_legacy), 16);
    probe(eng0, 2, vec(voice_base_legacy), 16);
    CHECK(loop_ok);

    // Global voice cap: released engines leave their voices live, so the total is bounded by engines times voices.
    const unsigned engines_pre_cap = xa::live_engines();
    bool global_refused = false;
    for (unsigned cycle = 0; cycle < 64 && !global_refused; ++cycle) {
        const uint32_t e = new_engine(7);
        for (unsigned i = 0; i < xa::max_voices && !global_refused; ++i) {
            mem.w32(out_at, sentinel);
            const uint32_t hr = vcall(e, 10, {out_at, 0, 0, 0, 0, 0});
            if (hr != 0) global_refused = hr == hr_nomem && mem.r32(out_at) == 0;
        }
        CHECK(vcall(e, 2, {}) == 0 && esp_ok);  // the engine goes, its voices stay live
    }
    CHECK(global_refused && xa::live_voices() == xa::max_engines * xa::max_voices);
    CHECK(xa::live_engines() == engines_pre_cap);

    // Teardown: the engines and voices still held are released by the space, with nothing left behind
    CHECK(xa::live_engines() > 0 && xa::live_voices() > 0);
    host.com.destroy_all();
    CHECK(xa::live_engines() == 0 && xa::live_voices() == 0);

    std::printf("x86-xaudio2: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
