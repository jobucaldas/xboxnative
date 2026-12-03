// SPDX-License-Identifier: GPL-3.0-or-later
#include "engine_state.h"
#include <cassert>
#include <cstdio>

using namespace dsound_core;

// HRESULT injection only, not a playback or hardware test
struct Voice {
    int32_t stop = kOk, flush = kOk, submit = kOk, start = kOk;
    unsigned calls = 0;
    int32_t Stop(unsigned, unsigned) { assert(calls == 0); ++calls; return stop; }
    int32_t FlushSourceBuffers() { assert(calls == 1); ++calls; return flush; }
    int32_t SubmitSourceBuffer(const unsigned*, const void*) { assert(calls == 2); ++calls; return submit; }
    int32_t Start(unsigned, unsigned) { assert(calls == 3); ++calls; return start; }
};

static void error_policy() {
    const int32_t errors[] = {kOutOfMemory, kInvalidArg, kFail, int32_t(0x88780096u), int32_t(0x80004001u)};
    for (int32_t hr : errors) {
        assert(to_dsound(hr) == hr);
        assert(engine_status(hr, kOk) == hr);
        assert(engine_status(kOk, hr) == hr);
        assert(!retry_engine(hr, 1));
    }
    assert(to_dsound(kOk) == kOk && to_dsound(1) == 1);
    assert(to_dsound(kXAudio2InvalidCall) == kDsInvalidCall);
    assert(engine_status(kOutOfMemory, kXAudio2Invalidated) == kOutOfMemory);
    const int32_t invalidations[] = {kXAudio2Invalidated, kAudclntInvalidated};
    for (int32_t hr : invalidations) {
        assert(to_dsound(hr) == kDsNoDriver);
        assert(engine_status(hr, kOk) == kDsNoDriver);
        assert(engine_status(kOk, hr) == kDsNoDriver);
        unsigned attempts = 1;
        while (retry_engine(hr, attempts)) ++attempts;
        assert(attempts == 3);
        assert(!retry_engine(hr, 4));
    }
    assert(engine_status(kOk, kOk) == kOk);
    assert(play_status(true, false, kOk) == kStatusPlaying);
    assert(play_status(true, true, kOk) == (kStatusPlaying | kStatusLooping));
    assert(play_status(false, true, kOk) == 0);
    assert(play_status(true, true, kXAudio2Invalidated) == 0);
    assert(play_status(true, false, kAudclntInvalidated) == 0);
}

static void submission_failures() {
    const int32_t errors[] = {kXAudio2Invalidated, kAudclntInvalidated, kXAudio2InvalidCall, kOutOfMemory, kInvalidArg};
    const unsigned buffer = 0;
    for (int32_t error : errors) {
        for (unsigned at = 0; at < 4; ++at) {
            Voice voice;
            if (at == 0) voice.stop = error;
            if (at == 1) voice.flush = error;
            if (at == 2) voice.submit = error;
            if (at == 3) voice.start = error;
            bool playing = true;
            int32_t hr = submit_buffer(&voice, &buffer, playing);
            assert(!playing);
            if (at == 3) {
                assert(hr == kOk);
                hr = start_buffer(&voice, playing);
            }
            assert(hr == error);
            assert(!playing && play_status(playing, true, kOk) == 0);
            assert(voice.calls == at + 1);
        }
    }
    Voice voice;
    bool playing = false;
    assert(submit_buffer(&voice, &buffer, playing) == kOk);
    assert(!playing);
    assert(start_buffer(&voice, playing) == kOk);
    assert(playing && voice.calls == 4);
}

int main() {
    error_policy();
    submission_failures();
    std::puts("PASS: DirectSound HRESULTs, bounded engine retries and failed submissions");
}
