// SPDX-License-Identifier: GPL-3.0-or-later
// Off-device contract test for Play's D3D9 shim. It loads the shim the way
// Play's loader does (by name, from its own directory) and drives the entry
// points a game uses first. Wine's d3d11.dll stands in for the console's
// device, so this proves the shim's own conversions and object model, not Xbox
// execution. No console is contacted and nothing here is a game.
#include <windows.h>
#include <d3d9.h>
#include <d3d11.h>
#include "texture_desc.h"
// The shim's own file-scope definitions, for the same reason: no CRT here.
extern "C" void* memset(void* d,int c,size_t n) {
    auto p=(unsigned char*)d;while(n--)*p++=(unsigned char)c;return d;
}
extern "C" void* memcpy(void* d,const void* s,size_t n) {
    auto p=(unsigned char*)d;auto q=(const unsigned char*)s;
    while(n--)*p++=*q++;return d;
}
extern "C" int strcmp(const char* a,const char* b) {
    while(*a&&*a==*b){++a;++b;}return (unsigned char)*a-(unsigned char)*b;
}
// mingw emits this stack-probe helper for large frames; the CRT supplies it.
extern "C" void ___chkstk_ms(void) {}
// No C runtime: the test is linked /nodefaultlib like the shim, so output goes
// to stderr through WriteFile and the entry point is named explicitly.
static void out(const char* text) {
    DWORD written=0;DWORD length=0;while(text[length])++length;
    WriteFile(GetStdHandle(STD_ERROR_HANDLE),text,length,&written,nullptr);
}
static void outNum(const char* prefix,unsigned long long value) {
    char digits[24];unsigned n=0;
    do{digits[n++]=char('0'+value%10);value/=10;}while(value);
    char line[64];unsigned used=0;
    while(*prefix&&used<sizeof line-2)line[used++]=*prefix++;
    while(n)line[used++]=digits[--n];
    line[used++]='\n';
    WriteFile(GetStdHandle(STD_ERROR_HANDLE),line,used,nullptr,nullptr);
}
static void outHex(const char* prefix,unsigned long long value) {
    char digits[16];unsigned n=0;
    do{digits[n++]="0123456789abcdef"[value&15];value>>=4;}while(value);
    char line[96];unsigned used=0;
    while(*prefix&&used<sizeof line-8)line[used++]=*prefix++;
    line[used++]='0';line[used++]='x';
    while(n)line[used++]=digits[--n];
    line[used++]='\n';
    WriteFile(GetStdHandle(STD_ERROR_HANDLE),line,used,nullptr,nullptr);
}
static unsigned checks=0,failures=0;
#define CHECK(x) do { ++checks; if(!(x)){++failures;out("FAIL line " #x);outNum("  at line ",__LINE__);} } while(0)
#define CHECK_HR(call) do { HRESULT hr_=(call); ++checks; if(FAILED(hr_)){++failures; \
    out("FAIL " #call);outHex("  hr=",(unsigned long)hr_);} } while(0)
#define CHECK_HR_IS(call,expected) do { HRESULT hr_=(call); ++checks; if(hr_!=(expected)){++failures; \
    out("FAIL " #call);outHex("  hr=",(unsigned long)hr_);outHex("  expected=",(unsigned long)(expected));} } while(0)

using Create9=IDirect3D9*(WINAPI*)(UINT);
using Create9Ex=HRESULT(WINAPI*)(UINT,IDirect3D9Ex**);

constexpr D3D11_TEXTURE2D_DESC managedTexture2x2Descriptor() {
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width=2;desc.Height=2;desc.MipLevels=1;desc.ArraySize=1;
    desc.Format=DXGI_FORMAT_B8G8R8A8_UNORM;desc.SampleDesc.Count=1;
    desc.Usage=D3D11_USAGE_DYNAMIC;desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
    desc.CPUAccessFlags=D3D11_CPU_ACCESS_WRITE;
    d3d9_detail::applyManagedTextureBacking(desc,D3DPOOL_MANAGED);
    return desc;
}
constexpr D3D11_TEXTURE2D_DESC managedTexture2x2=managedTexture2x2Descriptor();
static_assert(managedTexture2x2.Width==2&&managedTexture2x2.Height==2&&
    managedTexture2x2.MipLevels==1&&managedTexture2x2.ArraySize==1&&
    managedTexture2x2.Format==DXGI_FORMAT_B8G8R8A8_UNORM&&
    managedTexture2x2.SampleDesc.Count==1&&managedTexture2x2.SampleDesc.Quality==0&&
    managedTexture2x2.Usage==D3D11_USAGE_DEFAULT&&
    managedTexture2x2.BindFlags==D3D11_BIND_SHADER_RESOURCE&&
    managedTexture2x2.CPUAccessFlags==0&&managedTexture2x2.MiscFlags==0,
    "managed 2x2 D3D9 texture must use the tested DEFAULT SRV descriptor");

static LRESULT CALLBACK proc(HWND h,UINT m,WPARAM w,LPARAM l) { return DefWindowProcW(h,m,w,l); }

// The shim is loaded by full path from this executable's own directory, so the
// test never picks up a host d3d9.dll.
static HMODULE loadShim() {
    wchar_t path[1024];DWORD n=GetModuleFileNameW(nullptr,path,1024);
    if(!n||n>=1024)return nullptr;
    while(n&&path[n-1]!=L'\\'&&path[n-1]!=L'/')--n;
    const wchar_t name[]=L"d3d9.dll";
    if(n+sizeof name/sizeof name[0]>=1024)return nullptr;
    for(unsigned i=0;i<sizeof name/sizeof name[0];++i)path[n+i]=name[i];
    return LoadLibraryExW(path,nullptr,LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_SYSTEM32);
}
// A query's answer is not instant on a real host: poll with FLUSH until it
// leaves S_FALSE, bounded so a query that never completes fails the test
// instead of hanging it.
static HRESULT drain(IDirect3DQuery9* query,void* data,DWORD size) {
    HRESULT hr=S_FALSE;
    for(unsigned i=0;i<3000&&hr==S_FALSE;++i) {
        hr=query->GetData(data,size,D3DGETDATA_FLUSH);
        if(hr==S_FALSE)Sleep(1);
    }
    return hr;
}
static ULONG refsOf(IUnknown* object) { object->AddRef();return object->Release(); }

// State-block fixtures. Two vs_2_0 shaders over a float3 POSITION in clip
// space (`mov oPos, v0` and `add oPos, v0, c0`, so a vertex constant moves the
// geometry) and two ps_2_0 shaders that write a constant (`mov oC0, c0` / c1).
static const DWORD passVs[]={0xFFFE0200,0x0200001F,0x80000000,0x900F0000,
                             0x02000001,0xC00F0000,0x90E40000,0x0000FFFF};
static const DWORD offsetVs[]={0xFFFE0200,0x0200001F,0x80000000,0x900F0000,
                               0x03000002,0xC00F0000,0x90E40000,0xA0E40000,0x0000FFFF};
static const DWORD constantPs0[]={0xFFFF0200,0x02000001,0x800F0800,0xA0E40000,0x0000FFFF};
static const DWORD constantPs1[]={0xFFFF0200,0x02000001,0x800F0800,0xA0E40001,0x0000FFFF};
// Cube sampling: a vs_2_0 passing POSITION and a float3 TEXCOORD0 through
// (`mov oPos, v0` / `mov oT0, v1`) and a ps_2_0 that looks the direction up in
// a cube (`dcl t0` / `dcl_cube s0` / `texld r0, t0, s0` / `mov oC0, r0`).
static const DWORD cubeVs[]={0xFFFE0200,0x0200001F,0x80000000,0x900F0000,0x0200001F,0x80000005,0x900F0001,
                             0x02000001,0xC00F0000,0x90E40000,0x02000001,0xE00F0000,0x90E40001,0x0000FFFF};
static const DWORD cubePs[]={0xFFFF0200,0x0200001F,0x80000000,0xB00F0000,0x0200001F,0x98000000,0xA00F0800,
                             0x03000042,0x800F0000,0xB0E40000,0xA0E40800,
                             0x02000001,0x800F0800,0x80E40000,0x0000FFFF};
// Mixed-stage fixtures. A vs_2_0 passing a float3 POSITION and a D3DCOLOR through
// (`mov oPos, v0` / `mov oD0, v1`), the same with a TEXCOORD0 added (`mov oT0, v2`),
// and a ps_2_0 that writes its first texture coordinate (`dcl t0` / `mov oC0, t0`).
static const DWORD colourVs[]={0xFFFE0200,0x0200001F,0x80000000,0x900F0000,0x0200001F,0x8000000A,0x900F0001,
                               0x02000001,0xC00F0000,0x90E40000,0x02000001,0xD00F0000,0x90E40001,0x0000FFFF};
static const DWORD texVs[]={0xFFFE0200,0x0200001F,0x80000000,0x900F0000,0x0200001F,0x8000000A,0x900F0001,
                            0x0200001F,0x80000005,0x900F0002,
                            0x02000001,0xC00F0000,0x90E40000,0x02000001,0xD00F0000,0x90E40001,
                            0x02000001,0xE00F0000,0x90E40002,0x0000FFFF};
static const DWORD texcoordPs[]={0xFFFF0200,0x0200001F,0x80000000,0xB00F0000,
                                 0x02000001,0x800F0800,0xB0E40000,0x0000FFFF};
// The same for the second coordinate (`dcl t1` / `mov oC0, t1`).
static const DWORD texcoord1Ps[]={0xFFFF0200,0x0200001F,0x80000000,0xB00F0001,
                                  0x02000001,0x800F0800,0xB0E40001,0x0000FFFF};
struct ColourVertex { float x,y,z,w; DWORD colour; };
// A pre-transformed (XYZRHW) triangle covering the middle of a 64x64 target.
static IDirect3DVertexBuffer9* colourTriangle(IDirect3DDevice9Ex* device,DWORD colour) {
    IDirect3DVertexBuffer9* buffer=nullptr;
    if(FAILED(device->CreateVertexBuffer(3*sizeof(ColourVertex),D3DUSAGE_WRITEONLY,0,D3DPOOL_MANAGED,
            &buffer,nullptr))||!buffer)return nullptr;
    ColourVertex* v=nullptr;
    if(SUCCEEDED(buffer->Lock(0,0,reinterpret_cast<void**>(&v),0))&&v) {
        v[0]={ 8.0f, 8.0f,0.0f,1.0f,colour};
        v[1]={56.0f, 8.0f,0.0f,1.0f,colour};
        v[2]={32.0f,56.0f,0.0f,1.0f,colour};
    }
    buffer->Unlock();
    return buffer;
}
// The same coverage in clip space, as three floats a vertex shader reads.
static IDirect3DVertexBuffer9* clipTriangle(IDirect3DDevice9Ex* device) {
    IDirect3DVertexBuffer9* buffer=nullptr;
    if(FAILED(device->CreateVertexBuffer(3*3*sizeof(float),D3DUSAGE_WRITEONLY,0,D3DPOOL_MANAGED,
            &buffer,nullptr))||!buffer)return nullptr;
    float* v=nullptr;
    if(SUCCEEDED(buffer->Lock(0,0,reinterpret_cast<void**>(&v),0))&&v) {
        const float data[9]={-0.75f,-0.75f,0.5f, 0.75f,-0.75f,0.5f, 0.0f,0.75f,0.5f};
        for(unsigned i=0;i<9;++i)v[i]=data[i];
    }
    buffer->Unlock();
    return buffer;
}
// Clears `target`, draws one triangle with whatever the device now holds, and
// returns the pixel at (x,y) as 0x00RRGGBB, or 0xFFFFFFFF when a call failed.
static DWORD drawAndRead(IDirect3DDevice9Ex* device,IDirect3DSurface9* target,IDirect3DSurface9* staging,
                         unsigned x,unsigned y) {
    if(FAILED(device->SetRenderTarget(0,target)))return 0xFFFFFFFFu;
    if(FAILED(device->Clear(0,nullptr,D3DCLEAR_TARGET,0xff000000,1.0f,0)))return 0xFFFFFFFFu;
    device->BeginScene();
    const HRESULT drawn=device->DrawPrimitive(D3DPT_TRIANGLELIST,0,1);
    device->EndScene();
    if(FAILED(drawn)||FAILED(device->GetRenderTargetData(target,staging)))return 0xFFFFFFFFu;
    D3DLOCKED_RECT locked{};
    if(FAILED(staging->LockRect(&locked,nullptr,D3DLOCK_READONLY))||!locked.pBits)return 0xFFFFFFFFu;
    const unsigned char* p=static_cast<const unsigned char*>(locked.pBits)+y*locked.Pitch+x*4;
    const DWORD rgb=DWORD(p[2])<<16|DWORD(p[1])<<8|p[0];
    staging->UnlockRect();
    return rgb;
}
// Clears `target` to `clear`, draws the first triangle of the bound stream and
// copies the target into `staging` for pixelAt.
static HRESULT drawToStaging(IDirect3DDevice9Ex* device,IDirect3DSurface9* target,
                             IDirect3DSurface9* staging,DWORD clear) {
    HRESULT hr=device->SetRenderTarget(0,target);
    if(FAILED(hr))return hr;
    hr=device->Clear(0,nullptr,D3DCLEAR_TARGET,clear,1.0f,0);
    if(FAILED(hr))return hr;
    device->BeginScene();
    hr=device->DrawPrimitive(D3DPT_TRIANGLELIST,0,1);
    device->EndScene();
    if(FAILED(hr))return hr;
    return device->GetRenderTargetData(target,staging);
}
// One A8R8G8B8 pixel of a staging surface, or 0xDEADBEEF when it cannot be read.
static DWORD pixelAt(IDirect3DSurface9* staging,unsigned x,unsigned y) {
    D3DLOCKED_RECT locked{};
    if(FAILED(staging->LockRect(&locked,nullptr,D3DLOCK_READONLY))||!locked.pBits)return 0xDEADBEEFu;
    const DWORD value=reinterpret_cast<const DWORD*>(
        static_cast<const unsigned char*>(locked.pBits)+y*locked.Pitch)[x];
    staging->UnlockRect();
    return value;
}
static void expectPixel(IDirect3DSurface9* staging,unsigned x,unsigned y,DWORD expect,const char* what) {
    const DWORD got=pixelAt(staging,x,y);
    ++checks;
    if(got!=expect) {
        ++failures;
        out("FAIL pixel ");out(what);out("\n");
        outHex("  got=",got);outHex("  expected=",expect);
    }
}
static bool sameMatrix(const D3DMATRIX& a,const D3DMATRIX& b) {
    for(unsigned r=0;r<4;++r)for(unsigned c=0;c<4;++c)if(a.m[r][c]!=b.m[r][c])return false;
    return true;
}
static bool sameViewport(const D3DVIEWPORT9& a,const D3DVIEWPORT9& b) {
    return a.X==b.X&&a.Y==b.Y&&a.Width==b.Width&&a.Height==b.Height&&a.MinZ==b.MinZ&&a.MaxZ==b.MaxZ;
}
static bool sameRect(const RECT& a,const RECT& b) {
    return a.left==b.left&&a.top==b.top&&a.right==b.right&&a.bottom==b.bottom;
}
// Cube-texture fixtures. Every (face, level) gets its own colour so a copy that
// lands in the wrong subresource shows.
static DWORD cubePattern(UINT face,UINT level) {
    return 0xff000000u|DWORD((face+1)*0x20)<<16|DWORD((level+1)*0x10)<<8|DWORD(face*16+level+1);
}
static void fillLocked(const D3DLOCKED_RECT& locked,UINT size,DWORD value) {
    for(UINT y=0;y<size;++y) {
        DWORD* row=reinterpret_cast<DWORD*>(static_cast<unsigned char*>(locked.pBits)+y*locked.Pitch);
        for(UINT x=0;x<size;++x)row[x]=value;
    }
}
// Reads one face/level of a cube back through a SYSTEMMEM copy and compares
// every texel (under `mask`) with `expect`.
static bool cubeLevelIs(IDirect3DDevice9Ex* device,IDirect3DCubeTexture9* cube,UINT face,UINT level,
                        DWORD expect,DWORD mask) {
    IDirect3DSurface9* surface=nullptr;
    IDirect3DSurface9* staging=nullptr;
    bool ok=false;
    D3DSURFACE_DESC desc{};
    if(SUCCEEDED(cube->GetLevelDesc(level,&desc))
            &&SUCCEEDED(cube->GetCubeMapSurface(D3DCUBEMAP_FACES(face),level,&surface))&&surface
            &&SUCCEEDED(device->CreateOffscreenPlainSurface(desc.Width,desc.Height,desc.Format,
                D3DPOOL_SYSTEMMEM,&staging,nullptr))&&staging
            &&SUCCEEDED(device->GetRenderTargetData(surface,staging))) {
        D3DLOCKED_RECT locked{};
        if(SUCCEEDED(staging->LockRect(&locked,nullptr,D3DLOCK_READONLY))&&locked.pBits) {
            ok=true;
            for(UINT y=0;y<desc.Height;++y) {
                const DWORD* row=reinterpret_cast<const DWORD*>(
                    static_cast<const unsigned char*>(locked.pBits)+y*locked.Pitch);
                for(UINT x=0;x<desc.Width;++x)if((row[x]&mask)!=(expect&mask))ok=false;
            }
            staging->UnlockRect();
        }
    }
    if(staging)staging->Release();
    if(surface)surface->Release();
    return ok;
}

extern "C" DWORD WINAPI d3d9_test_entry() {
    HMODULE module=loadShim();
    if(!module) {
        outHex("SKIP-DLL d3d9.dll not loadable error=",GetLastError());
        return 2;
    }
    {wchar_t loaded[1024];DWORD m=GetModuleFileNameW(module,loaded,1024);
     out("INFO loaded ");if(m&&m<1024){char narrow[1024];unsigned k=0;
        for(DWORD i=0;i<m&&k+1<sizeof narrow;++i)narrow[k++]=char(loaded[i]);narrow[k]=0;out(narrow);}
     out("\n");}
    auto create9=(Create9)GetProcAddress(module,"Direct3DCreate9");
    auto create9Ex=(Create9Ex)GetProcAddress(module,"Direct3DCreate9Ex");
    CHECK(create9!=nullptr);
    CHECK(create9Ex!=nullptr);
    if(!create9||!create9Ex){outNum("RESULT checks=",checks);outNum("RESULT failures=",failures);return 1;}

    // Regression: a D3D9 A8R8G8B8 managed 2x2 texture must be created as a
    // one-mip, sampleable DEFAULT texture, with no CPU access. LockRect uses the
    // shim's separate staging shadow; dynamic textures on the console UMD can
    // remove the device. This checks the descriptor helper the shim itself uses.
    D3D11_TEXTURE2D_DESC managed{};
    managed.Width=2;managed.Height=2;managed.MipLevels=1;managed.ArraySize=1;
    managed.Format=DXGI_FORMAT_B8G8R8A8_UNORM;managed.SampleDesc.Count=1;
    managed.Usage=D3D11_USAGE_DYNAMIC;managed.BindFlags=D3D11_BIND_SHADER_RESOURCE;
    managed.CPUAccessFlags=D3D11_CPU_ACCESS_WRITE;
    d3d9_detail::applyManagedTextureBacking(managed,D3DPOOL_MANAGED);
    CHECK(managed.Width==2&&managed.Height==2&&managed.MipLevels==1&&managed.ArraySize==1);
    CHECK(managed.Format==DXGI_FORMAT_B8G8R8A8_UNORM&&managed.SampleDesc.Count==1&&managed.SampleDesc.Quality==0);
    CHECK(managed.Usage==D3D11_USAGE_DEFAULT&&managed.BindFlags==D3D11_BIND_SHADER_RESOURCE);
    CHECK(managed.CPUAccessFlags==0&&managed.MiscFlags==0);

    // The entry points report the SDK version they were built for.
    CHECK(create9(D3D_SDK_VERSION+1)==nullptr);
    IDirect3D9Ex* wrong=nullptr;
    CHECK_HR_IS(create9Ex(D3D_SDK_VERSION+1,&wrong),D3DERR_INVALIDCALL);
    CHECK(wrong==nullptr);

    IDirect3D9Ex* ex=nullptr;
    CHECK_HR(create9Ex(D3D_SDK_VERSION,&ex));
    CHECK(ex!=nullptr);
    if(!ex){outNum("RESULT checks=",checks);outNum("RESULT failures=",failures);return 1;}

    // IDirect3D9 and IDirect3D9Ex are the same object, as on Windows.
    IDirect3D9* plain=nullptr;
    CHECK_HR(ex->QueryInterface(__uuidof(IDirect3D9),(void**)&plain));
    CHECK(plain==static_cast<IDirect3D9*>(ex));
    if(plain)plain->Release();
    IDirect3D9* fromCreate9=create9(D3D_SDK_VERSION);
    CHECK(fromCreate9!=nullptr);
    if(fromCreate9) {
        CHECK(fromCreate9->GetAdapterCount()==1);
        fromCreate9->Release();
    }

    // Adapter enumeration: one adapter, the CoreWindow's output.
    CHECK(ex->GetAdapterCount()==1);
    D3DADAPTER_IDENTIFIER9 identifier{};
    CHECK_HR(ex->GetAdapterIdentifier(0,0,&identifier));
    CHECK(identifier.VendorId==0x1414);
    CHECK(!strcmp(identifier.DeviceName,"Console CoreWindow adapter"));
    CHECK_HR_IS(ex->GetAdapterIdentifier(1,0,&identifier),D3DERR_INVALIDCALL);
    D3DDISPLAYMODE mode{};
    CHECK_HR(ex->GetAdapterDisplayMode(0,&mode));
    CHECK(mode.Width==1920&&mode.Height==1080&&mode.Format==D3DFMT_X8R8G8B8);
    // Eleven ascending 60 Hz modes; the desktop mode is the last one.
    CHECK(ex->GetAdapterModeCount(0,D3DFMT_X8R8G8B8)==11);
    CHECK(ex->GetAdapterModeCount(0,D3DFMT_UNKNOWN)==0);
    {
        const UINT expected[11][2]={{640,480},{800,600},{1024,768},{1280,720},{1280,800},{1280,960},
                                    {1280,1024},{1366,768},{1600,900},{1680,1050},{1920,1080}};
        for(UINT i=0;i<11;++i) {
            D3DDISPLAYMODE listed{};
            CHECK_HR(ex->EnumAdapterModes(0,D3DFMT_X8R8G8B8,i,&listed));
            CHECK(listed.Width==expected[i][0]&&listed.Height==expected[i][1]);
            CHECK(listed.RefreshRate==60&&listed.Format==D3DFMT_X8R8G8B8);
        }
    }
    CHECK_HR(ex->EnumAdapterModes(0,D3DFMT_X8R8G8B8,0,&mode));
    CHECK_HR_IS(ex->EnumAdapterModes(0,D3DFMT_X8R8G8B8,11,&mode),D3DERR_INVALIDCALL);
    {
        D3DDISPLAYMODEFILTER filter{sizeof filter,D3DFMT_X8R8G8B8,D3DSCANLINEORDERING_PROGRESSIVE};
        CHECK(ex->GetAdapterModeCountEx(0,&filter)==11);
    }
    LUID luid{};
    CHECK_HR(ex->GetAdapterLUID(0,&luid));

    // The capability and format queries a game runs before creating a device.
    D3DCAPS9 caps{};
    CHECK_HR(ex->GetDeviceCaps(0,D3DDEVTYPE_HAL,&caps));
    CHECK(caps.VertexShaderVersion==D3DVS_VERSION(3,0));
    CHECK(caps.PixelShaderVersion==D3DPS_VERSION(3,0));
    CHECK_HR_IS(ex->GetDeviceCaps(0,D3DDEVTYPE_REF,&caps),D3DERR_INVALIDCALL);
    CHECK_HR(ex->CheckDeviceType(0,D3DDEVTYPE_HAL,D3DFMT_X8R8G8B8,D3DFMT_X8R8G8B8,TRUE));
    CHECK_HR(ex->CheckDeviceType(0,D3DDEVTYPE_HAL,D3DFMT_X8R8G8B8,D3DFMT_UNKNOWN,TRUE));
    CHECK_HR_IS(ex->CheckDeviceType(0,D3DDEVTYPE_HAL,D3DFMT_X8R8G8B8,D3DFMT_UNKNOWN,FALSE),D3DERR_NOTAVAILABLE);
    CHECK_HR(ex->CheckDeviceFormat(0,D3DDEVTYPE_HAL,D3DFMT_X8R8G8B8,0,D3DRTYPE_TEXTURE,D3DFMT_A8R8G8B8));
    CHECK_HR(ex->CheckDeviceFormat(0,D3DDEVTYPE_HAL,D3DFMT_X8R8G8B8,D3DUSAGE_RENDERTARGET,
        D3DRTYPE_TEXTURE,D3DFMT_A8R8G8B8));
    DWORD quality=0;
    CHECK_HR(ex->CheckDeviceMultiSampleType(0,D3DDEVTYPE_HAL,D3DFMT_X8R8G8B8,TRUE,D3DMULTISAMPLE_NONE,&quality));
    CHECK(quality==1);
    CHECK_HR_IS(ex->CheckDeviceMultiSampleType(0,D3DDEVTYPE_HAL,D3DFMT_X8R8G8B8,TRUE,
        D3DMULTISAMPLE_4_SAMPLES,&quality),D3DERR_NOTAVAILABLE);
    CHECK_HR(ex->CheckDepthStencilMatch(0,D3DDEVTYPE_HAL,D3DFMT_X8R8G8B8,D3DFMT_X8R8G8B8,D3DFMT_D24S8));
    CHECK_HR_IS(ex->CheckDepthStencilMatch(0,D3DDEVTYPE_HAL,D3DFMT_X8R8G8B8,D3DFMT_X8R8G8B8,
        D3DFMT_A8R8G8B8),D3DERR_NOTAVAILABLE);
    CHECK_HR(ex->CheckDeviceFormatConversion(0,D3DDEVTYPE_HAL,D3DFMT_X8R8G8B8,D3DFMT_A8R8G8B8));

    // A device on a real window: this is the path a game takes first.
    WNDCLASSW cls{};cls.lpfnWndProc=proc;cls.hInstance=GetModuleHandleW(nullptr);cls.lpszClassName=L"d3d9-shim-test";
    HWND window=nullptr;
    if(RegisterClassW(&cls))
        window=CreateWindowExW(0,cls.lpszClassName,L"d3d9 shim",WS_OVERLAPPEDWINDOW,
            0,0,320,240,nullptr,nullptr,cls.hInstance,nullptr);
    CHECK(window!=nullptr);

    D3DPRESENT_PARAMETERS present{};
    present.BackBufferWidth=320;present.BackBufferHeight=240;
    present.BackBufferFormat=D3DFMT_UNKNOWN;present.BackBufferCount=1;
    present.MultiSampleType=D3DMULTISAMPLE_NONE;
    present.SwapEffect=D3DSWAPEFFECT_DISCARD;present.hDeviceWindow=window;present.Windowed=TRUE;
    present.EnableAutoDepthStencil=TRUE;present.AutoDepthStencilFormat=D3DFMT_D24S8;
    present.PresentationInterval=D3DPRESENT_INTERVAL_IMMEDIATE;

    IDirect3DDevice9Ex* device=nullptr;
    if(window) {
        CHECK_HR_IS(ex->CreateDevice(0,D3DDEVTYPE_REF,window,D3DCREATE_HARDWARE_VERTEXPROCESSING,
            &present,nullptr),D3DERR_INVALIDCALL);
        CHECK_HR(ex->CreateDeviceEx(0,D3DDEVTYPE_HAL,window,D3DCREATE_HARDWARE_VERTEXPROCESSING,
            &present,nullptr,&device));
    }
    CHECK(device!=nullptr);
    CHECK(present.BackBufferFormat==D3DFMT_X8R8G8B8);
    if(!device){outNum("RESULT checks=",checks);outNum("RESULT failures=",failures);return 1;}

    // Device identity and caps.
    D3DDEVICE_CREATION_PARAMETERS creation{};
    CHECK_HR(device->GetCreationParameters(&creation));
    CHECK(creation.hFocusWindow==window&&creation.DeviceType==D3DDEVTYPE_HAL);
    CHECK_HR(device->GetDeviceCaps(&caps));
    CHECK(caps.VertexShaderVersion==D3DVS_VERSION(3,0));
    CHECK((caps.TextureCaps&(D3DPTEXTURECAPS_CUBEMAP|D3DPTEXTURECAPS_MIPCUBEMAP))
        ==(D3DPTEXTURECAPS_CUBEMAP|D3DPTEXTURECAPS_MIPCUBEMAP));
    IDirect3D9* owner=nullptr;
    CHECK_HR(device->GetDirect3D(&owner));
    CHECK(owner==static_cast<IDirect3D9*>(ex));
    if(owner)owner->Release();
    CHECK_HR(device->TestCooperativeLevel());
    CHECK(device->GetNumberOfSwapChains()==1);

    // The swap chain and its back buffer, which is the device's first render
    // target exactly as on Windows.
    IDirect3DSwapChain9* chain=nullptr;
    CHECK_HR(device->GetSwapChain(0,&chain));
    CHECK(chain!=nullptr);
    if(chain) {
        D3DPRESENT_PARAMETERS got{};
        CHECK_HR(chain->GetPresentParameters(&got));
        CHECK(got.BackBufferWidth==320&&got.BackBufferFormat==D3DFMT_X8R8G8B8);
        IDirect3DDevice9* chainDevice=nullptr;
        CHECK_HR(chain->GetDevice(&chainDevice));
        CHECK(chainDevice==static_cast<IDirect3DDevice9*>(device));
        if(chainDevice)chainDevice->Release();
    }
    IDirect3DSurface9* backBuffer=nullptr;
    CHECK_HR(device->GetBackBuffer(0,0,D3DBACKBUFFER_TYPE_MONO,&backBuffer));
    CHECK(backBuffer!=nullptr);
    if(backBuffer) {
        D3DSURFACE_DESC desc{};
        CHECK_HR(backBuffer->GetDesc(&desc));
        CHECK(desc.Width==320&&desc.Height==240&&desc.Format==D3DFMT_X8R8G8B8);
        CHECK(desc.Usage&D3DUSAGE_RENDERTARGET);
        CHECK(backBuffer->GetType()==D3DRTYPE_SURFACE);
        IDirect3DDevice9* surfaceDevice=nullptr;
        CHECK_HR(backBuffer->GetDevice(&surfaceDevice));
        CHECK(surfaceDevice==static_cast<IDirect3DDevice9*>(device));
        if(surfaceDevice)surfaceDevice->Release();
        // A default-pool surface is not lockable, as on Windows.
        D3DLOCKED_RECT locked{};
        CHECK_HR_IS(backBuffer->LockRect(&locked,nullptr,0),D3DERR_INVALIDCALL);
        // The swap chain's back buffer is the device's render target 0.
        IDirect3DSurface9* current=nullptr;
        CHECK_HR(device->GetRenderTarget(0,&current));
        CHECK(current==backBuffer);
        if(current)current->Release();
    }

    // A depth-stencil surface, which the auto depth-stencil parameter created.
    IDirect3DSurface9* depth=nullptr;
    CHECK_HR(device->GetDepthStencilSurface(&depth));
    CHECK(depth!=nullptr);
    if(depth) {
        D3DSURFACE_DESC desc{};
        CHECK_HR(depth->GetDesc(&desc));
        CHECK(desc.Format==D3DFMT_D24S8);
        depth->Release();
    }

    // The frame path: BeginScene, clear, EndScene, Present.
    CHECK_HR(device->BeginScene());
    CHECK_HR(device->Clear(0,nullptr,D3DCLEAR_TARGET|D3DCLEAR_ZBUFFER|D3DCLEAR_STENCIL,
        0xff204060,1.0f,0));
    CHECK_HR(device->EndScene());
    HRESULT presented=device->Present(nullptr,nullptr,nullptr,nullptr);
    // Wine's windowed path presents; a lost or occluded device is still an
    // answer, a crash is not.
    outHex("INFO Present hr=",(unsigned long)presented);
    CHECK(presented==D3D_OK||presented==D3DERR_DEVICELOST);
    CHECK_HR(device->PresentEx(nullptr,nullptr,nullptr,nullptr,0));

    // Viewport and scissor rect reach the D3D11 context and read back.
    D3DVIEWPORT9 viewport{0,0,320,240,0.0f,1.0f};
    CHECK_HR(device->SetViewport(&viewport));
    D3DVIEWPORT9 readback{};
    CHECK_HR(device->GetViewport(&readback));
    CHECK(readback.Width==320&&readback.MaxZ==1.0f);
    RECT scissor{0,0,160,120};
    CHECK_HR(device->SetScissorRect(&scissor));
    RECT scissorBack{};
    CHECK_HR(device->GetScissorRect(&scissorBack));
    CHECK(scissorBack.right==160&&scissorBack.bottom==120);

    // Render states and sampler states are stored and read back; the
    // translation that consumes them is the unfinished half.
    CHECK_HR(device->SetRenderState(D3DRS_ZENABLE,D3DZB_TRUE));
    DWORD value=0;
    CHECK_HR(device->GetRenderState(D3DRS_ZENABLE,&value));
    CHECK(value==D3DZB_TRUE);
    CHECK_HR(device->SetSamplerState(0,D3DSAMP_MINFILTER,D3DTEXF_LINEAR));
    CHECK_HR(device->GetSamplerState(0,D3DSAMP_MINFILTER,&value));
    CHECK(value==D3DTEXF_LINEAR);
    CHECK_HR(device->SetTextureStageState(0,D3DTSS_COLOROP,D3DTOP_MODULATE));
    CHECK_HR(device->GetTextureStageState(0,D3DTSS_COLOROP,&value));
    CHECK(value==D3DTOP_MODULATE);

    // Shader constants are stored and read back.
    const float constants[2][4]={{1,2,3,4},{5,6,7,8}};
    CHECK_HR(device->SetVertexShaderConstantF(0,&constants[0][0],2));
    float returned[2][4]{};
    CHECK_HR(device->GetVertexShaderConstantF(0,&returned[0][0],2));
    CHECK(returned[1][3]==8.0f);
    CHECK_HR(device->SetPixelShaderConstantF(4,&constants[0][0],1));
    float pixel[4]{};
    CHECK_HR(device->GetPixelShaderConstantF(4,pixel,1));
    CHECK(pixel[0]==1.0f&&pixel[3]==4.0f);

    // A non-dynamic buffer locks in every pool, as on Windows. DEFAULT and
    // SYSTEMMEM are default D3D11 buffers behind a zero-initialised CPU mirror
    // that Unlock uploads, so a partial lock sees what an earlier lock wrote.
    const D3DPOOL lockPools[2]={D3DPOOL_DEFAULT,D3DPOOL_SYSTEMMEM};
    for(const D3DPOOL pool:lockPools) {
        IDirect3DVertexBuffer9* vb=nullptr;
        CHECK_HR(device->CreateVertexBuffer(64,D3DUSAGE_WRITEONLY,0,pool,&vb,nullptr));
        if(vb) {
            BYTE* bytes=nullptr;
            CHECK_HR(vb->Lock(0,0,reinterpret_cast<void**>(&bytes),0));
            CHECK(bytes!=nullptr);
            if(bytes) {
                CHECK(bytes[0]==0&&bytes[63]==0);
                for(unsigned i=0;i<64;++i)bytes[i]=BYTE(i);
            }
            void* again=nullptr;
            CHECK_HR_IS(vb->Lock(0,0,&again,0),D3DERR_INVALIDCALL);   // already locked
            CHECK_HR(vb->Unlock());
            CHECK_HR_IS(vb->Unlock(),D3DERR_INVALIDCALL);
            BYTE* partial=nullptr;
            CHECK_HR(vb->Lock(16,8,reinterpret_cast<void**>(&partial),0));
            CHECK(partial!=nullptr);
            if(partial) {
                CHECK(partial[0]==16&&partial[7]==23);
                partial[0]=0xaa;
            }
            CHECK_HR(vb->Unlock());
            BYTE* readonly=nullptr;
            CHECK_HR(vb->Lock(0,0,reinterpret_cast<void**>(&readonly),D3DLOCK_READONLY));
            CHECK(readonly!=nullptr);
            if(readonly)CHECK(readonly[15]==15&&readonly[16]==0xaa&&readonly[17]==17);
            CHECK_HR(vb->Unlock());
            // Out-of-range and wrapping offset+size locks are refused.
            CHECK_HR_IS(vb->Lock(64,0,&again,0),D3DERR_INVALIDCALL);
            CHECK_HR_IS(vb->Lock(60,8,&again,0),D3DERR_INVALIDCALL);
            CHECK_HR_IS(vb->Lock(8,0xfffffffcu,&again,0),D3DERR_INVALIDCALL);
            vb->Release();
        }
        IDirect3DIndexBuffer9* ib=nullptr;
        CHECK_HR(device->CreateIndexBuffer(12,D3DUSAGE_WRITEONLY,D3DFMT_INDEX16,pool,&ib,nullptr));
        if(ib) {
            WORD* indices=nullptr;
            CHECK_HR(ib->Lock(0,0,reinterpret_cast<void**>(&indices),0));
            CHECK(indices!=nullptr);
            if(indices) {
                CHECK(indices[0]==0&&indices[5]==0);
                for(WORD i=0;i<6;++i)indices[i]=WORD(100+i);
            }
            CHECK_HR(ib->Unlock());
            WORD* partial=nullptr;
            CHECK_HR(ib->Lock(4,4,reinterpret_cast<void**>(&partial),0));
            CHECK(partial!=nullptr);
            if(partial) {
                CHECK(partial[0]==102&&partial[1]==103);
                partial[1]=7;
            }
            CHECK_HR(ib->Unlock());
            WORD* readonly=nullptr;
            CHECK_HR(ib->Lock(0,0,reinterpret_cast<void**>(&readonly),D3DLOCK_READONLY));
            CHECK(readonly!=nullptr);
            if(readonly)CHECK(readonly[2]==102&&readonly[3]==7&&readonly[4]==104);
            CHECK_HR(ib->Unlock());
            void* again=nullptr;
            CHECK_HR_IS(ib->Lock(12,0,&again,0),D3DERR_INVALIDCALL);
            CHECK_HR_IS(ib->Lock(8,8,&again,0),D3DERR_INVALIDCALL);
            ib->Release();
        }
    }

    // A dynamic texture with several levels (D3D11 has no dynamic mip chain)
    // is created and locks at every level.
    {
        IDirect3DTexture9* dynamic=nullptr;
        CHECK_HR(device->CreateTexture(8,8,4,D3DUSAGE_DYNAMIC,D3DFMT_A8R8G8B8,D3DPOOL_DEFAULT,&dynamic,nullptr));
        if(dynamic) {
            CHECK(dynamic->GetLevelCount()==4);
            for(UINT level=0;level<4;++level) {
                D3DLOCKED_RECT locked{};
                CHECK_HR(dynamic->LockRect(level,&locked,nullptr,0));
                CHECK(locked.pBits!=nullptr);
                if(locked.pBits)*static_cast<unsigned*>(locked.pBits)=0xff00ff00u;
                CHECK_HR(dynamic->UnlockRect(level));
            }
            dynamic->Release();
        }
    }

    // A render target the guest creates, set, cleared and unset.
    IDirect3DSurface9* target=nullptr;
    CHECK_HR(device->CreateRenderTarget(64,64,D3DFMT_A8R8G8B8,D3DMULTISAMPLE_NONE,0,FALSE,&target,nullptr));
    CHECK(target!=nullptr);
    if(target) {
        CHECK_HR(device->SetRenderTarget(0,target));
        IDirect3DSurface9* current=nullptr;
        CHECK_HR(device->GetRenderTarget(0,&current));
        CHECK(current==target);
        if(current)current->Release();
        CHECK_HR(device->Clear(0,nullptr,D3DCLEAR_TARGET,0xff00ff00,1.0f,0));
        // Back to the swap chain's back buffer.
        CHECK_HR(device->SetRenderTarget(0,backBuffer));
        target->Release();
    }

    // A depth-stencil surface the guest creates and binds.
    IDirect3DSurface9* ownDepth=nullptr;
    CHECK_HR(device->CreateDepthStencilSurface(64,64,D3DFMT_D16,D3DMULTISAMPLE_NONE,0,FALSE,&ownDepth,nullptr));
    CHECK(ownDepth!=nullptr);
    if(ownDepth) {
        CHECK_HR(device->SetDepthStencilSurface(ownDepth));
        CHECK_HR(device->Clear(0,nullptr,D3DCLEAR_ZBUFFER,0,0.5f,0));
        ownDepth->Release();
    }

    // A SYSTEMMEM surface is CPU-visible and locks, unlike the back buffer.
    IDirect3DSurface9* staging=nullptr;
    CHECK_HR(device->CreateOffscreenPlainSurface(16,16,D3DFMT_A8R8G8B8,D3DPOOL_SYSTEMMEM,
        &staging,nullptr));
    if(staging) {
        D3DLOCKED_RECT locked{};
        CHECK_HR(staging->LockRect(&locked,nullptr,0));
        CHECK(locked.pBits!=nullptr&&locked.Pitch>=64);
        // A plain lock on a SYSTEMMEM surface is writable, which is how a game
        // fills an offscreen surface; the write must land in the texture.
        if(locked.pBits)*static_cast<unsigned*>(locked.pBits)=0xff00ff00u;
        CHECK_HR(staging->UnlockRect());
        CHECK_HR(staging->LockRect(&locked,nullptr,D3DLOCK_READONLY));
        if(locked.pBits)CHECK((*static_cast<const unsigned*>(locked.pBits)&0x00ffffffu)==0x0000ff00u);
        CHECK_HR(staging->UnlockRect());
        CHECK_HR_IS(staging->UnlockRect(),D3DERR_INVALIDCALL);   // not locked twice
        staging->Release();
    }

    // Drawing. The shim renders a triangle into an offscreen render target,
    // reads the pixels back through a SYSTEMMEM surface, and checks the colour
    // the fixed-function pipeline was asked for is where the triangle is and
    // nowhere else. This is the whole draw path: buffers, a vertex declaration,
    // the generated fixed-function shaders, the translator, the states.
    {
        IDirect3DSurface9* target=nullptr;
        CHECK_HR(device->CreateRenderTarget(64,64,D3DFMT_X8R8G8B8,D3DMULTISAMPLE_NONE,0,FALSE,
            &target,nullptr));
        IDirect3DSurface9* staging=nullptr;
        CHECK_HR(device->CreateOffscreenPlainSurface(64,64,D3DFMT_X8R8G8B8,D3DPOOL_SYSTEMMEM,
            &staging,nullptr));
        IDirect3DVertexBuffer9* buffer=nullptr;
        CHECK_HR(device->CreateVertexBuffer(3*sizeof(float)*5,D3DUSAGE_WRITEONLY,0,D3DPOOL_MANAGED,
            &buffer,nullptr));
        if(target&&staging&&buffer) {
            // Three vertices in clip space: a triangle over the left half of the
            // target. D3D9's XYZRHW vertices are already in screen space, so
            // the generated shader passes them through untransformed.
            // D3DFVF_XYZRHW|D3DFVF_DIFFUSE: four floats then a D3DCOLOR, so the
            // vertex is a struct rather than an array of floats (a D3DCOLOR
            // written as a float literal is a different bit pattern).
            struct Vertex { float x,y,z,w; DWORD colour; };
            Vertex* vertices=nullptr;
            CHECK_HR(buffer->Lock(0,0,reinterpret_cast<void**>(&vertices),0));
            if(vertices) {
                const Vertex data[3]={
                    { 8.0f, 8.0f,0.0f,1.0f,0xffff0000},   // red, top left
                    {56.0f, 8.0f,0.0f,1.0f,0xffff0000},   // red, top right
                    {32.0f,56.0f,0.0f,1.0f,0xffff0000},   // red, bottom middle
                };
                for(unsigned i=0;i<3;++i)vertices[i]=data[i];
            }
            CHECK_HR(buffer->Unlock());
            CHECK_HR(device->SetStreamSource(0,buffer,0,sizeof(Vertex)));
            CHECK_HR(device->SetFVF(D3DFVF_XYZRHW|D3DFVF_DIFFUSE));
            CHECK_HR(device->SetRenderState(D3DRS_LIGHTING,FALSE));
            CHECK_HR(device->SetRenderState(D3DRS_CULLMODE,D3DCULL_NONE));
            CHECK_HR(device->SetRenderState(D3DRS_ZENABLE,FALSE));
            CHECK_HR(device->SetRenderState(D3DRS_ALPHABLENDENABLE,FALSE));
            // Stage 0 selects the vertex colour: no texture in this draw.
            CHECK_HR(device->SetTextureStageState(0,D3DTSS_COLOROP,D3DTOP_SELECTARG1));
            CHECK_HR(device->SetTextureStageState(0,D3DTSS_COLORARG1,D3DTA_DIFFUSE));
            CHECK_HR(device->SetTextureStageState(0,D3DTSS_ALPHAOP,D3DTOP_SELECTARG1));
            CHECK_HR(device->SetTextureStageState(0,D3DTSS_ALPHAARG1,D3DTA_DIFFUSE));
            CHECK_HR(device->SetRenderTarget(0,target));
            CHECK_HR(device->Clear(0,nullptr,D3DCLEAR_TARGET,0xff000000,1.0f,0));
            D3DVIEWPORT9 full{0,0,64,64,0.0f,1.0f};
            CHECK_HR(device->SetViewport(&full));
            CHECK_HR(device->BeginScene());
            CHECK_HR(device->DrawPrimitive(D3DPT_TRIANGLELIST,0,1));
            CHECK_HR(device->EndScene());
            CHECK_HR(device->GetRenderTargetData(target,staging));
            D3DLOCKED_RECT locked{};
            CHECK_HR(staging->LockRect(&locked,nullptr,D3DLOCK_READONLY));
            if(locked.pBits) {
                // Inside the triangle: the vertex colour. Outside: the clear
                // colour. A draw that silently did nothing fails both.
                const unsigned char* inside=static_cast<const unsigned char*>(locked.pBits)
                    +32*locked.Pitch+32*4;
                const unsigned char* outside=static_cast<const unsigned char*>(locked.pBits)
                    +4*locked.Pitch+4*4;
                outHex("INFO inside bgra=",unsigned(inside[0])|unsigned(inside[1])<<8
                    |unsigned(inside[2])<<16|unsigned(inside[3])<<24);
                for(unsigned y=0;y<64;y+=8) {
                    char row[80];unsigned used=0;
                    for(unsigned x=0;x<64;x+=8) {
                        const unsigned char* p=static_cast<const unsigned char*>(locked.pBits)
                            +y*locked.Pitch+x*4;
                        row[used++]=p[2]>0x80?'R':p[1]>0x80?'G':p[0]>0x80?'B':'.';
                    }
                    row[used++]='\n';row[used]=0;out(row);
                }
                CHECK(inside[2]>0x80&&inside[0]<0x40&&inside[1]<0x40);   // red
                CHECK(outside[0]<0x20&&outside[1]<0x20&&outside[2]<0x20); // black
            }
            CHECK_HR(staging->UnlockRect());
            CHECK_HR(device->SetRenderTarget(0,backBuffer));
        }
        if(buffer)buffer->Release();
        if(staging)staging->Release();
        if(target)target->Release();
    }

    // A texture, a sampler and a texture-stage operation: the shim uploads the
    // pixels, binds the view and the sampler, and the generated pixel shader
    // samples them.
    {
        IDirect3DTexture9* texture=nullptr;
        CHECK_HR(device->CreateTexture(2,2,1,0,D3DFMT_A8R8G8B8,D3DPOOL_MANAGED,&texture,nullptr));
        if(texture) {
            D3DLOCKED_RECT locked{};
            CHECK_HR(texture->LockRect(0,&locked,nullptr,0));
            if(locked.pBits) {
                for(unsigned y=0;y<2;++y) {
                    unsigned* row=reinterpret_cast<unsigned*>(
                        static_cast<unsigned char*>(locked.pBits)+y*locked.Pitch);
                    row[0]=0xff00ff00u;row[1]=0xff00ff00u;   // green
                }
            }
            CHECK_HR(texture->UnlockRect(0));
            CHECK_HR(device->SetTexture(0,texture));
            IDirect3DBaseTexture9* bound=nullptr;
            CHECK_HR(device->GetTexture(0,&bound));
            CHECK(bound==static_cast<IDirect3DBaseTexture9*>(texture));
            if(bound)bound->Release();
            CHECK_HR(device->SetTexture(0,nullptr));
            CHECK_HR(device->GetTexture(0,&bound));
            CHECK(bound==nullptr);
            texture->Release();
        }
        // A MANAGED texture with a mip chain is still lockable at every level,
        // as in D3D9: D3D11 cannot make it dynamic, so the shim locks through a
        // staging copy and copies the level back on unlock.
        IDirect3DTexture9* mipmapped=nullptr;
        CHECK_HR(device->CreateTexture(8,8,0,0,D3DFMT_A8R8G8B8,D3DPOOL_MANAGED,&mipmapped,nullptr));
        if(mipmapped) {
            CHECK(mipmapped->GetLevelCount()==4);
            D3DLOCKED_RECT locked{};
            CHECK_HR(mipmapped->LockRect(0,&locked,nullptr,0));
            if(locked.pBits) {
                for(unsigned y=0;y<8;++y) {
                    unsigned* row=reinterpret_cast<unsigned*>(
                        static_cast<unsigned char*>(locked.pBits)+y*locked.Pitch);
                    for(unsigned x=0;x<8;++x)row[x]=0xff0000ffu;   // blue
                }
            }
            CHECK_HR(mipmapped->UnlockRect(0));
            // The write reached the texture, not just the staging copy: read the
            // level back through a SYSTEMMEM surface.
            IDirect3DSurface9* staging=nullptr;
            CHECK_HR(device->CreateOffscreenPlainSurface(8,8,D3DFMT_A8R8G8B8,D3DPOOL_SYSTEMMEM,
                &staging,nullptr));
            if(staging) {
                IDirect3DSurface9* level0=nullptr;
                CHECK_HR(mipmapped->GetSurfaceLevel(0,&level0));
                if(level0) {
                    CHECK_HR(device->GetRenderTargetData(level0,staging));
                    CHECK_HR(staging->LockRect(&locked,nullptr,D3DLOCK_READONLY));
                    if(locked.pBits) {
                        const unsigned char* p=static_cast<const unsigned char*>(locked.pBits);
                        CHECK(p[0]>0x80&&p[1]<0x40&&p[2]<0x40);   // blue in BGRA
                    }
                    CHECK_HR(staging->UnlockRect());
                    level0->Release();
                }
                staging->Release();
            }
            mipmapped->Release();
        }
    }

    // A level surface's lifetime is its own: it holds its container texture and
    // the MANAGED staging shadow, so the guest may release the texture first,
    // lock through a surface that outlives it, forget an UnlockRect, or fetch
    // the same level twice. The write still has to reach what a draw samples.
    {
        IDirect3DTexture9* texture=nullptr;
        CHECK_HR(device->CreateTexture(4,4,1,0,D3DFMT_A8R8G8B8,D3DPOOL_MANAGED,&texture,nullptr));
        IDirect3DSurface9* level0=nullptr;
        CHECK_HR(texture->GetSurfaceLevel(0,&level0));
        CHECK(level0!=nullptr);
        // The same level twice: two surfaces, each with its own reference.
        IDirect3DSurface9* level0b=nullptr;
        CHECK_HR(texture->GetSurfaceLevel(0,&level0b));
        CHECK(level0b!=nullptr&&level0b!=level0);
        if(level0b)level0b->Release();
        // The container is answerable, as D3D9 documents.
        IDirect3DTexture9* gotContainer=nullptr;
        CHECK_HR(level0->GetContainer(__uuidof(IDirect3DTexture9),
            reinterpret_cast<void**>(&gotContainer)));
        CHECK(gotContainer==texture);
        if(gotContainer)gotContainer->Release();
        // Release the texture first: the surface keeps the texture alive.
        texture->Release();
        texture=nullptr;
        if(level0) {
            D3DLOCKED_RECT locked{};
            CHECK_HR(level0->LockRect(&locked,nullptr,0));
            if(locked.pBits) {
                for(unsigned y=0;y<4;++y) {
                    unsigned* row=reinterpret_cast<unsigned*>(
                        static_cast<unsigned char*>(locked.pBits)+y*locked.Pitch);
                    for(unsigned x=0;x<4;++x)row[x]=0xff00ff00u;   // green
                }
            }
            CHECK_HR(level0->UnlockRect());
            // A second lock of the same level reads back what the first wrote.
            CHECK_HR(level0->LockRect(&locked,nullptr,D3DLOCK_READONLY));
            if(locked.pBits) {
                const unsigned* p=static_cast<const unsigned*>(locked.pBits);
                CHECK(p[0]==0xff00ff00u);
            }
            CHECK_HR(level0->UnlockRect());
            level0->Release();
            level0=nullptr;
        }
        // A write through a level surface reaches what a draw samples: lock,
        // write a pattern, unlock, draw, read back pixels == pattern.
        CHECK_HR(device->CreateTexture(4,4,1,0,D3DFMT_A8R8G8B8,D3DPOOL_MANAGED,&texture,nullptr));
        IDirect3DSurface9* target=nullptr;
        CHECK_HR(device->CreateRenderTarget(64,64,D3DFMT_X8R8G8B8,D3DMULTISAMPLE_NONE,0,FALSE,
            &target,nullptr));
        IDirect3DSurface9* staging=nullptr;
        CHECK_HR(device->CreateOffscreenPlainSurface(64,64,D3DFMT_X8R8G8B8,D3DPOOL_SYSTEMMEM,
            &staging,nullptr));
        if(texture&&target&&staging) {
            IDirect3DSurface9* level=nullptr;
            CHECK_HR(texture->GetSurfaceLevel(0,&level));
            if(level) {
                D3DLOCKED_RECT locked{};
                // A sub-rect lock: only the top-left 2x2 texels are written;
                // pBits points at the rectangle's origin, here the level's start.
                RECT sub{0,0,2,2};
                CHECK_HR(level->LockRect(&locked,&sub,0));
                if(locked.pBits) {
                    unsigned* row=reinterpret_cast<unsigned*>(locked.pBits);
                    row[0]=0xff0000ffu;row[1]=0xff0000ffu;   // blue
                }
                CHECK_HR(level->UnlockRect());
                CHECK_HR(device->SetTexture(0,texture));
                CHECK_HR(device->SetFVF(D3DFVF_XYZRHW|D3DFVF_TEX1));
                CHECK_HR(device->SetRenderState(D3DRS_LIGHTING,FALSE));
                CHECK_HR(device->SetRenderState(D3DRS_ZENABLE,FALSE));
                CHECK_HR(device->SetRenderState(D3DRS_ALPHABLENDENABLE,FALSE));
                CHECK_HR(device->SetTextureStageState(0,D3DTSS_COLOROP,D3DTOP_SELECTARG1));
                CHECK_HR(device->SetTextureStageState(0,D3DTSS_COLORARG1,D3DTA_TEXTURE));
                CHECK_HR(device->SetTextureStageState(0,D3DTSS_ALPHAOP,D3DTOP_SELECTARG1));
                CHECK_HR(device->SetTextureStageState(0,D3DTSS_ALPHAARG1,D3DTA_TEXTURE));
                CHECK_HR(device->SetRenderTarget(0,target));
                CHECK_HR(device->Clear(0,nullptr,D3DCLEAR_TARGET,0xff000000,1.0f,0));
                D3DVIEWPORT9 full{0,0,64,64,0.0f,1.0f};
                CHECK_HR(device->SetViewport(&full));
                struct Vertex { float x,y,z,w; float u,v; };
                // One quad covering the target: the top half samples the
                // written sub-rect, the bottom half the untouched texels.
                const Vertex quad[6]={
                    { 0.0f, 0.0f,0.0f,1.0f,0.0f,0.0f},
                    {64.0f, 0.0f,0.0f,1.0f,0.25f,0.0f},
                    { 0.0f,64.0f,0.0f,1.0f,0.0f,1.0f},
                    {64.0f, 0.0f,0.0f,1.0f,0.25f,0.0f},
                    {64.0f,64.0f,0.0f,1.0f,0.25f,1.0f},
                    { 0.0f,64.0f,0.0f,1.0f,0.0f,1.0f},
                };
                CHECK_HR(device->BeginScene());
                CHECK_HR(device->DrawPrimitiveUP(D3DPT_TRIANGLELIST,2,quad,sizeof(Vertex)));
                CHECK_HR(device->EndScene());
                CHECK_HR(device->GetRenderTargetData(target,staging));
                CHECK_HR(staging->LockRect(&locked,nullptr,D3DLOCK_READONLY));
                if(locked.pBits) {
                    // The quad's u spans one texel (0..0.25) and v the whole
                    // texture, so target (8,8) samples texel (0,0) — inside the
                    // written sub-rect — and (32,60) samples texel (2,2), which
                    // the sub-rect lock never touched.
                    const unsigned char* inside=static_cast<const unsigned char*>(locked.pBits)
                        +8*locked.Pitch+8*4;
                    const unsigned char* outside=static_cast<const unsigned char*>(locked.pBits)
                        +60*locked.Pitch+32*4;
                    CHECK(inside[0]>0x80&&inside[1]<0x40&&inside[2]<0x40);   // blue
                    CHECK(outside[0]<0x20&&outside[1]<0x20&&outside[2]<0x20); // black
                }
                CHECK_HR(staging->UnlockRect());
                CHECK_HR(device->SetTexture(0,nullptr));
                CHECK_HR(device->SetRenderTarget(0,backBuffer));
                level->Release();
            }
        }
        // Released while locked: the destructor finishes the lock, so a later
        // read of the level still sees the write.
        if(texture) {
            IDirect3DSurface9* level=nullptr;
            CHECK_HR(texture->GetSurfaceLevel(0,&level));
            if(level) {
                D3DLOCKED_RECT locked{};
                CHECK_HR(level->LockRect(&locked,nullptr,0));
                if(locked.pBits) {
                    unsigned* row=reinterpret_cast<unsigned*>(locked.pBits);
                    row[0]=0xff0000ffu;   // blue, left locked on purpose
                }
                level->Release();   // no UnlockRect: ~Surface unmaps and copies up
            }
            IDirect3DSurface9* staging4=nullptr;
            CHECK_HR(device->CreateOffscreenPlainSurface(4,4,D3DFMT_A8R8G8B8,D3DPOOL_SYSTEMMEM,
                &staging4,nullptr));
            IDirect3DSurface9* level0c=nullptr;
            CHECK_HR(texture->GetSurfaceLevel(0,&level0c));
            if(staging4&&level0c) {
                CHECK_HR(device->GetRenderTargetData(level0c,staging4));
                D3DLOCKED_RECT locked{};
                CHECK_HR(staging4->LockRect(&locked,nullptr,D3DLOCK_READONLY));
                if(locked.pBits) {
                    const unsigned char* p=static_cast<const unsigned char*>(locked.pBits);
                    CHECK(p[0]>0x80&&p[1]<0x40&&p[2]<0x40);   // blue reached the texture
                }
                CHECK_HR(staging4->UnlockRect());
            }
            if(level0c)level0c->Release();
            if(staging4)staging4->Release();
            texture->Release();
            texture=nullptr;
        }
        if(staging)staging->Release();
        if(target)target->Release();
    }

    // A shader the guest compiles itself goes through the translator: this is
    // the same vs_1_1 the translator's own regression uses.
    {
        const DWORD tokens[]={
            0xFFFE0101,                                     // vs_1_1
            (0x1F)|(2<<24),0x00000000,0xE4000000,           // dcl_position v0
            (20)|(3<<24),0xC0000000,0xE4000000,0xA0000000,  // m4x4 oPos, v0, c0
            0x0000FFFF,                                     // end
        };
        IDirect3DVertexShader9* shader=nullptr;
        CHECK_HR(device->CreateVertexShader(tokens,&shader));
        CHECK(shader!=nullptr);
        if(shader) {
            UINT size=0;
            CHECK_HR(shader->GetFunction(nullptr,&size));
            CHECK(size==sizeof tokens);
            // A buffer too small for the bytecode is refused without a write:
            // the caller's own capacity is still what it passed in.
            DWORD shortBuffer[2]{};
            UINT shortSize=2;
            CHECK_HR_IS(shader->GetFunction(shortBuffer,&shortSize),D3DERR_INVALIDCALL);
            CHECK(shortSize==2);
            CHECK(shortBuffer[0]==0&&shortBuffer[1]==0);
            shader->Release();
        }
    }

    // The END scan matches the exact token. A comment payload may hold the END
    // pattern, and an SM 1.x constant may end in 0xFFFF: both are data, and a
    // low-16-bit match cut either shader short.
    {
        const DWORD commentVs[]={
            0xFFFE0200,                                     // vs_2_0
            0x0001FFFE,                                     // comment, one payload word
            0x0000FFFF,                                     // payload: looks like END
            0x0200001F,0x80000000,0x900F0000,               // dcl_position v0
            0x02000001,0xC00F0000,0x90E40000,               // mov oPos, v0
            0x0000FFFF,                                     // end
        };
        IDirect3DVertexShader9* shader=nullptr;
        CHECK_HR(device->CreateVertexShader(commentVs,&shader));
        CHECK(shader!=nullptr);
        if(shader) {
            UINT size=0;
            CHECK_HR(shader->GetFunction(nullptr,&size));
            CHECK(size==sizeof commentVs);
            shader->Release();
        }
        // vs_1_1 whose first def constant is 0x3F7FFFFF: the low word is 0xFFFF.
        const DWORD defVs[]={
            0xFFFE0101,                                     // vs_1_1
            0x05000051,0xA00F0000,0x3F7FFFFF,0x00000000,0x00000000,0x00000000,  // def c0
            (0x1F)|(2<<24),0x00000000,0x900F0000,           // dcl_position v0
            0x02000001,0xC00F0000,0x90E40000,               // mov oPos, v0
            0x0000FFFF,                                     // end
        };
        shader=nullptr;
        CHECK_HR(device->CreateVertexShader(defVs,&shader));
        CHECK(shader!=nullptr);
        if(shader)shader->Release();
        // ps_1_1 with the same constant: mov r0, c0.
        const DWORD defPs[]={
            0xFFFF0101,                                     // ps_1_1
            0x05000051,0xA00F0000,0x3F7FFFFF,0x00000000,0x00000000,0x00000000,  // def c0
            0x02000001,0x800F0000,0xA0E40000,               // mov r0, c0
            0x0000FFFF,                                     // end
        };
        IDirect3DPixelShader9* pixel=nullptr;
        CHECK_HR(device->CreatePixelShader(defPs,&pixel));
        CHECK(pixel!=nullptr);
        if(pixel)pixel->Release();
    }

    // Vertex declarations report their element count, terminator included, and
    // refuse a buffer that cannot hold them instead of overrunning it.
    {
        const D3DVERTEXELEMENT9 elements[]={
            {0,0,D3DDECLTYPE_FLOAT3,D3DDECLMETHOD_DEFAULT,D3DDECLUSAGE_POSITION,0},
            {0,12,D3DDECLTYPE_FLOAT2,D3DDECLMETHOD_DEFAULT,D3DDECLUSAGE_TEXCOORD,0},
            D3DDECL_END(),
        };
        IDirect3DVertexDeclaration9* declaration=nullptr;
        CHECK_HR(device->CreateVertexDeclaration(elements,&declaration));
        if(declaration) {
            UINT count=0;
            CHECK_HR(declaration->GetDeclaration(nullptr,&count));
            CHECK(count==3);   // two elements and the terminator, not bytes
            D3DVERTEXELEMENT9 readBack[3]{};
            count=3;
            CHECK_HR(declaration->GetDeclaration(readBack,&count));
            CHECK(count==3);
            CHECK(readBack[1].Usage==D3DDECLUSAGE_TEXCOORD);
            // A capacity of two cannot hold three elements.
            D3DVERTEXELEMENT9 small[2]{};
            count=2;
            CHECK_HR_IS(declaration->GetDeclaration(small,&count),D3DERR_INVALIDCALL);
            declaration->Release();
        }
    }

    // An FVF with one-float texcoords decodes them as one float, not two: the
    // size field is a two-bit mask at bit 16, not a shift count.
    {
        CHECK_HR(device->SetFVF(D3DFVF_XYZ|D3DFVF_TEX1|D3DFVF_TEXCOORDSIZE1(0)));
        CHECK_HR(device->SetFVF(D3DFVF_XYZ|D3DFVF_TEX1|D3DFVF_TEXCOORDSIZE4(0)));
    }

    // A texture with Levels=0 asks for the full chain down to 1x1.
    {
        IDirect3DTexture9* chainTexture=nullptr;
        CHECK_HR(device->CreateTexture(8,8,0,0,D3DFMT_A8R8G8B8,D3DPOOL_DEFAULT,
            &chainTexture,nullptr));
        if(chainTexture) {
            CHECK(chainTexture->GetLevelCount()==4);   // 8, 4, 2, 1
            chainTexture->Release();
        }
    }

    // The UP draw path: the primitive count is converted to vertices, and the
    // data is copied from guest memory into a dynamic buffer.
    {
        struct Vertex { float x,y,z,w; DWORD colour; };
        const Vertex vertices[3]={
            { 8.0f, 8.0f,0.0f,1.0f,0xffff0000},
            {56.0f, 8.0f,0.0f,1.0f,0xffff0000},
            {32.0f,56.0f,0.0f,1.0f,0xffff0000},
        };
        CHECK_HR(device->SetFVF(D3DFVF_XYZRHW|D3DFVF_DIFFUSE));
        CHECK_HR(device->BeginScene());
        CHECK_HR(device->DrawPrimitiveUP(D3DPT_TRIANGLELIST,1,vertices,sizeof(Vertex)));
        CHECK_HR(device->EndScene());
    }

    // An indexed UP draw whose indices start at a non-zero MinVertexIndex: the
    // array holds MinVertexIndex+NumVertices vertices, and the indices address
    // it from vertex 0. A shim that copies only NumVertices from the start, or
    // that adds MinVertexIndex again, reads the wrong vertices and draws the
    // wrong colour.
    {
        struct Vertex { float x,y,z,w; DWORD colour; };
        const Vertex vertices[5]={
            { 0.0f, 0.0f,0.0f,1.0f,0xff000000},   // black, unused
            { 0.0f, 0.0f,0.0f,1.0f,0xff000000},   // black, unused
            { 8.0f, 8.0f,0.0f,1.0f,0xff00ff00},   // green, top left
            {56.0f, 8.0f,0.0f,1.0f,0xff00ff00},   // green, top right
            {32.0f,56.0f,0.0f,1.0f,0xff00ff00},   // green, bottom middle
        };
        const unsigned short indices[3]={2,3,4};
        IDirect3DSurface9* target=nullptr;
        CHECK_HR(device->CreateRenderTarget(64,64,D3DFMT_X8R8G8B8,D3DMULTISAMPLE_NONE,0,FALSE,
            &target,nullptr));
        IDirect3DSurface9* staging=nullptr;
        CHECK_HR(device->CreateOffscreenPlainSurface(64,64,D3DFMT_X8R8G8B8,D3DPOOL_SYSTEMMEM,
            &staging,nullptr));
        if(target&&staging) {
            CHECK_HR(device->SetFVF(D3DFVF_XYZRHW|D3DFVF_DIFFUSE));
            CHECK_HR(device->SetRenderState(D3DRS_LIGHTING,FALSE));
            CHECK_HR(device->SetRenderState(D3DRS_CULLMODE,D3DCULL_NONE));
            CHECK_HR(device->SetRenderState(D3DRS_ZENABLE,FALSE));
            CHECK_HR(device->SetTextureStageState(0,D3DTSS_COLOROP,D3DTOP_SELECTARG1));
            CHECK_HR(device->SetTextureStageState(0,D3DTSS_COLORARG1,D3DTA_DIFFUSE));
            CHECK_HR(device->SetTextureStageState(0,D3DTSS_ALPHAOP,D3DTOP_SELECTARG1));
            CHECK_HR(device->SetTextureStageState(0,D3DTSS_ALPHAARG1,D3DTA_DIFFUSE));
            CHECK_HR(device->SetRenderTarget(0,target));
            CHECK_HR(device->Clear(0,nullptr,D3DCLEAR_TARGET,0xff000000,1.0f,0));
            D3DVIEWPORT9 full{0,0,64,64,0.0f,1.0f};
            CHECK_HR(device->SetViewport(&full));
            CHECK_HR(device->BeginScene());
            CHECK_HR(device->DrawIndexedPrimitiveUP(D3DPT_TRIANGLELIST,2,3,1,indices,
                D3DFMT_INDEX16,vertices,sizeof(Vertex)));
            CHECK_HR(device->EndScene());
            CHECK_HR(device->GetRenderTargetData(target,staging));
            D3DLOCKED_RECT locked{};
            CHECK_HR(staging->LockRect(&locked,nullptr,D3DLOCK_READONLY));
            if(locked.pBits) {
                const unsigned char* inside=static_cast<const unsigned char*>(locked.pBits)
                    +32*locked.Pitch+32*4;
                CHECK(inside[1]>0x80&&inside[0]<0x40&&inside[2]<0x40);   // green
            }
            CHECK_HR(staging->UnlockRect());
            CHECK_HR(device->SetRenderTarget(0,backBuffer));
        }
        if(staging)staging->Release();
        if(target)target->Release();
    }

    // The fixed-function texture-stage operations a 2D game sets, proven by
    // pixel readback. One texture, one diffuse colour, one triangle per case;
    // the expected pixel is written next to each case. The texture texel is
    // 0x80204080 (r=0x20 g=0x40 b=0x80 a=0x80), the diffuse 0xFF80C040
    // (r=0x80 g=0xC0 b=0x40), so every op lands on a distinct value.
    {
        IDirect3DSurface9* target=nullptr;
        CHECK_HR(device->CreateRenderTarget(64,64,D3DFMT_X8R8G8B8,D3DMULTISAMPLE_NONE,0,FALSE,
            &target,nullptr));
        IDirect3DSurface9* staging=nullptr;
        CHECK_HR(device->CreateOffscreenPlainSurface(64,64,D3DFMT_X8R8G8B8,D3DPOOL_SYSTEMMEM,
            &staging,nullptr));
        IDirect3DTexture9* texture=nullptr;
        CHECK_HR(device->CreateTexture(4,4,1,0,D3DFMT_A8R8G8B8,D3DPOOL_MANAGED,&texture,nullptr));
        IDirect3DVertexBuffer9* buffer=nullptr;
        CHECK_HR(device->CreateVertexBuffer(3*(4*sizeof(float)+sizeof(DWORD)+2*sizeof(float)),
            D3DUSAGE_WRITEONLY,0,D3DPOOL_MANAGED,&buffer,nullptr));
        if(target&&staging&&texture&&buffer) {
            D3DLOCKED_RECT texLocked{};
            CHECK_HR(texture->LockRect(0,&texLocked,nullptr,0));
            if(texLocked.pBits) {
                for(unsigned y=0;y<4;++y) {
                    unsigned* row=reinterpret_cast<unsigned*>(
                        static_cast<unsigned char*>(texLocked.pBits)+y*texLocked.Pitch);
                    for(unsigned x=0;x<4;++x)row[x]=0x80204080u;
                }
            }
            CHECK_HR(texture->UnlockRect(0));
            struct Vertex { float x,y,z,w; DWORD colour; float u,v; };
            Vertex* vertices=nullptr;
            CHECK_HR(buffer->Lock(0,0,reinterpret_cast<void**>(&vertices),0));
            if(vertices) {
                const Vertex data[3]={
                    { 8.0f, 8.0f,0.0f,1.0f,0xff80c040,0.5f,0.5f},
                    {56.0f, 8.0f,0.0f,1.0f,0xff80c040,0.5f,0.5f},
                    {32.0f,56.0f,0.0f,1.0f,0xff80c040,0.5f,0.5f},
                };
                for(unsigned i=0;i<3;++i)vertices[i]=data[i];
            }
            CHECK_HR(buffer->Unlock());
            CHECK_HR(device->SetStreamSource(0,buffer,0,sizeof(Vertex)));
            CHECK_HR(device->SetFVF(D3DFVF_XYZRHW|D3DFVF_DIFFUSE|D3DFVF_TEX1));
            CHECK_HR(device->SetRenderState(D3DRS_LIGHTING,FALSE));
            CHECK_HR(device->SetRenderState(D3DRS_CULLMODE,D3DCULL_NONE));
            CHECK_HR(device->SetRenderState(D3DRS_ZENABLE,FALSE));
            CHECK_HR(device->SetRenderState(D3DRS_ALPHABLENDENABLE,FALSE));
            CHECK_HR(device->SetTextureStageState(0,D3DTSS_ALPHAOP,D3DTOP_SELECTARG1));
            CHECK_HR(device->SetTextureStageState(0,D3DTSS_ALPHAARG1,D3DTA_DIFFUSE));
            CHECK_HR(device->SetTexture(0,texture));
            struct Case {
                const char* name; DWORD op,arg1,arg2,tfactor;
                unsigned char r,g,b;   // expected centre pixel
            };
            // Expected values, from the texel (r .125 g .25 b .5 a .5) and the
            // diffuse (r .5 g .75 b .25): modulate .0625/.1875/.125, add
            // .625/1/.75, subtract diffuse-texture .375/.5/-0.25, and so on.
            const Case cases[]={
                {"modulate",        D3DTOP_MODULATE,   D3DTA_TEXTURE,D3DTA_DIFFUSE,0,         0x10,0x30,0x20},
                {"modulate2x",      D3DTOP_MODULATE2X, D3DTA_TEXTURE,D3DTA_DIFFUSE,0,         0x20,0x60,0x40},
                {"modulate4x",      D3DTOP_MODULATE4X, D3DTA_TEXTURE,D3DTA_DIFFUSE,0,         0x40,0xc0,0x80},
                {"add",             D3DTOP_ADD,        D3DTA_TEXTURE,D3DTA_DIFFUSE,0,         0xa0,0xff,0xc0},
                {"subtract",        D3DTOP_SUBTRACT,   D3DTA_DIFFUSE,D3DTA_TEXTURE,0,         0x60,0x80,0x00},
                {"tfactor",         D3DTOP_SELECTARG1, D3DTA_TFACTOR,D3DTA_DIFFUSE,0xff305070,0x30,0x50,0x70},
                {"complement",      D3DTOP_SELECTARG1, D3DTA_DIFFUSE|D3DTA_COMPLEMENT,D3DTA_DIFFUSE,0,0x7f,0x3f,0xbf},
                {"tfactor-modulate",D3DTOP_MODULATE,   D3DTA_TEXTURE,D3DTA_TFACTOR,0xff305070,0x06,0x14,0x38},
                {"alpha-replicate", D3DTOP_MODULATE,   D3DTA_TEXTURE|D3DTA_ALPHAREPLICATE,D3DTA_DIFFUSE,0,0x40,0x60,0x20},
            };
            for(const Case& c:cases) {
                CHECK_HR(device->SetTextureStageState(0,D3DTSS_COLOROP,c.op));
                CHECK_HR(device->SetTextureStageState(0,D3DTSS_COLORARG1,c.arg1));
                CHECK_HR(device->SetTextureStageState(0,D3DTSS_COLORARG2,c.arg2));
                CHECK_HR(device->SetRenderState(D3DRS_TEXTUREFACTOR,c.tfactor));
                CHECK_HR(device->SetRenderTarget(0,target));
                CHECK_HR(device->Clear(0,nullptr,D3DCLEAR_TARGET,0xff000000,1.0f,0));
                D3DVIEWPORT9 full{0,0,64,64,0.0f,1.0f};
                CHECK_HR(device->SetViewport(&full));
                CHECK_HR(device->BeginScene());
                CHECK_HR(device->DrawPrimitive(D3DPT_TRIANGLELIST,0,1));
                CHECK_HR(device->EndScene());
                CHECK_HR(device->GetRenderTargetData(target,staging));
                D3DLOCKED_RECT locked{};
                CHECK_HR(staging->LockRect(&locked,nullptr,D3DLOCK_READONLY));
                if(locked.pBits) {
                    const unsigned char* p=static_cast<const unsigned char*>(locked.pBits)
                        +32*locked.Pitch+32*4;
                    // p is BGRA; c.r/g/b are RGB. Two counts of rounding.
                    out(c.name);out(" bgra=");
                    outHex("",unsigned(p[0])|unsigned(p[1])<<8|unsigned(p[2])<<16);
                    CHECK(p[2]>c.r-3&&p[2]<c.r+3);   // red
                    CHECK(p[1]>c.g-3&&p[1]<c.g+3);   // green
                    CHECK(p[0]>c.b-3&&p[0]<c.b+3);   // blue
                }
                CHECK_HR(staging->UnlockRect());
            }
            CHECK_HR(device->SetTexture(0,nullptr));
            CHECK_HR(device->SetRenderTarget(0,backBuffer));
        }
        if(buffer)buffer->Release();
        if(texture)texture->Release();
        if(staging)staging->Release();
        if(target)target->Release();
    }

    // Queries. D3D9 lets a game ask first whether a query type exists: a null
    // result pointer is that probe and must create nothing.
    const ULONG deviceRefs=refsOf(device);
    {
        const D3DQUERYTYPE supported[]={D3DQUERYTYPE_EVENT,D3DQUERYTYPE_OCCLUSION,D3DQUERYTYPE_TIMESTAMP,
            D3DQUERYTYPE_TIMESTAMPDISJOINT,D3DQUERYTYPE_TIMESTAMPFREQ};
        for(D3DQUERYTYPE type:supported) {
            HRESULT hr=device->CreateQuery(type,nullptr);
            if(type==D3DQUERYTYPE_EVENT||type==D3DQUERYTYPE_OCCLUSION)CHECK_HR_IS(hr,D3D_OK);
            else {
                // Timestamps need host support; a host that refuses them must say
                // so with NOTAVAILABLE, never with a crash or another code.
                if(hr!=D3D_OK)outHex("INFO host refuses timestamp query type=",type);
                CHECK(hr==D3D_OK||hr==D3DERR_NOTAVAILABLE);
            }
        }
        CHECK(refsOf(device)==deviceRefs);   // the probes created nothing
        const D3DQUERYTYPE unsupported[]={D3DQUERYTYPE_VCACHE,D3DQUERYTYPE_RESOURCEMANAGER,
            D3DQUERYTYPE_VERTEXSTATS,D3DQUERYTYPE_PIPELINETIMINGS,D3DQUERYTYPE_BANDWIDTHTIMINGS,
            D3DQUERYTYPE(7),D3DQUERYTYPE(99)};
        for(D3DQUERYTYPE type:unsupported) {
            CHECK_HR_IS(device->CreateQuery(type,nullptr),D3DERR_NOTAVAILABLE);
            IDirect3DQuery9* none=reinterpret_cast<IDirect3DQuery9*>(1);
            CHECK_HR_IS(device->CreateQuery(type,&none),D3DERR_NOTAVAILABLE);
            CHECK(none==nullptr);
        }
    }

    // EVENT: signalled once the GPU has reached the END, and D3D9 calls an event
    // that was never issued signalled too.
    {
        IDirect3DQuery9* event=nullptr;
        CHECK_HR(device->CreateQuery(D3DQUERYTYPE_EVENT,&event));
        CHECK(event!=nullptr);
        if(event) {
            CHECK(event->GetType()==D3DQUERYTYPE_EVENT);
            CHECK(event->GetDataSize()==sizeof(BOOL));
            CHECK(refsOf(device)==deviceRefs+1);   // the query holds its device
            IDirect3DDevice9* queryDevice=nullptr;
            CHECK_HR(event->GetDevice(&queryDevice));
            CHECK(queryDevice==static_cast<IDirect3DDevice9*>(device));
            CHECK(refsOf(device)==deviceRefs+2);   // GetDevice adds its own
            if(queryDevice)queryDevice->Release();
            CHECK_HR_IS(event->GetDevice(nullptr),D3DERR_INVALIDCALL);
            void* unknown=nullptr;
            CHECK_HR(event->QueryInterface(__uuidof(IDirect3DQuery9),&unknown));
            if(unknown)static_cast<IUnknown*>(unknown)->Release();
            CHECK_HR_IS(event->QueryInterface(__uuidof(IDirect3DDevice9),&unknown),E_NOINTERFACE);

            BOOL signalled=FALSE;
            CHECK_HR_IS(event->GetData(&signalled,sizeof signalled,0),S_OK);
            CHECK(signalled==TRUE);
            // Only an END exists for an event; the other flag combinations do not.
            CHECK_HR_IS(event->Issue(D3DISSUE_BEGIN),D3DERR_INVALIDCALL);
            CHECK_HR_IS(event->Issue(0),D3DERR_INVALIDCALL);
            CHECK_HR_IS(event->Issue(D3DISSUE_BEGIN|D3DISSUE_END),D3DERR_INVALIDCALL);
            CHECK_HR_IS(event->Issue(4),D3DERR_INVALIDCALL);
            CHECK_HR_IS(event->Issue(0x80000000u),D3DERR_INVALIDCALL);
            CHECK_HR(event->Issue(D3DISSUE_END));
            signalled=FALSE;
            CHECK_HR_IS(drain(event,&signalled,sizeof signalled),S_OK);
            CHECK(signalled==TRUE);
            // A readiness probe takes no buffer, and a size without a buffer is refused.
            CHECK_HR_IS(event->GetData(nullptr,0,D3DGETDATA_FLUSH),S_OK);
            CHECK_HR_IS(event->GetData(&signalled,0,D3DGETDATA_FLUSH),S_OK);
            CHECK_HR_IS(event->GetData(nullptr,sizeof(BOOL),0),D3DERR_INVALIDCALL);
            CHECK_HR_IS(event->GetData(&signalled,sizeof signalled,2),D3DERR_INVALIDCALL);
            CHECK_HR_IS(event->GetData(&signalled,sizeof signalled,0x80),D3DERR_INVALIDCALL);
            // The copy is capped at both the caller's size and the data's size.
            unsigned char bytes[8];
            for(unsigned i=0;i<8;++i)bytes[i]=0xaa;
            CHECK_HR_IS(event->GetData(bytes,2,D3DGETDATA_FLUSH),S_OK);
            CHECK(bytes[0]==1&&bytes[1]==0&&bytes[2]==0xaa);
            for(unsigned i=0;i<8;++i)bytes[i]=0xaa;
            CHECK_HR_IS(event->GetData(bytes,8,D3DGETDATA_FLUSH),S_OK);
            CHECK(bytes[0]==1&&bytes[3]==0&&bytes[4]==0xaa&&bytes[7]==0xaa);
            event->Release();
            CHECK(refsOf(device)==deviceRefs);
        }
    }

    // OCCLUSION counts the pixels that pass between BEGIN and END: a visible
    // triangle counts, and so does nothing when the draw misses the target, so a
    // query that always answers one value cannot pass both.
    {
        IDirect3DSurface9* target=nullptr;
        CHECK_HR(device->CreateRenderTarget(64,64,D3DFMT_X8R8G8B8,D3DMULTISAMPLE_NONE,0,FALSE,
            &target,nullptr));
        IDirect3DQuery9* occlusion=nullptr;
        CHECK_HR(device->CreateQuery(D3DQUERYTYPE_OCCLUSION,&occlusion));
        if(target&&occlusion) {
            CHECK(occlusion->GetType()==D3DQUERYTYPE_OCCLUSION);
            CHECK(occlusion->GetDataSize()==sizeof(DWORD));
            struct Vertex { float x,y,z,w; DWORD colour; };
            const Vertex visible[3]={
                { 8.0f, 8.0f,0.0f,1.0f,0xffff0000},
                {56.0f, 8.0f,0.0f,1.0f,0xffff0000},
                {32.0f,56.0f,0.0f,1.0f,0xffff0000},
            };
            Vertex outside[3];
            for(unsigned i=0;i<3;++i){outside[i]=visible[i];outside[i].x+=200.0f;}   // off the 64x64 target
            CHECK_HR(device->SetFVF(D3DFVF_XYZRHW|D3DFVF_DIFFUSE));
            CHECK_HR(device->SetRenderState(D3DRS_LIGHTING,FALSE));
            CHECK_HR(device->SetRenderState(D3DRS_CULLMODE,D3DCULL_NONE));
            CHECK_HR(device->SetRenderState(D3DRS_ZENABLE,FALSE));
            CHECK_HR(device->SetTextureStageState(0,D3DTSS_COLOROP,D3DTOP_SELECTARG1));
            CHECK_HR(device->SetTextureStageState(0,D3DTSS_COLORARG1,D3DTA_DIFFUSE));
            CHECK_HR(device->SetTextureStageState(0,D3DTSS_ALPHAOP,D3DTOP_SELECTARG1));
            CHECK_HR(device->SetTextureStageState(0,D3DTSS_ALPHAARG1,D3DTA_DIFFUSE));
            CHECK_HR(device->SetRenderTarget(0,target));
            D3DVIEWPORT9 full{0,0,64,64,0.0f,1.0f};
            CHECK_HR(device->SetViewport(&full));
            CHECK_HR(device->Clear(0,nullptr,D3DCLEAR_TARGET,0xff000000,1.0f,0));

            DWORD pixels=0xdeadbeef;
            CHECK_HR(device->BeginScene());
            CHECK_HR(occlusion->Issue(D3DISSUE_BEGIN));
            // An open interval has no answer yet, and never hangs the caller.
            CHECK_HR_IS(occlusion->GetData(&pixels,sizeof pixels,0),S_FALSE);
            CHECK_HR(device->DrawPrimitiveUP(D3DPT_TRIANGLELIST,1,visible,sizeof(Vertex)));
            CHECK_HR(occlusion->Issue(D3DISSUE_END));
            CHECK_HR(device->EndScene());
            CHECK_HR_IS(drain(occlusion,&pixels,sizeof pixels),S_OK);
            outNum("INFO occlusion visible pixels=",pixels);
            // The triangle covers about 1152 pixels.
            CHECK(pixels>=900&&pixels<=1400);

            // The same query object restarts on a new BEGIN.
            pixels=0xdeadbeef;
            CHECK_HR(device->BeginScene());
            CHECK_HR(occlusion->Issue(D3DISSUE_BEGIN));
            CHECK_HR(device->DrawPrimitiveUP(D3DPT_TRIANGLELIST,1,outside,sizeof(Vertex)));
            CHECK_HR(occlusion->Issue(D3DISSUE_END));
            CHECK_HR(device->EndScene());
            CHECK_HR_IS(drain(occlusion,&pixels,sizeof pixels),S_OK);
            CHECK(pixels==0);

            // A bracket with no draw, and an END with no BEGIN, both count nothing.
            pixels=0xdeadbeef;
            CHECK_HR(occlusion->Issue(D3DISSUE_BEGIN));
            CHECK_HR(occlusion->Issue(D3DISSUE_END));
            CHECK_HR_IS(drain(occlusion,&pixels,sizeof pixels),S_OK);
            CHECK(pixels==0);
            pixels=0xdeadbeef;
            CHECK_HR(occlusion->Issue(D3DISSUE_END));
            CHECK_HR_IS(drain(occlusion,&pixels,sizeof pixels),S_OK);
            CHECK(pixels==0);
            // A second BEGIN before the END restarts the count rather than failing.
            CHECK_HR(occlusion->Issue(D3DISSUE_BEGIN));
            CHECK_HR(occlusion->Issue(D3DISSUE_BEGIN));
            CHECK_HR(occlusion->Issue(D3DISSUE_END));
            CHECK_HR_IS(drain(occlusion,&pixels,sizeof pixels),S_OK);
            CHECK_HR_IS(occlusion->Issue(0),D3DERR_INVALIDCALL);
            CHECK_HR_IS(occlusion->GetData(&pixels,sizeof pixels,0x10),D3DERR_INVALIDCALL);
            CHECK_HR(device->SetRenderTarget(0,backBuffer));
        }
        if(occlusion)occlusion->Release();
        if(target)target->Release();
    }

    // TIMESTAMP, TIMESTAMPDISJOINT and TIMESTAMPFREQ. A host without timestamp
    // support refuses the creation (reported above); everything else is asserted.
    {
        IDirect3DQuery9* stamp=nullptr;
        IDirect3DQuery9* later=nullptr;
        if(device->CreateQuery(D3DQUERYTYPE_TIMESTAMP,nullptr)==D3D_OK) {
            CHECK_HR(device->CreateQuery(D3DQUERYTYPE_TIMESTAMP,&stamp));
            CHECK_HR(device->CreateQuery(D3DQUERYTYPE_TIMESTAMP,&later));
        }
        if(stamp&&later) {
            CHECK(stamp->GetType()==D3DQUERYTYPE_TIMESTAMP);
            CHECK(stamp->GetDataSize()==sizeof(UINT64));
            CHECK_HR_IS(stamp->Issue(D3DISSUE_BEGIN),D3DERR_INVALIDCALL);
            UINT64 first=0,second=0;
            CHECK_HR(stamp->Issue(D3DISSUE_END));
            CHECK_HR_IS(drain(stamp,&first,sizeof first),S_OK);
            CHECK_HR(later->Issue(D3DISSUE_END));
            CHECK_HR_IS(drain(later,&second,sizeof second),S_OK);
            outHex("INFO timestamps first=",first);outHex("INFO timestamps second=",second);
            CHECK(first!=0&&second>=first);   // the clock only moves forward
            // A buffer smaller than the data gets the leading bytes only.
            unsigned char bytes[8];
            for(unsigned i=0;i<8;++i)bytes[i]=0xaa;
            CHECK_HR_IS(stamp->GetData(bytes,4,D3DGETDATA_FLUSH),S_OK);
            CHECK(bytes[4]==0xaa&&bytes[7]==0xaa);
        }
        if(later)later->Release();
        if(stamp)stamp->Release();

        IDirect3DQuery9* disjoint=nullptr;
        IDirect3DQuery9* frequency=nullptr;
        if(device->CreateQuery(D3DQUERYTYPE_TIMESTAMPDISJOINT,nullptr)==D3D_OK)
            CHECK_HR(device->CreateQuery(D3DQUERYTYPE_TIMESTAMPDISJOINT,&disjoint));
        if(device->CreateQuery(D3DQUERYTYPE_TIMESTAMPFREQ,nullptr)==D3D_OK)
            CHECK_HR(device->CreateQuery(D3DQUERYTYPE_TIMESTAMPFREQ,&frequency));
        if(disjoint) {
            CHECK(disjoint->GetType()==D3DQUERYTYPE_TIMESTAMPDISJOINT);
            CHECK(disjoint->GetDataSize()==sizeof(BOOL));
            BOOL broken=0xdeadbeef;
            CHECK_HR(disjoint->Issue(D3DISSUE_BEGIN));
            CHECK_HR(disjoint->Issue(D3DISSUE_END));
            CHECK_HR_IS(drain(disjoint,&broken,sizeof broken),S_OK);
            CHECK(broken==FALSE);   // nothing disturbed the clock; also proves it is not the frequency field
            // END alone is an empty interval, as for the other bracketed type.
            broken=0xdeadbeef;
            CHECK_HR(disjoint->Issue(D3DISSUE_END));
            CHECK_HR_IS(drain(disjoint,&broken,sizeof broken),S_OK);
            CHECK(broken==FALSE);
            CHECK_HR_IS(disjoint->Issue(0),D3DERR_INVALIDCALL);
        }
        if(frequency) {
            CHECK(frequency->GetType()==D3DQUERYTYPE_TIMESTAMPFREQ);
            CHECK(frequency->GetDataSize()==sizeof(UINT64));
            // D3D9 has no BEGIN for it; the shim brackets the D3D11 query itself.
            CHECK_HR_IS(frequency->Issue(D3DISSUE_BEGIN),D3DERR_INVALIDCALL);
            UINT64 hertz=0;
            CHECK_HR(frequency->Issue(D3DISSUE_END));
            CHECK_HR_IS(drain(frequency,&hertz,sizeof hertz),S_OK);
            outHex("INFO timestamp frequency=",hertz);
            CHECK(hertz>1);
            // Asking again answers the same clock.
            UINT64 again=0;
            CHECK_HR(frequency->Issue(D3DISSUE_END));
            CHECK_HR_IS(drain(frequency,&again,sizeof again),S_OK);
            CHECK(again==hertz);
        }
        if(frequency)frequency->Release();
        if(disjoint)disjoint->Release();
    }

    // State blocks. Every section proves a restore twice: the Get* calls read
    // the state back, and a draw whose pixel depends on it reads it again.
    {
        const ULONG blockBase=refsOf(device);
        IDirect3DSurface9* target=nullptr;
        IDirect3DSurface9* staging=nullptr;
        CHECK_HR(device->CreateRenderTarget(64,64,D3DFMT_X8R8G8B8,D3DMULTISAMPLE_NONE,0,FALSE,&target,nullptr));
        CHECK_HR(device->CreateOffscreenPlainSurface(64,64,D3DFMT_X8R8G8B8,D3DPOOL_SYSTEMMEM,&staging,nullptr));
        IDirect3DVertexBuffer9* red=colourTriangle(device,0xffff0000);
        IDirect3DVertexBuffer9* blue=colourTriangle(device,0xff0000ff);
        IDirect3DVertexBuffer9* clip=clipTriangle(device);
        IDirect3DTexture9* texA=nullptr;
        IDirect3DTexture9* texB=nullptr;
        CHECK_HR(device->CreateTexture(2,2,1,0,D3DFMT_A8R8G8B8,D3DPOOL_MANAGED,&texA,nullptr));
        CHECK_HR(device->CreateTexture(2,2,1,0,D3DFMT_A8R8G8B8,D3DPOOL_MANAGED,&texB,nullptr));
        IDirect3DIndexBuffer9* ibA=nullptr;
        IDirect3DIndexBuffer9* ibB=nullptr;
        CHECK_HR(device->CreateIndexBuffer(12,D3DUSAGE_WRITEONLY,D3DFMT_INDEX16,D3DPOOL_MANAGED,&ibA,nullptr));
        CHECK_HR(device->CreateIndexBuffer(12,D3DUSAGE_WRITEONLY,D3DFMT_INDEX16,D3DPOOL_MANAGED,&ibB,nullptr));
        IDirect3DVertexShader9* vsPass=nullptr;
        IDirect3DVertexShader9* vsOffset=nullptr;
        IDirect3DPixelShader9* psC0=nullptr;
        IDirect3DPixelShader9* psC1=nullptr;
        CHECK_HR(device->CreateVertexShader(passVs,&vsPass));
        CHECK_HR(device->CreateVertexShader(offsetVs,&vsOffset));
        CHECK_HR(device->CreatePixelShader(constantPs0,&psC0));
        CHECK_HR(device->CreatePixelShader(constantPs1,&psC1));
        const D3DVERTEXELEMENT9 positionOnly[]={
            {0,0,D3DDECLTYPE_FLOAT3,D3DDECLMETHOD_DEFAULT,D3DDECLUSAGE_POSITION,0},D3DDECL_END()};
        IDirect3DVertexDeclaration9* declA=nullptr;
        CHECK_HR(device->CreateVertexDeclaration(positionOnly,&declA));
        const bool ready=target&&staging&&red&&blue&&clip&&texA&&texB&&ibA&&ibB&&vsPass&&vsOffset
            &&psC0&&psC1&&declA;
        IDirect3DBaseTexture9* baseA=texA;
        IDirect3DBaseTexture9* baseB=texB;
        const D3DVIEWPORT9 vpA{0,0,64,64,0.0f,1.0f};
        const D3DVIEWPORT9 vpB{0,0,32,32,0.25f,0.75f};
        const RECT scissorA{0,0,64,64};
        const RECT scissorB{0,0,16,16};
        D3DMATRIX worldA{};worldA._11=worldA._22=worldA._33=worldA._44=1.0f;
        D3DMATRIX worldB=worldA;worldB._11=2.0f;worldB._41=3.0f;
        D3DMATRIX viewA=worldA;
        D3DMATRIX viewB=worldA;viewB._42=5.0f;
        D3DMATRIX projectionA=worldA;
        D3DMATRIX projectionB=worldA;projectionB._33=0.5f;
        D3DMATERIAL9 materialA{};materialA.Diffuse.r=1.0f;materialA.Diffuse.a=1.0f;
        D3DMATERIAL9 materialB{};materialB.Diffuse.g=1.0f;materialB.Diffuse.a=0.5f;
        const DWORD fvf0=D3DFVF_XYZRHW|D3DFVF_DIFFUSE;
        const DWORD fvf1=D3DFVF_XYZRHW|D3DFVF_DIFFUSE|D3DFVF_TEX1;
        const DWORD fvf2=D3DFVF_XYZRHW|D3DFVF_DIFFUSE|D3DFVF_TEX2;
        const DWORD fvf3=D3DFVF_XYZRHW|D3DFVF_DIFFUSE|D3DFVF_TEX3;
        const unsigned stride=sizeof(ColourVertex);
        // Read-backs. Each returns what the device holds without keeping a
        // reference, which is safe because the caller holds the object too.
        auto rs=[&](D3DRENDERSTATETYPE s){DWORD v=0xdeadbeef;device->GetRenderState(s,&v);return v;};
        auto ts=[&](DWORD stage,D3DTEXTURESTAGESTATETYPE t){DWORD v=0xdeadbeef;
            device->GetTextureStageState(stage,t,&v);return v;};
        auto ss=[&](DWORD sampler,D3DSAMPLERSTATETYPE t){DWORD v=0xdeadbeef;
            device->GetSamplerState(sampler,t,&v);return v;};
        auto texOf=[&](DWORD stage){IDirect3DBaseTexture9* t=nullptr;device->GetTexture(stage,&t);
            if(t)t->Release();return t;};
        auto streamOf=[&](UINT s,UINT* offset,UINT* strideOut){IDirect3DVertexBuffer9* b=nullptr;
            *offset=0xdead;*strideOut=0xdead;device->GetStreamSource(s,&b,offset,strideOut);
            if(b)b->Release();return b;};
        auto indicesOf=[&](){IDirect3DIndexBuffer9* b=nullptr;device->GetIndices(&b);if(b)b->Release();return b;};
        auto vsOf=[&](){IDirect3DVertexShader9* s=nullptr;device->GetVertexShader(&s);if(s)s->Release();return s;};
        auto psOf=[&](){IDirect3DPixelShader9* s=nullptr;device->GetPixelShader(&s);if(s)s->Release();return s;};
        auto declOf=[&](){IDirect3DVertexDeclaration9* d=nullptr;device->GetVertexDeclaration(&d);
            if(d)d->Release();return d;};
        auto fvfOf=[&](){DWORD v=0xdeadbeef;device->GetFVF(&v);return v;};
        auto vsConst=[&](UINT reg){float v[4]={-1,-1,-1,-1};device->GetVertexShaderConstantF(reg,v,1);return v[0];};
        auto psConst=[&](UINT reg){float v[4]={-1,-1,-1,-1};device->GetPixelShaderConstantF(reg,v,1);return v[0];};
        auto viewportOf=[&](){D3DVIEWPORT9 v{};device->GetViewport(&v);return v;};
        auto scissorOf=[&](){RECT r{};device->GetScissorRect(&r);return r;};
        auto transformOf=[&](D3DTRANSFORMSTATETYPE t){D3DMATRIX m{};device->GetTransform(t,&m);return m;};
        auto diffuseOf=[&](){D3DMATERIAL9 m{};device->GetMaterial(&m);return m;};
        const D3DRENDERSTATETYPE unnamed=D3DRENDERSTATETYPE(250);   // in no half: D3DSBT_ALL only
        if(ready) {
            // ------------------------------------------------ D3DSBT_ALL
            // A known state A, a block that holds it, then a state B that
            // changes every kind of state the block covers.
            const float vc20A[4]={1,2,3,4},vc20B[4]={9,8,7,6};
            const float pc7A[4]={5,6,7,8},pc7B[4]={4,3,2,1};
            CHECK_HR(device->SetVertexShader(nullptr));
            CHECK_HR(device->SetPixelShader(nullptr));
            CHECK_HR(device->SetVertexDeclaration(nullptr));
            CHECK_HR(device->SetFVF(fvf0));
            CHECK_HR(device->SetStreamSource(0,red,0,stride));
            CHECK_HR(device->SetStreamSource(1,nullptr,0,0));
            CHECK_HR(device->SetIndices(ibA));
            CHECK_HR(device->SetTexture(0,texA));
            CHECK_HR(device->SetTexture(3,nullptr));
            CHECK_HR(device->SetRenderState(D3DRS_LIGHTING,FALSE));
            CHECK_HR(device->SetRenderState(D3DRS_CULLMODE,D3DCULL_NONE));
            CHECK_HR(device->SetRenderState(D3DRS_ZENABLE,FALSE));
            CHECK_HR(device->SetRenderState(D3DRS_ALPHABLENDENABLE,FALSE));
            CHECK_HR(device->SetRenderState(D3DRS_COLORWRITEENABLE,0xF));
            CHECK_HR(device->SetRenderState(D3DRS_SCISSORTESTENABLE,FALSE));
            CHECK_HR(device->SetRenderState(D3DRS_TEXTUREFACTOR,0xff112233));
            CHECK_HR(device->SetRenderState(D3DRS_ALPHAREF,0x10));
            CHECK_HR(device->SetRenderState(D3DRS_FILLMODE,D3DFILL_SOLID));
            CHECK_HR(device->SetRenderState(unnamed,1));
            CHECK_HR(device->SetSamplerState(0,D3DSAMP_MINFILTER,D3DTEXF_POINT));
            CHECK_HR(device->SetSamplerState(5,D3DSAMP_ADDRESSU,D3DTADDRESS_WRAP));
            CHECK_HR(device->SetTextureStageState(0,D3DTSS_COLOROP,D3DTOP_SELECTARG1));
            CHECK_HR(device->SetTextureStageState(0,D3DTSS_COLORARG1,D3DTA_DIFFUSE));
            CHECK_HR(device->SetTextureStageState(0,D3DTSS_ALPHAOP,D3DTOP_SELECTARG1));
            CHECK_HR(device->SetTextureStageState(0,D3DTSS_ALPHAARG1,D3DTA_DIFFUSE));
            CHECK_HR(device->SetTextureStageState(0,D3DTSS_TEXCOORDINDEX,0));
            CHECK_HR(device->SetTextureStageState(2,D3DTSS_ALPHAARG2,D3DTA_CURRENT));
            CHECK_HR(device->SetVertexShaderConstantF(20,vc20A,1));
            CHECK_HR(device->SetPixelShaderConstantF(7,pc7A,1));
            CHECK_HR(device->SetViewport(&vpA));
            CHECK_HR(device->SetScissorRect(&scissorA));
            CHECK_HR(device->SetTransform(D3DTS_WORLD,&worldA));
            CHECK_HR(device->SetTransform(D3DTS_VIEW,&viewA));
            CHECK_HR(device->SetTransform(D3DTS_PROJECTION,&projectionA));
            CHECK_HR(device->SetMaterial(&materialA));
            CHECK(drawAndRead(device,target,staging,32,32)==0xff0000);   // red: the draw works at all
            IDirect3DStateBlock9* all=nullptr;
            CHECK_HR(device->CreateStateBlock(D3DSBT_ALL,&all));
            CHECK(all!=nullptr);
            if(all) {
                // B, first the part a draw shows: a different stream, only the
                // red channel written, a scissor that excludes the middle, a
                // smaller viewport. Any one left behind by Apply would show.
                CHECK_HR(device->SetStreamSource(0,blue,0,stride));
                CHECK_HR(device->SetRenderState(D3DRS_COLORWRITEENABLE,D3DCOLORWRITEENABLE_RED));
                CHECK_HR(device->SetRenderState(D3DRS_SCISSORTESTENABLE,TRUE));
                CHECK_HR(device->SetScissorRect(&scissorB));
                CHECK_HR(device->SetViewport(&vpB));
                CHECK(drawAndRead(device,target,staging,32,32)==0x000000);
                // ...then everything else the block covers.
                CHECK_HR(device->SetFVF(fvf1));
                CHECK_HR(device->SetVertexDeclaration(declA));
                CHECK_HR(device->SetStreamSource(0,blue,4,16));
                CHECK_HR(device->SetStreamSource(1,red,8,20));
                CHECK_HR(device->SetIndices(ibB));
                CHECK_HR(device->SetTexture(0,texB));
                CHECK_HR(device->SetTexture(3,texA));
                CHECK_HR(device->SetVertexShader(vsPass));
                CHECK_HR(device->SetPixelShader(psC0));
                CHECK_HR(device->SetRenderState(D3DRS_LIGHTING,TRUE));
                CHECK_HR(device->SetRenderState(D3DRS_CULLMODE,D3DCULL_CW));
                CHECK_HR(device->SetRenderState(D3DRS_ZENABLE,TRUE));
                CHECK_HR(device->SetRenderState(D3DRS_ALPHABLENDENABLE,TRUE));
                CHECK_HR(device->SetRenderState(D3DRS_TEXTUREFACTOR,0xff445566));
                CHECK_HR(device->SetRenderState(D3DRS_ALPHAREF,0x77));
                CHECK_HR(device->SetRenderState(D3DRS_FILLMODE,D3DFILL_WIREFRAME));
                CHECK_HR(device->SetRenderState(unnamed,2));
                CHECK_HR(device->SetSamplerState(0,D3DSAMP_MINFILTER,D3DTEXF_LINEAR));
                CHECK_HR(device->SetSamplerState(5,D3DSAMP_ADDRESSU,D3DTADDRESS_CLAMP));
                CHECK_HR(device->SetTextureStageState(0,D3DTSS_COLOROP,D3DTOP_MODULATE));
                CHECK_HR(device->SetTextureStageState(0,D3DTSS_TEXCOORDINDEX,1));
                CHECK_HR(device->SetTextureStageState(2,D3DTSS_ALPHAARG2,D3DTA_TFACTOR));
                CHECK_HR(device->SetVertexShaderConstantF(20,vc20B,1));
                CHECK_HR(device->SetPixelShaderConstantF(7,pc7B,1));
                CHECK_HR(device->SetTransform(D3DTS_WORLD,&worldB));
                CHECK_HR(device->SetTransform(D3DTS_VIEW,&viewB));
                CHECK_HR(device->SetTransform(D3DTS_PROJECTION,&projectionB));
                CHECK_HR(device->SetMaterial(&materialB));
                // B really is B before the block is applied.
                CHECK(fvfOf()==fvf1&&declOf()==declA&&vsOf()==vsPass&&psOf()==psC0);
                CHECK_HR(all->Apply());
                UINT offset=0,strideBack=0;
                CHECK(streamOf(0,&offset,&strideBack)==red&&offset==0&&strideBack==stride);
                CHECK(streamOf(1,&offset,&strideBack)==nullptr&&offset==0&&strideBack==0);
                CHECK(indicesOf()==ibA);
                CHECK(texOf(0)==baseA&&texOf(3)==nullptr);
                CHECK(fvfOf()==fvf0&&declOf()==nullptr);
                CHECK(vsOf()==nullptr&&psOf()==nullptr);
                CHECK(rs(D3DRS_LIGHTING)==FALSE&&rs(D3DRS_CULLMODE)==D3DCULL_NONE&&rs(D3DRS_ZENABLE)==FALSE);
                CHECK(rs(D3DRS_ALPHABLENDENABLE)==FALSE&&rs(D3DRS_COLORWRITEENABLE)==0xF);
                CHECK(rs(D3DRS_SCISSORTESTENABLE)==FALSE&&rs(D3DRS_TEXTUREFACTOR)==0xff112233);
                CHECK(rs(D3DRS_ALPHAREF)==0x10&&rs(D3DRS_FILLMODE)==D3DFILL_SOLID&&rs(unnamed)==1);
                CHECK(ss(0,D3DSAMP_MINFILTER)==D3DTEXF_POINT&&ss(5,D3DSAMP_ADDRESSU)==D3DTADDRESS_WRAP);
                CHECK(ts(0,D3DTSS_COLOROP)==D3DTOP_SELECTARG1&&ts(0,D3DTSS_TEXCOORDINDEX)==0);
                CHECK(ts(2,D3DTSS_ALPHAARG2)==D3DTA_CURRENT);
                CHECK(vsConst(20)==1.0f&&psConst(7)==5.0f);
                CHECK(sameViewport(viewportOf(),vpA)&&sameRect(scissorOf(),scissorA));
                CHECK(sameMatrix(transformOf(D3DTS_WORLD),worldA)&&sameMatrix(transformOf(D3DTS_VIEW),viewA));
                CHECK(sameMatrix(transformOf(D3DTS_PROJECTION),projectionA));
                CHECK(diffuseOf().Diffuse.r==1.0f&&diffuseOf().Diffuse.g==0.0f&&diffuseOf().Diffuse.a==1.0f);
                CHECK(drawAndRead(device,target,staging,32,32)==0xff0000);   // red again
                // Apply is repeatable and leaves the device as it found it.
                CHECK_HR(all->Apply());
                CHECK(texOf(0)==baseA&&indicesOf()==ibA&&fvfOf()==fvf0);
                all->Release();
            }

            // ------------------------------ D3DSBT_PIXELSTATE / D3DSBT_VERTEXSTATE
            // Two halves of the device's state that are set independently; each
            // block must put back its own half and nothing of the other, and
            // what neither covers (streams, indices, viewport, ...) never moves.
            const DWORD dwF0=fvf0,dwF1=fvf1;
            auto setPixel=[&](unsigned w){
                CHECK_HR(device->SetRenderState(D3DRS_ALPHAREF,w?0x99:0x20));
                CHECK_HR(device->SetRenderState(D3DRS_TEXTUREFACTOR,w?0xff0a0b0c:0xff010203));
                CHECK_HR(device->SetRenderState(D3DRS_ZFUNC,w?D3DCMP_GREATER:D3DCMP_LESS));
                CHECK_HR(device->SetRenderState(D3DRS_ALPHABLENDENABLE,w?TRUE:FALSE));
                CHECK_HR(device->SetSamplerState(0,D3DSAMP_ADDRESSU,w?D3DTADDRESS_CLAMP:D3DTADDRESS_MIRROR));
                CHECK_HR(device->SetSamplerState(2,D3DSAMP_MAGFILTER,w?D3DTEXF_LINEAR:D3DTEXF_POINT));
                CHECK_HR(device->SetTextureStageState(0,D3DTSS_COLOROP,w?D3DTOP_SUBTRACT:D3DTOP_ADD));
                CHECK_HR(device->SetPixelShader(w?psC1:psC0));
                const float c3[4]={w?9.0f:1.0f,0,0,0},c200[4]={w?4.0f:3.0f,0,0,0};
                CHECK_HR(device->SetPixelShaderConstantF(3,c3,1));
                CHECK_HR(device->SetPixelShaderConstantF(200,c200,1));
            };
            auto checkPixel=[&](unsigned w){
                CHECK(rs(D3DRS_ALPHAREF)==(w?0x99u:0x20u));
                CHECK(rs(D3DRS_TEXTUREFACTOR)==(w?0xff0a0b0cu:0xff010203u));
                CHECK(rs(D3DRS_ZFUNC)==DWORD(w?D3DCMP_GREATER:D3DCMP_LESS));
                CHECK(rs(D3DRS_ALPHABLENDENABLE)==DWORD(w?TRUE:FALSE));
                CHECK(ss(0,D3DSAMP_ADDRESSU)==DWORD(w?D3DTADDRESS_CLAMP:D3DTADDRESS_MIRROR));
                CHECK(ss(2,D3DSAMP_MAGFILTER)==DWORD(w?D3DTEXF_LINEAR:D3DTEXF_POINT));
                CHECK(ts(0,D3DTSS_COLOROP)==DWORD(w?D3DTOP_SUBTRACT:D3DTOP_ADD));
                CHECK(psOf()==(w?psC1:psC0));
                CHECK(psConst(3)==(w?9.0f:1.0f)&&psConst(200)==(w?4.0f:3.0f));
            };
            auto setVertex=[&](unsigned w){
                CHECK_HR(device->SetRenderState(D3DRS_CULLMODE,w?D3DCULL_CCW:D3DCULL_CW));
                CHECK_HR(device->SetRenderState(D3DRS_LIGHTING,w?TRUE:FALSE));
                CHECK_HR(device->SetRenderState(D3DRS_AMBIENT,w?0xff808080:0xff112233));
                CHECK_HR(device->SetVertexShader(w?vsOffset:vsPass));
                const float c3[4]={w?8.0f:2.0f,0,0,0},c250[4]={w?6.0f:5.0f,0,0,0};
                CHECK_HR(device->SetVertexShaderConstantF(3,c3,1));
                CHECK_HR(device->SetVertexShaderConstantF(250,c250,1));
                // State 0 is a declaration over an FVF; state 1 is the FVF alone.
                CHECK_HR(device->SetFVF(w?dwF1:dwF0));
                if(!w)CHECK_HR(device->SetVertexDeclaration(declA));
            };
            auto checkVertex=[&](unsigned w){
                CHECK(rs(D3DRS_CULLMODE)==DWORD(w?D3DCULL_CCW:D3DCULL_CW));
                CHECK(rs(D3DRS_LIGHTING)==DWORD(w?TRUE:FALSE));
                CHECK(rs(D3DRS_AMBIENT)==(w?0xff808080u:0xff112233u));
                CHECK(vsOf()==(w?vsOffset:vsPass));
                CHECK(vsConst(3)==(w?8.0f:2.0f)&&vsConst(250)==(w?6.0f:5.0f));
                CHECK(fvfOf()==(w?dwF1:dwF0)&&declOf()==(w?nullptr:declA));
            };
            // Listed under both halves: either block puts it back.
            auto setShared=[&](unsigned w){
                CHECK_HR(device->SetRenderState(D3DRS_SHADEMODE,w?D3DSHADE_FLAT:D3DSHADE_GOURAUD));
                CHECK_HR(device->SetRenderState(D3DRS_FOGCOLOR,w?0xff00ff00:0xffff0000));
                CHECK_HR(device->SetTextureStageState(1,D3DTSS_TEXCOORDINDEX,w?3:2));
                CHECK_HR(device->SetTextureStageState(1,D3DTSS_TEXTURETRANSFORMFLAGS,
                    w?D3DTTFF_COUNT3:D3DTTFF_COUNT2));
            };
            auto checkShared=[&](unsigned w){
                CHECK(rs(D3DRS_SHADEMODE)==DWORD(w?D3DSHADE_FLAT:D3DSHADE_GOURAUD));
                CHECK(rs(D3DRS_FOGCOLOR)==(w?0xff00ff00u:0xffff0000u));
                CHECK(ts(1,D3DTSS_TEXCOORDINDEX)==(w?3u:2u));
                CHECK(ts(1,D3DTSS_TEXTURETRANSFORMFLAGS)==DWORD(w?D3DTTFF_COUNT3:D3DTTFF_COUNT2));
            };
            // In neither half: only D3DSBT_ALL covers these (including bound textures).
            auto setOther=[&](unsigned w){
                CHECK_HR(device->SetTexture(0,w?texB:texA));
                CHECK_HR(device->SetTexture(4,w?texA:nullptr));
                CHECK_HR(device->SetStreamSource(0,w?blue:red,w?4:0,stride));
                CHECK_HR(device->SetIndices(w?ibB:ibA));
                CHECK_HR(device->SetViewport(w?&vpB:&vpA));
                CHECK_HR(device->SetScissorRect(w?&scissorB:&scissorA));
                CHECK_HR(device->SetTransform(D3DTS_WORLD,w?&worldB:&worldA));
                CHECK_HR(device->SetMaterial(w?&materialB:&materialA));
                CHECK_HR(device->SetRenderState(unnamed,w?2:1));
            };
            auto checkOther=[&](unsigned w){
                UINT offset=0,strideBack=0;
                CHECK(texOf(0)==(w?baseB:baseA));
                CHECK(texOf(4)==(w?baseA:nullptr));
                CHECK(streamOf(0,&offset,&strideBack)==(w?blue:red)&&offset==(w?4u:0u)&&strideBack==stride);
                CHECK(indicesOf()==(w?ibB:ibA));
                CHECK(sameViewport(viewportOf(),w?vpB:vpA)&&sameRect(scissorOf(),w?scissorB:scissorA));
                CHECK(sameMatrix(transformOf(D3DTS_WORLD),w?worldB:worldA));
                CHECK(diffuseOf().Diffuse.g==(w?1.0f:0.0f));
                CHECK(rs(unnamed)==(w?2u:1u));
            };
            setPixel(0);setVertex(0);setShared(0);setOther(0);
            IDirect3DStateBlock9* pixelBlock=nullptr;
            IDirect3DStateBlock9* vertexBlock=nullptr;
            CHECK_HR(device->CreateStateBlock(D3DSBT_PIXELSTATE,&pixelBlock));
            CHECK_HR(device->CreateStateBlock(D3DSBT_VERTEXSTATE,&vertexBlock));
            if(pixelBlock&&vertexBlock) {
                setPixel(1);setVertex(1);setShared(1);setOther(1);
                CHECK_HR(pixelBlock->Apply());
                checkPixel(0);checkVertex(1);checkShared(0);checkOther(1);
                CHECK_HR(vertexBlock->Apply());
                checkPixel(0);checkVertex(0);checkShared(0);checkOther(1);
                // The other order, and the shared states from the other side.
                setPixel(1);setVertex(1);setShared(1);
                CHECK_HR(vertexBlock->Apply());
                checkPixel(1);checkVertex(0);checkShared(0);checkOther(1);
                setShared(1);
                CHECK_HR(pixelBlock->Apply());
                checkPixel(0);checkVertex(0);checkShared(0);checkOther(1);
                // Capture re-reads only this block's half: the pixel block takes
                // pixel state 1 while the vertex state is 0 and changes after.
                setPixel(1);setVertex(0);setShared(1);
                CHECK_HR(pixelBlock->Capture());
                setPixel(0);setVertex(1);setShared(0);
                CHECK_HR(pixelBlock->Apply());
                checkPixel(1);checkVertex(1);checkShared(1);checkOther(1);
            }
            if(pixelBlock)pixelBlock->Release();
            if(vertexBlock)vertexBlock->Release();

            // --------------------------- shader state through a real draw
            // vs: add oPos,v0,c0 (c0.x moves the triangle off screen); ps: the
            // colour in c0. Both halves are proven by the pixel they produce.
            CHECK_HR(device->SetFVF(0));
            CHECK_HR(device->SetVertexDeclaration(declA));
            CHECK_HR(device->SetStreamSource(0,clip,0,3*sizeof(float)));
            CHECK_HR(device->SetStreamSource(1,nullptr,0,0));
            CHECK_HR(device->SetViewport(&vpA));
            CHECK_HR(device->SetScissorRect(&scissorA));
            CHECK_HR(device->SetRenderState(D3DRS_CULLMODE,D3DCULL_NONE));
            CHECK_HR(device->SetRenderState(D3DRS_ZENABLE,FALSE));
            CHECK_HR(device->SetRenderState(D3DRS_ALPHABLENDENABLE,FALSE));
            CHECK_HR(device->SetRenderState(D3DRS_COLORWRITEENABLE,0xF));
            CHECK_HR(device->SetRenderState(D3DRS_SCISSORTESTENABLE,FALSE));
            CHECK_HR(device->SetVertexShader(vsOffset));
            CHECK_HR(device->SetPixelShader(psC0));
            const float zero[4]={0,0,0,0},away[4]={5,0,0,0};
            const float redC[4]={1,0,0,1},greenC[4]={0,1,0,1},blueC[4]={0,0,1,1};
            CHECK_HR(device->SetVertexShaderConstantF(0,zero,1));
            CHECK_HR(device->SetPixelShaderConstantF(0,redC,1));
            CHECK(drawAndRead(device,target,staging,32,32)==0xff0000);
            IDirect3DStateBlock9* shaderPixel=nullptr;
            IDirect3DStateBlock9* shaderVertex=nullptr;
            CHECK_HR(device->CreateStateBlock(D3DSBT_PIXELSTATE,&shaderPixel));
            CHECK_HR(device->CreateStateBlock(D3DSBT_VERTEXSTATE,&shaderVertex));
            if(shaderPixel&&shaderVertex) {
                CHECK_HR(device->SetPixelShaderConstantF(0,greenC,1));
                CHECK(drawAndRead(device,target,staging,32,32)==0x00ff00);
                CHECK_HR(device->SetVertexShaderConstantF(0,away,1));
                CHECK(drawAndRead(device,target,staging,32,32)==0x000000);   // moved off the target
                // The pixel block restores the colour; the geometry stays away.
                CHECK_HR(shaderPixel->Apply());
                CHECK(drawAndRead(device,target,staging,32,32)==0x000000);
                // The vertex block brings the geometry back, in the restored red.
                CHECK_HR(shaderVertex->Apply());
                CHECK(drawAndRead(device,target,staging,32,32)==0xff0000);
                // The vertex block leaves the pixel colour alone.
                CHECK_HR(device->SetPixelShaderConstantF(0,greenC,1));
                CHECK_HR(shaderVertex->Apply());
                CHECK(drawAndRead(device,target,staging,32,32)==0x00ff00);
                CHECK_HR(shaderPixel->Apply());
                CHECK(drawAndRead(device,target,staging,32,32)==0xff0000);
                // Another pixel shader reading c1: the block puts shader c0 back.
                CHECK_HR(device->SetPixelShader(psC1));
                CHECK_HR(device->SetPixelShaderConstantF(1,blueC,1));
                CHECK(drawAndRead(device,target,staging,32,32)==0x0000ff);
                CHECK_HR(shaderPixel->Apply());
                CHECK(psOf()==psC0);
                CHECK(drawAndRead(device,target,staging,32,32)==0xff0000);
                // Capture takes the colour now, not the one the block was made with.
                CHECK_HR(device->SetPixelShaderConstantF(0,blueC,1));
                CHECK_HR(shaderPixel->Capture());
                CHECK_HR(device->SetPixelShaderConstantF(0,greenC,1));
                CHECK(drawAndRead(device,target,staging,32,32)==0x00ff00);
                CHECK_HR(shaderPixel->Apply());
                CHECK(drawAndRead(device,target,staging,32,32)==0x0000ff);
                // And the vertex block, captured with the geometry away.
                CHECK_HR(device->SetVertexShaderConstantF(0,away,1));
                CHECK_HR(shaderVertex->Capture());
                CHECK_HR(device->SetVertexShaderConstantF(0,zero,1));
                CHECK(drawAndRead(device,target,staging,32,32)==0x0000ff);
                CHECK_HR(shaderVertex->Apply());
                CHECK(drawAndRead(device,target,staging,32,32)==0x000000);
            }
            if(shaderPixel)shaderPixel->Release();
            if(shaderVertex)shaderVertex->Release();

            // --------------------------------- BeginStateBlock / EndStateBlock
            CHECK_HR(device->SetVertexShader(nullptr));
            CHECK_HR(device->SetPixelShader(nullptr));
            CHECK_HR(device->SetFVF(fvf0));
            CHECK_HR(device->SetVertexDeclaration(declA));
            CHECK_HR(device->SetStreamSource(0,red,0,stride));
            CHECK_HR(device->SetStreamSource(1,nullptr,0,0));
            CHECK_HR(device->SetIndices(ibA));
            CHECK_HR(device->SetTexture(0,texA));
            CHECK_HR(device->SetTexture(1,nullptr));
            CHECK_HR(device->SetRenderState(D3DRS_ALPHAREF,5));
            CHECK_HR(device->SetRenderState(D3DRS_TEXTUREFACTOR,0xff000005));
            CHECK_HR(device->SetRenderState(D3DRS_ALPHAFUNC,D3DCMP_ALWAYS));
            CHECK_HR(device->SetRenderState(D3DRS_CULLMODE,D3DCULL_CW));
            CHECK_HR(device->SetSamplerState(1,D3DSAMP_MAGFILTER,D3DTEXF_POINT));
            CHECK_HR(device->SetSamplerState(2,D3DSAMP_MINFILTER,D3DTEXF_POINT));
            const float vc10A[4]={1,1,1,1},vc10B[4]={9,9,9,9},pc4A[4]={4,4,4,4};
            CHECK_HR(device->SetVertexShaderConstantF(10,vc10A,1));
            CHECK_HR(device->SetPixelShaderConstantF(4,pc4A,1));
            CHECK_HR(device->SetViewport(&vpA));
            CHECK_HR(device->SetScissorRect(&scissorA));
            CHECK_HR(device->SetTransform(D3DTS_WORLD,&worldA));
            CHECK_HR(device->SetTransform(D3DTS_VIEW,&viewA));
            CHECK_HR(device->SetMaterial(&materialA));
            const ULONG texARefs=refsOf(texA),texBRefs=refsOf(texB),blueRefs=refsOf(blue);
            IDirect3DStateBlock9* recorded=nullptr;
            CHECK_HR(device->BeginStateBlock());
            CHECK(refsOf(device)==blockBase);   // a recording holds no reference on the device
            CHECK_HR_IS(device->BeginStateBlock(),D3DERR_INVALIDCALL);
            IDirect3DStateBlock9* refused=reinterpret_cast<IDirect3DStateBlock9*>(device);
            CHECK_HR_IS(device->CreateStateBlock(D3DSBT_ALL,&refused),D3DERR_INVALIDCALL);
            CHECK(refused==nullptr);
            // Arguments are still validated while recording.
            CHECK_HR_IS(device->SetRenderState(D3DRENDERSTATETYPE(256),1),D3DERR_INVALIDCALL);
            CHECK_HR_IS(device->SetTexture(16,nullptr),D3DERR_INVALIDCALL);
            CHECK_HR_IS(device->SetStreamSource(16,nullptr,0,0),D3DERR_INVALIDCALL);
            CHECK_HR_IS(device->SetViewport(nullptr),D3DERR_INVALIDCALL);
            CHECK_HR_IS(device->SetVertexShaderConstantF(255,vc10B,2),D3DERR_INVALIDCALL);
            CHECK_HR_IS(device->SetTransform(D3DTS_WORLD,nullptr),D3DERR_INVALIDCALL);
            // The recorded calls.
            CHECK_HR(device->SetRenderState(D3DRS_ALPHAREF,77));
            CHECK_HR(device->SetRenderState(D3DRS_TEXTUREFACTOR,0xff00ff00));
            CHECK_HR(device->SetTexture(0,texA));   // recorded twice: the second wins
            CHECK_HR(device->SetTexture(0,texB));
            CHECK_HR(device->SetSamplerState(1,D3DSAMP_MAGFILTER,D3DTEXF_LINEAR));
            CHECK_HR(device->SetVertexShaderConstantF(10,vc10B,1));
            CHECK_HR(device->SetStreamSource(1,blue,4,20));
            CHECK_HR(device->SetViewport(&vpB));
            CHECK_HR(device->SetScissorRect(&scissorB));
            CHECK_HR(device->SetTransform(D3DTS_WORLD,&worldB));
            D3DMATRIX shift=worldA;shift._41=2.0f;
            CHECK_HR(device->MultiplyTransform(D3DTS_VIEW,&shift));
            CHECK_HR(device->SetMaterial(&materialB));
            CHECK_HR(device->SetFVF(fvf1));
            // Nothing above reached the device.
            CHECK(rs(D3DRS_ALPHAREF)==5&&rs(D3DRS_TEXTUREFACTOR)==0xff000005);
            CHECK(texOf(0)==baseA&&ss(1,D3DSAMP_MAGFILTER)==D3DTEXF_POINT&&vsConst(10)==1.0f);
            UINT recOffset=0,recStride=0;
            CHECK(streamOf(1,&recOffset,&recStride)==nullptr);
            CHECK(sameViewport(viewportOf(),vpA)&&sameRect(scissorOf(),scissorA));
            CHECK(sameMatrix(transformOf(D3DTS_WORLD),worldA)&&sameMatrix(transformOf(D3DTS_VIEW),viewA));
            CHECK(diffuseOf().Diffuse.r==1.0f&&fvfOf()==fvf0&&declOf()==declA);
            // The block holds what it recorded: texB and blue, and not the
            // texA it recorded first and replaced.
            CHECK(refsOf(texB)==texBRefs+1&&refsOf(blue)==blueRefs+1&&refsOf(texA)==texARefs);
            // A null result pointer is refused and recording carries on.
            CHECK_HR_IS(device->EndStateBlock(nullptr),D3DERR_INVALIDCALL);
            CHECK_HR_IS(device->BeginStateBlock(),D3DERR_INVALIDCALL);
            CHECK_HR(device->EndStateBlock(&recorded));
            CHECK(recorded!=nullptr);
            CHECK(refsOf(device)==blockBase+1);
            IDirect3DStateBlock9* again=recorded;
            CHECK_HR_IS(device->EndStateBlock(&again),D3DERR_INVALIDCALL);
            CHECK(again==nullptr);
            CHECK_HR_IS(device->EndStateBlock(nullptr),D3DERR_INVALIDCALL);
            if(recorded) {
                // States the block did not record, set differently on the device.
                CHECK_HR(device->SetRenderState(D3DRS_ALPHAFUNC,D3DCMP_NEVER));
                CHECK_HR(device->SetRenderState(D3DRS_CULLMODE,D3DCULL_NONE));
                CHECK_HR(device->SetSamplerState(2,D3DSAMP_MINFILTER,D3DTEXF_LINEAR));
                CHECK_HR(device->SetTexture(1,texB));
                CHECK_HR(device->SetStreamSource(0,blue,0,stride));
                const float pc4B[4]={6,6,6,6};
                CHECK_HR(device->SetPixelShaderConstantF(4,pc4B,1));
                CHECK_HR(recorded->Apply());
                CHECK(rs(D3DRS_ALPHAREF)==77&&rs(D3DRS_TEXTUREFACTOR)==0xff00ff00);
                CHECK(texOf(0)==baseB&&ss(1,D3DSAMP_MAGFILTER)==D3DTEXF_LINEAR&&vsConst(10)==9.0f);
                CHECK(streamOf(1,&recOffset,&recStride)==blue&&recOffset==4&&recStride==20);
                CHECK(sameViewport(viewportOf(),vpB)&&sameRect(scissorOf(),scissorB));
                CHECK(sameMatrix(transformOf(D3DTS_WORLD),worldB));
                CHECK(transformOf(D3DTS_VIEW)._41==2.0f&&transformOf(D3DTS_VIEW)._11==1.0f);   // viewA x shift
                CHECK(diffuseOf().Diffuse.g==1.0f&&fvfOf()==fvf1&&declOf()==nullptr);
                // ...and nothing it did not.
                CHECK(rs(D3DRS_ALPHAFUNC)==D3DCMP_NEVER&&rs(D3DRS_CULLMODE)==D3DCULL_NONE);
                CHECK(ss(2,D3DSAMP_MINFILTER)==D3DTEXF_LINEAR&&texOf(1)==baseB&&psConst(4)==6.0f);
                CHECK(streamOf(0,&recOffset,&recStride)==blue);
                CHECK(sameMatrix(transformOf(D3DTS_PROJECTION),projectionA)&&indicesOf()==ibA);
                // Capture re-reads the recorded subset only.
                CHECK_HR(device->SetRenderState(D3DRS_ALPHAREF,1));
                CHECK_HR(device->SetTexture(0,texA));
                const float vc10C[4]={2,2,2,2};
                CHECK_HR(device->SetVertexShaderConstantF(10,vc10C,1));
                CHECK_HR(device->SetStreamSource(1,red,0,16));
                CHECK_HR(device->SetViewport(&vpA));
                CHECK_HR(device->SetFVF(fvf2));
                CHECK_HR(device->SetTransform(D3DTS_WORLD,&worldA));
                CHECK_HR(device->SetRenderState(D3DRS_ALPHAFUNC,D3DCMP_ALWAYS));
                CHECK_HR(device->SetTexture(1,nullptr));
                CHECK_HR(device->SetStreamSource(0,red,0,stride));
                CHECK_HR(recorded->Capture());
                CHECK_HR(device->SetRenderState(D3DRS_ALPHAREF,2));
                CHECK_HR(device->SetTexture(0,nullptr));
                CHECK_HR(device->SetVertexShaderConstantF(10,vc10B,1));
                CHECK_HR(device->SetStreamSource(1,nullptr,0,0));
                CHECK_HR(device->SetViewport(&vpB));
                CHECK_HR(device->SetFVF(fvf3));
                CHECK_HR(device->SetTransform(D3DTS_WORLD,&worldB));
                CHECK_HR(device->SetRenderState(D3DRS_ALPHAFUNC,D3DCMP_GREATER));
                CHECK_HR(device->SetTexture(1,texA));
                CHECK_HR(device->SetStreamSource(0,nullptr,0,0));
                CHECK_HR(recorded->Apply());
                CHECK(rs(D3DRS_ALPHAREF)==1&&texOf(0)==baseA&&vsConst(10)==2.0f);
                CHECK(streamOf(1,&recOffset,&recStride)==red&&recOffset==0&&recStride==16);
                CHECK(sameViewport(viewportOf(),vpA)&&fvfOf()==fvf2&&sameMatrix(transformOf(D3DTS_WORLD),worldA));
                CHECK(rs(D3DRS_ALPHAFUNC)==D3DCMP_GREATER&&texOf(1)==baseA);
                CHECK(streamOf(0,&recOffset,&recStride)==nullptr);
                recorded->Release();
            }
            CHECK(refsOf(device)==blockBase);

            // --------------------------------------- lifetime and error paths
            IDirect3DStateBlock9* probe=nullptr;
            CHECK_HR(device->CreateStateBlock(D3DSBT_PIXELSTATE,&probe));
            if(probe) {
                CHECK(refsOf(device)==blockBase+1);   // the block holds its device
                IDirect3DDevice9* got=nullptr;
                CHECK_HR(probe->GetDevice(&got));
                CHECK(got==static_cast<IDirect3DDevice9*>(device));
                CHECK(refsOf(device)==blockBase+2);
                if(got)got->Release();
                CHECK_HR_IS(probe->GetDevice(nullptr),D3DERR_INVALIDCALL);
                IUnknown* unknown=nullptr;
                IDirect3DStateBlock9* same=nullptr;
                void* wrong=reinterpret_cast<void*>(probe);
                CHECK_HR(probe->QueryInterface(__uuidof(IUnknown),reinterpret_cast<void**>(&unknown)));
                CHECK_HR(probe->QueryInterface(__uuidof(IDirect3DStateBlock9),reinterpret_cast<void**>(&same)));
                CHECK(same==probe);
                CHECK_HR_IS(probe->QueryInterface(__uuidof(IDirect3DDevice9),&wrong),E_NOINTERFACE);
                CHECK(wrong==nullptr);
                CHECK_HR_IS(probe->QueryInterface(__uuidof(IUnknown),nullptr),E_POINTER);
                if(unknown)unknown->Release();
                if(same)same->Release();
                // While the device records, a finished block can be neither
                // applied nor captured.
                CHECK_HR(device->BeginStateBlock());
                CHECK_HR_IS(probe->Apply(),D3DERR_INVALIDCALL);
                CHECK_HR_IS(probe->Capture(),D3DERR_INVALIDCALL);
                IDirect3DStateBlock9* abandoned=nullptr;
                CHECK_HR(device->EndStateBlock(&abandoned));
                if(abandoned)abandoned->Release();
                CHECK_HR(probe->Apply());
                probe->Release();
            }
            CHECK(refsOf(device)==blockBase);
            IDirect3DStateBlock9* rejected=nullptr;
            CHECK_HR_IS(device->CreateStateBlock(D3DSBT_ALL,nullptr),D3DERR_INVALIDCALL);
            const D3DSTATEBLOCKTYPE badTypes[]={D3DSTATEBLOCKTYPE(0),D3DSTATEBLOCKTYPE(4),
                D3DSTATEBLOCKTYPE(99),D3DSTATEBLOCKTYPE(0x7fffffff)};
            for(D3DSTATEBLOCKTYPE type:badTypes) {
                rejected=reinterpret_cast<IDirect3DStateBlock9*>(device);   // must be reset to null
                CHECK_HR_IS(device->CreateStateBlock(type,&rejected),D3DERR_INVALIDCALL);
                CHECK(rejected==nullptr);
            }
            rejected=reinterpret_cast<IDirect3DStateBlock9*>(device);
            CHECK_HR_IS(device->EndStateBlock(&rejected),D3DERR_INVALIDCALL);   // never began
            CHECK(rejected==nullptr);

            // A block holds what it captured with a reference of its own, so the
            // objects outlive both the guest's release and the device unbinding
            // them, and a block that outlives its device binding still works.
            {
                IDirect3DTexture9* life=nullptr;
                IDirect3DVertexBuffer9* lifeVb=colourTriangle(device,0xff00ff00);
                IDirect3DIndexBuffer9* lifeIb=nullptr;
                IDirect3DVertexShader9* lifeVs=nullptr;
                IDirect3DPixelShader9* lifePs=nullptr;
                IDirect3DVertexDeclaration9* lifeDecl=nullptr;
                CHECK_HR(device->CreateTexture(2,2,1,0,D3DFMT_A8R8G8B8,D3DPOOL_MANAGED,&life,nullptr));
                CHECK_HR(device->CreateIndexBuffer(12,D3DUSAGE_WRITEONLY,D3DFMT_INDEX16,D3DPOOL_MANAGED,&lifeIb,nullptr));
                CHECK_HR(device->CreateVertexShader(passVs,&lifeVs));
                CHECK_HR(device->CreatePixelShader(constantPs0,&lifePs));
                CHECK_HR(device->CreateVertexDeclaration(positionOnly,&lifeDecl));
                if(life&&lifeVb&&lifeIb&&lifeVs&&lifePs&&lifeDecl) {
                    CHECK_HR(device->SetTexture(6,life));
                    CHECK_HR(device->SetStreamSource(2,lifeVb,0,stride));
                    CHECK_HR(device->SetIndices(lifeIb));
                    CHECK_HR(device->SetVertexShader(lifeVs));
                    CHECK_HR(device->SetPixelShader(lifePs));
                    CHECK_HR(device->SetVertexDeclaration(lifeDecl));
                    IUnknown* held[]={life,lifeVb,lifeIb,lifeVs,lifePs,lifeDecl};
                    for(IUnknown* object:held)CHECK(refsOf(object)==2);   // the guest and the device
                    IDirect3DStateBlock9* keeper=nullptr;
                    CHECK_HR(device->CreateStateBlock(D3DSBT_ALL,&keeper));
                    if(keeper) {
                        for(IUnknown* object:held)CHECK(refsOf(object)==3);   // and the block
                        CHECK_HR(device->SetTexture(6,nullptr));
                        CHECK_HR(device->SetStreamSource(2,nullptr,0,0));
                        CHECK_HR(device->SetIndices(nullptr));
                        CHECK_HR(device->SetVertexShader(nullptr));
                        CHECK_HR(device->SetPixelShader(nullptr));
                        CHECK_HR(device->SetVertexDeclaration(nullptr));
                        for(IUnknown* object:held)CHECK(refsOf(object)==2);
                        life->Release();lifeVb->Release();lifeIb->Release();
                        lifeVs->Release();lifePs->Release();lifeDecl->Release();
                        // Only the block is left holding them: still alive.
                        for(IUnknown* object:held)CHECK(refsOf(object)==1);
                        CHECK_HR(keeper->Apply());
                        for(IUnknown* object:held)CHECK(refsOf(object)==2);
                        CHECK(texOf(6)==static_cast<IDirect3DBaseTexture9*>(life)&&indicesOf()==lifeIb);
                        CHECK(life->GetLevelCount()==1);   // a live object, not a dangling one
                        keeper->Release();
                        for(IUnknown* object:held)CHECK(refsOf(object)==1);   // the device's alone
                    } else {
                        life->Release();lifeVb->Release();lifeIb->Release();
                        lifeVs->Release();lifePs->Release();lifeDecl->Release();
                    }
                    CHECK_HR(device->SetTexture(6,nullptr));
                    CHECK_HR(device->SetStreamSource(2,nullptr,0,0));
                    CHECK_HR(device->SetIndices(nullptr));
                    CHECK_HR(device->SetVertexShader(nullptr));
                    CHECK_HR(device->SetPixelShader(nullptr));
                    CHECK_HR(device->SetVertexDeclaration(nullptr));
                }
            }
            // Capture drops the reference to what it replaces, D3DSBT_PIXELSTATE
            // does not capture bound textures, and a recording that is abandoned
            // along with its block drops what it held.
            {
                IDirect3DTexture9* swapped=nullptr;
                CHECK_HR(device->CreateTexture(2,2,1,0,D3DFMT_A8R8G8B8,D3DPOOL_MANAGED,&swapped,nullptr));
                if(swapped) {
                    CHECK_HR(device->SetTexture(7,swapped));
                    IDirect3DStateBlock9* pixelNoTex=nullptr;
                    CHECK_HR(device->CreateStateBlock(D3DSBT_PIXELSTATE,&pixelNoTex));
                    CHECK(refsOf(swapped)==2);   // guest and device only; pixel block does not hold textures
                    if(pixelNoTex)pixelNoTex->Release();
                    IDirect3DStateBlock9* holder=nullptr;
                    CHECK_HR(device->CreateStateBlock(D3DSBT_ALL,&holder));
                    CHECK(refsOf(swapped)==3);   // guest, device, block
                    CHECK_HR(device->SetTexture(7,nullptr));
                    if(holder) {
                        CHECK_HR(holder->Capture());   // now holds the empty slot
                        CHECK(refsOf(swapped)==1);
                        holder->Release();
                    }
                    CHECK_HR(device->BeginStateBlock());
                    CHECK_HR(device->SetTexture(7,swapped));
                    CHECK(refsOf(swapped)==2);   // the recording holds it
                    // Integer wrap-around on constant register range must be rejected (recording and live).
                    const float dummy[4]={1,2,3,4};
                    CHECK_HR_IS(device->SetVertexShaderConstantF(0xffffffffu,dummy,2),D3DERR_INVALIDCALL);
                    CHECK_HR_IS(device->SetPixelShaderConstantF(0xffffffffu,dummy,2),D3DERR_INVALIDCALL);
                    IDirect3DStateBlock9* made=nullptr;
                    CHECK_HR(device->EndStateBlock(&made));
                    CHECK(refsOf(swapped)==2);
                    if(made)made->Release();
                    CHECK(refsOf(swapped)==1);
                    CHECK_HR_IS(device->SetVertexShaderConstantF(0xffffffffu,dummy,2),D3DERR_INVALIDCALL);
                    CHECK_HR_IS(device->SetPixelShaderConstantF(0xffffffffu,dummy,2),D3DERR_INVALIDCALL);
                    swapped->Release();
                }
            }
            // Leave the device the way the later sections expect it.
            CHECK_HR(device->SetTexture(0,nullptr));
            CHECK_HR(device->SetTexture(1,nullptr));
            CHECK_HR(device->SetTexture(3,nullptr));
            CHECK_HR(device->SetTexture(4,nullptr));
            CHECK_HR(device->SetStreamSource(0,nullptr,0,0));
            CHECK_HR(device->SetStreamSource(1,nullptr,0,0));
            CHECK_HR(device->SetIndices(nullptr));
            CHECK_HR(device->SetVertexShader(nullptr));
            CHECK_HR(device->SetPixelShader(nullptr));
            CHECK_HR(device->SetVertexDeclaration(nullptr));
            CHECK_HR(device->SetRenderTarget(0,backBuffer));
        }
        if(declA)declA->Release();
        if(psC1)psC1->Release();
        if(psC0)psC0->Release();
        if(vsOffset)vsOffset->Release();
        if(vsPass)vsPass->Release();
        if(ibB)ibB->Release();
        if(ibA)ibA->Release();
        if(texB)texB->Release();
        if(texA)texA->Release();
        if(clip)clip->Release();
        if(blue)blue->Release();
        if(red)red->Release();
        if(staging)staging->Release();
        if(target)target->Release();
        CHECK(refsOf(device)==blockBase);
    }

    // Cube textures: creation rules, the object model, per-face locking, every
    // face and level reaching the GPU texture, UpdateTexture, rendering into a
    // face, a draw with a cube bound, and state blocks carrying a bound cube.
    {
        const ULONG cubeBase=refsOf(device);
        IDirect3DCubeTexture9* cube=nullptr;
        auto poison=[&]{cube=reinterpret_cast<IDirect3DCubeTexture9*>(device);};
        poison();
        CHECK_HR_IS(device->CreateCubeTexture(8,0,0,D3DFMT_A8R8G8B8,D3DPOOL_MANAGED,nullptr,nullptr),
            D3DERR_INVALIDCALL);
        CHECK_HR_IS(device->CreateCubeTexture(0,0,0,D3DFMT_A8R8G8B8,D3DPOOL_MANAGED,&cube,nullptr),
            D3DERR_INVALIDCALL);
        CHECK(cube==nullptr);
        poison();   // a format with no DXGI equivalent
        CHECK_HR_IS(device->CreateCubeTexture(8,0,0,D3DFMT_R8G8B8,D3DPOOL_MANAGED,&cube,nullptr),
            D3DERR_INVALIDCALL);
        CHECK(cube==nullptr);
        poison();   // not a pool
        CHECK_HR_IS(device->CreateCubeTexture(8,0,0,D3DFMT_A8R8G8B8,D3DPOOL(9),&cube,nullptr),
            D3DERR_INVALIDCALL);
        CHECK(cube==nullptr);
        poison();   // a render target lives in DEFAULT
        CHECK_HR_IS(device->CreateCubeTexture(8,1,D3DUSAGE_RENDERTARGET,D3DFMT_X8R8G8B8,D3DPOOL_MANAGED,
            &cube,nullptr),D3DERR_INVALIDCALL);
        CHECK(cube==nullptr);
        poison();   // a MANAGED resource is not dynamic
        CHECK_HR_IS(device->CreateCubeTexture(8,1,D3DUSAGE_DYNAMIC,D3DFMT_A8R8G8B8,D3DPOOL_MANAGED,
            &cube,nullptr),D3DERR_INVALIDCALL);
        CHECK(cube==nullptr);
        poison();   // an 8x8 chain has four levels
        CHECK_HR_IS(device->CreateCubeTexture(8,5,0,D3DFMT_A8R8G8B8,D3DPOOL_MANAGED,&cube,nullptr),
            D3DERR_INVALIDCALL);
        CHECK(cube==nullptr);
        poison();   // the shim makes no shared resources
        HANDLE shared=nullptr;
        CHECK_HR_IS(device->CreateCubeTexture(8,1,0,D3DFMT_A8R8G8B8,D3DPOOL_DEFAULT,&cube,&shared),
            D3DERR_INVALIDCALL);
        CHECK(cube==nullptr);
        poison();   // D3D9 has no depth cube, and no auto-generated cube mips
        CHECK_HR_IS(device->CreateCubeTexture(8,1,D3DUSAGE_DEPTHSTENCIL,D3DFMT_D24S8,D3DPOOL_DEFAULT,
            &cube,nullptr),D3DERR_INVALIDCALL);
        CHECK(cube==nullptr);
        poison();
        CHECK_HR_IS(device->CreateCubeTexture(8,0,D3DUSAGE_AUTOGENMIPMAP,D3DFMT_A8R8G8B8,D3DPOOL_DEFAULT,
            &cube,nullptr),D3DERR_INVALIDCALL);
        CHECK(cube==nullptr);
        poison();
        CHECK_HR_IS(device->CreateCubeTexture(8,1,D3DUSAGE_AUTOGENMIPMAP,D3DFMT_A8R8G8B8,D3DPOOL_MANAGED,
            &cube,nullptr),D3DERR_INVALIDCALL);
        CHECK(cube==nullptr);
        poison();   // D3D11 cannot bind block-compressed formats as render targets
        CHECK_HR_IS(device->CreateCubeTexture(8,1,D3DUSAGE_RENDERTARGET,D3DFMT_DXT1,D3DPOOL_DEFAULT,
            &cube,nullptr),D3DERR_INVALIDCALL);
        CHECK(cube==nullptr);
        CHECK_HR_IS(ex->CheckDeviceFormat(0,D3DDEVTYPE_HAL,D3DFMT_X8R8G8B8,D3DUSAGE_DEPTHSTENCIL,
            D3DRTYPE_CUBETEXTURE,D3DFMT_D24S8),D3DERR_NOTAVAILABLE);
        CHECK_HR_IS(ex->CheckDeviceFormat(0,D3DDEVTYPE_HAL,D3DFMT_X8R8G8B8,D3DUSAGE_AUTOGENMIPMAP,
            D3DRTYPE_CUBETEXTURE,D3DFMT_A8R8G8B8),D3DERR_NOTAVAILABLE);
        const D3DFORMAT dxtFormats[]={D3DFMT_DXT1,D3DFMT_DXT2,D3DFMT_DXT3,D3DFMT_DXT4,D3DFMT_DXT5};
        for(D3DFORMAT fmt:dxtFormats)
            CHECK_HR_IS(ex->CheckDeviceFormat(0,D3DDEVTYPE_HAL,D3DFMT_X8R8G8B8,D3DUSAGE_RENDERTARGET,
                D3DRTYPE_CUBETEXTURE,fmt),D3DERR_NOTAVAILABLE);
        CHECK_HR(ex->CheckDeviceFormat(0,D3DDEVTYPE_HAL,D3DFMT_X8R8G8B8,0,
            D3DRTYPE_CUBETEXTURE,D3DFMT_DXT1));
        CHECK_HR(ex->CheckDeviceFormat(0,D3DDEVTYPE_HAL,D3DFMT_X8R8G8B8,0,
            D3DRTYPE_CUBETEXTURE,D3DFMT_A8R8G8B8));
        CHECK_HR(ex->CheckDeviceFormat(0,D3DDEVTYPE_HAL,D3DFMT_X8R8G8B8,D3DUSAGE_DEPTHSTENCIL,
            D3DRTYPE_TEXTURE,D3DFMT_D24S8));   // a 2D depth texture is still offered

        // ---- MANAGED: the object model, locking and the GPU copy
        CHECK_HR(device->CreateCubeTexture(8,0,0,D3DFMT_A8R8G8B8,D3DPOOL_MANAGED,&cube,nullptr));
        if(cube) {
            CHECK(cube->GetType()==D3DRTYPE_CUBETEXTURE);
            CHECK(cube->GetLevelCount()==4);
            IDirect3DBaseTexture9* asBase=nullptr;
            IDirect3DResource9* asResource=nullptr;
            IDirect3DCubeTexture9* asCube=nullptr;
            IDirect3DTexture9* asTexture=nullptr;
            CHECK_HR(cube->QueryInterface(__uuidof(IDirect3DBaseTexture9),reinterpret_cast<void**>(&asBase)));
            CHECK_HR(cube->QueryInterface(__uuidof(IDirect3DResource9),reinterpret_cast<void**>(&asResource)));
            CHECK_HR(cube->QueryInterface(__uuidof(IDirect3DCubeTexture9),reinterpret_cast<void**>(&asCube)));
            CHECK_HR_IS(cube->QueryInterface(__uuidof(IDirect3DTexture9),reinterpret_cast<void**>(&asTexture)),
                E_NOINTERFACE);
            CHECK(asBase!=nullptr&&asResource!=nullptr&&asCube==cube&&asTexture==nullptr);
            if(asBase){CHECK(asBase->GetType()==D3DRTYPE_CUBETEXTURE);asBase->Release();}
            if(asResource)asResource->Release();
            if(asCube)asCube->Release();
            IDirect3DDevice9* owning=nullptr;
            CHECK_HR(cube->GetDevice(&owning));
            CHECK(owning==static_cast<IDirect3DDevice9*>(device));
            if(owning)owning->Release();
            CHECK(cube->SetLOD(2)==0&&cube->GetLOD()==2);
            CHECK(cube->GetAutoGenFilterType()==D3DTEXF_LINEAR);
            CHECK_HR(cube->SetAutoGenFilterType(D3DTEXF_POINT));
            CHECK(cube->GetAutoGenFilterType()==D3DTEXF_POINT);
            cube->GenerateMipSubLevels();
            for(UINT level=0;level<4;++level) {
                D3DSURFACE_DESC desc{};
                CHECK_HR(cube->GetLevelDesc(level,&desc));
                CHECK(desc.Width==(8u>>level)&&desc.Height==(8u>>level)&&desc.Format==D3DFMT_A8R8G8B8);
                CHECK(desc.Type==D3DRTYPE_SURFACE&&desc.Pool==D3DPOOL_MANAGED&&desc.Usage==0);
                CHECK(desc.MultiSampleType==D3DMULTISAMPLE_NONE&&desc.MultiSampleQuality==0);
            }
            D3DSURFACE_DESC badDesc{};
            CHECK_HR_IS(cube->GetLevelDesc(4,&badDesc),D3DERR_INVALIDCALL);
            CHECK_HR_IS(cube->GetLevelDesc(0,nullptr),D3DERR_INVALIDCALL);

            // Arguments.
            D3DLOCKED_RECT locked{};
            CHECK_HR_IS(cube->LockRect(D3DCUBEMAP_FACE_POSITIVE_X,0,nullptr,nullptr,0),D3DERR_INVALIDCALL);
            CHECK_HR_IS(cube->LockRect(D3DCUBEMAP_FACES(6),0,&locked,nullptr,0),D3DERR_INVALIDCALL);
            CHECK(locked.pBits==nullptr);
            CHECK_HR_IS(cube->LockRect(D3DCUBEMAP_FACE_POSITIVE_X,4,&locked,nullptr,0),D3DERR_INVALIDCALL);
            CHECK_HR_IS(cube->UnlockRect(D3DCUBEMAP_FACE_POSITIVE_X,0),D3DERR_INVALIDCALL);   // not locked
            CHECK_HR_IS(cube->UnlockRect(D3DCUBEMAP_FACES(6),0),D3DERR_INVALIDCALL);
            const RECT dirty={0,0,2,2};
            for(UINT face=0;face<6;++face) {
                CHECK_HR(cube->AddDirtyRect(D3DCUBEMAP_FACES(face),nullptr));
                CHECK_HR(cube->AddDirtyRect(D3DCUBEMAP_FACES(face),&dirty));
            }
            CHECK_HR_IS(cube->AddDirtyRect(D3DCUBEMAP_FACES(6),nullptr),D3DERR_INVALIDCALL);
            IDirect3DSurface9* bad=reinterpret_cast<IDirect3DSurface9*>(device);
            CHECK_HR_IS(cube->GetCubeMapSurface(D3DCUBEMAP_FACES(6),0,&bad),D3DERR_INVALIDCALL);
            CHECK(bad==nullptr);
            bad=reinterpret_cast<IDirect3DSurface9*>(device);
            CHECK_HR_IS(cube->GetCubeMapSurface(D3DCUBEMAP_FACE_POSITIVE_X,4,&bad),D3DERR_INVALIDCALL);
            CHECK(bad==nullptr);
            CHECK_HR_IS(cube->GetCubeMapSurface(D3DCUBEMAP_FACE_POSITIVE_X,0,nullptr),D3DERR_INVALIDCALL);

            // Two faces locked at once, each its own subresource.
            D3DLOCKED_RECT second{},third{};
            CHECK_HR(cube->LockRect(D3DCUBEMAP_FACE_POSITIVE_X,0,&locked,nullptr,0));
            CHECK_HR(cube->LockRect(D3DCUBEMAP_FACE_NEGATIVE_X,0,&second,nullptr,0));
            CHECK_HR_IS(cube->LockRect(D3DCUBEMAP_FACE_POSITIVE_X,0,&third,nullptr,0),D3DERR_INVALIDCALL);
            CHECK(locked.pBits!=nullptr&&second.pBits!=nullptr&&locked.pBits!=second.pBits);
            CHECK_HR_IS(cube->UnlockRect(D3DCUBEMAP_FACE_POSITIVE_X,1),D3DERR_INVALIDCALL);   // another level
            CHECK_HR(cube->UnlockRect(D3DCUBEMAP_FACE_NEGATIVE_X,0));
            CHECK_HR(cube->UnlockRect(D3DCUBEMAP_FACE_POSITIVE_X,0));
            CHECK_HR_IS(cube->UnlockRect(D3DCUBEMAP_FACE_POSITIVE_X,0),D3DERR_INVALIDCALL);

            // Every face and level, each written with its own colour.
            for(UINT face=0;face<6;++face)
                for(UINT level=0;level<4;++level) {
                    CHECK_HR(cube->LockRect(D3DCUBEMAP_FACES(face),level,&locked,nullptr,0));
                    if(locked.pBits)fillLocked(locked,8u>>level,cubePattern(face,level));
                    CHECK_HR(cube->UnlockRect(D3DCUBEMAP_FACES(face),level));
                }
            // The writes reached the GPU texture, each in its own subresource.
            bool allThere=true;
            for(UINT face=0;face<6;++face)
                for(UINT level=0;level<4;++level)
                    if(!cubeLevelIs(device,cube,face,level,cubePattern(face,level),0xffffffffu))allThere=false;
            CHECK(allThere);
            // A read-only lock reads what was written.
            CHECK_HR(cube->LockRect(D3DCUBEMAP_FACE_POSITIVE_Z,1,&locked,nullptr,D3DLOCK_READONLY));
            if(locked.pBits)CHECK(*static_cast<const DWORD*>(locked.pBits)==cubePattern(4,1));
            CHECK_HR(cube->UnlockRect(D3DCUBEMAP_FACE_POSITIVE_Z,1));

            // One lock per face and level, whichever object takes it: the cube
            // and its face surface share it.
            IDirect3DSurface9* shared21=nullptr;
            CHECK_HR(cube->GetCubeMapSurface(D3DCUBEMAP_FACE_POSITIVE_Y,1,&shared21));
            if(shared21) {
                CHECK_HR(cube->LockRect(D3DCUBEMAP_FACE_POSITIVE_Y,1,&locked,nullptr,0));
                CHECK_HR_IS(shared21->LockRect(&third,nullptr,0),D3DERR_INVALIDCALL);
                if(locked.pBits)fillLocked(locked,4,0xff102030u);
                CHECK_HR(shared21->UnlockRect());
                CHECK_HR_IS(cube->UnlockRect(D3DCUBEMAP_FACE_POSITIVE_Y,1),D3DERR_INVALIDCALL);
                CHECK(cubeLevelIs(device,cube,2,1,0xff102030u,0xffffffffu));
                CHECK_HR(shared21->LockRect(&locked,nullptr,0));
                CHECK_HR_IS(cube->LockRect(D3DCUBEMAP_FACE_POSITIVE_Y,1,&third,nullptr,0),D3DERR_INVALIDCALL);
                if(locked.pBits)fillLocked(locked,4,cubePattern(2,1));
                CHECK_HR(cube->UnlockRect(D3DCUBEMAP_FACE_POSITIVE_Y,1));
                CHECK_HR_IS(shared21->UnlockRect(),D3DERR_INVALIDCALL);
                CHECK(cubeLevelIs(device,cube,2,1,cubePattern(2,1),0xffffffffu));
                // A face released while locked leaves the lock with the cube.
                CHECK_HR(shared21->LockRect(&locked,nullptr,D3DLOCK_READONLY));
                shared21->Release();
                CHECK_HR(cube->UnlockRect(D3DCUBEMAP_FACE_POSITIVE_Y,1));
            }

            // A sub-rectangle lock points at the rectangle and writes only it.
            const RECT inner={2,1,4,3};
            CHECK_HR(cube->LockRect(D3DCUBEMAP_FACE_NEGATIVE_X,0,&locked,&inner,0));
            if(locked.pBits)fillLocked(locked,2,0xffabcdefu);
            CHECK_HR(cube->UnlockRect(D3DCUBEMAP_FACE_NEGATIVE_X,0));
            CHECK_HR(cube->LockRect(D3DCUBEMAP_FACE_NEGATIVE_X,0,&locked,nullptr,D3DLOCK_READONLY));
            if(locked.pBits) {
                bool rectOnly=true;
                for(UINT y=0;y<8;++y)
                    for(UINT x=0;x<8;++x) {
                        const DWORD texel=reinterpret_cast<const DWORD*>(
                            static_cast<const unsigned char*>(locked.pBits)+y*locked.Pitch)[x];
                        const bool in=x>=2&&x<4&&y>=1&&y<3;
                        if(texel!=(in?0xffabcdefu:cubePattern(1,0)))rectOnly=false;
                    }
                CHECK(rectOnly);
            }
            CHECK_HR(cube->UnlockRect(D3DCUBEMAP_FACE_NEGATIVE_X,0));
            // Refused rectangles: empty, reversed, outside the level, negative,
            // and any rectangle with DISCARD.
            const RECT badRects[]={{2,2,2,4},{4,4,2,2},{0,0,9,8},{0,0,8,9},{-1,0,2,2},{4,0,8,4}};
            for(UINT i=0;i<5;++i) {
                CHECK_HR_IS(cube->LockRect(D3DCUBEMAP_FACE_NEGATIVE_X,0,&locked,&badRects[i],0),D3DERR_INVALIDCALL);
                CHECK(locked.pBits==nullptr);
            }
            CHECK_HR_IS(cube->LockRect(D3DCUBEMAP_FACE_NEGATIVE_X,0,&locked,&badRects[5],D3DLOCK_DISCARD),
                D3DERR_INVALIDCALL);
            CHECK_HR_IS(cube->UnlockRect(D3DCUBEMAP_FACE_NEGATIVE_X,0),D3DERR_INVALIDCALL);   // none taken

            // A face surface: its own references, container, and lock.
            IDirect3DSurface9* face=nullptr;
            const ULONG cubeRefs=refsOf(cube);
            CHECK_HR(cube->GetCubeMapSurface(D3DCUBEMAP_FACE_NEGATIVE_Y,2,&face));
            CHECK(face!=nullptr&&refsOf(cube)==cubeRefs+1);
            if(face) {
                D3DSURFACE_DESC desc{};
                CHECK_HR(face->GetDesc(&desc));
                CHECK(desc.Width==2&&desc.Height==2&&desc.Format==D3DFMT_A8R8G8B8&&desc.Pool==D3DPOOL_MANAGED);
                IDirect3DCubeTexture9* container=nullptr;
                CHECK_HR(face->GetContainer(__uuidof(IDirect3DCubeTexture9),reinterpret_cast<void**>(&container)));
                CHECK(container==cube);
                if(container)container->Release();
                CHECK_HR_IS(device->SetRenderTarget(0,face),D3DERR_INVALIDCALL);   // not a render target
                CHECK_HR(face->LockRect(&locked,nullptr,0));
                if(locked.pBits)fillLocked(locked,2,0xff112233u);
                CHECK_HR(face->UnlockRect());
                CHECK(cubeLevelIs(device,cube,3,2,0xff112233u,0xffffffffu));
                CHECK(cubeLevelIs(device,cube,2,2,cubePattern(2,2),0xffffffffu));   // neighbours untouched
                // The face outlives the cube wrapper and still locks.
                cube->Release();
                cube=nullptr;
                CHECK_HR(face->LockRect(&locked,nullptr,D3DLOCK_READONLY));
                if(locked.pBits)CHECK(*static_cast<const DWORD*>(locked.pBits)==0xff112233u);
                CHECK_HR(face->UnlockRect());
                face->Release();
            }
            if(cube){cube->Release();cube=nullptr;}
        }

        // ---- a block-compressed sub-rectangle is whole 4x4 blocks
        poison();
        CHECK_HR(device->CreateCubeTexture(8,1,0,D3DFMT_DXT1,D3DPOOL_SYSTEMMEM,&cube,nullptr));
        if(cube) {
            D3DLOCKED_RECT locked{};
            CHECK_HR(cube->LockRect(D3DCUBEMAP_FACE_POSITIVE_Z,0,&locked,nullptr,0));
            if(locked.pBits)for(UINT y=0;y<2;++y)
                for(UINT b=0;b<16;++b)(static_cast<unsigned char*>(locked.pBits)+y*locked.Pitch)[b]=0;
            CHECK_HR(cube->UnlockRect(D3DCUBEMAP_FACE_POSITIVE_Z,0));
            const RECT unaligned={1,0,4,4},block={4,4,8,8};
            CHECK_HR_IS(cube->LockRect(D3DCUBEMAP_FACE_POSITIVE_Z,0,&locked,&unaligned,0),D3DERR_INVALIDCALL);
            CHECK_HR(cube->LockRect(D3DCUBEMAP_FACE_POSITIVE_Z,0,&locked,&block,0));
            if(locked.pBits)for(UINT b=0;b<8;++b)static_cast<unsigned char*>(locked.pBits)[b]=0xAA;
            CHECK_HR(cube->UnlockRect(D3DCUBEMAP_FACE_POSITIVE_Z,0));
            CHECK_HR(cube->LockRect(D3DCUBEMAP_FACE_POSITIVE_Z,0,&locked,nullptr,D3DLOCK_READONLY));
            if(locked.pBits) {
                const unsigned char* bits=static_cast<const unsigned char*>(locked.pBits);
                // Block (1,1) is the second block of the second block row.
                CHECK(bits[locked.Pitch+8]==0xAA&&bits[locked.Pitch+15]==0xAA);
                CHECK(bits[0]==0&&bits[8]==0&&bits[locked.Pitch]==0);
            }
            CHECK_HR(cube->UnlockRect(D3DCUBEMAP_FACE_POSITIVE_Z,0));
            // Released while locked: the cube unmaps its own lock.
            CHECK_HR(cube->LockRect(D3DCUBEMAP_FACE_NEGATIVE_Z,0,&locked,nullptr,0));
            cube->Release();
        }
        // A standalone SYSTEMMEM surface takes a sub-rectangle the same way.
        {
            IDirect3DSurface9* plain=nullptr;
            CHECK_HR(device->CreateOffscreenPlainSurface(8,8,D3DFMT_A8R8G8B8,D3DPOOL_SYSTEMMEM,&plain,nullptr));
            if(plain) {
                D3DLOCKED_RECT locked{};
                CHECK_HR(plain->LockRect(&locked,nullptr,0));
                if(locked.pBits)fillLocked(locked,8,0);
                CHECK_HR(plain->UnlockRect());
                const RECT one={5,6,6,7};
                CHECK_HR_IS(plain->LockRect(&locked,&one,D3DLOCK_DISCARD),D3DERR_INVALIDCALL);
                const RECT outside={0,0,8,9};
                CHECK_HR_IS(plain->LockRect(&locked,&outside,0),D3DERR_INVALIDCALL);
                CHECK_HR(plain->LockRect(&locked,&one,0));
                if(locked.pBits)*static_cast<DWORD*>(locked.pBits)=0xff0000ffu;
                CHECK_HR(plain->UnlockRect());
                CHECK_HR(plain->LockRect(&locked,nullptr,D3DLOCK_READONLY));
                if(locked.pBits) {
                    const DWORD* row6=reinterpret_cast<const DWORD*>(
                        static_cast<const unsigned char*>(locked.pBits)+6*locked.Pitch);
                    CHECK(row6[5]==0xff0000ffu&&row6[4]==0&&row6[6]==0);
                }
                CHECK_HR(plain->UnlockRect());
                plain->Release();
            }
        }

        // ---- SYSTEMMEM to DEFAULT through UpdateTexture
        IDirect3DCubeTexture9* sys=nullptr;
        IDirect3DCubeTexture9* gpu=nullptr;
        CHECK_HR(device->CreateCubeTexture(4,0,0,D3DFMT_A8R8G8B8,D3DPOOL_SYSTEMMEM,&sys,nullptr));
        CHECK_HR(device->CreateCubeTexture(4,0,0,D3DFMT_A8R8G8B8,D3DPOOL_DEFAULT,&gpu,nullptr));
        if(sys&&gpu) {
            CHECK(sys->GetLevelCount()==3&&gpu->GetLevelCount()==3);
            D3DLOCKED_RECT locked{};
            for(UINT face=0;face<6;++face)
                for(UINT level=0;level<3;++level) {
                    CHECK_HR(sys->LockRect(D3DCUBEMAP_FACES(face),level,&locked,nullptr,0));
                    if(locked.pBits)fillLocked(locked,4u>>level,cubePattern(face,level));
                    CHECK_HR(sys->UnlockRect(D3DCUBEMAP_FACES(face),level));
                }
            CHECK_HR_IS(gpu->LockRect(D3DCUBEMAP_FACE_POSITIVE_X,0,&locked,nullptr,0),D3DERR_INVALIDCALL);
            CHECK_HR(device->UpdateTexture(sys,gpu));
            bool allThere=true;
            for(UINT face=0;face<6;++face)
                for(UINT level=0;level<3;++level)
                    if(!cubeLevelIs(device,gpu,face,level,cubePattern(face,level),0xffffffffu))allThere=false;
            CHECK(allThere);
            // Refused pairs: wrong direction, null, another size, another type.
            CHECK_HR_IS(device->UpdateTexture(gpu,sys),D3DERR_INVALIDCALL);
            CHECK_HR_IS(device->UpdateTexture(nullptr,gpu),D3DERR_INVALIDCALL);
            CHECK_HR_IS(device->UpdateTexture(sys,nullptr),D3DERR_INVALIDCALL);
            IDirect3DCubeTexture9* bigger=nullptr;
            CHECK_HR(device->CreateCubeTexture(8,1,0,D3DFMT_A8R8G8B8,D3DPOOL_DEFAULT,&bigger,nullptr));
            if(bigger){CHECK_HR_IS(device->UpdateTexture(sys,bigger),D3DERR_INVALIDCALL);bigger->Release();}
            IDirect3DTexture9* flat=nullptr;
            CHECK_HR(device->CreateTexture(4,4,3,0,D3DFMT_A8R8G8B8,D3DPOOL_MANAGED,&flat,nullptr));
            if(flat) {
                CHECK_HR_IS(device->UpdateTexture(flat,gpu),D3DERR_INVALIDCALL);
                CHECK_HR_IS(device->UpdateTexture(sys,flat),D3DERR_INVALIDCALL);
                flat->Release();
            }
            // An incomplete mip chain (1 level into 3 levels) is refused.
            IDirect3DCubeTexture9* oneLevel=nullptr;
            CHECK_HR(device->CreateCubeTexture(4,1,0,D3DFMT_A8R8G8B8,D3DPOOL_SYSTEMMEM,&oneLevel,nullptr));
            if(oneLevel) {
                CHECK_HR_IS(device->UpdateTexture(oneLevel,gpu),D3DERR_INVALIDCALL);
                oneLevel->Release();
            }
        }
        // A SYSTEMMEM cube cannot be sampled, bound directly or by a recording.
        if(sys) {
            CHECK_HR_IS(device->SetTexture(0,sys),D3DERR_INVALIDCALL);
            CHECK_HR(device->BeginStateBlock());
            CHECK_HR_IS(device->SetTexture(0,sys),D3DERR_INVALIDCALL);
            IDirect3DStateBlock9* none=nullptr;
            CHECK_HR(device->EndStateBlock(&none));
            if(none)none->Release();
            IDirect3DBaseTexture9* got=nullptr;
            CHECK_HR(device->GetTexture(0,&got));
            CHECK(got==nullptr);
        }
        if(sys)sys->Release();
        if(gpu)gpu->Release();

        // ---- UpdateTexture from a larger source: its 4x4 level becomes level 0
        sys=nullptr;gpu=nullptr;
        CHECK_HR(device->CreateCubeTexture(8,0,0,D3DFMT_A8R8G8B8,D3DPOOL_SYSTEMMEM,&sys,nullptr));
        CHECK_HR(device->CreateCubeTexture(4,0,0,D3DFMT_A8R8G8B8,D3DPOOL_DEFAULT,&gpu,nullptr));
        if(sys&&gpu) {
            CHECK(sys->GetLevelCount()==4&&gpu->GetLevelCount()==3);
            D3DLOCKED_RECT locked{};
            for(UINT face=0;face<6;++face)
                for(UINT level=0;level<4;++level) {
                    CHECK_HR(sys->LockRect(D3DCUBEMAP_FACES(face),level,&locked,nullptr,0));
                    if(locked.pBits)fillLocked(locked,8u>>level,cubePattern(face,level));
                    CHECK_HR(sys->UnlockRect(D3DCUBEMAP_FACES(face),level));
                }
            CHECK_HR(device->UpdateTexture(sys,gpu));
            bool tailThere=true;
            for(UINT face=0;face<6;++face)
                for(UINT level=0;level<3;++level)
                    if(!cubeLevelIs(device,gpu,face,level,cubePattern(face,level+1),0xffffffffu))tailThere=false;
            CHECK(tailThere);
            // A 6x6 chain is 6, 3, 1: none of its levels is 4x4.
            IDirect3DCubeTexture9* six=nullptr;
            CHECK_HR(device->CreateCubeTexture(6,0,0,D3DFMT_A8R8G8B8,D3DPOOL_SYSTEMMEM,&six,nullptr));
            if(six){CHECK_HR_IS(device->UpdateTexture(six,gpu),D3DERR_INVALIDCALL);six->Release();}
            // Another format is refused too.
            IDirect3DCubeTexture9* other=nullptr;
            CHECK_HR(device->CreateCubeTexture(8,0,0,D3DFMT_X8R8G8B8,D3DPOOL_SYSTEMMEM,&other,nullptr));
            if(other){CHECK_HR_IS(device->UpdateTexture(other,gpu),D3DERR_INVALIDCALL);other->Release();}
        }
        if(sys)sys->Release();
        if(gpu)gpu->Release();

        // ---- SYSTEMMEM | DYNAMIC is plain SYSTEMMEM: it locks and updates
        sys=nullptr;gpu=nullptr;
        CHECK_HR(device->CreateCubeTexture(4,1,D3DUSAGE_DYNAMIC,D3DFMT_A8R8G8B8,D3DPOOL_SYSTEMMEM,&sys,nullptr));
        CHECK_HR(device->CreateCubeTexture(4,1,0,D3DFMT_A8R8G8B8,D3DPOOL_DEFAULT,&gpu,nullptr));
        if(sys&&gpu) {
            D3DSURFACE_DESC desc{};
            CHECK_HR(sys->GetLevelDesc(0,&desc));
            CHECK(desc.Pool==D3DPOOL_SYSTEMMEM&&desc.Usage==D3DUSAGE_DYNAMIC);
            D3DLOCKED_RECT locked{};
            for(UINT face=0;face<6;++face) {
                CHECK_HR(sys->LockRect(D3DCUBEMAP_FACES(face),0,&locked,nullptr,0));
                if(locked.pBits)fillLocked(locked,4,cubePattern(face,0));
                CHECK_HR(sys->UnlockRect(D3DCUBEMAP_FACES(face),0));
            }
            CHECK_HR_IS(device->SetTexture(0,sys),D3DERR_INVALIDCALL);
            CHECK_HR(device->UpdateTexture(sys,gpu));
            bool allThere=true;
            for(UINT face=0;face<6;++face)
                if(!cubeLevelIs(device,gpu,face,0,cubePattern(face,0),0xffffffffu))allThere=false;
            CHECK(allThere);
        }
        if(sys)sys->Release();
        if(gpu)gpu->Release();
        poison();
        CHECK_HR(device->CreateCubeTexture(4,1,D3DUSAGE_DYNAMIC,D3DFMT_A8R8G8B8,D3DPOOL_SCRATCH,&cube,nullptr));
        if(cube) {
            CHECK_HR_IS(device->SetTexture(0,cube),D3DERR_INVALIDCALL);
            D3DLOCKED_RECT locked{};
            CHECK_HR(cube->LockRect(D3DCUBEMAP_FACE_POSITIVE_X,0,&locked,nullptr,0));
            CHECK_HR(cube->UnlockRect(D3DCUBEMAP_FACE_POSITIVE_X,0));
            cube->Release();
        }

        // ---- DYNAMIC in DEFAULT: lockable, and the write reaches the texture
        poison();
        CHECK_HR(device->CreateCubeTexture(4,1,D3DUSAGE_DYNAMIC,D3DFMT_A8R8G8B8,D3DPOOL_DEFAULT,&cube,nullptr));
        if(cube) {
            D3DLOCKED_RECT locked{};
            CHECK_HR(cube->LockRect(D3DCUBEMAP_FACE_NEGATIVE_Z,0,&locked,nullptr,D3DLOCK_DISCARD));
            if(locked.pBits)fillLocked(locked,4,0xff445566u);
            CHECK_HR(cube->UnlockRect(D3DCUBEMAP_FACE_NEGATIVE_Z,0));
            CHECK(cubeLevelIs(device,cube,5,0,0xff445566u,0xffffffffu));
            cube->Release();
        }

        // ---- UpdateTexture into DEFAULT | DYNAMIC keeps its shadow in sync
        sys=nullptr;
        IDirect3DCubeTexture9* dyn=nullptr;
        CHECK_HR(device->CreateCubeTexture(4,1,0,D3DFMT_A8R8G8B8,D3DPOOL_SYSTEMMEM,&sys,nullptr));
        CHECK_HR(device->CreateCubeTexture(4,1,D3DUSAGE_DYNAMIC,D3DFMT_A8R8G8B8,D3DPOOL_DEFAULT,&dyn,nullptr));
        if(sys&&dyn) {
            D3DLOCKED_RECT locked{};
            CHECK_HR(dyn->LockRect(D3DCUBEMAP_FACE_POSITIVE_X,0,&locked,nullptr,0));
            if(locked.pBits)fillLocked(locked,4,0xff556677u);
            CHECK_HR(dyn->UnlockRect(D3DCUBEMAP_FACE_POSITIVE_X,0));
            for(UINT face=0;face<6;++face) {
                CHECK_HR(sys->LockRect(D3DCUBEMAP_FACES(face),0,&locked,nullptr,0));
                if(locked.pBits)fillLocked(locked,4,cubePattern(face,0));
                CHECK_HR(sys->UnlockRect(D3DCUBEMAP_FACES(face),0));
            }
            CHECK_HR(device->UpdateTexture(sys,dyn));
            const RECT oneTexel={1,2,2,3};
            CHECK_HR(dyn->LockRect(D3DCUBEMAP_FACE_POSITIVE_X,0,&locked,&oneTexel,0));
            if(locked.pBits)*static_cast<DWORD*>(locked.pBits)=0xffaabbccu;
            CHECK_HR(dyn->UnlockRect(D3DCUBEMAP_FACE_POSITIVE_X,0));
            IDirect3DSurface9* surface=nullptr;
            IDirect3DSurface9* readback=nullptr;
            CHECK_HR(dyn->GetCubeMapSurface(D3DCUBEMAP_FACE_POSITIVE_X,0,&surface));
            CHECK_HR(device->CreateOffscreenPlainSurface(4,4,D3DFMT_A8R8G8B8,D3DPOOL_SYSTEMMEM,&readback,nullptr));
            if(surface&&readback) {
                CHECK_HR(device->GetRenderTargetData(surface,readback));
                D3DLOCKED_RECT read{};
                CHECK_HR(readback->LockRect(&read,nullptr,D3DLOCK_READONLY));
                if(read.pBits) {
                    bool ok=true;
                    for(UINT y=0;y<4;++y) {
                        const DWORD* row=reinterpret_cast<const DWORD*>(
                            static_cast<const unsigned char*>(read.pBits)+y*read.Pitch);
                        for(UINT x=0;x<4;++x) {
                            const DWORD expect=(x==1&&y==2)?0xffaabbccu:cubePattern(0,0);
                            if(row[x]!=expect)ok=false;
                        }
                    }
                    CHECK(ok);
                    CHECK_HR(readback->UnlockRect());
                }
            }
            if(readback)readback->Release();
            if(surface)surface->Release();
        }
        if(sys)sys->Release();
        if(dyn)dyn->Release();

        // ---- a render-target cube: clear each face, then draw with it bound
        IDirect3DSurface9* target=nullptr;
        IDirect3DSurface9* staging=nullptr;
        CHECK_HR(device->CreateRenderTarget(64,64,D3DFMT_X8R8G8B8,D3DMULTISAMPLE_NONE,0,FALSE,&target,nullptr));
        CHECK_HR(device->CreateOffscreenPlainSurface(64,64,D3DFMT_X8R8G8B8,D3DPOOL_SYSTEMMEM,&staging,nullptr));
        IDirect3DVertexBuffer9* clip=clipTriangle(device);
        CHECK(clip!=nullptr);
        IDirect3DVertexShader9* vsPass=nullptr;
        IDirect3DPixelShader9* psColour=nullptr;
        CHECK_HR(device->CreateVertexShader(passVs,&vsPass));
        CHECK_HR(device->CreatePixelShader(constantPs0,&psColour));
        const D3DVERTEXELEMENT9 positionOnly[]={
            {0,0,D3DDECLTYPE_FLOAT3,D3DDECLMETHOD_DEFAULT,D3DDECLUSAGE_POSITION,0},D3DDECL_END()};
        IDirect3DVertexDeclaration9* decl=nullptr;
        CHECK_HR(device->CreateVertexDeclaration(positionOnly,&decl));
        poison();
        CHECK_HR(device->CreateCubeTexture(8,1,D3DUSAGE_RENDERTARGET,D3DFMT_X8R8G8B8,D3DPOOL_DEFAULT,&cube,nullptr));
        static const DWORD faceColour[6]={0xffff0000,0xff00ff00,0xff0000ff,0xffffff00,0xff00ffff,0xffff00ff};
        if(cube&&target&&staging&&clip&&vsPass&&psColour&&decl) {
            D3DSURFACE_DESC desc{};
            CHECK_HR(cube->GetLevelDesc(0,&desc));
            CHECK((desc.Usage&D3DUSAGE_RENDERTARGET)&&desc.Pool==D3DPOOL_DEFAULT);
            for(UINT face=0;face<6;++face) {
                IDirect3DSurface9* surface=nullptr;
                CHECK_HR(cube->GetCubeMapSurface(D3DCUBEMAP_FACES(face),0,&surface));
                if(surface) {
                    CHECK_HR(device->SetRenderTarget(0,surface));
                    IDirect3DSurface9* current=nullptr;
                    CHECK_HR(device->GetRenderTarget(0,&current));
                    CHECK(current==surface);
                    if(current)current->Release();
                    CHECK_HR(device->Clear(0,nullptr,D3DCLEAR_TARGET,faceColour[face],1.0f,0));
                    surface->Release();
                }
            }
            bool allThere=true;
            for(UINT face=0;face<6;++face)
                if(!cubeLevelIs(device,cube,face,0,faceColour[face],0x00ffffffu))allThere=false;
            CHECK(allThere);
            // A draw with the cube bound: the sampler stage hands the device the
            // cube's own view, so the draw still lands and nothing treats the
            // cube as a 2D texture. (The cube lookup itself is drawn below.)
            CHECK_HR(device->SetVertexShader(vsPass));
            CHECK_HR(device->SetPixelShader(psColour));
            CHECK_HR(device->SetVertexDeclaration(decl));
            CHECK_HR(device->SetStreamSource(0,clip,0,3*sizeof(float)));
            CHECK_HR(device->SetTexture(0,cube));
            static const float green[4]={0,1,0,1},magenta[4]={1,0,1,1};
            CHECK_HR(device->SetPixelShaderConstantF(0,green,1));
            CHECK(drawAndRead(device,target,staging,32,32)==0x00ff00);
            // State blocks carry a bound cube without mistaking it for a 2D texture.
            const ULONG held=refsOf(cube);
            IDirect3DStateBlock9* all=nullptr;
            CHECK_HR(device->CreateStateBlock(D3DSBT_ALL,&all));
            CHECK(refsOf(cube)==held+1);
            CHECK_HR(device->SetTexture(0,nullptr));
            if(all)CHECK_HR(all->Apply());
            IDirect3DBaseTexture9* got=nullptr;
            CHECK_HR(device->GetTexture(0,&got));
            CHECK(got==static_cast<IDirect3DBaseTexture9*>(cube));
            if(got)got->Release();
            CHECK_HR(device->SetPixelShaderConstantF(0,magenta,1));
            CHECK(drawAndRead(device,target,staging,32,32)==0xff00ff);
            if(all)all->Release();
            CHECK(refsOf(cube)==held);
            // A recorded block holds it too, and Apply binds it.
            IDirect3DStateBlock9* recorded=nullptr;
            CHECK_HR(device->BeginStateBlock());
            CHECK_HR(device->SetTexture(3,cube));
            CHECK_HR(device->EndStateBlock(&recorded));
            CHECK_HR(device->GetTexture(3,&got));
            CHECK(got==nullptr);   // recording changed no device state
            CHECK(recorded!=nullptr&&refsOf(cube)==held+1);
            if(recorded) {
                CHECK_HR(recorded->Apply());
                CHECK_HR(device->GetTexture(3,&got));
                CHECK(got==static_cast<IDirect3DBaseTexture9*>(cube));
                if(got)got->Release();
                recorded->Release();
            }
            CHECK_HR(device->SetTexture(3,nullptr));
            CHECK_HR(device->SetTexture(0,nullptr));
            CHECK(refsOf(cube)==held-1);   // the test's own reference is all that is left
            CHECK_HR(device->SetVertexShader(nullptr));
            CHECK_HR(device->SetPixelShader(nullptr));
            CHECK_HR(device->SetStreamSource(0,nullptr,0,0));
            CHECK_HR(device->SetRenderTarget(0,backBuffer));
        }
        if(cube){cube->Release();cube=nullptr;}

        // ---- sampling a cube: each axis direction reads its own face. The six
        // faces hold six colours; a translator that dropped the direction's Z
        // would sample (0,0,0) for both Z faces and could not tell them apart.
        {
            CHECK_HR(device->CreateCubeTexture(4,1,0,D3DFMT_A8R8G8B8,D3DPOOL_MANAGED,&cube,nullptr));
            IDirect3DVertexShader9* vsCube=nullptr;
            IDirect3DPixelShader9* psCube=nullptr;
            CHECK_HR(device->CreateVertexShader(cubeVs,&vsCube));
            CHECK_HR(device->CreatePixelShader(cubePs,&psCube));
            const D3DVERTEXELEMENT9 withDirection[]={
                {0,0,D3DDECLTYPE_FLOAT3,D3DDECLMETHOD_DEFAULT,D3DDECLUSAGE_POSITION,0},
                {0,12,D3DDECLTYPE_FLOAT3,D3DDECLMETHOD_DEFAULT,D3DDECLUSAGE_TEXCOORD,0},D3DDECL_END()};
            IDirect3DVertexDeclaration9* cubeDecl=nullptr;
            CHECK_HR(device->CreateVertexDeclaration(withDirection,&cubeDecl));
            static const float axis[6][3]={{1,0,0},{-1,0,0},{0,1,0},{0,-1,0},{0,0,1},{0,0,-1}};
            struct DirectionVertex { float x,y,z,u,v,w; };
            IDirect3DVertexBuffer9* directions=nullptr;
            CHECK_HR(device->CreateVertexBuffer(18*sizeof(DirectionVertex),D3DUSAGE_WRITEONLY,0,D3DPOOL_MANAGED,
                &directions,nullptr));
            if(directions) {
                DirectionVertex* v=nullptr;
                CHECK_HR(directions->Lock(0,0,reinterpret_cast<void**>(&v),0));
                if(v)for(UINT face=0;face<6;++face) {
                    const float* d=axis[face];
                    v[face*3+0]={-0.75f,-0.75f,0.5f,d[0],d[1],d[2]};
                    v[face*3+1]={ 0.75f,-0.75f,0.5f,d[0],d[1],d[2]};
                    v[face*3+2]={ 0.0f,  0.75f,0.5f,d[0],d[1],d[2]};
                }
                CHECK_HR(directions->Unlock());
            }
            if(cube) {
                D3DLOCKED_RECT locked{};
                for(UINT face=0;face<6;++face) {
                    CHECK_HR(cube->LockRect(D3DCUBEMAP_FACES(face),0,&locked,nullptr,0));
                    if(locked.pBits)fillLocked(locked,4,faceColour[face]);
                    CHECK_HR(cube->UnlockRect(D3DCUBEMAP_FACES(face),0));
                }
            }
            auto drawFace=[&](UINT face)->DWORD {
                if(FAILED(device->SetRenderTarget(0,target)))return 0xFFFFFFFFu;
                if(FAILED(device->Clear(0,nullptr,D3DCLEAR_TARGET,0xff000000,1.0f,0)))return 0xFFFFFFFFu;
                device->BeginScene();
                const HRESULT drawn=device->DrawPrimitive(D3DPT_TRIANGLELIST,face*3,1);
                device->EndScene();
                if(FAILED(drawn)||FAILED(device->GetRenderTargetData(target,staging)))return 0xFFFFFFFFu;
                D3DLOCKED_RECT read{};
                if(FAILED(staging->LockRect(&read,nullptr,D3DLOCK_READONLY))||!read.pBits)return 0xFFFFFFFFu;
                const unsigned char* p=static_cast<const unsigned char*>(read.pBits)+32*read.Pitch+32*4;
                const DWORD rgb=DWORD(p[2])<<16|DWORD(p[1])<<8|p[0];
                staging->UnlockRect();
                return rgb;
            };
            CHECK(cube&&target&&staging&&vsCube&&psCube&&cubeDecl&&directions);
            if(cube&&target&&staging&&vsCube&&psCube&&cubeDecl&&directions) {
                CHECK_HR(device->SetVertexShader(vsCube));
                CHECK_HR(device->SetPixelShader(psCube));
                CHECK_HR(device->SetVertexDeclaration(cubeDecl));
                CHECK_HR(device->SetStreamSource(0,directions,0,sizeof(DirectionVertex)));
                CHECK_HR(device->SetTexture(0,cube));
                bool everyFace=true;
                for(UINT face=0;face<6;++face) {
                    const DWORD got=drawFace(face);
                    if(got!=(faceColour[face]&0x00ffffffu)) {
                        everyFace=false;
                        outNum("  cube sample face ",face);outHex("  read ",got);
                    }
                }
                CHECK(everyFace);
                CHECK_HR(device->SetVertexShader(nullptr));
                CHECK_HR(device->SetPixelShader(nullptr));

                // The fixed-function path declares a cube for a stage with one
                // bound, and passes the three-component coordinate through.
                CHECK_HR(device->SetFVF(D3DFVF_XYZ|D3DFVF_TEX1|D3DFVF_TEXCOORDSIZE3(0)));
                D3DMATRIX identity{};
                identity._11=identity._22=identity._33=identity._44=1.0f;
                CHECK_HR(device->SetTransform(D3DTS_WORLD,&identity));
                CHECK_HR(device->SetTransform(D3DTS_VIEW,&identity));
                CHECK_HR(device->SetTransform(D3DTS_PROJECTION,&identity));
                CHECK_HR(device->SetRenderState(D3DRS_LIGHTING,FALSE));
                CHECK_HR(device->SetRenderState(D3DRS_ZENABLE,FALSE));
                CHECK_HR(device->SetTextureStageState(0,D3DTSS_COLOROP,D3DTOP_SELECTARG1));
                CHECK_HR(device->SetTextureStageState(0,D3DTSS_COLORARG1,D3DTA_TEXTURE));
                CHECK_HR(device->SetTextureStageState(0,D3DTSS_ALPHAOP,D3DTOP_SELECTARG1));
                CHECK_HR(device->SetTextureStageState(0,D3DTSS_ALPHAARG1,D3DTA_TEXTURE));
                bool everyFfpFace=true;
                for(UINT face=0;face<6;++face) {
                    const DWORD got=drawFace(face);
                    if(got!=(faceColour[face]&0x00ffffffu)) {
                        everyFfpFace=false;
                        outNum("  ffp cube sample face ",face);outHex("  read ",got);
                    }
                }
                CHECK(everyFfpFace);
                CHECK_HR(device->SetTextureStageState(0,D3DTSS_COLOROP,D3DTOP_MODULATE));
                CHECK_HR(device->SetTextureStageState(0,D3DTSS_COLORARG1,D3DTA_TEXTURE));
                CHECK_HR(device->SetTextureStageState(0,D3DTSS_ALPHAOP,D3DTOP_SELECTARG1));
                CHECK_HR(device->SetTexture(0,nullptr));
                CHECK_HR(device->SetStreamSource(0,nullptr,0,0));
                CHECK_HR(device->SetRenderTarget(0,backBuffer));
            }
            if(directions)directions->Release();
            if(cubeDecl)cubeDecl->Release();
            if(psCube)psCube->Release();
            if(vsCube)vsCube->Release();
        }
        if(cube)cube->Release();
        if(decl)decl->Release();
        if(psColour)psColour->Release();
        if(vsPass)vsPass->Release();
        if(clip)clip->Release();
        if(staging)staging->Release();
        if(target)target->Release();
        CHECK(refsOf(device)==cubeBase);
    }

    // Triangle fans (D3DPT_TRIANGLEFAN) across all four draw entrypoints:
    // DrawPrimitive, DrawIndexedPrimitive (16-bit & 32-bit, partial IB lock &
    // D3DLOCK_READONLY), DrawPrimitiveUP, and DrawIndexedPrimitiveUP (16-bit &
    // 32-bit), plus winding-order culling under D3DCULL_CCW / D3DCULL_CW and
    // primitiveCount == 0 no-op safety.
    {
        const ULONG fanBase=refsOf(device);
        IDirect3DSurface9* target=nullptr;
        IDirect3DSurface9* staging=nullptr;
        CHECK_HR(device->CreateRenderTarget(64,64,D3DFMT_X8R8G8B8,D3DMULTISAMPLE_NONE,0,FALSE,&target,nullptr));
        CHECK_HR(device->CreateOffscreenPlainSurface(64,64,D3DFMT_X8R8G8B8,D3DPOOL_SYSTEMMEM,&staging,nullptr));
        auto readPixel=[&](const unsigned char* bits,INT pitch,unsigned x,unsigned y)->DWORD {
            const unsigned char* p=bits+y*pitch+x*4;
            return DWORD(p[2])<<16|DWORD(p[1])<<8|p[0];
        };
        auto fillQuadFan=[](ColourVertex* dst,DWORD colour,bool reversed) {
            const ColourVertex fwd[4]={
                { 8.0f, 8.0f,0.0f,1.0f,colour},
                {56.0f, 8.0f,0.0f,1.0f,colour},
                {56.0f,56.0f,0.0f,1.0f,colour},
                { 8.0f,56.0f,0.0f,1.0f,colour},
            };
            if(!reversed) {
                for(unsigned i=0;i<4;++i)dst[i]=fwd[i];
            } else {
                dst[0]=fwd[0];dst[1]=fwd[3];dst[2]=fwd[2];dst[3]=fwd[1];
            }
        };
        auto fillPentagonFan=[](ColourVertex* dst,DWORD colour,bool reversed) {
            const ColourVertex fwd[5]={
                {32.0f, 8.0f,0.0f,1.0f,colour},
                {56.0f,24.0f,0.0f,1.0f,colour},
                {48.0f,56.0f,0.0f,1.0f,colour},
                {16.0f,56.0f,0.0f,1.0f,colour},
                { 8.0f,24.0f,0.0f,1.0f,colour},
            };
            if(!reversed) {
                for(unsigned i=0;i<5;++i)dst[i]=fwd[i];
            } else {
                dst[0]=fwd[0];dst[1]=fwd[4];dst[2]=fwd[3];dst[3]=fwd[2];dst[4]=fwd[1];
            }
        };
        auto setupState=[&](DWORD cullMode) {
            CHECK_HR(device->SetVertexShader(nullptr));
            CHECK_HR(device->SetPixelShader(nullptr));
            CHECK_HR(device->SetFVF(D3DFVF_XYZRHW|D3DFVF_DIFFUSE));
            CHECK_HR(device->SetRenderState(D3DRS_LIGHTING,FALSE));
            CHECK_HR(device->SetRenderState(D3DRS_CULLMODE,cullMode));
            CHECK_HR(device->SetRenderState(D3DRS_ZENABLE,FALSE));
            CHECK_HR(device->SetRenderState(D3DRS_ALPHABLENDENABLE,FALSE));
            CHECK_HR(device->SetTextureStageState(0,D3DTSS_COLOROP,D3DTOP_SELECTARG1));
            CHECK_HR(device->SetTextureStageState(0,D3DTSS_COLORARG1,D3DTA_DIFFUSE));
            CHECK_HR(device->SetTextureStageState(0,D3DTSS_ALPHAOP,D3DTOP_SELECTARG1));
            CHECK_HR(device->SetTextureStageState(0,D3DTSS_ALPHAARG1,D3DTA_DIFFUSE));
            CHECK_HR(device->SetRenderTarget(0,target));
            D3DVIEWPORT9 full{0,0,64,64,0.0f,1.0f};
            CHECK_HR(device->SetViewport(&full));
        };
        auto clearAndRead=[&](auto&& drawFn,DWORD* outPixels,const unsigned (*coords)[2],unsigned count)->bool {
            if(FAILED(device->Clear(0,nullptr,D3DCLEAR_TARGET,0xff000000,1.0f,0)))return false;
            device->BeginScene();
            const HRESULT hr=drawFn();
            device->EndScene();
            if(FAILED(hr))return false;
            if(FAILED(device->GetRenderTargetData(target,staging)))return false;
            D3DLOCKED_RECT locked{};
            if(FAILED(staging->LockRect(&locked,nullptr,D3DLOCK_READONLY))||!locked.pBits)return false;
            for(unsigned i=0;i<count;++i)
                outPixels[i]=readPixel(static_cast<const unsigned char*>(locked.pBits),locked.Pitch,coords[i][0],coords[i][1]);
            staging->UnlockRect();
            return true;
        };
        if(target&&staging) {
            setupState(D3DCULL_CCW);
            const unsigned quadPts[3][2]={{44,16},{16,44},{4,4}};
            const unsigned pentPts[4][2]={{46,30},{32,40},{18,30},{4,4}};
            DWORD px[4]{};

            // 1. DrawPrimitive(D3DPT_TRIANGLEFAN) with startVertex > 0, quad, pentagon,
            //    winding order under D3DCULL_CCW / D3DCULL_CW, and count == 0 no-op.
            IDirect3DVertexBuffer9* vb=nullptr;
            CHECK_HR(device->CreateVertexBuffer(16*sizeof(ColourVertex),D3DUSAGE_WRITEONLY,0,D3DPOOL_MANAGED,&vb,nullptr));
            if(vb) {
                ColourVertex* v=nullptr;
                CHECK_HR(vb->Lock(0,0,reinterpret_cast<void**>(&v),0));
                if(v) {
                    // 0..1: dummy black offscreen vertices; 2..6: forward pentagon (red)
                    // 7..10: forward quad (green); 11..14: reversed quad (blue)
                    v[0]={0,0,0,1,0xff000000};v[1]={0,0,0,1,0xff000000};
                    fillPentagonFan(v+2,0xffff0000,false);
                    fillQuadFan(v+7,0xff00ff00,false);
                    fillQuadFan(v+11,0xff0000ff,true);
                }
                CHECK_HR(vb->Unlock());
                CHECK_HR(device->SetStreamSource(0,vb,0,sizeof(ColourVertex)));

                // Pentagon with startVertex = 2, primitiveCount = 3 under D3DCULL_CCW.
                CHECK(clearAndRead([&]{return device->DrawPrimitive(D3DPT_TRIANGLEFAN,2,3);},px,pentPts,4));
                CHECK(px[0]==0xff0000&&px[1]==0xff0000&&px[2]==0xff0000&&px[3]==0x000000);

                // Quad with startVertex = 7, primitiveCount = 2 under D3DCULL_CCW.
                CHECK(clearAndRead([&]{return device->DrawPrimitive(D3DPT_TRIANGLEFAN,7,2);},px,quadPts,3));
                CHECK(px[0]==0x00ff00&&px[1]==0x00ff00&&px[2]==0x000000);

                // Reversed quad (startVertex = 11) is culled under D3DCULL_CCW.
                CHECK(clearAndRead([&]{return device->DrawPrimitive(D3DPT_TRIANGLEFAN,11,2);},px,quadPts,3));
                CHECK(px[0]==0x000000&&px[1]==0x000000&&px[2]==0x000000);

                // Under D3DCULL_CW, reversed quad draws and forward quad is culled.
                CHECK_HR(device->SetRenderState(D3DRS_CULLMODE,D3DCULL_CW));
                CHECK(clearAndRead([&]{return device->DrawPrimitive(D3DPT_TRIANGLEFAN,11,2);},px,quadPts,3));
                CHECK(px[0]==0x0000ff&&px[1]==0x0000ff&&px[2]==0x000000);
                CHECK(clearAndRead([&]{return device->DrawPrimitive(D3DPT_TRIANGLEFAN,7,2);},px,quadPts,3));
                CHECK(px[0]==0x000000&&px[1]==0x000000&&px[2]==0x000000);
                CHECK_HR(device->SetRenderState(D3DRS_CULLMODE,D3DCULL_CCW));

                // primitiveCount == 0 is a no-op returning D3D_OK.
                CHECK(clearAndRead([&]{return device->DrawPrimitive(D3DPT_TRIANGLEFAN,2,0);},px,pentPts,4));
                CHECK(px[0]==0x000000&&px[1]==0x000000&&px[2]==0x000000&&px[3]==0x000000);

                // 2. DrawIndexedPrimitive(D3DPT_TRIANGLEFAN) with D3DFMT_INDEX16:
                //    non-zero startIndex, non-zero baseVertex, partial lock + READONLY,
                //    and GetIndices preservation.
                // VB layout: [0..2]=dummy, [3..7]=pentagon (cyan), [8..10]=tri for TRIANGLELIST check (yellow)
                CHECK_HR(vb->Lock(0,0,reinterpret_cast<void**>(&v),0));
                if(v) {
                    for(unsigned i=0;i<3;++i)v[i]={0,0,0,1,0xff000000};
                    fillPentagonFan(v+3,0xff00ffff,false);
                    v[8]={8.0f,8.0f,0.0f,1.0f,0xffffff00};
                    v[9]={56.0f,8.0f,0.0f,1.0f,0xffffff00};
                    v[10]={32.0f,56.0f,0.0f,1.0f,0xffffff00};
                }
                CHECK_HR(vb->Unlock());

                IDirect3DIndexBuffer9* ib16=nullptr;
                // 10 x 16-bit indices: [0..1]=dummy, [2..6]=pentagon (0..4 relative to baseVertex=3), [7..9]=triangle list
                CHECK_HR(device->CreateIndexBuffer(10*sizeof(WORD),D3DUSAGE_WRITEONLY,D3DFMT_INDEX16,D3DPOOL_MANAGED,&ib16,nullptr));
                if(ib16) {
                    WORD* idx=nullptr;
                    // First lock: write first 4 indices [0..3] with DISCARD
                    CHECK_HR(ib16->Lock(0,4*sizeof(WORD),reinterpret_cast<void**>(&idx),D3DLOCK_DISCARD));
                    if(idx){idx[0]=99;idx[1]=99;idx[2]=0;idx[3]=1;}
                    CHECK_HR(ib16->Unlock());
                    // Second partial lock at offset 4*sizeof(WORD): write [4..9] without DISCARD
                    CHECK_HR(ib16->Lock(4*sizeof(WORD),6*sizeof(WORD),reinterpret_cast<void**>(&idx),0));
                    if(idx){idx[0]=2;idx[1]=3;idx[2]=4;idx[3]=8;idx[4]=9;idx[5]=10;}
                    CHECK_HR(ib16->Unlock());
                    // Read-only lock verifies both halves are intact in shadow and leaves GPU untouched.
                    CHECK_HR(ib16->Lock(0,0,reinterpret_cast<void**>(&idx),D3DLOCK_READONLY));
                    if(idx)CHECK(idx[0]==99&&idx[2]==0&&idx[3]==1&&idx[4]==2&&idx[6]==4&&idx[9]==10);
                    CHECK_HR(ib16->Unlock());

                    CHECK_HR(device->SetIndices(ib16));
                    const ULONG ib16Refs=refsOf(ib16);
                    // baseVertex = 3, startIndex = 2, primitiveCount = 3 -> pentagon in cyan
                    CHECK(clearAndRead([&]{return device->DrawIndexedPrimitive(D3DPT_TRIANGLEFAN,3,0,5,2,3);},px,pentPts,4));
                    CHECK(px[0]==0x00ffff&&px[1]==0x00ffff&&px[2]==0x00ffff&&px[3]==0x000000);
                    // Verify GetIndices and refcount are unchanged after fan draw!
                    IDirect3DIndexBuffer9* boundIb=nullptr;
                    CHECK_HR(device->GetIndices(&boundIb));
                    CHECK(boundIb==ib16);
                    if(boundIb)boundIb->Release();
                    CHECK(refsOf(ib16)==ib16Refs);

                    // Out-of-bounds startIndex + primitiveCount + 2 is rejected.
                    CHECK_HR_IS(device->DrawIndexedPrimitive(D3DPT_TRIANGLEFAN,3,0,5,6,3),D3DERR_INVALIDCALL);
                    // primitiveCount == 0 is a no-op.
                    CHECK(clearAndRead([&]{return device->DrawIndexedPrimitive(D3DPT_TRIANGLEFAN,3,0,5,2,0);},px,pentPts,4));
                    CHECK(px[0]==0x000000&&px[1]==0x000000&&px[2]==0x000000&&px[3]==0x000000);
                    // Subsequent TRIANGLELIST draw still uses the guest's bound IB.
                    const unsigned triPts[2][2]={{32,20},{4,4}};
                    CHECK(clearAndRead([&]{return device->DrawIndexedPrimitive(D3DPT_TRIANGLELIST,0,8,3,7,1);},px,triPts,2));
                    CHECK(px[0]==0xffff00&&px[1]==0x000000);

                    CHECK_HR(device->SetIndices(nullptr));
                    ib16->Release();
                }

                // 3. DrawIndexedPrimitive(D3DPT_TRIANGLEFAN) with D3DFMT_INDEX32:
                //    non-zero startIndex, non-zero baseVertex, and GetIndices check.
                // VB layout: [0..1]=dummy, [2..5]=quad (magenta)
                CHECK_HR(vb->Lock(0,0,reinterpret_cast<void**>(&v),0));
                if(v) {
                    v[0]={0,0,0,1,0xff000000};v[1]={0,0,0,1,0xff000000};
                    fillQuadFan(v+2,0xffff00ff,false);
                }
                CHECK_HR(vb->Unlock());
                IDirect3DIndexBuffer9* ib32=nullptr;
                CHECK_HR(device->CreateIndexBuffer(5*sizeof(DWORD),D3DUSAGE_WRITEONLY,D3DFMT_INDEX32,D3DPOOL_MANAGED,&ib32,nullptr));
                if(ib32) {
                    DWORD* idx=nullptr;
                    CHECK_HR(ib32->Lock(0,0,reinterpret_cast<void**>(&idx),0));
                    if(idx){idx[0]=77;idx[1]=0;idx[2]=1;idx[3]=2;idx[4]=3;}
                    CHECK_HR(ib32->Unlock());
                    CHECK_HR(device->SetIndices(ib32));
                    CHECK(clearAndRead([&]{return device->DrawIndexedPrimitive(D3DPT_TRIANGLEFAN,2,0,4,1,2);},px,quadPts,3));
                    CHECK(px[0]==0xff00ff&&px[1]==0xff00ff&&px[2]==0x000000);
                    IDirect3DIndexBuffer9* boundIb=nullptr;
                    CHECK_HR(device->GetIndices(&boundIb));
                    CHECK(boundIb==ib32);
                    if(boundIb)boundIb->Release();
                    CHECK_HR(device->SetIndices(nullptr));
                    ib32->Release();
                }

                vb->Release();
            }

            // 4. DrawPrimitiveUP(D3DPT_TRIANGLEFAN): pentagon, quad, reversed culling, and count == 0.
            {
                ColourVertex pent[5]{};
                fillPentagonFan(pent,0xffff8000,false);
                CHECK(clearAndRead([&]{return device->DrawPrimitiveUP(D3DPT_TRIANGLEFAN,3,pent,sizeof(ColourVertex));},px,pentPts,4));
                CHECK(px[0]==0xff8000&&px[1]==0xff8000&&px[2]==0xff8000&&px[3]==0x000000);

                ColourVertex revPent[5]{};
                fillPentagonFan(revPent,0xffff8000,true);
                CHECK(clearAndRead([&]{return device->DrawPrimitiveUP(D3DPT_TRIANGLEFAN,3,revPent,sizeof(ColourVertex));},px,pentPts,4));
                CHECK(px[0]==0x000000&&px[1]==0x000000&&px[2]==0x000000&&px[3]==0x000000);

                CHECK(clearAndRead([&]{return device->DrawPrimitiveUP(D3DPT_TRIANGLEFAN,0,pent,sizeof(ColourVertex));},px,pentPts,4));
                CHECK(px[0]==0x000000&&px[1]==0x000000&&px[2]==0x000000&&px[3]==0x000000);
            }

            // 5. DrawIndexedPrimitiveUP(D3DPT_TRIANGLEFAN) with D3DFMT_INDEX16 and D3DFMT_INDEX32,
            //    minIndex > 0, count == 0, and invalid argument checks.
            {
                ColourVertex verts[8]{};
                for(unsigned i=0;i<2;++i)verts[i]={0,0,0,1,0xff000000};
                fillPentagonFan(verts+2,0xff20c040,false);
                const WORD idx16[5]={2,3,4,5,6};
                CHECK(clearAndRead([&]{return device->DrawIndexedPrimitiveUP(
                    D3DPT_TRIANGLEFAN,2,5,3,idx16,D3DFMT_INDEX16,verts,sizeof(ColourVertex));},px,pentPts,4));
                CHECK(px[0]==0x20c040&&px[1]==0x20c040&&px[2]==0x20c040&&px[3]==0x000000);

                for(unsigned i=0;i<3;++i)verts[i]={0,0,0,1,0xff000000};
                fillQuadFan(verts+3,0xff4080ff,false);
                const DWORD idx32[4]={3,4,5,6};
                CHECK(clearAndRead([&]{return device->DrawIndexedPrimitiveUP(
                    D3DPT_TRIANGLEFAN,3,4,2,idx32,D3DFMT_INDEX32,verts,sizeof(ColourVertex));},px,quadPts,3));
                CHECK(px[0]==0x4080ff&&px[1]==0x4080ff&&px[2]==0x000000);

                CHECK(clearAndRead([&]{return device->DrawIndexedPrimitiveUP(
                    D3DPT_TRIANGLEFAN,3,4,0,idx32,D3DFMT_INDEX32,verts,sizeof(ColourVertex));},px,quadPts,3));
                CHECK(px[0]==0x000000&&px[1]==0x000000&&px[2]==0x000000);

                CHECK_HR_IS(device->DrawIndexedPrimitiveUP(
                    D3DPT_TRIANGLEFAN,0,4,2,nullptr,D3DFMT_INDEX16,verts,sizeof(ColourVertex)),D3DERR_INVALIDCALL);
                CHECK_HR_IS(device->DrawIndexedPrimitiveUP(
                    D3DPT_TRIANGLEFAN,0,4,2,idx16,D3DFMT_A8R8G8B8,verts,sizeof(ColourVertex)),D3DERR_INVALIDCALL);
            }

            CHECK_HR(device->SetStreamSource(0,nullptr,0,0));
            CHECK_HR(device->SetIndices(nullptr));
            CHECK_HR(device->SetRenderState(D3DRS_CULLMODE,D3DCULL_CCW));
            CHECK_HR(device->SetRenderState(D3DRS_ZENABLE,D3DZB_TRUE));
            CHECK_HR(device->SetRenderState(D3DRS_LIGHTING,TRUE));
            CHECK_HR(device->SetTextureStageState(0,D3DTSS_COLOROP,D3DTOP_MODULATE));
            CHECK_HR(device->SetTextureStageState(0,D3DTSS_COLORARG1,D3DTA_TEXTURE));
            CHECK_HR(device->SetTextureStageState(0,D3DTSS_ALPHAOP,D3DTOP_SELECTARG1));
            CHECK_HR(device->SetTextureStageState(0,D3DTSS_ALPHAARG1,D3DTA_TEXTURE));
            CHECK_HR(device->SetRenderTarget(0,backBuffer));
        }
        if(staging)staging->Release();
        if(target)target->Release();
        CHECK(refsOf(device)==fanBase);
    }

    // A query outlives a Reset: it holds the device and its context, which Reset
    // keeps. An open state-block recording is dropped by Reset.
    IDirect3DQuery9* survivor=nullptr;
    CHECK_HR(device->CreateQuery(D3DQUERYTYPE_EVENT,&survivor));
    CHECK(refsOf(device)==deviceRefs+1);
    CHECK_HR(device->BeginStateBlock());

    // Reset rebuilds the swap chain, as D3D9 documents.
    CHECK_HR(device->Reset(&present));
    {
        IDirect3DStateBlock9* afterResetBlock=nullptr;
        CHECK_HR_IS(device->EndStateBlock(&afterResetBlock),D3DERR_INVALIDCALL);
        CHECK(afterResetBlock==nullptr);
    }
    if(survivor) {
        BOOL signalled=FALSE;
        CHECK_HR(survivor->Issue(D3DISSUE_END));
        CHECK_HR_IS(drain(survivor,&signalled,sizeof signalled),S_OK);
        CHECK(signalled==TRUE);
        survivor->Release();
    }
    CHECK(refsOf(device)==deviceRefs);
    IDirect3DSurface9* afterReset=nullptr;
    CHECK_HR(device->GetBackBuffer(0,0,D3DBACKBUFFER_TYPE_MONO,&afterReset));
    CHECK(afterReset!=nullptr);
    if(afterReset)afterReset->Release();

    // ResetEx ends a recording exactly as Reset does, and the recording lets go
    // of what it had captured.
    {
        IDirect3DTexture9* captured=nullptr;
        CHECK_HR(device->CreateTexture(4,4,1,0,D3DFMT_A8R8G8B8,D3DPOOL_MANAGED,&captured,nullptr));
        CHECK(captured!=nullptr);
        if(captured) {
            const ULONG before=refsOf(captured);
            CHECK_HR(device->BeginStateBlock());
            CHECK_HR(device->SetRenderState(D3DRS_CULLMODE,D3DCULL_CW));
            CHECK_HR(device->SetTexture(5,captured));
            CHECK(refsOf(captured)==before+1);   // the recording holds it
            CHECK_HR(device->ResetEx(&present,nullptr));
            CHECK(refsOf(captured)==before);
            IDirect3DStateBlock9* afterResetEx=reinterpret_cast<IDirect3DStateBlock9*>(device);
            CHECK_HR_IS(device->EndStateBlock(&afterResetEx),D3DERR_INVALIDCALL);
            CHECK(afterResetEx==nullptr);
            IDirect3DBaseTexture9* got=nullptr;
            CHECK_HR(device->GetTexture(5,&got));
            CHECK(got==nullptr);   // the recording never reached the device
            captured->Release();
        }
    }
    CHECK(refsOf(device)==deviceRefs);
    CHECK_HR(device->BeginStateBlock());   // and a new recording can begin
    {
        IDirect3DStateBlock9* fresh=nullptr;
        CHECK_HR(device->EndStateBlock(&fresh));
        if(fresh)fresh->Release();
    }

    // Triangle fan rendering still works cleanly after Reset & ResetEx released
    // the cached fan index buffer.
    {
        IDirect3DSurface9* postRt=nullptr;
        IDirect3DSurface9* postStaging=nullptr;
        IDirect3DSurface9* postBack=nullptr;
        CHECK_HR(device->GetBackBuffer(0,0,D3DBACKBUFFER_TYPE_MONO,&postBack));
        CHECK_HR(device->CreateRenderTarget(64,64,D3DFMT_X8R8G8B8,D3DMULTISAMPLE_NONE,0,FALSE,&postRt,nullptr));
        CHECK_HR(device->CreateOffscreenPlainSurface(64,64,D3DFMT_X8R8G8B8,D3DPOOL_SYSTEMMEM,&postStaging,nullptr));
        if(postRt&&postStaging) {
            const ColourVertex quad[4]={
                { 8.0f, 8.0f,0.0f,1.0f,0xffff0000},
                {56.0f, 8.0f,0.0f,1.0f,0xffff0000},
                {56.0f,56.0f,0.0f,1.0f,0xffff0000},
                { 8.0f,56.0f,0.0f,1.0f,0xffff0000},
            };
            CHECK_HR(device->SetFVF(D3DFVF_XYZRHW|D3DFVF_DIFFUSE));
            CHECK_HR(device->SetRenderState(D3DRS_LIGHTING,FALSE));
            CHECK_HR(device->SetRenderState(D3DRS_CULLMODE,D3DCULL_CCW));
            CHECK_HR(device->SetRenderState(D3DRS_ZENABLE,FALSE));
            CHECK_HR(device->SetTextureStageState(0,D3DTSS_COLOROP,D3DTOP_SELECTARG1));
            CHECK_HR(device->SetTextureStageState(0,D3DTSS_COLORARG1,D3DTA_DIFFUSE));
            CHECK_HR(device->SetTextureStageState(0,D3DTSS_ALPHAOP,D3DTOP_SELECTARG1));
            CHECK_HR(device->SetTextureStageState(0,D3DTSS_ALPHAARG1,D3DTA_DIFFUSE));
            CHECK_HR(device->SetRenderTarget(0,postRt));
            D3DVIEWPORT9 full{0,0,64,64,0.0f,1.0f};
            CHECK_HR(device->SetViewport(&full));
            CHECK_HR(device->Clear(0,nullptr,D3DCLEAR_TARGET,0xff000000,1.0f,0));
            CHECK_HR(device->BeginScene());
            CHECK_HR(device->DrawPrimitiveUP(D3DPT_TRIANGLEFAN,2,quad,sizeof(ColourVertex)));
            CHECK_HR(device->EndScene());
            CHECK_HR(device->GetRenderTargetData(postRt,postStaging));
            D3DLOCKED_RECT locked{};
            CHECK_HR(postStaging->LockRect(&locked,nullptr,D3DLOCK_READONLY));
            if(locked.pBits) {
                const unsigned char* p0=static_cast<const unsigned char*>(locked.pBits)+16*locked.Pitch+44*4;
                const unsigned char* p1=static_cast<const unsigned char*>(locked.pBits)+44*locked.Pitch+16*4;
                CHECK(p0[2]>0x80&&p0[1]<0x40&&p0[0]<0x40);
                CHECK(p1[2]>0x80&&p1[1]<0x40&&p1[0]<0x40);
            }
            CHECK_HR(postStaging->UnlockRect());
            if(postBack)CHECK_HR(device->SetRenderTarget(0,postBack));
        }
        if(postBack)postBack->Release();
        if(postStaging)postStaging->Release();
        if(postRt)postRt->Release();
    }

    // A guest shader in one stage with the fixed-function pipeline in the other,
    // and the generated shaders' constants kept apart from the guest's arrays.
    // Colours are A8R8G8B8; the clear colour differs from every expected pixel.
    {
        IDirect3DSurface9* target=nullptr;
        IDirect3DSurface9* staging=nullptr;
        CHECK_HR(device->CreateRenderTarget(64,64,D3DFMT_A8R8G8B8,D3DMULTISAMPLE_NONE,0,FALSE,&target,nullptr));
        CHECK_HR(device->CreateOffscreenPlainSurface(64,64,D3DFMT_A8R8G8B8,D3DPOOL_SYSTEMMEM,&staging,nullptr));
        auto makeBuffer=[&](const void* data,UINT bytes)->IDirect3DVertexBuffer9* {
            IDirect3DVertexBuffer9* buffer=nullptr;
            if(FAILED(device->CreateVertexBuffer(bytes,D3DUSAGE_WRITEONLY,0,D3DPOOL_MANAGED,&buffer,nullptr))
                    ||!buffer)return nullptr;
            void* mapped=nullptr;
            if(SUCCEEDED(buffer->Lock(0,0,&mapped,0))&&mapped)memcpy(mapped,data,bytes);
            buffer->Unlock();
            return buffer;
        };
        struct ClipColour { float x,y,z; DWORD colour; };
        struct ClipTexture { float x,y,z; DWORD colour; float u,v; };
        const DWORD diffuse=0xff3070d0u,clear=0xff102030u;
        const ClipColour clipColour[3]={{-0.75f,-0.75f,0.5f,diffuse},{0.75f,-0.75f,0.5f,diffuse},
                                        {0.0f,0.75f,0.5f,diffuse}};
        const DWORD textureDiffuse=0xffff80ffu;
        const ClipTexture clipTexture[3]={{-0.75f,-0.75f,0.5f,textureDiffuse,0.5f,0.5f},
                                          {0.75f,-0.75f,0.5f,textureDiffuse,0.5f,0.5f},
                                          {0.0f,0.75f,0.5f,textureDiffuse,0.5f,0.5f}};
        IDirect3DVertexBuffer9* screen=colourTriangle(device,diffuse);
        IDirect3DVertexBuffer9* clipped=makeBuffer(clipColour,sizeof clipColour);
        IDirect3DVertexBuffer9* clippedTexture=makeBuffer(clipTexture,sizeof clipTexture);
        IDirect3DVertexShader9* vsColour=nullptr;
        IDirect3DVertexShader9* vsTexture=nullptr;
        IDirect3DPixelShader9* psC0=nullptr;
        IDirect3DPixelShader9* psT0=nullptr;
        IDirect3DPixelShader9* psT1=nullptr;
        IDirect3DVertexBuffer9* secondCoordinate=nullptr;
        IDirect3DVertexDeclaration9* secondCoordinateDecl=nullptr;
        IDirect3DVertexDeclaration9* colourDecl=nullptr;
        IDirect3DVertexDeclaration9* textureDecl=nullptr;
        IDirect3DTexture9* solid=nullptr;
        CHECK_HR(device->CreateVertexShader(colourVs,&vsColour));
        CHECK_HR(device->CreateVertexShader(texVs,&vsTexture));
        CHECK_HR(device->CreatePixelShader(constantPs0,&psC0));
        CHECK_HR(device->CreatePixelShader(texcoordPs,&psT0));
        CHECK_HR(device->CreatePixelShader(texcoord1Ps,&psT1));
        // A pre-transformed triangle whose only coordinate is TEXCOORD1, a float4
        // of (128/255, 64/255, 0, 1): a declaration with a gap before its index.
        struct SecondCoordinate { float x,y,z,w; float u,v,s,t; };
        const float half=128.0f/255.0f,quarter=64.0f/255.0f;
        const SecondCoordinate second[3]={{ 8.0f, 8.0f,0.0f,1.0f,half,quarter,0.0f,1.0f},
                                          {56.0f, 8.0f,0.0f,1.0f,half,quarter,0.0f,1.0f},
                                          {32.0f,56.0f,0.0f,1.0f,half,quarter,0.0f,1.0f}};
        secondCoordinate=makeBuffer(second,sizeof second);
        const D3DVERTEXELEMENT9 secondElements[]={
            {0,0,D3DDECLTYPE_FLOAT4,D3DDECLMETHOD_DEFAULT,D3DDECLUSAGE_POSITIONT,0},
            {0,16,D3DDECLTYPE_FLOAT4,D3DDECLMETHOD_DEFAULT,D3DDECLUSAGE_TEXCOORD,1},D3DDECL_END()};
        CHECK_HR(device->CreateVertexDeclaration(secondElements,&secondCoordinateDecl));
        const D3DVERTEXELEMENT9 colourElements[]={
            {0,0,D3DDECLTYPE_FLOAT3,D3DDECLMETHOD_DEFAULT,D3DDECLUSAGE_POSITION,0},
            {0,12,D3DDECLTYPE_D3DCOLOR,D3DDECLMETHOD_DEFAULT,D3DDECLUSAGE_COLOR,0},D3DDECL_END()};
        const D3DVERTEXELEMENT9 textureElements[]={
            {0,0,D3DDECLTYPE_FLOAT3,D3DDECLMETHOD_DEFAULT,D3DDECLUSAGE_POSITION,0},
            {0,12,D3DDECLTYPE_D3DCOLOR,D3DDECLMETHOD_DEFAULT,D3DDECLUSAGE_COLOR,0},
            {0,16,D3DDECLTYPE_FLOAT2,D3DDECLMETHOD_DEFAULT,D3DDECLUSAGE_TEXCOORD,0},D3DDECL_END()};
        CHECK_HR(device->CreateVertexDeclaration(colourElements,&colourDecl));
        CHECK_HR(device->CreateVertexDeclaration(textureElements,&textureDecl));
        CHECK_HR(device->CreateTexture(1,1,1,0,D3DFMT_A8R8G8B8,D3DPOOL_MANAGED,&solid,nullptr));
        if(solid) {
            D3DLOCKED_RECT locked{};
            CHECK_HR(solid->LockRect(0,&locked,nullptr,0));
            if(locked.pBits)*static_cast<DWORD*>(locked.pBits)=0xff80c040u;
            CHECK_HR(solid->UnlockRect(0));
        }
        const bool ready=target&&staging&&screen&&clipped&&clippedTexture&&vsColour&&vsTexture&&psC0&&psT0&&psT1
                         &&secondCoordinate&&secondCoordinateDecl&&colourDecl&&textureDecl&&solid;
        CHECK(ready);
        if(ready) {
            D3DVIEWPORT9 full{0,0,64,64,0.0f,1.0f};
            CHECK_HR(device->SetViewport(&full));
            CHECK_HR(device->SetRenderState(D3DRS_LIGHTING,FALSE));
            CHECK_HR(device->SetRenderState(D3DRS_CULLMODE,D3DCULL_NONE));
            CHECK_HR(device->SetRenderState(D3DRS_ZENABLE,FALSE));
            CHECK_HR(device->SetRenderState(D3DRS_ALPHABLENDENABLE,FALSE));
            CHECK_HR(device->SetTexture(0,nullptr));
            CHECK_HR(device->SetTextureStageState(1,D3DTSS_COLOROP,D3DTOP_DISABLE));
            CHECK_HR(device->SetTextureStageState(1,D3DTSS_ALPHAOP,D3DTOP_DISABLE));
            auto stageZero=[&](DWORD op,DWORD arg1,DWORD arg2) {
                CHECK_HR(device->SetTextureStageState(0,D3DTSS_COLOROP,op));
                CHECK_HR(device->SetTextureStageState(0,D3DTSS_COLORARG1,arg1));
                CHECK_HR(device->SetTextureStageState(0,D3DTSS_COLORARG2,arg2));
                CHECK_HR(device->SetTextureStageState(0,D3DTSS_ALPHAOP,D3DTOP_SELECTARG1));
                CHECK_HR(device->SetTextureStageState(0,D3DTSS_ALPHAARG1,arg1&D3DTA_SELECTMASK));
            };

            // (a) fixed-function vertex stage, guest pixel shader: the triangle is
            // the shader's c0, and nothing outside it is drawn.
            CHECK_HR(device->SetVertexShader(nullptr));
            CHECK_HR(device->SetFVF(D3DFVF_XYZRHW|D3DFVF_DIFFUSE));
            CHECK_HR(device->SetStreamSource(0,screen,0,sizeof(ColourVertex)));
            CHECK_HR(device->SetPixelShader(psC0));
            static const float cyan[4]={0,1,1,1};
            CHECK_HR(device->SetPixelShaderConstantF(0,cyan,1));
            CHECK_HR(drawToStaging(device,target,staging,clear));
            expectPixel(staging,32,32,0xff00ffffu,"ffp vs + guest ps: inside is c0");
            expectPixel(staging,2,2,clear,"ffp vs + guest ps: outside is the clear colour");

            // (e) the guest pixel shader reads t0 and the vertex data has no
            // texture coordinate: the draw still lands, t0 is (0,0,0,1).
            CHECK_HR(device->SetPixelShader(psT0));
            CHECK_HR(drawToStaging(device,target,staging,0x80a0b0c0u));
            expectPixel(staging,32,32,0xff000000u,"ffp vs + guest ps: missing t0 is (0,0,0,1)");
            expectPixel(staging,2,2,0x80a0b0c0u,"ffp vs + guest ps: missing t0, outside");
            // A shader that reads t1 instead: the extra output moves from
            // TEXCOORD0 to TEXCOORD1, so the generated vertex shader is rebuilt.
            CHECK_HR(device->SetPixelShader(psT1));
            CHECK_HR(drawToStaging(device,target,staging,0x80a0b0c0u));
            expectPixel(staging,32,32,0xff000000u,"ffp vs + guest ps: missing t1 is (0,0,0,1)");
            expectPixel(staging,2,2,0x80a0b0c0u,"ffp vs + guest ps: missing t1, outside");
            // Back to a shader that reads no texture coordinate: the generated
            // vertex shader is rebuilt without the extra output.
            CHECK_HR(device->SetPixelShader(psC0));
            CHECK_HR(drawToStaging(device,target,staging,clear));
            expectPixel(staging,32,32,0xff00ffffu,"ffp vs + guest ps: rebuilt without t0");

            // (f) a declaration with TEXCOORD1 and no TEXCOORD0: t1 is the vertex
            // data, and t0 is still the missing-input (0,0,0,1).
            CHECK_HR(device->SetVertexDeclaration(secondCoordinateDecl));
            CHECK_HR(device->SetStreamSource(0,secondCoordinate,0,sizeof(SecondCoordinate)));
            CHECK_HR(device->SetPixelShader(psT1));
            CHECK_HR(drawToStaging(device,target,staging,0x80a0b0c0u));
            expectPixel(staging,32,32,0xff804000u,"sparse decl: t1 reads TEXCOORD1");
            expectPixel(staging,2,2,0x80a0b0c0u,"sparse decl: t1, outside");
            CHECK_HR(device->SetPixelShader(psT0));
            CHECK_HR(drawToStaging(device,target,staging,0x80a0b0c0u));
            expectPixel(staging,32,32,0xff000000u,"sparse decl: t0 is (0,0,0,1), not TEXCOORD1");
            CHECK_HR(device->SetPixelShader(psT1));
            CHECK_HR(drawToStaging(device,target,staging,0x80a0b0c0u));
            expectPixel(staging,32,32,0xff804000u,"sparse decl: t1 again after t0");
            CHECK_HR(device->SetStreamSource(0,screen,0,sizeof(ColourVertex)));
            CHECK_HR(device->SetFVF(D3DFVF_XYZRHW|D3DFVF_DIFFUSE));
            CHECK_HR(device->SetPixelShader(nullptr));

            // (b) guest vertex stage, fixed-function pixel stage: the vertex colour
            // passes through, then D3DTA_TFACTOR wins over the guest's c1.
            CHECK_HR(device->SetVertexShader(vsColour));
            CHECK_HR(device->SetVertexDeclaration(colourDecl));
            CHECK_HR(device->SetStreamSource(0,clipped,0,sizeof(ClipColour)));
            stageZero(D3DTOP_SELECTARG1,D3DTA_DIFFUSE,D3DTA_CURRENT);
            static const float guestC1[4]={1,0,0,1};
            CHECK_HR(device->SetPixelShaderConstantF(1,guestC1,1));
            CHECK_HR(drawToStaging(device,target,staging,clear));
            expectPixel(staging,32,32,diffuse,"guest vs + ffp ps: vertex colour passes through");
            expectPixel(staging,2,2,clear,"guest vs + ffp ps: outside is the clear colour");
            stageZero(D3DTOP_SELECTARG1,D3DTA_TFACTOR,D3DTA_CURRENT);
            CHECK_HR(device->SetRenderState(D3DRS_TEXTUREFACTOR,0xff10c050u));
            CHECK_HR(drawToStaging(device,target,staging,clear));
            expectPixel(staging,32,32,0xff10c050u,"guest vs + ffp ps: TFACTOR wins");
            float readBack[4]={};
            CHECK_HR(device->GetPixelShaderConstantF(1,readBack,1));
            CHECK(readBack[0]==1.0f&&readBack[1]==0.0f&&readBack[2]==0.0f&&readBack[3]==1.0f);

            // (d) guest vertex shader writes oT0, the generated pixel shader samples
            // stage 0: texture x diffuse, from a 1x1 texture.
            CHECK_HR(device->SetVertexShader(vsTexture));
            CHECK_HR(device->SetVertexDeclaration(textureDecl));
            CHECK_HR(device->SetStreamSource(0,clippedTexture,0,sizeof(ClipTexture)));
            CHECK_HR(device->SetTexture(0,solid));
            stageZero(D3DTOP_MODULATE,D3DTA_TEXTURE,D3DTA_DIFFUSE);
            CHECK_HR(drawToStaging(device,target,staging,clear));
            expectPixel(staging,32,32,0xff806040u,"guest vs + ffp ps: texcoord passes through");
            CHECK_HR(device->SetTexture(0,nullptr));
            CHECK_HR(device->SetVertexShader(nullptr));

            // (c) constant isolation: a fixed-function draw leaves the guest's
            // vertex constants alone, and a zeroed guest c0 does not break the
            // complement modifier.
            CHECK_HR(device->SetFVF(D3DFVF_XYZRHW|D3DFVF_DIFFUSE));
            CHECK_HR(device->SetStreamSource(0,screen,0,sizeof(ColourVertex)));
            float marker[7][4];
            for(unsigned r=0;r<7;++r)for(unsigned c=0;c<4;++c)marker[r][c]=float(r*4+c)+0.5f;
            CHECK_HR(device->SetVertexShaderConstantF(0,&marker[0][0],7));
            stageZero(D3DTOP_SELECTARG1,D3DTA_DIFFUSE,D3DTA_CURRENT);
            CHECK_HR(drawToStaging(device,target,staging,clear));
            expectPixel(staging,32,32,diffuse,"pure ffp draw still draws");
            float kept[7][4]={};
            CHECK_HR(device->GetVertexShaderConstantF(0,&kept[0][0],7));
            bool vertexKept=true;
            for(unsigned r=0;r<7;++r)for(unsigned c=0;c<4;++c)if(kept[r][c]!=marker[r][c])vertexKept=false;
            CHECK(vertexKept);
            static const float zero[4]={0,0,0,0},sentinel[4]={0.5f,0.25f,0.125f,2.0f};
            CHECK_HR(device->SetPixelShaderConstantF(0,zero,1));
            CHECK_HR(device->SetPixelShaderConstantF(1,sentinel,1));
            stageZero(D3DTOP_SELECTARG1,D3DTA_DIFFUSE|D3DTA_COMPLEMENT,D3DTA_CURRENT);
            CHECK_HR(drawToStaging(device,target,staging,clear));
            expectPixel(staging,32,32,0xffcf8f2fu,"complement is 1 - x with a zeroed guest c0");
            float pixelKept[2][4]={};
            CHECK_HR(device->GetPixelShaderConstantF(0,&pixelKept[0][0],2));
            CHECK(pixelKept[0][0]==0.0f&&pixelKept[0][1]==0.0f&&pixelKept[0][2]==0.0f&&pixelKept[0][3]==0.0f);
            CHECK(pixelKept[1][0]==sentinel[0]&&pixelKept[1][1]==sentinel[1]
                  &&pixelKept[1][2]==sentinel[2]&&pixelKept[1][3]==sentinel[3]);
        }
        CHECK_HR(device->SetVertexShader(nullptr));
        CHECK_HR(device->SetPixelShader(nullptr));
        CHECK_HR(device->SetStreamSource(0,nullptr,0,0));
        if(backBuffer)CHECK_HR(device->SetRenderTarget(0,backBuffer));
        if(solid)solid->Release();
        if(textureDecl)textureDecl->Release();
        if(colourDecl)colourDecl->Release();
        if(psT1)psT1->Release();
        if(secondCoordinateDecl)secondCoordinateDecl->Release();
        if(secondCoordinate)secondCoordinate->Release();
        if(psT0)psT0->Release();
        if(psC0)psC0->Release();
        if(vsTexture)vsTexture->Release();
        if(vsColour)vsColour->Release();
        if(clippedTexture)clippedTexture->Release();
        if(clipped)clipped->Release();
        if(screen)screen->Release();
        if(staging)staging->Release();
        if(target)target->Release();
    }

    // Release everything the guest holds before the device: Wine never finishes
    // process exit while a D3D object outlives its device.
    if(backBuffer)backBuffer->Release();
    if(chain)chain->Release();
    device->Release();
    ex->Release();
    if(window)DestroyWindow(window);
    FreeLibrary(module);
    outNum("RESULT checks=",checks);outNum("RESULT failures=",failures);
    return failures?1:0;
}
