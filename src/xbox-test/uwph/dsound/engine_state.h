// SPDX-License-Identifier: GPL-3.0-or-later
// Engine failure policy for the DirectSound shim: how XAudio2 and WASAPI
// errors become DirectSound HRESULTs, when engine creation is retried, and
// what a lost engine reports. No Windows or CRT dependency, so the host
// build can test it; dsound.cpp checks the constants against the SDK.
#pragma once
#include <stdint.h>

namespace dsound_core {

constexpr int32_t kOk = 0;
constexpr int32_t kFail = int32_t(0x80004005u);                // E_FAIL == DSERR_GENERIC
constexpr int32_t kOutOfMemory = int32_t(0x8007000Eu);         // E_OUTOFMEMORY == DSERR_OUTOFMEMORY
constexpr int32_t kInvalidArg = int32_t(0x80070057u);          // E_INVALIDARG == DSERR_INVALIDPARAM
constexpr int32_t kDsInvalidCall = int32_t(0x88780032u);       // DSERR_INVALIDCALL
constexpr int32_t kDsNoDriver = int32_t(0x88780078u);          // DSERR_NODRIVER
constexpr int32_t kAudclntInvalidated = int32_t(0x88890004u);  // AUDCLNT_E_DEVICE_INVALIDATED
constexpr int32_t kXAudio2InvalidCall = int32_t(0x88960001u);  // XAUDIO2_E_INVALID_CALL
constexpr int32_t kXAudio2Invalidated = int32_t(0x88960004u);  // XAUDIO2_E_DEVICE_INVALIDATED

// Bounded attempts at XAudio2Create + CreateMasteringVoice when the device
// is invalidated mid-creation (the Xbox audio stack allows that).
constexpr unsigned kEngineAttempts = 3;

constexpr bool hr_failed(int32_t hr) { return hr < 0; }
constexpr bool device_invalidated(int32_t hr) { return hr == kXAudio2Invalidated || hr == kAudclntInvalidated; }

// A lost device reads as DSERR_NODRIVER; preserve other HRESULTs
constexpr int32_t to_dsound(int32_t hr) {
    return device_invalidated(hr) ? kDsNoDriver
         : hr == kXAudio2InvalidCall ? kDsInvalidCall
         : hr;
}

// Whether another engine creation attempt should follow a failed one.
// `attempt` counts from 1.
constexpr bool retry_engine(int32_t hr, unsigned attempt) {
    return device_invalidated(hr) && attempt < kEngineAttempts;
}

// The answer for entry points that need a live engine: creation must have
// succeeded and no critical error may have been reported since.
constexpr int32_t engine_status(int32_t creation, int32_t critical) {
    return to_dsound(hr_failed(creation) ? creation : critical);
}

// IDirectSoundBuffer::GetStatus playing bits: a lost engine plays nothing.
constexpr uint32_t kStatusPlaying = 0x1;   // DSBSTATUS_PLAYING
constexpr uint32_t kStatusLooping = 0x4;   // DSBSTATUS_LOOPING
constexpr uint32_t play_status(bool playing, bool looping, int32_t critical) {
    return playing && !critical ? kStatusPlaying | (looping ? kStatusLooping : 0u) : 0u;
}

// Keep a failed replacement submission from retaining the old playing flag
// Voice and buffer types come from the SDK in production and test doubles on host
template<class Voice, class Buffer>
int32_t submit_buffer(Voice* voice, const Buffer* buffer, bool& playing) {
    playing = false;
    int32_t hr = voice->Stop(0, 0);
    if (!hr_failed(hr)) hr = voice->FlushSourceBuffers();
    if (!hr_failed(hr)) hr = voice->SubmitSourceBuffer(buffer, nullptr);
    return hr;
}

template<class Voice>
int32_t start_buffer(Voice* voice, bool& playing) {
    playing = true;
    int32_t hr = voice->Start(0, 0);
    if (hr_failed(hr)) playing = false;
    return hr;
}

}  // namespace dsound_core
