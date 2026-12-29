#pragma once
#include <algorithm>
#include <dxgi1_6.h>
// Shared native factory adapter; the owner validates every guest HWND.
namespace corewindow_dxgi {
// The console exposes no DXGI outputs to apps, so Unity's Screen.resolutions
// stayed empty and a game indexing it (Megabonk's resolution 0) failed during
// startup. Adapters handed out by this factory therefore report one virtual
// output for the CoreWindow display when the real adapter has none (off-device
// hosts keep their real outputs). It only describes the window's display mode;
// it cannot take ownership, change gamma or present by itself.
// {6c3b2c71-5c3d-4d1e-9b0e-6e7a1f2d0a11}: private query returning the real adapter.
static const GUID realAdapterId={0x6c3b2c71,0x5c3d,0x4d1e,{0x9b,0x0e,0x6e,0x7a,0x1f,0x2d,0x0a,0x11}};
struct Output final : IDXGIOutput {
    ULONG refs=1; IDXGIAdapter* parent; UINT width, height;
    Output(IDXGIAdapter* a,UINT w,UINT h):parent(a),width(w),height(h){parent->AddRef();}
    ~Output(){parent->Release();}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id,void** out) override {
        if(!out)return E_POINTER;*out=nullptr;
        if(id==__uuidof(IUnknown)||id==__uuidof(IDXGIObject)||id==__uuidof(IDXGIOutput)){*out=static_cast<IDXGIOutput*>(this);AddRef();return S_OK;}
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return InterlockedIncrement(&refs); }
    ULONG STDMETHODCALLTYPE Release() override { ULONG n=InterlockedDecrement(&refs); if(!n) delete this; return n; }
    HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID,UINT,const void*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE SetPrivateDataInterface(REFGUID,const IUnknown*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID,UINT* n,void*) override { if(n)*n=0; return DXGI_ERROR_NOT_FOUND; }
    HRESULT STDMETHODCALLTYPE GetParent(REFIID id,void** out) override { return parent->QueryInterface(id,out); }
    HRESULT STDMETHODCALLTYPE GetDesc(DXGI_OUTPUT_DESC* d) override {
        if(!d)return E_INVALIDARG;
        *d={};wcscpy_s(d->DeviceName,L"\\\\.\\DISPLAY1");
        d->DesktopCoordinates={0,0,LONG(width),LONG(height)};d->AttachedToDesktop=TRUE;
        d->Rotation=DXGI_MODE_ROTATION_IDENTITY;d->Monitor=nullptr;
        return S_OK;
    }
    static bool displayable(DXGI_FORMAT f) {
        return f==DXGI_FORMAT_R8G8B8A8_UNORM||f==DXGI_FORMAT_R8G8B8A8_UNORM_SRGB||
               f==DXGI_FORMAT_B8G8R8A8_UNORM||f==DXGI_FORMAT_B8G8R8A8_UNORM_SRGB||f==DXGI_FORMAT_R10G10B10A2_UNORM;
    }
    DXGI_MODE_DESC mode(DXGI_FORMAT f) const {
        DXGI_MODE_DESC m{};m.Width=width;m.Height=height;m.RefreshRate={60,1};m.Format=f;
        m.ScanlineOrdering=DXGI_MODE_SCANLINE_ORDER_PROGRESSIVE;m.Scaling=DXGI_MODE_SCALING_UNSPECIFIED;return m;
    }
    HRESULT STDMETHODCALLTYPE GetDisplayModeList(DXGI_FORMAT f,UINT,UINT* count,DXGI_MODE_DESC* modes) override {
        if(!count)return DXGI_ERROR_INVALID_CALL;
        UINT n=displayable(f)?1:0;
        if(!modes){*count=n;return S_OK;}
        if(*count<n){*count=n;return DXGI_ERROR_MORE_DATA;}
        if(n)modes[0]=mode(f);
        *count=n;return S_OK;
    }
    HRESULT STDMETHODCALLTYPE FindClosestMatchingMode(const DXGI_MODE_DESC* want,DXGI_MODE_DESC* closest,IUnknown*) override {
        if(!want||!closest)return DXGI_ERROR_INVALID_CALL;
        *closest=mode(displayable(want->Format)?want->Format:DXGI_FORMAT_B8G8R8A8_UNORM);return S_OK;
    }
    HRESULT STDMETHODCALLTYPE WaitForVBlank() override { Sleep(16); return S_OK; }
    HRESULT STDMETHODCALLTYPE TakeOwnership(IUnknown*,BOOL) override { return DXGI_ERROR_UNSUPPORTED; }
    void STDMETHODCALLTYPE ReleaseOwnership() override {}
    HRESULT STDMETHODCALLTYPE GetGammaControlCapabilities(DXGI_GAMMA_CONTROL_CAPABILITIES*) override { return DXGI_ERROR_UNSUPPORTED; }
    HRESULT STDMETHODCALLTYPE SetGammaControl(const DXGI_GAMMA_CONTROL*) override { return DXGI_ERROR_UNSUPPORTED; }
    HRESULT STDMETHODCALLTYPE GetGammaControl(DXGI_GAMMA_CONTROL*) override { return DXGI_ERROR_UNSUPPORTED; }
    HRESULT STDMETHODCALLTYPE SetDisplaySurface(IDXGISurface*) override { return DXGI_ERROR_UNSUPPORTED; }
    HRESULT STDMETHODCALLTYPE GetDisplaySurfaceData(IDXGISurface*) override { return DXGI_ERROR_UNSUPPORTED; }
    HRESULT STDMETHODCALLTYPE GetFrameStatistics(DXGI_FRAME_STATISTICS*) override { return DXGI_ERROR_FRAME_STATISTICS_DISJOINT; }
};
// IDXGIAdapter1..4 (Unity QIs IDXGIAdapter3 for video memory and enumerates
// outputs from that pointer): every level the real adapter supports is
// answered by this wrapper, forwarding to the real one; GetParent returns the
// wrapping factory, so no path leads back to an adapter without the output.
struct Adapter final : IDXGIAdapter4 {
    ULONG refs=1; IDXGIAdapter1* real; IUnknown* factory; UINT width, height;
    Adapter(IDXGIAdapter1* a,IUnknown* f,UINT w,UINT h):real(a),factory(f),width(w),height(h){if(factory)factory->AddRef();}
    ~Adapter(){real->Release();if(factory)factory->Release();}
    template<class T> T* level() const {   // the real adapter at a higher interface level, or null
        T* p=nullptr;if(FAILED(real->QueryInterface(__uuidof(T),(void**)&p)))return nullptr;p->Release();return p;
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id,void** out) override {
        if(!out)return E_POINTER;*out=nullptr;
        if(id==__uuidof(IUnknown)||id==__uuidof(IDXGIObject)||id==__uuidof(IDXGIAdapter)||id==__uuidof(IDXGIAdapter1)||
           (id==__uuidof(IDXGIAdapter2)&&level<IDXGIAdapter2>())||(id==__uuidof(IDXGIAdapter3)&&level<IDXGIAdapter3>())||
           (id==__uuidof(IDXGIAdapter4)&&level<IDXGIAdapter4>())){
            *out=static_cast<IDXGIAdapter4*>(this);AddRef();return S_OK;}
        if(id==realAdapterId){real->AddRef();*out=real;return S_OK;}
        return real->QueryInterface(id,out);
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return InterlockedIncrement(&refs); }
    ULONG STDMETHODCALLTYPE Release() override { ULONG n=InterlockedDecrement(&refs); if(!n) delete this; return n; }
    HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID a,UINT b,const void* c) override { return real->SetPrivateData(a,b,c); }
    HRESULT STDMETHODCALLTYPE SetPrivateDataInterface(REFGUID a,const IUnknown* b) override { return real->SetPrivateDataInterface(a,b); }
    HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID a,UINT* b,void* c) override { return real->GetPrivateData(a,b,c); }
    HRESULT STDMETHODCALLTYPE GetParent(REFIID a,void** b) override {
        if(!b)return E_POINTER;*b=nullptr;
        return factory?factory->QueryInterface(a,b):real->GetParent(a,b);
    }
    HRESULT STDMETHODCALLTYPE EnumOutputs(UINT index,IDXGIOutput** out) override {
        if(!out)return E_INVALIDARG;*out=nullptr;
        IDXGIOutput* first=nullptr;HRESULT hr=real->EnumOutputs(0,&first);
        if(SUCCEEDED(hr)){first->Release();return real->EnumOutputs(index,out);} // real outputs exist
        if(hr!=DXGI_ERROR_NOT_FOUND)return hr;
        if(index)return DXGI_ERROR_NOT_FOUND;
        *out=new Output(this,width,height);return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetDesc(DXGI_ADAPTER_DESC* d) override { return real->GetDesc(d); }
    HRESULT STDMETHODCALLTYPE CheckInterfaceSupport(REFGUID a,LARGE_INTEGER* b) override { return real->CheckInterfaceSupport(a,b); }
    HRESULT STDMETHODCALLTYPE GetDesc1(DXGI_ADAPTER_DESC1* d) override { return real->GetDesc1(d); }
    // Higher levels: only reachable when level<T>() succeeded in QueryInterface.
    HRESULT STDMETHODCALLTYPE GetDesc2(DXGI_ADAPTER_DESC2* d) override { auto r=level<IDXGIAdapter2>();return r?r->GetDesc2(d):E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE RegisterHardwareContentProtectionTeardownStatusEvent(HANDLE e,DWORD* c) override { auto r=level<IDXGIAdapter3>();return r?r->RegisterHardwareContentProtectionTeardownStatusEvent(e,c):E_NOTIMPL; }
    void STDMETHODCALLTYPE UnregisterHardwareContentProtectionTeardownStatus(DWORD c) override { if(auto r=level<IDXGIAdapter3>())r->UnregisterHardwareContentProtectionTeardownStatus(c); }
    HRESULT STDMETHODCALLTYPE QueryVideoMemoryInfo(UINT n,DXGI_MEMORY_SEGMENT_GROUP g,DXGI_QUERY_VIDEO_MEMORY_INFO* i) override { auto r=level<IDXGIAdapter3>();return r?r->QueryVideoMemoryInfo(n,g,i):E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE SetVideoMemoryReservation(UINT n,DXGI_MEMORY_SEGMENT_GROUP g,UINT64 v) override { auto r=level<IDXGIAdapter3>();return r?r->SetVideoMemoryReservation(n,g,v):E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE RegisterVideoMemoryBudgetChangeNotificationEvent(HANDLE e,DWORD* c) override { auto r=level<IDXGIAdapter3>();return r?r->RegisterVideoMemoryBudgetChangeNotificationEvent(e,c):E_NOTIMPL; }
    void STDMETHODCALLTYPE UnregisterVideoMemoryBudgetChangeNotification(DWORD c) override { if(auto r=level<IDXGIAdapter3>())r->UnregisterVideoMemoryBudgetChangeNotification(c); }
    HRESULT STDMETHODCALLTYPE GetDesc3(DXGI_ADAPTER_DESC3* d) override { auto r=level<IDXGIAdapter4>();return r?r->GetDesc3(d):E_NOTIMPL; }
};
// D3D11CreateDevice must receive the real adapter, not a wrapper.
inline IDXGIAdapter* real_adapter(IDXGIAdapter* a) {
    if(!a)return nullptr;IDXGIAdapter* real=nullptr;
    return SUCCEEDED(a->QueryInterface(realAdapterId,(void**)&real))?real:nullptr;
}
inline UINT outputWidth=1920, outputHeight=1080;
// One legacy DXGI_SWAP_CHAIN_DESC -> flip-model DESC1 conversion, shared by
// the factory's CreateSwapChain override and the host's
// D3D11CreateDeviceAndSwapChain route, so no rule can differ between the two
// ways a guest hands over a legacy chain. The rules are the CoreWindow
// adapter's: windowed only (a CoreWindow chain has no exclusive-fullscreen
// mode), no legacy flag beyond ALLOW_MODE_SWITCH and ALLOW_TEARING (mode
// switching concerns desktop fullscreen display modes, which a CoreWindow chain
// never has, so that bit is stripped and tearing is kept), and
// no multisampling (a resolve pass is outside this route). Legacy
// discard/sequential maps to FLIP_SEQUENTIAL, the buffer count is at least 2,
// scaling is STRETCH and alpha is ignored.
inline HRESULT legacy_swap_chain_desc1(const DXGI_SWAP_CHAIN_DESC* s,DXGI_SWAP_CHAIN_DESC1* v) {
    if(!s || !v)return DXGI_ERROR_INVALID_CALL;
    if(!s->Windowed || (s->Flags&~UINT(DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH | DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING)))return DXGI_ERROR_INVALID_CALL;
    *v={};
    v->Width=s->BufferDesc.Width;v->Height=s->BufferDesc.Height;
    v->Format=s->BufferDesc.Format;v->SampleDesc=s->SampleDesc;v->BufferUsage=s->BufferUsage;
    if(s->SampleDesc.Count!=1 || s->SampleDesc.Quality)return DXGI_ERROR_INVALID_CALL;
    v->BufferCount=std::max(2u,s->BufferCount);
    v->SwapEffect=(s->SwapEffect==DXGI_SWAP_EFFECT_DISCARD || s->SwapEffect==DXGI_SWAP_EFFECT_SEQUENTIAL)
        ? DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL : s->SwapEffect;
    v->Scaling=DXGI_SCALING_STRETCH;
    v->AlphaMode=DXGI_ALPHA_MODE_IGNORE;
    v->Flags=s->Flags&UINT(DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING);
    return S_OK;
}
using PresentSurface = HRESULT (*)(IDXGIFactory2*, IUnknown*, IUnknown*,
    const DXGI_SWAP_CHAIN_DESC1*, IDXGIOutput*, IDXGISwapChain1**);
// IDXGIFactory2..7. A D3D12 guest asks CreateDXGIFactory2 for IDXGIFactory4
// (EnumAdapterByLuid, EnumWarpAdapter) and QIs 5/6 for GPU-preference and
// feature answers; answering only up to IDXGIFactory2 made the factory call
// itself fail. Each higher level is answered only when the real factory has it,
// and the adapters it returns are wrapped like EnumAdapters1's, so no path
// leads back to an adapter without the virtual output or to a factory that
// does not know guest windows.
struct Factory final : IDXGIFactory7 {
    IDXGIFactory2* real;
    ULONG refs = 1;
    IUnknown* (*corewindow)(HWND);
    void (*report)(HRESULT);
    PresentSurface createSurface;
    // A composition swapchain is bound to a visual, not to a window, so this
    // adapter cannot map it to the CoreWindow. It is passed to the real
    // factory unchanged and its result logged separately, because a caller
    // that gets one back has a swapchain that never reaches the screen.
    void (*composition)(HRESULT);
    Factory(IDXGIFactory2* f, IUnknown* (*window)(HWND), void (*logger)(HRESULT),
            PresentSurface create = nullptr, void (*composed)(HRESULT) = nullptr)
        : real(f), corewindow(window), report(logger), createSurface(create), composition(composed) {}
    ~Factory() { real->Release(); }
    template<class T> T* level() const {   // the real factory at a higher interface level, or null
        T* p=nullptr;if(FAILED(real->QueryInterface(__uuidof(T),(void**)&p)))return nullptr;p->Release();return p;
    }
    // The same, with the reference kept: for the entries that call through it.
    template<class T> T* hold() const {
        T* p=nullptr;if(FAILED(real->QueryInterface(__uuidof(T),(void**)&p)))return nullptr;return p;
    }
    IUnknown* wrap(IDXGIAdapter1* adapter) const {
        return new Adapter(adapter, const_cast<Factory*>(this), outputWidth, outputHeight);
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (id == __uuidof(IUnknown) || id == __uuidof(IDXGIObject) || id == __uuidof(IDXGIFactory) ||
            id == __uuidof(IDXGIFactory1) || id == __uuidof(IDXGIFactory2) ||
            (id == __uuidof(IDXGIFactory3) && level<IDXGIFactory3>()) ||
            (id == __uuidof(IDXGIFactory4) && level<IDXGIFactory4>()) ||
            (id == __uuidof(IDXGIFactory5) && level<IDXGIFactory5>()) ||
            (id == __uuidof(IDXGIFactory6) && level<IDXGIFactory6>()) ||
            (id == __uuidof(IDXGIFactory7) && level<IDXGIFactory7>())) {
            *out = static_cast<IDXGIFactory7*>(this); AddRef(); return S_OK;
        }
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return InterlockedIncrement(&refs); }
    ULONG STDMETHODCALLTYPE Release() override { ULONG n = InterlockedDecrement(&refs); if (!n) delete this; return n; }
    HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID a,UINT b,const void* c) override { return real->SetPrivateData(a,b,c); }
    HRESULT STDMETHODCALLTYPE SetPrivateDataInterface(REFGUID a,const IUnknown* b) override { return real->SetPrivateDataInterface(a,b); }
    HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID a,UINT* b,void* c) override { return real->GetPrivateData(a,b,c); }
    HRESULT STDMETHODCALLTYPE GetParent(REFIID,void** p) override { if(p)*p=nullptr; return E_NOINTERFACE; }
    HRESULT STDMETHODCALLTYPE EnumAdapters(UINT a,IDXGIAdapter** b) override {
        if(!b)return E_INVALIDARG;IDXGIAdapter1* one=nullptr;HRESULT hr=EnumAdapters1(a,&one);*b=one;return hr; }
    HRESULT STDMETHODCALLTYPE MakeWindowAssociation(HWND h,UINT) override { auto c=corewindow(h); if(!c)return DXGI_ERROR_INVALID_CALL; c->Release(); return S_OK; }
    HRESULT STDMETHODCALLTYPE GetWindowAssociation(HWND* h) override { if(!h)return E_POINTER; *h=nullptr; return S_OK; }
    HRESULT STDMETHODCALLTYPE CreateSwapChain(IUnknown* d,DXGI_SWAP_CHAIN_DESC* s,IDXGISwapChain** out) override {
        if(!out)return E_POINTER; *out=nullptr;
        DXGI_SWAP_CHAIN_DESC1 v{};
        HRESULT hr=legacy_swap_chain_desc1(s,&v);
        if(FAILED(hr)){if(report)report(hr);return hr;}
        IDXGISwapChain1* chain=nullptr;
        hr=CreateSwapChainForHwnd(d,s->OutputWindow,&v,nullptr,nullptr,&chain);
        if(SUCCEEDED(hr))*out=chain;
        return hr;
    }
    HRESULT STDMETHODCALLTYPE CreateSoftwareAdapter(HMODULE a,IDXGIAdapter** b) override { return real->CreateSoftwareAdapter(a,b); }
    HRESULT STDMETHODCALLTYPE EnumAdapters1(UINT a,IDXGIAdapter1** b) override {
        if(!b)return E_INVALIDARG;*b=nullptr;IDXGIAdapter1* adapter=nullptr;HRESULT hr=real->EnumAdapters1(a,&adapter);
        if(FAILED(hr))return hr;*b=new Adapter(adapter,static_cast<IDXGIFactory2*>(this),outputWidth,outputHeight);return S_OK; }
    BOOL STDMETHODCALLTYPE IsCurrent() override { return real->IsCurrent(); }
    BOOL STDMETHODCALLTYPE IsWindowedStereoEnabled() override { return real->IsWindowedStereoEnabled(); }
    HRESULT STDMETHODCALLTYPE CreateSwapChainForHwnd(IUnknown* d,HWND h,const DXGI_SWAP_CHAIN_DESC1* s,const DXGI_SWAP_CHAIN_FULLSCREEN_DESC* f,IDXGIOutput* r,IDXGISwapChain1** out) override {
        if(!out)return E_POINTER; *out=nullptr;
        // A refusal here leaves the caller with no swapchain at all, so it is
        // reported like the result of the handoff itself: otherwise the only
        // trace of a failed presentation path is the caller's error.
        if(!s || (f && !f->Windowed)){if(report)report(DXGI_ERROR_INVALID_CALL);return DXGI_ERROR_INVALID_CALL;}
        IUnknown* c=corewindow(h);
        if(!c){if(report)report(DXGI_ERROR_INVALID_CALL);return DXGI_ERROR_INVALID_CALL;}
        HRESULT hr=createSurface ? createSurface(real,d,c,s,r,out)
            : real->CreateSwapChainForCoreWindow(d,c,s,r,out); c->Release();
        if(report)report(hr); return hr;
    }
    HRESULT STDMETHODCALLTYPE CreateSwapChainForCoreWindow(IUnknown* a,IUnknown* b,const DXGI_SWAP_CHAIN_DESC1* c,IDXGIOutput* d,IDXGISwapChain1** e) override { return real->CreateSwapChainForCoreWindow(a,b,c,d,e); }
    HRESULT STDMETHODCALLTYPE GetSharedResourceAdapterLuid(HANDLE a,LUID* b) override { return real->GetSharedResourceAdapterLuid(a,b); }
    HRESULT STDMETHODCALLTYPE RegisterStereoStatusWindow(HWND,UINT,DWORD*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE RegisterStereoStatusEvent(HANDLE a,DWORD* b) override { return real->RegisterStereoStatusEvent(a,b); }
    void STDMETHODCALLTYPE UnregisterStereoStatus(DWORD a) override { real->UnregisterStereoStatus(a); }
    HRESULT STDMETHODCALLTYPE RegisterOcclusionStatusWindow(HWND,UINT,DWORD*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE RegisterOcclusionStatusEvent(HANDLE a,DWORD* b) override { return real->RegisterOcclusionStatusEvent(a,b); }
    void STDMETHODCALLTYPE UnregisterOcclusionStatus(DWORD a) override { real->UnregisterOcclusionStatus(a); }
    HRESULT STDMETHODCALLTYPE CreateSwapChainForComposition(IUnknown* a,const DXGI_SWAP_CHAIN_DESC1* b,IDXGIOutput* c,IDXGISwapChain1** d) override {
        HRESULT hr=real->CreateSwapChainForComposition(a,b,c,d);
        if(composition)composition(hr); return hr;
    }
    // IDXGIFactory3..7: only reachable when level<T>() succeeded in
    // QueryInterface. Adapter-returning entries wrap what the real factory
    // returns, so the virtual output and guest-window routing still apply.
    UINT STDMETHODCALLTYPE GetCreationFlags() override { auto r=hold<IDXGIFactory3>();if(!r)return 0;UINT f=r->GetCreationFlags();r->Release();return f; }
    HRESULT STDMETHODCALLTYPE EnumAdapterByLuid(LUID luid,REFIID id,void** out) override {
        auto r=hold<IDXGIFactory4>();if(!r)return E_NOINTERFACE;
        if(!out){r->Release();return E_POINTER;}*out=nullptr;
        IDXGIAdapter1* adapter=nullptr;HRESULT hr=r->EnumAdapterByLuid(luid,__uuidof(IDXGIAdapter1),(void**)&adapter);
        r->Release();
        if(FAILED(hr))return hr;
        IUnknown* wrapper=wrap(adapter);   // takes the adapter reference
        hr=wrapper->QueryInterface(id,out);wrapper->Release();return hr;
    }
    HRESULT STDMETHODCALLTYPE EnumWarpAdapter(REFIID id,void** out) override {
        auto r=hold<IDXGIFactory4>();if(!r)return E_NOINTERFACE;
        if(!out){r->Release();return E_POINTER;}*out=nullptr;
        IDXGIAdapter1* adapter=nullptr;HRESULT hr=r->EnumWarpAdapter(__uuidof(IDXGIAdapter1),(void**)&adapter);
        r->Release();
        if(FAILED(hr))return hr;
        IUnknown* wrapper=wrap(adapter);   // takes the adapter reference
        hr=wrapper->QueryInterface(id,out);wrapper->Release();return hr;
    }
    HRESULT STDMETHODCALLTYPE CheckFeatureSupport(DXGI_FEATURE feature,void* data,UINT size) override {
        auto r=hold<IDXGIFactory5>();if(!r)return E_NOINTERFACE;
        HRESULT hr=r->CheckFeatureSupport(feature,data,size);r->Release();return hr;
    }
    HRESULT STDMETHODCALLTYPE EnumAdapterByGpuPreference(UINT index,DXGI_GPU_PREFERENCE preference,REFIID id,void** out) override {
        auto r=hold<IDXGIFactory6>();if(!r)return E_NOINTERFACE;
        if(!out){r->Release();return E_POINTER;}*out=nullptr;
        IDXGIAdapter1* adapter=nullptr;HRESULT hr=r->EnumAdapterByGpuPreference(index,preference,__uuidof(IDXGIAdapter1),(void**)&adapter);
        r->Release();
        if(FAILED(hr))return hr;
        IUnknown* wrapper=wrap(adapter);   // takes the adapter reference
        hr=wrapper->QueryInterface(id,out);wrapper->Release();return hr;
    }
    HRESULT STDMETHODCALLTYPE RegisterAdaptersChangedEvent(HANDLE event,DWORD* cookie) override {
        auto r=hold<IDXGIFactory7>();if(!r)return E_NOINTERFACE;
        HRESULT hr=r->RegisterAdaptersChangedEvent(event,cookie);r->Release();return hr;
    }
    HRESULT STDMETHODCALLTYPE UnregisterAdaptersChangedEvent(DWORD cookie) override {
        auto r=hold<IDXGIFactory7>();if(!r)return E_NOINTERFACE;
        HRESULT hr=r->UnregisterAdaptersChangedEvent(cookie);r->Release();return hr;
    }
};
}
