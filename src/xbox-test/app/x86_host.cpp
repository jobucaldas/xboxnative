// SPDX-License-Identifier: GPL-3.0-or-later
#if defined(_WIN32)
#include <winsock2.h>
#include <windows.h>
#include <bcrypt.h>
#include "../uwph/xinput/route.h"
#endif
#include "x86_host.h"
#include "host/x86/x86_play.h"
#if defined(_WIN32)
#include "host/mono_implmap.h"
#include "host/mono_pinvoke_probe.h"
#include "host/x86/x86_library.h"
#include "host/x86/x86_steam.h"
#include <map>
#include <mutex>
#include <set>
#endif

namespace x86_host {
struct ImportRoutes::Impl {
    x86::Memory memory;
    x86::Host host;
    x86::Registry registry;
    x86::Guest guest;
    Impl() : guest(memory, host, registry) { guest.register_all(); }
};
ImportRoutes::ImportRoutes() : routes(std::make_unique<Impl>()) {}
ImportRoutes::~ImportRoutes() = default;

bool ImportRoutes::binds(const std::string& dll, const std::string& symbol) const {
    const auto& registry = routes->registry;
    const std::string served = x86::apiset::served_by(dll, symbol);
    std::string lookup = symbol;
    if (symbol.size() > 1 && symbol[0] == '#') {
        unsigned ordinal = unsigned(std::stoul(symbol.substr(1)));
        auto it = registry.ordinals.find({served, uint16_t(ordinal)});
        if (it == registry.ordinals.end()) return false;
        lookup = it->second;
    }
    const auto key = std::make_pair(served, x86::Registry::key_sym(lookup));
    return registry.map.count(key) || registry.data.count(key);
}
bool ImportRoutes::is_donor(const std::string& dll) {
    return x86::is_x86_runtime_dll(dll) || x86::is_d3dx9_donor_dll(dll) || x86::apiset::donor_module(dll) != dll;
}

#if defined(_WIN32)
namespace {
std::vector<uint8_t> read_pe32_dll(const std::wstring& p) {
    std::vector<uint8_t> bytes;
    FILE* f=_wfopen(p.c_str(),L"rb"); if(!f)return bytes;
    _fseeki64(f,0,SEEK_END); long long n=_ftelli64(f); rewind(f);
    if(n>0&&n<=128ll*1024*1024) { bytes.resize(size_t(n)); if(fread(bytes.data(),1,bytes.size(),f)!=bytes.size())bytes.clear(); }
    fclose(f); return bytes;
}
// The DLL source of a PE32 guest. It holds copies of what it reads, so a library session can keep it past the caller's arguments.
x86::DllSource make_dll_source(const std::wstring& exe_dir, const std::wstring& package_dir, const std::wstring& provider_dir,
                               bool steam_provider, bool steamstub, void (*log)(const char*)) {
    auto gameDlls=[exe_dir](const std::string& name) {
        std::wstring leaf(name.begin(),name.end()); return read_pe32_dll(exe_dir+L"\\"+leaf);
    };
    auto runtimeDlls=[package_dir](const std::string& name) {
        if(package_dir.empty())return std::vector<uint8_t>{};
        std::wstring leaf(name.begin(),name.end()); return read_pe32_dll(package_dir+L"\\runtime\\x86\\"+leaf);
    };
    auto donorOrigin=[log](const std::string& name,const char* origin) {
        char line[512];
        snprintf(line,sizeof line,"x86 donor: %s from %s",name.c_str(),origin); if(log)log(line);
    };
    x86::DllSource vcSource=x86::make_vc110_vc120_source(gameDlls,runtimeDlls,donorOrigin);
    x86::DllSource siblingSource=[exe_dir,donorOrigin](const std::string& name) {
        const std::string rel=x86::app_local_dll_path(name);
        if(rel.empty())return std::vector<uint8_t>{};
        // Confine to the app root: no component of the path (a bare name is one component) may be a reparse point.
        std::wstring path=exe_dir;
        for(size_t at=0;at<=rel.size();) {
            size_t end=rel.find('/',at); if(end==std::string::npos)end=rel.size();
            path+=L"\\"+std::wstring(rel.begin()+at,rel.begin()+end); at=end+1;
            WIN32_FILE_ATTRIBUTE_DATA attributes{};
            if(!GetFileAttributesExW(path.c_str(),GetFileExInfoStandard,&attributes)||(attributes.dwFileAttributes&FILE_ATTRIBUTE_REPARSE_POINT))
                return std::vector<uint8_t>{};
        }
        auto bytes=read_pe32_dll(path);
        if(!bytes.empty()) donorOrigin(rel.c_str(),"game dir");
        return bytes;
    };
    x86::DllSource baseSource=[vcSource,siblingSource](const std::string& name) {
        auto bytes=vcSource(name);
        return bytes.empty()?siblingSource(name):bytes;
    };
    x86::DllSource d3dxSource=x86::make_d3dx9_source(gameDlls,runtimeDlls,baseSource,donorOrigin);
    auto stagedSteam=[provider_dir](const std::string& name) {
        const std::wstring p=provider_dir+L"\\"+std::wstring(name.begin(),name.end());
        return read_pe32_dll(p);
    };
    return x86::make_steam_dll_source(gameDlls,stagedSteam,d3dxSource,steam_provider,steamstub);
}
x86::DllLoadObserver make_donor_gaps(void (*log)(const char*)) {
    return [log](const std::string& dll,const std::vector<std::string>& unresolved) {
        if(!x86::is_x86_runtime_dll(dll)&&!x86::is_d3dx9_donor_dll(dll))return;
        std::string kernel,other; unsigned kernelCount=0,otherCount=0,kernelMore=0,otherMore=0;
        for(const auto& item:unresolved) {
            bool isKernel=item.rfind("kernel32.dll!",0)==0;
            std::string& group=isKernel?kernel:other;
            unsigned& count=isKernel?kernelCount:otherCount;
            unsigned& more=isKernel?kernelMore:otherMore;
            if(count>=8) { ++more; continue; }
            if(!group.empty())group+=",";
            group+=item; ++count;
        }
        std::string summary="x86 donor gaps: "+dll;
        if(!kernel.empty())summary+=" kernel32=["+kernel+(kernelMore?",+"+std::to_string(kernelMore):"")+ "]";
        if(!other.empty())summary+=" other=["+other+(otherMore?",+"+std::to_string(otherMore):"")+ "]";
        if(summary.size()>480)summary.resize(480);
        log(summary.c_str());
    };
}
// The host surface a PE32 guest reaches (registry, windows, D3D, GL, input), served by the launcher's own state.
void configure_host(x86::Host& host,const Bindings& bindings,const std::wstring& exe_dir,void (*log)(const char*)) {
        if(log)host.diag=[log](const std::string& line){log(line.c_str());};
        // UTF-8, as the guest-side path matching and utf8_to_utf16 expect; a char(c & 0xff) cast would corrupt non-ASCII directories.
        const int utf8Bytes=WideCharToMultiByte(CP_UTF8,0,exe_dir.c_str(),int(exe_dir.size()),nullptr,0,nullptr,nullptr);
        if(utf8Bytes>0){std::string root(size_t(utf8Bytes),'\0');WideCharToMultiByte(CP_UTF8,0,exe_dir.c_str(),int(exe_dir.size()),root.data(),utf8Bytes,nullptr,nullptr);host.app_root+=root;}
        while(!host.app_root.empty()&&(host.app_root.back()=='\\'||host.app_root.back()=='/'))host.app_root.pop_back();
        host.registry_call=[a=bindings.ansi,w=bindings.wide,close=bindings.close_key](x86::Host::RegistryCall& q) {
            auto key=reinterpret_cast<HKEY>(q.handle);
            std::wstring sub(q.subkey.begin(),q.subkey.end()),name(q.name.begin(),q.name.end());
            auto narrow=[](const std::u16string& value) { int count=WideCharToMultiByte(CP_ACP,0,reinterpret_cast<LPCWCH>(value.data()),int(value.size()),nullptr,0,nullptr,nullptr);std::string out(count>0?count:0,'\0');if(count>0)WideCharToMultiByte(CP_ACP,0,reinterpret_cast<LPCWCH>(value.data()),int(value.size()),out.data(),count,nullptr,nullptr);return out; };
            auto widen=[](const std::string& value) { int count=MultiByteToWideChar(CP_ACP,0,value.data(),int(value.size()),nullptr,0);std::u16string out(count>0?count:0,u'\0');if(count>0)MultiByteToWideChar(CP_ACP,0,value.data(),int(value.size()),reinterpret_cast<LPWSTR>(out.data()),count);return out; };
            std::string sub_a=narrow(q.subkey),name_a=narrow(q.name);
            switch(q.kind) {
            case x86::Host::RegistryCall::Kind::Open: { HKEY out=nullptr;q.status=q.ansi?a.open(reinterpret_cast<HKEY>(uintptr_t(q.root)),sub_a.empty()?nullptr:sub_a.c_str(),q.options,q.access,&out):w.open(reinterpret_cast<HKEY>(uintptr_t(q.root)),sub.empty()?nullptr:sub.c_str(),q.options,q.access,&out);q.result_handle=reinterpret_cast<uintptr_t>(out);break; }
            case x86::Host::RegistryCall::Kind::Create: { HKEY out=nullptr;DWORD disposition=0;q.status=q.ansi?a.create(reinterpret_cast<HKEY>(uintptr_t(q.root)),sub_a.empty()?nullptr:sub_a.c_str(),0,nullptr,q.options,q.access,nullptr,&out,&disposition):w.create(reinterpret_cast<HKEY>(uintptr_t(q.root)),sub.empty()?nullptr:sub.c_str(),0,nullptr,q.options,q.access,nullptr,&out,&disposition);q.result_handle=reinterpret_cast<uintptr_t>(out);q.disposition=disposition;break; }
            case x86::Host::RegistryCall::Kind::Query: { DWORD size=0,type=0;q.status=q.ansi?a.query(key,name_a.empty()?nullptr:name_a.c_str(),nullptr,&type,nullptr,&size):w.query(key,name.empty()?nullptr:name.c_str(),nullptr,&type,nullptr,&size);if(q.status==ERROR_SUCCESS){q.data.resize(size);if(size)q.status=q.ansi?a.query(key,name_a.empty()?nullptr:name_a.c_str(),nullptr,&type,q.data.data(),&size):w.query(key,name.empty()?nullptr:name.c_str(),nullptr,&type,q.data.data(),&size);q.data.resize(size);}q.type=type;break; }
            case x86::Host::RegistryCall::Kind::Set: q.status=q.ansi?a.set(key,name_a.empty()?nullptr:name_a.c_str(),0,q.type,q.data.empty()?nullptr:q.data.data(),DWORD(q.data.size())):w.set(key,name.empty()?nullptr:name.c_str(),0,q.type,q.data.empty()?nullptr:q.data.data(),DWORD(q.data.size()));break;
            case x86::Host::RegistryCall::Kind::DeleteValue: q.status=q.ansi?a.delete_value(key,name_a.empty()?nullptr:name_a.c_str()):w.delete_value(key,name.empty()?nullptr:name.c_str());break;
            case x86::Host::RegistryCall::Kind::DeleteKey: q.status=q.ansi?a.delete_key(key,sub_a.empty()?nullptr:sub_a.c_str()):w.delete_key(key,sub.empty()?nullptr:sub.c_str());break;
            case x86::Host::RegistryCall::Kind::EnumKey: { if(q.ansi){std::string out(32768,'\0');DWORD size=DWORD(out.size());q.status=a.enum_key(key,q.index,out.data(),&size,nullptr,nullptr,nullptr,nullptr);if(q.status==ERROR_SUCCESS)q.name=widen(std::string(out.data(),size));}else{std::wstring out(32768,L'\0');DWORD size=DWORD(out.size());q.status=w.enum_key(key,q.index,out.data(),&size,nullptr,nullptr,nullptr,nullptr);if(q.status==ERROR_SUCCESS)q.name.assign(out.begin(),out.begin()+size);}break; }
            case x86::Host::RegistryCall::Kind::EnumValue: { DWORD size=0,type=0;if(q.ansi){std::string out(32768,'\0');DWORD chars=DWORD(out.size());q.status=a.enum_value(key,q.index,out.data(),&chars,nullptr,&type,nullptr,&size);if(q.status==ERROR_SUCCESS){q.name=widen(std::string(out.data(),chars));q.data.resize(size);if(size){chars=DWORD(out.size());q.status=a.enum_value(key,q.index,out.data(),&chars,nullptr,&type,q.data.data(),&size);q.data.resize(size);}q.type=type;}}else{std::wstring out(32768,L'\0');DWORD chars=DWORD(out.size());q.status=w.enum_value(key,q.index,out.data(),&chars,nullptr,&type,nullptr,&size);if(q.status==ERROR_SUCCESS){q.name.assign(out.begin(),out.begin()+chars);q.data.resize(size);if(size){chars=DWORD(out.size());q.status=w.enum_value(key,q.index,out.data(),&chars,nullptr,&type,q.data.data(),&size);q.data.resize(size);}q.type=type;}}break; }
            case x86::Host::RegistryCall::Kind::Close: q.status=close(key);break;
            }
        };
        if(bindings.begin_registry_batch&&bindings.end_registry_batch)
        host.registry_batch=[begin=bindings.begin_registry_batch,end=bindings.end_registry_batch](x86::Host::RegistryBatch op)->bool {
            switch(op) {
            case x86::Host::RegistryBatch::Begin: return begin();
            case x86::Host::RegistryBatch::Commit: return end(true);
            case x86::Host::RegistryBatch::Rollback: return end(false);
            }
            return false;
        };
        if(bindings.is_exiting) host.host_exiting=bindings.is_exiting;
        host.random_bytes=[](uint8_t* data,uint32_t size) { return BCryptGenRandom(nullptr,data,size,BCRYPT_USE_SYSTEM_PREFERRED_RNG)>=0; };
        static HMODULE records=bindings.load_packaged(L"uwph-u32c.dll",0);
        // The D3D9 shim loads its translator by bare name, and the system search path never includes the package
        // runtime folder, so the translator is loaded from the package first.
        static HMODULE d3d9translator=bindings.load_packaged(L"runtime\\d3d9translator.dll",0); (void)d3d9translator;
        static HMODULE d3d9=bindings.load_packaged(L"runtime\\d3d9.dll",0);
        using GetMetrics=int(WINAPI*)(int);
        auto get_metrics=records?reinterpret_cast<GetMetrics>(GetProcAddress(records,"GetSystemMetrics")):nullptr;
        host.system_metrics=[get_metrics](int index,int& value) {
            if(!get_metrics)return false;
            value=get_metrics(index);return true;
        };
        static HMODULE dsound=bindings.load_packaged(L"runtime\\dsound.dll",0);
        using CreateSound=HRESULT (WINAPI*)(LPCGUID,void**,LPUNKNOWN);
        auto createSound=dsound?reinterpret_cast<CreateSound>(GetProcAddress(dsound,"DirectSoundCreate8")):nullptr;
        host.dsound_factory=[createSound](const void* id,uintptr_t* result)->uintptr_t {
            if(!result)return E_POINTER;*result=0;if(!createSound)return DSERR_NODRIVER;
            void* object=nullptr;HRESULT hr=createSound(static_cast<const GUID*>(id),&object,nullptr);*result=reinterpret_cast<uintptr_t>(object);return uint32_t(hr);
        };
        host.dsound_export=[](const char* name)->uintptr_t {return dsound&&name?reinterpret_cast<uintptr_t>(GetProcAddress(dsound,name)):0;};
        using Create9=void* (WINAPI*)(UINT);
        using Create9Ex=HRESULT (WINAPI*)(UINT,void**);
        auto create9=d3d9?reinterpret_cast<Create9>(GetProcAddress(d3d9,"Direct3DCreate9")):nullptr;
        auto create9ex=d3d9?reinterpret_cast<Create9Ex>(GetProcAddress(d3d9,"Direct3DCreate9Ex")):nullptr;
        host.d3d9_factory=[create9,create9ex](bool ex,uint32_t version,uintptr_t* result)->uintptr_t {
            if(!result)return E_POINTER;
            *result=0;
            if(ex){if(!create9ex)return HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);void* object=nullptr;HRESULT hr=create9ex(version,&object);*result=reinterpret_cast<uintptr_t>(object);return uint32_t(hr);}
            if(!create9)return 0;*result=reinterpret_cast<uintptr_t>(create9(version));return 0;
        };
        // Guest windows created through the x86 user32 routes are tokens in
        // window_handles; map them to the host record window. Anything else is
        // passed through: Play's validated DXGI factory maps user32 record
        // windows onto the CoreWindow when the shim creates its chain.
        host.d3d9_window=[&host](uint32_t hwnd)->uintptr_t{auto it=host.window_handles.find(hwnd);return it!=host.window_handles.end()?it->second:uintptr_t(hwnd);};
        // The 32-bit guest's D3D11 calls take the 64-bit route: the system d3d11 device
        // (createDevice), adopted by the CoreWindow factory, and a chain built through
        // that factory's HWND path, which Play redirects to the app's CoreWindow.
        if(bindings.create_device||bindings.create_device_and_swapchain)
        host.d3d11_create=[create=bindings.create_device,create_chain=bindings.create_device_and_swapchain](x86::D3D11CreateArgs& a)->uint32_t {
            if(a.swapchain_desc?!create_chain:!create)return uint32_t(E_NOTIMPL);
            ID3D11Device* device=nullptr; ID3D11DeviceContext* context=nullptr; IDXGISwapChain* chain=nullptr;
            D3D_FEATURE_LEVEL level=D3D_FEATURE_LEVEL_9_1;
            const D3D_FEATURE_LEVEL* levels=reinterpret_cast<const D3D_FEATURE_LEVEL*>(a.levels.data());
            UINT count=UINT(a.levels.size());
            HRESULT hr=a.swapchain_desc
                ? create_chain(static_cast<IDXGIAdapter*>(a.adapter),D3D_DRIVER_TYPE(a.driver),nullptr,a.flags,levels,count,a.sdk,
                      static_cast<const DXGI_SWAP_CHAIN_DESC*>(a.swapchain_desc),&chain,&device,&level,&context)
                : create(static_cast<IDXGIAdapter*>(a.adapter),D3D_DRIVER_TYPE(a.driver),nullptr,a.flags,levels,count,a.sdk,&device,&level,&context);
            a.swapchain=chain; a.device=device; a.context=context; a.feature_level=uint32_t(level);
            return uint32_t(hr);
        };
        // dxgi.dll!CreateDXGIFactory/1: Play's validated factory, so a swapchain the guest makes with IDXGIFactory::CreateSwapChain
        // is redirected to the app's CoreWindow, and the adapters it enumerates are the wrappers createDevice unwraps.
        if(bindings.dxgi_factory!=nullptr)
        host.dxgi_create_factory=[factory=bindings.dxgi_factory](const void* iid,void** out,bool)->uint32_t{return uint32_t(factory(*static_cast<const IID*>(iid),out));};
        using GetDc=HDC(WINAPI*)(HWND);using ReleaseDc=int(WINAPI*)(HWND,HDC);using GetClientRect=BOOL(WINAPI*)(HWND,RECT*);using MapWindowPoint=BOOL(WINAPI*)(HWND,POINT*);
        auto client_to_screen=records?reinterpret_cast<MapWindowPoint>(GetProcAddress(records,"ClientToScreen")):nullptr;
        auto screen_to_client=records?reinterpret_cast<MapWindowPoint>(GetProcAddress(records,"ScreenToClient")):nullptr;
        auto get_client_rect=records?reinterpret_cast<GetClientRect>(GetProcAddress(records,"GetClientRect")):nullptr;
        struct GlWndClassExW { UINT cbSize, style; LRESULT(CALLBACK* lpfnWndProc)(HWND,UINT,WPARAM,LPARAM); int cbClsExtra, cbWndExtra; HINSTANCE hInstance; HICON hIcon; HCURSOR hCursor; HBRUSH hbrBackground; LPCWSTR lpszMenuName, lpszClassName; HICON hIconSm; };
        using RegisterClass=ATOM(WINAPI*)(const GlWndClassExW*);using CreateWindow=HWND(WINAPI*)(DWORD,LPCWSTR,LPCWSTR,DWORD,int,int,int,int,HWND,HMENU,HINSTANCE,LPVOID);
        using DestroyWindow=int(WINAPI*)(HWND);using UnregisterClass=int(WINAPI*)(LPCWSTR,HINSTANCE);
        using AdjustWindowRect=BOOL(WINAPI*)(RECT*,DWORD,BOOL,DWORD);
        using GetWindowLong=LONG(WINAPI*)(HWND,int);using GetWindowLongPtr=LONG_PTR(WINAPI*)(HWND,int);
        using SetWindowLong=LONG(WINAPI*)(HWND,int,LONG);using SetWindowLongPtr=LONG_PTR(WINAPI*)(HWND,int,LONG_PTR);
        auto set_window_long=records?reinterpret_cast<SetWindowLong>(GetProcAddress(records,"SetWindowLongW")):nullptr;
        auto set_window_long_ptr=records?reinterpret_cast<SetWindowLongPtr>(GetProcAddress(records,"SetWindowLongPtrW")):nullptr;
        auto get_window_long=records?reinterpret_cast<GetWindowLong>(GetProcAddress(records,"GetWindowLongW")):nullptr;
        auto get_window_long_ptr=records?reinterpret_cast<GetWindowLongPtr>(GetProcAddress(records,"GetWindowLongPtrW")):nullptr;
        auto adjust_window_rect=records?reinterpret_cast<AdjustWindowRect>(GetProcAddress(records,"AdjustWindowRectEx")):nullptr;
        auto unregister_class=records?reinterpret_cast<UnregisterClass>(GetProcAddress(records,"UnregisterClassW")):nullptr;
        auto get_dc=records?reinterpret_cast<GetDc>(GetProcAddress(records,"GetDC")):nullptr;
        auto release_dc=records?reinterpret_cast<ReleaseDc>(GetProcAddress(records,"ReleaseDC")):nullptr;
        auto register_class=records?reinterpret_cast<RegisterClass>(GetProcAddress(records,"RegisterClassExW")):nullptr;
        auto create_window=records?reinterpret_cast<CreateWindow>(GetProcAddress(records,"CreateWindowExW")):nullptr;
        auto destroy_window=records?reinterpret_cast<DestroyWindow>(GetProcAddress(records,"DestroyWindow")):nullptr;
        host.register_window_class=[register_class](const std::u16string& name){
            if(!register_class||name.empty())return false;std::wstring wide(name.begin(),name.end());GlWndClassExW wc{};wc.cbSize=sizeof(wc);
            wc.lpfnWndProc=[](HWND h,UINT m,WPARAM w,LPARAM l)->LRESULT{auto def=records?reinterpret_cast<LRESULT(WINAPI*)(HWND,UINT,WPARAM,LPARAM)>(GetProcAddress(records,"DefWindowProcW")):nullptr;return def?def(h,m,w,l):0;};wc.hInstance=GetModuleHandleW(nullptr);wc.lpszClassName=wide.c_str();
            return register_class(&wc)!=0||GetLastError()==ERROR_CLASS_ALREADY_EXISTS;
        };
        host.unregister_window_class=[unregister_class](const std::u16string& name){
            if(!unregister_class||name.empty())return false;std::wstring wide(name.begin(),name.end());
            return unregister_class(wide.c_str(),GetModuleHandleW(nullptr))!=0;
        };
        host.map_window_point=[client_to_screen,screen_to_client](uintptr_t hwnd,int32_t& x,int32_t& y,bool to_screen){
            auto fn=to_screen?client_to_screen:screen_to_client;if(!fn)return false;POINT p{x,y};if(!fn(reinterpret_cast<HWND>(hwnd),&p))return false;x=p.x;y=p.y;return true;
        };
        host.get_client_rect=[get_client_rect](uintptr_t hwnd,x86::Host::WindowRect& q){
            if(!get_client_rect)return false;RECT r{};if(!get_client_rect(reinterpret_cast<HWND>(hwnd),&r))return false;
            q={r.left,r.top,r.right,r.bottom};return true;
        };
        host.adjust_window_rect=[adjust_window_rect](x86::Host::WindowRect& q,uint32_t style,bool menu,uint32_t ex){
            if(!adjust_window_rect)return false;RECT r{q.left,q.top,q.right,q.bottom};
            if(!adjust_window_rect(&r,style,menu,ex))return false;
            q={r.left,r.top,r.right,r.bottom};return true;
        };
        host.set_window_long=[set_window_long,set_window_long_ptr](uintptr_t hwnd,int index,intptr_t value,bool pointer)->intptr_t{
            if(pointer)return set_window_long_ptr?set_window_long_ptr(reinterpret_cast<HWND>(hwnd),index,value):0;
            return set_window_long?set_window_long(reinterpret_cast<HWND>(hwnd),index,LONG(value)):0;
        };
        host.get_window_long=[get_window_long,get_window_long_ptr](uintptr_t hwnd,int index,bool pointer)->intptr_t{
            if(pointer)return get_window_long_ptr?get_window_long_ptr(reinterpret_cast<HWND>(hwnd),index):0;
            return get_window_long?get_window_long(reinterpret_cast<HWND>(hwnd),index):0;
        };
        host.create_window=[create_window](const x86::Host::WindowCreate& q)->uintptr_t{
            if(!create_window)return 0;std::wstring cls(q.class_name.begin(),q.class_name.end()),title(q.title.begin(),q.title.end());
            return reinterpret_cast<uintptr_t>(create_window(q.ex_style,cls.c_str(),title.c_str(),q.style,int(q.x),int(q.y),int(q.width),int(q.height),
                reinterpret_cast<HWND>(q.parent),nullptr,GetModuleHandleW(nullptr),nullptr));
        };
        host.destroy_window=[destroy_window](uintptr_t hwnd){return destroy_window&&destroy_window(reinterpret_cast<HWND>(hwnd))!=0;};
        host.get_dc=[get_dc](uintptr_t hwnd)->uintptr_t{return get_dc?reinterpret_cast<uintptr_t>(get_dc(reinterpret_cast<HWND>(hwnd))):0;};
        host.release_dc=[release_dc](uintptr_t hwnd,uintptr_t hdc){return release_dc&&release_dc(reinterpret_cast<HWND>(hwnd),reinterpret_cast<HDC>(hdc))!=0;};
        host.window_call=[](x86::Host::WindowCall& q) {
            auto p=records?GetProcAddress(records,q.name.c_str()):nullptr;
            auto result=[&](auto value){q.result=uintptr_t(value);q.supported=true;};
            auto bytes=[&](const void* source,size_t size){q.output.resize(size);memcpy(q.output.data(),source,size);};
            if(q.name=="ShowWindow"){using Fn=BOOL(WINAPI*)(HWND,int);if(p)result(reinterpret_cast<Fn>(p)((HWND)q.args[0],int(q.args[1])));}
            else if(q.name=="UpdateWindow"){using Fn=BOOL(WINAPI*)(HWND);if(p)result(reinterpret_cast<Fn>(p)((HWND)q.args[0]));}
            else if(q.name=="SetWindowPos"){using Fn=BOOL(WINAPI*)(HWND,HWND,int,int,int,int,UINT);if(p)result(reinterpret_cast<Fn>(p)((HWND)q.args[0],(HWND)q.args[1],int(q.args[2]),int(q.args[3]),int(q.args[4]),int(q.args[5]),UINT(q.args[6])));}
            else if(q.name=="MoveWindow"){using Fn=BOOL(WINAPI*)(HWND,int,int,int,int,BOOL);if(p)result(reinterpret_cast<Fn>(p)((HWND)q.args[0],int(q.args[1]),int(q.args[2]),int(q.args[3]),int(q.args[4]),BOOL(q.args[5])));}
            else if(q.name=="GetClientRect"||q.name=="GetWindowRect"){using Fn=BOOL(WINAPI*)(HWND,RECT*);RECT r{};if(p){BOOL ok=reinterpret_cast<Fn>(p)((HWND)q.args[0],&r);bytes(&r,sizeof(r));q.result=ok;q.supported=true;}}
            else if(q.name=="AdjustWindowRect"||q.name=="AdjustWindowRectEx"){RECT r{};if(q.input.size()==sizeof(r)){memcpy(&r,q.input.data(),sizeof(r));if(q.name=="AdjustWindowRect"){using Fn=BOOL(WINAPI*)(RECT*,DWORD,BOOL);if(p){BOOL ok=reinterpret_cast<Fn>(p)(&r,DWORD(q.args[1]),BOOL(q.args[2]));bytes(&r,sizeof(r));q.result=ok;q.supported=true;}}else{using Fn=BOOL(WINAPI*)(RECT*,DWORD,BOOL,DWORD);if(p){BOOL ok=reinterpret_cast<Fn>(p)(&r,DWORD(q.args[1]),BOOL(q.args[2]),DWORD(q.args[3]));bytes(&r,sizeof(r));q.result=ok;q.supported=true;}}}}
            else if(q.name=="ClientToScreen"||q.name=="ScreenToClient"){POINT v{};if(q.input.size()==sizeof(v)){memcpy(&v,q.input.data(),sizeof(v));using Fn=BOOL(WINAPI*)(HWND,POINT*);if(p){BOOL ok=reinterpret_cast<Fn>(p)((HWND)q.args[0],&v);bytes(&v,sizeof(v));q.result=ok;q.supported=true;}}}
            else if(q.name=="SetWindowTextA"||q.name=="SetWindowTextW"){if(q.name.back()=='W'){std::wstring s(q.input.size()/2,L'\0');if(!q.input.empty())memcpy(s.data(),q.input.data(),q.input.size());using Fn=BOOL(WINAPI*)(HWND,LPCWSTR);if(p)result(reinterpret_cast<Fn>(p)((HWND)q.args[0],s.c_str()));}else{std::string s(q.input.begin(),q.input.end());using Fn=BOOL(WINAPI*)(HWND,LPCSTR);if(p)result(reinterpret_cast<Fn>(p)((HWND)q.args[0],s.c_str()));}}
            else if(q.name=="LoadCursorA"||q.name=="LoadIconA"){using Fn=HANDLE(WINAPI*)(HINSTANCE,LPCSTR);if(p)result(reinterpret_cast<Fn>(p)((HINSTANCE)q.args[0],q.input.empty()?(LPCSTR)q.args[1]:reinterpret_cast<LPCSTR>(q.input.data())));}
            else if(q.name=="LoadCursorW"||q.name=="LoadIconW"){using Fn=HANDLE(WINAPI*)(HINSTANCE,LPCWSTR);if(p)result(reinterpret_cast<Fn>(p)((HINSTANCE)q.args[0],q.input.empty()?(LPCWSTR)q.args[1]:reinterpret_cast<LPCWSTR>(q.input.data())));}
            else if(q.name=="SetCursor"){using Fn=HCURSOR(WINAPI*)(HCURSOR);if(p)result(reinterpret_cast<Fn>(p)((HCURSOR)q.args[0]));}
            else if(q.name=="ShowCursor"){using Fn=int(WINAPI*)(BOOL);if(p)result(reinterpret_cast<Fn>(p)(BOOL(q.args[0])));}
            else if(q.name=="ClipCursor"){using Fn=BOOL(WINAPI*)(const RECT*);RECT r{};if(q.input.size()==sizeof(r))memcpy(&r,q.input.data(),sizeof(r));if(p)result(reinterpret_cast<Fn>(p)(q.input.empty()?nullptr:&r));}
            else if(q.name=="GetClipCursor"){using Fn=BOOL(WINAPI*)(RECT*);RECT r{};if(p){BOOL ok=reinterpret_cast<Fn>(p)(&r);bytes(&r,sizeof(r));q.result=ok;q.supported=true;}}
            else if(q.name=="GetCursorPos"){using Fn=BOOL(WINAPI*)(POINT*);POINT v{};if(p){BOOL ok=reinterpret_cast<Fn>(p)(&v);bytes(&v,sizeof(v));q.result=ok;q.supported=true;}}
            else if(q.name=="IsWindowVisible"||q.name=="IsIconic"||q.name=="SetForegroundWindow"||q.name=="IsWindow"||q.name=="IsWindowEnabled"){using Fn=BOOL(WINAPI*)(HWND);if(p)result(reinterpret_cast<Fn>(p)((HWND)q.args[0]));}
            else if(q.name=="GetParent"){using Fn=HWND(WINAPI*)(HWND);if(p)result(reinterpret_cast<Fn>(p)((HWND)q.args[0]));}
            else if(q.name=="GetWindowLongA"||q.name=="GetWindowLongW"){using Fn=LONG(WINAPI*)(HWND,int);auto f=p?p:(records?GetProcAddress(records,"GetWindowLongW"):nullptr);if(f)result(reinterpret_cast<Fn>(f)((HWND)q.args[0],int(q.args[1])));}
            else if(q.name=="SetWindowLongA"||q.name=="SetWindowLongW"){using Fn=LONG(WINAPI*)(HWND,int,LONG);auto f=p?p:(records?GetProcAddress(records,"SetWindowLongW"):nullptr);
                // GWLP_WNDPROC (-4) and GWLP_USERDATA (-21) hold guest values the guest side keeps itself: never hand one to a host window.
                if(f&&int(q.args[1])!=-4&&int(q.args[1])!=-21)result(reinterpret_cast<Fn>(f)((HWND)q.args[0],int(q.args[1]),LONG(q.args[2])));}
            else if(q.name=="AllowSetForegroundWindow"){using Fn=BOOL(WINAPI*)(DWORD);if(p)result(reinterpret_cast<Fn>(p)(DWORD(q.args[0])));}
            else if(q.name=="GetForegroundWindow"||q.name=="GetFocus"||q.name=="GetActiveWindow"){using Fn=HWND(WINAPI*)();if(p)result(reinterpret_cast<Fn>(p)());}
            else if(q.name=="SetFocus"){using Fn=HWND(WINAPI*)(HWND);if(p)result(reinterpret_cast<Fn>(p)((HWND)q.args[0]));}
            else if(q.name=="PostMessageA"||q.name=="PostMessageW"){using Fn=BOOL(WINAPI*)(HWND,UINT,WPARAM,LPARAM);if(p)result(reinterpret_cast<Fn>(p)((HWND)q.args[0],UINT(q.args[1]),WPARAM(q.args[2]),LPARAM(q.args[3])));}
            else if(q.name=="PostQuitMessage"){using Fn=void(WINAPI*)(int);if(p){reinterpret_cast<Fn>(p)(int(q.args[0]));q.result=0;q.supported=true;}}
            else if(q.name=="PeekMessageA"||q.name=="PeekMessageW"||q.name=="GetMessageA"||q.name=="GetMessageW"){MSG m{};BOOL ok=FALSE;if(q.name.find("Peek")==0){using Fn=BOOL(WINAPI*)(MSG*,HWND,UINT,UINT,UINT);if(p)ok=reinterpret_cast<Fn>(p)(&m,(HWND)q.args[1],UINT(q.args[2]),UINT(q.args[3]),UINT(q.args[4]));}else{using Fn=BOOL(WINAPI*)(MSG*,HWND,UINT,UINT);if(p)ok=reinterpret_cast<Fn>(p)(&m,(HWND)q.args[1],UINT(q.args[2]),UINT(q.args[3]));}if(p){struct GuestMsg{uintptr_t hwnd;uint32_t message,wp,lp,time;int32_t x,y;} gm{uintptr_t(m.hwnd),m.message,uint32_t(m.wParam),uint32_t(m.lParam),m.time,m.pt.x,m.pt.y};bytes(&gm,sizeof(gm));q.result=ok;q.supported=true;
                // WM_INPUT's lParam is a native HRAWINPUT: the 32-byte guest message truncates it, so it travels whole in raw_lparam.
                if(ok&&m.message==0x00ffu)q.raw_lparam=uintptr_t(m.lParam);}}
            else if(q.name=="TranslateMessage"){using Fn=BOOL(WINAPI*)(const MSG*);MSG m{};if(p){m.hwnd=(HWND)q.args[0];m.message=UINT(q.args[1]);m.wParam=WPARAM(q.args[2]);m.lParam=LPARAM(q.args[3]);result(reinterpret_cast<Fn>(p)(&m));}}
            else if(q.name=="DefWindowProcA"||q.name=="DefWindowProcW"){using Fn=LRESULT(WINAPI*)(HWND,UINT,WPARAM,LPARAM);if(p)result(reinterpret_cast<Fn>(p)((HWND)q.args[0],UINT(q.args[1]),WPARAM(q.args[2]),LPARAM(q.args[3])));}
            else if(q.name=="EnableWindow"){using Fn=BOOL(WINAPI*)(HWND,BOOL);if(p)result(reinterpret_cast<Fn>(p)((HWND)q.args[0],BOOL(q.args[1])));}
            else if(q.name=="GetDesktopWindow"){using Fn=HWND(WINAPI*)();if(p)result(reinterpret_cast<Fn>(p)());}
            else if(q.name=="GetWindowThreadProcessId"){using Fn=DWORD(WINAPI*)(HWND,LPDWORD);DWORD process=0;if(p)result(reinterpret_cast<Fn>(p)((HWND)q.args[0],&process));}
            else if(q.name=="GetWindowTextLengthW"){using Fn=int(WINAPI*)(HWND);if(p)result(reinterpret_cast<Fn>(p)((HWND)q.args[0]));}
            else if(q.name=="GetWindowTextLengthA"){
                // u32c exports only the Unicode length: measure the title as GetWindowTextA would return it (ANSI code page bytes).
                using Len=int(WINAPI*)(HWND);using Get=int(WINAPI*)(HWND,LPWSTR,int);
                auto length=records?GetProcAddress(records,"GetWindowTextLengthW"):nullptr;auto text=records?GetProcAddress(records,"GetWindowTextW"):nullptr;
                if(length&&text){
                    const int chars=reinterpret_cast<Len>(length)((HWND)q.args[0]);std::wstring title(size_t(chars>0?chars:0)+1,L'\0');
                    const int got=chars>0?reinterpret_cast<Get>(text)((HWND)q.args[0],title.data(),int(title.size())):0;
                    const int ansi=got>0?WideCharToMultiByte(CP_ACP,0,title.c_str(),got,nullptr,0,nullptr,nullptr):0;
                    result(ansi>0?ansi:0);
                }
            }
            else if(q.name=="GetWindowTextW"||q.name=="GetWindowTextA"){
                // q.output is the caller's buffer: the record call fills it in place and the guest copies result+1 units back.
                const bool wide=q.name.back()=='W';const size_t units=q.output.size()/(wide?2:1);
                if(p&&units){
                    if(wide){using Fn=int(WINAPI*)(HWND,LPWSTR,int);result(reinterpret_cast<Fn>(p)((HWND)q.args[0],reinterpret_cast<LPWSTR>(q.output.data()),int(units)));}
                    else{using Fn=int(WINAPI*)(HWND,LPSTR,int);result(reinterpret_cast<Fn>(p)((HWND)q.args[0],reinterpret_cast<LPSTR>(q.output.data()),int(units)));}
                }
            }
            else if(q.name=="MapWindowPoints"){
                using Fn=int(WINAPI*)(HWND,HWND,POINT*,UINT);std::vector<POINT> points(q.input.size()/sizeof(POINT));
                if(!points.empty())memcpy(points.data(),q.input.data(),points.size()*sizeof(POINT));
                if(p){
                    const int mapped=reinterpret_cast<Fn>(p)((HWND)q.args[0],(HWND)q.args[1],points.empty()?nullptr:points.data(),points.empty()?UINT(q.args[3]):UINT(points.size()));
                    if(!points.empty())bytes(points.data(),points.size()*sizeof(POINT));
                    q.result=uintptr_t(mapped);q.supported=true;
                }
            }
            else if(q.name=="GetKeyState"||q.name=="GetAsyncKeyState"){using Fn=SHORT(WINAPI*)(int);if(p)result(reinterpret_cast<Fn>(p)(int(q.args[0])));}
            else if(q.name=="GetKeyboardState"){using Fn=BOOL(WINAPI*)(PBYTE);if(p&&q.output.size()==256){const BOOL ok=reinterpret_cast<Fn>(p)(q.output.data());q.result=ok;q.supported=true;}}
            else if(q.name=="MapVirtualKeyA"||q.name=="MapVirtualKeyW"){using Fn=UINT(WINAPI*)(UINT,UINT);if(p)result(reinterpret_cast<Fn>(p)(UINT(q.args[0]),UINT(q.args[1])));}
            else if(q.name=="GetKeyNameTextW"||q.name=="GetKeyNameTextA"){
                // u32c exports only the Unicode key name: the ANSI form converts it to the ANSI code page and truncates to the buffer.
                using Fn=int(WINAPI*)(LONG,LPWSTR,int);auto name=records?GetProcAddress(records,"GetKeyNameTextW"):nullptr;
                const bool wide=q.name.back()=='W';const size_t units=q.output.size()/(wide?2:1);
                if(name&&units){
                    std::wstring key(units,L'\0');int n=reinterpret_cast<Fn>(name)(LONG(q.args[0]),key.data(),int(units));if(n<0)n=0;
                    if(wide){memcpy(q.output.data(),key.data(),size_t(n)*2);result(n);}
                    else{
                        const int need=n?WideCharToMultiByte(CP_ACP,0,key.c_str(),n,nullptr,0,nullptr,nullptr):0;std::string text(size_t(need>0?need:0),'\0');
                        if(need>0)WideCharToMultiByte(CP_ACP,0,key.c_str(),n,text.data(),need,nullptr,nullptr);
                        const size_t kept=std::min(text.size(),units-1);memcpy(q.output.data(),text.data(),kept);result(kept);
                    }
                }
            }
            // RawInput belongs to u32c, which owns the live CoreWindow keyboard/mouse feed and the XInput pads as HID
            // devices (uwph_u32c_raw_key, uwph_u32c_raw_mouse, RIDEV_NOLEGACY). The guest sends Win64 layouts; a call's
            // in/out count or size is q.args[...] and comes back updated, and a failure reports GetLastError in q.last_error.
            // RIDI_DEVICENAME sizes are bytes for the W export as well; the guest converts them to characters.
            else if(q.name=="RegisterRawInputDevices"){
                using Fn=BOOL(WINAPI*)(const void*,UINT,UINT);
                if(p){
                    if(q.input.size()!=size_t(q.args[0])*size_t(q.args[1])){q.last_error=ERROR_INVALID_PARAMETER;result(0);}
                    else{SetLastError(ERROR_SUCCESS);const BOOL ok=reinterpret_cast<Fn>(p)(q.input.data(),UINT(q.args[0]),UINT(q.args[1]));q.last_error=ok?0:GetLastError();result(ok);}
                }
            }
            else if(q.name=="GetRegisteredRawInputDevices"||q.name=="GetRawInputDeviceList"){
                // Registered devices: args = {count, hasBuffer, size}. Device list: args = {hasBuffer, count, size}.
                using Fn=UINT(WINAPI*)(void*,PUINT,UINT);
                const size_t count_at=q.name=="GetRegisteredRawInputDevices"?0:1,flag_at=1-count_at;
                if(p){
                    UINT n=UINT(q.args[count_at]);uint8_t none=0;
                    void* data=q.args[flag_at]?(q.output.empty()?static_cast<void*>(&none):static_cast<void*>(q.output.data())):nullptr;
                    SetLastError(ERROR_SUCCESS);const UINT r=reinterpret_cast<Fn>(p)(data,&n,UINT(q.args[2]));
                    q.args[count_at]=n;q.last_error=r==UINT(-1)?GetLastError():0;result(r);
                }
            }
            else if(q.name=="GetRawInputData"){
                using Fn=UINT(WINAPI*)(HANDLE,UINT,LPVOID,PUINT,UINT);
                if(p){
                    UINT sz=UINT(q.args[3]);LPVOID data=q.args[2]&&!q.output.empty()?q.output.data():nullptr;
                    SetLastError(ERROR_SUCCESS);const UINT r=reinterpret_cast<Fn>(p)((HANDLE)q.args[0],UINT(q.args[1]),data,&sz,UINT(q.args[4]));
                    q.args[3]=sz;q.last_error=r==UINT(-1)?GetLastError():0;result(r);
                }
            }
            else if(q.name=="GetRawInputBuffer"){
                // args = {hasBuffer, size, headerSize}; a buffer of size 0 only probes and never consumes a packet.
                using Fn=INT(WINAPI*)(LPVOID,PUINT,UINT);
                if(p){
                    UINT sz=UINT(q.args[1]);uint8_t none=0;
                    LPVOID data=q.args[0]?(q.output.empty()?static_cast<LPVOID>(&none):static_cast<LPVOID>(q.output.data())):nullptr;
                    SetLastError(ERROR_SUCCESS);const INT r=reinterpret_cast<Fn>(p)(data,&sz,UINT(q.args[2]));
                    q.args[1]=sz;q.last_error=r<0?GetLastError():0;result(r);
                }
            }
            else if(q.name=="GetRawInputDeviceInfoW"||q.name=="GetRawInputDeviceInfoA"){
                using Fn=UINT(WINAPI*)(HANDLE,UINT,LPVOID,PUINT);
                if(p){
                    UINT sz=UINT(q.args[3]);LPVOID data=q.args[2]&&!q.output.empty()?q.output.data():nullptr;
                    SetLastError(ERROR_SUCCESS);const UINT r=reinterpret_cast<Fn>(p)((HANDLE)q.args[0],UINT(q.args[1]),data,&sz);
                    q.args[3]=sz;q.last_error=r==UINT(-1)?GetLastError():0;result(r);
                }
            }
        };
        auto proc=[map=bindings.map_mesa,gl_export=bindings.gl_export](const char* name)->uintptr_t {
            map();
            uintptr_t p=gl_export(name);
            if(!p){using GetProc=PROC(WINAPI*)(LPCSTR);auto get=reinterpret_cast<GetProc>(gl_export("wglGetProcAddress"));if(get)p=reinterpret_cast<uintptr_t>(get(name));}
            if(p) SetLastError(ERROR_SUCCESS); // a failed GetProcAddress before the wgl fallback must not leak into the guest
            return p;
        };
        auto gl_errors=std::make_shared<x86::GlErrorQueue>();
        host.gl_call=[proc,gl_errors](x86::Host::GlCall& q) {
            SetLastError(ERROR_SUCCESS);
            struct ErrorCapture { x86::Host::GlCall& call; ~ErrorCapture() { call.last_error=GetLastError(); } } capture{q};
            auto missing=[&](){SetLastError(ERROR_PROC_NOT_FOUND);q.result=0;q.gap=true;};
            auto pointer=[&](const char* name){return proc(name);};
            auto float_arg=[&](size_t index){uint32_t bits=uint32_t(q.args[index]);float value=0;memcpy(&value,&bits,sizeof(value));return value;};
            if(q.name=="ChoosePixelFormat"||q.name=="SetPixelFormat"||q.name=="DescribePixelFormat"||q.name=="SwapBuffers") {
                const char* name=q.name=="ChoosePixelFormat"?"wglChoosePixelFormat":q.name=="SetPixelFormat"?"wglSetPixelFormat":q.name=="DescribePixelFormat"?"wglDescribePixelFormat":"wglSwapBuffers";
                auto p=pointer(name);if(!p){missing();return;}
                if(q.name=="ChoosePixelFormat"){using Fn=int(WINAPI*)(HDC,const PIXELFORMATDESCRIPTOR*);PIXELFORMATDESCRIPTOR d{};if(q.input.size()!=sizeof(d)){missing();return;}memcpy(&d,q.input.data(),sizeof(d));q.result=reinterpret_cast<Fn>(p)(reinterpret_cast<HDC>(q.args[0]),&d);}
                else if(q.name=="SetPixelFormat"){using Fn=BOOL(WINAPI*)(HDC,int,const PIXELFORMATDESCRIPTOR*);PIXELFORMATDESCRIPTOR d{};if(q.input.size()!=sizeof(d)){missing();return;}memcpy(&d,q.input.data(),sizeof(d));q.result=reinterpret_cast<Fn>(p)(reinterpret_cast<HDC>(q.args[0]),int(q.args[1]),&d);}
                else if(q.name=="DescribePixelFormat"){using Fn=int(WINAPI*)(HDC,int,UINT,PIXELFORMATDESCRIPTOR*);PIXELFORMATDESCRIPTOR d{};q.result=reinterpret_cast<Fn>(p)(reinterpret_cast<HDC>(q.args[0]),int(q.args[1]),UINT(q.output.size()),q.output.empty()?nullptr:&d);if(q.result&&!q.output.empty())memcpy(q.output.data(),&d,q.output.size());}
                else {using Fn=BOOL(WINAPI*)(HDC);q.result=reinterpret_cast<Fn>(p)(reinterpret_cast<HDC>(q.args[0]));}return;
            }
            if(q.name=="wglCreateContext"){using Fn=HGLRC(WINAPI*)(HDC);auto p=pointer(q.name.c_str());q.result=p?reinterpret_cast<uintptr_t>(reinterpret_cast<Fn>(p)(reinterpret_cast<HDC>(q.args[0]))):0;return;}
            auto cur_ctx=[&]()->uintptr_t{
                using Fn=HGLRC(WINAPI*)();auto p=pointer("wglGetCurrentContext");
                return p?reinterpret_cast<uintptr_t>(reinterpret_cast<Fn>(p)()):0;
            };
            if(q.name=="wglDeleteContext"){using Fn=BOOL(WINAPI*)(HGLRC);auto p=pointer(q.name.c_str());q.result=p&&reinterpret_cast<Fn>(p)(reinterpret_cast<HGLRC>(q.args[0]));if(q.result)gl_errors->erase(uintptr_t(q.args[0]));return;}
            if(q.name=="wglMakeCurrent"){using Fn=BOOL(WINAPI*)(HDC,HGLRC);auto p=pointer(q.name.c_str());q.result=p&&reinterpret_cast<Fn>(p)(reinterpret_cast<HDC>(q.args[0]),reinterpret_cast<HGLRC>(q.args[1]));return;}
            if(q.name=="wglGetCurrentContext"){using Fn=HGLRC(WINAPI*)();auto p=pointer(q.name.c_str());q.result=p?reinterpret_cast<uintptr_t>(reinterpret_cast<Fn>(p)()):0;return;}
            if(q.name=="wglGetCurrentDC"){using Fn=HDC(WINAPI*)();auto p=pointer(q.name.c_str());q.result=p?reinterpret_cast<uintptr_t>(reinterpret_cast<Fn>(p)()):0;return;}
            if(q.name=="wglSwapIntervalEXT"){using Fn=BOOL(WINAPI*)(int);auto p=pointer(q.name.c_str());if(!p){missing();return;}q.result=reinterpret_cast<Fn>(p)(int(q.args[0]));return;}
            if(q.name=="wglGetSwapIntervalEXT"){using Fn=int(WINAPI*)();auto p=pointer(q.name.c_str());if(!p){missing();return;}q.result=uintptr_t(reinterpret_cast<Fn>(p)());return;}
            if(q.name=="wglGetExtensionsStringARB"||q.name=="wglGetExtensionsStringEXT"){
                auto p=pointer(q.name.c_str());if(!p){missing();return;}
                const char* s=q.name=="wglGetExtensionsStringARB"
                    ?reinterpret_cast<const char*(WINAPI*)(HDC)>(p)(reinterpret_cast<HDC>(q.args[0]))
                    :reinterpret_cast<const char*(WINAPI*)()>(p)();
                if(!s){q.result=0;return;}
                size_t n=0;while(n<(1u<<20)&&s[n])++n;
                if(n==(1u<<20)){missing();return;}
                q.output.assign(reinterpret_cast<const uint8_t*>(s),reinterpret_cast<const uint8_t*>(s)+n+1);
                q.result=1;return;
            }
            if(q.name=="glClearColor"){using Fn=void(APIENTRY*)(float,float,float,float);auto p=pointer(q.name.c_str());if(p)reinterpret_cast<Fn>(p)(float_arg(0),float_arg(1),float_arg(2),float_arg(3));else missing();return;}
            if(q.name=="glClear"){using Fn=void(APIENTRY*)(unsigned);auto p=pointer(q.name.c_str());if(p)reinterpret_cast<Fn>(p)(unsigned(q.args[0]));else missing();return;}
            if(q.name=="glViewport"){using Fn=void(APIENTRY*)(int,int,int,int);auto p=pointer(q.name.c_str());if(p)reinterpret_cast<Fn>(p)(int(q.args[0]),int(q.args[1]),int(q.args[2]),int(q.args[3]));else missing();return;}
            if(q.name=="glEnableClientState"){using Fn=void(APIENTRY*)(unsigned);auto p=pointer(q.name.c_str());if(p)reinterpret_cast<Fn>(p)(unsigned(q.args[0]));else missing();return;}
            if(q.name=="glBindBuffer"||q.name=="glBindBufferARB"){
                using Fn=void(APIENTRY*)(unsigned,unsigned);
                auto p=pointer(q.name.c_str());if(!p)p=pointer(q.name=="glBindBufferARB"?"glBindBuffer":"glBindBufferARB");
                auto gi=pointer("glGetIntegerv");
                if(!p||!gi||q.args.size()<2){missing();return;}
                const unsigned target=unsigned(q.args[0]),expected=unsigned(q.args[1]);
                reinterpret_cast<Fn>(p)(target,expected);
                auto get_int=reinterpret_cast<void(APIENTRY*)(unsigned,int*)>(gi);
                if(!x86::gl_verify_host_binding(get_int,x86::gl_buffer_binding_pname(target),expected)){q.rejected=true;q.result=0;}
                return;
            }
            if(q.name=="glVertexPointer"){using Fn=void(APIENTRY*)(int,unsigned,int,const void*);auto p=pointer(q.name.c_str());if(p)reinterpret_cast<Fn>(p)(int(q.args[0]),unsigned(q.args[1]),int(q.args[2]),reinterpret_cast<const void*>(uintptr_t(q.args[3])));else missing();return;}
            if(q.name=="glDrawArrays"){using Vertex=void(APIENTRY*)(int,unsigned,int,const void*);using Draw=void(APIENTRY*)(unsigned,int,int);auto vp=pointer("glVertexPointer"),dp=pointer(q.name.c_str());if(!dp){missing();return;}if(!q.input.empty()){if(!vp){missing();return;}reinterpret_cast<Vertex>(vp)(int(q.args[3]),unsigned(q.args[4]),0,q.input.data());}reinterpret_cast<Draw>(dp)(unsigned(q.args[0]),int(q.args[1]),int(q.args[2]));return;}
            if(q.name=="x86GlDrawElementsClient"){using Vertex=void(APIENTRY*)(int,unsigned,int,const void*);using Draw=void(APIENTRY*)(unsigned,int,int);auto vp=pointer("glVertexPointer"),dp=pointer("glDrawArrays");if(!vp||!dp){missing();return;}reinterpret_cast<Vertex>(vp)(int(q.args[2]),unsigned(q.args[3]),0,q.input.data());reinterpret_cast<Draw>(dp)(unsigned(q.args[0]),0,int(q.args[1]));return;}
            if(q.name=="glDrawElements"){using Fn=void(APIENTRY*)(unsigned,int,unsigned,const void*);auto p=pointer(q.name.c_str());if(p)reinterpret_cast<Fn>(p)(unsigned(q.args[0]),int(q.args[1]),unsigned(q.args[2]),reinterpret_cast<const void*>(uintptr_t(q.args[3])));else missing();return;}
            if(q.name=="glReadPixels"){using Fn=void(APIENTRY*)(int,int,int,int,unsigned,unsigned,void*);auto p=pointer(q.name.c_str());if(p)reinterpret_cast<Fn>(p)(int(q.args[0]),int(q.args[1]),int(q.args[2]),int(q.args[3]),unsigned(q.args[4]),unsigned(q.args[5]),q.output.empty()?nullptr:q.output.data());else missing();return;}
            if(q.name=="glGetString"||q.name=="glGetStringi") {
                auto p=pointer(q.name.c_str());if(!p||q.args.size()<(q.name=="glGetStringi"?2u:1u)){missing();return;}
                const char* s=q.name=="glGetString"
                    ?reinterpret_cast<const char*(APIENTRY*)(unsigned)>(p)(unsigned(q.args[0]))
                    :reinterpret_cast<const char*(APIENTRY*)(unsigned,unsigned)>(p)(unsigned(q.args[0]),unsigned(q.args[1]));
                if(!s){q.result=0;return;}
                size_t n=0;while(n<(1u<<20)&&s[n])++n;
                if(n==(1u<<20)){missing();return;}
                q.output.assign(reinterpret_cast<const uint8_t*>(s),reinterpret_cast<const uint8_t*>(s)+n+1);
                q.result=1;return;
            }
            // Ground truth for the guest-side shadow bindings: the buffer the host really has bound to `target`
            // must be the one the guest map/unmap was resolved against, else fail closed.
            auto binding_matches=[&](unsigned target,unsigned expected){
                auto gi=pointer("glGetIntegerv");
                if(!gi||!expected)return false;
                auto get_int=reinterpret_cast<void(APIENTRY*)(unsigned,int*)>(gi);
                return x86::gl_verify_host_binding(get_int,x86::gl_buffer_binding_pname(target),expected);
            };
            if(q.name=="glVertexArrayElementBuffer") {
                auto p=pointer(q.name.c_str());auto gva=pointer("glGetVertexArrayiv");
                if(!p||!gva||q.signature==65535||q.args.size()<2){missing();return;}
                const unsigned vao=unsigned(q.args[0]),expected=unsigned(q.args[1]);
                q.result=x86::gl_call_generated(q.signature,p,q.args.data());
                auto get_va=reinterpret_cast<void(APIENTRY*)(unsigned,unsigned,int*)>(gva);
                if(!vao||!x86::gl_verify_host_binding([&](uint32_t pn,int* out){get_va(vao,pn,out);},0x8895u,expected)){q.rejected=true;q.result=0;}
                return;
            }
            if(q.name=="glBindBufferBase"||q.name=="glBindBufferBaseEXT"||q.name=="glBindBufferRange"||q.name=="glBindBufferRangeEXT"||q.name=="glBindBufferOffsetEXT"||q.name=="glBindVertexArray"||q.name=="glBindVertexArrayAPPLE") {
                // Verify the host binding via glGetIntegerv rather than glGetError so pending and newly raised
                // GL errors remain intact for the guest's own glGetError() calls.
                auto p=pointer(q.name.c_str());auto gi=pointer("glGetIntegerv");
                if(!p||!gi||q.signature==65535){missing();return;}
                const bool is_vao=q.name=="glBindVertexArray"||q.name=="glBindVertexArrayAPPLE";
                if(q.args.size()<(is_vao?1u:3u)){missing();return;}
                const unsigned target=unsigned(q.args[0]);
                const unsigned expected=unsigned(is_vao?q.args[0]:q.args[2]);
                const unsigned pname=is_vao?0x85B5u:(x86::gl_is_indexed_buffer_target(target)?x86::gl_buffer_binding_pname(target):0u);
                q.result=x86::gl_call_generated(q.signature,p,q.args.data());
                auto get_int=reinterpret_cast<void(APIENTRY*)(unsigned,int*)>(gi);
                if(!x86::gl_verify_host_binding(get_int,pname,expected)){q.rejected=true;q.result=0;}
                return;
            }
            if(q.name=="glMapBufferRange"||q.name=="glMapBuffer"||q.name=="glMapBufferARB") {
                using GetSize=void(APIENTRY*)(unsigned,unsigned,int*);using GetData=void(APIENTRY*)(unsigned,intptr_t,intptr_t,void*);
                auto get_size=pointer("glGetBufferParameteriv");if(!get_size)get_size=pointer("glGetBufferParameterivARB");
                auto get_data=pointer("glGetBufferSubData");if(!get_data)get_data=pointer("glGetBufferSubDataARB");
                if(!get_size||!get_data||!binding_matches(unsigned(q.args[0]),q.buffer)){missing();return;}
                int size=q.name=="glMapBufferRange"?int(q.args[2]):0;
                if(q.name=="glMapBuffer"||q.name=="glMapBufferARB"){reinterpret_cast<GetSize>(get_size)(unsigned(q.args[0]),0x8764,&size);if(size<=0||size>(1<<26)){missing();return;}}
                if(size<=0||size>(1<<26)){missing();return;}q.output.resize(size);
                intptr_t offset=q.name=="glMapBufferRange"?intptr_t(int32_t(q.args[1])):0;
                reinterpret_cast<GetData>(get_data)(unsigned(q.args[0]),offset,size,q.output.data());return;
            }
            if(q.name=="x86GlUnmapBuffer") {
                using PutData=void(APIENTRY*)(unsigned,intptr_t,intptr_t,const void*);
                using GetErr=unsigned(APIENTRY*)();
                auto put=pointer("glBufferSubData");if(!put)put=pointer("glBufferSubDataARB");
                auto get_err=pointer("glGetError");
                if(!pointer("glGetIntegerv")||(!q.input.empty()&&(!put||!get_err))){missing();return;}
                if(!binding_matches(unsigned(q.args[0]),q.buffer)){q.rejected=true;q.result=0;return;}
                if(!q.input.empty()) {
                    auto err_fn=reinterpret_cast<GetErr>(get_err);
                    gl_errors->stash(cur_ctx(),err_fn);
                    reinterpret_cast<PutData>(put)(unsigned(q.args[0]),intptr_t(q.args[1]),intptr_t(q.input.size()),q.input.data());
                    if(err_fn()!=0){q.result=0;return;}
                }
                q.result=1;return; // GL_TRUE: glMapBuffer never host-mapped the buffer, so the copy-back above is the whole unmap
            }
            if(q.name=="glGetError"){using Fn=unsigned(APIENTRY*)();auto p=pointer(q.name.c_str());q.result=p?gl_errors->pop(cur_ctx(),reinterpret_cast<Fn>(p)):0;return;}
            if(q.name=="glTexImage2D"){using Fn=void(APIENTRY*)(unsigned,int,int,int,int,int,unsigned,unsigned,const void*);auto p=pointer(q.name.c_str());if(!p){missing();return;}reinterpret_cast<Fn>(p)(unsigned(q.args[0]),int(q.args[1]),int(q.args[2]),int(q.args[3]),int(q.args[4]),int(q.args[5]),unsigned(q.args[6]),unsigned(q.args[7]),q.input.empty()?nullptr:q.input.data());return;}
            if(q.name=="glCreateShader"){using Fn=unsigned(APIENTRY*)(unsigned);auto p=pointer(q.name.c_str());if(p)q.result=reinterpret_cast<Fn>(p)(unsigned(q.args[0]));else missing();return;}
            if(q.name=="glShaderSource"){using Fn=void(APIENTRY*)(unsigned,int,const char*const*,const int*);auto p=pointer(q.name.c_str());if(!p||q.shader_sources.empty()){missing();return;}std::vector<const char*> sources; sources.reserve(q.shader_sources.size());for(const auto& source:q.shader_sources)sources.push_back(reinterpret_cast<const char*>(source.data()));const int* lengths=q.shader_lengths.empty()?nullptr:q.shader_lengths.data();reinterpret_cast<Fn>(p)(unsigned(q.args[0]),int(sources.size()),sources.data(),lengths);return;}
            if(q.name=="glCompileShader"){using Fn=void(APIENTRY*)(unsigned);auto p=pointer(q.name.c_str());if(p)reinterpret_cast<Fn>(p)(unsigned(q.args[0]));else missing();return;}
            if(q.name=="glGetIntegerv"||q.name=="glGetFloatv"){auto p=pointer(q.name.c_str());if(!p||q.output.empty()){missing();return;}q.args[1]=reinterpret_cast<uintptr_t>(q.output.data());q.result=x86::gl_call_generated(q.signature,p,q.args.data());return;}
            if(q.name.compare(0,9,"glUniform")==0&&!q.input.empty()){auto p=pointer(q.name.c_str());if(!p){missing();return;}size_t pointer_arg=q.name.find("Matrix")!=std::string::npos?3u:2u;q.args[pointer_arg]=reinterpret_cast<uintptr_t>(q.input.data());q.result=x86::gl_call_generated(q.signature,p,q.args.data());return;}
            if(q.signature!=65535&&q.return_kind!=x86::GlReturnKind::Pointer){auto p=pointer(q.name.c_str());if(!p){missing();return;}q.result=x86::gl_call_generated(q.signature,p,q.args.empty()?nullptr:q.args.data());return;}
            missing();
        };
        host.xinput_call=[](x86::Host::XInputCall& request) {
            using Kind=x86::Host::XInputCall::Kind;
            switch(request.kind) {
            case Kind::GetState: {
                XINPUT_STATE state{};request.result=xinput_core::get_state(request.index,&state);
                if(!request.result){const auto* bytes=reinterpret_cast<const uint8_t*>(&state);request.output.assign(bytes,bytes+sizeof(state));}
                break;
            }
            case Kind::GetStateEx: {
                if(request.index>=xinput_core::slots.size()){request.result=ERROR_DEVICE_NOT_CONNECTED;break;}
                std::lock_guard<std::mutex> lock(xinput_core::mutex);
                const auto& slot=xinput_core::slots[request.index];
                if(!slot.connected){request.result=ERROR_DEVICE_NOT_CONNECTED;break;}
                const auto* bytes=reinterpret_cast<const uint8_t*>(&slot.state);request.output.assign(bytes,bytes+sizeof(slot.state));request.result=ERROR_SUCCESS;
                break;
            }
            case Kind::SetState: {
                if(request.input.size()!=sizeof(XINPUT_VIBRATION)){request.result=ERROR_INVALID_PARAMETER;break;}
                XINPUT_VIBRATION vibration{};memcpy(&vibration,request.input.data(),sizeof(vibration));
                request.result=xinput_core::set_state(request.index,&vibration);break;
            }
            case Kind::GetCapabilities: {
                XINPUT_CAPABILITIES capabilities{};request.result=xinput_core::capabilities(request.index,request.flags,&capabilities);
                if(!request.result){const auto* bytes=reinterpret_cast<const uint8_t*>(&capabilities);request.output.assign(bytes,bytes+sizeof(capabilities));}
                break;
            }
            case Kind::GetCapabilitiesEx: {
                // XINPUT_CAPABILITIESEX is 32 bytes: XINPUT_CAPABILITIES, then VendorId, ProductId, VersionNumber, unk1 and unk2.
                // The emulated pad has no hardware identity, so the trailing 12 bytes stay zero.
                XINPUT_CAPABILITIES capabilities{};request.result=xinput_core::capabilities(request.index,request.flags,&capabilities);
                if(!request.result){const auto* bytes=reinterpret_cast<const uint8_t*>(&capabilities);request.output.assign(bytes,bytes+sizeof(capabilities));request.output.resize(32,0);}
                break;
            }
            case Kind::Enable:xinput_core::enable(BOOL(request.flags));request.result=ERROR_SUCCESS;break;
            case Kind::GetBatteryInformation: {
                XINPUT_BATTERY_INFORMATION battery{};request.result=xinput_core::battery(request.index,BYTE(request.device_type),&battery);
                if(!request.result){const auto* bytes=reinterpret_cast<const uint8_t*>(&battery);request.output.assign(bytes,bytes+sizeof(battery));}
                break;
            }
            case Kind::GetKeystroke: {
                XINPUT_STATE state{};request.result=xinput_core::get_state(request.index,&state);
                if(!request.result)request.result=ERROR_EMPTY;
                break;
            }
            }
        };
}

std::string to_utf8(const std::wstring& text) {
    if(text.empty())return {};
    const int bytes=WideCharToMultiByte(CP_UTF8,0,text.c_str(),int(text.size()),nullptr,0,nullptr,nullptr);
    if(bytes<=0)return {};
    std::string out(size_t(bytes),'\0');
    WideCharToMultiByte(CP_UTF8,0,text.c_str(),int(text.size()),out.data(),bytes,nullptr,nullptr);
    return out;
}

// A DLL the x86 session may load for a managed game: one the app-local policy allows (or the game's own steam_api.dll),
// a regular file directly in exe_dir with no reparse point, and a native PE32 image for i386. Anything else (x64,
// managed, system, missing) stays with Mono.
bool is_app_local_pe32(const std::wstring& exe_dir,const std::string& key) {
    if(!mono_pinvoke_probe::is_bridgeable_dll_key(key,!x86::app_local_dll_path(key).empty()))return false;
    for(char c:key)if(static_cast<unsigned char>(c)<0x20||static_cast<unsigned char>(c)>=0x80)return false;
    const std::wstring path=exe_dir+L"\\"+std::wstring(key.begin(),key.end());
    WIN32_FILE_ATTRIBUTE_DATA attributes{};
    if(!GetFileAttributesExW(path.c_str(),GetFileExInfoStandard,&attributes))return false;
    if(attributes.dwFileAttributes&(FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_DIRECTORY))return false;
    FILE* f=nullptr;
    if(_wfopen_s(&f,path.c_str(),L"rb")!=0||!f)return false;
    std::vector<uint8_t> head(64*1024);
    const size_t got=fread(head.data(),1,head.size(),f);
    fclose(f);
    return mono_pinvoke_probe::is_native_pe32_i386(head.data(),got);
}
} // namespace

bool has_app_local_pe32_dll(const std::wstring& exe_dir) {
    if(exe_dir.empty())return false;
    WIN32_FIND_DATAW found{};
    HANDLE find=FindFirstFileExW((exe_dir+L"\\*.dll").c_str(),FindExInfoBasic,&found,FindExSearchNameMatch,nullptr,0);
    if(find==INVALID_HANDLE_VALUE)return false;
    bool any=false;
    do {
        if(found.dwFileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT))continue;
        std::string key;
        for(const wchar_t* p=found.cFileName;*p;++p) {
            if(*p<0x20||*p>=0x80){key.clear();break;}
            key+=static_cast<char>(*p>=L'A'&&*p<=L'Z'?*p+(L'a'-L'A'):*p);
        }
        any=!key.empty()&&is_app_local_pe32(exe_dir,key);
    } while(!any&&FindNextFileW(find,&found));
    FindClose(find);
    return any;
}

struct ManagedPInvokeBridge::Impl {
    ManagedBridgeConfig config;
    std::mutex mutex;
    mono_implmap::SignatureCatalog catalog;
    mono_implmap::MetadataApi api{};
    bool api_ready=false,session_failed=false,stopped=false;
    // The pool calls into the session, so it is declared after it and destroyed first.
    std::unique_ptr<x86::LibrarySession> session;
    std::unique_ptr<mono_pinvoke_x86::ThunkPool> pool;
    std::map<std::string,uint32_t> bases;
    std::set<std::string> noted,skipped; // skipped: keys already found not to be native PE32 files, so repeats cost no file I/O

    explicit Impl(const ManagedBridgeConfig& c):config(c) {}
    void say(const std::string& text) const { if(config.log)config.log(text.c_str()); }
    void note_once(const std::string& text) { if(noted.insert(text).second)say(text); }

    // Starts the x86 session and its thunk pool on the first request. Callers hold the mutex.
    bool start_session() {
        if(session)return true;
        if(session_failed||stopped)return false;
        if(!config.bindings.load_packaged) {
            session_failed=true;
            say("mono pinvoke x86: launcher bindings unavailable; wrong-arch P/Invoke is off");
            return false;
        }
        x86::LibraryOptions options;
        const size_t slash=config.exe_path.find_last_of(L"\\/");
        options.exe_name=to_utf8(slash==std::wstring::npos?config.exe_path:config.exe_path.substr(slash+1));
        options.dll_source=make_dll_source(config.exe_dir,config.package_dir,config.provider_dir,config.steam_provider,config.steamstub,config.log);
        options.tee=config.tee;
        options.configure_host=[bindings=config.bindings,exe_dir=config.exe_dir,log=config.log](x86::Host& host){configure_host(host,bindings,exe_dir,log);};
        options.destructive_file_guard=config.file_guard;
        options.dbt_requested=config.dbt;
        options.trace_fault_context=config.trace;
        auto created=std::make_unique<x86::LibrarySession>(options);
        if(!created->ready()||created->broken()) {
            say("mono pinvoke x86: library session failed to start: "+created->last_error());
            created->shutdown();
            session_failed=true;
            return false;
        }
        auto made=std::make_unique<mono_pinvoke_x86::ThunkPool>(mono_pinvoke_probe::make_library_backend(*created,
            [log=config.log](const std::string& text){if(log)log(text.c_str());}));
        if(!made->activate()) {
            created->shutdown();
            session_failed=true;
            return false;
        }
        session=std::move(created);
        pool=std::move(made);
        return true;
    }

    // The guest base of an app-local PE32 DLL, loading it on first use. 0 means Mono's own loader should handle it.
    uint32_t load(const std::string& key) {
        const auto known=bases.find(key);
        if(known!=bases.end())return known->second;
        if(skipped.count(key))return 0;
        if(!is_app_local_pe32(config.exe_dir,key)) {
            skipped.insert(key);
            return 0;
        }
        if(!start_session())return 0;
        const uint32_t base=session->load_dll(key);
        if(!base) {
            note_once("mono pinvoke x86: "+key+" could not be loaded by the x86 session");
            return 0;
        }
        bases[key]=base;
        char text[96];
        snprintf(text,sizeof text," -> x86 session base 0x%08x",base);
        say("mono pinvoke: "+key+text);
        return base;
    }

    void stop() noexcept {
        try {
            mono_pinvoke_x86::ThunkPool* active_pool=nullptr;
            x86::LibrarySession* active_session=nullptr;
            {
                std::lock_guard<std::mutex> lock(mutex);
                stopped=true;
                active_pool=pool.get();
                active_session=session.get();
            }
            // Thunks stop first, so no late managed call reaches a session that is shutting down.
            if(active_pool)active_pool->deactivate();
            if(active_session)active_session->shutdown();
        } catch(...) {}
    }
};

ManagedPInvokeBridge::ManagedPInvokeBridge(const ManagedBridgeConfig& config):impl_(std::make_unique<Impl>(config)) {}
ManagedPInvokeBridge::~ManagedPInvokeBridge() { shutdown(); }

void ManagedPInvokeBridge::shutdown() noexcept { if(impl_)impl_->stop(); }

void ManagedPInvokeBridge::on_assembly_loaded(void* assembly,const std::function<void*(const char*)>& symbol) {
    try {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        Impl& s=*impl_;
        if(s.stopped)return;
        mono_implmap::MetadataApi api;
        if(!mono_implmap::bind_metadata_api(symbol,api)) {
            s.say("mono pinvoke x86: Mono metadata API is incomplete; wrong-arch P/Invoke is off");
            return;
        }
        s.api=api;
        s.api_ready=true;
        size_t added=s.catalog.collect_assembly(api,assembly);
        added+=s.catalog.collect_loaded_assemblies(api);
        if(added)s.say("mono pinvoke x86: "+std::to_string(added)+" P/Invoke declaration(s) collected");
    } catch(...) {}
}

void* ManagedPInvokeBridge::resolve(const char* library,const char* symbol) {
    try {
        if(!library)return nullptr;
        const std::string key=mono_implmap::normalize_module_key(library);
        if(key.empty())return nullptr;
        std::lock_guard<std::mutex> lock(impl_->mutex);
        Impl& s=*impl_;
        if(s.stopped)return nullptr;
        const uint32_t base=s.load(key);
        if(!base)return nullptr;
        if(!symbol)return reinterpret_cast<void*>(uintptr_t(base));
        const std::string name(symbol);
        const uint32_t proc=s.session->get_proc_address(base,name);
        if(!proc) {
            s.note_once("mono pinvoke x86: "+key+"!"+name+" export not found");
            return nullptr;
        }
        const mono_implmap::SignatureEntry* entry=s.catalog.find(key,name);
        if(!entry&&s.api_ready) {
            // A managed assembly that loaded after the entry assembly may be the one that declares the import.
            s.catalog.collect_loaded_assemblies(s.api);
            entry=s.catalog.find(key,name);
        }
        if(!entry||!entry->ok) {
            s.note_once("mono pinvoke x86: "+key+"!"+name+" unsupported signature ("+
                        (entry?entry->reason:std::string("no P/Invoke declaration found"))+")");
            return nullptr;
        }
        size_t slot=0;
        const auto thunk=s.pool->bind(key,name,proc,entry->sig,&slot);
        if(!thunk)return nullptr;
        s.say("mono pinvoke: "+key+"!"+name+" -> x86 bridge slot "+std::to_string(slot));
        return reinterpret_cast<void*>(thunk);
    } catch(...) {
        return nullptr;
    }
}

void clear_steam_staging() {
    x86::set_steam_client_registry(0,"");
    x86::clear_staged_module_paths();
}

bool stage_provider_modules(const std::wstring& provider_dir,bool steamstub,uint32_t account,uint32_t appid) {
    const std::wstring primary=provider_dir+(steamstub?L"\\steamclient.dll":L"\\steam_api.dll");
    if(GetFileAttributesW(primary.c_str())==INVALID_FILE_ATTRIBUTES)return false;
    // A staged steamclient.dll is served and answers ActiveProcess, with or without a .bind section.
    const std::wstring client=provider_dir+L"\\steamclient.dll";
    if(GetFileAttributesW(client.c_str())!=INVALID_FILE_ATTRIBUTES) {
        x86::set_staged_module_path("steamclient.dll",to_utf8(client));
        x86::set_steam_client_registry(account,to_utf8(client),appid);
    }
    x86::set_staged_module_path(steamstub?"steamclient.dll":"steam_api.dll",to_utf8(primary));
    return true;
}

x86::PlayResult run_game(const std::wstring& path, const std::wstring& cwd, const std::string& cmdline,
                         const std::wstring& exe_dir, const std::wstring& package_dir, const std::wstring& provider_dir,
                         bool steam_provider, bool steamstub, bool trace, bool dbt,
                         const Bindings& bindings, void (*log)(const char*), const Output& tee,
                         const Observer& loaded, const Observer& imports, const FileGuard& file_guard) {
    x86::DllSource dllSource=make_dll_source(exe_dir,package_dir,provider_dir,steam_provider,steamstub,log);
    x86::DllLoadObserver donorGaps=make_donor_gaps(log);
    auto configure=[&bindings,&exe_dir,log](x86::Host& host) { configure_host(host,bindings,exe_dir,log); };
    return x86::run(path,cwd,cmdline,tee,loaded,x86::kGuestRunCap,dllSource,trace,imports,donorGaps,configure,file_guard,dbt);
}

x86::PlayResult run_fixture(const std::wstring& path, const std::string& cmdline, const Output& tee) {
    return x86::run(path, std::wstring(), cmdline, tee, nullptr, x86::kGuestRunCap);
}

bool dbt_selftest() {
    bool pass = false;
    try {
        const std::vector<uint8_t> code = {0xB8, 42, 0, 0, 0};
        auto translated = x86::dbt::runtime_translate(code, 0x10000);
        x86::dbt::Executable executable(translated);
        x86::dbt::RuntimeState state;
        state.eip = 0x10000;
        pass = executable(state) == 0x10005 && state.reg[0] == 42 && state.eip == 0x10005;
    } catch (...) { pass = false; }
    return pass;
}
#endif
} // namespace x86_host
