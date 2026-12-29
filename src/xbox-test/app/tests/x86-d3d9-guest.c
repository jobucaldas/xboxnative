// SPDX-License-Identifier: GPL-3.0-or-later
// i686 D3D9 fixture: clear, draw, present, and read back a pixel in Play's PE32 core.
#define COBJMACROS
#include <windows.h>
#include <d3d9.h>

typedef struct D3DXImageInfoX {
    UINT Width, Height, Depth, MipLevels;
    D3DFORMAT Format;
    D3DRESOURCETYPE ResourceType;
    UINT ImageFileFormat;
} D3DXImageInfoX;
typedef HRESULT (WINAPI *D3DXCreateTextureFn)(IDirect3DDevice9*,UINT,UINT,UINT,DWORD,D3DFORMAT,D3DPOOL,IDirect3DTexture9**);
typedef HRESULT (WINAPI *D3DXCreateTextureFromMemoryFn)(IDirect3DDevice9*,const void*,UINT,UINT,UINT,UINT,DWORD,D3DFORMAT,D3DPOOL,DWORD,DWORD,D3DCOLOR,D3DXImageInfoX*,PALETTEENTRY*,IDirect3DTexture9**);
typedef HRESULT (WINAPI *D3DXGetImageInfoFn)(const void*,UINT,D3DXImageInfoX*);
typedef HRESULT (WINAPI *D3DXLoadSurfaceFn)(IDirect3DSurface9*,const PALETTEENTRY*,const RECT*,IDirect3DSurface9*,const PALETTEENTRY*,const RECT*,DWORD,D3DCOLOR);

static const BYTE dds_1x1[] = {
    68,68,83,32,124,0,0,0,7,16,8,0,1,0,0,0,
    1,0,0,0,4,0,0,0,0,0,0,0,0,0,0,0,
    0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
    0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
    0,0,0,0,0,0,0,0,0,0,0,0,32,0,0,0,
    65,0,0,0,0,0,0,0,32,0,0,0,0,0,255,0,
    0,255,0,0,255,0,0,0,0,0,0,255,0,16,0,0,
    0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
    51,34,17,255,
};

static int has_flag(const char *cmd, const char *flag) {
    if (!cmd) return 0;
    for (const char *p = cmd; *p; ++p) {
        const char *a = p, *b = flag;
        while (*a && *b && *a == *b) { ++a; ++b; }
        if (!*b) return 1;
    }
    return 0;
}

static const GUID kIID_IDirect3DCubeTexture9 = {0xfff32f81,0xd953,0x473a,{0x92,0x23,0x93,0xd6,0x52,0xab,0xa9,0x3f}};

static const DWORD kPassVs[] = {
    0xFFFE0200u, 0x0200001Fu, 0x80000000u, 0x900F0000u,
    0x02000001u, 0xC00F0000u, 0x90E40000u, 0x0000FFFFu
};
static const DWORD kConstantPs0[] = {
    0xFFFF0200u, 0x02000001u, 0x800F0800u, 0xA0E40000u, 0x0000FFFFu
};

static HRESULT drain_query(IDirect3DQuery9 *q, void *data, DWORD size) {
    HRESULT hr = S_FALSE;
    for (unsigned i = 0; i < 3000 && hr == S_FALSE; ++i) {
        hr = IDirect3DQuery9_GetData(q, data, size, D3DGETDATA_FLUSH);
        if (hr == S_FALSE) Sleep(1);
    }
    return hr;
}

void WINAPI entry(void) {
    const int no_d3dx9 = has_flag(GetCommandLineA(), "--no-d3dx9");
    IDirect3D9 *d3d=Direct3DCreate9(D3D_SDK_VERSION);
    if(!d3d)ExitProcess(11);
    if(sizeof(D3DADAPTER_IDENTIFIER9)!=1100)ExitProcess(111);
    struct { D3DADAPTER_IDENTIFIER9 id; DWORD guard; } adapter_box;
    volatile BYTE *adapter_bytes=(volatile BYTE*)&adapter_box.id;
    for(UINT i=0;i<sizeof(adapter_box.id);++i)adapter_bytes[i]=0xAA;
    adapter_box.guard=0xDEADBEEFu;
    if(IDirect3D9_GetAdapterIdentifier(d3d,0,0,&adapter_box.id)!=D3D_OK||adapter_box.guard!=0xDEADBEEFu)ExitProcess(111);
    if(IDirect3D9_GetAdapterIdentifier(d3d,0,0,NULL)!=D3DERR_INVALIDCALL)ExitProcess(112);
    if(!IDirect3D9_GetAdapterMonitor(d3d,0))ExitProcess(113);
    if(IDirect3D9_GetAdapterMonitor(d3d,99)!=NULL)ExitProcess(114);
    D3DPRESENT_PARAMETERS pp={0};
    pp.BackBufferWidth=64;pp.BackBufferHeight=64;pp.BackBufferFormat=D3DFMT_A8R8G8B8;
    pp.BackBufferCount=1;pp.SwapEffect=D3DSWAPEFFECT_DISCARD;pp.Windowed=TRUE;pp.hDeviceWindow=(HWND)1;
    pp.PresentationInterval=D3DPRESENT_INTERVAL_IMMEDIATE;
    IDirect3DDevice9 *device=0;
    HRESULT device_hr=IDirect3D9_CreateDevice(d3d,0,D3DDEVTYPE_HAL,(HWND)1,D3DCREATE_HARDWARE_VERTEXPROCESSING,&pp,&device);
    if(FAILED(device_hr)||!device)ExitProcess((UINT)device_hr);
    struct { D3DDEVICE_CREATION_PARAMETERS params; DWORD guard; } creation={0};
    creation.guard=0x12345678;
    if(FAILED(IDirect3DDevice9_GetCreationParameters(device,&creation.params))||creation.guard!=0x12345678||
       creation.params.hFocusWindow!=(HWND)1||creation.params.DeviceType!=D3DDEVTYPE_HAL||
       creation.params.BehaviorFlags!=D3DCREATE_HARDWARE_VERTEXPROCESSING)ExitProcess(59);
    IDirect3DTexture9 *device_resource=0;
    if(FAILED(IDirect3DDevice9_CreateTexture(device,2,2,1,0,D3DFMT_A8R8G8B8,D3DPOOL_MANAGED,&device_resource,0))||!device_resource)ExitProcess(62);
    /* D3DX-style: GetDevice while the original device is still held, then let it go. */
    IDirect3DDevice9 *peek=0;
    if(FAILED(IDirect3DTexture9_GetDevice(device_resource,&peek))||!peek)ExitProcess(63);
    IDirect3DDevice9_Release(peek);
    IDirect3DDevice9_Release(device);
    device=0;
    if(FAILED(IDirect3DTexture9_GetDevice(device_resource,&device))||!device)ExitProcess(60);
    creation.guard=0x12345678;
    if(FAILED(IDirect3DDevice9_GetCreationParameters(device,&creation.params))||creation.guard!=0x12345678||
       creation.params.hFocusWindow!=(HWND)1||creation.params.DeviceType!=D3DDEVTYPE_HAL||
       creation.params.BehaviorFlags!=D3DCREATE_HARDWARE_VERTEXPROCESSING)ExitProcess(61);
    IDirect3DTexture9_Release(device_resource);
    HMODULE d3dx=0;
    if(!no_d3dx9) {
        d3dx=LoadLibraryA("d3dx9_43.dll");
        if(!d3dx)ExitProcess(41);
        union { FARPROC raw; D3DXCreateTextureFn fn; } create_texture_p={GetProcAddress(d3dx,"D3DXCreateTexture")};
        union { FARPROC raw; D3DXCreateTextureFromMemoryFn fn; } create_texture_memory_p={GetProcAddress(d3dx,"D3DXCreateTextureFromFileInMemoryEx")};
        union { FARPROC raw; D3DXGetImageInfoFn fn; } get_image_info_p={GetProcAddress(d3dx,"D3DXGetImageInfoFromFileInMemory")};
        union { FARPROC raw; D3DXLoadSurfaceFn fn; } load_surface_p={GetProcAddress(d3dx,"D3DXLoadSurfaceFromSurface")};
        D3DXCreateTextureFn create_texture=create_texture_p.fn;
        D3DXCreateTextureFromMemoryFn create_texture_memory=create_texture_memory_p.fn;
        D3DXGetImageInfoFn get_image_info=get_image_info_p.fn;
        D3DXLoadSurfaceFn load_surface=load_surface_p.fn;
        if(!create_texture||!create_texture_memory||!get_image_info||!load_surface)ExitProcess(42);
        IDirect3DTexture9 *created=0;
        if(FAILED(create_texture(device,2,2,1,0,D3DFMT_A8R8G8B8,D3DPOOL_MANAGED,&created))||!created)ExitProcess(43);
        IDirect3DSurface9 *created_surface=0;
        if(FAILED(IDirect3DTexture9_GetSurfaceLevel(created,0,&created_surface))||!created_surface)ExitProcess(44);
        D3DXImageInfoX image_info={0};
        if(FAILED(get_image_info(dds_1x1,sizeof(dds_1x1),&image_info))||image_info.Width!=1||image_info.Height!=1)ExitProcess(45);
        IDirect3DTexture9 *loaded=0;
        HRESULT loaded_hr=create_texture_memory(device,dds_1x1,sizeof(dds_1x1),0xffffffffu,0xffffffffu,0xffffffffu,0,D3DFMT_UNKNOWN,D3DPOOL_MANAGED,1,1,0,&image_info,0,&loaded); if(FAILED(loaded_hr)||!loaded)ExitProcess(FAILED(loaded_hr)?(UINT)loaded_hr:46);
        IDirect3DSurface9 *loaded_surface=0;
        if(FAILED(IDirect3DTexture9_GetSurfaceLevel(loaded,0,&loaded_surface))||!loaded_surface)ExitProcess(47);
        if(FAILED(load_surface(created_surface,0,0,loaded_surface,0,0,1,0)))ExitProcess(48);
        D3DLOCKED_RECT d3dx_locked={0};
        if(FAILED(IDirect3DSurface9_LockRect(created_surface,&d3dx_locked,0,D3DLOCK_READONLY))||!d3dx_locked.pBits)ExitProcess(49);
        DWORD d3dx_pixel=*(const DWORD*)d3dx_locked.pBits;
        IDirect3DSurface9_UnlockRect(created_surface);
        if((d3dx_pixel&0x00ffffffu)!=0x00112233u)ExitProcess(50);
        volatile HRESULT unsupported_hr=IDirect3DSurface9_GetDC(created_surface,0);
        if(unsupported_hr==S_OK)ExitProcess(51);
        IDirect3DSurface9_Release(loaded_surface);IDirect3DTexture9_Release(loaded);
        IDirect3DSurface9_Release(created_surface);IDirect3DTexture9_Release(created);
    }
    (void)IDirect3DDevice9_TestCooperativeLevel(device);
    if(FAILED(IDirect3DDevice9_Clear(device,0,0,D3DCLEAR_TARGET,0xFF123456,1.0f,0)))ExitProcess(13);
    IDirect3DTexture9 *texture=0;
    if(FAILED(IDirect3DDevice9_CreateTexture(device,2,2,1,0,D3DFMT_A8R8G8B8,D3DPOOL_MANAGED,&texture,0))||!texture)ExitProcess(24);
    D3DLOCKED_RECT texel={0};
    if(FAILED(IDirect3DTexture9_LockRect(texture,0,&texel,0,0))||!texel.pBits)ExitProcess(25);
    for(UINT y=0;y<2;++y)for(UINT x=0;x<2;++x)*(DWORD*)((BYTE*)texel.pBits+y*texel.Pitch+x*4)=0x80FF0000;
    if(FAILED(IDirect3DTexture9_UnlockRect(texture,0)))ExitProcess(26);
    if(FAILED(IDirect3DTexture9_LockRect(texture,0,&texel,0,D3DLOCK_READONLY))||!texel.pBits)ExitProcess(37);
    DWORD uploaded=*(const DWORD*)texel.pBits;
    if(FAILED(IDirect3DTexture9_UnlockRect(texture,0)))ExitProcess(38);
    if(uploaded!=0x80FF0000)ExitProcess(39);
    if(FAILED(IDirect3DDevice9_SetTexture(device,0,(IDirect3DBaseTexture9*)texture)))ExitProcess(27);
    if(FAILED(IDirect3DDevice9_SetSamplerState(device,0,D3DSAMP_MINFILTER,D3DTEXF_POINT))||
       FAILED(IDirect3DDevice9_SetSamplerState(device,0,D3DSAMP_MAGFILTER,D3DTEXF_POINT)))ExitProcess(28);
    if(FAILED(IDirect3DDevice9_SetRenderState(device,D3DRS_ZENABLE,FALSE))||
       FAILED(IDirect3DDevice9_SetRenderState(device,D3DRS_LIGHTING,FALSE))||
       FAILED(IDirect3DDevice9_SetRenderState(device,D3DRS_ALPHABLENDENABLE,TRUE))||
       FAILED(IDirect3DDevice9_SetRenderState(device,D3DRS_SRCBLEND,D3DBLEND_SRCALPHA))||
       FAILED(IDirect3DDevice9_SetRenderState(device,D3DRS_DESTBLEND,D3DBLEND_INVSRCALPHA)))ExitProcess(29);
    struct Vertex { float x,y,z,rhw; DWORD color; float u,v; } vertices[4]={
        {8,8,0.5f,1.0f,0xFFFFFFFF,0,0},{56,8,0.5f,1.0f,0xFFFFFFFF,1,0},
        {56,56,0.5f,1.0f,0xFFFFFFFF,1,1},{8,56,0.5f,1.0f,0xFFFFFFFF,0,1}};
    WORD indices[6]={0,1,2,0,2,3};
    IDirect3DIndexBuffer9 *index_buffer=0;
    if(FAILED(IDirect3DDevice9_CreateIndexBuffer(device,sizeof(indices),0,D3DFMT_INDEX16,D3DPOOL_MANAGED,&index_buffer,0))||!index_buffer)ExitProcess(30);
    void *index_data=0;
    if(FAILED(IDirect3DIndexBuffer9_Lock(index_buffer,0,sizeof(indices),&index_data,0))||!index_data)ExitProcess(31);
    for(UINT i=0;i<6;++i)((WORD*)index_data)[i]=indices[i];
    if(FAILED(IDirect3DIndexBuffer9_Unlock(index_buffer)))ExitProcess(32);
    IDirect3DVertexBuffer9 *vertex_buffer=0;
    if(FAILED(IDirect3DDevice9_CreateVertexBuffer(device,sizeof(vertices),0,0,D3DPOOL_MANAGED,&vertex_buffer,0))||!vertex_buffer)ExitProcess(34);
    void *vertex_data=0;
    if(FAILED(IDirect3DVertexBuffer9_Lock(vertex_buffer,0,sizeof(vertices),&vertex_data,0))||!vertex_data)ExitProcess(35);
    for(UINT i=0;i<sizeof(vertices);++i)((BYTE*)vertex_data)[i]=((const BYTE*)vertices)[i];
    if(FAILED(IDirect3DVertexBuffer9_Unlock(vertex_buffer)))ExitProcess(36);
    D3DVIEWPORT9 viewport={0,0,64,64,0.0f,1.0f};
    if(FAILED(IDirect3DDevice9_SetIndices(device,index_buffer))||
       FAILED(IDirect3DDevice9_SetStreamSource(device,0,vertex_buffer,0,sizeof(vertices[0])))||
       FAILED(IDirect3DDevice9_SetFVF(device,D3DFVF_XYZRHW|D3DFVF_DIFFUSE|D3DFVF_TEX1))||
       FAILED(IDirect3DDevice9_SetViewport(device,&viewport))||
       FAILED(IDirect3DDevice9_SetNPatchMode(device,0.0f)))ExitProcess(33);
    if(FAILED(IDirect3DDevice9_BeginScene(device)))ExitProcess(15);
    HRESULT draw_hr=IDirect3DDevice9_DrawIndexedPrimitive(device,D3DPT_TRIANGLELIST,0,0,4,0,2);
    if(FAILED(draw_hr))ExitProcess((UINT)draw_hr);
    if(FAILED(IDirect3DDevice9_EndScene(device)))ExitProcess(17);
    // The shim uses a DISCARD swap effect, so read back before Present invalidates the target.
    IDirect3DSurface9 *back=0,*readback=0;
    if(FAILED(IDirect3DDevice9_GetBackBuffer(device,0,0,D3DBACKBUFFER_TYPE_MONO,&back))||!back)ExitProcess(19);
    if(FAILED(IDirect3DDevice9_CreateOffscreenPlainSurface(device,64,64,D3DFMT_A8R8G8B8,D3DPOOL_SYSTEMMEM,&readback,0))||!readback)ExitProcess(20);
    HRESULT readback_hr=IDirect3DDevice9_GetRenderTargetData(device,back,readback);
    if(FAILED(readback_hr))ExitProcess((UINT)readback_hr);
    D3DLOCKED_RECT locked={0};
    if(FAILED(IDirect3DSurface9_LockRect(readback,&locked,0,D3DLOCK_READONLY))||!locked.pBits)ExitProcess(22);
    DWORD textured=*(const DWORD*)((const BYTE*)locked.pBits+20*locked.Pitch+40*4);
    DWORD clear=*(const DWORD*)((const BYTE*)locked.pBits+2*locked.Pitch+2*4);
    IDirect3DSurface9_UnlockRect(readback);
    if(clear!=0xFF123456)ExitProcess(40);
    if((textured&0x00FFFFFF)!=0x00891A2B)ExitProcess(23);
    volatile HRESULT core_gap_hr=IDirect3DSurface9_GetDC(readback,0);
    if(core_gap_hr==S_OK)ExitProcess(51);

    /* SwapChain & device query checks */
    if(IDirect3DDevice9_GetNumberOfSwapChains(device)!=1)ExitProcess(70);
    IDirect3DSwapChain9 *swapchain=0;
    if(FAILED(IDirect3DDevice9_GetSwapChain(device,0,&swapchain))||!swapchain)ExitProcess(71);
    D3DDISPLAYMODE sc_mode={0};
    if(FAILED(IDirect3DSwapChain9_GetDisplayMode(swapchain,&sc_mode))||sc_mode.Width!=64||sc_mode.Height!=64||sc_mode.Format!=D3DFMT_A8R8G8B8)ExitProcess(71);
    IDirect3DDevice9 *sc_dev=0;
    if(FAILED(IDirect3DSwapChain9_GetDevice(swapchain,&sc_dev))||!sc_dev)ExitProcess(72);
    if(FAILED(IDirect3DDevice9_GetCreationParameters(sc_dev,&creation.params))||creation.params.hFocusWindow!=(HWND)1)ExitProcess(72);
    IDirect3DDevice9_Release(sc_dev);
    IDirect3DSwapChain9_Release(swapchain);

    D3DVIEWPORT9 got_vp={0};
    if(FAILED(IDirect3DDevice9_GetViewport(device,&got_vp))||got_vp.X!=0||got_vp.Y!=0||got_vp.Width!=64||got_vp.Height!=64)ExitProcess(73);
    DWORD got_rs=0;
    if(FAILED(IDirect3DDevice9_GetRenderState(device,D3DRS_ALPHABLENDENABLE,&got_rs))||got_rs!=TRUE)ExitProcess(74);
    if(FAILED(IDirect3DDevice9_GetRenderState(device,D3DRS_SRCBLEND,&got_rs))||got_rs!=D3DBLEND_SRCALPHA)ExitProcess(74);
    DWORD got_fvf=0;
    if(FAILED(IDirect3DDevice9_GetFVF(device,&got_fvf))||got_fvf!=(D3DFVF_XYZRHW|D3DFVF_DIFFUSE|D3DFVF_TEX1))ExitProcess(75);

    /* VertexBuffer / IndexBuffer resource & GetDesc checks */
    D3DVERTEXBUFFER_DESC vb_desc={0};
    if(FAILED(IDirect3DVertexBuffer9_GetDesc(vertex_buffer,&vb_desc))||vb_desc.Size!=sizeof(vertices)||vb_desc.Type!=D3DRTYPE_VERTEXBUFFER)ExitProcess(76);
    if(IDirect3DVertexBuffer9_GetType(vertex_buffer)!=D3DRTYPE_VERTEXBUFFER)ExitProcess(77);
    IDirect3DDevice9 *vb_dev=0;
    if(FAILED(IDirect3DVertexBuffer9_GetDevice(vertex_buffer,&vb_dev))||!vb_dev)ExitProcess(78);
    IDirect3DDevice9_Release(vb_dev);

    D3DINDEXBUFFER_DESC ib_desc={0};
    if(IDirect3DIndexBuffer9_GetType(index_buffer)!=D3DRTYPE_INDEXBUFFER||
       FAILED(IDirect3DIndexBuffer9_GetDesc(index_buffer,&ib_desc))||ib_desc.Size!=sizeof(indices))ExitProcess(79);
    IDirect3DDevice9 *ib_dev=0;
    if(FAILED(IDirect3DIndexBuffer9_GetDevice(index_buffer,&ib_dev))||!ib_dev)ExitProcess(79);
    IDirect3DDevice9_Release(ib_dev);

    /* GetStreamSource, Set/GetStreamSourceFreq, GetIndices */
    IDirect3DVertexBuffer9 *got_vb=0;
    UINT got_off=99,got_stride=99;
    if(FAILED(IDirect3DDevice9_GetStreamSource(device,0,&got_vb,&got_off,&got_stride))||!got_vb||got_off!=0||got_stride!=sizeof(vertices[0]))ExitProcess(80);
    IDirect3DVertexBuffer9_Release(got_vb);
    got_off=99;
    if(FAILED(IDirect3DDevice9_GetStreamSource(device,0,0,&got_off,0))||got_off!=0)ExitProcess(80);
    UINT divider=0;
    if(FAILED(IDirect3DDevice9_SetStreamSourceFreq(device,0,D3DSTREAMSOURCE_INDEXEDDATA|1))||
       FAILED(IDirect3DDevice9_GetStreamSourceFreq(device,0,&divider))||
       FAILED(IDirect3DDevice9_SetStreamSourceFreq(device,0,1)))ExitProcess(81);
    IDirect3DIndexBuffer9 *got_ib=0;
    if(FAILED(IDirect3DDevice9_GetIndices(device,&got_ib))||!got_ib)ExitProcess(82);
    if(IDirect3DIndexBuffer9_GetType(got_ib)!=D3DRTYPE_INDEXBUFFER)ExitProcess(82);
    IDirect3DIndexBuffer9_Release(got_ib);

    /* StateBlock::GetDevice */
    IDirect3DStateBlock9 *sb=0;
    if(FAILED(IDirect3DDevice9_CreateStateBlock(device,D3DSBT_ALL,&sb))||!sb)ExitProcess(83);
    IDirect3DDevice9 *sb_dev=0;
    if(FAILED(IDirect3DStateBlock9_GetDevice(sb,&sb_dev))||!sb_dev)ExitProcess(83);
    if(FAILED(IDirect3DDevice9_GetCreationParameters(sb_dev,&creation.params))||creation.params.hFocusWindow!=(HWND)1)ExitProcess(83);
    IDirect3DDevice9_Release(sb_dev);
    IDirect3DStateBlock9_Release(sb);

    /* VertexDeclaration + GetVertexDeclaration + GetDeclaration + GetDevice */
    const D3DVERTEXELEMENT9 decl_elems[3]={
        {0,0,D3DDECLTYPE_FLOAT3,D3DDECLMETHOD_DEFAULT,D3DDECLUSAGE_POSITION,0},
        {0,12,D3DDECLTYPE_D3DCOLOR,D3DDECLMETHOD_DEFAULT,D3DDECLUSAGE_COLOR,0},
        {0xFF,0,D3DDECLTYPE_UNUSED,0,0,0}
    };
    IDirect3DVertexDeclaration9 *decl=0,*got_decl=0;
    if(FAILED(IDirect3DDevice9_CreateVertexDeclaration(device,decl_elems,&decl))||!decl)ExitProcess(84);
    if(FAILED(IDirect3DDevice9_SetVertexDeclaration(device,decl))||
       FAILED(IDirect3DDevice9_GetVertexDeclaration(device,&got_decl))||!got_decl)ExitProcess(84);
    IDirect3DDevice9 *decl_dev=0;
    if(FAILED(IDirect3DVertexDeclaration9_GetDevice(got_decl,&decl_dev))||!decl_dev)ExitProcess(84);
    IDirect3DDevice9_Release(decl_dev);
    UINT decl_count=0;
    if(FAILED(IDirect3DVertexDeclaration9_GetDeclaration(got_decl,0,&decl_count))||decl_count!=3)ExitProcess(85);
    D3DVERTEXELEMENT9 out_elems[4]={0};
    UINT out_count=1;
    if(FAILED(IDirect3DVertexDeclaration9_GetDeclaration(got_decl,out_elems,&out_count))||out_count!=3||
       out_elems[0].Type!=D3DDECLTYPE_FLOAT3||out_elems[1].Usage!=D3DDECLUSAGE_COLOR||out_elems[2].Stream!=0xFF)ExitProcess(86);
    IDirect3DDevice9_SetVertexDeclaration(device,0);
    IDirect3DVertexDeclaration9_Release(got_decl);
    IDirect3DVertexDeclaration9_Release(decl);

    /* VertexShader + GetVertexShader + GetFunction + constants */
    IDirect3DVertexShader9 *vs=0,*got_vs=0;
    if(FAILED(IDirect3DDevice9_CreateVertexShader(device,kPassVs,&vs))||!vs)ExitProcess(87);
    if(FAILED(IDirect3DDevice9_SetVertexShader(device,vs))||
       FAILED(IDirect3DDevice9_GetVertexShader(device,&got_vs))||!got_vs)ExitProcess(87);
    IDirect3DDevice9 *vs_dev=0;
    if(FAILED(IDirect3DVertexShader9_GetDevice(got_vs,&vs_dev))||!vs_dev)ExitProcess(87);
    IDirect3DDevice9_Release(vs_dev);
    UINT vs_size=0;
    if(FAILED(IDirect3DVertexShader9_GetFunction(got_vs,0,&vs_size))||vs_size!=sizeof(kPassVs))ExitProcess(88);
    DWORD out_vs[16]={0};
    UINT tiny_size=4;
    if(SUCCEEDED(IDirect3DVertexShader9_GetFunction(got_vs,out_vs,&tiny_size)))ExitProcess(89);
    if(FAILED(IDirect3DVertexShader9_GetFunction(got_vs,out_vs,&vs_size)))ExitProcess(89);
    for(UINT i=0;i<sizeof(kPassVs)/4;++i)if(out_vs[i]!=kPassVs[i])ExitProcess(89);
    const float vcf_in[4]={1.25f,-2.5f,3.0f,4.5f};
    float vcf_out[4]={0};
    if(FAILED(IDirect3DDevice9_SetVertexShaderConstantF(device,2,vcf_in,1))||
       FAILED(IDirect3DDevice9_GetVertexShaderConstantF(device,2,vcf_out,1)))ExitProcess(90);
    for(UINT i=0;i<4;++i)if(vcf_out[i]!=vcf_in[i])ExitProcess(90);
    int vci_buf[4]={1,2,3,4};
    BOOL vcb_buf[1]={TRUE};
    HRESULT vci_hr=IDirect3DDevice9_GetVertexShaderConstantI(device,0,vci_buf,1);
    HRESULT vcb_hr=IDirect3DDevice9_GetVertexShaderConstantB(device,0,vcb_buf,1);
    if(vci_hr==(HRESULT)0x80004001u||vcb_hr==(HRESULT)0x80004001u)ExitProcess(91);
    IDirect3DDevice9_SetVertexShader(device,0);
    IDirect3DVertexShader9_Release(got_vs);
    IDirect3DVertexShader9_Release(vs);

    /* PixelShader + GetPixelShader + GetFunction + constants */
    IDirect3DPixelShader9 *ps=0,*got_ps=0;
    if(FAILED(IDirect3DDevice9_CreatePixelShader(device,kConstantPs0,&ps))||!ps)ExitProcess(92);
    if(FAILED(IDirect3DDevice9_SetPixelShader(device,ps))||
       FAILED(IDirect3DDevice9_GetPixelShader(device,&got_ps))||!got_ps)ExitProcess(92);
    IDirect3DDevice9 *ps_dev=0;
    if(FAILED(IDirect3DPixelShader9_GetDevice(got_ps,&ps_dev))||!ps_dev)ExitProcess(92);
    IDirect3DDevice9_Release(ps_dev);
    UINT ps_size=0;
    if(FAILED(IDirect3DPixelShader9_GetFunction(got_ps,0,&ps_size))||ps_size!=sizeof(kConstantPs0))ExitProcess(93);
    DWORD out_ps[16]={0};
    if(FAILED(IDirect3DPixelShader9_GetFunction(got_ps,out_ps,&ps_size)))ExitProcess(93);
    for(UINT i=0;i<sizeof(kConstantPs0)/4;++i)if(out_ps[i]!=kConstantPs0[i])ExitProcess(93);
    const float pcf_in[4]={0.25f,0.5f,0.75f,1.0f};
    float pcf_out[4]={0};
    if(FAILED(IDirect3DDevice9_SetPixelShaderConstantF(device,1,pcf_in,1))||
       FAILED(IDirect3DDevice9_GetPixelShaderConstantF(device,1,pcf_out,1)))ExitProcess(94);
    for(UINT i=0;i<4;++i)if(pcf_out[i]!=pcf_in[i])ExitProcess(94);
    int pci_buf[4]={0};
    BOOL pcb_buf[1]={0};
    HRESULT pci_hr=IDirect3DDevice9_GetPixelShaderConstantI(device,0,pci_buf,1);
    HRESULT pcb_hr=IDirect3DDevice9_GetPixelShaderConstantB(device,0,pcb_buf,1);
    if(pci_hr==(HRESULT)0x80004001u||pcb_hr==(HRESULT)0x80004001u)ExitProcess(95);
    IDirect3DDevice9_SetPixelShader(device,0);
    IDirect3DPixelShader9_Release(got_ps);
    IDirect3DPixelShader9_Release(ps);

    /* DepthStencil, ClipPlane, SoftwareVertexProcessing, ValidateDevice */
    IDirect3DSurface9 *missing_ds=(IDirect3DSurface9*)1;
    if(SUCCEEDED(IDirect3DDevice9_GetDepthStencilSurface(device,&missing_ds))||missing_ds!=0)ExitProcess(96);
    IDirect3DSurface9 *ds=0,*got_ds=0;
    if(FAILED(IDirect3DDevice9_CreateDepthStencilSurface(device,64,64,D3DFMT_D24S8,D3DMULTISAMPLE_NONE,0,TRUE,&ds,0))||!ds)ExitProcess(97);
    if(FAILED(IDirect3DDevice9_SetDepthStencilSurface(device,ds))||
       FAILED(IDirect3DDevice9_GetDepthStencilSurface(device,&got_ds))||!got_ds)ExitProcess(97);
    D3DSURFACE_DESC ds_desc={0};
    if(FAILED(IDirect3DSurface9_GetDesc(got_ds,&ds_desc))||ds_desc.Format!=D3DFMT_D24S8)ExitProcess(97);
    IDirect3DDevice9_SetDepthStencilSurface(device,0);
    IDirect3DSurface9_Release(got_ds);
    IDirect3DSurface9_Release(ds);
    const float clip_in[4]={1.0f,0.0f,0.0f,0.5f};
    float clip_out[4]={9.0f,9.0f,9.0f,9.0f};
    if(FAILED(IDirect3DDevice9_SetClipPlane(device,0,clip_in))||
       FAILED(IDirect3DDevice9_GetClipPlane(device,0,clip_out)))ExitProcess(98);
    DWORD passes=0;
    if(FAILED(IDirect3DDevice9_SetSoftwareVertexProcessing(device,FALSE))||
       IDirect3DDevice9_GetSoftwareVertexProcessing(device)!=FALSE||
       FAILED(IDirect3DDevice9_ValidateDevice(device,&passes))||passes==0)ExitProcess(99);

    /* CubeTexture + CubeMapSurface + GetContainer + GetTexture */
    IDirect3DCubeTexture9 *cube=0;
    if(FAILED(IDirect3DDevice9_CreateCubeTexture(device,4,2,0,D3DFMT_A8R8G8B8,D3DPOOL_MANAGED,&cube,0))||!cube)ExitProcess(100);
    if(IDirect3DCubeTexture9_GetType(cube)!=D3DRTYPE_CUBETEXTURE||
       IDirect3DCubeTexture9_GetLevelCount(cube)!=2)ExitProcess(100);
    IDirect3DCubeTexture9_SetLOD(cube,1);
    if(IDirect3DCubeTexture9_GetLOD(cube)!=1)ExitProcess(100);
    if(FAILED(IDirect3DCubeTexture9_SetAutoGenFilterType(cube,D3DTEXF_POINT))||
       IDirect3DCubeTexture9_GetAutoGenFilterType(cube)!=D3DTEXF_POINT)ExitProcess(100);
    IDirect3DCubeTexture9_GenerateMipSubLevels(cube);
    IDirect3DDevice9 *cube_dev=0;
    if(FAILED(IDirect3DCubeTexture9_GetDevice(cube,&cube_dev))||!cube_dev)ExitProcess(100);
    IDirect3DDevice9_Release(cube_dev);
    if(FAILED(IDirect3DCubeTexture9_AddDirtyRect(cube,D3DCUBEMAP_FACE_POSITIVE_X,0)))ExitProcess(100);
    D3DSURFACE_DESC cdesc={0};
    if(FAILED(IDirect3DCubeTexture9_GetLevelDesc(cube,1,&cdesc))||cdesc.Width!=2||cdesc.Height!=2||cdesc.Format!=D3DFMT_A8R8G8B8)ExitProcess(101);
    for(UINT face=0;face<6;++face) {
        D3DLOCKED_RECT cl={0};
        if(FAILED(IDirect3DCubeTexture9_LockRect(cube,(D3DCUBEMAP_FACES)face,0,&cl,0,0))||!cl.pBits)ExitProcess(102);
        for(UINT y=0;y<4;++y)for(UINT x=0;x<4;++x)*(DWORD*)((BYTE*)cl.pBits+y*cl.Pitch+x*4)=0xFF000000u|(face*0x20u);
        if(FAILED(IDirect3DCubeTexture9_UnlockRect(cube,(D3DCUBEMAP_FACES)face,0)))ExitProcess(102);
    }
    RECT sub={1,1,3,3};
    D3DLOCKED_RECT sl={0};
    if(FAILED(IDirect3DCubeTexture9_LockRect(cube,D3DCUBEMAP_FACE_POSITIVE_Y,0,&sl,&sub,0))||!sl.pBits)ExitProcess(103);
    *(DWORD*)sl.pBits=0xFFAABBCCu;
    if(FAILED(IDirect3DCubeTexture9_UnlockRect(cube,D3DCUBEMAP_FACE_POSITIVE_Y,0)))ExitProcess(103);
    if(FAILED(IDirect3DCubeTexture9_LockRect(cube,D3DCUBEMAP_FACE_POSITIVE_Y,0,&sl,0,D3DLOCK_READONLY))||!sl.pBits)ExitProcess(103);
    DWORD sub_read=*(const DWORD*)((const BYTE*)sl.pBits+1*sl.Pitch+1*4);
    *(DWORD*)((BYTE*)sl.pBits+1*sl.Pitch+1*4)=0xDEADBEEFu; /* D3DLOCK_READONLY must NOT write back */
    if(FAILED(IDirect3DCubeTexture9_UnlockRect(cube,D3DCUBEMAP_FACE_POSITIVE_Y,0)))ExitProcess(103);
    if(sub_read!=0xFFAABBCCu)ExitProcess(103);
    if(FAILED(IDirect3DCubeTexture9_LockRect(cube,D3DCUBEMAP_FACE_POSITIVE_Y,0,&sl,0,D3DLOCK_READONLY))||!sl.pBits)ExitProcess(103);
    DWORD sub_after=*(const DWORD*)((const BYTE*)sl.pBits+1*sl.Pitch+1*4);
    IDirect3DCubeTexture9_UnlockRect(cube,D3DCUBEMAP_FACE_POSITIVE_Y,0);
    if(sub_after!=0xFFAABBCCu)ExitProcess(103);

    IDirect3DSurface9 *cube_face=0;
    if(FAILED(IDirect3DCubeTexture9_GetCubeMapSurface(cube,D3DCUBEMAP_FACE_NEGATIVE_Y,0,&cube_face))||!cube_face)ExitProcess(104);
    IDirect3DCubeTexture9 *cube_container=0;
    if(FAILED(IDirect3DSurface9_GetContainer(cube_face,&kIID_IDirect3DCubeTexture9,(void**)&cube_container))||!cube_container)ExitProcess(104);
    if(IDirect3DCubeTexture9_GetType(cube_container)!=D3DRTYPE_CUBETEXTURE)ExitProcess(104);
    IDirect3DCubeTexture9_Release(cube_container);
    IDirect3DSurface9_Release(cube_face);

    IDirect3DBaseTexture9 *got_base=0;
    if(FAILED(IDirect3DDevice9_SetTexture(device,0,(IDirect3DBaseTexture9*)cube))||
       FAILED(IDirect3DDevice9_GetTexture(device,0,&got_base))||!got_base)ExitProcess(105);
    if(IDirect3DBaseTexture9_GetType(got_base)!=D3DRTYPE_CUBETEXTURE||
       IDirect3DCubeTexture9_GetLevelCount((IDirect3DCubeTexture9*)got_base)!=2)ExitProcess(105);
    IDirect3DBaseTexture9_Release(got_base);
    IDirect3DDevice9_SetTexture(device,0,0);
    got_base=(IDirect3DBaseTexture9*)1;
    if(FAILED(IDirect3DDevice9_GetTexture(device,0,&got_base))||got_base!=0)ExitProcess(105);
    IDirect3DCubeTexture9_Release(cube);

    IDirect3DCubeTexture9 *dxt_cube=0;
    if(FAILED(IDirect3DDevice9_CreateCubeTexture(device,8,2,0,D3DFMT_DXT1,D3DPOOL_MANAGED,&dxt_cube,0))||!dxt_cube)ExitProcess(106);
    RECT dxt_sub={4,4,8,8};
    D3DLOCKED_RECT dxt_lock={0};
    if(FAILED(IDirect3DCubeTexture9_LockRect(dxt_cube,D3DCUBEMAP_FACE_NEGATIVE_X,0,&dxt_lock,&dxt_sub,0))||!dxt_lock.pBits)ExitProcess(106);
    ((DWORD*)dxt_lock.pBits)[0]=0x12345678u;((DWORD*)dxt_lock.pBits)[1]=0x9ABCDEF0u;
    if(FAILED(IDirect3DCubeTexture9_UnlockRect(dxt_cube,D3DCUBEMAP_FACE_NEGATIVE_X,0)))ExitProcess(106);
    if(FAILED(IDirect3DCubeTexture9_LockRect(dxt_cube,D3DCUBEMAP_FACE_NEGATIVE_X,0,&dxt_lock,&dxt_sub,D3DLOCK_READONLY))||!dxt_lock.pBits)ExitProcess(106);
    if(((const DWORD*)dxt_lock.pBits)[0]!=0x12345678u||((const DWORD*)dxt_lock.pBits)[1]!=0x9ABCDEF0u)ExitProcess(106);
    IDirect3DCubeTexture9_UnlockRect(dxt_cube,D3DCUBEMAP_FACE_NEGATIVE_X,0);
    IDirect3DCubeTexture9_Release(dxt_cube);

    /* Queries: CreateQuery probe + EVENT / OCCLUSION / TIMESTAMP */
    if(FAILED(IDirect3DDevice9_CreateQuery(device,D3DQUERYTYPE_EVENT,0)))ExitProcess(107);
    IDirect3DQuery9 *q_ev=0;
    if(FAILED(IDirect3DDevice9_CreateQuery(device,D3DQUERYTYPE_EVENT,&q_ev))||!q_ev)ExitProcess(108);
    if(IDirect3DQuery9_GetType(q_ev)!=D3DQUERYTYPE_EVENT||IDirect3DQuery9_GetDataSize(q_ev)!=sizeof(BOOL))ExitProcess(108);
    IDirect3DDevice9 *q_dev=0;
    if(FAILED(IDirect3DQuery9_GetDevice(q_ev,&q_dev))||!q_dev)ExitProcess(108);
    if(FAILED(IDirect3DDevice9_GetCreationParameters(q_dev,&creation.params))||creation.params.hFocusWindow!=(HWND)1)ExitProcess(108);
    IDirect3DDevice9_Release(q_dev);
    if(FAILED(IDirect3DQuery9_Issue(q_ev,D3DISSUE_END)))ExitProcess(108);
    HRESULT probe_hr=IDirect3DQuery9_GetData(q_ev,0,0,D3DGETDATA_FLUSH);
    if(probe_hr!=S_OK&&probe_hr!=S_FALSE)ExitProcess(108);
    BOOL ev_val=FALSE;
    if(drain_query(q_ev,&ev_val,sizeof(ev_val))!=S_OK||ev_val!=TRUE)ExitProcess(108);
    IDirect3DQuery9_Release(q_ev);

    IDirect3DQuery9 *q_occ=0;
    if(FAILED(IDirect3DDevice9_CreateQuery(device,D3DQUERYTYPE_OCCLUSION,&q_occ))||!q_occ)ExitProcess(109);
    if(IDirect3DQuery9_GetType(q_occ)!=D3DQUERYTYPE_OCCLUSION||IDirect3DQuery9_GetDataSize(q_occ)!=sizeof(DWORD))ExitProcess(109);
    if(FAILED(IDirect3DQuery9_Issue(q_occ,D3DISSUE_BEGIN))||FAILED(IDirect3DQuery9_Issue(q_occ,D3DISSUE_END)))ExitProcess(109);
    DWORD occ_val=123;
    if(drain_query(q_occ,&occ_val,sizeof(occ_val))!=S_OK)ExitProcess(109);
    IDirect3DQuery9_Release(q_occ);

    IDirect3DQuery9 *q_ts=0;
    if(FAILED(IDirect3DDevice9_CreateQuery(device,D3DQUERYTYPE_TIMESTAMP,&q_ts))||!q_ts)ExitProcess(110);
    if(IDirect3DQuery9_GetType(q_ts)!=D3DQUERYTYPE_TIMESTAMP||IDirect3DQuery9_GetDataSize(q_ts)!=sizeof(UINT64))ExitProcess(110);
    if(FAILED(IDirect3DQuery9_Issue(q_ts,D3DISSUE_END)))ExitProcess(110);
    UINT64 ts_val=0;
    if(drain_query(q_ts,&ts_val,sizeof(ts_val))!=S_OK)ExitProcess(110);
    IDirect3DQuery9_Release(q_ts);

    if(FAILED(IDirect3DDevice9_Present(device,0,0,0,0)))ExitProcess(18);
    IDirect3DSurface9_Release(readback);IDirect3DSurface9_Release(back);
    IDirect3DVertexBuffer9_Release(vertex_buffer);IDirect3DIndexBuffer9_Release(index_buffer);IDirect3DTexture9_Release(texture);
    IDirect3DDevice9_Release(device);IDirect3D9_Release(d3d);
    if(d3dx)FreeLibrary(d3dx);
    ExitProcess(0);
}
