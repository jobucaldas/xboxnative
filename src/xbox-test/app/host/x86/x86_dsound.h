// SPDX-License-Identifier: GPL-3.0-or-later
// PE32 DirectSound exports and COM marshalling onto the in-process XAudio2 shim.
#pragma once
#include <cstring>
#include <map>
#include <memory>
#include <vector>
#include "x86_d3d9.h"
namespace x86 {
inline constexpr uint32_t DS_E_POINTER=0x80004003u;
inline constexpr uint32_t DS_E_INVALIDARG=0x80070057u;
inline constexpr uint32_t DSERR_NODRIVER_X86=0x88780078u;
inline constexpr uint32_t DSERR_NOAGGREGATION_X86=0x80040110u;
// dsound.dll ordinals as the real DLL numbers them (4/5 are DllCanUnloadNow/DllGetClassObject, not routed here).
inline void dsound_register_ordinals(Registry& r) {
    static constexpr struct {uint16_t ordinal;const char* name;} table[]={
        {1,"DirectSoundCreate"},{2,"DirectSoundEnumerateA"},{3,"DirectSoundEnumerateW"},{6,"DirectSoundCaptureCreate"},
        {7,"DirectSoundCaptureEnumerateA"},{8,"DirectSoundCaptureEnumerateW"},{9,"GetDeviceID"},
        {10,"DirectSoundFullDuplexCreate"},{11,"DirectSoundCreate8"},{12,"DirectSoundCaptureCreate8"}};
    for(const auto& entry:table)r.add_ordinal("dsound.dll",entry.ordinal,entry.name);
}
// No capture driver on this route: capture and full-duplex creation clear every out pointer they were given, refuse
// aggregation, and answer DSERR_NODRIVER; enumeration validates the callback and reports no capture devices.
inline uint32_t dsound_no_capture_create(Cpu& c) {
    if(!c.arg(1))return DS_E_POINTER;
    c.mem.w32(c.arg(1),0);
    if(c.arg(2))return DSERR_NOAGGREGATION_X86;
    return DSERR_NODRIVER_X86;
}
inline uint32_t dsound_no_full_duplex(Cpu& c) {
    if(c.arg(7))c.mem.w32(c.arg(7),0);
    if(c.arg(8))c.mem.w32(c.arg(8),0);
    if(!c.arg(6))return DS_E_POINTER;
    c.mem.w32(c.arg(6),0);
    if(c.arg(9))return DSERR_NOAGGREGATION_X86;
    return DSERR_NODRIVER_X86;
}
inline uint32_t dsound_no_capture_enumerate(Cpu& c) {return c.arg(0)?DSERR_NODRIVER_X86:DS_E_INVALIDARG;}
inline void dsound_register_capture(Registry& r) {
    r.add("dsound.dll","DirectSoundCaptureCreate",Conv::Stdcall,3,dsound_no_capture_create);
    r.add("dsound.dll","DirectSoundCaptureCreate8",Conv::Stdcall,3,dsound_no_capture_create);
    r.add("dsound.dll","DirectSoundCaptureEnumerateA",Conv::Stdcall,2,dsound_no_capture_enumerate);
    r.add("dsound.dll","DirectSoundCaptureEnumerateW",Conv::Stdcall,2,dsound_no_capture_enumerate);
    r.add("dsound.dll","DirectSoundFullDuplexCreate",Conv::Stdcall,10,dsound_no_full_duplex);
}
}
#if defined(_WIN32)
#include <windows.h>
#pragma push_macro("WINAPI_FAMILY")
#undef WINAPI_FAMILY
#define WINAPI_FAMILY WINAPI_FAMILY_DESKTOP_APP
#include <mmsystem.h>
#include <dsound.h>
#pragma pop_macro("WINAPI_FAMILY")
namespace x86 {
// Interface IDs defined here rather than taken from dxguid/uuid: the launcher's
// UWP link does not pull those import libraries in, so referencing IID_* symbols
// left unresolved externals in every binary that includes this header.
namespace dsound_iid {
inline constexpr GUID unknown{0x00000000,0x0000,0x0000,{0xC0,0x00,0x00,0x00,0x00,0x00,0x00,0x46}};
inline constexpr GUID sound{0x279AFA83,0x4981,0x11CE,{0xA5,0x21,0x00,0x20,0xAF,0x0B,0xE5,0x60}};
inline constexpr GUID sound8{0xC50A7E93,0xF395,0x4834,{0x9E,0xF6,0x7F,0xA9,0x9D,0xE5,0x09,0x66}};
inline constexpr GUID listener3d{0x279AFA84,0x4981,0x11CE,{0xA5,0x21,0x00,0x20,0xAF,0x0B,0xE5,0x60}};
inline constexpr GUID buffer{0x279AFA85,0x4981,0x11CE,{0xA5,0x21,0x00,0x20,0xAF,0x0B,0xE5,0x60}};
inline constexpr GUID buffer8{0x6825A449,0x7524,0x4D82,{0x92,0x0F,0x50,0xE3,0x6A,0xB3,0xAB,0x1E}};
inline constexpr GUID notify{0xB0210783,0x89CD,0x11D0,{0xAF,0x08,0x00,0xA0,0xC9,0x25,0xCD,0x16}};
}
inline constexpr uint32_t DS_E_NOINTERFACE=0x80004002u;
inline constexpr uint32_t DSERR_ALREADYINITIALIZED_X86=0x88780082u;
inline constexpr uint32_t DSERR_UNINITIALIZED_X86=0x887800AAu;

// Per-proxy DirectSound device holder. Objects created via CoCreateInstance start
// with inner == nullptr and bind the host IDirectSound8 on Initialize(); objects
// created via DirectSoundCreate/DirectSoundCreate8 start already bound.
struct DSoundDevice {
    Host* host=nullptr;
    IDirectSound8* inner=nullptr;
    ~DSoundDevice() { if(inner){inner->Release();inner=nullptr;} }
};

inline uint32_t dsound_wrap(ComSpace& space,Cpu& cpu,const char* iface,IUnknown* object) {
    if(!object)return 0;
    uint32_t guest=space.create(cpu,iface,object,[object](){object->AddRef();},[object](){object->Release();});
    object->Release();
    return guest;
}
inline uint32_t dsound_wrap_device(ComSpace& space,Cpu& cpu,Host& host,IDirectSound8* inner) {
    auto state=std::make_unique<DSoundDevice>();
    state->host=&host;
    state->inner=inner;
    DSoundDevice* raw=state.get();
    uint32_t guest=space.create(cpu,"IDirectSound8",raw,[](){},[raw](){delete raw;});
    state.release();
    return guest;
}
inline uint32_t dsound_guid(Cpu& cpu,uint32_t address,GUID& value) {
    if(!address)return 0;
    auto bytes=cpu.mem.read_bytes(address,sizeof(value));memcpy(&value,bytes.data(),sizeof(value));return 1;
}
inline HRESULT dsound_qi(Proxy& proxy,Cpu& cpu) {
    const uint32_t iid_address=cpu.arg(1),out=cpu.arg(2);if(!out)return E_POINTER;cpu.mem.w32(out,0);
    GUID iid{};if(!dsound_guid(cpu,iid_address,iid))return E_POINTER;
    if(strcmp(proxy.iface,"IDirectSound8")==0) {
        auto* state=static_cast<DSoundDevice*>(proxy.host);
        if(!IsEqualIID(iid,dsound_iid::unknown)&&!IsEqualIID(iid,dsound_iid::sound)&&!IsEqualIID(iid,dsound_iid::sound8))return E_NOINTERFACE;
        if(state->inner) {
            void* result=nullptr;
            HRESULT hr=state->inner->QueryInterface(iid,&result);
            if(FAILED(hr))return hr;
            if(result)static_cast<IUnknown*>(result)->Release();
        }
        ++proxy.guest_refs;
        cpu.mem.w32(out,proxy.guest);
        return S_OK;
    }
    void* result=nullptr;HRESULT hr=static_cast<IUnknown*>(proxy.host)->QueryInterface(iid,&result);if(FAILED(hr))return hr;
    const char* iface=nullptr;
    if(IsEqualIID(iid,dsound_iid::unknown))iface=strcmp(proxy.iface,"IDirectSoundNotify")==0||strcmp(proxy.iface,"IDirectSound3DListener")==0?"IDirectSoundBuffer8":proxy.iface;
    else if(IsEqualIID(iid,dsound_iid::buffer8)||IsEqualIID(iid,dsound_iid::buffer))iface="IDirectSoundBuffer8";
    else if(IsEqualIID(iid,dsound_iid::notify))iface="IDirectSoundNotify";
    else if(IsEqualIID(iid,dsound_iid::listener3d))iface="IDirectSound3DListener";
    if(!iface){static_cast<IUnknown*>(result)->Release();return E_NOINTERFACE;}
    cpu.mem.w32(out,dsound_wrap(*proxy.space,cpu,iface,static_cast<IUnknown*>(result)));return hr;
}
// An open buffer Lock: the host regions Unlock writes back to, and the one guest range that holds both copies.
struct DSoundLock {void* first=nullptr;void* second=nullptr;DWORD first_bytes=0,second_bytes=0;uint32_t guest=0,alloc_size=0;};
inline void register_dsound_com(ComSpace& s,Host& h) {
    s.interface_("IDirectSound8",12);s.interface_("IDirectSoundBuffer8",24);s.interface_("IDirectSoundNotify",4);s.interface_("IDirectSound3DListener",18);
    static_assert(sizeof(DS3DLISTENER)==64&&sizeof(D3DVECTOR)==12);
    // Open locks by buffer proxy. They name ranges in this host's guest window, so they live with these marshallers.
    auto locks=std::make_shared<std::map<uint32_t,DSoundLock>>();
    auto drop_lock=[&h,locks](uint32_t guest){
        auto it=locks->find(guest);if(it==locks->end())return;
        d3d9_guest_free(h,it->second.guest,it->second.alloc_size);locks->erase(it);
    };
    auto method=[&](const char* iface,unsigned slot,unsigned argc,Marshaller fn){s.method(iface,slot,argc,std::move(fn));};
    for(const char* iface:{"IDirectSound8","IDirectSoundBuffer8","IDirectSoundNotify","IDirectSound3DListener"})method(iface,0,3,[](Proxy& p,Cpu& c){return uint32_t(dsound_qi(p,c));});
    auto device_state=[](Proxy& p){return static_cast<DSoundDevice*>(p.host);};
    auto device=[](Proxy& p)->IDirectSound8*{return static_cast<DSoundDevice*>(p.host)->inner;};
    auto buffer=[](Proxy& p){return static_cast<IDirectSoundBuffer8*>(p.host);};
    method("IDirectSound8",3,4,[&s,device](Proxy& p,Cpu& c)->uint32_t {
        uint32_t out=c.arg(2);if(out)c.mem.w32(out,0);
        IDirectSound8* dev=device(p);if(!dev)return DSERR_UNINITIALIZED_X86;
        if(!out)return E_POINTER;if(c.arg(3))return DSERR_NOAGGREGATION;DSBUFFERDESC desc{};desc.dwSize=sizeof(desc);
        // DSBUFFERDESC1 (20 bytes) and DSBUFFERDESC (36 bytes) share offsets +0..+16.
        uint32_t addr=c.arg(1);if(!addr)return E_POINTER;const uint32_t desc_size=c.mem.r32(addr);if(desc_size!=20u&&desc_size!=36u)return DSERR_INVALIDPARAM;
        desc.dwFlags=c.mem.r32(addr+4);desc.dwBufferBytes=c.mem.r32(addr+8);desc.dwReserved=c.mem.r32(addr+12);
        uint32_t fmt_addr=c.mem.r32(addr+16);WAVEFORMATEX fmt{};if(fmt_addr){auto bytes=c.mem.read_bytes(fmt_addr,sizeof(fmt));memcpy(&fmt,bytes.data(),sizeof(fmt));desc.lpwfxFormat=&fmt;}
        IDirectSoundBuffer* object=nullptr;HRESULT hr=dev->CreateSoundBuffer(&desc,&object,reinterpret_cast<IUnknown*>(uintptr_t(c.arg(3))));
        if(SUCCEEDED(hr)&&object)c.mem.w32(out,dsound_wrap(s,c,"IDirectSoundBuffer8",reinterpret_cast<IUnknown*>(object)));return uint32_t(hr);
    });
    method("IDirectSound8",4,2,[device](Proxy& p,Cpu& c)->uint32_t {IDirectSound8* dev=device(p);if(!dev)return DSERR_UNINITIALIZED_X86;uint32_t out=c.arg(1);if(!out)return E_POINTER;DSCAPS caps{};caps.dwSize=sizeof(caps);HRESULT hr=dev->GetCaps(&caps);if(SUCCEEDED(hr))c.mem.write_bytes(out,&caps,sizeof(caps));return uint32_t(hr);});
    method("IDirectSound8",5,3,[&s,device](Proxy& p,Cpu& c)->uint32_t {uint32_t out=c.arg(2);if(out)c.mem.w32(out,0);IDirectSound8* dev=device(p);if(!dev)return DSERR_UNINITIALIZED_X86;if(!out)return E_POINTER;uint32_t guest=c.arg(1);if(!guest)return DSERR_INVALIDPARAM;auto& original=p.space->by_guest(guest);if(strcmp(original.iface,"IDirectSoundBuffer8")!=0)return DSERR_INVALIDPARAM;IDirectSoundBuffer* duplicate=nullptr;HRESULT hr=dev->DuplicateSoundBuffer(static_cast<IDirectSoundBuffer*>(original.host),&duplicate);if(SUCCEEDED(hr)&&duplicate)c.mem.w32(out,dsound_wrap(s,c,"IDirectSoundBuffer8",reinterpret_cast<IUnknown*>(duplicate)));return uint32_t(hr);});
    method("IDirectSound8",6,3,[device](Proxy& p,Cpu& c)->uint32_t {IDirectSound8* dev=device(p);if(!dev)return DSERR_UNINITIALIZED_X86;return uint32_t(dev->SetCooperativeLevel(reinterpret_cast<HWND>(uintptr_t(c.arg(1))),c.arg(2)));});
    method("IDirectSound8",7,1,[device](Proxy& p,Cpu&)->uint32_t {IDirectSound8* dev=device(p);if(!dev)return DSERR_UNINITIALIZED_X86;return uint32_t(dev->Compact());});
    method("IDirectSound8",8,2,[device](Proxy& p,Cpu& c)->uint32_t {IDirectSound8* dev=device(p);if(!dev)return DSERR_UNINITIALIZED_X86;if(!c.arg(1))return E_POINTER;DWORD config=0;HRESULT hr=dev->GetSpeakerConfig(&config);if(SUCCEEDED(hr))c.mem.w32(c.arg(1),config);return uint32_t(hr);});
    method("IDirectSound8",9,2,[device](Proxy& p,Cpu& c)->uint32_t {IDirectSound8* dev=device(p);if(!dev)return DSERR_UNINITIALIZED_X86;return uint32_t(dev->SetSpeakerConfig(c.arg(1)));});
    method("IDirectSound8",10,2,[device_state](Proxy& p,Cpu& c)->uint32_t {
        DSoundDevice* state=device_state(p);
        if(state->inner)return DSERR_ALREADYINITIALIZED_X86;
        GUID id{};GUID* idp=nullptr;if(c.arg(1)){auto bytes=c.mem.read_bytes(c.arg(1),sizeof(id));memcpy(&id,bytes.data(),sizeof(id));idp=&id;}
        if(!state->host||!state->host->dsound_factory)return DSERR_NODRIVER_X86;
        uintptr_t result=0;uint32_t hr=uint32_t(state->host->dsound_factory(idp,&result));
        if(FAILED(HRESULT(hr))||!result){if(result)reinterpret_cast<IUnknown*>(result)->Release();return FAILED(HRESULT(hr))?hr:DSERR_NODRIVER_X86;}
        state->inner=reinterpret_cast<IDirectSound8*>(result);return hr;
    });
    method("IDirectSound8",11,2,[device](Proxy& p,Cpu& c)->uint32_t {IDirectSound8* dev=device(p);if(!dev)return DSERR_UNINITIALIZED_X86;DWORD certified=0;HRESULT hr=dev->VerifyCertification(&certified);if(SUCCEEDED(hr)&&c.arg(1))c.mem.w32(c.arg(1),certified);return uint32_t(hr);});
    method("IDirectSoundBuffer8",3,2,[buffer](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(1))return E_POINTER;DSBCAPS caps{};caps.dwSize=sizeof(caps);HRESULT hr=buffer(p)->GetCaps(&caps);if(SUCCEEDED(hr))c.mem.write_bytes(c.arg(1),&caps,sizeof(caps));return uint32_t(hr);});
    method("IDirectSoundBuffer8",4,3,[buffer](Proxy& p,Cpu& c)->uint32_t {DWORD play=0,write=0;HRESULT hr=buffer(p)->GetCurrentPosition(c.arg(1)?&play:nullptr,c.arg(2)?&write:nullptr);if(SUCCEEDED(hr)){if(c.arg(1))c.mem.w32(c.arg(1),play);if(c.arg(2))c.mem.w32(c.arg(2),write);}return uint32_t(hr);});
    method("IDirectSoundBuffer8",5,4,[buffer](Proxy& p,Cpu& c)->uint32_t {DWORD written=0;DWORD cap=c.arg(2);if(cap&&!c.arg(1))return E_POINTER;WAVEFORMATEX fmt{};HRESULT hr=buffer(p)->GetFormat(cap?&fmt:nullptr,sizeof(fmt),c.arg(3)?&written:nullptr);if(SUCCEEDED(hr)){if(cap)c.mem.write_bytes(c.arg(1),&fmt,std::min<DWORD>(cap,sizeof(fmt)));if(c.arg(3))c.mem.w32(c.arg(3),written);}return uint32_t(hr);});
    for(unsigned slot=6;slot<=9;++slot)method("IDirectSoundBuffer8",slot,2,[buffer,slot](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(1))return E_POINTER;DWORD value=0;LONG long_value=0;HRESULT hr=E_NOTIMPL;if(slot==6){hr=buffer(p)->GetVolume(&long_value);value=DWORD(long_value);}else if(slot==7){hr=buffer(p)->GetPan(&long_value);value=DWORD(long_value);}else if(slot==8)hr=buffer(p)->GetFrequency(&value);else hr=buffer(p)->GetStatus(&value);if(SUCCEEDED(hr))c.mem.w32(c.arg(1),value);return uint32_t(hr);});
    method("IDirectSoundBuffer8",10,3,[buffer](Proxy& p,Cpu&)->uint32_t {return uint32_t(buffer(p)->Initialize(nullptr,nullptr));});
    method("IDirectSoundBuffer8",11,8,[&h,buffer,locks,drop_lock](Proxy& p,Cpu& c)->uint32_t {
        uint32_t out1=c.arg(3),outn1=c.arg(4),out2=c.arg(5),outn2=c.arg(6);if(!out1||!outn1||!out2||!outn2)return E_POINTER;
        void *first=nullptr,*second=nullptr;DWORD n1=0,n2=0;HRESULT hr=buffer(p)->Lock(c.arg(1),c.arg(2),&first,&n1,&second,&n2,c.arg(7));if(FAILED(hr))return uint32_t(hr);
        drop_lock(p.guest);
        uint32_t guest=d3d9_guest_alloc(h,c,n1+n2);if(n1)c.mem.write_bytes(guest,first,n1);if(n2)c.mem.write_bytes(guest+n1,second,n2);
        (*locks)[p.guest]={first,second,n1,n2,guest,n1+n2};c.mem.w32(out1,guest);c.mem.w32(outn1,n1);c.mem.w32(out2,n2?guest+n1:0);c.mem.w32(outn2,n2);return uint32_t(hr);
    });
    method("IDirectSoundBuffer8",12,4,[buffer](Proxy& p,Cpu& c){return uint32_t(buffer(p)->Play(c.arg(1),c.arg(2),c.arg(3)));});
    method("IDirectSoundBuffer8",13,2,[buffer](Proxy& p,Cpu& c){return uint32_t(buffer(p)->SetCurrentPosition(c.arg(1)));});
    method("IDirectSoundBuffer8",14,2,[buffer](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(1))return E_POINTER;WAVEFORMATEX fmt{};auto bytes=c.mem.read_bytes(c.arg(1),sizeof(fmt));memcpy(&fmt,bytes.data(),sizeof(fmt));return uint32_t(buffer(p)->SetFormat(&fmt));});
    method("IDirectSoundBuffer8",15,2,[buffer](Proxy& p,Cpu& c){return uint32_t(buffer(p)->SetVolume(LONG(c.arg(1))));});
    method("IDirectSoundBuffer8",16,2,[buffer](Proxy& p,Cpu& c){return uint32_t(buffer(p)->SetPan(LONG(c.arg(1))));});
    method("IDirectSoundBuffer8",17,2,[buffer](Proxy& p,Cpu& c){return uint32_t(buffer(p)->SetFrequency(c.arg(1)));});
    method("IDirectSoundBuffer8",18,1,[buffer](Proxy& p,Cpu& c){return uint32_t(buffer(p)->Stop());});
    method("IDirectSoundBuffer8",19,5,[locks,drop_lock](Proxy& p,Cpu& c)->uint32_t {auto it=locks->find(p.guest);if(it==locks->end())return DSERR_INVALIDCALL;DSoundLock lock=it->second;uint32_t a=c.arg(1),n1=c.arg(2),b=c.arg(3),n2=c.arg(4);if(a!=lock.guest||n1!=lock.first_bytes||b!=(lock.second_bytes?lock.guest+lock.first_bytes:0)||n2!=lock.second_bytes)return DSERR_INVALIDPARAM;if(n1){auto data=c.mem.read_bytes(a,n1);memcpy(lock.first,data.data(),n1);}if(n2){auto data=c.mem.read_bytes(b,n2);memcpy(lock.second,data.data(),n2);}HRESULT hr=static_cast<IDirectSoundBuffer8*>(p.host)->Unlock(lock.first,n1,lock.second,n2);drop_lock(p.guest);return uint32_t(hr);});
    // The last Release recycles a still-open lock before the proxy address can be reused.
    method("IDirectSoundBuffer8",2,1,[drop_lock](Proxy& p,Cpu& c)->uint32_t {if(p.guest_refs==1)drop_lock(p.guest);return p.space->guest_release(p,c.eip);});
    method("IDirectSoundBuffer8",20,1,[buffer](Proxy& p,Cpu&){return uint32_t(buffer(p)->Restore());});
    method("IDirectSoundBuffer8",21,4,[](Proxy&,Cpu&){return uint32_t(DSERR_FXUNAVAILABLE);});
    method("IDirectSoundBuffer8",22,4,[](Proxy&,Cpu&){return uint32_t(DSERR_UNSUPPORTED);});
    method("IDirectSoundBuffer8",23,5,[](Proxy&,Cpu& c)->uint32_t {if(c.arg(4))c.mem.w32(c.arg(4),0);return uint32_t(DSERR_OBJECTNOTFOUND);});
    method("IDirectSoundNotify",3,3,[&h](Proxy& p,Cpu& c)->uint32_t {DWORD count=c.arg(1);if(count>64||(!c.arg(2)&&count))return E_INVALIDARG;DSBPOSITIONNOTIFY list[64]{};for(DWORD i=0;i<count;++i){uint32_t address=c.arg(2)+i*8;uint32_t token=c.mem.r32(address+4);uintptr_t event=h.dsound_event?h.dsound_event(token):0;if(!event)return E_INVALIDARG;list[i].dwOffset=c.mem.r32(address);list[i].hEventNotify=reinterpret_cast<HANDLE>(event);}return uint32_t(static_cast<IDirectSoundNotify*>(p.host)->SetNotificationPositions(count,list));});
    // IDirectSound3DListener: slots 3..17, float arguments arrive as raw stack DWORDs.
    auto listener=[](Proxy& p){return static_cast<IDirectSound3DListener*>(p.host);};
    auto arg_float=[](Cpu& c,unsigned index){const uint32_t bits=c.arg(index);float value=0;memcpy(&value,&bits,sizeof(value));return value;};
    auto put_float=[](Cpu& c,uint32_t address,float value){uint32_t bits=0;memcpy(&bits,&value,sizeof(bits));c.mem.w32(address,bits);};
    auto put_vector=[](Cpu& c,uint32_t address,const D3DVECTOR& v){c.mem.write_bytes(address,&v,sizeof(v));};
    method("IDirectSound3DListener",3,2,[listener](Proxy& p,Cpu& c)->uint32_t {
        if(!c.arg(1))return DSERR_INVALIDPARAM;
        DS3DLISTENER value{};value.dwSize=c.mem.r32(c.arg(1));if(value.dwSize<sizeof(value))return DSERR_INVALIDPARAM;
        HRESULT hr=listener(p)->GetAllParameters(&value);if(SUCCEEDED(hr))c.mem.write_bytes(c.arg(1),&value,sizeof(value));return uint32_t(hr);
    });
    method("IDirectSound3DListener",4,2,[listener,put_float](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(1))return DSERR_INVALIDPARAM;float value=0;HRESULT hr=listener(p)->GetDistanceFactor(&value);if(SUCCEEDED(hr))put_float(c,c.arg(1),value);return uint32_t(hr);});
    method("IDirectSound3DListener",5,2,[listener,put_float](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(1))return DSERR_INVALIDPARAM;float value=0;HRESULT hr=listener(p)->GetDopplerFactor(&value);if(SUCCEEDED(hr))put_float(c,c.arg(1),value);return uint32_t(hr);});
    method("IDirectSound3DListener",6,3,[listener,put_vector](Proxy& p,Cpu& c)->uint32_t {
        D3DVECTOR front{},top{};HRESULT hr=listener(p)->GetOrientation(c.arg(1)?&front:nullptr,c.arg(2)?&top:nullptr);
        if(SUCCEEDED(hr)){if(c.arg(1))put_vector(c,c.arg(1),front);if(c.arg(2))put_vector(c,c.arg(2),top);}return uint32_t(hr);
    });
    method("IDirectSound3DListener",7,2,[listener,put_vector](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(1))return DSERR_INVALIDPARAM;D3DVECTOR value{};HRESULT hr=listener(p)->GetPosition(&value);if(SUCCEEDED(hr))put_vector(c,c.arg(1),value);return uint32_t(hr);});
    method("IDirectSound3DListener",8,2,[listener,put_float](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(1))return DSERR_INVALIDPARAM;float value=0;HRESULT hr=listener(p)->GetRolloffFactor(&value);if(SUCCEEDED(hr))put_float(c,c.arg(1),value);return uint32_t(hr);});
    method("IDirectSound3DListener",9,2,[listener,put_vector](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(1))return DSERR_INVALIDPARAM;D3DVECTOR value{};HRESULT hr=listener(p)->GetVelocity(&value);if(SUCCEEDED(hr))put_vector(c,c.arg(1),value);return uint32_t(hr);});
    method("IDirectSound3DListener",10,3,[listener](Proxy& p,Cpu& c)->uint32_t {
        if(!c.arg(1)||c.mem.r32(c.arg(1))<sizeof(DS3DLISTENER))return DSERR_INVALIDPARAM;
        DS3DLISTENER value{};auto bytes=c.mem.read_bytes(c.arg(1),sizeof(value));memcpy(&value,bytes.data(),sizeof(value));
        return uint32_t(listener(p)->SetAllParameters(&value,c.arg(2)));
    });
    method("IDirectSound3DListener",11,3,[listener,arg_float](Proxy& p,Cpu& c)->uint32_t {return uint32_t(listener(p)->SetDistanceFactor(arg_float(c,1),c.arg(2)));});
    method("IDirectSound3DListener",12,3,[listener,arg_float](Proxy& p,Cpu& c)->uint32_t {return uint32_t(listener(p)->SetDopplerFactor(arg_float(c,1),c.arg(2)));});
    method("IDirectSound3DListener",13,8,[listener,arg_float](Proxy& p,Cpu& c)->uint32_t {return uint32_t(listener(p)->SetOrientation(arg_float(c,1),arg_float(c,2),arg_float(c,3),arg_float(c,4),arg_float(c,5),arg_float(c,6),c.arg(7)));});
    method("IDirectSound3DListener",14,5,[listener,arg_float](Proxy& p,Cpu& c)->uint32_t {return uint32_t(listener(p)->SetPosition(arg_float(c,1),arg_float(c,2),arg_float(c,3),c.arg(4)));});
    method("IDirectSound3DListener",15,3,[listener,arg_float](Proxy& p,Cpu& c)->uint32_t {return uint32_t(listener(p)->SetRolloffFactor(arg_float(c,1),c.arg(2)));});
    method("IDirectSound3DListener",16,5,[listener,arg_float](Proxy& p,Cpu& c)->uint32_t {return uint32_t(listener(p)->SetVelocity(arg_float(c,1),arg_float(c,2),arg_float(c,3),c.arg(4)));});
    method("IDirectSound3DListener",17,1,[listener](Proxy& p,Cpu&)->uint32_t {return uint32_t(listener(p)->CommitDeferredSettings());});
}
struct X86WaveHeader { WAVEHDR host{}; std::vector<uint8_t> bytes; bool notified=false; };
struct X86WaveOutput { Host* host=nullptr; HWAVEOUT native=nullptr; HANDLE native_event=nullptr; DWORD_PTR callback=0,instance=0,flags=0; std::map<uint32_t,X86WaveHeader> headers; std::vector<uint32_t> order; bool processing=false,close_pending=false,closing=false; };
inline std::map<uint32_t,X86WaveOutput>& x86_wave_outputs(){static std::map<uint32_t,X86WaveOutput> outputs;return outputs;}
inline uint32_t& x86_wave_serial(){static uint32_t serial=0;return serial;}
template<class T> inline T waveout_export(Host& h,const char* name){return reinterpret_cast<T>(h.dsound_export?h.dsound_export(name):0);}
inline void waveout_notify(uint32_t token,X86WaveOutput& output,Cpu& c,UINT message,uint32_t header){
    const DWORD_PTR callback=output.callback,instance=output.instance;const DWORD type=output.flags&CALLBACK_TYPEMASK;Host* host=output.host;
    switch(type){case CALLBACK_FUNCTION:if(callback)c.call(uint32_t(callback),{token,message,uint32_t(instance),header,0});break;
    case CALLBACK_EVENT:{uintptr_t event=host->dsound_event?host->dsound_event(uint32_t(callback)):0;if(event)SetEvent(reinterpret_cast<HANDLE>(event));break;}
    case CALLBACK_WINDOW:{auto window=host->window_handles.find(uint32_t(callback));if(window!=host->window_handles.end()&&host->window_call){Host::WindowCall q{};q.name="PostMessageW";q.args[0]=window->second;q.args[1]=message;q.args[2]=token;q.args[3]=header;host->window_call(q);if(q.supported)break;}auto proc=host->window_procs.find(uint32_t(callback));if(proc!=host->window_procs.end())c.call(proc->second,{uint32_t(callback),message,token,header});break;}}
}
inline uint32_t waveout_close_output(uint32_t token,Cpu& c);
inline void waveout_process(uint32_t token,X86WaveOutput& output,Cpu& c){
    const std::vector<uint32_t> order=output.order;
    for(uint32_t guest:order){auto it=output.headers.find(guest);if(it==output.headers.end()||it->second.notified||!(it->second.host.dwFlags&WHDR_DONE))continue;
        auto& header=it->second;header.notified=true;c.mem.w32(guest+8,header.host.dwBytesRecorded);c.mem.w32(guest+16,header.host.dwFlags);output.processing=true;
        waveout_notify(token,output,c,WOM_DONE,guest);
        auto current=x86_wave_outputs().find(token);if(current==x86_wave_outputs().end())return;current->second.processing=false;
        if(current->second.close_pending){waveout_close_output(token,c);return;}
    }
}
inline uint32_t waveout_wait(Host& host,Cpu& c,uint32_t callback,uint32_t timeout){
    for(auto& [token,output]:x86_wave_outputs()){
        if((output.flags&CALLBACK_TYPEMASK)!=CALLBACK_EVENT||uint32_t(output.callback)!=callback||!output.native_event)continue;
        uintptr_t guest_event=host.dsound_event?host.dsound_event(callback):0;
        if(guest_event&&WaitForSingleObject(reinterpret_cast<HANDLE>(guest_event),0)==WAIT_OBJECT_0){
            WaitForSingleObject(output.native_event,0);
            return WAIT_OBJECT_0;
        }
        DWORD waited=WaitForSingleObject(output.native_event,timeout);
        if(waited==WAIT_OBJECT_0){waveout_process(token,output,c);if(guest_event)WaitForSingleObject(reinterpret_cast<HANDLE>(guest_event),0);}
        return waited;
    }
    return Host::DSOUND_WAIT_UNHANDLED;
}
inline uint32_t waveout_close_output(uint32_t token,Cpu& c){
    auto out=x86_wave_outputs().find(token);if(out==x86_wave_outputs().end())return MMSYSERR_INVALHANDLE;
    if(out->second.processing){out->second.close_pending=true;return WAVERR_STILLPLAYING;}
    waveout_process(token,out->second,c);out=x86_wave_outputs().find(token);if(out==x86_wave_outputs().end())return MMSYSERR_NOERROR;
    if(out->second.closing)return MMSYSERR_INVALHANDLE;
    using Fn=MMRESULT(WINAPI*)(HWAVEOUT);auto fn=waveout_export<Fn>(*out->second.host,"XbnWaveOutClose");if(!fn)return MMSYSERR_INVALHANDLE;
    MMRESULT result=fn(out->second.native);if(result!=MMSYSERR_NOERROR){out->second.close_pending=false;return result;}
    out->second.closing=true;waveout_notify(token,out->second,c,WOM_CLOSE,0);if(out->second.native_event)CloseHandle(out->second.native_event);x86_wave_outputs().erase(out);return MMSYSERR_NOERROR;
}
inline void register_waveout(Registry& r,Host& h){
    h.dsound_wait=[&h](Cpu& c,uint32_t callback,uint32_t timeout)->uint32_t{return waveout_wait(h,c,callback,timeout);};
    h.dsound_aux_event=[](uint32_t callback)->uintptr_t{
        for(auto& [token,output]:x86_wave_outputs()){
            (void)token;
            if((output.flags&CALLBACK_TYPEMASK)==CALLBACK_EVENT&&uint32_t(output.callback)==callback&&output.native_event)
                return reinterpret_cast<uintptr_t>(output.native_event);
        }
        return 0;
    };
    h.dsound_aux_process=[&h](Cpu& c,uint32_t callback){
        for(auto& [token,output]:x86_wave_outputs()){
            if((output.flags&CALLBACK_TYPEMASK)!=CALLBACK_EVENT||uint32_t(output.callback)!=callback||!output.native_event)continue;
            waveout_process(token,output,c);
            uintptr_t guest_event=h.dsound_event?h.dsound_event(callback):0;
            if(guest_event)SetEvent(reinterpret_cast<HANDLE>(guest_event));
            break;
        }
    };
    r.add("winmm.dll","waveOutGetNumDevs",Conv::Stdcall,0,[&h](Cpu&)->uint32_t{using Fn=UINT(WINAPI*)();auto fn=waveout_export<Fn>(h,"XbnWaveOutGetNumDevs");return fn?fn():0;});
    auto caps_a=[&h](Cpu& c)->uint32_t{using Fn=MMRESULT(WINAPI*)(UINT_PTR,LPWAVEOUTCAPSA,UINT);auto fn=waveout_export<Fn>(h,"XbnWaveOutGetDevCapsA");if(!fn)return MMSYSERR_NODRIVER;if(!c.arg(1))return MMSYSERR_INVALPARAM;UINT_PTR id=c.arg(0);WAVEOUTCAPSA caps{};MMRESULT result=fn(id,&caps,c.arg(2));if(result==MMSYSERR_NOERROR)c.mem.write_bytes(c.arg(1),&caps,sizeof(caps));return result;};
    auto caps_w=[&h](Cpu& c)->uint32_t{using Fn=MMRESULT(WINAPI*)(UINT_PTR,LPWAVEOUTCAPSW,UINT);auto fn=waveout_export<Fn>(h,"XbnWaveOutGetDevCapsW");if(!fn)return MMSYSERR_NODRIVER;if(!c.arg(1))return MMSYSERR_INVALPARAM;UINT_PTR id=c.arg(0);WAVEOUTCAPSW caps{};MMRESULT result=fn(id,&caps,c.arg(2));if(result==MMSYSERR_NOERROR)c.mem.write_bytes(c.arg(1),&caps,sizeof(caps));return result;};
    r.add("winmm.dll","waveOutGetDevCapsA",Conv::Stdcall,3,caps_a);r.add("winmm.dll","waveOutGetDevCapsW",Conv::Stdcall,3,caps_w);
    r.add("winmm.dll","waveOutOpen",Conv::Stdcall,6,[&h](Cpu& c)->uint32_t{using Fn=MMRESULT(WINAPI*)(LPHWAVEOUT,UINT,LPCWAVEFORMATEX,DWORD_PTR,DWORD_PTR,DWORD);auto fn=waveout_export<Fn>(h,"XbnWaveOutOpen");if(!fn)return MMSYSERR_NODRIVER;if(!c.arg(2))return MMSYSERR_INVALPARAM;WAVEFORMATEX format{};auto raw=c.mem.read_bytes(c.arg(2),sizeof(format));memcpy(&format,raw.data(),sizeof(format));if(c.arg(5)&WAVE_FORMAT_QUERY)return fn(nullptr,c.arg(1),&format,c.arg(3),c.arg(4),c.arg(5));if(!c.arg(0))return MMSYSERR_INVALPARAM;HWAVEOUT native=nullptr;HANDLE native_event=nullptr;DWORD_PTR native_callback=0;DWORD native_flags=CALLBACK_NULL;switch(c.arg(5)&CALLBACK_TYPEMASK){case CALLBACK_EVENT:native_event=CreateEventA(nullptr,FALSE,FALSE,nullptr);if(!native_event)return MMSYSERR_NOMEM;native_callback=reinterpret_cast<DWORD_PTR>(native_event);native_flags=CALLBACK_EVENT;break;case CALLBACK_WINDOW:break;}MMRESULT result=fn(&native,c.arg(1),&format,native_callback,0,native_flags);if(result!=MMSYSERR_NOERROR){if(native_event)CloseHandle(native_event);return result;}uint32_t token=0xA0000000u|(++x86_wave_serial()&0x0fffffffu);c.mem.w32(c.arg(0),token);X86WaveOutput output{};output.host=&h;output.native=native;output.native_event=native_event;output.callback=c.arg(3);output.instance=c.arg(4);output.flags=c.arg(5);auto [stored,inserted]=x86_wave_outputs().emplace(token,std::move(output));(void)inserted;if((c.arg(5)&CALLBACK_TYPEMASK)!=CALLBACK_EVENT)waveout_notify(token,stored->second,c,WOM_OPEN,0);return MMSYSERR_NOERROR;});
    r.add("winmm.dll","waveOutPrepareHeader",Conv::Stdcall,3,[&h](Cpu& c)->uint32_t{using Fn=MMRESULT(WINAPI*)(HWAVEOUT,LPWAVEHDR,UINT);auto fn=waveout_export<Fn>(h,"XbnWaveOutPrepareHeader");auto out=x86_wave_outputs().find(c.arg(0));if(!fn||out==x86_wave_outputs().end())return MMSYSERR_INVALHANDLE;uint32_t guest=c.arg(1);if(!guest||c.arg(2)<32)return MMSYSERR_INVALPARAM;auto& header=out->second.headers[guest];header.host.lpData=nullptr;header.host.dwBufferLength=c.mem.r32(guest+4);header.host.dwBytesRecorded=c.mem.r32(guest+8);header.host.dwUser=c.mem.r32(guest+12);header.host.dwFlags=c.mem.r32(guest+16);header.host.dwLoops=c.mem.r32(guest+20);header.host.lpNext=nullptr;header.host.reserved=c.mem.r32(guest+28);MMRESULT result=fn(out->second.native,&header.host,sizeof(header.host));c.mem.w32(guest+16,header.host.dwFlags);return result;});
    r.add("winmm.dll","waveOutWrite",Conv::Stdcall,3,[&h](Cpu& c)->uint32_t{using Fn=MMRESULT(WINAPI*)(HWAVEOUT,LPWAVEHDR,UINT);auto fn=waveout_export<Fn>(h,"XbnWaveOutWrite");auto out=x86_wave_outputs().find(c.arg(0));if(!fn||out==x86_wave_outputs().end())return MMSYSERR_INVALHANDLE;uint32_t guest=c.arg(1);if(!guest||c.arg(2)<32)return MMSYSERR_INVALPARAM;auto it=out->second.headers.find(guest);if(it==out->second.headers.end())return WAVERR_UNPREPARED;auto& header=it->second;uint32_t data=c.mem.r32(guest),length=c.mem.r32(guest+4);if(!data||!length)return MMSYSERR_INVALPARAM;header.bytes=c.mem.read_bytes(data,length);header.host.lpData=reinterpret_cast<LPSTR>(header.bytes.data());header.host.dwBufferLength=length;header.host.dwFlags=c.mem.r32(guest+16);MMRESULT result=fn(out->second.native,&header.host,sizeof(header.host));if(result==MMSYSERR_NOERROR){header.notified=false;out->second.order.push_back(guest);c.mem.w32(guest+16,header.host.dwFlags);}return result;});
    r.add("winmm.dll","waveOutUnprepareHeader",Conv::Stdcall,3,[&h](Cpu& c)->uint32_t{using Fn=MMRESULT(WINAPI*)(HWAVEOUT,LPWAVEHDR,UINT);auto fn=waveout_export<Fn>(h,"XbnWaveOutUnprepareHeader");auto out=x86_wave_outputs().find(c.arg(0));if(!fn||out==x86_wave_outputs().end())return MMSYSERR_INVALHANDLE;if(!c.arg(1)||c.arg(2)<32)return MMSYSERR_INVALPARAM;auto it=out->second.headers.find(c.arg(1));if(it==out->second.headers.end())return WAVERR_UNPREPARED;MMRESULT result=fn(out->second.native,&it->second.host,sizeof(WAVEHDR));if(result==MMSYSERR_NOERROR){c.mem.w32(c.arg(1)+16,it->second.host.dwFlags);out->second.headers.erase(it);}return result;});
    r.add("winmm.dll","waveOutGetPosition",Conv::Stdcall,3,[&h](Cpu& c)->uint32_t{using Fn=MMRESULT(WINAPI*)(HWAVEOUT,LPMMTIME,UINT);auto fn=waveout_export<Fn>(h,"XbnWaveOutGetPosition");auto out=x86_wave_outputs().find(c.arg(0));if(!fn||out==x86_wave_outputs().end())return MMSYSERR_INVALHANDLE;uint32_t address=c.arg(1);if(!address||c.arg(2)<12)return MMSYSERR_INVALPARAM;MMTIME time{};time.wType=WORD(c.mem.r32(address));MMRESULT result=fn(out->second.native,&time,sizeof(time));if(result==MMSYSERR_NOERROR){c.mem.w32(address,time.wType);if(time.wType==TIME_BYTES)c.mem.w32(address+4,time.u.cb);else if(time.wType==TIME_SAMPLES)c.mem.w32(address+4,time.u.sample);else if(time.wType==TIME_MS)c.mem.w32(address+4,time.u.ms);else c.mem.w32(address,time.wType);waveout_process(c.arg(0),out->second,c);}return result;});
    r.add("winmm.dll","waveOutReset",Conv::Stdcall,1,[&h](Cpu& c)->uint32_t{using Fn=MMRESULT(WINAPI*)(HWAVEOUT);auto fn=waveout_export<Fn>(h,"XbnWaveOutReset");auto out=x86_wave_outputs().find(c.arg(0));if(!fn||out==x86_wave_outputs().end())return MMSYSERR_INVALHANDLE;MMRESULT result=fn(out->second.native);if(result==MMSYSERR_NOERROR)waveout_process(c.arg(0),out->second,c);return result;});
    auto pause_restart=[&h](Cpu& c,const char* name)->uint32_t{using Fn=MMRESULT(WINAPI*)(HWAVEOUT);auto fn=waveout_export<Fn>(h,name);auto out=x86_wave_outputs().find(c.arg(0));return !fn||out==x86_wave_outputs().end()?uint32_t(MMSYSERR_INVALHANDLE):uint32_t(fn(out->second.native));};
    r.add("winmm.dll","waveOutPause",Conv::Stdcall,1,[pause_restart](Cpu& c){return pause_restart(c,"XbnWaveOutPause");});
    r.add("winmm.dll","waveOutRestart",Conv::Stdcall,1,[pause_restart](Cpu& c){return pause_restart(c,"XbnWaveOutRestart");});
    r.add("winmm.dll","waveOutSetVolume",Conv::Stdcall,2,[&h](Cpu& c)->uint32_t{using Fn=MMRESULT(WINAPI*)(HWAVEOUT,DWORD);auto fn=waveout_export<Fn>(h,"XbnWaveOutSetVolume");auto out=x86_wave_outputs().find(c.arg(0));return !fn||out==x86_wave_outputs().end()?uint32_t(MMSYSERR_INVALHANDLE):uint32_t(fn(out->second.native,c.arg(1)));});
    r.add("winmm.dll","waveOutGetVolume",Conv::Stdcall,2,[&h](Cpu& c)->uint32_t{using Fn=MMRESULT(WINAPI*)(HWAVEOUT,LPDWORD);auto fn=waveout_export<Fn>(h,"XbnWaveOutGetVolume");auto out=x86_wave_outputs().find(c.arg(0));if(!fn||out==x86_wave_outputs().end())return MMSYSERR_INVALHANDLE;if(!c.arg(1))return MMSYSERR_INVALPARAM;DWORD volume=0;MMRESULT result=fn(out->second.native,&volume);if(result==MMSYSERR_NOERROR)c.mem.w32(c.arg(1),volume);return result;});
    r.add("winmm.dll","waveOutMessage",Conv::Stdcall,4,[](Cpu&){return uint32_t(MMSYSERR_NODRIVER);});
    r.add("winmm.dll","waveOutGetErrorTextA",Conv::Stdcall,3,[](Cpu&){return uint32_t(MMSYSERR_NODRIVER);});
    r.add("winmm.dll","waveOutGetErrorTextW",Conv::Stdcall,3,[](Cpu&){return uint32_t(MMSYSERR_NODRIVER);});
    for(const char* name:{"waveOutCacheDrumPatches","waveOutCachePatches"})r.add("winmm.dll",name,Conv::Stdcall,4,[](Cpu&){return uint32_t(MMSYSERR_NOTSUPPORTED);});
    r.add("winmm.dll","waveOutGetID",Conv::Stdcall,2,[](Cpu&){return uint32_t(MMSYSERR_NOTSUPPORTED);});
    for(const char* name:{"waveOutGetPitch","waveOutGetPlaybackRate"})r.add("winmm.dll",name,Conv::Stdcall,2,[](Cpu&){return uint32_t(MMSYSERR_NOTSUPPORTED);});
    for(const char* name:{"waveOutSetPitch","waveOutSetPlaybackRate"})r.add("winmm.dll",name,Conv::Stdcall,2,[](Cpu&){return uint32_t(MMSYSERR_NOTSUPPORTED);});
    r.add("winmm.dll","waveOutClose",Conv::Stdcall,1,[](Cpu& c)->uint32_t{return waveout_close_output(c.arg(0),c);});
    static bool wavein_logged=false;auto no_wavein=[&h](){if(!wavein_logged){wavein_logged=true;if(h.route_trace)h.route_trace("winmm waveIn unsupported: no capture driver");}};
    r.add("winmm.dll","waveInGetNumDevs",Conv::Stdcall,0,[no_wavein](Cpu&){no_wavein();return 0u;});
    r.add("winmm.dll","waveInOpen",Conv::Stdcall,6,[no_wavein](Cpu& c)->uint32_t{no_wavein();if(c.arg(0))c.mem.w32(c.arg(0),0);return MMSYSERR_NODRIVER;});
    r.add("winmm.dll","waveInClose",Conv::Stdcall,1,[no_wavein](Cpu&){no_wavein();return uint32_t(MMSYSERR_NODRIVER);});
    r.add("winmm.dll","waveInPrepareHeader",Conv::Stdcall,3,[no_wavein](Cpu&){no_wavein();return uint32_t(MMSYSERR_NODRIVER);});
    r.add("winmm.dll","waveInUnprepareHeader",Conv::Stdcall,3,[no_wavein](Cpu&){no_wavein();return uint32_t(MMSYSERR_NODRIVER);});
    r.add("winmm.dll","waveInAddBuffer",Conv::Stdcall,3,[no_wavein](Cpu&){no_wavein();return uint32_t(MMSYSERR_NODRIVER);});
    r.add("winmm.dll","waveInStart",Conv::Stdcall,1,[no_wavein](Cpu&){no_wavein();return uint32_t(MMSYSERR_NODRIVER);});
    r.add("winmm.dll","waveInStop",Conv::Stdcall,1,[no_wavein](Cpu&){no_wavein();return uint32_t(MMSYSERR_NODRIVER);});
    r.add("winmm.dll","waveInReset",Conv::Stdcall,1,[no_wavein](Cpu&){no_wavein();return uint32_t(MMSYSERR_NODRIVER);});
    r.add("winmm.dll","waveInGetPosition",Conv::Stdcall,3,[no_wavein](Cpu&){no_wavein();return uint32_t(MMSYSERR_NODRIVER);});
    r.add("winmm.dll","waveInGetDevCapsA",Conv::Stdcall,3,[no_wavein](Cpu&){no_wavein();return uint32_t(MMSYSERR_NODRIVER);});
    r.add("winmm.dll","waveInGetDevCapsW",Conv::Stdcall,3,[no_wavein](Cpu&){no_wavein();return uint32_t(MMSYSERR_NODRIVER);});
}
inline void register_dsound(Registry& r,Host& h) {
    register_dsound_com(h.com,h);
    register_waveout(r,h);
    auto create=[&h](Cpu& c,bool)->uint32_t {if(!c.arg(1))return E_POINTER;c.mem.w32(c.arg(1),0);if(c.arg(2))return DSERR_NOAGGREGATION;GUID id{},*idp=nullptr;if(c.arg(0)){auto bytes=c.mem.read_bytes(c.arg(0),sizeof(id));memcpy(&id,bytes.data(),sizeof(id));idp=&id;}if(!h.dsound_factory)return DSERR_NODRIVER_X86;uintptr_t result=0;uint32_t hr=uint32_t(h.dsound_factory(idp,&result));if(FAILED(HRESULT(hr))||!result){if(result)reinterpret_cast<IUnknown*>(result)->Release();return FAILED(HRESULT(hr))?hr:DSERR_NODRIVER_X86;}c.mem.w32(c.arg(1),dsound_wrap_device(h.com,c,h,reinterpret_cast<IDirectSound8*>(result)));return hr;};
    r.add("dsound.dll","DirectSoundCreate",Conv::Stdcall,3,[create](Cpu& c){return create(c,false);});
    r.add("dsound.dll","DirectSoundCreate8",Conv::Stdcall,3,[create](Cpu& c){return create(c,true);});
    auto get_device_id=[](Cpu& c)->uint32_t {if(!c.arg(0)||!c.arg(1))return E_POINTER;GUID source{},destination={0xDEF00000,0x9C6D,0x47ED,{0xAA,0xF1,0x4D,0xDA,0x8F,0x2B,0x5C,0x03}};auto bytes=c.mem.read_bytes(c.arg(0),sizeof(source));memcpy(&source,bytes.data(),sizeof(source));if(!IsEqualGUID(source,destination))return DSERR_NODRIVER_X86;c.mem.write_bytes(c.arg(1),&destination,sizeof(destination));return S_OK;};
    r.add("dsound.dll","GetDeviceID",Conv::Stdcall,2,get_device_id);
    auto enumerate=[&h](Cpu& c,bool wide)->uint32_t {
        const uint32_t callback=c.arg(0),context=c.arg(1);if(!callback)return E_INVALIDARG;
        if(!h.dsound_factory)return DSERR_NODRIVER_X86;uintptr_t device=0;HRESULT available=HRESULT(h.dsound_factory(nullptr,&device));if(FAILED(available)||!device)return FAILED(available)?uint32_t(available):DSERR_NODRIVER_X86;reinterpret_cast<IUnknown*>(device)->Release();
        static const char description_a[]="Default DirectSound Device",module_a[]="dsound.dll";
        static const char16_t description_w[]=u"Default DirectSound Device",module_w[]=u"dsound.dll";
        const uint32_t desc_size=wide?uint32_t(sizeof(description_w)):uint32_t(sizeof(description_a));
        const uint32_t mod_size=wide?uint32_t(sizeof(module_w)):uint32_t(sizeof(module_a));
        const GUID id={0xDEF00000,0x9C6D,0x47ED,{0xAA,0xF1,0x4D,0xDA,0x8F,0x2B,0x5C,0x03}};
        // The strings and the GUID are only lent to the callback; they are recycled when it returns or faults.
        const D3d9GuestCopy desc(h,c,wide?static_cast<const void*>(description_w):description_a,desc_size);
        const D3d9GuestCopy module(h,c,wide?static_cast<const void*>(module_w):module_a,mod_size);
        const D3d9GuestCopy guid(h,c,&id,sizeof(id));
        c.call(callback,{guid.at,desc.at,module.at,context});return S_OK;
    };
    r.add("dsound.dll","DirectSoundEnumerateA",Conv::Stdcall,2,[enumerate](Cpu& c){return enumerate(c,false);});
    r.add("dsound.dll","DirectSoundEnumerateW",Conv::Stdcall,2,[enumerate](Cpu& c){return enumerate(c,true);});
    dsound_register_capture(r);
    dsound_register_ordinals(r);
}
}
#else
namespace x86 {
inline void register_dsound(Registry& r,Host&) {
    auto no_driver=[](Cpu&)->uint32_t{return 6u;};
    // Off Windows there is no host DirectSound: every dsound.dll export answers DSERR_NODRIVER honestly.
    auto no_create=[](Cpu& c)->uint32_t{return dsound_no_capture_create(c);};
    auto no_enumerate=[](Cpu& c)->uint32_t{return dsound_no_capture_enumerate(c);};
    r.add("dsound.dll","DirectSoundCreate",Conv::Stdcall,3,no_create);
    r.add("dsound.dll","DirectSoundCreate8",Conv::Stdcall,3,no_create);
    r.add("dsound.dll","DirectSoundEnumerateA",Conv::Stdcall,2,no_enumerate);
    r.add("dsound.dll","DirectSoundEnumerateW",Conv::Stdcall,2,no_enumerate);
    r.add("dsound.dll","GetDeviceID",Conv::Stdcall,2,[](Cpu& c)->uint32_t{return c.arg(0)&&c.arg(1)?DSERR_NODRIVER_X86:DS_E_POINTER;});
    dsound_register_capture(r);
    dsound_register_ordinals(r);
    r.add("winmm.dll","waveOutGetNumDevs",Conv::Stdcall,0,[](Cpu&)->uint32_t{return 0;});
    r.add("winmm.dll","waveOutOpen",Conv::Stdcall,6,no_driver);
    r.add("winmm.dll","waveOutClose",Conv::Stdcall,1,no_driver);
    r.add("winmm.dll","waveOutPrepareHeader",Conv::Stdcall,3,no_driver);
    r.add("winmm.dll","waveOutUnprepareHeader",Conv::Stdcall,3,no_driver);
    r.add("winmm.dll","waveOutWrite",Conv::Stdcall,3,no_driver);
    r.add("winmm.dll","waveOutGetPosition",Conv::Stdcall,3,no_driver);
    r.add("winmm.dll","waveOutReset",Conv::Stdcall,1,no_driver);
    r.add("winmm.dll","waveOutGetDevCapsA",Conv::Stdcall,3,no_driver);
    r.add("winmm.dll","waveOutGetDevCapsW",Conv::Stdcall,3,no_driver);
    r.add("winmm.dll","waveOutPause",Conv::Stdcall,1,no_driver);
    r.add("winmm.dll","waveOutRestart",Conv::Stdcall,1,no_driver);
    r.add("winmm.dll","waveOutSetVolume",Conv::Stdcall,2,no_driver);
    r.add("winmm.dll","waveOutGetVolume",Conv::Stdcall,2,no_driver);
    r.add("winmm.dll","waveOutMessage",Conv::Stdcall,4,no_driver);
    for(const char* name:{"waveOutCacheDrumPatches","waveOutCachePatches"})r.add("winmm.dll",name,Conv::Stdcall,4,no_driver);
    r.add("winmm.dll","waveOutGetID",Conv::Stdcall,2,no_driver);
    for(const char* name:{"waveOutGetPitch","waveOutGetPlaybackRate","waveOutSetPitch","waveOutSetPlaybackRate"})r.add("winmm.dll",name,Conv::Stdcall,2,no_driver);
    r.add("winmm.dll","waveInGetNumDevs",Conv::Stdcall,0,[](Cpu&)->uint32_t{return 0;});
    r.add("winmm.dll","waveInOpen",Conv::Stdcall,6,no_driver);
    r.add("winmm.dll","waveInClose",Conv::Stdcall,1,no_driver);
    r.add("winmm.dll","waveInPrepareHeader",Conv::Stdcall,3,no_driver);
    r.add("winmm.dll","waveInUnprepareHeader",Conv::Stdcall,3,no_driver);
    r.add("winmm.dll","waveInAddBuffer",Conv::Stdcall,3,no_driver);
    r.add("winmm.dll","waveInGetPosition",Conv::Stdcall,3,no_driver);
    r.add("winmm.dll","waveInGetDevCapsA",Conv::Stdcall,3,no_driver);
    r.add("winmm.dll","waveInGetDevCapsW",Conv::Stdcall,3,no_driver);
    r.add("winmm.dll","waveInStart",Conv::Stdcall,1,no_driver);
    r.add("winmm.dll","waveInStop",Conv::Stdcall,1,no_driver);
    r.add("winmm.dll","waveInReset",Conv::Stdcall,1,no_driver);
    r.add("winmm.dll","waveInMessage",Conv::Stdcall,4,no_driver);
    r.add("winmm.dll","waveOutGetErrorTextA",Conv::Stdcall,3,no_driver);
    r.add("winmm.dll","waveOutGetErrorTextW",Conv::Stdcall,3,no_driver);
    r.add("winmm.dll","waveInGetErrorTextA",Conv::Stdcall,3,no_driver);
    r.add("winmm.dll","waveInGetErrorTextW",Conv::Stdcall,3,no_driver);
    r.add("winmm.dll","PlaySoundA",Conv::Stdcall,3,[](Cpu&)->uint32_t{return 0;});
    r.add("winmm.dll","PlaySoundW",Conv::Stdcall,3,[](Cpu&)->uint32_t{return 0;});
}
}
#endif
