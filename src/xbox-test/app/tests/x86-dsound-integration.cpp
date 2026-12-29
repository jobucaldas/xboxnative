// SPDX-License-Identifier: GPL-3.0-or-later
// PE32 DirectSound guest fixture and Wine host runner. The guest calls the real
// XAudio2-backed dsound.dll only through the x86 COM marshallers.
#ifdef X86_DSOUND_GUEST
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <objbase.h>
#include <mmsystem.h>
#include <initguid.h>
#include <dsound.h>
#include <stdio.h>
#include <string.h>

int main() {
    IDirectSound8 *device = nullptr;
    HRESULT hr = DirectSoundCreate8(nullptr, &device, nullptr);
    if (FAILED(hr) || !device) return 10;
    if (device->Initialize(nullptr) != DSERR_ALREADYINITIALIZED) return 33;
    if (FAILED(device->SetCooperativeLevel(reinterpret_cast<HWND>(1), DSSCL_PRIORITY))) return 11;

    DSBUFFERDESC primary_desc{};
    primary_desc.dwSize = sizeof(primary_desc);
    primary_desc.dwFlags = DSBCAPS_PRIMARYBUFFER;
    IDirectSoundBuffer *primary = nullptr;
    if (FAILED(device->CreateSoundBuffer(&primary_desc, &primary, nullptr))) return 12;
    WAVEFORMATEX format{WAVE_FORMAT_PCM, 2, 48000, 192000, 4, 16, 0};
    if (FAILED(primary->SetFormat(&format))) return 13;

    // A primary without CTRL3D exposes no listener; a CTRL3D primary does.
    IDirectSound3DListener *no_listener = nullptr;
    if (primary->QueryInterface(IID_IDirectSound3DListener, reinterpret_cast<void **>(&no_listener)) != E_NOINTERFACE || no_listener) return 100;
    DSBUFFERDESC primary3d_desc{};
    primary3d_desc.dwSize = sizeof(primary3d_desc);
    primary3d_desc.dwFlags = DSBCAPS_PRIMARYBUFFER | DSBCAPS_CTRL3D | DSBCAPS_CTRLVOLUME;
    IDirectSoundBuffer *primary3d = nullptr;
    if (FAILED(device->CreateSoundBuffer(&primary3d_desc, &primary3d, nullptr)) || !primary3d) return 101;
    IDirectSound3DListener *listener = nullptr;
    if (FAILED(primary3d->QueryInterface(IID_IDirectSound3DListener, reinterpret_cast<void **>(&listener))) || !listener) return 102;
    IUnknown *buffer_identity = nullptr, *listener_identity = nullptr;
    if (FAILED(primary3d->QueryInterface(IID_IUnknown, reinterpret_cast<void **>(&buffer_identity))) || !buffer_identity) return 103;
    if (FAILED(listener->QueryInterface(IID_IUnknown, reinterpret_cast<void **>(&listener_identity))) || !listener_identity) return 103;
    const bool same_identity = buffer_identity == listener_identity;
    listener_identity->Release();
    buffer_identity->Release();
    if (!same_identity) return 134;

    DS3DLISTENER all{};
    all.dwSize = sizeof(all);
    if (FAILED(listener->GetAllParameters(&all))) return 104;
    if (all.dwSize != sizeof(all) ||
        all.vPosition.x != 0.0f || all.vPosition.y != 0.0f || all.vPosition.z != 0.0f ||
        all.vVelocity.x != 0.0f || all.vVelocity.y != 0.0f || all.vVelocity.z != 0.0f ||
        all.vOrientFront.x != 0.0f || all.vOrientFront.y != 0.0f || all.vOrientFront.z != 1.0f ||
        all.vOrientTop.x != 0.0f || all.vOrientTop.y != 1.0f || all.vOrientTop.z != 0.0f ||
        all.flDistanceFactor != 1.0f || all.flRolloffFactor != 1.0f || all.flDopplerFactor != 1.0f) return 105;

    // DS3D_IMMEDIATE is visible at once; DS3D_DEFERRED only after CommitDeferredSettings.
    D3DVECTOR pos{}, vel{}, front{}, top{};
    float scalar = 0.0f;
    if (FAILED(listener->SetPosition(1.0f, 2.0f, 3.0f, DS3D_IMMEDIATE)) || FAILED(listener->GetPosition(&pos)) ||
        pos.x != 1.0f || pos.y != 2.0f || pos.z != 3.0f) return 106;
    if (FAILED(listener->SetVelocity(4.0f, 5.0f, 6.0f, DS3D_DEFERRED)) || FAILED(listener->GetVelocity(&vel)) ||
        vel.x != 0.0f || vel.y != 0.0f || vel.z != 0.0f) return 107;
    if (FAILED(listener->SetOrientation(1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, DS3D_IMMEDIATE)) ||
        FAILED(listener->GetOrientation(&front, &top)) ||
        front.x != 1.0f || front.y != 0.0f || front.z != 0.0f || top.x != 0.0f || top.y != 1.0f || top.z != 0.0f) return 108;
    if (FAILED(listener->GetOrientation(&front, nullptr)) || FAILED(listener->GetOrientation(nullptr, &top))) return 109;
    if (FAILED(listener->SetDistanceFactor(2.0f, DS3D_IMMEDIATE)) || FAILED(listener->GetDistanceFactor(&scalar)) || scalar != 2.0f) return 110;
    if (FAILED(listener->SetRolloffFactor(3.0f, DS3D_DEFERRED)) || FAILED(listener->GetRolloffFactor(&scalar)) || scalar != 1.0f) return 111;
    if (FAILED(listener->SetDopplerFactor(4.0f, DS3D_DEFERRED)) || FAILED(listener->GetDopplerFactor(&scalar)) || scalar != 1.0f) return 112;
    if (FAILED(listener->CommitDeferredSettings())) return 113;
    if (FAILED(listener->GetVelocity(&vel)) || vel.x != 4.0f || vel.y != 5.0f || vel.z != 6.0f) return 114;
    if (FAILED(listener->GetRolloffFactor(&scalar)) || scalar != 3.0f) return 115;
    if (FAILED(listener->GetDopplerFactor(&scalar)) || scalar != 4.0f) return 116;

    DS3DLISTENER set_all{};
    set_all.dwSize = sizeof(set_all);
    set_all.vPosition = {7.0f, 8.0f, 9.0f};
    set_all.vOrientFront = {0.0f, 0.0f, 1.0f};
    set_all.vOrientTop = {0.0f, 1.0f, 0.0f};
    set_all.flDistanceFactor = 0.5f;
    set_all.flRolloffFactor = 0.0f;
    set_all.flDopplerFactor = 10.0f;
    if (FAILED(listener->SetAllParameters(&set_all, DS3D_IMMEDIATE))) return 117;
    DS3DLISTENER read_back{};
    read_back.dwSize = sizeof(read_back);
    if (FAILED(listener->GetAllParameters(&read_back)) || read_back.vPosition.x != 7.0f || read_back.vPosition.z != 9.0f ||
        read_back.flDistanceFactor != 0.5f || read_back.flRolloffFactor != 0.0f || read_back.flDopplerFactor != 10.0f) return 118;
    set_all.vPosition = {-1.0f, -2.0f, -3.0f};
    if (FAILED(listener->SetAllParameters(&set_all, DS3D_DEFERRED)) || FAILED(listener->GetPosition(&pos)) || pos.x != 7.0f) return 119;
    if (FAILED(listener->CommitDeferredSettings()) || FAILED(listener->GetPosition(&pos)) || pos.x != -1.0f || pos.z != -3.0f) return 120;

    // Invalid arguments are rejected and leave the state untouched.
    const DWORD nan_bits = 0x7FC00000u, inf_bits = 0x7F800000u;
    float nan_value = 0.0f, inf_value = 0.0f;
    memcpy(&nan_value, &nan_bits, sizeof(nan_value));
    memcpy(&inf_value, &inf_bits, sizeof(inf_value));
    if (listener->GetAllParameters(nullptr) != DSERR_INVALIDPARAM) return 121;
    DS3DLISTENER small_size{};
    small_size.dwSize = sizeof(small_size) - 4;
    if (listener->GetAllParameters(&small_size) != DSERR_INVALIDPARAM || listener->SetAllParameters(&small_size, DS3D_IMMEDIATE) != DSERR_INVALIDPARAM) return 122;
    if (listener->SetAllParameters(nullptr, DS3D_IMMEDIATE) != DSERR_INVALIDPARAM) return 123;
    if (listener->GetDistanceFactor(nullptr) != DSERR_INVALIDPARAM || listener->GetDopplerFactor(nullptr) != DSERR_INVALIDPARAM ||
        listener->GetRolloffFactor(nullptr) != DSERR_INVALIDPARAM || listener->GetPosition(nullptr) != DSERR_INVALIDPARAM ||
        listener->GetVelocity(nullptr) != DSERR_INVALIDPARAM || listener->GetOrientation(nullptr, nullptr) != DSERR_INVALIDPARAM) return 124;
    if (listener->SetPosition(0.0f, 0.0f, 0.0f, 2) != DSERR_INVALIDPARAM || listener->SetDistanceFactor(1.0f, 2) != DSERR_INVALIDPARAM) return 125;
    if (listener->SetDistanceFactor(0.0f, DS3D_IMMEDIATE) != DSERR_INVALIDPARAM || listener->SetDistanceFactor(-1.0f, DS3D_IMMEDIATE) != DSERR_INVALIDPARAM ||
        listener->SetDistanceFactor(nan_value, DS3D_IMMEDIATE) != DSERR_INVALIDPARAM || listener->SetDistanceFactor(inf_value, DS3D_IMMEDIATE) != DSERR_INVALIDPARAM) return 126;
    if (listener->SetRolloffFactor(-0.5f, DS3D_IMMEDIATE) != DSERR_INVALIDPARAM || listener->SetRolloffFactor(10.5f, DS3D_IMMEDIATE) != DSERR_INVALIDPARAM ||
        listener->SetRolloffFactor(nan_value, DS3D_IMMEDIATE) != DSERR_INVALIDPARAM) return 127;
    if (listener->SetDopplerFactor(-0.5f, DS3D_IMMEDIATE) != DSERR_INVALIDPARAM || listener->SetDopplerFactor(10.5f, DS3D_IMMEDIATE) != DSERR_INVALIDPARAM ||
        listener->SetDopplerFactor(inf_value, DS3D_IMMEDIATE) != DSERR_INVALIDPARAM) return 128;
    if (listener->SetOrientation(0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, DS3D_IMMEDIATE) != DSERR_INVALIDPARAM ||
        listener->SetOrientation(0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 2.0f, DS3D_IMMEDIATE) != DSERR_INVALIDPARAM ||
        listener->SetOrientation(nan_value, 0.0f, 1.0f, 0.0f, 1.0f, 0.0f, DS3D_IMMEDIATE) != DSERR_INVALIDPARAM ||
        listener->SetOrientation(0.0f, 0.0f, 1.0f, inf_value, 1.0f, 0.0f, DS3D_IMMEDIATE) != DSERR_INVALIDPARAM) return 129;
    if (listener->SetPosition(nan_value, 0.0f, 0.0f, DS3D_IMMEDIATE) != DSERR_INVALIDPARAM || listener->SetVelocity(0.0f, inf_value, 0.0f, DS3D_IMMEDIATE) != DSERR_INVALIDPARAM) return 130;
    DS3DLISTENER bad_all = set_all;
    bad_all.vOrientTop = bad_all.vOrientFront;
    if (listener->SetAllParameters(&bad_all, DS3D_IMMEDIATE) != DSERR_INVALIDPARAM) return 131;
    if (FAILED(listener->GetDistanceFactor(&scalar)) || scalar != 0.5f || FAILED(listener->GetPosition(&pos)) || pos.x != -1.0f) return 132;

    // A secondary buffer cannot be 3D.
    DSBUFFERDESC sec3d_desc{};
    sec3d_desc.dwSize = sizeof(sec3d_desc);
    sec3d_desc.dwFlags = DSBCAPS_CTRL3D;
    sec3d_desc.dwBufferBytes = 4096;
    sec3d_desc.lpwfxFormat = &format;
    IDirectSoundBuffer *sec3d = reinterpret_cast<IDirectSoundBuffer *>(1);
    if (device->CreateSoundBuffer(&sec3d_desc, &sec3d, nullptr) != E_NOINTERFACE || sec3d != nullptr) return 133;

    listener->Release();
    primary3d->Release();

    DSBUFFERDESC desc{};
    desc.dwSize = sizeof(desc);
    desc.dwFlags = DSBCAPS_CTRLVOLUME | DSBCAPS_CTRLPAN | DSBCAPS_CTRLFREQUENCY |
                   DSBCAPS_CTRLPOSITIONNOTIFY | DSBCAPS_GETCURRENTPOSITION2;
    desc.dwBufferBytes = 4096;
    desc.lpwfxFormat = &format;
    IDirectSoundBuffer *buffer = nullptr;
    if (FAILED(device->CreateSoundBuffer(&desc, &buffer, nullptr))) return 14;

    IDirectSoundBuffer8 *buffer8 = nullptr;
    if (FAILED(buffer->QueryInterface(IID_IDirectSoundBuffer8, reinterpret_cast<void **>(&buffer8))) || !buffer8) return 15;
    IUnknown *identity = nullptr;
    if (FAILED(buffer->QueryInterface(IID_IUnknown, reinterpret_cast<void **>(&identity))) || !identity) return 16;
    identity->Release();
    IDirectSoundNotify *notify = nullptr;
    if (FAILED(buffer->QueryInterface(IID_IDirectSoundNotify, reinterpret_cast<void **>(&notify))) || !notify) return 30;

    DSBUFFERDESC no_notify_desc = desc;
    no_notify_desc.dwFlags &= ~DSBCAPS_CTRLPOSITIONNOTIFY;
    IDirectSoundBuffer *no_notify = nullptr;
    if (FAILED(device->CreateSoundBuffer(&no_notify_desc, &no_notify, nullptr))) return 17;
    IDirectSoundNotify *unexpected = nullptr;
    if (no_notify->QueryInterface(IID_IDirectSoundNotify, reinterpret_cast<void **>(&unexpected)) != E_NOINTERFACE || unexpected) return 18;
    no_notify->Release();

    void *first = nullptr, *second = nullptr;
    DWORD first_bytes = 0, second_bytes = 0;
    if (FAILED(buffer->Lock(4092, 16, &first, &first_bytes, &second, &second_bytes, 0))) return 19;
    if (first_bytes != 4 || second_bytes != 12 || !first || !second) return 20;
    memset(first, 0, first_bytes);
    memset(second, 0, second_bytes);
    if (FAILED(buffer->Unlock(first, first_bytes, second, second_bytes))) return 21;

    HANDLE event = CreateEventA(nullptr, TRUE, FALSE, nullptr);
    if (!event) return 22;
    DSBPOSITIONNOTIFY position{1024, event};
    if (FAILED(notify->SetNotificationPositions(1, &position))) return 23;
    if (FAILED(buffer->Play(0, 0, DSBPLAY_LOOPING))) return 24;
    DWORD before = 0, after = 0;
    if (FAILED(buffer->GetCurrentPosition(&before, nullptr))) return 25;
    for (unsigned i = 0; i < 100; ++i) {
        WaitForSingleObject(event, 10);
        if (FAILED(buffer->GetCurrentPosition(&after, nullptr))) return 26;
        if (after != before) break;
    }
    if (after == before) return 27;

    if (FAILED(buffer->SetVolume(-1000)) || FAILED(buffer->SetPan(-500)) || FAILED(buffer->SetFrequency(44100))) return 28;
    LONG volume = 0, pan = 0;
    DWORD frequency = 0;
    if (FAILED(buffer->GetVolume(&volume)) || volume != -1000 ||
        FAILED(buffer->GetPan(&pan)) || pan != -500 ||
        FAILED(buffer->GetFrequency(&frequency)) || frequency != 44100) return 29;
    if (WaitForSingleObject(event, 2000) != WAIT_OBJECT_0) return 31;

    HANDLE other = CreateEventA(nullptr, FALSE, FALSE, nullptr);
    HANDLE tail = CreateEventA(nullptr, FALSE, TRUE, nullptr);
    HANDLE tail2 = CreateEventA(nullptr, FALSE, TRUE, nullptr);
    if (!other || !tail || !tail2) return 33;
    // Wait-any with two signaled auto-reset events must consume only index 0.
    HANDLE auto_pair[2] = {tail, tail2};
    if (WaitForMultipleObjects(2, auto_pair, FALSE, 0) != WAIT_OBJECT_0) return 34;
    if (WaitForSingleObject(tail, 0) != WAIT_TIMEOUT) return 35;
    if (WaitForSingleObject(tail2, 0) != WAIT_OBJECT_0) return 36;
    // Wait-all failing with an unsignaled handle must not consume the signaled auto-reset event.
    if (!SetEvent(tail)) return 37;
    HANDLE fail_all[2] = {other, tail};
    if (WaitForMultipleObjects(2, fail_all, TRUE, 0) != WAIT_TIMEOUT) return 38;
    if (WaitForSingleObject(tail, 0) != WAIT_OBJECT_0) return 39;
    // Blocking WaitForMultipleObjects (finite and INFINITE) woken by the DirectSound notify event.
    if (!ResetEvent(event)) return 40;
    HANDLE notify_any[2] = {other, event};
    if (WaitForMultipleObjects(2, notify_any, FALSE, 2000) != WAIT_OBJECT_0 + 1) return 41;
    if (!ResetEvent(event)) return 42;
    if (WaitForMultipleObjects(2, notify_any, FALSE, INFINITE) != WAIT_OBJECT_0 + 1) return 43;
    // Blocking atomic WaitForMultipleObjects (bWaitAll=TRUE) woken by the DirectSound notify event.
    if (!ResetEvent(event) || !SetEvent(tail)) return 44;
    HANDLE notify_all[2] = {tail, event};
    if (WaitForMultipleObjects(2, notify_all, TRUE, 2000) != WAIT_OBJECT_0) return 45;
    if (WaitForSingleObject(tail, 0) != WAIT_TIMEOUT) return 46;

    if (FAILED(buffer->Stop())) return 32;

    notify->Release();
    buffer8->Release();
    buffer->Release();
    primary->Release();
    device->Release();
    CloseHandle(tail2);
    CloseHandle(tail);
    CloseHandle(other);
    CloseHandle(event);
    // Deferred COM path: CoCreateInstance(CLSID_DirectSound / CLSID_DirectSound8) must
    // return an uninitialized proxy whose host device is created only in Initialize().
    if (FAILED(CoInitialize(nullptr))) return 50;
    IDirectSound *uninit_ds = nullptr;
    if (FAILED(CoCreateInstance(CLSID_DirectSound, nullptr, CLSCTX_INPROC_SERVER, IID_IDirectSound, reinterpret_cast<void **>(&uninit_ds))) || !uninit_ds) return 51;
    if (uninit_ds->Compact() != DSERR_UNINITIALIZED) return 52;
    if (uninit_ds->Release() != 0) return 53;

    IUnknown *com_unk = nullptr;
    if (FAILED(CoCreateInstance(CLSID_DirectSound8, nullptr, CLSCTX_INPROC_SERVER, IID_IUnknown, reinterpret_cast<void **>(&com_unk))) || !com_unk) return 54;
    IDirectSound8 *com_ds8 = nullptr;
    if (FAILED(com_unk->QueryInterface(IID_IDirectSound8, reinterpret_cast<void **>(&com_ds8))) || !com_ds8) return 55;
    IDirectSound *com_ds = nullptr;
    if (FAILED(com_unk->QueryInterface(IID_IDirectSound, reinterpret_cast<void **>(&com_ds))) || !com_ds) return 56;

    IDirectSoundBuffer *pre_buf = reinterpret_cast<IDirectSoundBuffer *>(1);
    if (com_ds8->CreateSoundBuffer(&desc, &pre_buf, nullptr) != DSERR_UNINITIALIZED || pre_buf != nullptr) return 57;
    DSCAPS caps{};
    caps.dwSize = sizeof(caps);
    if (com_ds8->GetCaps(&caps) != DSERR_UNINITIALIZED) return 58;
    IDirectSoundBuffer *pre_dup = reinterpret_cast<IDirectSoundBuffer *>(1);
    if (com_ds8->DuplicateSoundBuffer(nullptr, &pre_dup) != DSERR_UNINITIALIZED || pre_dup != nullptr) return 59;
    if (com_ds8->SetCooperativeLevel(reinterpret_cast<HWND>(1), DSSCL_PRIORITY) != DSERR_UNINITIALIZED) return 60;
    if (com_ds8->Compact() != DSERR_UNINITIALIZED) return 61;
    DWORD spk = 0, cert = 0;
    if (com_ds8->GetSpeakerConfig(&spk) != DSERR_UNINITIALIZED) return 62;
    if (com_ds8->SetSpeakerConfig(DSSPEAKER_STEREO) != DSERR_UNINITIALIZED) return 63;
    if (com_ds8->VerifyCertification(&cert) != DSERR_UNINITIALIZED) return 64;

    const GUID bad_guid{0x12345678u, 0x1234u, 0x5678u, {1, 2, 3, 4, 5, 6, 7, 8}};
    if (com_ds8->Initialize(&bad_guid) != DSERR_NODRIVER) return 65;
    if (com_ds8->Compact() != DSERR_UNINITIALIZED) return 66;

    if (FAILED(com_ds8->Initialize(nullptr))) return 67;
    if (com_ds->Initialize(nullptr) != DSERR_ALREADYINITIALIZED) return 68;
    if (com_ds8->Initialize(nullptr) != DSERR_ALREADYINITIALIZED) return 69;

    IUnknown *com_unk2 = nullptr;
    if (FAILED(com_ds8->QueryInterface(IID_IUnknown, reinterpret_cast<void **>(&com_unk2))) || com_unk2 != com_unk) return 70;
    if (FAILED(com_ds8->SetCooperativeLevel(reinterpret_cast<HWND>(1), DSSCL_PRIORITY))) return 71;
    if (FAILED(com_ds8->GetCaps(&caps)) || caps.dwFlags == 0) return 72;
    if (FAILED(com_ds8->Compact())) return 73;
    if (FAILED(com_ds8->GetSpeakerConfig(&spk)) || spk == 0) return 74;
    if (FAILED(com_ds8->VerifyCertification(&cert))) return 75;

    IDirectSoundBuffer *com_buf = nullptr;
    if (FAILED(com_ds8->CreateSoundBuffer(&desc, &com_buf, nullptr)) || !com_buf) return 76;
    void *c1 = nullptr, *c2 = nullptr;
    DWORD cn1 = 0, cn2 = 0;
    if (FAILED(com_buf->Lock(0, 256, &c1, &cn1, &c2, &cn2, 0)) || !c1 || cn1 != 256) return 77;
    memset(c1, 0, cn1);
    if (FAILED(com_buf->Unlock(c1, cn1, c2, cn2))) return 78;
    com_buf->Release();

    DSBUFFERDESC1 legacy_primary{};
    legacy_primary.dwSize = 20;
    legacy_primary.dwFlags = DSBCAPS_PRIMARYBUFFER;
    IDirectSoundBuffer *legacy_primary_buf = nullptr;
    if (FAILED(com_ds8->CreateSoundBuffer(reinterpret_cast<LPCDSBUFFERDESC>(&legacy_primary), &legacy_primary_buf, nullptr)) || !legacy_primary_buf) return 80;
    legacy_primary_buf->Release();

    DSBUFFERDESC1 legacy_desc{};
    legacy_desc.dwSize = 20;
    legacy_desc.dwBufferBytes = 4096;
    legacy_desc.lpwfxFormat = &format;
    IDirectSoundBuffer *legacy_buf = nullptr;
    if (FAILED(com_ds8->CreateSoundBuffer(reinterpret_cast<LPCDSBUFFERDESC>(&legacy_desc), &legacy_buf, nullptr)) || !legacy_buf) return 81;
    legacy_buf->Release();

    DSBUFFERDESC1 bad_desc{};
    bad_desc.dwFlags = DSBCAPS_PRIMARYBUFFER;
    IDirectSoundBuffer *bad_buf = reinterpret_cast<IDirectSoundBuffer *>(1);
    bad_desc.dwSize = 24;
    if (com_ds8->CreateSoundBuffer(reinterpret_cast<LPCDSBUFFERDESC>(&bad_desc), &bad_buf, nullptr) != DSERR_INVALIDPARAM || bad_buf != nullptr) return 82;
    bad_desc.dwSize = 16;
    bad_buf = reinterpret_cast<IDirectSoundBuffer *>(1);
    if (com_ds8->CreateSoundBuffer(reinterpret_cast<LPCDSBUFFERDESC>(&bad_desc), &bad_buf, nullptr) != DSERR_INVALIDPARAM || bad_buf != nullptr) return 83;

    com_unk2->Release();
    com_ds->Release();
    com_ds8->Release();
    if (com_unk->Release() != 0) return 79;
    CoUninitialize();

    puts("X86-DSOUND PASS: create, wrap lock, looping cursor, controls, notify QI/event, WFMO, CoCreateInstance deferred init, releases");
    return 0;
}
#else
#include <winsock2.h>
#include <windows.h>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <vector>
#include <initguid.h>
#include "../host/x86/x86_play.h"

static bool audit_dsound_slots() {
    // Expected DWORD stack slots (including this) in the MinGW dsound.h order.
    static constexpr unsigned device_arities[] = {3,1,1,4,2,3,3,1,2,2,2,2};
    static constexpr unsigned buffer_arities[] = {3,1,1,2,3,4,2,2,2,2,3,8,4,2,2,2,2,2,1,5,1,4,4,5};
    static constexpr unsigned notify_arities[] = {3,1,1,3};
    static constexpr unsigned listener_arities[] = {3,1,1,2,2,2,3,2,2,2,3,3,3,8,5,3,5,1};
    struct Expected { const char *name; const unsigned *arities; unsigned slots; };
    static constexpr Expected expected[] = {
        {"IDirectSound8", device_arities, sizeof(device_arities) / sizeof(device_arities[0])},
        {"IDirectSoundBuffer8", buffer_arities, sizeof(buffer_arities) / sizeof(buffer_arities[0])},
        {"IDirectSoundNotify", notify_arities, sizeof(notify_arities) / sizeof(notify_arities[0])},
        {"IDirectSound3DListener", listener_arities, sizeof(listener_arities) / sizeof(listener_arities[0])},
    };
    x86::Host host;
    x86::register_dsound_com(host.com, host);
    for (const auto &item : expected) {
        const auto &iface = host.com.by_name(item.name);
        if (iface.slots != item.slots) {
            std::fprintf(stderr, "DirectSound slot audit: %s has %u slots, expected %u\\n", item.name, iface.slots, item.slots);
            return false;
        }
        for (unsigned slot = 3; slot < iface.slots; ++slot) {
            auto method = iface.methods.find(slot);
            if (method == iface.methods.end() || method->second.argc != item.arities[slot]) {
                std::fprintf(stderr, "DirectSound slot audit: %s slot=%u expected argc=%u actual=%u\\n", item.name, slot,
                             item.arities[slot], method == iface.methods.end() ? 0 : method->second.argc);
                return false;
            }
        }
    }
    return true;
}

int main(int argc, char **argv) {
    if (!audit_dsound_slots()) {
        std::fprintf(stderr, "X86-DSOUND FAIL: DirectSound slot/arity audit against dsound.h\\n");
        return 1;
    }
    if (argc != 3) { std::fprintf(stderr, "usage: x86-dsound-integration <dsound.dll> <guest.exe>\n"); return 2; }
    HMODULE shim = LoadLibraryA(argv[1]);
    if (!shim) { std::fprintf(stderr, "FAIL: LoadLibrary dsound shim: %lu\n", GetLastError()); return 2; }
    if (!GetProcAddress(shim, "XbnWaveOutGetNumDevs")) {
        std::fprintf(stderr, "FAIL: loaded DLL is not Play's DirectSound shim (%s)\n", argv[1]);
        return 2;
    }
    std::ifstream f(argv[2], std::ios::binary);
    if (!f) { std::fprintf(stderr, "FAIL: cannot open guest fixture\n"); return 2; }
    std::vector<uint8_t> image{std::istreambuf_iterator<char>(f), {}};
    std::string output;
    unsigned factory_calls = 0;
    auto result = x86::run_image(image, "dsound-fixture.exe", "dsound-fixture.exe", [&output](const std::string &s) { output += s; }, nullptr,
        500ull * 1000 * 1000, nullptr, false, nullptr, nullptr, [shim, &factory_calls](x86::Host &host) {
            host.dsound_factory = [shim, &factory_calls](const void *id, uintptr_t *out) -> uintptr_t {
                ++factory_calls;
                using Create = HRESULT (WINAPI *)(LPCGUID, LPDIRECTSOUND8 *, LPUNKNOWN);
                auto create = reinterpret_cast<Create>(GetProcAddress(shim, "DirectSoundCreate8"));
                if (!out || !create) return E_NOINTERFACE;
                *out = 0;
                IDirectSound8 *device = nullptr;
                HRESULT hr = create(static_cast<LPCGUID>(id), &device, nullptr);
                *out = reinterpret_cast<uintptr_t>(device);
                return static_cast<uint32_t>(hr);
            };
        });
    if (!result.fault.empty()) std::fprintf(stderr, "X86-DSOUND FAIL: %s: %s\n", result.fault_kind.c_str(), result.fault.c_str());
    if (!output.empty()) std::fwrite(output.data(), 1, output.size(), stdout);
    // Expected factory invocations: DirectSoundCreate8 (1), failed Initialize(&bad_guid) (1),
    // and successful Initialize(nullptr) (1). Neither CoCreateInstance nor double-Initialize calls it.
    bool passed = result.loaded && result.finished && result.exit_code == 0 &&
                  factory_calls == 3 &&
                  output.find("X86-DSOUND PASS:") != std::string::npos;
    std::printf("X86-DSOUND %s: interpreter loaded=%d finished=%d exit=%u imports=%u bound=%u factory_calls=%u\n",
                passed ? "PASS" : "FAIL", result.loaded, result.finished, result.exit_code, result.imports, result.bound, factory_calls);
    FreeLibrary(shim);
    return passed ? 0 : 1;
}
#endif
