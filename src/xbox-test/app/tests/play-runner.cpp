#include <windows.h>
#include <dxgi1_4.h>
#include <cstdio>
#include <string>
#include <vector>
#include <cstdint>
#include <cstring>
#include <new>
#include <optional>
#include <thread>
#include <mutex>
#include <condition_variable>
#include <chrono>
// Wine 10 lacks VirtualProtectFromApp; this host-only alias preserves W^X.
static BOOL WINAPI hostProtect(void* p,SIZE_T n,DWORD flags,DWORD* old) {
    using Fn=BOOL(WINAPI*)(void*,SIZE_T,DWORD,DWORD*);
    auto f=(Fn)GetProcAddress(GetModuleHandleW(L"kernel32.dll"),"VirtualProtect");return f(p,n,flags,old);
}
static HMODULE WINAPI hostPackaged(LPCWSTR name,DWORD) {
    using Fn=HMODULE(WINAPI*)(LPCWSTR);
    auto f=(Fn)GetProcAddress(GetModuleHandleW(L"kernel32.dll"),"LoadLibraryW");return f(name);
}
// Observe ownership from a different native thread at native resolver calls.
// This is deterministic contention, not a sleep-based vector crash race.
static bool probeLoaderLock=false, hideModuleFilename=false;
static unsigned loaderLockChecks=0, loaderLockFailures=0;
// Mode "lobbies": the round trips the fake CM served, so the mode can tell the
// launcher's tap answered the guest and the provider's stand-in did not.
static std::atomic<int> lobbyCreates{0}, lobbyLists{0}, lobbyJoins{0}, lobbyLeaves{0};
// Phase 2: SetLobbyData / chat / game server / invite requests, and list filters, the CM saw.
static std::atomic<int> lobbySetData{0}, lobbyChats{0}, lobbyServers{0}, lobbyInvites{0}, lobbyFilters{0};
static void observeLoaderLock();
static DWORD WINAPI hostFilename(HMODULE h,LPWSTR out,DWORD size) {
    if(probeLoaderLock)observeLoaderLock();
    return hideModuleFilename?0:GetModuleFileNameW(h,out,size);
}
static FARPROC WINAPI hostProc(HMODULE h,LPCSTR name) {
    if(!IS_INTRESOURCE(name)) {
        if(!strcmp(name,"GetModuleFileNameW"))return (FARPROC)&hostFilename;
        if(probeLoaderLock)observeLoaderLock();
    }
    return GetProcAddress(h,name);
}
#define GetProcAddress hostProc
#define VirtualProtectFromApp hostProtect
#define LoadPackagedLibrary hostPackaged
#include "../host/wxl_mapper.h"
#include "../host/mlp_probe.h"
#include "../steam_install_vdf.h"
#include "../donors/probe.h"
#include <winrt/base.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Storage.Streams.h>
#include <winrt/Windows.Web.Http.h>
#include "../dxil_runtime.h"
static std::wstring g_dir;
#include "../host/play_runtime.h"
#include "../host/mono_host.h"
#include "../host/fna_driver.h"
#include "../host/x86/x86_file_guard.h"
#include "../x86_host.h"
#include "../host/guest_watchdog.h"
#include "../steam_leaderboards.h"
#include "../steam_persona.h"
#include "../steam_interfaces_txt.h"
#include "../launch_target.h"
extern "C" int play_runner_pe32(const wchar_t* stateRoot,const wchar_t* gameRoot,const wchar_t* exe,unsigned long* exitCode);
// OFF-DEVICE stand-in for the application's CoreWindow (game mode only). Play's
// unchanged factory adapter still validates every guest HWND; only its final
// CreateSwapChainForCoreWindow step presents to a native Wine window instead.
namespace host_surface {
static HWND window=nullptr;
struct Token final : IUnknown {
    LONG refs=1;
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id,void** out) override {
        if(!out)return E_POINTER;*out=nullptr;
        if(id!=__uuidof(IUnknown))return E_NOINTERFACE;
        *out=this;AddRef();return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override {return InterlockedIncrement(&refs);}
    ULONG STDMETHODCALLTYPE Release() override {return InterlockedDecrement(&refs);}
};
static Token token;
// Wine's D3D11 swap chain returns E_NOTIMPL from CheckColorSpaceSupport,
// SetColorSpace1 and SetRotation. The console's DXGI implements them, and
// SDL3's D3D11 renderer refuses a chain that does not report sRGB as
// presentable or reject identity rotation. As part of this stand-in, answer as
// DXGI does for the default sRGB (G22/P709) colour space and identity rotation
// only; everything else keeps Wine's answer.
static HRESULT (STDMETHODCALLTYPE* wineCheck)(IDXGISwapChain3*,DXGI_COLOR_SPACE_TYPE,UINT*)=nullptr;
static HRESULT (STDMETHODCALLTYPE* wineSet)(IDXGISwapChain3*,DXGI_COLOR_SPACE_TYPE)=nullptr;
static HRESULT STDMETHODCALLTYPE checkColorSpace(IDXGISwapChain3* c,DXGI_COLOR_SPACE_TYPE space,UINT* support) {
    if(space!=DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709)return wineCheck(c,space,support);
    if(!support)return E_INVALIDARG;
    *support=DXGI_SWAP_CHAIN_COLOR_SPACE_SUPPORT_FLAG_PRESENT;return S_OK;
}
static HRESULT STDMETHODCALLTYPE setColorSpace(IDXGISwapChain3* c,DXGI_COLOR_SPACE_TYPE space) {
    return space==DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709?S_OK:wineSet(c,space);
}
static HRESULT (STDMETHODCALLTYPE* wineRotation)(IDXGISwapChain1*,DXGI_MODE_ROTATION)=nullptr;
static HRESULT STDMETHODCALLTYPE setRotation(IDXGISwapChain1* c,DXGI_MODE_ROTATION rotation) {
    return rotation==DXGI_MODE_ROTATION_IDENTITY?S_OK:wineRotation(c,rotation);
}
static HRESULT present(IDXGIFactory2* factory,IUnknown* device,IUnknown*,const DXGI_SWAP_CHAIN_DESC1* desc,IDXGIOutput* output,IDXGISwapChain1** chain) {
    HRESULT hr=factory->CreateSwapChainForHwnd(device,window,desc,nullptr,output,chain);
    IDXGISwapChain3* three=nullptr;
    if(SUCCEEDED(hr)&&SUCCEEDED((*chain)->QueryInterface(__uuidof(IDXGISwapChain3),(void**)&three))) {
        // vtable: IDXGISwapChain1::SetRotation 27; IDXGISwapChain3::
        // CheckColorSpaceSupport 37, SetColorSpace1 38 (one vtable, shared by
        // every chain Wine creates, so patch it once).
        void** slots=*(void***)three;DWORD old=0;
        if(slots[37]!=(void*)&checkColorSpace&&VirtualProtect(&slots[27],12*sizeof(void*),PAGE_READWRITE,&old)) {
            wineRotation=(decltype(wineRotation))slots[27];
            wineCheck=(decltype(wineCheck))slots[37];wineSet=(decltype(wineSet))slots[38];
            slots[27]=(void*)&setRotation;slots[37]=(void*)&checkColorSpace;slots[38]=(void*)&setColorSpace;
            VirtualProtect(&slots[27],12*sizeof(void*),old,&old);
        }
        three->Release();
    }
    return hr;
}
// The runner is a UWP build: desktop user32 is reached by name, with its
// Win64 types declared here (WNDCLASSW, MSG and the constants used).
using WndProc=LRESULT(CALLBACK*)(HWND,UINT,WPARAM,LPARAM);
struct WndClass {UINT style;WndProc proc;int classExtra,windowExtra;HINSTANCE instance;HANDLE icon,cursor,background;LPCWSTR menu,name;};
struct HostMsg {HWND hwnd;UINT message;WPARAM wParam;LPARAM lParam;DWORD time;POINT pt;};
static_assert(sizeof(WndClass)==72&&sizeof(HostMsg)==48,"Win64 user32 layouts");
constexpr DWORD overlappedVisible=0x00CF0000|0x10000000; // WS_OVERLAPPEDWINDOW|WS_VISIBLE
constexpr DWORD allInput=0x04FF; // QS_ALLINPUT
template<class F> static F user(const char* name) {
    static HMODULE module=LoadLibraryW(L"user32.dll");
    return module?(F)GetProcAddress(module,name):nullptr;
}
static LRESULT CALLBACK proc(HWND h,UINT m,WPARAM w,LPARAM l) {
    return user<WndProc>("DefWindowProcW")(h,m,w,l);
}
static bool create() {
    auto registerClass=user<ATOM(WINAPI*)(const WndClass*)>("RegisterClassW");
    auto createWindow=user<HWND(WINAPI*)(DWORD,LPCWSTR,LPCWSTR,DWORD,int,int,int,int,HWND,HANDLE,HINSTANCE,void*)>("CreateWindowExW");
    if(!registerClass||!createWindow)return false;
    WndClass cls{};cls.proc=proc;cls.instance=GetModuleHandleW(nullptr);cls.name=L"play-host-surface";
    if(!registerClass(&cls))return false;
    window=createWindow(0,cls.name,L"Play off-device surface",overlappedVisible,0,0,1280,720,nullptr,nullptr,cls.instance,nullptr);
    return window!=nullptr;
}
// Optional synthetic gamepad (PRUN_GAME_PAD="a@45,start@60"): pad 0 is
// connected idle, then each button is pressed for 200 ms at its second. It
// feeds the same xinput_core slots the launcher publishes from real pads.
// Every press is logged as SYNTHETIC; without the variable nothing changes.
struct PadPress {WORD buttons;ULONGLONG at;bool pressed=false,released=false;};
static std::vector<PadPress> presses;
static void (*padLog)(const char*)=nullptr;
static void schedulePad(void (*log)(const char*)) {
    wchar_t value[512];DWORD n=GetEnvironmentVariableW(L"PRUN_GAME_PAD",value,512);
    if(!n||n>=512)return;
    padLog=log;std::wstring text(value,n);
    static const std::pair<const wchar_t*,WORD> names[]={{L"a",XINPUT_GAMEPAD_A},{L"b",XINPUT_GAMEPAD_B},
        {L"x",XINPUT_GAMEPAD_X},{L"y",XINPUT_GAMEPAD_Y},{L"start",XINPUT_GAMEPAD_START},{L"back",XINPUT_GAMEPAD_BACK},
        {L"up",XINPUT_GAMEPAD_DPAD_UP},{L"down",XINPUT_GAMEPAD_DPAD_DOWN},{L"left",XINPUT_GAMEPAD_DPAD_LEFT},
        {L"right",XINPUT_GAMEPAD_DPAD_RIGHT}};
    for(size_t pos=0;pos<text.size();) {
        size_t comma=text.find(L',',pos);if(comma==std::wstring::npos)comma=text.size();
        auto item=text.substr(pos,comma-pos);pos=comma+1;
        auto at=item.find(L'@');if(at==std::wstring::npos)continue;
        auto button=item.substr(0,at);
        for(auto& name:names)if(button==name.first)presses.push_back({name.second,ULONGLONG(_wtoi(item.c_str()+at+1))*1000});
    }
    if(presses.empty())return;
    XINPUT_GAMEPAD idle{};xinput_core::publish(0,&idle);
    char line[96];snprintf(line,sizeof line,"SYNTHETIC PAD connected idle; %zu scheduled presses",presses.size());log(line);
}
static void drivePad(ULONGLONG elapsed) {
    for(auto& p:presses) {
        XINPUT_GAMEPAD pad{};
        if(!p.pressed&&elapsed>=p.at) {
            pad.wButtons=p.buttons;xinput_core::publish(0,&pad);p.pressed=true;
            char line[96];snprintf(line,sizeof line,"SYNTHETIC PAD press buttons=0x%04x at %llu ms",p.buttons,elapsed);padLog(line);
        } else if(p.pressed&&!p.released&&elapsed>=p.at+200) {
            xinput_core::publish(0,&pad);p.released=true;padLog("SYNTHETIC PAD release");
        }
    }
}
// Pump the native surface window while the guest worker runs.
static void wait(HANDLE worker,DWORD ms) {
    auto msgWait=user<DWORD(WINAPI*)(DWORD,const HANDLE*,BOOL,DWORD,DWORD)>("MsgWaitForMultipleObjects");
    auto peek=user<BOOL(WINAPI*)(HostMsg*,HWND,UINT,UINT,UINT)>("PeekMessageW");
    auto dispatch=user<LRESULT(WINAPI*)(const HostMsg*)>("DispatchMessageW");
    ULONGLONG start=GetTickCount64(),end=start+ms;
    for(;;) {
        ULONGLONG now=GetTickCount64();
        drivePad(now-start);
        if(now>=end)return;
        DWORD left=DWORD(std::min<ULONGLONG>(end-now,100));
        if(msgWait(worker?1:0,worker?&worker:nullptr,FALSE,left,allInput)==WAIT_OBJECT_0&&worker)return;
        HostMsg m;while(peek(&m,nullptr,0,0,1/*PM_REMOVE*/))dispatch(&m);
    }
}
}
#include "../launch_status.h"
#undef GetProcAddress
static DWORD WINAPI tryLoaderLock(void*) {
    auto& mutex=play_runtime::state->loaderMutex;
    if(!mutex.try_lock())return ERROR_BUSY;
    mutex.unlock();return 0;
}
static void observeLoaderLock() {
    ++loaderLockChecks;
    HANDLE thread=CreateThread(nullptr,0,tryLoaderLock,nullptr,0,nullptr);
    DWORD code=0;
    bool held=thread && WaitForSingleObject(thread,10000)==WAIT_OBJECT_0 &&
        GetExitCodeThread(thread,&code) && code==ERROR_BUSY;
    if(thread)CloseHandle(thread);
    if(!held)++loaderLockFailures;
}
static void* guardedModule=nullptr;
static unsigned registryReads=0;
static LONG CALLBACK registryRead(EXCEPTION_POINTERS* ep) {
    auto record=ep->ExceptionRecord;
    if(record->ExceptionCode!=0x80000001 || record->NumberParameters<2 ||
       record->ExceptionInformation[1]<(uintptr_t)guardedModule ||
       record->ExceptionInformation[1]-(uintptr_t)guardedModule>=sizeof(play_runtime::Module))return EXCEPTION_CONTINUE_SEARCH;
    // PAGE_GUARD clears on the first metadata read. Check lock ownership at
    // find(), before any native resolver callback, then retry that same read.
    ++registryReads;observeLoaderLock();return EXCEPTION_CONTINUE_EXECUTION;
}
static bool loaderLockTest() {
    auto kernel=GetModuleHandleW(L"kernel32.dll");
    auto add=(PVOID(WINAPI*)(ULONG,PVECTORED_EXCEPTION_HANDLER))GetProcAddress(kernel,"AddVectoredExceptionHandler");
    auto remove=(ULONG(WINAPI*)(PVOID))GetProcAddress(kernel,"RemoveVectoredExceptionHandler");
    if(!add||!remove)return false;
    // A dedicated RW-only metadata page makes the registry's first read
    // observable without a timing race or executable test stub.
    guardedModule=VirtualAlloc(nullptr,sizeof(play_runtime::Module),MEM_COMMIT|MEM_RESERVE,PAGE_READWRITE);
    if(!guardedModule)return false;
    auto module=new(guardedModule) play_runtime::Module();
    auto observer=add(1,registryRead);
    if(!observer){module->~Module();VirtualFree(guardedModule,0,MEM_RELEASE);return false;}
    {std::lock_guard<play_runtime::LoaderMutex> lock(play_runtime::state->loaderMutex);
     play_runtime::state->modules.emplace_back(module);}
    DWORD old=0;
    bool guarded=VirtualProtect(guardedModule,sizeof(*module),PAGE_READWRITE|PAGE_GUARD,&old)!=FALSE;
    probeLoaderLock=true;
    bool ok=play_runtime::proc(kernel,"InitializeCriticalSectionEx")!=nullptr;
    ok=play_runtime::proc(kernel,"GetProcAddress")==FARPROC(&play_runtime::proc)&&ok;
    hideModuleFilename=true;
    ok=play_runtime::proc(kernel,"InitializeCriticalSectionEx")!=nullptr&&ok;
    hideModuleFilename=false;probeLoaderLock=false;
    remove(observer);
    // Clear any unconsumed guard before destroying test-only metadata.
    VirtualProtect(guardedModule,sizeof(*module),PAGE_READWRITE,&old);
    {std::lock_guard<play_runtime::LoaderMutex> lock(play_runtime::state->loaderMutex);
     play_runtime::state->modules.back().release();play_runtime::state->modules.pop_back();}
    module->~Module();VirtualFree(guardedModule,0,MEM_RELEASE);guardedModule=nullptr;
    printf("PLAY-LOADER-LOCK registry-reads=%u checks=%u unlocked=%u\n",registryReads,loaderLockChecks,loaderLockFailures);fflush(stdout);
    return ok && guarded && registryReads==1 && loaderLockChecks>=4 && !loaderLockFailures;
}
// Pause after the owned DllMain has returned FALSE but before the runtime
// publishes initializationFailed. Events and try_lock discriminate ownership;
// no scheduler delay and no rejected/uninitialized export invocation is used.
static HANDLE attachReached=nullptr, attachRelease=nullptr, lookupAttempted=nullptr, lookupDone=nullptr;
static HMODULE attachingModule=nullptr, attachResult=nullptr;
static FARPROC attachExport=nullptr;
static DWORD attachError=0, lookupError=0;
static bool attachWaitOK=false, lookupOwned=false, checkStartupLock=false;
static DWORD WINAPI rejectingLoad(void*) {
    attachResult=play_runtime::loadW(L"play-reject.dll");attachError=GetLastError();return 0;
}
static DWORD WINAPI lookupDuringAttach(void*) {
    auto& mutex=play_runtime::state->loaderMutex;
    lookupOwned=mutex.try_lock();if(lookupOwned)mutex.unlock();
    SetEvent(lookupAttempted);
    attachExport=play_runtime::proc(attachingModule,"dependency_check");lookupError=GetLastError();
    SetEvent(lookupDone);return 0;
}
static bool attachPublicationTest() {
    attachReached=CreateEventW(nullptr,TRUE,FALSE,nullptr);
    attachRelease=CreateEventW(nullptr,TRUE,FALSE,nullptr);
    lookupAttempted=CreateEventW(nullptr,TRUE,FALSE,nullptr);
    lookupDone=CreateEventW(nullptr,TRUE,FALSE,nullptr);
    if(!attachReached||!attachRelease||!lookupAttempted||!lookupDone)return false;
    HANDLE loader=CreateThread(nullptr,0,rejectingLoad,nullptr,0,nullptr), lookup=nullptr;
    bool reached=loader&&WaitForSingleObject(attachReached,10000)==WAIT_OBJECT_0;
    bool attempted=false, completed=false;
    if(reached) {
        lookup=CreateThread(nullptr,0,lookupDuringAttach,nullptr,0,nullptr);
        attempted=lookup&&WaitForSingleObject(lookupAttempted,10000)==WAIT_OBJECT_0;
        // The old unlocked path must finish its lookup BEFORE attach resumes.
        // The fixed path owns the mutex: release attach so proc can acquire it.
        if(attempted&&lookupOwned)completed=WaitForSingleObject(lookupDone,10000)==WAIT_OBJECT_0;
    }
    SetEvent(attachRelease);
    bool loaded=loader&&WaitForSingleObject(loader,10000)==WAIT_OBJECT_0;
    if(lookup)completed=WaitForSingleObject(lookupDone,10000)==WAIT_OBJECT_0&&WaitForSingleObject(lookup,10000)==WAIT_OBJECT_0;
    auto module=loaded?play_runtime::named(L"play-reject.dll"):nullptr;
    bool ok=reached&&attempted&&completed&&loaded&&attachWaitOK&&!lookupOwned&&
        !attachExport&&lookupError==ERROR_PROC_NOT_FOUND&&!attachResult&&attachError==ERROR_DLL_INIT_FAILED&&
        module&&module->initializationFailed&&!module->initializing&&!module->initialized&&
        module->image.tlsAttached&&!module->image.attached;
    printf("PLAY-ATTACH-PUBLICATION reached=%d attempted=%d unlocked=%d escaped=%d lookup-error=%lu load-error=%lu\n",
        int(reached),int(attempted),int(lookupOwned),int(attachExport!=nullptr),lookupError,attachError);fflush(stdout);
    if(lookup)CloseHandle(lookup);if(loader)CloseHandle(loader);
    for(auto h:{attachReached,attachRelease,lookupAttempted,lookupDone})CloseHandle(h);
    attachReached=attachRelease=lookupAttempted=lookupDone=nullptr;return ok;
}
static FILE* hostEvents=nullptr;
static bool injectLogException=false;
static std::string crashContextLog;
// Watchdog-mode stand-in clock, split the way the launcher's is: the UI-loop
// stand-in advances nowTick (the QPC read); the GUEST stamps lastHeartbeat —
// logline() does it, the way the guest's hooked Present stamps
// guest_overlay::lastPresentTick. A hung guest stops logging, so its
// heartbeat stops and the gap ages into the silence verdict; the loop
// itself never keeps a dead guest's heartbeat alive.
static std::atomic<uint64_t> nowTick{1},lastHeartbeat{0};
static std::atomic<bool> watchdogStamp{false};
static void handledLogException() {
    __try {RaiseException(0x40010006,0,0,nullptr);}
    __except(EXCEPTION_EXECUTE_HANDLER) {}
}
static void logline(const char* s){
    if(strstr(s,"CRASHCTX "))crashContextLog+=s,crashContextLog+='\n';
    if(injectLogException)handledLogException();puts(s);fflush(stdout);
    if(watchdogStamp.load(std::memory_order_acquire))lastHeartbeat.store(nowTick.load(std::memory_order_acquire),std::memory_order_release);
    if(hostEvents){fprintf(hostEvents,"%s\n",s);fflush(hostEvents);}
    if(checkStartupLock&&!strcmp(s,"PRUN EVENT DllMain PROCESS_ATTACH play-dependency.dll"))observeLoaderLock();
    if(attachReached&&!strcmp(s,"PRUN EVENT DllMain rejected PROCESS_ATTACH: play-reject.dll")) {
        attachingModule=(HMODULE)play_runtime::named(L"play-reject.dll")->image.base;
        SetEvent(attachReached);attachWaitOK=WaitForSingleObject(attachRelease,10000)==WAIT_OBJECT_0;
    }
}
// Mode "lobbies": the fake CM's lobby. Ids are fixture values, never an account, and
// nothing below is logged: the runner prints counts only.
static const uint64_t lobbyOwnerId=0x110000100000001ull,lobbyPeerId=0x110000100000003ull,lobbyCreatedId=0x1100001000777ull;
// CMsgClientMMSLobbyData: the GetLobbyData answer and the pushed update.
static std::string lobbyDataBody(uint64_t lobby,const std::map<std::string,std::string>& kv) {
    std::string owner,peer,out;
    pb_fixed64(owner,1,lobbyOwnerId);pb_s(owner,2,"Fixture Owner");pb_s(owner,3,steam_lobbies::kv_encode({{"role","host"}}));
    pb_fixed64(peer,1,lobbyPeerId);pb_s(peer,2,"Fixture Peer");
    pb_u(out,1,3405340);pb_fixed64(out,2,lobby);pb_u(out,4,4);pb_u(out,5,2);
    pb_fixed64(out,7,lobbyOwnerId);pb_s(out,8,steam_lobbies::kv_encode(kv));
    pb_s(out,9,owner);pb_s(out,9,peer);
    return out;
}
static std::string lobbyChatBody(uint64_t lobby,uint64_t sender,const std::string& text) {
    std::string out;
    pb_u(out,1,3405340);pb_fixed64(out,2,lobby);pb_fixed64(out,3,sender);pb_s(out,4,text);
    return out;
}
// An environment value of any length, without a fixed stack buffer; empty when unset.
static std::wstring runner_env(const wchar_t* name) {
    const DWORD needed=GetEnvironmentVariableW(name,nullptr,0);
    if(!needed)return {};
    std::wstring value(needed,L'\0');
    const DWORD got=GetEnvironmentVariableW(name,&value[0],needed);
    if(!got||got>=needed)return {};
    value.resize(got);
    return value;
}
// The x86 bridge of a managed game, as launch.h wires it: Mesa maps through Play's loader from this runner's own
// directory (the donor gate already ran in game mode), and the guest stops when the managed process finishes.
static bool managedX86MesaMap() {
    static const bool ok=[]{
        wchar_t self[2048];DWORD n=GetModuleFileNameW(nullptr,self,2048);
        if(!n||n>=2048)return false;
        std::wstring dir(self,n);const size_t slash=dir.find_last_of(L"\\/");
        if(slash==std::wstring::npos)return false;
        dir.resize(slash);
        return play_runtime::map_opengl_runtime(dir,logline)!=nullptr;
    }();
    return ok;
}
static bool managedHostExiting() {
    auto s=play_runtime::state;
    return s&&s->finished.load(std::memory_order_acquire);
}
int WINAPI WinMain(HINSTANCE,HINSTANCE,LPSTR args,int){
    wchar_t path[32768];GetModuleFileNameW(nullptr,path,32768);std::wstring root=path;root.resize(root.find_last_of(L"\\/"));
    g_dir=root;
    if(std::string(args)!="game32") regb::init(root,logline); // guest registry: <runner dir>\registry.sqlite
    // game32 goes through play_runner_pe32, which seeds right after its own regb::init.
    if(std::string(args)!="game32"){const std::wstring installRoot=runner_env(L"PRUN_GAME_ROOT");
     if(!installRoot.empty())steam_install_vdf::seed_from_game_root(installRoot,logline);}
    if(std::string(args)=="game32") {
        wchar_t gameRoot[32768];DWORD n=GetEnvironmentVariableW(L"PRUN_GAME_ROOT",gameRoot,32768);
        if(!n||n>=32768)return 2;
        std::wstring install(gameRoot,n),exe=L"play-x86-fixture.exe";
        wchar_t value[260];DWORD e=GetEnvironmentVariableW(L"PRUN_GAME_EXE",value,260);
        if(e&&e<260)exe.assign(value,e);
        unsigned long exitCode=0;
        if(play_runner_pe32(root.c_str(),install.c_str(),exe.c_str(),&exitCode)!=0) {logline("GAME32 PLAY-LOADER FAIL: launcher PE32 route did not finish");return 1;}
        const std::string message="GAME32 PLAY-LOADER COMPLETE: launcher PE32 route returned exit code "+std::to_string(exitCode);
        logline(message.c_str());return 0;
    }
    if(std::string(args)=="mono"||std::string(args)=="fna") {
        const bool fna=std::string(args)=="fna";
        if(!donor_pe::probe(logline)) {
            logline("DWPE FAIL donor behavior gate; no Mono code executed");return 3;
        }
        mlp::donor_resolve=donor_pe::exported;
        if(fna) {
            if(!host_surface::create()) {logline("FNA HOST SURFACE FAIL native Wine window unavailable");return 3;}
            play_graphics::configure(&host_surface::token,host_surface::present,logline);
            logline("HOST SURFACE native Wine window stands in for the CoreWindow (off-device only)");
        }
        const auto assembly=root+(fna?L"\\managed\\FnaSmoke.exe":L"\\managed\\Hello.exe");
        const auto runtime=root+L"\\runtime\\mono";
        const auto module=play_runtime::map_managed_runtime(root,runtime+L"\\mono-2.0-sgen.dll",assembly,L"",L"",logline);
        if(!module){logline("MONO PLAY-LOADER FAIL: Mono image mapping failed");return 1;}
        auto result=mono_host::run(play_runtime::narrow(runtime),play_runtime::narrow(assembly),{}, {},
            [module](const char* name){return (void*)play_runtime::managed_export(module,name);},
            [](const char* library,const char* symbol){return play_runtime::managed_pinvoke(library,symbol);});
        const int expected=fna?42:23;
        if(!result.loaded||!result.executed||result.exit_code!=expected) {
            logline(((fna?"FNA":"MONO")+std::string(" PLAY-LOADER FAIL: loaded=")+std::to_string(result.loaded)+" executed="+
                std::to_string(result.executed)+" exit="+std::to_string(result.exit_code)+" error="+result.error).c_str());
            return 1;
        }
        if(fna) { logline("FNA PLAY-LOADER PASS: FNA3D cleared/presented 3 frames and returned exit code 42");return 0; }
        logline("MONO PLAY-LOADER PASS: embedded AnyCPU hello returned exit code 23");return 0;
    }
    bool game=std::string(args)=="game";
    injectLogException=std::string(args)=="observer-log";
    checkStartupLock=std::string(args)=="startup-lock";
    const std::wstring packageRoot=root; // the runner's own directory, before the game root replaces it
    if(game) {
        hostEvents=_wfopen((root+L"\\host-game-events.log").c_str(),L"wb");
        if(!hostEvents)return 2;
        wchar_t gameRoot[32768];DWORD n=GetEnvironmentVariableW(L"PRUN_GAME_ROOT",gameRoot,32768);
        if(!n||n>=32768)return 2;
        root.assign(gameRoot,n);
        logline("OFF-DEVICE Wine diagnostic only; no console or Steam client success claim");
        // Same donor gate and routing as the launcher (launch.h): source-built
        // Wine donors serve hid/setupapi/version/shcore/avrt imports.
        if(!donor_pe::probe(logline)) {logline("DWPE FAIL donor behavior gate; no game code executed");return 3;}
        mlp::donor_resolve=donor_pe::exported;
        play_runtime::set_donor_bridge([](const wchar_t* name){return donor_pe::module(name);},
                                       [](HMODULE h,const char* name,WORD ordinal){return donor_pe::from_handle(h,name,ordinal);});
        if(!host_surface::create()) {logline("HOST SURFACE FAIL native Wine window unavailable");return 3;}
        play_graphics::configure(&host_surface::token,host_surface::present,logline);
        host_surface::schedulePad(logline);
        logline("HOST SURFACE native Wine window stands in for the CoreWindow (off-device only)");
    }
    if(std::string(args)=="pad-end") {
        if(!host_surface::create()) {logline("HOST SURFACE FAIL native Wine window unavailable");return 3;}
        host_surface::schedulePad(logline);
        host_surface::wait(nullptr,1000);
        bool pressed=!host_surface::presses.empty()&&host_surface::presses.front().pressed;
        printf("PLAY-PAD-END press=%d\n",pressed);fflush(stdout);
        ExitProcess(pressed?0:1);
    }
    // The D3D10, D3D12 and D3D9 fixtures create a swap chain on a guest HWND,
    // which the launcher always maps to its CoreWindow. Give them the same
    // stand-in.
    if(std::string(args)=="d3d10-diag"||std::string(args)=="d3d12-diag"||
       std::string(args).rfind("d3d9-",0)==0||std::string(args)=="vulkan-dzn"||
       std::string(args)=="vulkan-draw"||std::string(args)=="opengl") {
        if(!host_surface::create()) {logline("HOST SURFACE FAIL native Wine window unavailable");return 3;}
        play_graphics::configure(&host_surface::token,host_surface::present,logline);
        logline("HOST SURFACE native Wine window stands in for the CoreWindow (off-device only)");
    }
    // The D3D10 fixtures exercise the shim's by-name d3dcompiler_47 load,
    // which Play serves from the probed donor set exactly as the launcher does
    // (launch.h): probe before anything maps, and serve the gate-published
    // image so the behavior gate stays authoritative.
    if(std::string(args)=="d3d10-diag"||std::string(args)=="d3d10-triangle"||std::string(args)=="d3d10-compile") {
        if(!donor_pe::probe(logline)) {logline("DWPE FAIL donor behavior gate; no game code executed");return 3;}
        mlp::donor_resolve=donor_pe::exported;
        play_runtime::set_donor_bridge([](const wchar_t* name){return donor_pe::module(name);},
                                       [](HMODULE h,const char* name,WORD ordinal){return donor_pe::from_handle(h,name,ordinal);});
    }
    // The Khronos loader statically imports setupapi.dll's cfgmgr32 family, and
    // Mesa's opengl32.dll/libgallium_wgl.dll statically import version.dll,
    // which Play serves from the Wine donors (wine-pe). A launch probes the
    // donors before it maps anything, so these fixtures must too; without the
    // gate the imports are unresolved and the load fails for a reason a real
    // launch never hits.
    if(std::string(args)=="vulkan"||std::string(args)=="vulkan-dzn"||
       std::string(args)=="vulkan-draw"||std::string(args)=="opengl") {
        if(!donor_pe::probe(logline)) {logline("DWPE FAIL donor behavior gate; no game code executed");return 3;}
        mlp::donor_resolve=donor_pe::exported;
    }
    // Wine's C++ runtime beside the runner, as layout\runtime beside the launcher.
    {wchar_t self[32768];DWORD n=GetModuleFileNameW(nullptr,self,32768);std::wstring dir(self,n);
     dir.resize(dir.find_last_of(L"\\/"));
     wchar_t override_[32768];DWORD o=GetEnvironmentVariableW(L"PRUN_RUNTIME_DIR",override_,32768);
     play_runtime::set_runtime_directory(o&&o<32768?std::wstring(override_,o):dir+L"\\runtime");}
    // Optional emulated Steam client (owned game): served for steamclient64.dll,
    // with the ActiveProcess registry environment in the guest registry.
    {wchar_t client[1024];DWORD n=GetEnvironmentVariableW(L"PRUN_STEAM_CLIENT",client,1024);
     if(n&&n<1024){std::wstring path(client,n),signedPath;
      wchar_t valve[1024];DWORD v=GetEnvironmentVariableW(L"PRUN_STEAM_CLIENT_SIGNED",valve,1024);
      if(v&&v<1024)signedPath.assign(valve,v);
      play_runtime::set_steam_client(path,signedPath);
      if(!play_runtime::seed_steam_client_registry(signedPath.empty()?path:signedPath,1)){logline("PRUN FAIL steam client registry");return 4;}
      // The owner's genuine app ownership ticket, as the launcher obtains it.
      wchar_t ticket[1024];DWORD t=GetEnvironmentVariableW(L"PRUN_STEAM_APP_TICKET",ticket,1024);
      if(t&&t<1024){std::string bytes;if(FILE* f=_wfopen(std::wstring(ticket,t).c_str(),L"rb")){char b[4096];size_t k=fread(b,1,sizeof b,f);bytes.assign(b,k);fclose(f);}
       play_runtime::set_app_ticket(bytes);}
      logline("PRUN steam client staged (off-device fixture account)");}}
    // Optional Steam API provider (owned game): mapped in place of steam_api64.dll.
    {wchar_t provider[1024];DWORD n=GetEnvironmentVariableW(L"PRUN_STEAM_PROVIDER",provider,1024);
     if(n&&n<1024)play_runtime::set_steam_provider(std::wstring(provider,n));
     // The game's own steam_api64.dll names the interface versions it wants: beside its exe first, then the game root (issue #532).
     const std::wstring gameRoot=runner_env(L"PRUN_GAME_ROOT"),gameExe=runner_env(L"PRUN_GAME_EXE");
     if(n&&n<1024&&!gameRoot.empty()) {
         const std::filesystem::path gameFolder(gameRoot);
         const std::filesystem::path exeDir=gameExe.empty()?gameFolder:(gameFolder/gameExe).parent_path();
         steam_interfaces_txt::write_from_folders_if_missing({exeDir,gameFolder},L"steam_api64.dll",
             steam_interfaces_txt::settings_beside(std::filesystem::path(std::wstring(provider,n))));
     }}
    // Leaderboard bridge (steam_leaderboards.h): the same seed policy the
    // launcher runs, driven by a fake Steam backend instead of the CM session.
    // The guest's Find is observed at the provider's export, the rows are
    // written into the provider's leaderboard file, and the provider's own Find
    // still answers the guest.
    if(std::string(args)=="leaderboards") {
        wchar_t saves[1024];DWORD n=GetEnvironmentVariableW(L"PRUN_LB_SAVES",saves,1024);
        if(!n||n>=1024){logline("PRUN FAIL PRUN_LB_SAVES");return 4;}
        static steam_leaderboards::Bridge bridge;
        static steam_leaderboards::Io io;
        // The board Steam holds, so a SetScore changes what the next GetLBEntries
        // returns: that is what makes the refresh observable.
        static std::mutex rowsMutex;
        static std::vector<steam_leaderboards::Entry> boardRows={
            {0x110000100000003ull,1,1500,{}},{0x110000100000002ull,2,900,{}},{0x110000100000004ull,3,400,{}}};
        io.call=[](uint32_t emsg,uint32_t routing,const std::string& body,std::string& out){
            // The fake backend: the two boards Steam has, three players each,
            // answering the CMsgClientLBS* shapes.
            auto f=pb_parse(body);
            auto name=pb_get(f,5)?pb_get(f,5)->s:std::string();
            if(emsg==steam_leaderboards::ClientLBSFindOrCreateLB) {
                if(name!="v2_kills")return false;
                pb_u(out,1,1);pb_u(out,2,7);pb_u(out,3,3);pb_u(out,4,2);pb_u(out,5,1);pb_s(out,6,name);
                return true;
            }
            if(emsg==steam_leaderboards::ClientLBSGetLBEntries) {
                std::lock_guard<std::mutex> lock(rowsMutex);
                pb_u(out,1,1);pb_u(out,2,uint64_t(boardRows.size()));
                // Descending board: Steam returns rows in rank order, and the
                // provider's cache file keeps that order.
                int32_t rank=0;
                for(auto& r:boardRows) {
                    std::string e;pb_fixed64(e,1,r.steamid);pb_u(e,2,uint64_t(++rank));
                    pb_u(e,3,uint64_t(int64_t(r.score)));pb_s(out,3,e);
                }
                return true;
            }
            if(emsg==steam_leaderboards::ClientLBSSetScore) {
                int32_t score=int32_t(pb_get(f,3)->u);
                {
                    std::lock_guard<std::mutex> lock(rowsMutex);
                    bool found=false;
                    for(auto& r:boardRows)if(r.steamid==0x110000100000001ull){r.score=score;found=true;}
                    if(!found)boardRows.push_back({0x110000100000001ull,0,score,{}});
                    std::sort(boardRows.begin(),boardRows.end(),
                              [](const steam_leaderboards::Entry& a,const steam_leaderboards::Entry& b){return a.score>b.score;});
                }
                pb_u(out,1,1);pb_u(out,2,uint64_t(boardRows.size()));pb_u(out,3,1);pb_u(out,4,0);pb_u(out,5,1);
                return true;
            }
            (void)routing;return false;
        };
        // Same prefix the launcher puts on these lines (launch.h), so the greps
        // in play-runtime.sh assert the text a console log will carry.
        io.log=[](const std::string& line){logline(("STEAM "+line).c_str());};
        uint32_t appid=3405340;
        {wchar_t a[32];DWORD n=GetEnvironmentVariableW(L"PRUN_LB_APPID",a,32);if(n&&n<32)appid=uint32_t(_wtoi(a));}
        std::wstring savesRoot(saves,n);
        // Persona names (steam_persona.h): the same policy the launcher runs.
        // The fake backend answers CMsgClientRequestFriendData with the
        // CMsgClientPersonaState push Steam sends, on a reader thread, so the
        // game's thread waits for the names exactly as it does on the console.
        // Names are synthetic; no real account appears in this fixture.
        static steam_persona::Bridge persona;
        static steam_persona::Io personaIo;
        personaIo.send=[&](uint32_t emsg,const std::string& body){
            if(emsg!=steam_persona::ClientRequestFriendData)return false;
            std::vector<uint64_t> ids;
            for(auto& f:pb_parse(body))if(f.f==2)ids.push_back(f.u);
            std::thread([ids]{
                std::string push;
                for(auto id:ids) {
                    const char* name=id==0x110000100000003ull?"Player Three":
                                     id==0x110000100000002ull?"Player Two":
                                     id==0x110000100000004ull?"Player Four":
                                     id==0x110000100000001ull?"Fixture Owner":nullptr;
                    if(!name)continue;
                    std::string f;pb_fixed64(f,1,id);pb_u(f,2,1);pb_s(f,15,name);pb_s(push,2,f);
                }
                if(!push.empty())persona.on_state(push);
            }).detach();
            return true;
        };
        personaIo.log=[](const std::string& line){logline(("STEAM "+line).c_str());};
        persona.self=0x110000100000001ull;
        // The account's own name, as the launcher's presence self-check asks for
        // it, so GetPersonaName is not the provider's staged placeholder.
        persona.ensure(personaIo,{0x110000100000001ull},2000);
        play_runtime::set_persona_tap({
            [](uint64_t id){return persona.name(id);},
            []{return persona.self_name();},
            [](uint64_t id){persona.want({id});}});
        logline("PRUN persona bridge staged (off-device fixture backend)");
        play_runtime::set_leaderboard_tap({
            [savesRoot,appid](const std::string& name,int sort,int display,bool create){
                bool ok=bridge.seed(io,appid,std::filesystem::path(savesRoot),name,sort,display,create);
                // The rows name players; ask for their names before the game
                // draws them, as the launcher's seed does.
                if(auto rows=bridge.entries(name)) {
                    std::vector<uint64_t> ids;
                    for(auto& e:*rows)ids.push_back(e.steamid);
                    persona.ensure(personaIo,ids,2000);
                }
                return ok;},
            [appid](const std::string& name,int32_t score,const int32_t* details,int count,int method){
                bridge.upload(io,appid,name,score,details,count,method);},
            [](const std::string& name){
                auto rows=bridge.entries(name);
                if(!rows)return std::optional<std::vector<play_runtime::LeaderboardTap::Row>>{};
                std::vector<play_runtime::LeaderboardTap::Row> out;
                for(auto& e:*rows)out.push_back({e.steamid,e.rank,e.score,e.details});
                return std::optional<std::vector<play_runtime::LeaderboardTap::Row>>(std::move(out));}});
        logline("PRUN leaderboard bridge staged (off-device fixture backend)");
    }
    // Lobby callback splice (steam_matchmaking.h): the same policy the launcher
    // runs, driven by a fake CM that answers the CMsgClientMMS* shapes. The
    // guest's CreateLobby/RequestLobbyList/JoinLobby are answered with launcher
    // handles once it has called ManualDispatch_Init, and the provider's own
    // queued callbacks still reach it. Lobby ids are fixture values.
    if(std::string(args)=="lobbies") {
        steam_matchmaking::Config config;
        config.bridge=std::make_shared<steam_lobbies::Bridge>();
        config.appid=3405340;
        config.persona="Fixture Owner";
        config.self_id=lobbyOwnerId;
        config.io.call=[](uint32_t emsg,uint32_t routing,const std::string& body,std::string& out){
            // Steam answers no MMS request that does not carry the app id.
            if(routing!=3405340)return false;
            if(emsg==steam_lobbies::CreateLobby) {
                ++lobbyCreates;
                pb_u(out,1,3405340);pb_fixed64(out,2,lobbyCreatedId);pb_u(out,3,1);
                return true;
            }
            if(emsg==steam_lobbies::GetLobbyData) {
                // The settled lobby: real Valve-wrapped KeyValues, an owner with member
                // data, and a peer, which the guest reads back through the phase-2 exports.
                out=lobbyDataBody(lobbyCreatedId,{{"mode","coop"},{"map","alpha"}});
                return true;
            }
            if(emsg==steam_lobbies::SetLobbyData) {
                ++lobbySetData;
                uint64_t lobby=0,member=0;std::string blob;
                for(auto& f:pb_parse(body)){if(f.f==2)lobby=f.u;else if(f.f==3)member=f.u;else if(f.f==7)blob=f.s;}
                pb_u(out,1,3405340);pb_u(out,3,1);
                // The CM settles the first lobby-data write by adding a key of its own and
                // pushing the lobby back (the game's LobbyDataUpdate_t). Once only: the
                // later writes already carry that key.
                auto kv=steam_lobbies::kv_decode(blob);
                if(!member&&!kv.count("echo")) {
                    kv["echo"]="1";
                    play_runtime::matchmaking_push(steam_lobbies::LobbyData,lobbyDataBody(lobby,kv));
                }
                return true;
            }
            if(emsg==steam_lobbies::SendLobbyChatMsg) {
                ++lobbyChats;
                uint64_t lobby=0;std::string text;
                for(auto& f:pb_parse(body)){if(f.f==2)lobby=f.u;else if(f.f==4)text=f.s;}
                play_runtime::matchmaking_push(steam_lobbies::LobbyChatMsg,lobbyChatBody(lobby,lobbyOwnerId,text));
                return true;
            }
            if(emsg==steam_lobbies::SetLobbyGameServer) {
                ++lobbyServers;
                // The pushed LobbyGameServerSet has the request's own fields.
                play_runtime::matchmaking_push(steam_lobbies::LobbyGameServerSet,body);
                return true;
            }
            if(emsg==steam_lobbies::InviteToLobby) {
                // Counted only when it names this app, the lobby the guest is in and its peer.
                uint64_t app=0,lobby=0,invitee=0;
                for(auto& f:pb_parse(body)){if(f.f==1)app=f.u;else if(f.f==2)lobby=f.u;else if(f.f==3)invitee=f.u;}
                if(app==3405340&&lobby==lobbyCreatedId&&invitee==lobbyPeerId)++lobbyInvites;
                return true;
            }
            if(emsg==steam_lobbies::GetLobbyList) {
                ++lobbyLists;
                for(auto& f:pb_parse(body))if(f.f==6)++lobbyFilters;
                pb_u(out,1,3405340);pb_u(out,3,1);
                for(uint64_t id:{0x1100001000010ull,0x1100001000020ull}){std::string row;pb_fixed64(row,1,id);pb_s(out,4,row);}
                return true;
            }
            if(emsg==steam_lobbies::JoinLobby) {
                ++lobbyJoins;
                uint64_t id=0;for(auto& f:pb_parse(body))if(f.f==2)id=f.u;
                pb_u(out,1,3405340);pb_fixed64(out,2,id);pb_u(out,3,1);pb_u(out,4,4);pb_u(out,5,2);
                pb_fixed64(out,7,0x110000100000002ull);
                {
                    // The lobby's KeyValues and its two members, for the joined view.
                    std::string host,self;
                    pb_fixed64(host,1,0x110000100000002ull);pb_s(host,2,"Fixture Host");
                    pb_fixed64(self,1,lobbyOwnerId);pb_s(self,2,"Fixture Owner");
                    pb_s(out,8,steam_lobbies::kv_encode({{"mode","join"}}));
                    pb_s(out,9,host);pb_s(out,9,self);
                }
                return true;
            }
            if(emsg==steam_lobbies::LeaveLobby) {
                ++lobbyLeaves;
                pb_u(out,1,3405340);pb_u(out,3,1);
                return true;
            }
            return false;
        };
        config.io.log=[](const std::string& line){logline(("STEAM "+line).c_str());};
        // Off the game's thread, as the launcher's CM session answers.
        config.executor=[](std::function<void()> task){std::thread(std::move(task)).detach();};
        play_runtime::set_matchmaking_tap({std::make_shared<steam_matchmaking::Service>(std::move(config))});
        logline("PRUN matchmaking tap staged (off-device fixture backend)");
    }
    // Game mode runs Megabonk unless PRUN_GAME_EXE names another owned game.
    // Engine options come from the game's files, as in the launcher.
    std::wstring gameExe=L"Megabonk.exe", gameCwd;
    {wchar_t value[260];DWORD n=GetEnvironmentVariableW(L"PRUN_GAME_EXE",value,260);if(n&&n<260)gameExe.assign(value,n);}
    {wchar_t value[32768];DWORD n=GetEnvironmentVariableW(L"PRUN_GAME_CWD",value,32768);if(n&&n<32768)gameCwd.assign(value,n);}
    // Managed games take the Mono-x64 route (launch.h lp_run_managed). Game mode's
    // registry, Steam seed, donor gate, donor bridge and host surface above already ran.
    if(game&&mono_host::managed_pe_file(play_runtime::narrow(root+L"\\"+gameExe))) {
        fna_driver::Scope fnaDriver;
        char line[512];
        wchar_t seconds[16]{};GetEnvironmentVariableW(L"PRUN_GAME_SECONDS",seconds,16);
        const int seconds_v=_wtoi(seconds);
        const DWORD limit=seconds_v>0?DWORD(seconds_v):10;
        const std::wstring gameArgs=play_runtime::wide(launch_target::arguments(nullptr,GetFileAttributesW((root+L"\\UnityPlayer.dll").c_str())!=INVALID_FILE_ATTRIBUTES).c_str());
        std::vector<std::string> managedArgs;
        for(const auto& token:play_runtime::command_line_tokens(gameArgs))managedArgs.push_back(play_runtime::narrow(token));
        snprintf(line,sizeof line,"PRUN CLR engine=Mono-x64 exe=%s fna3d=%s",play_runtime::narrow(gameExe).c_str(),fna_driver::current().c_str());logline(line);
        const std::wstring monoPath=packageRoot+L"\\runtime\\mono\\mono-2.0-sgen.dll";
        auto mono=play_runtime::map_managed_runtime(packageRoot,monoPath,root+L"\\"+gameExe,gameArgs,gameCwd,logline);
        if(!mono){logline("MONO PLAY-LOADER FAIL: Mono image mapping failed");ExitProcess(1);}
        // A managed game may P/Invoke 32-bit DLLs shipped beside it, as in launch.h lp_run_managed: the x86 session
        // starts on the first such import. PRUN_STEAM_PROVIDER_DIR stages the x86 Steam provider for it.
        x86_host::clear_steam_staging();
        const std::wstring x86Exe=root+L"\\"+gameExe,x86Provider=runner_env(L"PRUN_STEAM_PROVIDER_DIR");
        const bool x86Steam=!x86Provider.empty()&&x86_host::stage_provider_modules(x86Provider,false,22202u,uint32_t(_wtoi(runner_env(L"PRUN_GAME_APPID").c_str())));
        if(x86Steam) {
            // The game's own steam_api.dll names the interface versions it wants: beside its exe first, then the game root.
            steam_interfaces_txt::write_from_folders_if_missing({std::filesystem::path(x86Exe).parent_path(),std::filesystem::path(root)},L"steam_api.dll",
                steam_interfaces_txt::settings_beside(std::filesystem::path(x86Provider)/L"steam_api.dll"));
            logline("PRUN CLR off-device x86 Steam provider staged (fixture account)");
        }
        x86_host::ManagedBridgeConfig bridgeConfig;
        bridgeConfig.exe_path=x86Exe;
        bridgeConfig.exe_dir=x86Exe.substr(0,x86Exe.find_last_of(L"\\/"));
        bridgeConfig.package_dir=packageRoot;
        bridgeConfig.provider_dir=x86Provider;
        bridgeConfig.steam_provider=x86Steam;
        bridgeConfig.bindings=x86_host::Bindings{
            {regb::RegOpenKeyExA, regb::RegCreateKeyExA, regb::RegQueryValueExA, regb::RegSetValueExA,
             regb::RegDeleteValueA, regb::RegDeleteKeyA, regb::RegEnumKeyExA, regb::RegEnumValueA},
            {regb::RegOpenKeyExW, regb::RegCreateKeyExW, regb::RegQueryValueExW, regb::RegSetValueExW,
             regb::RegDeleteValueW, regb::RegDeleteKeyW, regb::RegEnumKeyExW, regb::RegEnumValueW},
            regb::RegCloseKey, play_runtime::createDevice, play_runtime::createDeviceAndSwapChain,
            play_graphics::factory, LoadPackagedLibrary, managedX86MesaMap, play_runtime::openglExport,
            regb::begin_batch, regb::end_batch, managedHostExiting,
        };
        bridgeConfig.log=logline;
        bridgeConfig.tee=[](const std::string& text){
            std::string row=text;
            while(!row.empty()&&(row.back()=='\n'||row.back()=='\r'))row.pop_back();
            if(!row.empty())logline(("PE32 OUT "+row).c_str());
        };
        auto toU16=[](const std::wstring& s){return std::u16string(s.begin(),s.end());};
        x86_file_guard::Policy x86FileGuard({toU16(packageRoot)},{toU16(root),toU16(x86Provider)},
            toU16(gameCwd.empty()?bridgeConfig.exe_dir:gameCwd),[](const std::string& message){logline(message.c_str());});
        bridgeConfig.file_guard=[&x86FileGuard,toU16](const char* operation,const std::u16string& guestPath){
            wchar_t current[32768]{};DWORD n=GetCurrentDirectoryW(32768,current);
            if(!n||n>=32768)return false;
            return x86FileGuard.allow(operation,guestPath,toU16(std::wstring(current,n)));
        };
        x86_host::ManagedPInvokeBridge bridge(bridgeConfig); // after the policy it borrows
        struct ManagedWatch {std::mutex mutex;std::condition_variable cv;bool done=false;std::atomic<bool> started{false};};
        mono_host::Result result;
        {
            // The watch is shared, so the timer never reads WinMain's stack after ExitThread abandons it.
            auto watch=std::make_shared<ManagedWatch>();
            std::thread timer([watch,limit]{
                const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(limit);
                const auto exited=[]{
                    auto r=play_runtime::state;
                    if(!r||!r->finished.load())return;
                    logline(("PRUN CLR guest exited via ExitProcess code="+std::to_string(r->code)).c_str());
                    ExitProcess(r->success&&r->code==0?0:1);
                };
                std::unique_lock<std::mutex> lock(watch->mutex);
                for(;;) {
                    if(watch->cv.wait_for(lock,std::chrono::milliseconds(50),[&]{return watch->done;}))return;
                    const bool expired=std::chrono::steady_clock::now()>=deadline;
                    exited();
                    if(expired)break;
                }
                if(watch->started.load()) {logline("PLAY-TEST-ALIVE managed guest still running at PRUN_GAME_SECONDS; not a completion");ExitProcess(124);}
                logline("MONO PLAY-LOADER FAIL: managed startup timed out at PRUN_GAME_SECONDS");ExitProcess(1);
            });
            struct TimerJoin {
                std::shared_ptr<ManagedWatch> watch;
                std::thread& thread;
                ~TimerJoin() {
                    {std::lock_guard<std::mutex> lock(watch->mutex);watch->done=true;}
                    watch->cv.notify_all();
                    if(thread.joinable())thread.join();
                }
            } timerJoin{watch,timer};
            result=mono_host::run(play_runtime::narrow(packageRoot+L"\\runtime\\mono"),play_runtime::narrow(root+L"\\"+gameExe),managedArgs,
                [watch]{watch->started.store(true);},
                [mono](const char* name){return (void*)play_runtime::managed_export(mono,name);},
                [&bridge](const char* library,const char* symbol)->void* {
                    if(void* routed=play_runtime::managed_pinvoke(library,symbol))return routed;
                    return bridge.resolve(library,symbol);
                },
                [&bridge](void* assembly,const std::function<void*(const char*)>& symbol){bridge.on_assembly_loaded(assembly,symbol);},
                [&bridge]{bridge.shutdown();x86_host::clear_steam_staging();});
        }
        bridge.shutdown(); // on_cleanup does not run when Mono never initialised
        x86_host::clear_steam_staging();
        snprintf(line,sizeof line,"PRUN CLR loaded=%d executed=%d exit=%d",result.loaded?1:0,result.executed?1:0,result.exit_code);logline(line);
        if(!result.error.empty())logline(("MONO PLAY-LOADER FAIL: "+result.error).c_str());
        ExitProcess(result.loaded&&result.executed&&result.exit_code==0?0:1);
    }
    const bool crashContextOptIn=std::string(args)=="crashctx-on";
    if(!play_runtime::start(root,game?gameExe.c_str():std::string(args)=="missing"?L"play-missing.exe":std::string(args)=="gap"?L"play-gap.exe":std::string(args)=="crt-exit"?L"play-crt-exit.exe":std::string(args)=="crt-abort"?L"play-crt-abort.exe":std::string(args)=="failed-dependency"?L"play-failed-dependency.exe":std::string(args)=="static-steam"?L"play-steam.exe":std::string(args)=="loader-reentrant"?L"play-init-order.exe":std::string(args)=="slot0"?L"play-slot0.exe":std::string(args)=="d3d11-diag"?L"play-d3d11.exe":std::string(args)=="d3d12-diag"?L"play-d3d12.exe":std::string(args)=="d3d10-diag"?L"play-d3d10.exe":std::string(args)=="d3d10-triangle"?L"play-d3d10-triangle.exe":std::string(args)=="d3d10-compile"?L"play-d3d10-compile.exe":std::string(args)=="d3d9-diag"?L"play-d3d9.exe":std::string(args)=="d3d9-triangle"?L"play-d3d9-triangle.exe":std::string(args)=="d3d9-triangle-variants"?L"play-d3d9-triangle-variants.exe":std::string(args)=="d3d9-textured"?L"play-d3d9-textured.exe":std::string(args)=="fault-in-dll"?L"play-fault-guest.exe":std::string(args)=="discord-sdk"?L"play-discord.exe":std::string(args)=="leaderboards"?L"play-leaderboard.exe":std::string(args)=="lobbies"?L"play-lobby.exe":std::string(args)=="vulkan"?L"play-vulkan.exe":std::string(args)=="vulkan-dzn"?L"play-vulkan-dzn.exe":std::string(args)=="vulkan-draw"?L"play-vulkan-draw.exe":std::string(args)=="opengl"?L"play-opengl.exe":L"play-guest.exe",game?play_runtime::wide(launch_target::arguments(nullptr,GetFileAttributesW((root+L"\\UnityPlayer.dll").c_str())!=INVALID_FILE_ATTRIBUTES).c_str()):play_runtime::wide(args),logline,game?gameCwd:std::wstring(),crashContextOptIn))return 1;
    auto r=play_runtime::state;
    // Inject an already reached graphics milestone, then exercise a terminal
    // guest stop (fatal dialog). Progress must never mask that failure.
    if(std::string(args)=="dialog-milestone")r->milestone=1;
    if(game) {
        wchar_t seconds[16];DWORD n=GetEnvironmentVariableW(L"PRUN_GAME_SECONDS",seconds,16);
        DWORD limit=n&&n<16?DWORD(_wtoi(seconds)):10;
        if(r->worker&&!r->finished.load())host_surface::wait(r->worker,limit*1000);
        // PRUN_STACKS=1: the guest main thread's stack at the time limit, as the
        // launcher's cmd.txt "stacks" reports it (off-device diagnosis).
        if(GetEnvironmentVariableW(L"PRUN_STACKS",nullptr,0)) {
            DWORD alive=r->worker?WaitForSingleObject(r->worker,0):WAIT_FAILED;
            logline(("STACK worker state wait="+std::to_string(alive)+" finished="+std::to_string(int(r->finished.load()))).c_str());
        }
        // PRUN_STACKS=all: every other thread in the process too (lock waits).
        auto dump=[](HANDLE thread,const std::string& title,int frames) {
            if(SuspendThread(thread)==DWORD(-1))return;
            CONTEXT ctx{};ctx.ContextFlags=CONTEXT_FULL;
            if(GetThreadContext(thread,&ctx)) {
                logline(("STACK "+title).c_str());
                for(int frame=0;frame<frames&&ctx.Rip;++frame) {
                    logline(("  #"+std::to_string(frame)+" "+play_runtime::describe(ctx.Rip)).c_str());
                    DWORD64 base=0;auto fn=RtlLookupFunctionEntry(ctx.Rip,&base,nullptr);
                    if(fn){void* handler=nullptr;DWORD64 establisher=0;RtlVirtualUnwind(UNW_FLAG_NHANDLER,base,ctx.Rip,fn,&ctx,&handler,&establisher,nullptr);}
                    else{if(!ctx.Rsp)break;ctx.Rip=*(DWORD64*)ctx.Rsp;ctx.Rsp+=8;}
                }
            }
            ResumeThread(thread);
        };
        if(GetEnvironmentVariableW(L"PRUN_STACKS",nullptr,0)&&r->worker&&!r->finished.load()) dump(r->worker,"guest main thread",24);
        wchar_t stacks[8]{};
        if(GetEnvironmentVariableW(L"PRUN_STACKS",stacks,8)&&!wcscmp(stacks,L"all")) {
            // Toolhelp is outside the UWP SDK partition; resolve it from kernel32.
            struct ThreadEntry {DWORD dwSize,cntUsage,th32ThreadID,th32OwnerProcessID;LONG tpBasePri,tpDeltaPri;DWORD dwFlags;};
            using Snapshot=HANDLE(WINAPI*)(DWORD,DWORD);using Walk=BOOL(WINAPI*)(HANDLE,ThreadEntry*);
            HMODULE k32=GetModuleHandleW(L"kernel32.dll");
            auto snapshot=(Snapshot)GetProcAddress(k32,"CreateToolhelp32Snapshot");
            auto first=(Walk)GetProcAddress(k32,"Thread32First"),next=(Walk)GetProcAddress(k32,"Thread32Next");
            HANDLE snap=snapshot?snapshot(0x4/*TH32CS_SNAPTHREAD*/,0):INVALID_HANDLE_VALUE;ThreadEntry te{sizeof te};
            DWORD self=GetCurrentThreadId(),worker=r->worker?GetThreadId(r->worker):0;
            for(BOOL ok=snap!=INVALID_HANDLE_VALUE&&first&&next&&first(snap,&te);ok;ok=next(snap,&te)) {
                if(te.th32OwnerProcessID!=GetCurrentProcessId()||te.th32ThreadID==self||te.th32ThreadID==worker)continue;
                if(HANDLE t=OpenThread(THREAD_SUSPEND_RESUME|THREAD_GET_CONTEXT|THREAD_QUERY_INFORMATION,FALSE,te.th32ThreadID)){dump(t,"thread "+std::to_string(te.th32ThreadID),12);CloseHandle(t);}
            }
            if(snap!=INVALID_HANDLE_VALUE)CloseHandle(snap);
        }
    } else if(r->worker)WaitForSingleObject(r->worker,2000);
    // Watchdog modes: give the guest a moment to reach its entry (the hang
    // fixture blocks there), so the watchdog loop judges a running guest, not
    // the mapping phase. The heartbeat stays on: the guest stamps it on every
    // log line for the whole run, the way the hooked Present stamps the
    // launcher's lastPresentTick — a hung guest simply stops logging.
    if(std::string(args)=="watchdog-crash"||std::string(args)=="watchdog-hang") {
        if(r->worker)WaitForSingleObject(r->worker,1000);
        watchdogStamp.store(true,std::memory_order_release);
    }
    auto last=r->snapshot();char summary[8192];snprintf(summary,sizeof summary,"PLAY-TEST executed=%d finished=%d success=%d code=%lu last=%s",int(r->executed),int(r->finished),r->success,r->code,last.c_str());
    logline(summary);
    std::string mode=args;
    bool ok=r->executed;
    if(game) {
        // Still running cleanly at PRUN_GAME_SECONDS: neither a clean exit nor a failure.
        if(r->executed&&!r->finished&&r->failure().empty()) {
            logline("PLAY-TEST-ALIVE guest still running at PRUN_GAME_SECONDS; not a completion");
            ExitProcess(124);
        }
        ok=ok&&r->finished;
    }
    else if(mode=="observer-log")ok=ok&&r->finished&&r->success&&r->code==42&&r->firstChanceCount.load()>0&&r->firstChanceCode.load()==0x40010006&&r->firstChanceAddress.load()!=0;
    else if(mode=="steam-forward"||mode=="steam-api"||mode=="steam-client")
        ok=ok&&r->finished&&r->success&&r->code==42&&!play_runtime::named(L"steam_api64.dll")&&!play_runtime::named(L"steamclient64.dll");
    else if(mode=="root-steam") {
        auto api=play_runtime::named(L"steam_api64.dll");
        ok=ok&&r->finished&&r->success&&r->code==42&&api&&api->mapped&&api->initialized&&!play_runtime::named(L"steamclient64.dll");
    }
    else if(mode=="root-steam-provider") {
        // The root stand-in rejects attach; only the provider's file succeeds.
        auto api=play_runtime::named(L"steam_api64.dll");
        wchar_t provider[1024];DWORD n=GetEnvironmentVariableW(L"PRUN_STEAM_PROVIDER",provider,1024);
        ok=ok&&r->finished&&r->success&&r->code==42&&api&&api->mapped&&api->initialized&&
            n&&n<1024&&api->path==std::wstring(provider,n)&&!play_runtime::named(L"steamclient64.dll");
    }
    else if(mode=="dialog-milestone")ok=ok&&r->finished&&!r->success&&r->code==42&&
        r->failure()=="Fatal error: Failed to initialize IL2CPP\\nprobe \\\"quoted\\\""&&
        last.find("launch failure reason=Fatal error: Failed to initialize IL2CPP\\nprobe \\\"quoted\\\"")!=std::string::npos&&
        r->milestone==1&&launch_status::observe(r->finished,r->success,r->milestone,true)==launch_status::Outcome::failed;
    else if(mode=="missing")ok=!r->executed&&r->finished&&!r->success&&!r->worker&&mlp::stub_names.empty()&&last.find("mapping failed: play-missing.exe; guest initialization blocked")!=std::string::npos&&last.find("play-missing.dll!DeliberatelyMissingPlayImport")!=std::string::npos;
    else if(mode=="gap")ok=!r->executed&&r->finished&&!r->success&&!r->worker&&mlp::stub_names.empty()&&
        last.find("mapping failed: play-gap.exe; guest initialization blocked")!=std::string::npos&&
        last.find("MLP STUB dbghelp.dll!PlaySuiteGapStub")!=std::string::npos&&
        last.find("GAP: summary exe=play-gap.exe arch=x64")!=std::string::npos&&
        last.find("stub=1 missing=1")!=std::string::npos;
    else if(mode=="failed-dependency")ok=!r->executed&&r->finished&&!r->success&&!r->worker&&
        last.find("mapping failed: play-failed-dependency.exe; guest initialization blocked")!=std::string::npos&&
        last.find("unresolved static import: baselib.dll!dependency_check")!=std::string::npos;
    else if(mode=="static-steam")ok=!r->executed&&r->finished&&!r->success&&!r->worker&&mlp::stub_names.empty()&&last.find("steam_api64.dll!SteamAPI_Init")!=std::string::npos;
    else if(mode=="loader-reentrant")ok=ok&&r->finished&&r->success&&r->code==42;
    else if(mode=="slot0") {
        // The fixture EXE reads gs:[0x58][0] directly; Play must have given it
        // the launcher's slot 0, not a carrier.
        auto exe=play_runtime::named(L"play-slot0.exe");
        ok=ok&&r->finished&&r->success&&r->code==42&&exe&&exe->image.carrier.block==&play_runtime::slot0Block&&
            last.find("TLS slot 0 unavailable")==std::string::npos;
    }
    // The D3D11 fixture exits 42 only when every pass ran and read back as
    // drawn. 43 and the per-feature codes are BLOCKED (never a pass), and 95
    // is BLOCKED wine-host: the Wine-gated passes did not run, so a Wine run
    // must never count as success (the console runs them in full).
    else if(mode=="d3d11-diag")ok=ok&&r->finished&&r->success&&(r->code==42||r->code==43||r->code==95);
    else if(mode=="d3d12-diag")ok=ok&&r->finished&&r->success&&r->code==42;
    // The D3D10 fixture exits 42 only when the shim's device, swap chain and
    // three presents all succeeded through Play's routes. play-runtime.sh also
    // checks that the shim came from the runtime directory.
    else if(mode=="d3d10-diag")ok=ok&&r->finished&&r->success&&r->code==42;
    // The D3D10 drawing fixture exits 42 only when every pass's readback
    // matched (Draw, DrawIndexed, the GS expansion, stream-out, GenerateMips,
    // MSAA resolve); 43 is BLOCKED, never a pass.
    else if(mode=="d3d10-triangle")ok=ok&&r->finished&&r->success&&r->code==42;
    // The compile fixture exits 42 when D3D10CompileShader produced a real
    // vs_4_0 through the shim's by-name donor load and the device drew with it
    // (readback matched); 43 is BLOCKED, 44-50 name the compile step.
    else if(mode=="d3d10-compile")ok=ok&&r->finished&&r->success&&r->code==42;
    // The D3D9 fixture exits 42 only when the shim's factory, device, swap chain,
    // auto depth-stencil surface, clear and three presents all succeeded through
    // Play's routes. play-runtime.sh also checks that the shim came from the
    // runtime directory.
    else if(mode=="d3d9-diag")ok=ok&&r->finished&&r->success&&r->code==42;
    // The D3D9 drawing fixtures exit 42 only when the shim's draw landed where
    // it should in a readback of the render target; play-runtime.sh also checks
    // that the shim and its translator came from the runtime directory.
    else if(mode=="d3d9-triangle"||mode=="d3d9-triangle-variants"||mode=="d3d9-textured")ok=ok&&r->finished&&r->success&&r->code==42;
    else if(mode=="vulkan") {
        // The Khronos loader was mapped from the runtime directory, the guest
        // created an instance and got no devices (the fixture exits 42 only
        // then). play-runtime.sh greps the log for the ICD registry publication.
        auto loader=play_runtime::named(L"vulkan-1.dll");
        ok=ok&&r->finished&&r->success&&r->code==42&&loader&&loader->mapped&&loader->initialized;
    }
    else if(mode=="vulkan-dzn") {
        // dzn is the packaged ICD: the loader and dzn were mapped from the
        // runtime directory, and the guest got a real physical device and a
        // win32 surface. The fixture exits 42 when it also presented frames;
        // 43 means the host's D3D12 refused dzn's device after every earlier
        // stage worked (off-device: Wine's vkd3d DXIL parser), which is a
        // BLOCKED result, never a pass. play-runtime.sh picks PASS or BLOCKED
        // from the fixture's own lines.
        auto loader=play_runtime::named(L"vulkan-1.dll");
        auto dzn=play_runtime::named(L"vulkan_dzn.dll");
        ok=ok&&r->finished&&r->success&&(r->code==42||r->code==43)&&loader&&loader->mapped&&loader->initialized&&
            dzn&&dzn->mapped&&dzn->initialized;
    }
    else if(mode=="vulkan-draw") {
        // The draw fixture runs the same packaged loader + dzn ICD and proves
        // the driver renders: pipeline, draw, compute, push constants, timeline
        // semaphore, synchronization2 and dynamic rendering, with pixel and
        // buffer readbacks. Exit 42 only when everything read back; 43 is
        // BLOCKED (the pipeline ran but the host drew nothing readable), never
        // a pass.
        auto loader=play_runtime::named(L"vulkan-1.dll");
        auto dzn=play_runtime::named(L"vulkan_dzn.dll");
        ok=ok&&r->finished&&r->success&&(r->code==42||r->code==43)&&loader&&loader->mapped&&loader->initialized&&
            dzn&&dzn->mapped&&dzn->initialized;
    }
    else if(mode=="opengl") {
        // opengl32.dll was mapped from the runtime directory (Mesa's WGL
        // driver) and the guest got a pixel format and a context. The fixture
        // exits 42 when it also read its cleared pixel back; 43 means the
        // readback did not match after every earlier stage worked, which is a
        // BLOCKED result, never a pass. play-runtime.sh picks PASS or BLOCKED
        // from the fixture's own lines.
        auto ogl=play_runtime::named(L"opengl32.dll");
        ok=ok&&r->finished&&r->success&&(r->code==42||r->code==43)&&ogl&&ogl->mapped&&ogl->initialized;
    }
    else if(mode=="leaderboards") {
        // The fixture exits 42 only when the provider read real players out of
        // its cache file on the first Find, the unseeded board stayed empty,
        // and the upload reached the board the game found. play-runtime.sh
        // greps the log for the seed line Play must emit.
        auto api=play_runtime::named(L"steam_api64.dll");
        ok=ok&&r->finished&&r->success&&r->code==42&&api&&api->mapped&&api->initialized;
    }
    else if(mode=="lobbies") {
        // The fixture exits 42 only when the provider kept every call made before
        // ManualDispatch_Init, the launcher answered every one after it (with
        // handles the provider never saw) and the provider's own callbacks still
        // arrived once each. LeaveLobby has no result to wait on, so give the
        // executor's thread a moment to reach the CM before counting.
        // Likewise the phase-2 writes (data, chat, game server, invite): each ran on its
        // own executor thread.
        for(int i=0;i<150&&!(lobbyLeaves.load()>=1&&lobbySetData.load()>=4&&lobbyChats.load()>=1&&lobbyServers.load()>=1&&lobbyInvites.load()>=1);++i)Sleep(20);
        printf("PLAY-LOBBIES creates=%d lists=%d joins=%d leaves=%d setdata=%d chats=%d servers=%d invites=%d filters=%d\n",lobbyCreates.load(),lobbyLists.load(),lobbyJoins.load(),lobbyLeaves.load(),lobbySetData.load(),lobbyChats.load(),lobbyServers.load(),lobbyInvites.load(),lobbyFilters.load());fflush(stdout);
        auto api=play_runtime::named(L"steam_api64.dll");
        ok=ok&&r->finished&&r->success&&r->code==42&&api&&api->mapped&&api->initialized&&
            lobbyCreates==1&&lobbyLists==1&&lobbyJoins==1&&lobbyLeaves==1&&
            lobbySetData==4&&lobbyChats==1&&lobbyServers==1&&lobbyInvites==1&&lobbyFilters==1;
    }
    else if(mode=="discord-sdk") {
        // Both Discord SDK flavours returned the answer they return with no
        // Discord client running (the fixture exits 42 only then), and the SDK
        // was mapped and attached. play-runtime.sh greps the log for the one
        // "Discord SDK present" line Play must emit.
        auto sdk=play_runtime::named(L"play-discord-sdk.dll");
        ok=ok&&r->finished&&r->success&&r->code==42&&sdk&&sdk->mapped&&sdk->initialized;
    }
    else if(mode=="loader-lock")ok=ok&&r->finished&&r->success&&r->code==42&&loaderLockTest();
    else if(mode=="startup-lock") {
        printf("PLAY-STARTUP-LOCK checks=%u unlocked=%u\n",loaderLockChecks,loaderLockFailures);fflush(stdout);
        ok=ok&&r->finished&&r->success&&r->code==42&&loaderLockChecks==1&&!loaderLockFailures;
    }
    else if(mode=="attach-publication")ok=ok&&r->finished&&r->success&&r->code==42&&attachPublicationTest();
    else if(mode.find("pending-")==0) {
        bool reject=mode.find("pending-reject-")==0;
        auto target=play_runtime::named(reject?L"play-pending-reject.dll":L"play-pending-target.dll");
        printf("PLAY-PENDING-LIFECYCLE prepared=%d initialized=%d rejected=%d tls=%d attached=%d\n",
            target&&target->prepared,target&&target->initialized,target&&target->initializationFailed,
            target&&target->image.tlsAttached,target&&target->image.attached);fflush(stdout);
        ok=ok&&r->finished&&r->success&&r->code==42&&target&&target->prepared&&!target->initializing&&
            target->image.tlsAttached&&target->initialized==!reject&&target->image.attached==!reject&&
            target->initializationFailed==reject;
    }
    else if(mode.find("reject-export-")==0) {
        auto rejected=play_runtime::named(L"play-reject.dll");
        ok=ok&&r->finished&&r->success&&r->code==42&&rejected&&rejected->initializationFailed&&
            !rejected->initializing&&!rejected->initialized&&rejected->image.tlsAttached&&!rejected->image.attached;
    }
    else if(mode=="reject-mapping") {
        auto failed=play_runtime::named(L"play-unresolved.dll");
        ok=ok&&r->finished&&r->success&&r->code==42&&failed&&failed->mappingFailed&&!failed->prepared&&!failed->initialized;
    }
    else if(mode=="wide-long") {
        std::string expected;for(int i=0;i<2047;++i)expected+="\xc3\xa7";
        ok=ok&&r->finished&&!r->success&&last.find("user32.dll!MessageBoxW")!=std::string::npos&&last.find(expected+"<truncated>\"")!=std::string::npos&&last.find("\xef\xbf\xbd")==std::string::npos;
    }
    else if(mode=="wide-dialog")ok=ok&&r->finished&&!r->success&&last.find("user32.dll!MessageBoxW caption=\"Erro \xc3\xa7\"")!=std::string::npos&&last.find("Falha IL2CPP \xc3\xa7\\nprobe \\\"quoted\\\"")!=std::string::npos&&last.find("caller=0x")!=std::string::npos;
    else if(mode=="dialog")ok=ok&&r->finished&&r->success&&r->code==42&&last.find("guest user32.dll!MessageBoxA caption=\"Fatal error\"")!=std::string::npos&&last.find("Failed to initialize IL2CPP\\nprobe \\\"quoted\\\"")!=std::string::npos&&last.find("caller=0x")!=std::string::npos;
    else if(mode=="crash")ok=ok&&r->finished&&!r->success&&last.find("unhandled exception code=0xe0424242")!=std::string::npos;
    else if(mode=="crashctx-on"||mode=="crashctx-off") {
        ok=ok&&r->finished&&!r->success&&last.find("unhandled exception code=0xc0000005")!=std::string::npos&&last.find("play-guest.exe+0x")!=std::string::npos;
        if(mode=="crashctx-on") {
            std::string pattern;char byte[3];for(unsigned i=0;i<0x40;++i){snprintf(byte,sizeof byte,"%02x",0xa0+i);pattern+=byte;}
            auto memory=crashContextLog.find("CRASHCTX mem RCX=0x");
            auto addressEnd=memory==std::string::npos?memory:crashContextLog.find(' ',memory+sizeof("CRASHCTX mem RCX=0x")-1);
            ok=ok&&memory!=std::string::npos&&addressEnd!=std::string::npos&&
                crashContextLog.compare(addressEnd+1,pattern.size(),pattern)==0&&
                crashContextLog.find("CRASHCTX code RIP=0x")!=std::string::npos&&
                crashContextLog.find("CRASHCTX chain[0] play-guest.exe+")!=std::string::npos;
        } else ok=ok&&crashContextLog.empty();
    }
    else if(mode=="fault-in-dll") {
        // The fault happened inside a mapped DLL, three frames down, so the OS
        // had to unwind out of that image to reach Play's handler. The crash
        // record must name the code, the module and an offset in it: that is
        // what a silent launcher death never gave, and what a shim or donor
        // built without unwind data would still never give.
        auto dll=play_runtime::named(L"play-fault.dll");
        ok=ok&&r->finished&&!r->success&&dll&&dll->mapped&&dll->initialized&&
            last.find("unhandled exception code=0xc0000005")!=std::string::npos&&
            last.find("play-fault.dll+0x")!=std::string::npos;
    }
    else if(mode=="exit")ok=ok&&r->finished&&r->success&&r->code==37;
    else if(mode=="rwx-jit") {
        // The guest saw no access violation, yet pages really flipped both ways.
        auto& st=rwx_emulation::state().stats;
        ok=ok&&r->finished&&r->success&&r->code==42&&st.regions.load()>=4&&!st.live.load()&&st.executeFlips.load()>=50&&st.writeFlips.load()>=50&&!st.failures.load()&&!st.exhausted.load();
        printf("PLAY-RWX regions=%u live=%u executeFlips=%u writeFlips=%u retries=%u failures=%u\n",st.regions.load(),st.live.load(),st.executeFlips.load(),st.writeFlips.load(),st.retries.load(),st.failures.load());fflush(stdout);
    }
    else if(mode=="crt-exit")ok=ok&&r->finished&&r->success&&r->code==37&&last.find("ExitProcess code=37")!=std::string::npos;
    else if(mode=="crt-abort")ok=ok&&r->finished&&r->success&&r->code==3&&last.find("ExitProcess code=3")!=std::string::npos;
    else if(mode=="hang")ok=ok&&!r->finished&&last.find("EXE entry play-guest.exe")!=std::string::npos;
    else if(mode=="watchdog-crash"||mode=="watchdog-hang") {
        // The launcher's watchdog against a real guest, off-device: a UI-loop
        // stand-in evaluates guest_watchdog::Inputs from play_runtime state
        // while the guest runs. The crash mode (play-guest.exe crash) faults
        // through play_runtime's filter: faulted must report dead immediately
        // (Reason::fault), before any silence could age. The hang mode
        // (play-guest.exe hang) blocks forever: the UI loop keeps ticking,
        // and past the shortened silence threshold the verdict flips to dead
        // (Reason::silent) while the guest thread is still blocked — exactly
        // the console wedge (frozen frame, stale FPS, unreachable guide)
        // this pins. The hung guest thread is left blocked; the runner is a
        // disposable process, like a launcher restart after force quit.
        // Clock: logline() stamps lastHeartbeat per guest log line (the
        // guest's hooked Present stamps the launcher's lastPresentTick) and
        // the loop advances nowTick itself, 20 ms of ticks per 20 ms wall
        // tick. The decision's real kSilenceSeconds therefore ages in real
        // time once the guest goes quiet, so the loop runs until the verdict
        // fires (capped well past it).
        const bool hang=mode=="watchdog-hang";
        LARGE_INTEGER freq{};QueryPerformanceFrequency(&freq);
        const uint64_t hz=uint64_t(freq.QuadPart);
        bool reported=false,faultReason=false,silentReason=false;
        unsigned ticks=0;
        ULONGLONG start=GetTickCount64();
        while(GetTickCount64()-start<20000&&!reported) {
            ++ticks;   // the launcher's own heartbeat: the UI loop always runs
            if(auto guest=play_runtime::observed.load(std::memory_order_acquire)) {
                guest_watchdog::Inputs in;
                in.lastActivityTick=lastHeartbeat.load(std::memory_order_acquire);
                in.nowTick=nowTick.load(std::memory_order_acquire);
                in.ticksPerSecond=hz;
                in.guestFault=guest->faulted.load(std::memory_order_acquire);
                in.guestFinished=guest->finished.load(std::memory_order_acquire);
                const auto v=guest_watchdog::evaluate(in);
                if(v.dead&&!reported) {
                    reported=true;
                    faultReason=v.reason==guest_watchdog::Reason::fault;
                    silentReason=v.reason==guest_watchdog::Reason::silent;
                    printf("WATCHDOG dead at tick %u reason=%s\n",ticks,
                        v.reason==guest_watchdog::Reason::fault?"fault":
                        v.reason==guest_watchdog::Reason::silent?"silent":
                        v.reason==guest_watchdog::Reason::exited?"exited":"none");fflush(stdout);
                }
            }
            nowTick.store(nowTick.load(std::memory_order_acquire)+hz/50,std::memory_order_release);   // 20 ms per UI tick
            Sleep(20);
        }
        // Crash mode: dead fast, by fault, with the guest's crash recorded.
        // Hang mode: dead by silence while the guest thread never finished.
        if(!hang) {
            ok=ok&&reported&&faultReason&&r->finished&&!r->success&&
                last.find("unhandled exception code=0xe0424242")!=std::string::npos;
            printf("PLAY-WATCHDOG-CRASH reported=%d faultReason=%d guestFinished=%d\n",
                reported,faultReason,r->finished.load());fflush(stdout);
        } else {
            ok=ok&&reported&&silentReason&&!r->finished.load()&&ticks>=100;
            printf("PLAY-WATCHDOG-HANG reported=%d silentReason=%d guestStillRunning=%d uiTicks=%u\n",
                reported,silentReason,!r->finished.load(),ticks);fflush(stdout);
        }
    }
    else ok=ok&&r->finished&&r->success&&r->code==42;
    if(mode=="failed-dependency"&&ok) {
        // No game code ran, so the launcher releases this loader and the next
        // Play starts fresh in the same process; a guest that ran stays retained.
        bool released=play_runtime::discard_unstarted()&&!play_runtime::observed.load()&&!play_runtime::state&&mlp::assets.empty();
        bool again=released&&play_runtime::start(root,L"play-guest.exe",L"",logline);
        auto next=play_runtime::state;
        if(again&&next->worker)WaitForSingleObject(next->worker,5000);
        bool ran=again&&next!=r&&next->executed&&next->finished&&next->success&&next->code==42;
        bool retained=ran&&!play_runtime::discard_unstarted()&&play_runtime::observed.load()==next;
        printf("PLAY-RELEASE released=%d restarted=%d ran=%d retained=%d\n",released,again,ran,retained);fflush(stdout);
        ok=retained;
    }
    if(mode=="top-level"&&ok) {
        // A guest thread Play did not create (CRT/SDL threads start natively)
        // faults: the process filter records it and ends only that thread.
        r->finished=false;
        // It faults while holding Play's loader lock (twice, recursively): the
        // lock must be released, or every later lookup would wait forever.
        HANDLE native=CreateThread(nullptr,0,[](void*)->DWORD{play_runtime::guestThread=true;
            play_runtime::state->loaderMutex.lock();play_runtime::state->loaderMutex.lock();
            RaiseException(0xe0424243,0,0,nullptr);return 7;},nullptr,0,nullptr);
        DWORD wait=native?WaitForSingleObject(native,5000):WAIT_FAILED,code=0;
        if(native){GetExitCodeThread(native,&code);CloseHandle(native);}
        auto last=r->snapshot();
        auto lockFree=[&]{HANDLE t=CreateThread(nullptr,0,[](void*)->DWORD{auto& m=play_runtime::state->loaderMutex;if(!m.try_lock())return 1;m.unlock();return 0;},nullptr,0,nullptr);
            DWORD c=1;if(t){WaitForSingleObject(t,5000);GetExitCodeThread(t,&c);CloseHandle(t);}return c==0;};
        bool survived=wait==WAIT_OBJECT_0&&code==0xe0424243&&r->finished.load()&&last.find("unhandled exception code=0xe0424243")!=std::string::npos&&lockFree();
        // ExitProcess while holding the loader lock (e.g. from a DllMain): same.
        r->finished=false;
        native=CreateThread(nullptr,0,[](void*)->DWORD{play_runtime::guestThread=true;
            play_runtime::state->loaderMutex.lock();play_runtime::exitProcess(9);return 7;},nullptr,0,nullptr);
        wait=native?WaitForSingleObject(native,5000):WAIT_FAILED;code=0;
        if(native){GetExitCodeThread(native,&code);CloseHandle(native);}
        bool exited=wait==WAIT_OBJECT_0&&code==9&&r->finished.load()&&r->code==9&&lockFree();
        survived=survived&&exited;
        printf("PLAY-TOP-LEVEL survived=%d exit=%d\n",survived,exited);fflush(stdout);
        ok=survived;
    }
    // The runner is a disposable off-device process, like launcher restart.
    ExitProcess(ok?0:1);
}
