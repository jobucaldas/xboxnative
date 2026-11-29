// SPDX-License-Identifier: GPL-3.0-or-later
// Owned fixture: a guest EXE that draws with D3D10 the way a game's first
// frames do, through Play's D3D10 shim onto the console's D3D11. It statically
// imports d3d10.dll (served from the launcher's runtime directory), creates a
// device, and then exercises the draw surface a D3D10 game uses, each pass
// checked by reading pixels (or vertices) back:
//   1. input layout + vs_4_0/ps_4_0 + Draw, red triangle readback
//   2. DrawIndexed over an index buffer, green triangle readback
//   3. geometry shader: one point expanded to a green triangle (the shape
//      Halo Wars' terrain/minimap layer uses)
//   4. stream-out: a GS with a SO declaration writes vertices a Map reads back
//   5. cubemap texture + GenerateMips, mip readback
//   6. ResolveSubresource from a 4x MSAA target, readback
//   7. D3D10CompileShader (the shim's by-name d3dcompiler_47 donor load)
//      compiles a vs_4_0, which the device then draws with
//   8. DrawInstanced and DrawIndexedInstanced, redrawing the pass 1 and 2 shapes
// Exit code 42 = every readback matched; 43 = the pipeline ran but the pixels
// did not read back as drawn (BLOCKED, never a pass); anything else names the
// step that failed. No console is contacted and nothing here is a game.
#include <windows.h>
#include <d3d10.h>
#include <d3d10_1.h>
#include <d3d11.h>
#include <dxgi.h>
#include "d3d10_bytecode.h"

extern "C" {
int d3d10tri_anchor;
void* d3d10tri_relocation=&d3d10tri_anchor;

static HWND guestWindow() {
    WNDCLASSEXW cls{sizeof cls};
    cls.lpfnWndProc=DefWindowProcW;cls.hInstance=GetModuleHandleW(nullptr);
    cls.lpszClassName=L"play-d3d10-tri";
    RegisterClassExW(&cls);
    return CreateWindowExW(0,cls.lpszClassName,L"play-d3d10-tri",WS_OVERLAPPEDWINDOW,
        0,0,64,64,nullptr,nullptr,cls.hInstance,nullptr);
}

static char* text(char* p,const char* s) {while(*s)*p++=*s++;return p;}
static char* number(char* p,unsigned v) {
    char d[10];unsigned n=0;do{d[n++]=char('0'+v%10);v/=10;}while(v);while(n)*p++=d[--n];return p;
}
static char* hex(char* p,unsigned v) {
    static const char h[]="0123456789abcdef";for(int i=28;i>=0;i-=4)*p++=h[(v>>i)&15];return p;
}
static void emit(char* p,char* line) {*p++='\r';*p++='\n';*p=0;OutputDebugStringA(line);}
// Every BLOCKED check keeps exit 43 (the mode result is unchanged) and names its stage,
// so a console run says which pixel/readback check failed.
static int blocked(const char* stage) {char line[128],*p=line;p=text(p,"PLAY-D3D10 BLOCKED ");p=text(p,stage);emit(p,line);return 43;}
static void logTextureDesc(const char* stage,const char* role,const D3D10_TEXTURE2D_DESC& d) {
    char line[320],*p=line;p=text(p,"PLAY-D3D10 readback ");p=text(p,stage);*p++=' ';p=text(p,role);
    p=text(p," desc=");p=number(p,d.Width);*p++='x';p=number(p,d.Height);p=text(p," mips=");p=number(p,d.MipLevels);
    p=text(p," array=");p=number(p,d.ArraySize);p=text(p," format=");p=number(p,unsigned(d.Format));
    p=text(p," sample=");p=number(p,d.SampleDesc.Count);*p++='/';p=number(p,d.SampleDesc.Quality);
    p=text(p," usage=");p=number(p,unsigned(d.Usage));p=text(p," bind=0x");p=hex(p,d.BindFlags);
    p=text(p," cpu=0x");p=hex(p,d.CPUAccessFlags);p=text(p," misc=0x");emit(hex(p,d.MiscFlags),line);
}
static void logReadbackHr(const char* stage,const char* call,HRESULT hr) {
    char line[192],*p=line;p=text(p,"PLAY-D3D10 readback ");p=text(p,stage);*p++=' ';
    p=text(p,call);p=text(p," hr=0x");emit(hex(p,unsigned(hr)),line);
}
static void logMap(const char* stage,const D3D10_MAPPED_TEXTURE2D& m) {
    char line[192],*p=line;p=text(p,"PLAY-D3D10 readback ");p=text(p,stage);
    p=text(p," Map rowpitch=");p=number(p,m.RowPitch);emit(text(p,m.pData?" data=present":" data=null"),line);
}
static void logPixel(const char* stage,unsigned x,unsigned y,const unsigned char pixel[4]) {
    char line[192],*p=line;p=text(p,"PLAY-D3D10 readback ");p=text(p,stage);p=text(p," pixel=(");
    p=number(p,x);*p++=',';p=number(p,y);p=text(p,") rgba=");
    for(unsigned i=0;i<4;++i){p=hex(p,pixel[i]);if(i<3)*p++=',';}emit(p,line);
}
static void logCopy(const char* stage,const char* event) {
    char line[128],*p=line;p=text(p,"PLAY-D3D10 readback ");p=text(p,stage);
    p=text(p," CopyResource ");emit(text(p,event),line);
}
static void logSoStage(const char* stage,bool passed) {
    char line[128],*p=line;p=text(p,"PLAY-D3D10 SO ");p=text(p,stage);
    emit(text(p,passed?" PASS":" FAIL"),line);
}
static void logSoStats(const D3D10_QUERY_DATA_SO_STATISTICS& stats) {
    char line[192],*p=line;p=text(p,"PLAY-D3D10 SO stats NumPrimitivesWritten=");
    p=number(p,unsigned(stats.NumPrimitivesWritten));p=text(p," PrimitivesStorageNeeded=");
    emit(number(p,unsigned(stats.PrimitivesStorageNeeded)),line);
}
static void logSoFloats(const float* values) {
    char line[256],*p=line;p=text(p,"PLAY-D3D10 SO capture first-float-bits=");
    for(unsigned i=0;i<8;++i) {
        union {float value;unsigned bits;} encoded{};
        encoded.value=values[i];if(i)*p++=',';p=text(p,"0x");p=hex(p,encoded.bits);
    }
    emit(p,line);
}
// Zero SO statistics from the shim's GS: replay the same draw on the native
// D3D11 context with one knob changed at a time, the knobs where this path
// differs from the D3D11 fixture's passing stream-out route (rasterized stream
// 0 vs D3D11_SO_NO_RASTERIZED_STREAM, pixel shader bound vs not). The verdict
// is unchanged: this only logs, so the next console run says which knob matters.
static void probeSoRoute(const char* label,ID3D10Device* device,ID3D11Device* native,
                         ID3D11DeviceContext* context,ID3D10Buffer* soTarget,
                         ID3D10PixelShader* ps,UINT rasterizedStream,bool psBound) {
    const D3D11_SO_DECLARATION_ENTRY decl[2]={{0,"SV_POSITION",0,0,4,0},{0,"COLOR",0,0,4,0}};
    const UINT stride=32;
    ID3D11GeometryShader* gs=nullptr;ID3D11Buffer* target=nullptr;ID3D11Query* query=nullptr;
    D3D11_QUERY_DESC queryDesc{D3D11_QUERY_SO_STATISTICS,0};
    HRESULT hr=native->CreateGeometryShaderWithStreamOutput(d3d10_gs,sizeof d3d10_gs,decl,2,
        &stride,1,rasterizedStream,nullptr,&gs);
    HRESULT created=hr;
    if(SUCCEEDED(hr))hr=native->CreateQuery(&queryDesc,&query);
    if(SUCCEEDED(hr))hr=soTarget->QueryInterface(__uuidof(ID3D11Buffer),(void**)&target);
    D3D11_QUERY_DATA_SO_STATISTICS got{};
    HRESULT answer=E_FAIL;
    if(SUCCEEDED(hr)) {
        ID3D11Buffer* bind[1]={target};ID3D11Buffer* none[1]={nullptr};const UINT zero=0;
        if(!psBound)device->PSSetShader(nullptr);
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
        context->GSSetShader(gs,nullptr,0);
        context->SOSetTargets(1,bind,&zero);
        context->Begin(query);context->Draw(1,0);context->End(query);
        context->SOSetTargets(1,none,&zero);
        context->GSSetShader(nullptr,nullptr,0);
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        if(!psBound)device->PSSetShader(ps);
        for(unsigned poll=0;poll<1000;++poll) {
            answer=context->GetData(query,&got,sizeof got,0);
            if(answer!=S_FALSE)break;
            Sleep(1);
        }
    }
    char line[256],*p=line;p=text(p,"PLAY-D3D10 SO probe ");p=text(p,label);
    p=text(p," create=0x");p=hex(p,unsigned(created));p=text(p," data=0x");p=hex(p,unsigned(answer));
    p=text(p," written=");p=number(p,unsigned(got.NumPrimitivesWritten));
    p=text(p," needed=");emit(number(p,unsigned(got.PrimitivesStorageNeeded)),line);
    if(query)query->Release();if(target)target->Release();if(gs)gs->Release();
}
// A 64x64 R8G8B8A8 target plus its staging copy: the pair every pass reads
// through. Created once, cleared between passes.
static bool makeTarget(ID3D10Device* device,ID3D10Texture2D** target,
                       ID3D10Texture2D** staging,ID3D10RenderTargetView** view) {
    D3D10_TEXTURE2D_DESC desc{};
    desc.Width=64;desc.Height=64;desc.MipLevels=1;desc.ArraySize=1;
    desc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;desc.SampleDesc.Count=1;
    desc.Usage=D3D10_USAGE_DEFAULT;desc.BindFlags=D3D10_BIND_RENDER_TARGET;
    logTextureDesc("target-create","target-request",desc);
    HRESULT hr=device->CreateTexture2D(&desc,nullptr,target);
    logReadbackHr("target-create","CreateTexture2D",hr);
    if(FAILED(hr)||!*target)return false;
    desc.BindFlags=0;desc.Usage=D3D10_USAGE_STAGING;desc.CPUAccessFlags=D3D10_CPU_ACCESS_READ;
    logTextureDesc("target-create","staging-request",desc);
    hr=device->CreateTexture2D(&desc,nullptr,staging);
    logReadbackHr("target-create","CreateTexture2D-staging",hr);
    if(FAILED(hr)||!*staging)return false;
    hr=device->CreateRenderTargetView(*target,nullptr,view);
    logReadbackHr("target-create","CreateRenderTargetView",hr);
    if(FAILED(hr)||!*view)return false;
    return true;
}
// Map a staging texture that already holds the data and answer the pixel at
// (x,y). The caller does the copy, so any staging texture works (the render
// target's 64x64 one, a cubemap mip's 8x8 one, a resolve's copy).
static bool readStaged(const char* stage,ID3D10Texture2D* staging,
                       unsigned x,unsigned y,unsigned char out[4]) {
    D3D10_TEXTURE2D_DESC desc{};
    staging->GetDesc(&desc);
    logTextureDesc(stage,"staging",desc);
    D3D10_MAPPED_TEXTURE2D mapped{};
    HRESULT hr=staging->Map(0,D3D10_MAP_READ,0,&mapped);
    logReadbackHr(stage,"Map",hr);
    logMap(stage,mapped);
    if(FAILED(hr)||!mapped.pData)return false;
    const unsigned char* pixel=static_cast<const unsigned char*>(mapped.pData)
        +y*mapped.RowPitch+x*4;
    out[0]=pixel[0];out[1]=pixel[1];out[2]=pixel[2];out[3]=pixel[3];
    staging->Unmap(0);
    logPixel(stage,x,y,out);
    return true;
}
// Copy the target into the staging copy and answer the pixel at (x,y).
static bool readPixel(const char* stage,ID3D10Device* device,ID3D10Texture2D* target,
                      ID3D10Texture2D* staging,unsigned x,unsigned y,
                      unsigned char out[4]) {
    D3D10_TEXTURE2D_DESC targetDesc{},stagingDesc{};
    target->GetDesc(&targetDesc);staging->GetDesc(&stagingDesc);
    logTextureDesc(stage,"copy-source",targetDesc);
    logTextureDesc(stage,"copy-destination",stagingDesc);
    // D3D10 ID3D10Device::CopyResource returns void, so the following Map and
    // pixel diagnostics are the available evidence for whether the copy landed.
    logCopy(stage,"begin");
    device->CopyResource(staging,target);
    logCopy(stage,"returned");
    return readStaged(stage,staging,x,y,out);
}
// The triangle pass's shared state: pipeline, vertex buffer, viewport.
static const float vertices[][6]={
    {-0.75f, 0.75f,1,0,0,1},
    { 0.75f, 0.75f,1,0,0,1},
    { 0.0f,-0.75f,1,0,0,1}};

DWORD d3d10tri_entry() {
    HWND window=guestWindow();
    if(!window)return 10;

    ID3D10Device* device=nullptr;
    if(FAILED(D3D10CreateDevice(nullptr,D3D10_DRIVER_TYPE_HARDWARE,nullptr,0,
        D3D10_SDK_VERSION,&device))||!device)return 11;

    ID3D10Texture2D* target=nullptr;ID3D10Texture2D* staging=nullptr;
    ID3D10RenderTargetView* view=nullptr;
    if(!makeTarget(device,&target,&staging,&view))return 12;
    D3D10_VIEWPORT viewport{0,0,64,64,0.0f,1.0f};
    device->RSSetViewports(1,&viewport);

    // Pipeline from the committed SM4 bytecode: the shaders a D3D10 device
    // runs. Nothing is compiled at run time.
    ID3D10VertexShader* vs=nullptr;ID3D10PixelShader* ps=nullptr;
    if(FAILED(device->CreateVertexShader(d3d10_vs,sizeof d3d10_vs,&vs))||!vs)return 13;
    if(FAILED(device->CreatePixelShader(d3d10_ps,sizeof d3d10_ps,&ps))||!ps)return 14;
    const D3D10_INPUT_ELEMENT_DESC elements[]={
        {"POSITION",0,DXGI_FORMAT_R32G32_FLOAT,0,0,D3D10_INPUT_PER_VERTEX_DATA,0},
        {"COLOR",0,DXGI_FORMAT_R32G32B32A32_FLOAT,0,8,D3D10_INPUT_PER_VERTEX_DATA,0}};
    ID3D10InputLayout* layout=nullptr;
    if(FAILED(device->CreateInputLayout(elements,2,d3d10_vs,sizeof d3d10_vs,&layout))||!layout)return 15;
    D3D10_BUFFER_DESC vb{};
    vb.ByteWidth=sizeof vertices;vb.Usage=D3D10_USAGE_IMMUTABLE;vb.BindFlags=D3D10_BIND_VERTEX_BUFFER;
    D3D10_SUBRESOURCE_DATA init{};init.pSysMem=vertices;
    ID3D10Buffer* vertexBuffer=nullptr;
    if(FAILED(device->CreateBuffer(&vb,&init,&vertexBuffer))||!vertexBuffer)return 16;

    device->IASetInputLayout(layout);
    UINT stride=sizeof vertices[0],offset=0;
    device->IASetVertexBuffers(0,1,&vertexBuffer,&stride,&offset);
    device->IASetPrimitiveTopology(D3D10_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    device->VSSetShader(vs);
    device->PSSetShader(ps);
    device->OMSetRenderTargets(1,&view,nullptr);

    // ---- pass 1: Draw, red triangle at the left, clear colour elsewhere ----
    const FLOAT clear[4]={0,0,0,1};
    device->ClearRenderTargetView(view,clear);
    device->Draw(3,0);
    unsigned char pixel[4];
    if(!readPixel("draw-center",device,target,staging,32,32,pixel))return 17;
    if(!(pixel[0]>0x80&&pixel[1]<0x40&&pixel[2]<0x40))return blocked("draw-center");   // BLOCKED
    if(!readPixel("draw-outside",device,target,staging,4,4,pixel))return 18;
    if(!(pixel[0]<0x20&&pixel[1]<0x20&&pixel[2]<0x20))return blocked("draw-outside");   // BLOCKED

    // ---- pass 2: DrawIndexed over an index buffer, green triangle ----
    const UINT indices[]={0,1,2};
    D3D10_BUFFER_DESC ib{};
    ib.ByteWidth=sizeof indices;ib.Usage=D3D10_USAGE_IMMUTABLE;ib.BindFlags=D3D10_BIND_INDEX_BUFFER;
    D3D10_SUBRESOURCE_DATA ibInit{};ibInit.pSysMem=indices;
    ID3D10Buffer* indexBuffer=nullptr;
    if(FAILED(device->CreateBuffer(&ib,&ibInit,&indexBuffer))||!indexBuffer)return 19;
    const float green[][6]={
        {-0.75f, 0.75f,0,1,0,1},
        { 0.75f, 0.75f,0,1,0,1},
        { 0.0f,-0.75f,0,1,0,1}};
    D3D10_BUFFER_DESC gb{};
    gb.ByteWidth=sizeof green;gb.Usage=D3D10_USAGE_IMMUTABLE;gb.BindFlags=D3D10_BIND_VERTEX_BUFFER;
    D3D10_SUBRESOURCE_DATA gbInit{};gbInit.pSysMem=green;
    ID3D10Buffer* greenBuffer=nullptr;
    if(FAILED(device->CreateBuffer(&gb,&gbInit,&greenBuffer))||!greenBuffer)return 20;
    device->ClearRenderTargetView(view,clear);
    device->IASetIndexBuffer(indexBuffer,DXGI_FORMAT_R32_UINT,0);
    device->IASetVertexBuffers(0,1,&greenBuffer,&stride,&offset);
    device->DrawIndexed(3,0,0);
    if(!readPixel("indexed-center",device,target,staging,32,32,pixel))return 21;
    if(!(pixel[1]>0x80&&pixel[0]<0x40&&pixel[2]<0x40))return blocked("indexed-center");   // BLOCKED
    device->IASetIndexBuffer(nullptr,DXGI_FORMAT_UNKNOWN,0);
    device->IASetVertexBuffers(0,1,&vertexBuffer,&stride,&offset);

    // ---- pass 3: geometry shader expands one point to a green triangle ----
    ID3D10GeometryShader* gs=nullptr;
    if(FAILED(device->CreateGeometryShader(d3d10_gs,sizeof d3d10_gs,&gs))||!gs)return 22;
    const float pointV[6]={0.0f,0.0f,0,1,0,1};   // POSITION + COLOR, green
    D3D10_BUFFER_DESC pvb{};
    pvb.ByteWidth=sizeof pointV;pvb.Usage=D3D10_USAGE_IMMUTABLE;pvb.BindFlags=D3D10_BIND_VERTEX_BUFFER;
    D3D10_SUBRESOURCE_DATA pvInit{};pvInit.pSysMem=pointV;
    ID3D10Buffer* pointBuffer=nullptr;
    if(FAILED(device->CreateBuffer(&pvb,&pvInit,&pointBuffer))||!pointBuffer)return 23;
    device->ClearRenderTargetView(view,clear);
    device->IASetVertexBuffers(0,1,&pointBuffer,&stride,&offset);
    device->IASetPrimitiveTopology(D3D10_PRIMITIVE_TOPOLOGY_POINTLIST);
    device->GSSetShader(gs);
    device->Draw(1,0);
    device->GSSetShader(nullptr);
    device->IASetPrimitiveTopology(D3D10_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    device->IASetVertexBuffers(0,1,&vertexBuffer,&stride,&offset);
    if(!readPixel("geometry-center",device,target,staging,32,32,pixel))return 24;
    if(!(pixel[1]>0x80&&pixel[0]<0x40&&pixel[2]<0x40))return blocked("geometry-center");   // BLOCKED

    // ---- pass 4: stream-out writes the GS's vertices a Map reads back ----
    // The GS's own output declaration, as CreateGeometryShaderWithStreamOutput
    // takes it: the two attributes the geometry shader appends per vertex.
    // D3D10's entry has no stream field (one output stream) and its field order
    // is SemanticName, SemanticIndex, StartComponent, ComponentCount, OutputSlot.
    D3D10_SO_DECLARATION_ENTRY soDecl[]={
        {"SV_POSITION",0,0,4,0},
        {"COLOR",0,0,4,0}};
    // With a declaration, the bytecode must carry the geometry shader's output
    // signature: the same DXBC the pass above ran.
    ID3D10GeometryShader* soShader=nullptr;
    if(FAILED(device->CreateGeometryShaderWithStreamOutput(d3d10_gs,sizeof d3d10_gs,
        soDecl,2,32,&soShader))||!soShader){logSoStage("create",false);return 51;}
    D3D10_BUFFER_DESC soBuffer{};
    soBuffer.ByteWidth=3*32;soBuffer.Usage=D3D10_USAGE_DEFAULT;
    soBuffer.BindFlags=D3D10_BIND_STREAM_OUTPUT;
    ID3D10Buffer* soTarget=nullptr;
    if(FAILED(device->CreateBuffer(&soBuffer,nullptr,&soTarget))||!soTarget){logSoStage("create",false);return 51;}
    // A STREAM_OUTPUT buffer cannot be mapped: the readback goes through a
    // staging copy, as a game's GPU-vertex capture does.
    D3D10_BUFFER_DESC soStageDesc{};
    soStageDesc.ByteWidth=3*32;soStageDesc.Usage=D3D10_USAGE_STAGING;
    soStageDesc.CPUAccessFlags=D3D10_CPU_ACCESS_READ;
    ID3D10Buffer* soStaging=nullptr;
    if(FAILED(device->CreateBuffer(&soStageDesc,nullptr,&soStaging))||!soStaging){logSoStage("create",false);return 51;}
    const UINT soOffset=0;
    // The primitive count comes from an SO_STATISTICS query issued around the
    // draw, as a game's vertex-capture path reads it.
    D3D10_QUERY_DESC soStatsDesc{D3D10_QUERY_SO_STATISTICS,D3D10_QUERY_MISC_FLAG(0)};
    ID3D10Query* soStats=nullptr;
    if(FAILED(device->CreateQuery(&soStatsDesc,&soStats))||!soStats){logSoStage("create",false);return 51;}
    logSoStage("create",true);
    ID3D11Device* d3d11Device=nullptr;
    ID3D11DeviceContext* d3d11Context=nullptr;
    ID3D11Query* d3d11Stats=nullptr;
    if(SUCCEEDED(device->QueryInterface(__uuidof(ID3D11Device),(void**)&d3d11Device))&&d3d11Device)
        d3d11Device->GetImmediateContext(&d3d11Context);
    if(d3d11Context)soStats->QueryInterface(__uuidof(ID3D11Query),(void**)&d3d11Stats);
    device->SOSetTargets(1,&soTarget,&soOffset);
    device->IASetVertexBuffers(0,1,&pointBuffer,&stride,&offset);
    device->IASetPrimitiveTopology(D3D10_PRIMITIVE_TOPOLOGY_POINTLIST);
    device->GSSetShader(soShader);
    if(d3d11Context&&d3d11Stats) {
        D3D11_QUERY_DESC nativeDesc{};d3d11Stats->GetDesc(&nativeDesc);
        ID3D11Buffer* nativeTarget=nullptr;ID3D11GeometryShader* nativeGs=nullptr;ID3D11Buffer* expectedTarget=nullptr;
        ID3D11GeometryShader* expectedGs=nullptr;
        soTarget->QueryInterface(__uuidof(ID3D11Buffer),(void**)&expectedTarget);
        soShader->QueryInterface(__uuidof(ID3D11GeometryShader),(void**)&expectedGs);
        d3d11Context->SOGetTargets(1,&nativeTarget);
        d3d11Context->GSGetShader(&nativeGs,nullptr,nullptr);
        bool targetBound=nativeTarget&&nativeTarget==expectedTarget;
        bool gsBound=nativeGs&&nativeGs==expectedGs;
        char line[192],*p=line;p=text(p,"PLAY-D3D10 SO d3d11 query=");p=number(p,unsigned(nativeDesc.Query));
        p=text(p," target=");p=text(p,targetBound?"bound":"missing");
        p=text(p," gs=");emit(text(p,gsBound?"bound":"missing"),line);
        if(nativeTarget)nativeTarget->Release();if(expectedTarget)expectedTarget->Release();
        if(nativeGs)nativeGs->Release();if(expectedGs)expectedGs->Release();
    }
    soStats->Begin();
    device->Draw(1,0);
    soStats->End();
    device->GSSetShader(nullptr);
    device->SOSetTargets(0,nullptr,&soOffset);
    device->IASetPrimitiveTopology(D3D10_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    D3D10_QUERY_DATA_SO_STATISTICS stats{};
    // Not a FLAG_NONE query: a blocking read is legal and must answer. With
    // flags 0 GetData returns S_FALSE (neither FAILED nor S_OK) until the GPU
    // catches up, so poll until it answers or the budget runs out; giving up
    // is a failure (37), never a pass.
    bool soAnswered=false,soQueryFailed=false;
    for(unsigned poll=0;poll<1000;++poll) {
        HRESULT qr=soStats->GetData(&stats,sizeof stats,0);
        if(qr==S_OK) {soAnswered=true;break;}
        if(FAILED(qr)){soQueryFailed=true;break;}
        Sleep(1);
    }
    if(d3d11Context&&d3d11Stats) {
        D3D11_QUERY_DATA_SO_STATISTICS nativeStats{};
        HRESULT nativeHr=d3d11Context->GetData(d3d11Stats,&nativeStats,sizeof nativeStats,0);
        char line[224],*p=line;p=text(p,"PLAY-D3D10 SO d3d11 GetData hr=0x");p=hex(p,unsigned(nativeHr));
        p=text(p," written=");p=number(p,unsigned(nativeStats.NumPrimitivesWritten));
        p=text(p," needed=");emit(number(p,unsigned(nativeStats.PrimitivesStorageNeeded)),line);
    }
    if(d3d11Context&&d3d11Device&&soAnswered&&(stats.NumPrimitivesWritten!=1||stats.PrimitivesStorageNeeded!=1)) {
        char line[96],*p=line;p=text(p,"PLAY-D3D10 SO probe feature-level=0x");
        emit(hex(p,unsigned(d3d11Device->GetFeatureLevel())),line);
        probeSoRoute("rast0-ps",device,d3d11Device,d3d11Context,soTarget,ps,0,true);
        probeSoRoute("norast-ps",device,d3d11Device,d3d11Context,soTarget,ps,D3D11_SO_NO_RASTERIZED_STREAM,true);
        probeSoRoute("rast0-nops",device,d3d11Device,d3d11Context,soTarget,ps,0,false);
        probeSoRoute("norast-nops",device,d3d11Device,d3d11Context,soTarget,ps,D3D11_SO_NO_RASTERIZED_STREAM,false);
    }
    if(d3d11Stats)d3d11Stats->Release();if(d3d11Context)d3d11Context->Release();if(d3d11Device)d3d11Device->Release();
    if(!soAnswered||soQueryFailed){logSoStats(stats);logSoStage("stats",false);soStats->Release();return 37;}
    soStats->Release();
    logSoStats(stats);
    // The GS expands one point to one triangle: one primitive written, one
    // needed. Zero written means the SO path silently dropped the draw.
    if(stats.NumPrimitivesWritten!=1||stats.PrimitivesStorageNeeded!=1){logSoStage("stats",false);return 52;}   // BLOCKED
    logSoStage("stats",true);
    device->CopyResource(soStaging,soTarget);
    void* mappedSo=nullptr;
    if(FAILED(soStaging->Map(D3D10_MAP_READ,0,&mappedSo))||!mappedSo){logSoStage("capture",false);return 55;}
    // The GS wrote the three expanded vertices, each POSITION then COLOR: top
    // (0,+0.4), bottom-right (+0.4,-0.4), bottom-left (-0.4,-0.4), all green.
    static const float expected[3][8]={
        {0.0f, 0.4f,0.0f,1.0f, 0.0f,1.0f,0.0f,1.0f},
        {0.4f,-0.4f,0.0f,1.0f, 0.0f,1.0f,0.0f,1.0f},
        {-0.4f,-0.4f,0.0f,1.0f, 0.0f,1.0f,0.0f,1.0f}};
    const float* written=static_cast<const float*>(mappedSo);
    bool soVertices=true;
    for(unsigned v=0;v<3;++v)
        for(unsigned c=0;c<8;++c)
            if(written[v*8+c]!=expected[v][c])soVertices=false;
    if(!soVertices)logSoFloats(written);
    soStaging->Unmap();
    if(!soVertices){logSoStage("capture",false);return 53;}   // BLOCKED: the stream-out wrote the wrong vertices
    logSoStage("capture",true);

    // ---- pass 5: a cubemap, GenerateMips, and the generated mip read back ----
    D3D10_TEXTURE2D_DESC cubeDesc{};
    cubeDesc.Width=16;cubeDesc.Height=16;cubeDesc.MipLevels=2;cubeDesc.ArraySize=6;
    cubeDesc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;cubeDesc.SampleDesc.Count=1;
    cubeDesc.Usage=D3D10_USAGE_DEFAULT;
    cubeDesc.BindFlags=D3D10_BIND_SHADER_RESOURCE|D3D10_BIND_RENDER_TARGET;
    // GenerateMips only works on a texture created with this misc flag (the
    // shim forwards it to the D3D11 desc, where it is also required); a real
    // game's mip-mapped textures set it, so the fixture must too.
    cubeDesc.MiscFlags=D3D10_RESOURCE_MISC_TEXTURECUBE|D3D10_RESOURCE_MISC_GENERATE_MIPS;
    ID3D10Texture2D* cube=nullptr;
    if(FAILED(device->CreateTexture2D(&cubeDesc,nullptr,&cube))||!cube)return 28;
    // Every face's mip 0 is opaque blue, so mip 1 must average to it. One
    // UpdateSubresource per face: mip 0 is the source, mip 1 gets the same
    // pixels so a failed GenerateMips cannot be hidden by pre-filled data.
    static unsigned char faceData[6][16*16*4];
    for(unsigned f=0;f<6;++f) {
        for(unsigned i=0;i<16*16;++i) {
            faceData[f][i*4+0]=0;faceData[f][i*4+1]=0;faceData[f][i*4+2]=0xff;faceData[f][i*4+3]=0xff;
        }
        device->UpdateSubresource(cube,D3D10CalcSubresource(0,f,2),nullptr,faceData[f],16*4,0);
        // Mip 1 is deliberately NOT filled: only GenerateMips can put blue
        // there, so the readback below proves the generation ran.
    }
    D3D10_SHADER_RESOURCE_VIEW_DESC1 srv{};
    srv.Format=DXGI_FORMAT_R8G8B8A8_UNORM;
    srv.ViewDimension=D3D10_SRV_DIMENSION_TEXTURECUBE;
    srv.TextureCube.MostDetailedMip=0;srv.TextureCube.MipLevels=2;
    ID3D10ShaderResourceView1* cubeView=nullptr;
    // CreateShaderResourceView1 is the ID3D10Device1 method; the cube descriptor
    // is a D3D10.1 feature, so the call goes through the device1 interface.
    ID3D10Device1* device1=nullptr;
    if(FAILED(device->QueryInterface(__uuidof(ID3D10Device1),(void**)&device1))||!device1)return 34;
    if(FAILED(device1->CreateShaderResourceView1(cube,&srv,&cubeView))||!cubeView){device1->Release();return 29;}
    device1->Release();
    device->GenerateMips(cubeView);
    // The generated mip is read through its own staging texture, sized to the
    // 8x8 mip and mapped before anything else touches the shared staging copy.
    // The subresource index is mip + face*mipLevels (D3D10CalcSubresource).
    D3D10_TEXTURE2D_DESC mipDesc{};
    mipDesc.Width=8;mipDesc.Height=8;mipDesc.MipLevels=1;mipDesc.ArraySize=1;
    mipDesc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;mipDesc.SampleDesc.Count=1;
    mipDesc.Usage=D3D10_USAGE_STAGING;mipDesc.CPUAccessFlags=D3D10_CPU_ACCESS_READ;
    ID3D10Texture2D* mipStaging=nullptr;
    if(FAILED(device->CreateTexture2D(&mipDesc,nullptr,&mipStaging))||!mipStaging)return 38;
    device->CopySubresourceRegion(mipStaging,0,0,0,0,cube,D3D10CalcSubresource(1,0,2),nullptr);
    if(!readStaged("mip-generated",mipStaging,0,0,pixel))return 30;
    if(!(pixel[2]>0xc0&&pixel[0]<0x40))return blocked("mip-generated");   // BLOCKED
    mipStaging->Release();
    cubeView->Release();cube->Release();

    // ---- pass 6: ResolveSubresource from a 4x MSAA target ----
    D3D10_TEXTURE2D_DESC msDesc{};
    msDesc.Width=64;msDesc.Height=64;msDesc.MipLevels=1;msDesc.ArraySize=1;
    msDesc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;msDesc.SampleDesc.Count=4;
    msDesc.Usage=D3D10_USAGE_DEFAULT;msDesc.BindFlags=D3D10_BIND_RENDER_TARGET;
    ID3D10Texture2D* msTarget=nullptr;
    if(FAILED(device->CreateTexture2D(&msDesc,nullptr,&msTarget))||!msTarget)return 31;
    ID3D10RenderTargetView* msView=nullptr;
    if(FAILED(device->CreateRenderTargetView(msTarget,nullptr,&msView))||!msView)return 39;
    // A known, distinct colour goes into the MSAA target first, so the resolve
    // has something real to move (an undrawn target proves nothing).
    const FLOAT msColour[4]={0.75f,0.25f,0.5f,1.0f};
    device->ClearRenderTargetView(msView,msColour);
    msView->Release();
    // The resolve lands in its own non-MSAA texture, never in a target another
    // pass clears afterwards, and its staging copy is read before anything
    // else touches it.
    D3D10_TEXTURE2D_DESC resolvedDesc=msDesc;
    resolvedDesc.SampleDesc.Count=1;resolvedDesc.BindFlags=0;
    resolvedDesc.Usage=D3D10_USAGE_STAGING;resolvedDesc.CPUAccessFlags=D3D10_CPU_ACCESS_READ;
    ID3D10Texture2D* resolved=nullptr;
    if(FAILED(device->CreateTexture2D(&resolvedDesc,nullptr,&resolved))||!resolved)return 40;
    // The console's CoreWindow adapter has no resolve layer, but an offscreen
    // resolve through the device is the path a game's post-process takes.
    D3D10_TEXTURE2D_DESC resolveDefault=msDesc;
    resolveDefault.SampleDesc.Count=1;resolveDefault.BindFlags=0;
    ID3D10Texture2D* resolveTarget=nullptr;
    if(FAILED(device->CreateTexture2D(&resolveDefault,nullptr,&resolveTarget))||!resolveTarget)return 41;
    device->ResolveSubresource(resolveTarget,0,msTarget,0,DXGI_FORMAT_R8G8B8A8_UNORM);
    device->CopyResource(resolved,resolveTarget);
    if(!readStaged("msaa-resolve",resolved,32,32,pixel))return 32;
    // The MSAA target's clear colour must have crossed the resolve untouched.
    const bool resolvedColour=pixel[0]>0xb0&&pixel[0]<=0xc0&&pixel[1]>0x30&&pixel[1]<0x50
        &&pixel[2]>0x70&&pixel[2]<0x90&&pixel[3]==0xff;
    if(!resolvedColour)return blocked("msaa-resolve");   // BLOCKED
    resolveTarget->Release();
    resolved->Release();
    msTarget->Release();

    // ---- pass 7: D3D10CompileShader through the shim's by-name compiler ----
    // The statically imported d3d10.dll is Play's shim; its D3D10CompileShader
    // loads d3dcompiler_47.dll by name through Play's loader, which serves the
    // probed Wine donor (donor_pe). Exit 44 names this pass; 45 is a compile
    // that returned a blob that is not a vs_4_0 shader. The source matches the
    // bound pipeline's contract (Bugbot r4559946103): POSITION+COLOR in,
    // SV_Position+COLOR out — the same signature the committed d3d10_vs has —
    // so the existing input layout and pixel shader stay valid and the red
    // pixel proves the compiled shader actually drew.
    static const char compileSource[]=
        "struct Vin { float4 pos:POSITION; float4 col:COLOR; };\n"
        "struct Vout { float4 pos:SV_Position; float4 col:COLOR; };\n"
        "Vout main(Vin i) { Vout o; o.pos=i.pos; o.col=i.col; return o; }\n";
    ID3D10Blob* compiled=nullptr;ID3D10Blob* compileErrors=nullptr;
    HRESULT chr=D3D10CompileShader(compileSource,sizeof compileSource-1,nullptr,
        nullptr,nullptr,"main","vs_4_0",0,&compiled,&compileErrors);
    if(compileErrors)compileErrors->Release();
    if(FAILED(chr)||!compiled)return 44;
    // The blob must be a real SM4 container ('DXBC'), not an empty success.
    // The blob stays alive until the vertex shader is built: the device reads
    // the bytecode during that create, so an early Release is a use-after-free.
    const unsigned char* bits=static_cast<const unsigned char*>(compiled->GetBufferPointer());
    bool dxbc=compiled->GetBufferSize()>4&&bits[0]=='D'&&bits[1]=='X'&&bits[2]=='B'&&bits[3]=='C';
    SIZE_T size=compiled->GetBufferSize();
    if(!dxbc){compiled->Release();return 45;}
    // The compiled shader must run: build a vertex shader from it and draw.
    // The vertex buffer still holds the red triangle, the layout and pixel
    // shader are unchanged, so the readback must show red again — a compiled
    // shader that dropped COLOR would leave the clear colour (never a pass).
    ID3D10VertexShader* compiledVs=nullptr;
    if(FAILED(device->CreateVertexShader(bits,size,&compiledVs))||!compiledVs)return 46;
    ID3D10InputLayout* compiledLayout=nullptr;
    if(FAILED(device->CreateInputLayout(elements,2,bits,size,&compiledLayout))||!compiledLayout)return 46;
    static const char psSource[]="struct P { float4 pos:SV_Position; float4 col:COLOR; }; float4 main(P i):SV_Target { return i.col; }\n";
    ID3D10Blob* psBlob=nullptr;ID3D10Blob* psErrors=nullptr;
    if(FAILED(D3D10CompileShader(psSource,sizeof psSource-1,nullptr,nullptr,nullptr,"main","ps_4_0",0,&psBlob,&psErrors))||!psBlob)return 46;
    ID3D10PixelShader* compiledPs=nullptr;
    if(FAILED(device->CreatePixelShader(psBlob->GetBufferPointer(),psBlob->GetBufferSize(),&compiledPs))||!compiledPs)return 46;
    psBlob->Release();if(psErrors)psErrors->Release();compiled->Release();
    device->ClearRenderTargetView(view,clear);
    device->OMSetRenderTargets(1,&view,nullptr);
    device->IASetVertexBuffers(0,1,&vertexBuffer,&stride,&offset);
    device->IASetInputLayout(compiledLayout);device->VSSetShader(compiledVs);device->PSSetShader(compiledPs);
    device->Draw(3,0);
    device->IASetInputLayout(layout);device->VSSetShader(vs);device->PSSetShader(ps);
    compiledPs->Release();compiledLayout->Release();compiledVs->Release();
    if(!readPixel("compiled-center",device,target,staging,32,32,pixel))return 47;
    if(!(pixel[0]>0x80&&pixel[1]<0x40&&pixel[2]<0x40))return blocked("compiled-center");   // BLOCKED
    if(!readPixel("compiled-outside",device,target,staging,4,4,pixel))return 47;
    if(!(pixel[0]<0x20&&pixel[1]<0x20&&pixel[2]<0x20))return blocked("compiled-outside");   // BLOCKED

    // ---- pass 8: DrawInstanced and DrawIndexedInstanced ----
    // Two identical instances land on the same pixels as passes 1 and 2. This
    // proves both instanced entry points forward non-zero draws (catching 0
    // instances or swapped args); distinguishing count 2 vs 1 or non-zero
    // StartInstanceLocation would need per-instance input data or SV_InstanceID
    // shader bytecode. Exits 56 and 57 name a readback that failed to run.
    device->ClearRenderTargetView(view,clear);
    device->DrawInstanced(3,2,0,0);
    if(!readPixel("instanced-center",device,target,staging,32,32,pixel))return 56;
    if(!(pixel[0]>0x80&&pixel[1]<0x40&&pixel[2]<0x40))return blocked("instanced-center");   // BLOCKED
    if(!readPixel("instanced-outside",device,target,staging,4,4,pixel))return 56;
    if(!(pixel[0]<0x20&&pixel[1]<0x20&&pixel[2]<0x20))return blocked("instanced-outside");   // BLOCKED
    device->ClearRenderTargetView(view,clear);
    device->IASetIndexBuffer(indexBuffer,DXGI_FORMAT_R32_UINT,0);
    device->IASetVertexBuffers(0,1,&greenBuffer,&stride,&offset);
    device->DrawIndexedInstanced(3,2,0,0,0);
    device->IASetIndexBuffer(nullptr,DXGI_FORMAT_UNKNOWN,0);
    device->IASetVertexBuffers(0,1,&vertexBuffer,&stride,&offset);
    if(!readPixel("indexed-instanced-center",device,target,staging,32,32,pixel))return 57;
    if(!(pixel[1]>0x80&&pixel[0]<0x40&&pixel[2]<0x40))return blocked("indexed-instanced-center");   // BLOCKED
    if(!readPixel("indexed-instanced-outside",device,target,staging,4,4,pixel))return 57;
    if(!(pixel[0]<0x20&&pixel[1]<0x20&&pixel[2]<0x20))return blocked("indexed-instanced-outside");   // BLOCKED

    // The present path still works after the draw passes, as a game's frame does.
    device->ClearRenderTargetView(view,clear);
    device->OMSetRenderTargets(1,&view,nullptr);
    device->Draw(3,0);

    soTarget->Release();soStaging->Release();
    pointBuffer->Release();gs->Release();
    greenBuffer->Release();indexBuffer->Release();
    vertexBuffer->Release();layout->Release();
    ps->Release();vs->Release();
    view->Release();staging->Release();target->Release();
    device->Release();
    DestroyWindow(window);
    return 42;
}
}
