// SPDX-License-Identifier: GPL-3.0-or-later
// DirectSound 8 compatibility surface backed by the console's XAudio2 engine.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmsystem.h>
#include <initguid.h>
#include <dsound.h>
#include <xaudio2.h>
#include <stdint.h>
#include <string.h>
#include <math.h>
#include <new>
#include "ring.h"
#include "engine_state.h"

static_assert(dsound_core::kDsNoDriver == DSERR_NODRIVER);
static_assert(dsound_core::kDsInvalidCall == DSERR_INVALIDCALL);
static_assert(dsound_core::kXAudio2Invalidated == XAUDIO2_E_DEVICE_INVALIDATED);
static_assert(dsound_core::kXAudio2InvalidCall == XAUDIO2_E_INVALID_CALL);

extern "C" void *memcpy(void *to,const void *from,size_t count){auto *d=static_cast<unsigned char*>(to);auto *s=static_cast<const unsigned char*>(from);for(size_t i=0;i<count;++i)d[i]=s[i];return to;}
extern "C" void *memset(void *to,int value,size_t count){auto *d=static_cast<unsigned char*>(to);for(size_t i=0;i<count;++i)d[i]=static_cast<unsigned char>(value);return to;}
extern "C" int memcmp(const void *left,const void *right,size_t count){auto *a=static_cast<const unsigned char*>(left);auto *b=static_cast<const unsigned char*>(right);for(size_t i=0;i<count;++i)if(a[i]!=b[i])return int(a[i])-int(b[i]);return 0;}

namespace {
using CreateEngine = HRESULT (WINAPI *)(IXAudio2 **, UINT32, XAUDIO2_PROCESSOR);
static HMODULE engine_module;
static HMODULE wave_user_module;
static IXAudio2 *engine;
static IXAudio2MasteringVoice *master;
static HRESULT engine_result = E_PENDING;
static SRWLOCK engine_lock = SRWLOCK_INIT;
static volatile LONG engine_error;
class EngineEvents final : public IXAudio2EngineCallback {
public:
    void STDMETHODCALLTYPE OnProcessingPassStart() override {}
    void STDMETHODCALLTYPE OnProcessingPassEnd() override {}
    void STDMETHODCALLTYPE OnCriticalError(HRESULT hr) override { InterlockedCompareExchange(&engine_error, FAILED(hr) ? hr : E_FAIL, 0); }
};
static EngineEvents engine_events;
static HRESULT live_engine_status() {
    return dsound_core::engine_status(engine_result, InterlockedCompareExchange(&engine_error, 0, 0));
}
static WAVEFORMATEX primary_format = {WAVE_FORMAT_PCM, 2, 48000, 192000, 4, 16, 0};
static GUID default_playback_id = {0xDEF00000,0x9C6D,0x47ED,{0xAA,0xF1,0x4D,0xDA,0x8F,0x2B,0x5C,0x03}};

static HRESULT create_engine() {
    using WaveGetNumDevs = UINT (WINAPI *)();
    HMODULE winmm = LoadLibraryExW(L"winmm.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    auto get_num_devs = winmm ? reinterpret_cast<WaveGetNumDevs>(GetProcAddress(winmm, "waveOutGetNumDevs")) : nullptr;
    if (get_num_devs && get_num_devs() == 0) {
        FreeLibrary(winmm);
        engine_result = DSERR_NODRIVER;
        return engine_result;
    }
    if (winmm) FreeLibrary(winmm);
    engine_module = LoadLibraryExW(L"xaudio2_9.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!engine_module) engine_module = LoadLibraryExW(L"xaudio2_8.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    auto create = engine_module ? reinterpret_cast<CreateEngine>(GetProcAddress(engine_module, "XAudio2Create")) : nullptr;
    for (unsigned attempt = 1; ; ++attempt) {
        InterlockedExchange(&engine_error, 0);
        bool registered = false;
        engine_result = create ? create(&engine, 0, XAUDIO2_DEFAULT_PROCESSOR) : DSERR_NODRIVER;
        if (SUCCEEDED(engine_result) && !engine) engine_result = E_FAIL;
        if (SUCCEEDED(engine_result)) {
            engine_result = engine->RegisterForCallbacks(&engine_events);
            registered = SUCCEEDED(engine_result);
        }
        if (SUCCEEDED(engine_result)) engine_result = engine->CreateMasteringVoice(&master, 2, 48000, 0, nullptr, nullptr, AudioCategory_GameEffects);
        if (SUCCEEDED(engine_result) && !master) engine_result = E_FAIL;
        if (SUCCEEDED(engine_result)) {
            HRESULT critical = InterlockedCompareExchange(&engine_error, 0, 0);
            if (FAILED(critical)) engine_result = critical;
        }
        if (SUCCEEDED(engine_result)) break;
        if (master) { master->DestroyVoice(); master = nullptr; }
        if (engine) { if (registered) engine->UnregisterForCallbacks(&engine_events); engine->Release(); engine = nullptr; }
        if (!dsound_core::retry_engine(engine_result, attempt)) break;
        Sleep(10 * attempt);
    }
    if (FAILED(engine_result) && engine_module) { FreeLibrary(engine_module); engine_module = nullptr; }
    return live_engine_status();
}

static HRESULT ensure_engine() {
    AcquireSRWLockExclusive(&engine_lock);
    if (engine_result == E_PENDING) create_engine();
    HRESULT hr = live_engine_status();
    ReleaseSRWLockExclusive(&engine_lock);
    return hr;
}

struct WaveOutput;
class WaveOutputEvents final : public IXAudio2VoiceCallback {
public:
    explicit WaveOutputEvents(WaveOutput *owner) : owner_(owner) {}
    void STDMETHODCALLTYPE OnVoiceProcessingPassStart(UINT32) override {}
    void STDMETHODCALLTYPE OnVoiceProcessingPassEnd() override {}
    void STDMETHODCALLTYPE OnStreamEnd() override {}
    void STDMETHODCALLTYPE OnBufferStart(void *) override {}
    void STDMETHODCALLTYPE OnBufferEnd(void *context) override;
    void STDMETHODCALLTYPE OnLoopEnd(void *) override {}
    void STDMETHODCALLTYPE OnVoiceError(void *, HRESULT) override {}
private:
    WaveOutput *owner_;
};
using WaveOutProc = void (CALLBACK *)(HWAVEOUT, UINT, DWORD_PTR, DWORD_PTR, DWORD_PTR);
struct WaveCallbackState { volatile LONG refs, pending, closed; };
struct WaveCallbackActive { WaveCallbackState *state; DWORD thread; WaveCallbackActive *next; };
struct WaveOutCallbackTask { WaveOutProc callback; HWAVEOUT handle; UINT message; DWORD_PTR instance, header; WaveCallbackState *state; };
static SRWLOCK wave_callback_lock = SRWLOCK_INIT;
static WaveCallbackActive *wave_callback_active;
static void release_wave_callback_state(WaveCallbackState *state) {
    if (InterlockedDecrement(&state->refs) == 0) HeapFree(GetProcessHeap(), 0, state);
}
static DWORD WINAPI waveout_callback_thread(void *context) {
    auto *task = static_cast<WaveOutCallbackTask *>(context);
    auto *state = task->state;
    if (!InterlockedCompareExchange(&state->closed, 0, 0)) {
        WaveCallbackActive active{state, GetCurrentThreadId(), nullptr};
        AcquireSRWLockExclusive(&wave_callback_lock);
        active.next = wave_callback_active;
        wave_callback_active = &active;
        ReleaseSRWLockExclusive(&wave_callback_lock);
        task->callback(task->handle, task->message, task->instance, task->header, 0);
        AcquireSRWLockExclusive(&wave_callback_lock);
        if (wave_callback_active == &active) wave_callback_active = active.next;
        else { auto *previous = wave_callback_active; while (previous && previous->next != &active) previous = previous->next; if (previous) previous->next = active.next; }
        ReleaseSRWLockExclusive(&wave_callback_lock);
    }
    InterlockedDecrement(&state->pending);
    release_wave_callback_state(state);
    HeapFree(GetProcessHeap(), 0, task);
    return 0;
}
struct WaveOutstandingHeader { WAVEHDR *header; WaveOutstandingHeader *next; };
struct WaveOutput {
    HWAVEOUT handle = nullptr;
    WAVEFORMATEX format{};
    DWORD_PTR callback = 0, instance = 0;
    DWORD flags = 0;
    IXAudio2SourceVoice *voice = nullptr;
    WaveOutputEvents events{this};
    uint64_t bytes_played = 0;
    uint64_t samples_start = 0;
    bool closed = false;
    bool paused = false;
    DWORD volume = 0xffffffffu;
    uint64_t paused_samples = 0;
    WaveOutstandingHeader *outstanding = nullptr, *outstanding_tail = nullptr;
    SRWLOCK outstanding_lock = SRWLOCK_INIT;
    SRWLOCK submission_lock = SRWLOCK_INIT;
    bool resetting = false;
    WaveCallbackState *callback_state = nullptr;
    volatile LONG api_refs = 0;
    WaveOutput *next = nullptr;
    void notify(UINT message, WAVEHDR *header) {
        if ((flags & CALLBACK_TYPEMASK) == CALLBACK_FUNCTION) {
            auto proc = reinterpret_cast<WaveOutProc>(callback);
            if (message != WOM_DONE) {
                proc(handle, message, instance, reinterpret_cast<DWORD_PTR>(header), 0);
                return;
            }
            auto *task = static_cast<WaveOutCallbackTask *>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(WaveOutCallbackTask)));
            if (!task) return;
            AcquireSRWLockExclusive(&wave_callback_lock);
            if (callback_state->closed) {
                ReleaseSRWLockExclusive(&wave_callback_lock);
                HeapFree(GetProcessHeap(), 0, task);
                return;
            }
            InterlockedIncrement(&callback_state->refs);
            InterlockedIncrement(&callback_state->pending);
            ReleaseSRWLockExclusive(&wave_callback_lock);
            task->callback = proc;
            task->handle = handle;
            task->message = message;
            task->instance = instance;
            task->header = reinterpret_cast<DWORD_PTR>(header);
            task->state = callback_state;
            if (!QueueUserWorkItem(waveout_callback_thread, task, WT_EXECUTEDEFAULT)) {
                auto *state = task->state;
                InterlockedDecrement(&state->pending);
                release_wave_callback_state(state);
                HeapFree(GetProcessHeap(), 0, task);
            }
        } else if ((flags & CALLBACK_TYPEMASK) == CALLBACK_EVENT) {
            SetEvent(reinterpret_cast<HANDLE>(callback));
        } else if ((flags & CALLBACK_TYPEMASK) == CALLBACK_WINDOW) {
            using Post = BOOL (WINAPI *)(HWND, UINT, WPARAM, LPARAM);
            if(!wave_user_module)wave_user_module=LoadLibraryExW(L"user32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
            auto post = wave_user_module ? reinterpret_cast<Post>(GetProcAddress(wave_user_module, "PostMessageW")) : nullptr;
            if (post) post(reinterpret_cast<HWND>(callback), message,
                reinterpret_cast<WPARAM>(handle), reinterpret_cast<LPARAM>(header));
        }
    }
    void complete(WAVEHDR *header) {
        if (!header) return;
        AcquireSRWLockExclusive(&outstanding_lock);
        WaveOutstandingHeader **link = &outstanding;
        while (*link && (*link)->header != header) link = &(*link)->next;
        if (!*link) { ReleaseSRWLockExclusive(&outstanding_lock); return; }
        WaveOutstandingHeader *entry = *link;
        *link = entry->next;
        if (entry == outstanding_tail) { outstanding_tail = nullptr; for(auto *tail=outstanding;tail;tail=tail->next) outstanding_tail=tail; }
        ReleaseSRWLockExclusive(&outstanding_lock);
        HeapFree(GetProcessHeap(), 0, entry);
        InterlockedExchange(reinterpret_cast<volatile LONG*>(&header->dwFlags),
            LONG((header->dwFlags & ~WHDR_INQUEUE) | WHDR_DONE));
        notify(WOM_DONE, header);
    }
    uint64_t played_samples() {
        AcquireSRWLockShared(&submission_lock);
        uint64_t samples = paused ? paused_samples : 0;
        if (!paused && voice) {
            XAUDIO2_VOICE_STATE state{};
            voice->GetState(&state, 0);
            samples = state.SamplesPlayed >= samples_start ? state.SamplesPlayed - samples_start : 0;
        }
        ReleaseSRWLockShared(&submission_lock);
        return samples;
    }
};
void WaveOutputEvents::OnBufferEnd(void *context) { owner_->complete(static_cast<WAVEHDR*>(context)); }
static WaveOutput *wave_outputs;
static SRWLOCK wave_outputs_lock = SRWLOCK_INIT;
// The caller holds wave_outputs_lock.
static WaveOutput* wave_output(HWAVEOUT handle) {
    for(WaveOutput *wave=wave_outputs;wave;wave=wave->next) if(wave->handle==handle)return wave;
    return nullptr;
}
class WaveOutputRef {
public:
    explicit WaveOutputRef(HWAVEOUT handle) {
        AcquireSRWLockShared(&wave_outputs_lock);
        wave_ = wave_output(handle);
        if (wave_) InterlockedIncrement(&wave_->api_refs);
        ReleaseSRWLockShared(&wave_outputs_lock);
    }
    ~WaveOutputRef() { if (wave_) InterlockedDecrement(&wave_->api_refs); }
    WaveOutput *get() const { return wave_; }
private:
    WaveOutput *wave_;
};
static bool wave_callback_valid(DWORD_PTR callback, DWORD flags) {
    switch(flags & CALLBACK_TYPEMASK) {
    case CALLBACK_NULL: return true;
    case CALLBACK_FUNCTION: return callback != 0;
    case CALLBACK_EVENT: return callback != 0;
    case CALLBACK_WINDOW: return callback != 0;
    default: return false;
    }
}
static volatile LONG wavein_notice;
static void wavein_unsupported() {
    if (!InterlockedCompareExchange(&wavein_notice, 1, 0)) OutputDebugStringA("winmm waveIn unsupported: no capture driver\\n");
}

static float volume_scalar(LONG millibels) {
    if(millibels<=DSBVOLUME_MIN)return 0.0f;
    float value=1.0f;
    while(millibels<=-1000){value*=0.316227766f;millibels+=1000;}
    while(millibels<=-100){value*=0.891250938f;millibels+=100;}
    while(millibels<0){value*=0.988553095f;millibels+=10;}
    return value;
}

static bool valid_format(const WAVEFORMATEX *f) {
    return f && f->wFormatTag == WAVE_FORMAT_PCM && f->nChannels >= 1 && f->nChannels <= 2 &&
           (f->wBitsPerSample == 8 || f->wBitsPerSample == 16) && f->nBlockAlign == f->nChannels * (f->wBitsPerSample / 8) &&
           f->nSamplesPerSec && f->nAvgBytesPerSec == f->nSamplesPerSec * f->nBlockAlign;
}

static DS3DLISTENER default_listener() {
    DS3DLISTENER l{};
    l.dwSize=sizeof(DS3DLISTENER);
    l.vOrientFront.z=1.0f;l.vOrientTop.y=1.0f;
    l.flDistanceFactor=DS3D_DEFAULTDISTANCEFACTOR;l.flRolloffFactor=DS3D_DEFAULTROLLOFFFACTOR;l.flDopplerFactor=DS3D_DEFAULTDOPPLERFACTOR;
    return l;
}
// IEEE-754 finite check by bit pattern, so no CRT isnan/isfinite is needed.
static bool finite_float(float v) {uint32_t bits;memcpy(&bits,&v,sizeof(bits));return (bits&0x7F800000u)!=0x7F800000u;}
static bool finite_vector(const D3DVECTOR &v) {return finite_float(v.x)&&finite_float(v.y)&&finite_float(v.z);}
static bool valid_distance(float v) {return finite_float(v)&&v>=DS3D_MINDISTANCEFACTOR&&v<=DS3D_MAXDISTANCEFACTOR;}
static bool valid_rolloff(float v) {return finite_float(v)&&v>=DS3D_MINROLLOFFFACTOR&&v<=DS3D_MAXROLLOFFFACTOR;}
static bool valid_doppler(float v) {return finite_float(v)&&v>=DS3D_MINDOPPLERFACTOR&&v<=DS3D_MAXDOPPLERFACTOR;}
// Front and top must be finite and not parallel; a zero cross product also rejects a zero vector.
static bool valid_orientation(const D3DVECTOR &f,const D3DVECTOR &t) {
    if(!finite_vector(f)||!finite_vector(t))return false;
    double cx=double(f.y)*t.z-double(f.z)*t.y,cy=double(f.z)*t.x-double(f.x)*t.z,cz=double(f.x)*t.y-double(f.y)*t.x;
    return cx!=0.0||cy!=0.0||cz!=0.0;
}
static bool valid_apply(DWORD apply) {return apply==DS3D_IMMEDIATE||apply==DS3D_DEFERRED;}

class Buffer;
class VoiceEvents final : public IXAudio2VoiceCallback {
public:
    explicit VoiceEvents(Buffer *owner) : owner_(owner) {}
    void STDMETHODCALLTYPE OnVoiceProcessingPassStart(UINT32) override;
    void STDMETHODCALLTYPE OnVoiceProcessingPassEnd() override {}
    void STDMETHODCALLTYPE OnStreamEnd() override {}
    void STDMETHODCALLTYPE OnBufferStart(void *) override {}
    void STDMETHODCALLTYPE OnBufferEnd(void *) override;
    void STDMETHODCALLTYPE OnLoopEnd(void *) override;
    void STDMETHODCALLTYPE OnVoiceError(void *, HRESULT) override;
private:
    Buffer *owner_;
};

class Buffer final : public IDirectSoundBuffer8, public IDirectSoundNotify, public IDirectSound3DListener {
public:
    Buffer(bool primary, DWORD flags, DWORD bytes, const WAVEFORMATEX *format)
        : primary_(primary), flags_(flags), byte_count_(bytes), refs_(1), play_cursor_(0), frequency_(format->nSamplesPerSec),
          volume_(0), pan_(0), looping_(false), playing_(false), locked_(false), lock_offset_(0), lock_bytes_(0), voice_(nullptr),
          voice_callback_(this), start_cursor_(0), start_samples_(0), last_notify_samples_(0), notification_count_(0) {
        format_ = *format;
        block_align_ = format_.nBlockAlign;
        if (!primary_ && byte_count_) data_ = static_cast<uint8_t *>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, byte_count_));
    }
    ~Buffer() {
        stop_voice();
        if (data_) HeapFree(GetProcessHeap(), 0, data_);
    }
    bool valid() const { return primary_ || data_; }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void **out) override {
        if (!out) return E_POINTER; *out=nullptr;
        if (IsEqualIID(iid,IID_IUnknown)||IsEqualIID(iid,IID_IDirectSoundBuffer)||IsEqualIID(iid,IID_IDirectSoundBuffer8)) *out=static_cast<IDirectSoundBuffer8*>(this);
        else if (IsEqualIID(iid,IID_IDirectSoundNotify)&&(flags_&DSBCAPS_CTRLPOSITIONNOTIFY)) *out=static_cast<IDirectSoundNotify*>(this);
        else if (IsEqualIID(iid,IID_IDirectSound3DListener)&&primary_&&(flags_&DSBCAPS_CTRL3D)) *out=static_cast<IDirectSound3DListener*>(this);
        else return E_NOINTERFACE;
        AddRef(); return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return (ULONG)InterlockedIncrement(&refs_); }
    ULONG STDMETHODCALLTYPE Release() override { ULONG n=(ULONG)InterlockedDecrement(&refs_); if(!n){this->~Buffer();HeapFree(GetProcessHeap(),0,this);}return n; }
    HRESULT STDMETHODCALLTYPE GetCaps(LPDSBCAPS caps) override {
        if(!caps||caps->dwSize<sizeof(DSBCAPS))return DSERR_INVALIDPARAM;
        DWORD size=caps->dwSize; memset(caps,0,sizeof(*caps));caps->dwSize=size;caps->dwFlags=flags_;caps->dwBufferBytes=byte_count_;return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetCurrentPosition(LPDWORD play,LPDWORD write) override {
        if(primary_) {if(play)*play=0;if(write)*write=0;return S_OK;}
        HRESULT hr=voice_status();if(FAILED(hr))return hr;
        uint32_t p=current_cursor(); if(play)*play=p;
        if(write){uint32_t lead=frequency_*block_align_/50;uint32_t w=(p+lead)%byte_count_;*write=w-w%block_align_;}
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetFormat(LPWAVEFORMATEX out,DWORD cap,LPDWORD written) override {
        DWORD size=sizeof(WAVEFORMATEX);if(written)*written=size;
        if(!out)return S_OK;if(cap<size)return DSERR_INVALIDPARAM;memcpy(out,&format_,size);return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetVolume(LPLONG out) override {if(!out)return DSERR_INVALIDPARAM;*out=volume_;return S_OK;}
    HRESULT STDMETHODCALLTYPE GetPan(LPLONG out) override {if(!out)return DSERR_INVALIDPARAM;*out=pan_;return S_OK;}
    HRESULT STDMETHODCALLTYPE GetFrequency(LPDWORD out) override {if(!out)return DSERR_INVALIDPARAM;*out=frequency_;return S_OK;}
    HRESULT STDMETHODCALLTYPE GetStatus(LPDWORD out) override {if(!out)return DSERR_INVALIDPARAM;*out=dsound_core::play_status(playing_,looping_,voice_status());return S_OK;}
    HRESULT STDMETHODCALLTYPE Initialize(LPDIRECTSOUND,LPCDSBUFFERDESC) override {return DSERR_ALREADYINITIALIZED;}
    HRESULT STDMETHODCALLTYPE Lock(DWORD offset,DWORD bytes,LPVOID *p1,LPDWORD n1,LPVOID *p2,LPDWORD n2,DWORD flags) override {
        if(!p1||!n1||!p2||!n2||primary_||!data_)return DSERR_INVALIDPARAM;
        *p1=*p2=nullptr;*n1=*n2=0;
        if(flags&DSBLOCK_FROMWRITECURSOR) offset=write_cursor();
        dsound_core::Regions regions{};dsound_core::Ring ring(data_,byte_count_,block_align_);
        if(!ring.lock(offset,bytes,(flags&DSBLOCK_ENTIREBUFFER)!=0,regions))return DSERR_INVALIDCALL;
        locked_=true;lock_offset_=ring.lock_offset();lock_bytes_=ring.lock_bytes();
        *p1=data_+lock_offset_;*n1=regions.first_bytes;if(regions.second_bytes){*p2=data_;*n2=regions.second_bytes;}return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Play(DWORD,DWORD,DWORD flags) override {
        if(primary_)return DSERR_INVALIDCALL;
        HRESULT hr=ensure_engine();if(FAILED(hr))return hr;
        hr=voice_status();if(FAILED(hr))return hr;
        if(!voice_){hr=engine->CreateSourceVoice(&voice_,&format_,0,XAUDIO2_DEFAULT_FREQ_RATIO,&voice_callback_);if(SUCCEEDED(hr)&&!voice_)hr=E_FAIL;if(FAILED(hr)){if(voice_){voice_->DestroyVoice();voice_=nullptr;}return voice_result(hr);}hr=apply_controls();if(FAILED(hr)){voice_->DestroyVoice();voice_=nullptr;return voice_result(hr);}}
        InterlockedIncrement(&generation_);
        XAUDIO2_BUFFER b{};b.AudioBytes=byte_count_;b.pAudioData=data_;b.pContext=reinterpret_cast<void*>(static_cast<uintptr_t>(generation_));b.PlayBegin=play_cursor_/block_align_;b.PlayLength=byte_count_/block_align_-b.PlayBegin;
        looping_=(flags&DSBPLAY_LOOPING)!=0;if(looping_){b.LoopBegin=0;b.LoopLength=byte_count_/block_align_;b.LoopCount=XAUDIO2_LOOP_INFINITE;}
        hr=dsound_core::submit_buffer(voice_,&b,playing_);if(FAILED(hr))return voice_result(hr);
        XAUDIO2_VOICE_STATE state{};voice_->GetState(&state,0);start_samples_=state.SamplesPlayed;
        start_cursor_=play_cursor_;last_notify_samples_=0;
        hr=dsound_core::start_buffer(voice_,playing_);return FAILED(hr)?voice_result(hr):voice_status();
    }
    HRESULT STDMETHODCALLTYPE SetCurrentPosition(DWORD position) override {
        if(primary_||!byte_count_||position>=byte_count_||position%block_align_)return DSERR_INVALIDPARAM;
        HRESULT status=voice_status();if(FAILED(status))return status;
        bool restart=playing_;if(restart){HRESULT hr=voice_->Stop(0);playing_=false;if(FAILED(hr))return voice_result(hr);InterlockedIncrement(&generation_);hr=voice_->FlushSourceBuffers();if(FAILED(hr))return voice_result(hr);}
        play_cursor_=position;if(restart)return Play(0,0,looping_?DSBPLAY_LOOPING:0);return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetFormat(LPCWAVEFORMATEX format) override {
        if(!primary_||!valid_format(format))return DSERR_BADFORMAT;primary_format=*format;format_=*format;block_align_=format_.nBlockAlign;frequency_=format_.nSamplesPerSec;return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetVolume(LONG value) override {
        if(!(flags_&DSBCAPS_CTRLVOLUME))return DSERR_CONTROLUNAVAIL;if(value<DSBVOLUME_MIN||value>DSBVOLUME_MAX)return DSERR_INVALIDPARAM;
        volume_=value;if(voice_){HRESULT hr=voice_status();return FAILED(hr)?hr:voice_result(voice_->SetVolume(volume_scalar(value),0));}return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetPan(LONG value) override {
        if(!(flags_&DSBCAPS_CTRLPAN))return DSERR_CONTROLUNAVAIL;if(value<DSBPAN_LEFT||value>DSBPAN_RIGHT)return DSERR_INVALIDPARAM;
        pan_=value;if(voice_){HRESULT hr=voice_status();return FAILED(hr)?hr:voice_result(apply_pan());}return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetFrequency(DWORD value) override {
        if(!(flags_&DSBCAPS_CTRLFREQUENCY))return DSERR_CONTROLUNAVAIL;if(value!=DSBFREQUENCY_ORIGINAL&&(value<DSBFREQUENCY_MIN||value>DSBFREQUENCY_MAX))return DSERR_INVALIDPARAM;
        frequency_=value==DSBFREQUENCY_ORIGINAL?format_.nSamplesPerSec:value;if(voice_){HRESULT hr=voice_status();return FAILED(hr)?hr:voice_result(voice_->SetFrequencyRatio(float(frequency_)/format_.nSamplesPerSec,0));}return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Stop() override {HRESULT hr=voice_status();if(voice_&&playing_){play_cursor_=current_cursor();HRESULT stop=voice_->Stop(0);if(SUCCEEDED(hr))hr=voice_result(stop);}playing_=false;signal_stop();return hr;}
    HRESULT STDMETHODCALLTYPE Unlock(LPVOID p1,DWORD n1,LPVOID p2,DWORD n2) override {
        if(!locked_||p1!=data_+lock_offset_||n1>lock_bytes_||((n2!=0)!=(p2==data_))||n1+n2!=lock_bytes_)return DSERR_INVALIDPARAM;
        DWORD expected_first=byte_count_-lock_offset_;if(expected_first>lock_bytes_)expected_first=lock_bytes_;
        if(n1!=expected_first||n2!=lock_bytes_-expected_first)return DSERR_INVALIDPARAM;
        locked_=false;lock_bytes_=0;return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Restore() override {return voice_status();}
    HRESULT STDMETHODCALLTYPE SetFX(DWORD,LPDSEFFECTDESC,LPDWORD) override {return DSERR_FXUNAVAILABLE;}
    HRESULT STDMETHODCALLTYPE AcquireResources(DWORD,DWORD,LPDWORD) override {return DSERR_UNSUPPORTED;}
    HRESULT STDMETHODCALLTYPE GetObjectInPath(REFGUID,DWORD,REFGUID,LPVOID *out) override {if(out)*out=nullptr;return DSERR_OBJECTNOTFOUND;}
    HRESULT STDMETHODCALLTYPE SetNotificationPositions(DWORD count,LPCDSBPOSITIONNOTIFY positions) override {
        if(count>64||(!positions&&count))return DSERR_INVALIDPARAM;
        for(DWORD i=0;i<count;++i)if(!positions[i].hEventNotify||(positions[i].dwOffset!=DSBPN_OFFSETSTOP&&positions[i].dwOffset>=byte_count_))return DSERR_INVALIDPARAM;
        notification_count_=0;
        // Event handles belong to the caller; this in-process object only signals them.
        for(DWORD i=0;i<count;++i)if(positions[i].hEventNotify)notifications_[notification_count_++]={positions[i].dwOffset,positions[i].hEventNotify};
        return S_OK;
    }
    // IDirectSound3DListener: state only; the console engine has no spatial mixer, so values round-trip without changing output.
    HRESULT STDMETHODCALLTYPE GetAllParameters(LPDS3DLISTENER out) override {
        if(!out||out->dwSize<sizeof(DS3DLISTENER))return DSERR_INVALIDPARAM;
        DWORD size=out->dwSize;*out=listener_;out->dwSize=size;return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetDistanceFactor(D3DVALUE *out) override {if(!out)return DSERR_INVALIDPARAM;*out=listener_.flDistanceFactor;return S_OK;}
    HRESULT STDMETHODCALLTYPE GetDopplerFactor(D3DVALUE *out) override {if(!out)return DSERR_INVALIDPARAM;*out=listener_.flDopplerFactor;return S_OK;}
    HRESULT STDMETHODCALLTYPE GetOrientation(D3DVECTOR *front,D3DVECTOR *top) override {
        if(!front&&!top)return DSERR_INVALIDPARAM;
        if(front)*front=listener_.vOrientFront;if(top)*top=listener_.vOrientTop;return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetPosition(D3DVECTOR *out) override {if(!out)return DSERR_INVALIDPARAM;*out=listener_.vPosition;return S_OK;}
    HRESULT STDMETHODCALLTYPE GetRolloffFactor(D3DVALUE *out) override {if(!out)return DSERR_INVALIDPARAM;*out=listener_.flRolloffFactor;return S_OK;}
    HRESULT STDMETHODCALLTYPE GetVelocity(D3DVECTOR *out) override {if(!out)return DSERR_INVALIDPARAM;*out=listener_.vVelocity;return S_OK;}
    HRESULT STDMETHODCALLTYPE SetAllParameters(LPCDS3DLISTENER in,DWORD apply) override {
        if(!in||in->dwSize<sizeof(DS3DLISTENER)||!valid_apply(apply))return DSERR_INVALIDPARAM;
        if(!finite_vector(in->vPosition)||!finite_vector(in->vVelocity)||!valid_orientation(in->vOrientFront,in->vOrientTop))return DSERR_INVALIDPARAM;
        if(!valid_distance(in->flDistanceFactor)||!valid_rolloff(in->flRolloffFactor)||!valid_doppler(in->flDopplerFactor))return DSERR_INVALIDPARAM;
        DS3DLISTENER value=*in;value.dwSize=sizeof(DS3DLISTENER);
        deferred_=value;if(apply==DS3D_IMMEDIATE)listener_=value;return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetDistanceFactor(D3DVALUE value,DWORD apply) override {
        if(!valid_distance(value)||!valid_apply(apply))return DSERR_INVALIDPARAM;
        deferred_.flDistanceFactor=value;if(apply==DS3D_IMMEDIATE)listener_.flDistanceFactor=value;return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetDopplerFactor(D3DVALUE value,DWORD apply) override {
        if(!valid_doppler(value)||!valid_apply(apply))return DSERR_INVALIDPARAM;
        deferred_.flDopplerFactor=value;if(apply==DS3D_IMMEDIATE)listener_.flDopplerFactor=value;return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetOrientation(D3DVALUE xf,D3DVALUE yf,D3DVALUE zf,D3DVALUE xt,D3DVALUE yt,D3DVALUE zt,DWORD apply) override {
        D3DVECTOR front{xf,yf,zf},top{xt,yt,zt};
        if(!valid_orientation(front,top)||!valid_apply(apply))return DSERR_INVALIDPARAM;
        deferred_.vOrientFront=front;deferred_.vOrientTop=top;
        if(apply==DS3D_IMMEDIATE){listener_.vOrientFront=front;listener_.vOrientTop=top;}return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetPosition(D3DVALUE x,D3DVALUE y,D3DVALUE z,DWORD apply) override {
        D3DVECTOR value{x,y,z};if(!finite_vector(value)||!valid_apply(apply))return DSERR_INVALIDPARAM;
        deferred_.vPosition=value;if(apply==DS3D_IMMEDIATE)listener_.vPosition=value;return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetRolloffFactor(D3DVALUE value,DWORD apply) override {
        if(!valid_rolloff(value)||!valid_apply(apply))return DSERR_INVALIDPARAM;
        deferred_.flRolloffFactor=value;if(apply==DS3D_IMMEDIATE)listener_.flRolloffFactor=value;return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetVelocity(D3DVALUE x,D3DVALUE y,D3DVALUE z,DWORD apply) override {
        D3DVECTOR value{x,y,z};if(!finite_vector(value)||!valid_apply(apply))return DSERR_INVALIDPARAM;
        deferred_.vVelocity=value;if(apply==DS3D_IMMEDIATE)listener_.vVelocity=value;return S_OK;
    }
    HRESULT STDMETHODCALLTYPE CommitDeferredSettings() override {listener_=deferred_;return S_OK;}
    uint32_t current_cursor() {
        if(!voice_||!playing_||FAILED(voice_status()))return play_cursor_;
        XAUDIO2_VOICE_STATE state{};voice_->GetState(&state,0);
        uint64_t played=state.SamplesPlayed>=start_samples_?state.SamplesPlayed-start_samples_:0;
        uint64_t position=uint64_t(start_cursor_)+played*block_align_;
        if(looping_)position%=byte_count_;else if(position>=byte_count_){play_cursor_=byte_count_-block_align_;playing_=false;return play_cursor_;}
        return uint32_t(position-position%block_align_);
    }
    uint32_t write_cursor(){uint32_t p=current_cursor();uint32_t lead=frequency_*block_align_/50;uint32_t w=byte_count_?(p+lead)%byte_count_:0;return w-w%block_align_;}
    void callback_pass() {
        if(!playing_||!byte_count_||FAILED(voice_status()))return;
        XAUDIO2_VOICE_STATE state{};voice_->GetState(&state,0);
        uint64_t played=state.SamplesPlayed>=start_samples_?state.SamplesPlayed-start_samples_:0;
        dsound_core::Ring ring(data_,byte_count_,block_align_);
        for(DWORD i=0;i<notification_count_;++i){DWORD target=notifications_[i].offset;
            if(target!=DSBPN_OFFSETSTOP&&ring.crossed(last_notify_samples_,played,start_cursor_,target,looping_))SetEvent(notifications_[i].event);
        }
        last_notify_samples_=played;
    }
    void callback_end(void* context){if(reinterpret_cast<uintptr_t>(context)!=static_cast<uintptr_t>(generation_))return;playing_=false;signal_stop();}
    void callback_error(HRESULT hr){InterlockedCompareExchange(&voice_error_,FAILED(hr)?hr:E_FAIL,0);playing_=false;}
    bool is_primary()const{return primary_;}
    DWORD bytes()const{return byte_count_;}
    void copy_from(const Buffer& other){if(!primary_&&data_&&other.data_&&byte_count_==other.byte_count_)memcpy(data_,other.data_,byte_count_);}
private:
    void stop_voice(){if(voice_){voice_->Stop(0);voice_->FlushSourceBuffers();voice_->DestroyVoice();voice_=nullptr;}}
    HRESULT voice_status(){HRESULT hr=live_engine_status();return FAILED(hr)?hr:dsound_core::to_dsound(InterlockedCompareExchange(&voice_error_,0,0));}
    HRESULT voice_result(HRESULT hr){if(dsound_core::device_invalidated(hr))callback_error(hr);return dsound_core::to_dsound(hr);}
    HRESULT apply_controls(){HRESULT hr=voice_->SetVolume(volume_scalar(volume_),0);if(SUCCEEDED(hr))hr=apply_pan();if(SUCCEEDED(hr))hr=voice_->SetFrequencyRatio(float(frequency_)/format_.nSamplesPerSec,0);return hr;}
    HRESULT apply_pan(){float left=pan_>0?1.0f-float(pan_)/DSBPAN_RIGHT:1.0f;float right=pan_<0?1.0f+float(pan_)/-DSBPAN_LEFT:1.0f;if(format_.nChannels==1){float matrix[2]={left,right};return voice_->SetOutputMatrix(master,1,2,matrix,0);}else{float matrix[4]={left,0.0f,0.0f,right};return voice_->SetOutputMatrix(master,2,2,matrix,0);}}
    void signal_stop(){for(DWORD i=0;i<notification_count_;++i)if(notifications_[i].offset==DSBPN_OFFSETSTOP)SetEvent(notifications_[i].event);}
    bool primary_;DWORD flags_,byte_count_;LONG refs_;WAVEFORMATEX format_{};DWORD block_align_;uint8_t *data_=nullptr;
    volatile LONG voice_error_=0;
    volatile LONG generation_=0;   // bumped before every flush: stale OnBufferEnd callbacks carry an old value
    DWORD play_cursor_,frequency_;LONG volume_,pan_;bool looping_,playing_,locked_;DWORD lock_offset_,lock_bytes_;
    IXAudio2SourceVoice *voice_;VoiceEvents voice_callback_;DWORD start_cursor_;uint64_t start_samples_,last_notify_samples_;
    struct Note{DWORD offset;HANDLE event;};Note notifications_[64]{};DWORD notification_count_;
    DS3DLISTENER listener_=default_listener(),deferred_=default_listener();
};

void VoiceEvents::OnVoiceProcessingPassStart(UINT32){owner_->callback_pass();}
void VoiceEvents::OnBufferEnd(void* context){owner_->callback_end(context);}
void VoiceEvents::OnLoopEnd(void*){owner_->callback_pass();}
void VoiceEvents::OnVoiceError(void*,HRESULT hr){owner_->callback_error(hr);}

class Device final : public IDirectSound8 {
public:
    Device():refs_(1){}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid,void **out)override{if(!out)return E_POINTER;*out=nullptr;if(IsEqualIID(iid,IID_IUnknown)||IsEqualIID(iid,IID_IDirectSound)||IsEqualIID(iid,IID_IDirectSound8)){*out=this;AddRef();return S_OK;}return E_NOINTERFACE;}
    ULONG STDMETHODCALLTYPE AddRef()override{return (ULONG)InterlockedIncrement(&refs_);}
    ULONG STDMETHODCALLTYPE Release()override{ULONG n=(ULONG)InterlockedDecrement(&refs_);if(!n){this->~Device();HeapFree(GetProcessHeap(),0,this);}return n;}
    HRESULT STDMETHODCALLTYPE CreateSoundBuffer(LPCDSBUFFERDESC desc,LPLPDIRECTSOUNDBUFFER out,IUnknown *outer)override{
        if(!out)return E_POINTER;*out=nullptr;if(outer)return DSERR_NOAGGREGATION;if(!desc||desc->dwSize<sizeof(DSBUFFERDESC))return DSERR_INVALIDPARAM;
        HRESULT hr=ensure_engine();if(FAILED(hr))return hr;
        bool primary=(desc->dwFlags&DSBCAPS_PRIMARYBUFFER)!=0;const WAVEFORMATEX *format=primary?&primary_format:desc->lpwfxFormat;
        if(!format)format=&primary_format;if(!valid_format(format))return DSERR_BADFORMAT;
        DWORD bytes=primary?0:desc->dwBufferBytes;if(!primary&&(!bytes||bytes>16u*1024u*1024u||bytes%format->nBlockAlign))return DSERR_INVALIDPARAM;
        if((desc->dwFlags&DSBCAPS_CTRL3D)&&!primary)return E_NOINTERFACE;
        void *mem=HeapAlloc(GetProcessHeap(),HEAP_ZERO_MEMORY,sizeof(Buffer));if(!mem)return E_OUTOFMEMORY;
        auto *buffer=new(mem) Buffer(primary,desc->dwFlags,bytes,format);if(!buffer->valid()){buffer->~Buffer();HeapFree(GetProcessHeap(),0,mem);return E_OUTOFMEMORY;}
        *out=reinterpret_cast<IDirectSoundBuffer*>(static_cast<IDirectSoundBuffer8*>(buffer));return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetCaps(LPDSCAPS caps)override{if(!caps||caps->dwSize<sizeof(DSCAPS))return DSERR_INVALIDPARAM;DWORD size=caps->dwSize;memset(caps,0,sizeof(*caps));caps->dwSize=size;caps->dwFlags=DSCAPS_PRIMARYSTEREO|DSCAPS_PRIMARY16BIT|DSCAPS_SECONDARYMONO|DSCAPS_SECONDARYSTEREO|DSCAPS_SECONDARY8BIT|DSCAPS_SECONDARY16BIT;caps->dwMinSecondarySampleRate=100;caps->dwMaxSecondarySampleRate=200000;return S_OK;}
    HRESULT STDMETHODCALLTYPE DuplicateSoundBuffer(LPDIRECTSOUNDBUFFER original,LPLPDIRECTSOUNDBUFFER out)override{
        if(!out)return E_POINTER;*out=nullptr;if(!original)return DSERR_INVALIDPARAM;IDirectSoundBuffer8 *source=nullptr;HRESULT hr=original->QueryInterface(IID_IDirectSoundBuffer8,reinterpret_cast<void**>(&source));if(FAILED(hr))return hr;
        DSBCAPS caps{};caps.dwSize=sizeof(caps);hr=source->GetCaps(&caps);WAVEFORMATEX fmt{};DWORD size=0;if(SUCCEEDED(hr))hr=source->GetFormat(&fmt,sizeof(fmt),&size);
        if(SUCCEEDED(hr)){DSBUFFERDESC desc{};desc.dwSize=sizeof(desc);desc.dwFlags=caps.dwFlags;desc.dwBufferBytes=caps.dwBufferBytes;desc.lpwfxFormat=&fmt;hr=CreateSoundBuffer(&desc,out,nullptr);if(SUCCEEDED(hr)&&caps.dwBufferBytes){IDirectSoundBuffer8 *dest=nullptr;hr=(*out)->QueryInterface(IID_IDirectSoundBuffer8,reinterpret_cast<void**>(&dest));if(SUCCEEDED(hr)){void *a=nullptr,*b=nullptr,*sa=nullptr,*sb=nullptr;DWORD an=0,bn=0,san=0,sbn=0;hr=source->Lock(0,caps.dwBufferBytes,&sa,&san,&sb,&sbn,DSBLOCK_ENTIREBUFFER);if(SUCCEEDED(hr))hr=dest->Lock(0,caps.dwBufferBytes,&a,&an,&b,&bn,DSBLOCK_ENTIREBUFFER);if(SUCCEEDED(hr)){memcpy(a,sa,an);if(bn)memcpy(b,sb,bn);HRESULT unlock=dest->Unlock(a,an,b,bn);if(SUCCEEDED(hr))hr=unlock;}if(sa)source->Unlock(sa,san,sb,sbn);dest->Release();}}}
        source->Release();return hr;
    }
    HRESULT STDMETHODCALLTYPE SetCooperativeLevel(HWND hwnd,DWORD level)override{if(!hwnd||level<DSSCL_NORMAL||level>DSSCL_WRITEPRIMARY)return DSERR_INVALIDPARAM;return S_OK;}
    HRESULT STDMETHODCALLTYPE Compact()override{return S_OK;}
    HRESULT STDMETHODCALLTYPE GetSpeakerConfig(LPDWORD out)override{if(!out)return DSERR_INVALIDPARAM;*out=DSSPEAKER_COMBINED(DSSPEAKER_STEREO,DSSPEAKER_GEOMETRY_WIDE);return S_OK;}
    HRESULT STDMETHODCALLTYPE SetSpeakerConfig(DWORD config)override{return DSSPEAKER_CONFIG(config)==DSSPEAKER_STEREO||DSSPEAKER_CONFIG(config)==DSSPEAKER_HEADPHONE?S_OK:DSERR_UNSUPPORTED;}
    HRESULT STDMETHODCALLTYPE Initialize(LPCGUID)override{return DSERR_ALREADYINITIALIZED;}
    HRESULT STDMETHODCALLTYPE VerifyCertification(LPDWORD out)override{if(!out)return DSERR_INVALIDPARAM;*out=DS_UNCERTIFIED;return S_OK;}
private:
    LONG refs_;
};

static HRESULT enumerate_a(LPDSENUMCALLBACKA callback,LPVOID context){if(!callback)return DSERR_INVALIDPARAM;HRESULT hr=ensure_engine();if(FAILED(hr))return hr;callback(&default_playback_id,"Default Audio Device","XAudio2 default render device",context);return S_OK;}
static HRESULT enumerate_w(LPDSENUMCALLBACKW callback,LPVOID context){if(!callback)return DSERR_INVALIDPARAM;HRESULT hr=ensure_engine();if(FAILED(hr))return hr;callback(&default_playback_id,L"Default Audio Device",L"XAudio2 default render device",context);return S_OK;}
static HRESULT create_device(LPCGUID id,LPDIRECTSOUND8 *out,IUnknown *outer){if(!out)return E_POINTER;*out=nullptr;if(outer)return DSERR_NOAGGREGATION;if(id&&!IsEqualGUID(*id,default_playback_id))return DSERR_NODRIVER;HRESULT hr=ensure_engine();if(FAILED(hr))return hr;void *mem=HeapAlloc(GetProcessHeap(),HEAP_ZERO_MEMORY,sizeof(Device));if(!mem)return E_OUTOFMEMORY;*out=new(mem)Device;return S_OK;}
}

extern "C" __declspec(dllexport) UINT WINAPI XbnWaveOutGetNumDevs(){return SUCCEEDED(ensure_engine())?1:0;}
extern "C" __declspec(dllexport) MMRESULT WINAPI XbnWaveOutGetDevCapsA(UINT_PTR id,LPWAVEOUTCAPSA caps,UINT size){if(!caps||size<sizeof(*caps))return MMSYSERR_INVALPARAM;if(id!=WAVE_MAPPER&&id!=0)return MMSYSERR_BADDEVICEID;memset(caps,0,sizeof(*caps));caps->wMid=1;caps->wPid=1;caps->vDriverVersion=1;{const char name[]="XAudio2 default output";for(unsigned i=0;i<sizeof(name);++i)caps->szPname[i]=name[i];}caps->dwFormats=0x000FFFFFu;caps->wChannels=2;caps->dwSupport=WAVECAPS_SAMPLEACCURATE;return SUCCEEDED(ensure_engine())?MMSYSERR_NOERROR:MMSYSERR_NODRIVER;}
extern "C" __declspec(dllexport) MMRESULT WINAPI XbnWaveOutGetDevCapsW(UINT_PTR id,LPWAVEOUTCAPSW caps,UINT size){if(!caps||size<sizeof(*caps))return MMSYSERR_INVALPARAM;if(id!=WAVE_MAPPER&&id!=0)return MMSYSERR_BADDEVICEID;memset(caps,0,sizeof(*caps));caps->wMid=1;caps->wPid=1;caps->vDriverVersion=1;static const WCHAR name[]=L"XAudio2 default output";memcpy(caps->szPname,name,sizeof(name));caps->dwFormats=0x000FFFFFu;caps->wChannels=2;caps->dwSupport=WAVECAPS_SAMPLEACCURATE;return SUCCEEDED(ensure_engine())?MMSYSERR_NOERROR:MMSYSERR_NODRIVER;}
extern "C" __declspec(dllexport) MMRESULT WINAPI XbnWaveOutOpen(LPHWAVEOUT out,UINT id,LPCWAVEFORMATEX format,DWORD_PTR callback,DWORD_PTR instance,DWORD flags){if(!format)return MMSYSERR_INVALPARAM;if(!valid_format(format))return WAVERR_BADFORMAT;if(flags&WAVE_FORMAT_QUERY)return MMSYSERR_NOERROR;if(!out)return MMSYSERR_INVALPARAM;*out=nullptr;if(id!=WAVE_MAPPER&&id!=0)return MMSYSERR_BADDEVICEID;if(!wave_callback_valid(callback,flags))return MMSYSERR_INVALPARAM;HRESULT hr=ensure_engine();if(FAILED(hr)||!engine||!master)return MMSYSERR_NODRIVER;void *mem=HeapAlloc(GetProcessHeap(),HEAP_ZERO_MEMORY,sizeof(WaveOutput));if(!mem)return MMSYSERR_NOMEM;auto *w=new(mem)WaveOutput;w->callback_state=static_cast<WaveCallbackState*>(HeapAlloc(GetProcessHeap(),HEAP_ZERO_MEMORY,sizeof(WaveCallbackState)));if(!w->callback_state){w->~WaveOutput();HeapFree(GetProcessHeap(),0,w);return MMSYSERR_NOMEM;}w->callback_state->refs=1;w->handle=reinterpret_cast<HWAVEOUT>(w);w->format=*format;w->callback=callback;w->instance=instance;w->flags=flags;hr=engine->CreateSourceVoice(&w->voice,format,0,XAUDIO2_DEFAULT_FREQ_RATIO,&w->events);if(SUCCEEDED(hr)&&!w->voice)hr=E_FAIL;if(FAILED(hr)){if(w->voice){w->voice->DestroyVoice();w->voice=nullptr;}release_wave_callback_state(w->callback_state);w->~WaveOutput();HeapFree(GetProcessHeap(),0,w);return MMSYSERR_NODRIVER;}AcquireSRWLockExclusive(&wave_outputs_lock);w->next=wave_outputs;wave_outputs=w;ReleaseSRWLockExclusive(&wave_outputs_lock);*out=w->handle;w->notify(WOM_OPEN,nullptr);return MMSYSERR_NOERROR;}
extern "C" __declspec(dllexport) MMRESULT WINAPI XbnWaveOutPrepareHeader(HWAVEOUT handle,LPWAVEHDR header,UINT size){WaveOutputRef ref(handle);if(!ref.get())return MMSYSERR_INVALHANDLE;if(!header||size<sizeof(*header))return MMSYSERR_INVALPARAM;if(header->dwFlags&WHDR_PREPARED)return MMSYSERR_NOERROR;header->dwFlags=(header->dwFlags&~WHDR_DONE)|WHDR_PREPARED;header->dwBytesRecorded=0;return MMSYSERR_NOERROR;}
extern "C" __declspec(dllexport) MMRESULT WINAPI XbnWaveOutUnprepareHeader(HWAVEOUT handle,LPWAVEHDR header,UINT size){WaveOutputRef ref(handle);if(!ref.get())return MMSYSERR_INVALHANDLE;if(!header||size<sizeof(*header))return MMSYSERR_INVALPARAM;if(!(header->dwFlags&WHDR_PREPARED))return WAVERR_UNPREPARED;if(header->dwFlags&WHDR_INQUEUE)return WAVERR_STILLPLAYING;header->dwFlags&=~(WHDR_PREPARED|WHDR_DONE);return MMSYSERR_NOERROR;}
extern "C" __declspec(dllexport) MMRESULT WINAPI XbnWaveOutWrite(HWAVEOUT handle,LPWAVEHDR header,UINT size){
    WaveOutputRef ref(handle);WaveOutput* wave=ref.get();if(!wave)return MMSYSERR_INVALHANDLE;
    if(!wave->voice)return MMSYSERR_NODRIVER;
    if(!header||size<sizeof(*header))return MMSYSERR_INVALPARAM;
    if(!(header->dwFlags&WHDR_PREPARED))return WAVERR_UNPREPARED;
    if(header->dwFlags&WHDR_INQUEUE)return WAVERR_STILLPLAYING;
    if(!header->lpData||!header->dwBufferLength||header->dwBufferLength%wave->format.nBlockAlign)return MMSYSERR_INVALPARAM;
    XAUDIO2_BUFFER buffer{};buffer.AudioBytes=header->dwBufferLength;buffer.pAudioData=reinterpret_cast<const BYTE*>(header->lpData);buffer.pContext=header;
    DWORD old_flags=header->dwFlags;
    auto *entry=static_cast<WaveOutstandingHeader*>(HeapAlloc(GetProcessHeap(),HEAP_ZERO_MEMORY,sizeof(WaveOutstandingHeader)));
    if(!entry)return MMSYSERR_NOMEM;
    entry->header=header;
    AcquireSRWLockExclusive(&wave->submission_lock);
    if(wave->resetting){ReleaseSRWLockExclusive(&wave->submission_lock);HeapFree(GetProcessHeap(),0,entry);return WAVERR_STILLPLAYING;}
    header->dwFlags=(old_flags&~WHDR_DONE)|WHDR_PREPARED|WHDR_INQUEUE;
    AcquireSRWLockExclusive(&wave->outstanding_lock);entry->next=nullptr;if(wave->outstanding_tail)wave->outstanding_tail->next=entry;else wave->outstanding=entry;wave->outstanding_tail=entry;ReleaseSRWLockExclusive(&wave->outstanding_lock);
    HRESULT hr=wave->voice->SubmitSourceBuffer(&buffer);
    if(FAILED(hr)){
        AcquireSRWLockExclusive(&wave->outstanding_lock);WaveOutstandingHeader **link=&wave->outstanding;while(*link&&*link!=entry)link=&(*link)->next;if(*link)*link=entry->next;if(entry==wave->outstanding_tail){wave->outstanding_tail=nullptr;for(auto *tail=wave->outstanding;tail;tail=tail->next)wave->outstanding_tail=tail;}ReleaseSRWLockExclusive(&wave->outstanding_lock);
        HeapFree(GetProcessHeap(),0,entry);header->dwFlags=old_flags;ReleaseSRWLockExclusive(&wave->submission_lock);return MMSYSERR_ERROR;
    }
    if(!wave->paused)hr=wave->voice->Start(0);
    if(FAILED(hr)){wave->voice->FlushSourceBuffers();wave->complete(header);ReleaseSRWLockExclusive(&wave->submission_lock);return MMSYSERR_ERROR;}
    ReleaseSRWLockExclusive(&wave->submission_lock);return MMSYSERR_NOERROR;
}
extern "C" __declspec(dllexport) MMRESULT WINAPI XbnWaveOutGetPosition(HWAVEOUT handle,LPMMTIME time,UINT size){WaveOutputRef ref(handle);WaveOutput* wave=ref.get();if(!wave)return MMSYSERR_INVALHANDLE;if(!time||size<sizeof(*time))return MMSYSERR_INVALPARAM;uint64_t samples=wave->played_samples();switch(time->wType){case TIME_BYTES:time->u.cb=DWORD(samples*wave->format.nBlockAlign);break;case TIME_SAMPLES:time->u.sample=DWORD(samples);break;case TIME_MS:time->u.ms=DWORD(samples*1000/wave->format.nSamplesPerSec);break;default:time->wType=TIME_BYTES;time->u.cb=DWORD(samples*wave->format.nBlockAlign);break;}return MMSYSERR_NOERROR;}
extern "C" __declspec(dllexport) MMRESULT WINAPI XbnWaveOutReset(HWAVEOUT handle){
    WaveOutputRef ref(handle);WaveOutput* wave=ref.get();if(!wave)return MMSYSERR_INVALHANDLE;if(!wave->voice)return MMSYSERR_NODRIVER;
    AcquireSRWLockExclusive(&wave->submission_lock);if(wave->resetting){ReleaseSRWLockExclusive(&wave->submission_lock);return MMSYSERR_NOERROR;}wave->resetting=true;
    HRESULT stop=wave->voice->Stop(0);HRESULT flush=SUCCEEDED(stop)?wave->voice->FlushSourceBuffers():stop;ReleaseSRWLockExclusive(&wave->submission_lock);if(FAILED(flush)){AcquireSRWLockExclusive(&wave->submission_lock);wave->resetting=false;ReleaseSRWLockExclusive(&wave->submission_lock);return MMSYSERR_ERROR;}
    for(;;){AcquireSRWLockShared(&wave->outstanding_lock);WAVEHDR *header=wave->outstanding?wave->outstanding->header:nullptr;ReleaseSRWLockShared(&wave->outstanding_lock);if(!header)break;wave->complete(header);}
    LONG own_callbacks=0;AcquireSRWLockShared(&wave_callback_lock);for(auto *active=wave_callback_active;active;active=active->next)if(active->state==wave->callback_state&&active->thread==GetCurrentThreadId())++own_callbacks;ReleaseSRWLockShared(&wave_callback_lock);
    while(InterlockedCompareExchange(&wave->callback_state->pending,0,0)>own_callbacks)Sleep(0);
    AcquireSRWLockExclusive(&wave->submission_lock);XAUDIO2_VOICE_STATE state{};wave->voice->GetState(&state,0);wave->samples_start=state.SamplesPlayed;wave->paused_samples=0;
    wave->resetting=false;ReleaseSRWLockExclusive(&wave->submission_lock);return MMSYSERR_NOERROR;
}
extern "C" __declspec(dllexport) MMRESULT WINAPI XbnWaveOutPause(HWAVEOUT handle){WaveOutputRef ref(handle);WaveOutput* wave=ref.get();if(!wave)return MMSYSERR_INVALHANDLE;if(!wave->voice)return MMSYSERR_NODRIVER;AcquireSRWLockExclusive(&wave->submission_lock);if(wave->resetting){ReleaseSRWLockExclusive(&wave->submission_lock);return WAVERR_STILLPLAYING;}if(wave->paused){ReleaseSRWLockExclusive(&wave->submission_lock);return MMSYSERR_NOERROR;}HRESULT hr=wave->voice->Stop(0);if(FAILED(hr)){ReleaseSRWLockExclusive(&wave->submission_lock);return MMSYSERR_ERROR;}XAUDIO2_VOICE_STATE state{};wave->voice->GetState(&state,0);wave->paused_samples=state.SamplesPlayed>=wave->samples_start?state.SamplesPlayed-wave->samples_start:0;wave->paused=true;ReleaseSRWLockExclusive(&wave->submission_lock);return MMSYSERR_NOERROR;}
extern "C" __declspec(dllexport) MMRESULT WINAPI XbnWaveOutRestart(HWAVEOUT handle){WaveOutputRef ref(handle);WaveOutput* wave=ref.get();if(!wave)return MMSYSERR_INVALHANDLE;if(!wave->voice)return MMSYSERR_NODRIVER;AcquireSRWLockExclusive(&wave->submission_lock);if(wave->resetting){ReleaseSRWLockExclusive(&wave->submission_lock);return WAVERR_STILLPLAYING;}if(!wave->paused){ReleaseSRWLockExclusive(&wave->submission_lock);return MMSYSERR_NOERROR;}HRESULT hr=wave->voice->Start(0);if(FAILED(hr)){ReleaseSRWLockExclusive(&wave->submission_lock);return MMSYSERR_ERROR;}XAUDIO2_VOICE_STATE state{};wave->voice->GetState(&state,0);wave->samples_start=state.SamplesPlayed-wave->paused_samples;wave->paused=false;ReleaseSRWLockExclusive(&wave->submission_lock);return MMSYSERR_NOERROR;}
extern "C" __declspec(dllexport) MMRESULT WINAPI XbnWaveOutSetVolume(HWAVEOUT handle,DWORD volume){WaveOutputRef ref(handle);WaveOutput* wave=ref.get();if(!wave)return MMSYSERR_INVALHANDLE;if(!wave->voice)return MMSYSERR_NODRIVER;float channels[2]={float(LOWORD(volume))/65535.0f,float(HIWORD(volume))/65535.0f};if(FAILED(wave->voice->SetChannelVolumes(wave->format.nChannels,channels,0)))return MMSYSERR_ERROR;wave->volume=volume;return MMSYSERR_NOERROR;}
extern "C" __declspec(dllexport) MMRESULT WINAPI XbnWaveOutGetVolume(HWAVEOUT handle,LPDWORD volume){WaveOutputRef ref(handle);WaveOutput* wave=ref.get();if(!wave)return MMSYSERR_INVALHANDLE;if(!volume)return MMSYSERR_INVALPARAM;*volume=wave->volume;return MMSYSERR_NOERROR;}
extern "C" __declspec(dllexport) MMRESULT WINAPI XbnWaveOutClose(HWAVEOUT handle){AcquireSRWLockExclusive(&wave_outputs_lock);WaveOutput* wave=wave_output(handle);if(!wave){ReleaseSRWLockExclusive(&wave_outputs_lock);return MMSYSERR_INVALHANDLE;}if(wave_outputs==wave)wave_outputs=wave->next;else{WaveOutput *previous=wave_outputs;while(previous&&previous->next!=wave)previous=previous->next;if(previous)previous->next=wave->next;}ReleaseSRWLockExclusive(&wave_outputs_lock);while(InterlockedCompareExchange(&wave->api_refs,0,0))Sleep(1);AcquireSRWLockShared(&wave->outstanding_lock);bool has_outstanding=wave->outstanding!=nullptr;ReleaseSRWLockShared(&wave->outstanding_lock);if(has_outstanding){AcquireSRWLockExclusive(&wave_outputs_lock);wave->next=wave_outputs;wave_outputs=wave;ReleaseSRWLockExclusive(&wave_outputs_lock);return WAVERR_STILLPLAYING;}AcquireSRWLockExclusive(&wave_callback_lock);InterlockedExchange(&wave->callback_state->closed,1);ReleaseSRWLockExclusive(&wave_callback_lock);LONG own_callback=0;AcquireSRWLockShared(&wave_callback_lock);for(auto *active=wave_callback_active;active;active=active->next)if(active->state==wave->callback_state&&active->thread==GetCurrentThreadId())++own_callback;ReleaseSRWLockShared(&wave_callback_lock);while(InterlockedCompareExchange(&wave->callback_state->pending,0,0)>own_callback)Sleep(1);if(wave->voice)wave->voice->DestroyVoice();wave->notify(WOM_CLOSE,nullptr);wave->closed=true;release_wave_callback_state(wave->callback_state);wave->voice=nullptr;wave->~WaveOutput();HeapFree(GetProcessHeap(),0,wave);return MMSYSERR_NOERROR;}
extern "C" __declspec(dllexport) UINT WINAPI XbnWaveInGetNumDevs(){wavein_unsupported();return 0;}
extern "C" __declspec(dllexport) MMRESULT WINAPI XbnWaveInGetDevCapsA(UINT_PTR,LPWAVEINCAPSA,UINT){wavein_unsupported();return MMSYSERR_NODRIVER;}
extern "C" __declspec(dllexport) MMRESULT WINAPI XbnWaveInGetDevCapsW(UINT_PTR,LPWAVEINCAPSW,UINT){wavein_unsupported();return MMSYSERR_NODRIVER;}
extern "C" __declspec(dllexport) MMRESULT WINAPI XbnWaveInGetPosition(HWAVEIN,LPMMTIME,UINT){wavein_unsupported();return MMSYSERR_NODRIVER;}
extern "C" __declspec(dllexport) MMRESULT WINAPI XbnWaveInStart(HWAVEIN){wavein_unsupported();return MMSYSERR_NODRIVER;}
extern "C" __declspec(dllexport) MMRESULT WINAPI XbnWaveInStop(HWAVEIN){wavein_unsupported();return MMSYSERR_NODRIVER;}
extern "C" __declspec(dllexport) MMRESULT WINAPI XbnWaveInOpen(LPHWAVEIN out,UINT,LPCWAVEFORMATEX,DWORD_PTR,DWORD_PTR,DWORD){wavein_unsupported();if(out)*out=nullptr;return MMSYSERR_NODRIVER;}
extern "C" __declspec(dllexport) MMRESULT WINAPI XbnWaveInClose(HWAVEIN){wavein_unsupported();return MMSYSERR_NODRIVER;}
extern "C" __declspec(dllexport) MMRESULT WINAPI XbnWaveInPrepareHeader(HWAVEIN,LPWAVEHDR,UINT){wavein_unsupported();return MMSYSERR_NODRIVER;}
extern "C" __declspec(dllexport) MMRESULT WINAPI XbnWaveInUnprepareHeader(HWAVEIN,LPWAVEHDR,UINT){wavein_unsupported();return MMSYSERR_NODRIVER;}
extern "C" __declspec(dllexport) MMRESULT WINAPI XbnWaveInAddBuffer(HWAVEIN,LPWAVEHDR,UINT){wavein_unsupported();return MMSYSERR_NODRIVER;}
extern "C" __declspec(dllexport) MMRESULT WINAPI XbnWaveInReset(HWAVEIN){wavein_unsupported();return MMSYSERR_NODRIVER;}
extern "C" __declspec(dllexport) HRESULT WINAPI DirectSoundCreate(LPCGUID id,LPDIRECTSOUND *out,LPUNKNOWN outer){return create_device(id,reinterpret_cast<LPDIRECTSOUND8*>(out),outer);}
extern "C" __declspec(dllexport) HRESULT WINAPI DirectSoundCreate8(LPCGUID id,LPDIRECTSOUND8 *out,LPUNKNOWN outer){return create_device(id,out,outer);}
extern "C" __declspec(dllexport) HRESULT WINAPI DirectSoundEnumerateA(LPDSENUMCALLBACKA cb,LPVOID ctx){return enumerate_a(cb,ctx);}
extern "C" __declspec(dllexport) HRESULT WINAPI DirectSoundEnumerateW(LPDSENUMCALLBACKW cb,LPVOID ctx){return enumerate_w(cb,ctx);}
extern "C" __declspec(dllexport) HRESULT WINAPI GetDeviceID(LPCGUID source,LPGUID destination){if(!source||!destination)return DSERR_INVALIDPARAM;if(IsEqualGUID(*source,default_playback_id)){*destination=default_playback_id;return S_OK;}return DSERR_NODRIVER;}
extern "C" __declspec(dllexport) HRESULT WINAPI DirectSoundCaptureEnumerateA(LPDSENUMCALLBACKA cb,LPVOID){if(!cb)return DSERR_INVALIDPARAM;return DSERR_NODRIVER;}
extern "C" __declspec(dllexport) HRESULT WINAPI DirectSoundCaptureEnumerateW(LPDSENUMCALLBACKW cb,LPVOID){if(!cb)return DSERR_INVALIDPARAM;return DSERR_NODRIVER;}
// No capture driver: the out pointer is cleared, aggregation is refused, and the answer stays DSERR_NODRIVER.
static HRESULT no_capture(void **out,IUnknown *outer){if(!out)return E_POINTER;*out=nullptr;if(outer)return DSERR_NOAGGREGATION;return DSERR_NODRIVER;}
extern "C" __declspec(dllexport) HRESULT WINAPI DirectSoundCaptureCreate(LPCGUID,LPDIRECTSOUNDCAPTURE *out,LPUNKNOWN outer){return no_capture(reinterpret_cast<void**>(out),outer);}
extern "C" __declspec(dllexport) HRESULT WINAPI DirectSoundCaptureCreate8(LPCGUID,LPDIRECTSOUNDCAPTURE8 *out,LPUNKNOWN outer){return no_capture(reinterpret_cast<void**>(out),outer);}
extern "C" __declspec(dllexport) HRESULT WINAPI DirectSoundFullDuplexCreate(LPCGUID,LPCGUID,LPCDSCBUFFERDESC,LPCDSBUFFERDESC,HWND,DWORD,LPDIRECTSOUNDFULLDUPLEX *fd,LPDIRECTSOUNDCAPTUREBUFFER8 *capture,LPDIRECTSOUNDBUFFER8 *render,LPUNKNOWN outer){
    if(capture)*capture=nullptr;if(render)*render=nullptr;
    if(!fd)return E_POINTER;*fd=nullptr;if(outer)return DSERR_NOAGGREGATION;return DSERR_NODRIVER;
}
