// SPDX-License-Identifier: GPL-3.0-or-later
// Diagnostics for the D3D12 device Play hands a guest. A D3D12 game fails
// silently in ways a D3D11 one does not: a rejected feature query picks a
// different renderer, a failed root-signature or pipeline-state creation
// leaves the frame black, and a swap chain created with the wrong device
// argument is simply never presented. Nothing logged those. Like
// d3d11_diag.h, the vtable entries that create the device's objects, query
// features and submit work are redirected to wrappers that call the original
// entry and then log one line per distinct (method, hr, key parameters)
// through the probe sink, up to a cap. Results and arguments pass through
// unchanged.
// The patch is per vtable (every object of a class shares it), so several
// devices are safe. Only interfaces reached through a successful
// QueryInterface are patched at their level, so a vtable that stops at
// ID3D12Device never gets a slot its interface does not define.
//
// The swap chain is the other half of a D3D12 guest: DXGI requires the device
// argument of CreateSwapChainForHwnd to be the command queue, not the device,
// and the chain must be flip-model. play_graphics.h already routes a guest
// HWND to the CoreWindow and strips the frame-latency waitable object; the
// queue argument passes through untouched, so nothing here has to rewrite it.
#pragma once
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace d3d12_diag {
using Sink=void(*)(const char*);
inline Sink sink=nullptr;
// Opt-in D3D12 debug layer: set once at boot from LocalState\d3d12debug.txt
// (launcher main.cpp). Off by default, so the guest's D3D12GetDebugInterface
// answers DXGI_ERROR_SDK_COMPONENT_MISSING and the layer is never enabled.
inline std::atomic<bool> debugLayerOptIn{false};
constexpr size_t kMaxFailures=200;   // distinct failed calls logged
constexpr size_t kMaxProbes=160;     // distinct capability answers logged
constexpr int kSlots=64;
constexpr size_t kMaxClasses=24;

// ---- vtable slots (ID3D12Device and the objects it creates)
enum DeviceSlot {
    GetNodeCount=7,CreateCommandQueue,CreateCommandAllocator,CreateGraphicsPipelineState,
    CreateComputePipelineState,CreateCommandList,CheckFeatureSupport,CreateDescriptorHeap,
    GetDescriptorHandleIncrementSize,CreateRootSignature,CreateConstantBufferView,
    CreateShaderResourceView,CreateUnorderedAccessView,CreateRenderTargetView,
    CreateDepthStencilView,CreateSampler,CopyDescriptors,CopyDescriptorsSimple,
    GetResourceAllocationInfo,GetCustomHeapProperties,CreateCommittedResource,CreateHeap,
    CreatePlacedResource,CreateReservedResource,CreateSharedHandle,OpenSharedHandle,
    OpenSharedHandleByName,MakeResident,Evict,CreateFence,GetDeviceRemovedReason,
    GetCopyableFootprints,CreateQueryHeap,SetStablePowerState,CreateCommandSignature,
    GetResourceTiling,GetAdapterLuid
};
enum QueueSlot {QueueExecuteCommandLists=10,QueueSetMarker,QueueBeginEvent,QueueEndEvent,QueueSignal,QueueWait};
enum ListSlot {ListClose=9,ListReset,ListClearState,ListDrawInstanced,ListDrawIndexedInstanced,
    ListDispatch,ListCopyBufferRegion,ListCopyTextureRegion,ListCopyResource,ListCopyTiles,
    ListResolveSubresource,ListIASetPrimitiveTopology,ListRSSetViewports,ListRSSetScissorRects,
    ListOMSetBlendFactor,ListOMSetStencilRef,ListSetPipelineState,ListResourceBarrier,
    ListExecuteBundle,ListSetDescriptorHeaps,ListSetComputeRootSignature,ListSetGraphicsRootSignature,
    ListSetComputeRootDescriptorTable,ListSetGraphicsRootDescriptorTable,ListSetComputeRoot32BitConstant,
    ListSetGraphicsRoot32BitConstant,ListSetComputeRoot32BitConstants,ListSetGraphicsRoot32BitConstants,
    ListSetComputeRootConstantBufferView,ListSetGraphicsRootConstantBufferView,
    ListSetComputeRootShaderResourceView,ListSetGraphicsRootShaderResourceView,
    ListSetComputeRootUnorderedAccessView,ListSetGraphicsRootUnorderedAccessView,
    ListIASetIndexBuffer,ListIASetVertexBuffers,ListSOSetTargets,ListOMSetRenderTargets,
    ListClearDepthStencilView,ListClearRenderTargetView,ListClearUnorderedAccessViewUint,
    ListClearUnorderedAccessViewFloat,ListDiscardResource,ListBeginQuery,ListEndQuery,
    ListResolveQueryData,ListSetPredication,ListSetMarker,ListBeginEvent,ListEndEvent,ListExecuteIndirect};
enum FenceSlot {FenceGetCompletedValue=8,FenceSetEventOnCompletion,FenceSignal};
enum ResourceSlot {ResourceMap=8,ResourceUnmap,ResourceGetDesc,ResourceGetGPUVirtualAddress};
enum AllocatorSlot {AllocatorReset=8};
// CreatePipelineState (the stream path) is ID3D12Device2's method. Its slot is
// checked against the generated ID3D12Device2Vtbl by tests/d3d12-vtbl-layout.cpp,
// and that hook is only written through a pointer that implements ID3D12Device2.
constexpr int createPipelineStateStreamSlot=47;
static_assert(CreateCommandQueue==8&&CheckFeatureSupport==13&&CreateFence==36&&GetAdapterLuid==43,"ID3D12Device slot layout");
static_assert(createPipelineStateStreamSlot==47,"ID3D12Device2 CreatePipelineState slot");
static_assert(QueueExecuteCommandLists==10&&QueueSignal==14&&QueueWait==15,"ID3D12CommandQueue slot layout");
static_assert(ListClose==9&&ListResourceBarrier==26&&ListOMSetRenderTargets==46&&ListExecuteIndirect==59,"ID3D12GraphicsCommandList slot layout");
static_assert(FenceSetEventOnCompletion==9&&FenceSignal==10,"ID3D12Fence slot layout");
static_assert(ResourceMap==8&&AllocatorReset==8,"ID3D12Resource/ID3D12CommandAllocator slot layout");

// ---- reporting: once per key, bounded
inline std::mutex reportM;
inline std::set<std::string> seen;
inline size_t failures=0,probes=0;
inline bool failuresCapped=false,probesCapped=false;
inline void emit(const std::string& text) {if(auto s=sink)s(text.c_str());}
inline void report(bool probe,const std::string& key,const std::string& text) {
    std::string line=text,note;
    {
        std::lock_guard<std::mutex> lock(reportM);
        size_t& used=probe?probes:failures;bool& capped=probe?probesCapped:failuresCapped;
        if(seen.count(key))return;
        if(used>=(probe?kMaxProbes:kMaxFailures)) {
            if(!capped){capped=true;note=probe?"further capability answers suppressed":"further failed calls suppressed";}
            else return;
            line.clear();
        } else {seen.insert(key);++used;}
    }
    if(!line.empty())emit(line);
    if(!note.empty())emit(note+" (cap reached)");
}
inline std::string hex(HRESULT hr){char b[16];snprintf(b,sizeof b,"0x%08lx",(unsigned long)hr);return b;}
inline std::string fmt(const char* f,...) {
    char b[1024];va_list a;va_start(a,f);vsnprintf(b,sizeof b,f,a);va_end(a);return b;
}
inline std::string u64(unsigned long long v){return fmt("%llu",v);}
inline const char* formatName(DXGI_FORMAT f) {
    switch(f) {
    case DXGI_FORMAT_UNKNOWN:return "UNKNOWN";
    case DXGI_FORMAT_R32G32B32A32_FLOAT:return "R32G32B32A32_FLOAT";case DXGI_FORMAT_R32G32B32_FLOAT:return "R32G32B32_FLOAT";
    case DXGI_FORMAT_R16G16B16A16_FLOAT:return "R16G16B16A16_FLOAT";case DXGI_FORMAT_R16G16B16A16_UNORM:return "R16G16B16A16_UNORM";
    case DXGI_FORMAT_R32G32_FLOAT:return "R32G32_FLOAT";case DXGI_FORMAT_R10G10B10A2_UNORM:return "R10G10B10A2_UNORM";
    case DXGI_FORMAT_R11G11B10_FLOAT:return "R11G11B10_FLOAT";case DXGI_FORMAT_R8G8B8A8_TYPELESS:return "R8G8B8A8_TYPELESS";
    case DXGI_FORMAT_R8G8B8A8_UNORM:return "R8G8B8A8_UNORM";case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:return "R8G8B8A8_UNORM_SRGB";
    case DXGI_FORMAT_R16G16_FLOAT:return "R16G16_FLOAT";case DXGI_FORMAT_R16G16_UNORM:return "R16G16_UNORM";
    // Typeless formats share their value with the depth format of the same
    // footprint, so each pair gets one case.
    case DXGI_FORMAT_R32_TYPELESS:return "R32_TYPELESS_or_D32_FLOAT";
    case DXGI_FORMAT_R32_FLOAT:return "R32_FLOAT";case DXGI_FORMAT_R32_UINT:return "R32_UINT";
    case DXGI_FORMAT_R24G8_TYPELESS:return "R24G8_TYPELESS_or_D24_UNORM_S8_UINT";
    case DXGI_FORMAT_R8G8_UNORM:return "R8G8_UNORM";
    case DXGI_FORMAT_R16_TYPELESS:return "R16_TYPELESS_or_D16_UNORM";
    case DXGI_FORMAT_R16_UNORM:return "R16_UNORM";case DXGI_FORMAT_R8_UNORM:return "R8_UNORM";
    case DXGI_FORMAT_A8_UNORM:return "A8_UNORM";case DXGI_FORMAT_BC1_UNORM:return "BC1_UNORM";
    case DXGI_FORMAT_BC3_UNORM:return "BC3_UNORM";case DXGI_FORMAT_BC5_UNORM:return "BC5_UNORM";
    case DXGI_FORMAT_B8G8R8A8_UNORM:return "B8G8R8A8_UNORM";case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:return "B8G8R8A8_UNORM_SRGB";
    case DXGI_FORMAT_BC6H_UF16:return "BC6H_UF16";case DXGI_FORMAT_BC7_UNORM:return "BC7_UNORM";
    default:return "";
    }
}
inline std::string formatText(DXGI_FORMAT f) {
    const char* n=formatName(f);return *n?fmt("%d(%s)",int(f),n):fmt("%d",int(f));
}
inline const char* resourceStateName(D3D12_RESOURCE_STATES s) {
    if(s==0)return "COMMON_or_PRESENT";   // both are zero
    switch(s) {
    case D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER:return "VB_CB";
    case D3D12_RESOURCE_STATE_INDEX_BUFFER:return "IB";
    case D3D12_RESOURCE_STATE_RENDER_TARGET:return "RT";
    case D3D12_RESOURCE_STATE_UNORDERED_ACCESS:return "UAV";
    case D3D12_RESOURCE_STATE_DEPTH_WRITE:return "DS_WRITE";
    case D3D12_RESOURCE_STATE_DEPTH_READ:return "DS_READ";
    case D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE:return "SRV_NP";
    case D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE:return "SRV_P";
    case D3D12_RESOURCE_STATE_COPY_DEST:return "COPY_DEST";
    case D3D12_RESOURCE_STATE_COPY_SOURCE:return "COPY_SRC";
    default:return "?";
    }
}
inline const char* featureName(D3D12_FEATURE f) {
    switch(int(f)) {
    case D3D12_FEATURE_FEATURE_LEVELS:return "FEATURE_LEVELS";
    case D3D12_FEATURE_ARCHITECTURE:return "ARCHITECTURE";
    case D3D12_FEATURE_SHADER_MODEL:return "SHADER_MODEL";
    case D3D12_FEATURE_D3D12_OPTIONS:return "OPTIONS";
    case D3D12_FEATURE_D3D12_OPTIONS1:return "OPTIONS1";
    case D3D12_FEATURE_D3D12_OPTIONS2:return "OPTIONS2";
    case D3D12_FEATURE_D3D12_OPTIONS3:return "OPTIONS3";
    case D3D12_FEATURE_D3D12_OPTIONS4:return "OPTIONS4";
    case D3D12_FEATURE_D3D12_OPTIONS5:return "OPTIONS5";
    case D3D12_FEATURE_D3D12_OPTIONS6:return "OPTIONS6";
    case D3D12_FEATURE_D3D12_OPTIONS7:return "OPTIONS7";
    case D3D12_FEATURE_QUERY_META_COMMAND:return "QUERY_META_COMMAND";
    case D3D12_FEATURE_FORMAT_SUPPORT:return "FORMAT_SUPPORT";
    case D3D12_FEATURE_MULTISAMPLE_QUALITY_LEVELS:return "MULTISAMPLE_QUALITY_LEVELS";
    case D3D12_FEATURE_GPU_VIRTUAL_ADDRESS_SUPPORT:return "GPU_VIRTUAL_ADDRESS_SUPPORT";
    default:return "?";
    }
}
inline uint64_t fnv(const void* data,size_t n,uint64_t h=1469598103934665603ull) {
    auto p=static_cast<const unsigned char*>(data);for(size_t i=0;i<n;++i){h^=p[i];h*=1099511628211ull;}return h;
}

// ---- vtable patching (same contract as d3d11_diag.h)
struct Patch {int slot;void* hook;};
struct Class {void** vtable=nullptr;bool patched[kSlots]={};void* original[kSlots]={};};
inline Class classes[kMaxClasses];
inline std::atomic<size_t> classCount{0};
inline std::mutex patchM;
inline void* original(void* self,int slot) {
    void** vtable=*static_cast<void***>(self);
    size_t n=classCount.load(std::memory_order_acquire);
    for(size_t i=0;i<n;++i) if(classes[i].vtable==vtable) return classes[i].original[slot];
    return nullptr;
}
inline bool patchClass(void** vtable,const Patch* patches,size_t count) {
    std::lock_guard<std::mutex> lock(patchM);
    size_t n=classCount.load();Class* c=nullptr;
    for(size_t i=0;i<n;++i) if(classes[i].vtable==vtable)c=&classes[i];
    if(!c) {
        if(n>=kMaxClasses)return false;
        c=&classes[n];c->vtable=vtable;
    }
    int low=kSlots,high=-1;
    for(size_t i=0;i<count;++i) if(!c->patched[patches[i].slot]) {low=std::min(low,patches[i].slot);high=std::max(high,patches[i].slot);}
    if(high<0)return true;
    DWORD old=0;
    if(!VirtualProtect(vtable+low,sizeof(void*)*size_t(high-low+1),PAGE_READWRITE,&old)) {
        emit(fmt("diagnostics cannot patch a D3D12 vtable (error %lu)",GetLastError()));return false;
    }
    for(size_t i=0;i<count;++i) {
        int s=patches[i].slot;if(c->patched[s])continue;
        c->original[s]=vtable[s];vtable[s]=patches[i].hook;c->patched[s]=true;
    }
    DWORD ignored=0;VirtualProtect(vtable+low,sizeof(void*)*size_t(high-low+1),old,&ignored);
    if(c==&classes[n])classCount.store(n+1,std::memory_order_release);
    return true;
}

// ---- description of the arguments of a failed call
inline std::string heapText(D3D12_HEAP_TYPE t) {
    switch(t){case D3D12_HEAP_TYPE_DEFAULT:return "default";case D3D12_HEAP_TYPE_UPLOAD:return "upload";
    case D3D12_HEAP_TYPE_READBACK:return "readback";case D3D12_HEAP_TYPE_CUSTOM:return "custom";default:return "?";}
}
inline std::string resourceDescText(const D3D12_RESOURCE_DESC* d) {
    if(!d)return "desc=null";
    std::string extent=d->Dimension==D3D12_RESOURCE_DIMENSION_TEXTURE3D
        ?fmt("%llux%ux%u",(unsigned long long)d->Width,d->Height,d->DepthOrArraySize)
        :fmt("%llux%u",(unsigned long long)d->Width,d->Height);
    return fmt("dim=%d fmt=%s %s mips=%u samples=%u flags=0x%llx layout=%d",
        int(d->Dimension),formatText(d->Format).c_str(),extent.c_str(),d->MipLevels,d->SampleDesc.Count,
        (unsigned long long)d->Flags,int(d->Layout));
}
// The key drops the flags a game varies freely (RT/DS usage) so one texture
// failing at several sizes logs once, while a different format or dimension
// logs again.
inline std::string resourceKey(const D3D12_RESOURCE_DESC* d) {
    if(!d)return "null";
    return fmt("%d/%d/%u/%u/%u/%llx/%d",int(d->Dimension),int(d->Format),d->SampleDesc.Count,d->MipLevels,d->DepthOrArraySize,
        (unsigned long long)(d->Flags&~(D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET|D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL)),int(d->Layout));
}
// DXBC is the outer container magic for DXIL too. Inspect its bounded chunk
// table so a failure line can distinguish DXBC-only bytecode from a DXIL chunk.
inline bool dxbcHasDxilChunk(const void* code,SIZE_T length) {
    if(!code||length<32)return false;
    auto bytes=static_cast<const unsigned char*>(code);
    if(memcmp(bytes,"DXBC",4))return false;
    auto u32=[&](size_t at)->uint32_t {
        return uint32_t(bytes[at])|(uint32_t(bytes[at+1])<<8)|(uint32_t(bytes[at+2])<<16)|(uint32_t(bytes[at+3])<<24);
    };
    uint32_t total=u32(24),count=u32(28);
    if(total<32||total>length||count>(total-32)/4)return false;
    for(uint32_t i=0;i<count;++i) {
        uint32_t offset=u32(32+size_t(i)*4);
        if(offset<32||offset>total-8)continue;
        uint32_t size=u32(size_t(offset)+4);
        if(size<=total-offset-8&&!memcmp(bytes+offset,"DXIL",4))return true;
    }
    return false;
}
// The container key is a content hash, so a rejected pipeline state can be
// matched to the game's file without assuming the container magic is a shader type.
struct ShaderContainerInfo {
    const char* kind="unknown";bool malformed=false,digestKnown=false,digestZero=false,hasModel=false,hasValidator=false,hasPsv=false,hasSfi0=false,sfi0Malformed=false;
    uint32_t modelKind=0,modelMajor=0,modelMinor=0,validatorMajor=0,validatorMinor=0,psvRuntimeBytes=0;
    uint32_t totalBytes=0,partCount=0;
    uint64_t sfi0Flags=0;
    char magic[5]{};
    std::string parts;
};
inline uint16_t read16(const unsigned char* p){return uint16_t(p[0])|uint16_t(p[1])<<8;}
inline uint32_t read32(const unsigned char* p){return uint32_t(p[0])|(uint32_t(p[1])<<8)|(uint32_t(p[2])<<16)|(uint32_t(p[3])<<24);}
inline const char* shaderKindName(uint32_t kind){
    switch(kind){case 0:return "ps";case 1:return "vs";case 2:return "gs";case 3:return "hs";case 4:return "ds";case 5:return "cs";case 6:return "lib";case 13:return "ms";case 14:return "as";default:return "?";}
}
inline std::string sanitizeFourcc(const unsigned char* p,size_t n=4) {
    std::string s;s.reserve(n);
    for(size_t i=0;i<n;++i){unsigned char c=p[i];s.push_back((c>=0x20&&c<=0x7e)?char(c):'?');}
    return s;
}
inline std::string sfi0FlagsText(uint64_t flags) {
    if(!flags)return "none";
    static const struct{uint64_t bit;const char* name;} table[]={
        {0x00000001ull,"doubles"},
        {0x00000002ull,"cs-raw-struct-4x"},
        {0x00000004ull,"uavs-every-stage"},
        {0x00000008ull,"64-uavs"},
        {0x00000010ull,"min-precision"},
        {0x00000020ull,"11.1-double-ext"},
        {0x00000040ull,"11.1-shader-ext"},
        {0x00000080ull,"fl9-cmp-filter"},
        {0x00000100ull,"tiled-resources"},
        {0x00000200ull,"stencil-ref"},
        {0x00000400ull,"inner-coverage"},
        {0x00000800ull,"typed-uav-load-extra"},
        {0x00001000ull,"rovs"},
        {0x00002000ull,"vp-rt-array-index"},
        {0x00004000ull,"wave-ops"},
        {0x00008000ull,"int64"},
        {0x00010000ull,"view-id"},
        {0x00020000ull,"barycentrics"},
        {0x00040000ull,"native16"},
        {0x00080000ull,"shading-rate"},
        {0x00100000ull,"raytracing-1.1"},
        {0x00200000ull,"sampler-feedback"},
        {0x00400000ull,"atomic-i64-typed"},
        {0x00800000ull,"atomic-i64-groupshared"},
        {0x01000000ull,"mesh-amp-deriv"},
        {0x02000000ull,"res-heap-idx"},
        {0x04000000ull,"sampler-heap-idx"},
        {0x08000000ull,"reserved-bit27"},
        {0x10000000ull,"atomic-i64-heap"},
        {0x20000000ull,"adv-tex-ops"},
        {0x40000000ull,"writeable-msaa"},
        {0x80000000ull,"sample-cmp-grad-bias"},
    };
    std::string out;uint64_t rem=flags;
    for(const auto& e:table) {
        if(flags&e.bit){if(!out.empty())out+=",";out+=e.name;rem&=~e.bit;}
    }
    if(rem){if(!out.empty())out+=",";out+=fmt("unknown=0x%llx",(unsigned long long)rem);}
    return out;
}
inline std::string sha256Hex(const void* data,size_t length) {
    static const uint32_t k[64]={
        0x428a2f98u,0x71374491u,0xb5c0fbcfu,0xe9b5dba5u,0x3956c25bu,0x59f111f1u,0x923f82a4u,0xab1c5ed5u,
        0xd807aa98u,0x12835b01u,0x243185beu,0x550c7dc3u,0x72be5d74u,0x80deb1feu,0x9bdc06a7u,0xc19bf174u,
        0xe49b69c1u,0xefbe4786u,0x0fc19dc6u,0x240ca1ccu,0x2de92c6fu,0x4a7484aau,0x5cb0a9dcu,0x76f988dau,
        0x983e5152u,0xa831c66du,0xb00327c8u,0xbf597fc7u,0xc6e00bf3u,0xd5a79147u,0x06ca6351u,0x14292967u,
        0x27b70a85u,0x2e1b2138u,0x4d2c6dfcu,0x53380d13u,0x650a7354u,0x766a0abbu,0x81c2c92eu,0x92722c85u,
        0xa2bfe8a1u,0xa81a664bu,0xc24b8b70u,0xc76c51a3u,0xd192e819u,0xd6990624u,0xf40e3585u,0x106aa070u,
        0x19a4c116u,0x1e376c08u,0x2748774cu,0x34b0bcb5u,0x391c0cb3u,0x4ed8aa4au,0x5b9cca4fu,0x682e6ff3u,
        0x748f82eeu,0x78a5636fu,0x84c87814u,0x8cc70208u,0x90befffau,0xa4506cebu,0xbef9a3f7u,0xc67178f2u
    };
    uint32_t h[8]={0x6a09e667u,0xbb67ae85u,0x3c6ef372u,0xa54ff53au,0x510e527fu,0x9b05688cu,0x1f83d9abu,0x5be0cd19u};
    auto rotr=[](uint32_t x,uint32_t n){return (x>>n)|(x<<(32-n));};
    auto block=[&](const unsigned char* b) {
        uint32_t w[64];
        for(int i=0;i<16;++i)w[i]=(uint32_t(b[i*4])<<24)|(uint32_t(b[i*4+1])<<16)|(uint32_t(b[i*4+2])<<8)|uint32_t(b[i*4+3]);
        for(int i=16;i<64;++i) {
            uint32_t s0=rotr(w[i-15],7)^rotr(w[i-15],18)^(w[i-15]>>3);
            uint32_t s1=rotr(w[i-2],17)^rotr(w[i-2],19)^(w[i-2]>>10);
            w[i]=w[i-16]+s0+w[i-7]+s1;
        }
        uint32_t a=h[0],b0=h[1],c=h[2],d=h[3],e=h[4],f=h[5],g=h[6],hh=h[7];
        for(int i=0;i<64;++i) {
            uint32_t s1=rotr(e,6)^rotr(e,11)^rotr(e,25);
            uint32_t ch=(e&f)^((~e)&g);
            uint32_t t1=hh+s1+ch+k[i]+w[i];
            uint32_t s0=rotr(a,2)^rotr(a,13)^rotr(a,22);
            uint32_t maj=(a&b0)^(a&c)^(b0&c);
            uint32_t t2=s0+maj;
            hh=g;g=f;f=e;e=d+t1;d=c;c=b0;b0=a;a=t1+t2;
        }
        h[0]+=a;h[1]+=b0;h[2]+=c;h[3]+=d;h[4]+=e;h[5]+=f;h[6]+=g;h[7]+=hh;
    };
    const auto* bytes=static_cast<const unsigned char*>(data);
    size_t off=0;
    while(bytes&&length-off>=64){block(bytes+off);off+=64;}
    unsigned char tail[128]{};
    const size_t rem=bytes?(length-off):0;
    if(rem)memcpy(tail,bytes+off,rem);
    tail[rem]=0x80;
    const size_t totalBlocks=(rem<56)?64:128;
    const uint64_t bits=uint64_t(bytes?length:0)*8ull;
    for(int i=0;i<8;++i)tail[totalBlocks-8+i]=static_cast<unsigned char>((bits>>(56-i*8))&0xffu);
    block(tail);
    if(totalBlocks==128)block(tail+64);
    char out[65]{};
    for(int i=0;i<8;++i)snprintf(out+i*8,9,"%08x",unsigned(h[i]));
    return out;
}
inline ShaderContainerInfo inspectShaderContainer(const void* code,SIZE_T length) {
    ShaderContainerInfo result;if(!code||!length){result.kind="none";memcpy(result.magic,"none",5);return result;}
    const auto* bytes=static_cast<const unsigned char*>(code);
    {std::string m=sanitizeFourcc(bytes,size_t(std::min<SIZE_T>(length,4)));memcpy(result.magic,m.c_str(),m.size()+1);}
    if(length<4||memcmp(bytes,"DXBC",4)!=0){result.kind="unknown";return result;}
    result.digestKnown=length>=20;result.digestZero=result.digestKnown;
    if(result.digestKnown)for(size_t i=4;i<20;++i)if(bytes[i]){result.digestZero=false;break;}
    if(length<32){result.kind="malformed";result.malformed=true;return result;}
    const uint32_t total=read32(bytes+24),count=read32(bytes+28);
    result.totalBytes=total;result.partCount=count;
    if(total<32||total>length||count>(total-32)/4){result.kind="malformed";result.malformed=true;return result;}
    const size_t tableEnd=32+size_t(count)*4;
    bool hasDxil=false,bad=false;
    for(uint32_t i=0;i<count;++i) {
        const uint32_t offset=read32(bytes+32+size_t(i)*4);
        if(offset<tableEnd||offset>total-8){bad=true;continue;}
        const uint32_t size=read32(bytes+offset+4);
        if(size>total-offset-8){bad=true;continue;}
        if(i<32){if(!result.parts.empty())result.parts+=",";result.parts+=sanitizeFourcc(bytes+offset);}
        else if(i==32)result.parts+=",...";
        const auto* payload=bytes+offset+8;
        if(!memcmp(bytes+offset,"DXIL",4)) {
            hasDxil=true;
            if(size<24){bad=true;continue;}
            const uint32_t words=read32(payload+4);
            const uint64_t programBytes=uint64_t(words)*4;
            const uint32_t bitcodeOffset=read32(payload+16),bitcodeSize=read32(payload+20);
            if(programBytes<24||programBytes>size||bitcodeOffset>size-8||bitcodeSize>size-8-bitcodeOffset){bad=true;continue;}
            const uint32_t version=read32(payload);result.modelKind=(version>>16)&0xffff;
            result.modelMajor=(version>>4)&0xf;result.modelMinor=version&0xf;result.hasModel=true;
        } else if(!memcmp(bytes+offset,"VERS",4)) {   // DFCC_CompilerVersion, not the validator version
            if(size<4){bad=true;continue;} result.validatorMajor=read16(payload);result.validatorMinor=read16(payload+2);result.hasValidator=true;
        } else if(!memcmp(bytes+offset,"PSV0",4)) {
            if(size<4){bad=true;continue;} result.psvRuntimeBytes=read32(payload);result.hasPsv=true;
        } else if(!memcmp(bytes+offset,"SFI0",4)) {
            if(size<8){result.sfi0Malformed=true;bad=true;continue;}
            result.sfi0Flags=uint64_t(read32(payload))|(uint64_t(read32(payload+4))<<32);
            result.hasSfi0=true;
        }
    }
    result.malformed=bad;result.kind=bad?"malformed":hasDxil?"dxil":"dxbc";return result;
}
inline std::string shaderStageText(const char* stage,const void* code,SIZE_T length) {
    if(!code||!length)return "";
    const ShaderContainerInfo info=inspectShaderContainer(code,length);
    std::string text=fmt("%s:%s",stage?stage:"?",info.kind);
    if(info.malformed) {
        text+=std::string(" digest=")+(info.digestKnown?(info.digestZero?"zero":"set"):"unknown");
        if(!info.parts.empty())text+=fmt(" parts=%u[%s]",info.partCount,info.parts.c_str());
        if(info.sfi0Malformed)text+=" sfi0=malformed";
        else if(info.hasSfi0)text+=fmt(" sfi0=0x%llx(%s)",(unsigned long long)info.sfi0Flags,sfi0FlagsText(info.sfi0Flags).c_str());
        return text;
    }
    if(info.hasModel)text+=fmt(" sm%u.%u kind=%s",info.modelMajor,info.modelMinor,shaderKindName(info.modelKind));
    if(info.digestKnown)text+=std::string(" digest=")+(info.digestZero?"zero":"set");
    if(info.hasValidator)text+=fmt(" compiler=%u.%u",info.validatorMajor,info.validatorMinor);
    else if(info.hasPsv)text+=fmt(" validator=psv%u",info.psvRuntimeBytes);
    if(!info.parts.empty())text+=fmt(" parts=%u[%s]",info.partCount,info.parts.c_str());
    if(info.hasSfi0)text+=fmt(" sfi0=0x%llx(%s)",(unsigned long long)info.sfi0Flags,sfi0FlagsText(info.sfi0Flags).c_str());
    else if(!strcmp(info.kind,"dxil")||!strcmp(info.kind,"dxbc"))text+=" sfi0=none";
    return text;
}
inline std::string shaderText(const void* code,SIZE_T length,std::string* key=nullptr) {
    if(!code||!length){if(key)*key="none";return "bytecode=none";}
    auto bytes=static_cast<const unsigned char*>(code);
    uint64_t hash=fnv(code,size_t(std::min<SIZE_T>(length,16u<<20)));
    std::string kind="not-dxil";
    if(length>=8&&!memcmp(bytes,"DXIL",4)) kind=fmt("dxil version=%u.%u",bytes[4],bytes[5]);
    else if(length>=4&&!memcmp(bytes,"DXBC",4)) kind=dxbcHasDxilChunk(code,length)?"dxbc-container dxil-chunk=yes":"dxbc-container dxil-chunk=no";
    if(key)*key=fmt("%016llx",(unsigned long long)hash);
    return fmt("%s bytes=%llu hash=%016llx",kind.c_str(),(unsigned long long)size_t(length),(unsigned long long)hash);
}
inline std::string shaderKindText(const void* code,SIZE_T length) {
    if(!code||!length)return "none";
    auto bytes=static_cast<const unsigned char*>(code);
    if(length>=8&&!memcmp(bytes,"DXIL",4))return fmt("dxil version=%u.%u",bytes[4],bytes[5]);
    if(length>=4&&!memcmp(bytes,"DXBC",4))return dxbcHasDxilChunk(code,length)?"dxbc-container dxil-chunk=yes":"dxbc-container dxil-chunk=no";
    return "not-dxil";
}
inline std::string graphicsStateText(const D3D12_GRAPHICS_PIPELINE_STATE_DESC* d) {
    if(!d)return "desc=null";
    return fmt("topology=%d so_entries=%u so_strides=%u sample_mask=0x%08x depth=%d stencil=%d cull=%d fill=%d",
        int(d->PrimitiveTopologyType),d->StreamOutput.NumEntries,d->StreamOutput.NumStrides,d->SampleMask,
        d->DepthStencilState.DepthEnable,d->DepthStencilState.StencilEnable,
        int(d->RasterizerState.CullMode),int(d->RasterizerState.FillMode));
}

// ---- opt-in call trace (LocalState\d3d12trace.txt, read once at the first
// adopt; default off, so a run without the file logs exactly what it did
// before). The ring keeps the last kTraceRing hooked calls by slot name and
// hr; a call still in flight stays "pending". flushTrace() runs from the fault
// handler, so the last entry is the call the fault came from.
constexpr size_t kTraceRing=64;      // the newest calls, by sequence number
constexpr size_t kTraceInFlight=32;  // calls begun and not yet returned (kept until they end)
// Result states of a traced call.
enum TraceState : int { TracePending=0, TraceHr=1, TraceVoid=2 };
struct TraceEntry { uint64_t seq=0; const char* name=nullptr; long hr=0; int state=TracePending; char detail[512]{}; };
// Memory ordering: every access to the ring, the in-flight list and the sequence
// counter holds traceMutex, so an entry is always read and written whole. A
// ticket is the call's sequence number; an end is applied only to the ring entry
// that still carries that number, so a newer call that reused the slot is never
// overwritten. Pending calls stay in the in-flight list until they end.
inline std::mutex traceMutex;
inline uint64_t traceNextSeq=1;
inline TraceEntry traceRing[kTraceRing];
inline TraceEntry traceInFlight[kTraceInFlight];
inline std::atomic<bool> traceOn{false};
inline std::atomic<bool> traceChecked{false};
inline bool (*set_trace_requested)()=nullptr;
// Returns the ticket (0 when the trace is off).
inline uint64_t traceBegin(const char* name) {
    if(!traceOn.load(std::memory_order_acquire)) return 0;
    std::lock_guard<std::mutex> lock(traceMutex);
    uint64_t seq=traceNextSeq++;
    traceRing[seq%kTraceRing]=TraceEntry{seq,name,0,TracePending};
    for(auto& f:traceInFlight) if(f.seq==0) {f=TraceEntry{seq,name,0,TracePending};break;}
    return seq;
}
inline void traceFinish(uint64_t ticket,int state,long hr) {
    if(!ticket) return;
    std::lock_guard<std::mutex> lock(traceMutex);
    TraceEntry& e=traceRing[ticket%kTraceRing];
    if(e.seq==ticket) {e.state=state;e.hr=hr;}   // overwritten by a newer call: drop the update
    for(auto& f:traceInFlight) if(f.seq==ticket) {f.seq=0;break;}
}
inline void traceEnd(uint64_t ticket,HRESULT hr) { traceFinish(ticket,TraceHr,long(hr)); }
// A void call has no HRESULT: the entry records "void", not a made-up hr.
inline void traceEndVoid(uint64_t ticket) { traceFinish(ticket,TraceVoid,0); }
// Runs from the fault handler. The faulting call is not inside traceMutex, so a
// try-lock only fails if another guest thread is mid-update; then it says so.
inline void flushTrace() {
    if(!traceOn.load(std::memory_order_acquire)) return;
    std::unique_lock<std::mutex> lock(traceMutex,std::try_to_lock);
    if(!lock.owns_lock()) {emit("trace: busy, not flushed");return;}
    for(const auto& f:traceInFlight)
        if(f.seq) emit(fmt("trace in-flight #%llu %s pending",(unsigned long long)f.seq,f.name?f.name:"?"));
    uint64_t first=traceNextSeq>kTraceRing?traceNextSeq-kTraceRing:1;
    emit(fmt("trace: last %llu hooked calls, oldest first",(unsigned long long)(traceNextSeq-first)));
    for(uint64_t s=first;s<traceNextSeq;++s) {
        const TraceEntry& e=traceRing[s%kTraceRing];
        if(e.seq!=s) continue;
        if(e.detail[0]) emit(fmt("trace #%llu pso %s",(unsigned long long)s,e.detail));
        else {
            const char* result=e.state==TracePending?"pending":e.state==TraceVoid?"void":nullptr;
            emit(fmt("trace #%llu %s %s",(unsigned long long)s,e.name?e.name:"?",result?result:hex(HRESULT(e.hr)).c_str()));
        }
    }
}

// nameStr is the name the trace records: a string literal, never a stringified
// template parameter (that stringifies the parameter's token, e.g. "Slot").
#define D3D12_DIAG_HOOK_AS(Type,slot,nameStr) auto call=reinterpret_cast<Type>(original(self,slot));if(!call)return E_FAIL; const uint64_t traceAt=traceBegin(nameStr);
#define D3D12_DIAG_HOOK(Type,slot) D3D12_DIAG_HOOK_AS(Type,slot,#slot)
// The same for a void call: the hook cannot return E_FAIL from a void function.
#define D3D12_DIAG_HOOK_VOID_AS(Type,slot,nameStr) auto call=reinterpret_cast<Type>(original(self,slot));if(!call)return; const uint64_t traceAt=traceBegin(nameStr);
#define D3D12_DIAG_HOOK_VOID(Type,slot) D3D12_DIAG_HOOK_VOID_AS(Type,slot,#slot)
#define D3D12_DIAG_FAILED(name,key,text) do{if(FAILED(hr))report(false,std::string(name)+" "+hex(hr)+" "+(key),std::string(name)+" hr="+hex(hr)+" "+(text));}while(0)

using DevicePtr=void*;
inline void adoptQueue(ID3D12CommandQueue* queue);
inline void adoptList(ID3D12GraphicsCommandList* list);
inline void adoptFence(ID3D12Fence* fence);
inline void adoptAllocator(ID3D12CommandAllocator* allocator);
inline void adoptResource(ID3D12Resource* resource);
static HRESULT STDMETHODCALLTYPE createCommandQueue(DevicePtr self,const D3D12_COMMAND_QUEUE_DESC* d,REFIID id,void** out) {
    using Fn=HRESULT(STDMETHODCALLTYPE*)(DevicePtr,const D3D12_COMMAND_QUEUE_DESC*,REFIID,void**);
    D3D12_DIAG_HOOK(Fn,CreateCommandQueue)HRESULT hr=call(self,d,id,out); traceEnd(traceAt,hr);
    if(SUCCEEDED(hr)&&out&&*out)adoptQueue(static_cast<ID3D12CommandQueue*>(*out));
    if(d)D3D12_DIAG_FAILED("CreateCommandQueue",fmt("%d/%d/%d/%d",int(d->Type),int(d->Priority),int(d->Flags),int(d->NodeMask)),
        fmt("type=%d priority=%d flags=0x%x node=%u",int(d->Type),d->Priority,d->Flags,d->NodeMask));
    else D3D12_DIAG_FAILED("CreateCommandQueue","null","desc=null");
    return hr;
}
static HRESULT STDMETHODCALLTYPE createCommandAllocator(DevicePtr self,D3D12_COMMAND_LIST_TYPE type,REFIID id,void** out) {
    using Fn=HRESULT(STDMETHODCALLTYPE*)(DevicePtr,D3D12_COMMAND_LIST_TYPE,REFIID,void**);
    D3D12_DIAG_HOOK(Fn,CreateCommandAllocator)HRESULT hr=call(self,type,id,out); traceEnd(traceAt,hr);
    if(SUCCEEDED(hr)&&out&&*out)adoptAllocator(static_cast<ID3D12CommandAllocator*>(*out));
    D3D12_DIAG_FAILED("CreateCommandAllocator",fmt("%d",int(type)),fmt("type=%d",int(type)));
    return hr;
}
static HRESULT STDMETHODCALLTYPE createCommandList(DevicePtr self,UINT node,D3D12_COMMAND_LIST_TYPE type,ID3D12CommandAllocator* allocator,
        ID3D12PipelineState* state,REFIID id,void** out) {
    using Fn=HRESULT(STDMETHODCALLTYPE*)(DevicePtr,UINT,D3D12_COMMAND_LIST_TYPE,ID3D12CommandAllocator*,ID3D12PipelineState*,REFIID,void**);
    D3D12_DIAG_HOOK(Fn,CreateCommandList)HRESULT hr=call(self,node,type,allocator,state,id,out); traceEnd(traceAt,hr);
    if(SUCCEEDED(hr)&&out&&*out)adoptList(static_cast<ID3D12GraphicsCommandList*>(*out));
    D3D12_DIAG_FAILED("CreateCommandList",fmt("%d/%d/%d/%d",int(type),node,allocator!=nullptr,state!=nullptr),
        fmt("type=%d node=%u allocator=%d state=%d",int(type),node,allocator!=nullptr,state!=nullptr));
    return hr;
}
// ---- opt-in PSO description (same switch as the call trace). Logged BEFORE the
// call, so a fault inside the driver still leaves the description in the log.
// The digest field is reported as set/null; container=valid means the DXBC
// header, chunk table and DXIL chunk are structurally in bounds (not checksum validation).
constexpr size_t kMaxPsoLines=64;
inline std::atomic<size_t> psoLines{0};
inline void tracePso(const std::string& text) {
    if(!traceOn.load(std::memory_order_acquire)||psoLines.fetch_add(1)>=kMaxPsoLines) return;
    {
        std::lock_guard<std::mutex> lock(traceMutex);
        uint64_t seq=traceNextSeq++;
        TraceEntry& e=traceRing[seq%kTraceRing];
        e=TraceEntry{seq,"PSO",0,TraceVoid};
        std::snprintf(e.detail,sizeof e.detail,"%s",text.c_str());
    }
    emit("pso "+text);
}
inline void tracePsoShaders(const std::string& text) {
    if(!traceOn.load(std::memory_order_acquire)||psoLines.fetch_add(1)>=kMaxPsoLines) return;
    {
        std::lock_guard<std::mutex> lock(traceMutex);
        uint64_t seq=traceNextSeq++;TraceEntry& e=traceRing[seq%kTraceRing];
        e=TraceEntry{seq,"PSO",0,TraceVoid};std::snprintf(e.detail,sizeof e.detail,"%s",text.c_str());
    }
    emit(text);
}
constexpr size_t kDefaultShaderDumpPsoCap=8;
constexpr size_t kDefaultShaderDumpBlobCap=16;
constexpr size_t kMaxShaderDumpBlobBytes=4u<<20;
inline std::atomic<bool> shaderDumpOptIn{false};
inline std::atomic<size_t> shaderDumpPsoCap{kDefaultShaderDumpPsoCap};
inline std::atomic<size_t> shaderDumpBlobCap{kDefaultShaderDumpBlobCap};
inline std::atomic<size_t> shaderDumpMaxBytes{kMaxShaderDumpBlobBytes};
inline bool (*set_shader_dump_requested)()=nullptr;
using ShaderDumpWriter=bool(*)(const char* filename,const void* data,size_t bytes,std::string* outPath);
inline ShaderDumpWriter writeShaderDump=nullptr;
inline std::string shaderDumpDir;
inline std::mutex shaderDumpMutex;
inline std::set<std::string> shaderDumpPsoSeen;
inline std::map<std::string,std::string> shaderDumpBlobPaths;
inline size_t shaderDumpPsoCount=0;
inline size_t shaderDumpBlobCount=0;
inline bool shaderDumpPsoCapped=false;
inline bool isShaderDumpEnabled() {
    return (traceOn.load(std::memory_order_acquire)||shaderDumpOptIn.load(std::memory_order_acquire))
        &&shaderDumpPsoCap.load(std::memory_order_acquire)>0
        &&shaderDumpBlobCap.load(std::memory_order_acquire)>0;
}
inline void resetShaderDumpState() {
    std::lock_guard<std::mutex> lock(shaderDumpMutex);
    shaderDumpPsoSeen.clear();
    shaderDumpBlobPaths.clear();
    shaderDumpPsoCount=0;
    shaderDumpBlobCount=0;
    shaderDumpPsoCapped=false;
}
inline bool defaultWriteShaderDump(const char* filename,const void* data,size_t bytes,std::string* outPath) {
    if(!filename||!*filename||!data||!bytes)return false;
    std::string dir=shaderDumpDir;
    if(dir.empty()) {
        wchar_t envBuf[1024]{};
        DWORD n=GetEnvironmentVariableW(L"D3D12_DIAG_DUMP_DIR",envBuf,1024);
        if(n>0&&n<1024) {
            int need=WideCharToMultiByte(CP_UTF8,0,envBuf,int(n),nullptr,0,nullptr,nullptr);
            if(need>0){dir.resize(size_t(need));WideCharToMultiByte(CP_UTF8,0,envBuf,int(n),&dir[0],need,nullptr,nullptr);}
        }
    }
    while(!dir.empty()&&(dir.back()=='/'||dir.back()=='\\'))dir.pop_back();
    if(dir.empty())return false;
    auto widen=[](const std::string& s)->std::wstring {
        if(s.empty())return {};
        int n=MultiByteToWideChar(CP_UTF8,0,s.data(),int(s.size()),nullptr,0);
        if(n<=0)return {};
        std::wstring w(size_t(n),L'\0');
        MultiByteToWideChar(CP_UTF8,0,s.data(),int(s.size()),&w[0],n);
        return w;
    };
    const std::wstring wdir=widen(dir);
    if(wdir.empty())return false;
    CreateDirectoryW(wdir.c_str(),nullptr);
    const std::string path=dir+"\\"+filename;
    const std::wstring wpath=widen(path);
    if(wpath.empty())return false;
    FILE* file=_wfopen(wpath.c_str(),L"wb");
    if(!file){if(outPath)*outPath=path;return false;}
    bool ok=fwrite(data,1,bytes,file)==bytes;
    ok=fclose(file)==0&&ok;
    if(ok&&outPath)*outPath=path;
    return ok;
}
struct ShaderStageInput {const char* upper;const char* lower;D3D12_SHADER_BYTECODE bc;};
inline void dumpFailedShaderStages(const std::vector<ShaderStageInput>& inputs,HRESULT hr) {
    if(inputs.empty()||!isShaderDumpEnabled())return;
    {
        std::lock_guard<std::mutex> lock(shaderDumpMutex);
        const size_t psoCap=shaderDumpPsoCap.load(std::memory_order_acquire);
        if(shaderDumpPsoCount>=psoCap&&shaderDumpPsoCapped)return;
    }
    const size_t maxBytes=shaderDumpMaxBytes.load(std::memory_order_acquire);
    const size_t hashLimit=std::max<size_t>(maxBytes,16u<<20);
    struct StageMeta{
        const char* upper;const char* lower;const void* data;size_t bytes;
        std::string sha256;ShaderContainerInfo info;
    };
    std::vector<StageMeta> stages;
    std::string psoKey;
    for(const auto& in:inputs) {
        if(!in.bc.pShaderBytecode||!in.bc.BytecodeLength)continue;
        const size_t len=size_t(in.bc.BytecodeLength);
        std::string sha=len<=hashLimit?sha256Hex(in.bc.pShaderBytecode,len):("oversized-"+u64((unsigned long long)len));
        ShaderContainerInfo info=inspectShaderContainer(in.bc.pShaderBytecode,SIZE_T(std::min<size_t>(len,hashLimit)));
        if(!psoKey.empty())psoKey+="|";
        psoKey+=std::string(in.lower)+":"+sha+":"+u64((unsigned long long)len);
        stages.push_back({in.upper,in.lower,in.bc.pShaderBytecode,len,std::move(sha),std::move(info)});
    }
    if(stages.empty())return;
    size_t psoIdx=0;
    {
        std::lock_guard<std::mutex> lock(shaderDumpMutex);
        if(shaderDumpPsoSeen.count(psoKey))return;
        const size_t psoCap=shaderDumpPsoCap.load(std::memory_order_acquire);
        if(shaderDumpPsoCount>=psoCap) {
            if(!shaderDumpPsoCapped){shaderDumpPsoCapped=true;emit("pso-shader-dump further PSO dumps suppressed (cap reached)");}
            return;
        }
        shaderDumpPsoSeen.insert(psoKey);
        psoIdx=shaderDumpPsoCount++;
    }
    for(const auto& st:stages) {
        std::string status,path="none";
        {
            std::lock_guard<std::mutex> lock(shaderDumpMutex);
            const size_t blobCap=shaderDumpBlobCap.load(std::memory_order_acquire);
            const std::string blobKey=std::string(st.lower)+"/"+st.sha256+"/"+u64((unsigned long long)st.bytes);
            if(st.bytes>maxBytes) {
                status="skipped(oversized)";
            } else if(auto it=shaderDumpBlobPaths.find(blobKey);it!=shaderDumpBlobPaths.end()) {
                status="cached";path=it->second;
            } else if(shaderDumpBlobCount>=blobCap) {
                status="skipped(blob-cap)";
            } else {
                const char* ext=!strcmp(st.info.kind,"dxil")?"dxil":!strcmp(st.info.kind,"dxbc")?"dxbc":"bin";
                const std::string shortSha=st.sha256.size()>=16?st.sha256.substr(0,16):st.sha256;
                const std::string filename=fmt("pso%02zu_%s_%s.%s",psoIdx,st.lower,shortSha.c_str(),ext);
                std::string writtenPath;
                ShaderDumpWriter writer=writeShaderDump?writeShaderDump:&defaultWriteShaderDump;
                if(writer(filename.c_str(),st.data,st.bytes,&writtenPath)) {
                    if(writtenPath.empty())writtenPath=filename;
                    shaderDumpBlobPaths[blobKey]=writtenPath;
                    ++shaderDumpBlobCount;
                    status="dumped";path=std::move(writtenPath);
                } else {
                    status=writtenPath.empty()?"skipped(no-writer)":"write-failed";
                }
            }
        }
        std::string summary=std::string("magic=")+(st.info.magic[0]?st.info.magic:"?")+" parts="+u64(st.info.partCount)+"["+st.info.parts+"]";
        if(st.info.hasModel)summary+=fmt(" sm=%u.%u kind=%s",st.info.modelMajor,st.info.modelMinor,shaderKindName(st.info.modelKind));
        if(st.info.digestKnown)summary+=std::string(" digest=")+(st.info.digestZero?"zero":"set");
        if(st.info.hasValidator)summary+=fmt(" compiler=%u.%u",st.info.validatorMajor,st.info.validatorMinor);
        else if(st.info.hasPsv)summary+=fmt(" validator=psv%u",st.info.psvRuntimeBytes);
        if(st.info.sfi0Malformed)summary+=" sfi0=malformed";
        else if(st.info.hasSfi0)summary+=" sfi0="+fmt("0x%llx",(unsigned long long)st.info.sfi0Flags)+"("+sfi0FlagsText(st.info.sfi0Flags)+")";
        else summary+=" sfi0=none";
        if(st.info.malformed)summary+=" malformed=1";
        std::string line="pso-shader-dump pso="+u64((unsigned long long)psoIdx)+" hr="+hex(hr)+" stage="+st.upper+
            " dump="+status+" path="+path+" bytes="+u64((unsigned long long)st.bytes)+" sha256="+st.sha256+" "+summary;
        emit(line);
    }
}
inline void dumpFailedGraphicsShaders(const D3D12_GRAPHICS_PIPELINE_STATE_DESC* d,HRESULT hr) {
    if(!d||!isShaderDumpEnabled())return;
    std::vector<ShaderStageInput> inputs;
    if(d->VS.pShaderBytecode&&d->VS.BytecodeLength)inputs.push_back({"VS","vs",d->VS});
    if(d->PS.pShaderBytecode&&d->PS.BytecodeLength)inputs.push_back({"PS","ps",d->PS});
    if(d->DS.pShaderBytecode&&d->DS.BytecodeLength)inputs.push_back({"DS","ds",d->DS});
    if(d->HS.pShaderBytecode&&d->HS.BytecodeLength)inputs.push_back({"HS","hs",d->HS});
    if(d->GS.pShaderBytecode&&d->GS.BytecodeLength)inputs.push_back({"GS","gs",d->GS});
    dumpFailedShaderStages(inputs,hr);
}
inline const char* dxilContainerState(const unsigned char* bytes,size_t length) {
    if(length<4||memcmp(bytes,"DXBC",4)!=0) return "not-dxbc";
    if(length<32) return "invalid";
    uint32_t total=0,chunks=0;
    memcpy(&total,bytes+24,sizeof total);memcpy(&chunks,bytes+28,sizeof chunks);
    if(total<32||total>length||chunks>(total-32)/4) return "invalid";
    bool hasDxil=false;
    for(uint32_t i=0;i<chunks;++i) {
        uint32_t offset=0;memcpy(&offset,bytes+32+size_t(i)*4,sizeof offset);
        if(offset<32+size_t(chunks)*4||offset>total||total-offset<8) return "invalid";
        uint32_t chunkBytes=0;memcpy(&chunkBytes,bytes+offset+4,sizeof chunkBytes);
        if(chunkBytes>total-offset-8) return "invalid";
        if(memcmp(bytes+offset,"DXIL",4)==0) {
            if(chunkBytes<8) return "invalid";
            hasDxil=true;
        }
    }
    return hasDxil?"valid":"not-dxil";
}
inline bool copyDxbcWithZeroedDigest(const D3D12_SHADER_BYTECODE& input,std::vector<unsigned char>& storage,D3D12_SHADER_BYTECODE& output) {
    if(!input.pShaderBytecode||input.BytecodeLength<20||input.BytecodeLength>(16u<<20))return false;
    const auto* bytes=static_cast<const unsigned char*>(input.pShaderBytecode);
    if(memcmp(bytes,"DXBC",4)!=0||strcmp(dxilContainerState(bytes,size_t(input.BytecodeLength)),"valid")!=0)return false;
    bool set=false;for(size_t i=4;i<20;++i)if(bytes[i]){set=true;break;}
    if(!set)return false;
    storage.assign(bytes,bytes+size_t(input.BytecodeLength));memset(storage.data()+4,0,16);
    output={storage.data(),input.BytecodeLength};return true;
}
inline std::string containerText(const void* code,SIZE_T length) {
    if(!code||!length) return "none";
    auto bytes=static_cast<const unsigned char*>(code);
    if(length<4||memcmp(bytes,"DXBC",4)!=0) return fmt("not-dxbc bytes=%llu",(unsigned long long)length);
    bool nullDigest=true;
    if(length>=20) for(int i=4;i<20;++i) if(bytes[i]) nullDigest=false;
    return fmt("dxbc bytes=%llu digest=%s container=%s hash=%016llx",(unsigned long long)length,
        length<20?"unavailable":nullDigest?"null(unsigned)":"set",dxilContainerState(bytes,size_t(length)),
        (unsigned long long)fnv(code,size_t(std::min<SIZE_T>(length,16u<<20))));
}
inline std::string bytecodeText(const D3D12_SHADER_BYTECODE& b) {
    return containerText(b.pShaderBytecode,b.BytecodeLength);
}
inline std::string inputLayoutText(const D3D12_INPUT_LAYOUT_DESC& l) {
    std::string text=fmt("inputs=%u[",l.NumElements);
    for(UINT i=0;i<l.NumElements&&i<8;++i) {
        const auto& e=l.pInputElementDescs[i];
        text+=fmt("%s%s:%s",i?" ":"",e.SemanticName?e.SemanticName:"?",formatText(e.Format).c_str());
    }
    return text+"]";
}
inline std::string rtvText(const D3D12_RT_FORMAT_ARRAY& r) {
    std::string text=fmt("rtv=%u[",r.NumRenderTargets);
    for(UINT i=0;i<r.NumRenderTargets&&i<8;++i) text+=fmt("%s%s",i?" ":"",formatText(r.RTFormats[i]).c_str());
    return text+"]";
}
inline const char* rootParameterName(D3D12_ROOT_PARAMETER_TYPE type) {
    switch(type) {
    case D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE:return "DESCRIPTOR_TABLE";
    case D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS:return "32BIT_CONSTANTS";
    case D3D12_ROOT_PARAMETER_TYPE_CBV:return "CBV";
    case D3D12_ROOT_PARAMETER_TYPE_SRV:return "SRV";
    case D3D12_ROOT_PARAMETER_TYPE_UAV:return "UAV";
    default:return "UNKNOWN";
    }
}
inline std::string rootParametersText(const D3D12_ROOT_SIGNATURE_DESC* desc) {
    if(!desc)return "params=unavailable";
    std::string text=fmt("params=%u[",desc->NumParameters);
    for(UINT i=0;i<desc->NumParameters&&i<16;++i) {
        if(i)text+=" ";
        const D3D12_ROOT_PARAMETER& p=desc->pParameters[i];
        text+=rootParameterName(p.ParameterType);
        if(p.ParameterType==D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE)text+=fmt("(ranges=%u)",p.DescriptorTable.NumDescriptorRanges);
    }
    if(desc->NumParameters>16)text+=" ...";
    return text+"]";
}
inline std::string rootParametersText(const D3D12_ROOT_SIGNATURE_DESC1* desc) {
    if(!desc)return "params=unavailable";
    std::string text=fmt("params=%u[",desc->NumParameters);
    for(UINT i=0;i<desc->NumParameters&&i<16;++i) {
        const auto& p=desc->pParameters[i];text+=fmt("%s%s",i?" ":"",rootParameterName(p.ParameterType));
        if(p.ParameterType==D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE) {
            text+=fmt("(ranges=%u[",p.DescriptorTable.NumDescriptorRanges);
            for(UINT j=0;j<p.DescriptorTable.NumDescriptorRanges&&j<8;++j) {const auto& r=p.DescriptorTable.pDescriptorRanges[j];
                text+=fmt("%s%s:%u reg=%u space=%u flags=0x%x",j?" ":"",r.RangeType==D3D12_DESCRIPTOR_RANGE_TYPE_SRV?"SRV":r.RangeType==D3D12_DESCRIPTOR_RANGE_TYPE_UAV?"UAV":r.RangeType==D3D12_DESCRIPTOR_RANGE_TYPE_CBV?"CBV":"SAMPLER",r.NumDescriptors,r.BaseShaderRegister,r.RegisterSpace,unsigned(r.Flags));}
            if(p.DescriptorTable.NumDescriptorRanges>8)text+=" ...";
            text+="])";
        }
    }
    if(desc->NumParameters>16)text+=" ...";
    return text+"]";
}
#if defined(D3D12_SDK_VERSION) && D3D12_SDK_VERSION >= 618
static_assert(std::is_same_v<decltype(D3D12_ROOT_SIGNATURE_DESC2::pParameters),decltype(D3D12_ROOT_SIGNATURE_DESC1::pParameters)> &&
    offsetof(D3D12_ROOT_SIGNATURE_DESC2,NumParameters)==offsetof(D3D12_ROOT_SIGNATURE_DESC1,NumParameters) &&
    offsetof(D3D12_ROOT_SIGNATURE_DESC2,pParameters)==offsetof(D3D12_ROOT_SIGNATURE_DESC1,pParameters) &&
    sizeof(D3D12_ROOT_SIGNATURE_DESC2)==sizeof(D3D12_ROOT_SIGNATURE_DESC1),"1.2 root parameters must match 1.1 layout");
inline std::string rootParametersText(const D3D12_ROOT_SIGNATURE_DESC2* desc) {
    if(!desc)return "params=unavailable";
    D3D12_ROOT_SIGNATURE_DESC1 parameters{};parameters.NumParameters=desc->NumParameters;parameters.pParameters=desc->pParameters;
    return rootParametersText(&parameters);
}
#endif
inline std::string rootParametersText(const D3D12_VERSIONED_ROOT_SIGNATURE_DESC* desc) {
    if(!desc)return "params=unavailable";
    switch(desc->Version) {
    case D3D_ROOT_SIGNATURE_VERSION_1_0:return rootParametersText(&desc->Desc_1_0);
    case D3D_ROOT_SIGNATURE_VERSION_1_1:return rootParametersText(&desc->Desc_1_1);
#if defined(D3D12_SDK_VERSION) && D3D12_SDK_VERSION >= 618
    case D3D_ROOT_SIGNATURE_VERSION_1_2:return rootParametersText(&desc->Desc_1_2);
#endif
    default:return fmt("version=%u params=unsupported-version",unsigned(desc->Version));
    }
}
using RootSignatureDescriber=std::string(*)(const void*,SIZE_T);
inline std::string describeRootSignature(const void* blob,SIZE_T length) {
    using Fn=HRESULT(WINAPI*)(LPCVOID,SIZE_T,REFIID,void**);
    HMODULE module=GetModuleHandleW(L"d3d12.dll");auto fn=module?reinterpret_cast<Fn>(GetProcAddress(module,"D3D12CreateVersionedRootSignatureDeserializer")):nullptr;
    if(fn) {ID3D12VersionedRootSignatureDeserializer* d=nullptr;
        if(SUCCEEDED(fn(blob,length,__uuidof(ID3D12VersionedRootSignatureDeserializer),reinterpret_cast<void**>(&d)))&&d) {
            std::string text=rootParametersText(d->GetUnconvertedRootSignatureDesc());d->Release();if(text!="params=deserialize-failed")return text;}}
    ID3D12RootSignatureDeserializer* d=nullptr;
    if(FAILED(D3D12CreateRootSignatureDeserializer(blob,length,__uuidof(ID3D12RootSignatureDeserializer),reinterpret_cast<void**>(&d)))||!d)return "params=deserialize-failed";
    std::string text=rootParametersText(d->GetRootSignatureDesc());d->Release();return text;
}
inline RootSignatureDescriber rootSignatureDescriber=&describeRootSignature;
constexpr size_t kMaxRootSignatures=64;
struct RootSignatureEntry {const void* signature=nullptr;std::string parameters;};
inline RootSignatureEntry rootSignatures[kMaxRootSignatures];
inline size_t rootSignatureNext=0;
inline std::mutex rootSignatureMutex;
inline void rememberRootSignature(const void* signature,const void* blob,SIZE_T length) {
    if(!signature||!traceOn.load(std::memory_order_acquire)||!rootSignatureDescriber)return;
    std::string parameters=rootSignatureDescriber(blob,length);
    std::lock_guard<std::mutex> lock(rootSignatureMutex);
    for(auto& entry:rootSignatures)if(entry.signature==signature){entry.parameters=std::move(parameters);return;}
    RootSignatureEntry& entry=rootSignatures[rootSignatureNext++%kMaxRootSignatures];
    entry.signature=signature;entry.parameters=std::move(parameters);
}
inline std::string rootSignatureText(const void* signature) {
    if(!signature)return "null";
    std::lock_guard<std::mutex> lock(rootSignatureMutex);
    for(const auto& entry:rootSignatures)if(entry.signature==signature)return "set "+entry.parameters;
    return "set params=unavailable";
}
// Stream entries that matter for a description: shaders, input layout, formats.
// Payloads are read with memcpy (the walker hands over unaligned pointers).
inline void describeStreamEntry(int type,const unsigned char* payload,size_t size,void* ctx) {
    auto* text=static_cast<std::string*>(ctx);
    switch(type) {
    case 0: {
        ID3D12RootSignature* root=nullptr;memcpy(&root,payload,sizeof root);
        *text+=" rootsig="+rootSignatureText(root);
        break;
    }
    case 1: case 2: case 6: {
        D3D12_SHADER_BYTECODE b{};memcpy(&b,payload,sizeof b);
        *text+=fmt(" %s:%s",type==1?"VS":type==2?"PS":"CS",bytecodeText(b).c_str());
        break;
    }
    case 12: {
        D3D12_INPUT_LAYOUT_DESC l{};memcpy(&l,payload,sizeof l);
        *text+=" "+inputLayoutText(l);
        break;
    }
    case 15: {
        D3D12_RT_FORMAT_ARRAY r{};memcpy(&r,payload,sizeof r);
        *text+=" "+rtvText(r);
        break;
    }
    case 16: {
        DXGI_FORMAT f{};memcpy(&f,payload,sizeof f);
        *text+=" dsv="+formatText(f);
        break;
    }
    case 29: {
#if defined(D3D12_SDK_VERSION) && D3D12_SDK_VERSION >= 618
        D3D12_SERIALIZED_ROOT_SIGNATURE_DESC d{};memcpy(&d,payload,sizeof d);
        *text+=" rootsig="+(rootSignatureDescriber?rootSignatureDescriber(d.pSerializedBlob,d.SerializedBlobSizeInBytes):"params=unavailable");
#else
        *text+=" rootsig=serialized params=unavailable";
#endif
        break;
    }
    default: break;
    }
    (void)size;
}
inline void traceStreamEntry(int type,const unsigned char* payload,size_t size,void*) {
    std::string text;
    describeStreamEntry(type,payload,size,&text);
    if(!text.empty()) tracePso("stream"+text);
}
inline void traceGraphicsDesc(const D3D12_GRAPHICS_PIPELINE_STATE_DESC& d) {
    tracePso("v0 VS:"+bytecodeText(d.VS));
    tracePso("v0 PS:"+bytecodeText(d.PS));
    tracePso(fmt("v0 %s dsv=%s samples=%u rootsig=%s %s",
        rtvText({{d.RTVFormats[0],d.RTVFormats[1],d.RTVFormats[2],d.RTVFormats[3],d.RTVFormats[4],d.RTVFormats[5],d.RTVFormats[6],d.RTVFormats[7]},d.NumRenderTargets}).c_str(),
        formatText(d.DSVFormat).c_str(),d.SampleDesc.Count,rootSignatureText(d.pRootSignature).c_str(),inputLayoutText(d.InputLayout).c_str()));
}
inline D3D12_BLEND_DESC defaultBlendDesc() {
    D3D12_BLEND_DESC d{};d.AlphaToCoverageEnable=FALSE;d.IndependentBlendEnable=FALSE;
    for(auto& r:d.RenderTarget) {r.BlendEnable=FALSE;r.LogicOpEnable=FALSE;r.SrcBlend=D3D12_BLEND_ONE;r.DestBlend=D3D12_BLEND_ZERO;
        r.BlendOp=D3D12_BLEND_OP_ADD;r.SrcBlendAlpha=D3D12_BLEND_ONE;r.DestBlendAlpha=D3D12_BLEND_ZERO;
        r.BlendOpAlpha=D3D12_BLEND_OP_ADD;r.LogicOp=D3D12_LOGIC_OP_NOOP;r.RenderTargetWriteMask=D3D12_COLOR_WRITE_ENABLE_ALL;}
    return d;
}
constexpr size_t kMaxPsoProbeCalls=192;
inline std::atomic<size_t> psoProbeCalls{0};
inline std::atomic<bool> psoProbeCapped{false};
inline bool beginPsoProbeCall() {
    const size_t n=psoProbeCalls.fetch_add(1);
    if(n<kMaxPsoProbeCalls)return true;
    if(!psoProbeCapped.exchange(true))emit("pso-probe further retries suppressed (cap reached)");
    return false;
}
inline void releasePsoProbeOutput(void* output) {
    if(output)reinterpret_cast<IUnknown*>(output)->Release();
}
using GraphicsPipelineCall=HRESULT(STDMETHODCALLTYPE*)(DevicePtr,const D3D12_GRAPHICS_PIPELINE_STATE_DESC*,REFIID,void**);
inline void probeGraphicsPipelineState(DevicePtr self,GraphicsPipelineCall call,const D3D12_GRAPHICS_PIPELINE_STATE_DESC* d,REFIID id) {
    if(!traceOn.load(std::memory_order_acquire)||!d)return;
    auto run=[&](const char* name,const D3D12_GRAPHICS_PIPELINE_STATE_DESC& variant) {
        if(!beginPsoProbeCall())return;
        void* probeOut=nullptr;HRESULT retry=call(self,&variant,id,&probeOut);if(SUCCEEDED(retry))releasePsoProbeOutput(probeOut);
        emit(fmt("pso-probe by-struct %s hr=%s",name,hex(retry).c_str()));
    };
    std::vector<unsigned char> vsStorage,psStorage;D3D12_SHADER_BYTECODE shader{};D3D12_GRAPHICS_PIPELINE_STATE_DESC variant=*d;
    if(copyDxbcWithZeroedDigest(d->VS,vsStorage,shader)){variant.VS=shader;run("vs-dxbc-digest-zero",variant);}
    if(copyDxbcWithZeroedDigest(d->PS,psStorage,shader)){variant=*d;variant.PS=shader;run("ps-dxbc-digest-zero",variant);}
    if(d->InputLayout.NumElements) {variant=*d;variant.InputLayout={nullptr,0};run("input-layout-empty",variant);}
    if(d->DSVFormat!=DXGI_FORMAT_UNKNOWN&&d->DSVFormat!=DXGI_FORMAT_D32_FLOAT) {variant=*d;variant.DSVFormat=DXGI_FORMAT_D32_FLOAT;run("dsv-format-d32",variant);}
    if(d->DSVFormat!=DXGI_FORMAT_UNKNOWN&&!d->DepthStencilState.DepthEnable&&!d->DepthStencilState.StencilEnable) {variant=*d;variant.DSVFormat=DXGI_FORMAT_UNKNOWN;run("dsv-format-unknown",variant);}
    if(d->NumRenderTargets&&d->RTVFormats[0]!=DXGI_FORMAT_R8G8B8A8_UNORM) {variant=*d;variant.RTVFormats[0]=DXGI_FORMAT_R8G8B8A8_UNORM;run("rtv-format-r8g8b8a8",variant);}
    const D3D12_BLEND_DESC blendDefault=defaultBlendDesc();
    if(memcmp(&d->BlendState,&blendDefault,sizeof blendDefault)!=0) {variant=*d;variant.BlendState=blendDefault;run("blend-default",variant);}
    if(d->DepthStencilState.DepthEnable) {variant=*d;variant.DepthStencilState.DepthEnable=FALSE;run("depth-disabled",variant);}
    if(d->SampleDesc.Count!=1||d->SampleDesc.Quality!=0) {variant=*d;variant.SampleDesc.Count=1;variant.SampleDesc.Quality=0;run("sample-count-1",variant);}
    if(d->SampleMask==0) {variant=*d;variant.SampleMask=0xFFFFFFFFu;run("sample-mask-all",variant);}
    if(d->PrimitiveTopologyType==D3D12_PRIMITIVE_TOPOLOGY_TYPE_UNDEFINED) {variant=*d;variant.PrimitiveTopologyType=D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;run("topology-triangle",variant);}
    if(d->IBStripCutValue!=D3D12_INDEX_BUFFER_STRIP_CUT_VALUE_DISABLED) {variant=*d;variant.IBStripCutValue=D3D12_INDEX_BUFFER_STRIP_CUT_VALUE_DISABLED;run("ib-strip-cut-disabled",variant);}
    if(d->CachedPSO.pCachedBlob||d->CachedPSO.CachedBlobSizeInBytes) {variant=*d;variant.CachedPSO={nullptr,0};run("cached-pso-null",variant);}
    if(d->pRootSignature) {variant=*d;variant.pRootSignature=nullptr;run("root-signature-null",variant);}
    if(d->StreamOutput.NumEntries||d->StreamOutput.NumStrides) {variant=*d;variant.StreamOutput={};run("stream-output-empty",variant);}
    if(d->NodeMask) {variant=*d;variant.NodeMask=0;run("node-mask-zero",variant);}
    if(d->Flags!=D3D12_PIPELINE_STATE_FLAG_NONE) {variant=*d;variant.Flags=D3D12_PIPELINE_STATE_FLAG_NONE;run("flags-none",variant);}
}

static HRESULT STDMETHODCALLTYPE createGraphicsPipelineState(DevicePtr self,const D3D12_GRAPHICS_PIPELINE_STATE_DESC* d,REFIID id,void** out) {
    using Fn=HRESULT(STDMETHODCALLTYPE*)(DevicePtr,const D3D12_GRAPHICS_PIPELINE_STATE_DESC*,REFIID,void**);
    if(d&&traceOn.load(std::memory_order_acquire)) traceGraphicsDesc(*d);
    D3D12_DIAG_HOOK(Fn,CreateGraphicsPipelineState)HRESULT hr=call(self,d,id,out); traceEnd(traceAt,hr);
    if(FAILED(hr)&&d&&traceOn.load(std::memory_order_acquire)) {
        std::string shaders;
        for(const auto& stage: {std::pair<const char*,D3D12_SHADER_BYTECODE>{"VS",d->VS}, {"PS",d->PS}, {"DS",d->DS}, {"HS",d->HS}, {"GS",d->GS}}) {
            std::string item=shaderStageText(stage.first,stage.second.pShaderBytecode,stage.second.BytecodeLength);
            if(!item.empty()){if(!shaders.empty())shaders+=" ";shaders+=item;}
        }
        if(!shaders.empty())tracePsoShaders("pso-shaders "+shaders);
    }
    if(FAILED(hr)&&d)dumpFailedGraphicsShaders(d,hr);
    if(hr==E_INVALIDARG)probeGraphicsPipelineState(self,call,d,id);
    if(d) {
        std::string vsKey,psKey;
        shaderText(d->VS.pShaderBytecode,d->VS.BytecodeLength,&vsKey);
        shaderText(d->PS.pShaderBytecode,d->PS.BytecodeLength,&psKey);
        std::string details=fmt("vs-kind=%s ps-kind=%s nodes=%u %s",shaderKindText(d->VS.pShaderBytecode,d->VS.BytecodeLength).c_str(),
            shaderKindText(d->PS.pShaderBytecode,d->PS.BytecodeLength).c_str(),d->NodeMask,graphicsStateText(d).c_str());
        // The opt-in trace already records shader hashes, formats, and samples.
        // Keep those identifiers in default failure logs without duplicating that trace.
        if(!traceOn.load(std::memory_order_acquire)) {
            D3D12_RT_FORMAT_ARRAY rtv{};rtv.NumRenderTargets=d->NumRenderTargets;
            for(UINT i=0;i<8;++i)rtv.RTFormats[i]=d->RTVFormats[i];
            details+=fmt(" vs-bytes=%llu vs-hash=%s ps-bytes=%llu ps-hash=%s %s dsv=%s samples=%u",
                (unsigned long long)d->VS.BytecodeLength,vsKey.c_str(),(unsigned long long)d->PS.BytecodeLength,psKey.c_str(),
                rtvText(rtv).c_str(),formatText(d->DSVFormat).c_str(),d->SampleDesc.Count);
        }
        D3D12_DIAG_FAILED("CreateGraphicsPipelineState",vsKey+"/"+psKey,details);
    } else D3D12_DIAG_FAILED("CreateGraphicsPipelineState","null","desc=null");
    return hr;
}
// One line describing a PSO subobject stream: the named subobjects in order
// (with truncation/unknown markers), bounded to ~400 chars. Exposed for the
// d3d12-diag test, which feeds synthetic streams built from the real layout.
// The stream is a sequence of CD3DX12_PIPELINE_STATE_STREAM_SUBOBJECT entries
// (alignas(void*), a 4-byte type, then the payload at its own alignment), so
// walk with a real size and alignment table: a wrong stride would misname the
// refused subobject or read past the stream — exactly what this diagnostic
// exists to name. Sizes and alignments come from sizeof/alignof on the real
// d3d12.h structs (checked against DirectX-Headers v1.618.1).
// visit, when given, sees each subobject's type, payload and size in stream order.
using StreamVisit=void(*)(int type,const unsigned char* payload,size_t size,void* ctx);
inline std::string streamSubobjects(const void* stream,size_t bytes,StreamVisit visit=nullptr,void* ctx=nullptr) {
    static const struct{int type;size_t size;size_t align;const char* name;} subobjects[]={
        {0,sizeof(ID3D12RootSignature*),alignof(ID3D12RootSignature*),        "ROOT_SIGNATURE"},
        {1,sizeof(D3D12_SHADER_BYTECODE),alignof(D3D12_SHADER_BYTECODE),       "VS"},
        {2,sizeof(D3D12_SHADER_BYTECODE),alignof(D3D12_SHADER_BYTECODE),       "PS"},
        {3,sizeof(D3D12_SHADER_BYTECODE),alignof(D3D12_SHADER_BYTECODE),       "DS"},
        {4,sizeof(D3D12_SHADER_BYTECODE),alignof(D3D12_SHADER_BYTECODE),       "HS"},
        {5,sizeof(D3D12_SHADER_BYTECODE),alignof(D3D12_SHADER_BYTECODE),       "GS"},
        {6,sizeof(D3D12_SHADER_BYTECODE),alignof(D3D12_SHADER_BYTECODE),       "CS"},
        {7,sizeof(D3D12_STREAM_OUTPUT_DESC),alignof(D3D12_STREAM_OUTPUT_DESC),    "STREAM_OUTPUT"},
        {8,sizeof(D3D12_BLEND_DESC),alignof(D3D12_BLEND_DESC),            "BLEND"},
        {9,sizeof(UINT),alignof(UINT),                        "SAMPLE_MASK"},
        {10,sizeof(D3D12_RASTERIZER_DESC),alignof(D3D12_RASTERIZER_DESC),      "RASTERIZER"},
        {11,sizeof(D3D12_DEPTH_STENCIL_DESC),alignof(D3D12_DEPTH_STENCIL_DESC),   "DEPTH_STENCIL"},
        {12,sizeof(D3D12_INPUT_LAYOUT_DESC),alignof(D3D12_INPUT_LAYOUT_DESC),    "INPUT_LAYOUT"},
        {13,sizeof(D3D12_INDEX_BUFFER_STRIP_CUT_VALUE),alignof(D3D12_INDEX_BUFFER_STRIP_CUT_VALUE),"IB_STRIP_CUT"},
        {14,sizeof(D3D12_PRIMITIVE_TOPOLOGY_TYPE),alignof(D3D12_PRIMITIVE_TOPOLOGY_TYPE),"PRIMITIVE_TOPOLOGY"},
        {15,sizeof(D3D12_RT_FORMAT_ARRAY),alignof(D3D12_RT_FORMAT_ARRAY),      "RTV_FORMATS"},
        {16,sizeof(DXGI_FORMAT),alignof(DXGI_FORMAT),                "DSV_FORMAT"},
        {17,sizeof(DXGI_SAMPLE_DESC),alignof(DXGI_SAMPLE_DESC),           "SAMPLE_DESC"},
        {18,sizeof(UINT),alignof(UINT),                       "NODE_MASK"},
        {19,sizeof(D3D12_CACHED_PIPELINE_STATE),alignof(D3D12_CACHED_PIPELINE_STATE),"CACHED_PSO"},
        {20,sizeof(D3D12_PIPELINE_STATE_FLAGS),alignof(D3D12_PIPELINE_STATE_FLAGS), "FLAGS"},
        {21,sizeof(D3D12_DEPTH_STENCIL_DESC1),alignof(D3D12_DEPTH_STENCIL_DESC1),  "DEPTH_STENCIL1"},
        {22,sizeof(D3D12_VIEW_INSTANCING_DESC),alignof(D3D12_VIEW_INSTANCING_DESC), "VIEW_INSTANCING"},
        {24,sizeof(D3D12_SHADER_BYTECODE),alignof(D3D12_SHADER_BYTECODE),      "AS"},
        {25,sizeof(D3D12_SHADER_BYTECODE),alignof(D3D12_SHADER_BYTECODE),      "MS"},
#if defined(D3D12_SDK_VERSION) && D3D12_SDK_VERSION >= 610
        {26,sizeof(D3D12_DEPTH_STENCIL_DESC2),alignof(D3D12_DEPTH_STENCIL_DESC2),  "DEPTH_STENCIL2"},
        {27,sizeof(D3D12_RASTERIZER_DESC1),alignof(D3D12_RASTERIZER_DESC1),     "RASTERIZER1"},
        {28,sizeof(D3D12_RASTERIZER_DESC2),alignof(D3D12_RASTERIZER_DESC2),     "RASTERIZER2"},
#else
        // SDK < 610 headers lack the structs; the sizes below are sizeof of
        // the real structs under SDK 610+ headers (D3D12_DEPTH_STENCIL_DESC2:
        // 7 fields ending in BOOL after two D3D12_DEPTH_STENCILOP_DESC1;
        // RASTERIZER_DESC1/2: the 11/10-field float/int variants), verified
        // against SDK 616 and 618 headers. The console's Mesa (SDK 618) can
        // emit all three.
        {26,60,4,"DEPTH_STENCIL2"},   // 6*4 + 4 + 2*D3D12_DEPTH_STENCILOP_DESC1(16) + 4 + 4, packed to 60
        {27,44,4,"RASTERIZER1"},      // same layout as D3D12_RASTERIZER_DESC with INT DepthBias
        {28,40,4,"RASTERIZER2"},      // RASTERIZER_DESC1 with the INT DepthBias dropped
#endif
#if defined(D3D12_SDK_VERSION) && D3D12_SDK_VERSION >= 618
        {29,sizeof(D3D12_SERIALIZED_ROOT_SIGNATURE_DESC),alignof(D3D12_SERIALIZED_ROOT_SIGNATURE_DESC),"SERIALIZED_ROOT_SIGNATURE"},
#else
        // The struct arrives in SDK 618 (d3d12.h: two pointer members:
        // pSerializedBlob + SerializedBlobSizeInBytes); older SDKs never see
        // the subobject, but the console's Mesa (SDK 618 headers) can emit it.
        {29,2*sizeof(void*),alignof(void*),"SERIALIZED_ROOT_SIGNATURE"},
#endif
    };
    auto base=static_cast<const unsigned char*>(stream);
    const unsigned char* end=base+bytes;
    std::string subs;
    bool truncated=false;
    for(auto p=base;p<end;) {
        if(size_t(end-p)<sizeof(D3D12_PIPELINE_STATE_SUBOBJECT_TYPE)){truncated=true;break;}
        auto typeStart=p;
        auto type=*reinterpret_cast<const D3D12_PIPELINE_STATE_SUBOBJECT_TYPE*>(p);
        const auto* e=subobjects;
        for(;e<subobjects+sizeof(subobjects)/sizeof(subobjects[0])&&e->type!=int(type);++e) {}
        if(e==subobjects+sizeof(subobjects)/sizeof(subobjects[0])) {
            subs+=fmt("unknown(type=%d@offset=%zu) ",int(type),size_t(typeStart-base));
            break;
        }
        // The payload sits at its own alignment after the 4-byte type (offset 4
        // for UINT, enums and 4-aligned structs, 8 for pointer-holding ones).
        const size_t payloadAt=(sizeof(D3D12_PIPELINE_STATE_SUBOBJECT_TYPE)+e->align-1)&~(e->align-1);
        if(size_t(end-typeStart)<payloadAt+e->size){truncated=true;subs+=fmt("%s(truncated) ",e->name);break;}
        subs+=fmt("%s ",e->name);
        if(visit) visit(int(type),typeStart+payloadAt,e->size,ctx);
        // The next subobject starts at the next pointer-aligned offset after
        // the payload: each one is an alignas(void*) struct in the real stream.
        p=typeStart+((payloadAt+e->size+sizeof(void*)-1)&~(sizeof(void*)-1));
        if(subs.size()>400){subs+="...";break;}
    }
    return fmt("bytes=%zu%s subobjects=[%s]",bytes,truncated?" truncated":"",subs.c_str());
}
inline void collectStreamShader(int type,const unsigned char* payload,size_t size,void* ctx) {
    if(size<sizeof(D3D12_SHADER_BYTECODE))return;
    const char* stage=type==1?"VS":type==2?"PS":type==3?"DS":type==4?"HS":type==5?"GS":type==6?"CS":type==24?"AS":type==25?"MS":nullptr;
    if(!stage)return;
    D3D12_SHADER_BYTECODE bytecode{};memcpy(&bytecode,payload,sizeof bytecode);
    std::string item=shaderStageText(stage,bytecode.pShaderBytecode,bytecode.BytecodeLength);
    if(!item.empty()){auto* text=static_cast<std::string*>(ctx);if(!text->empty())*text+=" ";*text+=item;}
}
inline std::string streamShaderText(const void* stream,size_t bytes) {
    std::string text;streamSubobjects(stream,bytes,&collectStreamShader,&text);return text;
}
enum StreamProbeMutation {StreamProbeDigest,StreamProbeInputLayout,StreamProbeDsvFormat,StreamProbeDsvFormatUnknown,StreamProbeRtvFormat,
    StreamProbeBlend,StreamProbeDepth,StreamProbeSampleCount,StreamProbeSampleMask,StreamProbeTopology,StreamProbeIbStripCut,StreamProbeCachedPso,StreamProbeStreamOutput,StreamProbeRootSignature,StreamProbeNodeMask,StreamProbeFlags};
struct StreamProbeContext {
    const unsigned char* base;std::vector<unsigned char>* clone;std::vector<unsigned char>* shaderStorage;
    int target;StreamProbeMutation mutation;bool mutated=false;
};
inline void mutateStreamProbe(int type,const unsigned char* payload,size_t size,void* raw) {
    auto& c=*static_cast<StreamProbeContext*>(raw);if(c.mutated||type!=c.target)return;
    auto* dest=c.clone->data()+size_t(payload-c.base);
    switch(c.mutation) {
    case StreamProbeDigest: {
        if(size<sizeof(D3D12_SHADER_BYTECODE))return;
        D3D12_SHADER_BYTECODE input{};memcpy(&input,payload,sizeof input);
        D3D12_SHADER_BYTECODE replacement{};if(!copyDxbcWithZeroedDigest(input,*c.shaderStorage,replacement))return;
        memcpy(dest,&replacement,sizeof replacement);break;
    }
    case StreamProbeInputLayout: {if(size<sizeof(D3D12_INPUT_LAYOUT_DESC))return;D3D12_INPUT_LAYOUT_DESC input{};memcpy(&input,payload,sizeof input);if(!input.NumElements)return;D3D12_INPUT_LAYOUT_DESC replacement{};memcpy(dest,&replacement,sizeof replacement);break;}
    case StreamProbeDsvFormat: {if(size<sizeof(DXGI_FORMAT))return;DXGI_FORMAT input{};memcpy(&input,payload,sizeof input);if(input==DXGI_FORMAT_UNKNOWN||input==DXGI_FORMAT_D32_FLOAT)return;DXGI_FORMAT replacement=DXGI_FORMAT_D32_FLOAT;memcpy(dest,&replacement,sizeof replacement);break;}
    case StreamProbeDsvFormatUnknown: {if(size<sizeof(DXGI_FORMAT))return;DXGI_FORMAT input{};memcpy(&input,payload,sizeof input);if(input==DXGI_FORMAT_UNKNOWN)return;DXGI_FORMAT replacement=DXGI_FORMAT_UNKNOWN;memcpy(dest,&replacement,sizeof replacement);break;}
    case StreamProbeRtvFormat: {if(size<sizeof(D3D12_RT_FORMAT_ARRAY))return;auto replacement=*static_cast<const D3D12_RT_FORMAT_ARRAY*>(static_cast<const void*>(payload));if(!replacement.NumRenderTargets||replacement.RTFormats[0]==DXGI_FORMAT_R8G8B8A8_UNORM)return;replacement.RTFormats[0]=DXGI_FORMAT_R8G8B8A8_UNORM;memcpy(dest,&replacement,sizeof replacement);break;}
    case StreamProbeBlend: {if(size<sizeof(D3D12_BLEND_DESC))return;auto replacement=*static_cast<const D3D12_BLEND_DESC*>(static_cast<const void*>(payload));const D3D12_BLEND_DESC defaultBlend=defaultBlendDesc();if(memcmp(&replacement,&defaultBlend,sizeof defaultBlend)==0)return;memcpy(dest,&defaultBlend,sizeof defaultBlend);break;}
    // DepthEnable is the leading BOOL of DEPTH_STENCIL, DEPTH_STENCIL1 and DEPTH_STENCIL2 alike.
    case StreamProbeDepth: {if(size<sizeof(BOOL))return;BOOL input=FALSE;memcpy(&input,payload,sizeof input);if(!input)return;BOOL replacement=FALSE;memcpy(dest,&replacement,sizeof replacement);break;}
    case StreamProbeSampleCount: {if(size<sizeof(DXGI_SAMPLE_DESC))return;auto replacement=*static_cast<const DXGI_SAMPLE_DESC*>(static_cast<const void*>(payload));if(replacement.Count==1&&replacement.Quality==0)return;replacement.Count=1;replacement.Quality=0;memcpy(dest,&replacement,sizeof replacement);break;}
    case StreamProbeSampleMask: {if(size<sizeof(UINT))return;UINT input=0;memcpy(&input,payload,sizeof input);if(input!=0)return;UINT replacement=0xFFFFFFFFu;memcpy(dest,&replacement,sizeof replacement);break;}
    case StreamProbeTopology: {if(size<sizeof(D3D12_PRIMITIVE_TOPOLOGY_TYPE))return;D3D12_PRIMITIVE_TOPOLOGY_TYPE input{};memcpy(&input,payload,sizeof input);if(input!=D3D12_PRIMITIVE_TOPOLOGY_TYPE_UNDEFINED)return;D3D12_PRIMITIVE_TOPOLOGY_TYPE replacement=D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;memcpy(dest,&replacement,sizeof replacement);break;}
    case StreamProbeIbStripCut: {if(size<sizeof(D3D12_INDEX_BUFFER_STRIP_CUT_VALUE))return;D3D12_INDEX_BUFFER_STRIP_CUT_VALUE input{};memcpy(&input,payload,sizeof input);if(input==D3D12_INDEX_BUFFER_STRIP_CUT_VALUE_DISABLED)return;D3D12_INDEX_BUFFER_STRIP_CUT_VALUE replacement=D3D12_INDEX_BUFFER_STRIP_CUT_VALUE_DISABLED;memcpy(dest,&replacement,sizeof replacement);break;}
    case StreamProbeCachedPso: {if(size<sizeof(D3D12_CACHED_PIPELINE_STATE))return;D3D12_CACHED_PIPELINE_STATE input{};memcpy(&input,payload,sizeof input);if(!input.pCachedBlob&&!input.CachedBlobSizeInBytes)return;D3D12_CACHED_PIPELINE_STATE replacement{};memcpy(dest,&replacement,sizeof replacement);break;}
    case StreamProbeStreamOutput: {if(size<sizeof(D3D12_STREAM_OUTPUT_DESC))return;D3D12_STREAM_OUTPUT_DESC input{};memcpy(&input,payload,sizeof input);if(!input.NumEntries&&!input.NumStrides)return;D3D12_STREAM_OUTPUT_DESC replacement{};memcpy(dest,&replacement,sizeof replacement);break;}
    case StreamProbeRootSignature: {if(size<sizeof(ID3D12RootSignature*))return;ID3D12RootSignature* input=nullptr;memcpy(&input,payload,sizeof input);if(!input)return;ID3D12RootSignature* replacement=nullptr;memcpy(dest,&replacement,sizeof replacement);break;}
    case StreamProbeNodeMask: {if(size<sizeof(UINT))return;UINT input=0;memcpy(&input,payload,sizeof input);if(!input)return;UINT replacement=0;memcpy(dest,&replacement,sizeof replacement);break;}
    case StreamProbeFlags: {if(size<sizeof(D3D12_PIPELINE_STATE_FLAGS))return;auto input=*static_cast<const D3D12_PIPELINE_STATE_FLAGS*>(static_cast<const void*>(payload));if(input==D3D12_PIPELINE_STATE_FLAG_NONE)return;auto replacement=D3D12_PIPELINE_STATE_FLAG_NONE;memcpy(dest,&replacement,sizeof replacement);break;}
    }
    c.mutated=true;
}
using PipelineStreamCall=HRESULT(STDMETHODCALLTYPE*)(DevicePtr,const D3D12_PIPELINE_STATE_STREAM_DESC*,REFIID,void**);
inline void probePipelineStateStream(DevicePtr self,PipelineStreamCall call,const D3D12_PIPELINE_STATE_STREAM_DESC* d,REFIID id) {
    if(!traceOn.load(std::memory_order_acquire)||!d||!d->pPipelineStateSubobjectStream||!d->SizeInBytes||d->SizeInBytes>(1u<<20))return;
    const auto* base=static_cast<const unsigned char*>(d->pPipelineStateSubobjectStream);const size_t bytes=size_t(d->SizeInBytes);
    auto run=[&](const char* name,int target,StreamProbeMutation mutation) {
        std::vector<unsigned char> clone(base,base+bytes),shaderStorage;StreamProbeContext context{base,&clone,&shaderStorage,target,mutation};
        streamSubobjects(base,bytes,&mutateStreamProbe,&context);if(!context.mutated)return;
        if(!beginPsoProbeCall())return;
        D3D12_PIPELINE_STATE_STREAM_DESC variant{clone.size(),clone.data()};void* probeOut=nullptr;
        HRESULT retry=call(self,&variant,id,&probeOut);if(SUCCEEDED(retry))releasePsoProbeOutput(probeOut);
        emit(fmt("pso-probe stream %s hr=%s",name,hex(retry).c_str()));
    };
    struct StreamDepthCheck{bool hasDesc=false;bool depthOrStencilEnabled=false;} depthCheck{};
    streamSubobjects(base,bytes,[](int type,const unsigned char* payload,size_t size,void* raw) {
        if((type==11||type==21||type==26)&&size>=16) {
            auto* s=static_cast<StreamDepthCheck*>(raw);s->hasDesc=true;
            BOOL depthEnable=FALSE,stencilEnable=FALSE;
            memcpy(&depthEnable,payload,sizeof depthEnable);
            memcpy(&stencilEnable,payload+offsetof(D3D12_DEPTH_STENCIL_DESC,StencilEnable),sizeof stencilEnable);
            if(depthEnable||stencilEnable)s->depthOrStencilEnabled=true;
        }
    },&depthCheck);
    run("vs-dxbc-digest-zero",1,StreamProbeDigest);run("ps-dxbc-digest-zero",2,StreamProbeDigest);
    run("input-layout-empty",12,StreamProbeInputLayout);run("dsv-format-d32",16,StreamProbeDsvFormat);
    if(depthCheck.hasDesc&&!depthCheck.depthOrStencilEnabled)run("dsv-format-unknown",16,StreamProbeDsvFormatUnknown);
    run("rtv-format-r8g8b8a8",15,StreamProbeRtvFormat);run("blend-default",8,StreamProbeBlend);
    run("depth-disabled",11,StreamProbeDepth);run("depth1-disabled",21,StreamProbeDepth);run("depth2-disabled",26,StreamProbeDepth);
    run("sample-count-1",17,StreamProbeSampleCount);run("sample-mask-all",9,StreamProbeSampleMask);
    run("topology-triangle",14,StreamProbeTopology);run("ib-strip-cut-disabled",13,StreamProbeIbStripCut);
    run("cached-pso-null",19,StreamProbeCachedPso);run("stream-output-empty",7,StreamProbeStreamOutput);
    run("root-signature-null",0,StreamProbeRootSignature);run("node-mask-zero",18,StreamProbeNodeMask);
    run("flags-none",20,StreamProbeFlags);
}
static HRESULT STDMETHODCALLTYPE createPipelineStateStream(DevicePtr self,const D3D12_PIPELINE_STATE_STREAM_DESC* d,REFIID id,void** out) {
    using Fn=HRESULT(STDMETHODCALLTYPE*)(DevicePtr,const D3D12_PIPELINE_STATE_STREAM_DESC*,REFIID,void**);
    if(d&&d->pPipelineStateSubobjectStream&&traceOn.load(std::memory_order_acquire))
        streamSubobjects(d->pPipelineStateSubobjectStream,size_t(d->SizeInBytes),&traceStreamEntry,nullptr);
    D3D12_DIAG_HOOK(Fn,createPipelineStateStreamSlot)HRESULT hr=call(self,d,id,out); traceEnd(traceAt,hr);
    if(FAILED(hr)&&d&&d->pPipelineStateSubobjectStream) {
        if(traceOn.load(std::memory_order_acquire)) {
            const std::string shaders=streamShaderText(d->pPipelineStateSubobjectStream,size_t(d->SizeInBytes));
            if(!shaders.empty())tracePsoShaders("pso-shaders "+shaders);
        }
        if(isShaderDumpEnabled()) {
            std::vector<ShaderStageInput> streamInputs;
            streamSubobjects(d->pPipelineStateSubobjectStream,size_t(d->SizeInBytes),[](int type,const unsigned char* payload,size_t size,void* ctx) {
                if(size<sizeof(D3D12_SHADER_BYTECODE))return;
                const char* upper=type==1?"VS":type==2?"PS":type==3?"DS":type==4?"HS":type==5?"GS":type==6?"CS":type==24?"AS":type==25?"MS":nullptr;
                const char* lower=type==1?"vs":type==2?"ps":type==3?"ds":type==4?"hs":type==5?"gs":type==6?"cs":type==24?"as":type==25?"ms":nullptr;
                if(!upper)return;
                D3D12_SHADER_BYTECODE bc{};memcpy(&bc,payload,sizeof bc);
                if(bc.pShaderBytecode&&bc.BytecodeLength)static_cast<std::vector<ShaderStageInput>*>(ctx)->push_back({upper,lower,bc});
            },&streamInputs);
            dumpFailedShaderStages(streamInputs,hr);
        }
    }
    if(hr==E_INVALIDARG)probePipelineStateStream(self,call,d,id);
    // The stream path (ID3D12Device2::CreatePipelineState) is what Mesa's
    // d3d12 driver takes when the device reports
    // opts14.IndependentFrontAndBackStencilRefMaskSupported — the console's
    // does. A refused subobject type or value is what E_INVALIDARG names
    // here, where the v0desc path's fields would be.
    if(d&&d->pPipelineStateSubobjectStream) {
        int depthStencils=0,rasterizers=0,depthStencil2s=0,rasterizer2s=0;
        const std::string text=streamSubobjects(d->pPipelineStateSubobjectStream,size_t(d->SizeInBytes));
        for(size_t pos=text.find("DEPTH_STENCIL2 ");pos!=std::string::npos;pos=text.find("DEPTH_STENCIL2 ",pos+1))++depthStencil2s;
        for(size_t pos=text.find("RASTERIZER2 ");pos!=std::string::npos;pos=text.find("RASTERIZER2 ",pos+1))++rasterizer2s;
        for(size_t pos=text.find("RASTERIZER ");pos!=std::string::npos;pos=text.find("RASTERIZER ",pos+1))++rasterizers;
        for(size_t pos=text.find("DEPTH_STENCIL ");pos!=std::string::npos;pos=text.find("DEPTH_STENCIL ",pos+1))++depthStencils;
        D3D12_DIAG_FAILED("CreatePipelineState(stream)",fmt("%llu/%d/%d/%d/%d",(unsigned long long)d->SizeInBytes,depthStencils,depthStencil2s,rasterizers,rasterizer2s),text);
    } else D3D12_DIAG_FAILED("CreatePipelineState(stream)","null","desc=null or empty stream");
    return hr;
}
static HRESULT STDMETHODCALLTYPE createComputePipelineState(DevicePtr self,const D3D12_COMPUTE_PIPELINE_STATE_DESC* d,REFIID id,void** out) {
    if(d&&traceOn.load(std::memory_order_acquire)) {
        tracePso("compute CS:"+bytecodeText(d->CS));
        tracePso("compute rootsig="+rootSignatureText(d->pRootSignature));
    }
    using Fn=HRESULT(STDMETHODCALLTYPE*)(DevicePtr,const D3D12_COMPUTE_PIPELINE_STATE_DESC*,REFIID,void**);
    D3D12_DIAG_HOOK(Fn,CreateComputePipelineState)HRESULT hr=call(self,d,id,out); traceEnd(traceAt,hr);
    if(FAILED(hr)&&d&&traceOn.load(std::memory_order_acquire)) {
        const std::string shader=shaderStageText("CS",d->CS.pShaderBytecode,d->CS.BytecodeLength);
        if(!shader.empty())tracePsoShaders("pso-shaders "+shader);
    }
    if(d) {
        std::string key;shaderText(d->CS.pShaderBytecode,d->CS.BytecodeLength,&key);
        std::string details=fmt("cs-kind=%s",shaderKindText(d->CS.pShaderBytecode,d->CS.BytecodeLength).c_str());
        if(!traceOn.load(std::memory_order_acquire))
            details+=fmt(" cs-bytes=%llu cs-hash=%s",(unsigned long long)d->CS.BytecodeLength,key.c_str());
        D3D12_DIAG_FAILED("CreateComputePipelineState",key,details);
    } else D3D12_DIAG_FAILED("CreateComputePipelineState","null","desc=null");
    return hr;
}
static HRESULT STDMETHODCALLTYPE createDescriptorHeap(DevicePtr self,const D3D12_DESCRIPTOR_HEAP_DESC* d,REFIID id,void** out) {
    using Fn=HRESULT(STDMETHODCALLTYPE*)(DevicePtr,const D3D12_DESCRIPTOR_HEAP_DESC*,REFIID,void**);
    D3D12_DIAG_HOOK(Fn,CreateDescriptorHeap)HRESULT hr=call(self,d,id,out); traceEnd(traceAt,hr);
    if(d)D3D12_DIAG_FAILED("CreateDescriptorHeap",fmt("%d/%u/%x",int(d->Type),d->NumDescriptors,d->Flags),
        fmt("type=%d descriptors=%u flags=0x%x node=%u",int(d->Type),d->NumDescriptors,d->Flags,d->NodeMask));
    else D3D12_DIAG_FAILED("CreateDescriptorHeap","null","desc=null");
    return hr;
}
static HRESULT STDMETHODCALLTYPE createRootSignature(DevicePtr self,UINT node,const void* blob,SIZE_T length,REFIID id,void** out) {
    using Fn=HRESULT(STDMETHODCALLTYPE*)(DevicePtr,UINT,const void*,SIZE_T,REFIID,void**);
    D3D12_DIAG_HOOK(Fn,CreateRootSignature)HRESULT hr=call(self,node,blob,length,id,out); traceEnd(traceAt,hr);
    if(SUCCEEDED(hr)&&out&&*out)rememberRootSignature(*out,blob,length);
    if(FAILED(hr)) {
        std::string key;std::string text=shaderText(blob,length,&key);
        D3D12_DIAG_FAILED("CreateRootSignature",key,fmt("node=%u %s",node,text.c_str()));
    }
    return hr;
}
static HRESULT STDMETHODCALLTYPE createCommittedResource(DevicePtr self,const D3D12_HEAP_PROPERTIES* heap,D3D12_HEAP_FLAGS heapFlags,
        const D3D12_RESOURCE_DESC* d,D3D12_RESOURCE_STATES state,const D3D12_CLEAR_VALUE* clear,REFIID id,void** out) {
    using Fn=HRESULT(STDMETHODCALLTYPE*)(DevicePtr,const D3D12_HEAP_PROPERTIES*,D3D12_HEAP_FLAGS,const D3D12_RESOURCE_DESC*,D3D12_RESOURCE_STATES,const D3D12_CLEAR_VALUE*,REFIID,void**);
    D3D12_DIAG_HOOK(Fn,CreateCommittedResource)HRESULT hr=call(self,heap,heapFlags,d,state,clear,id,out); traceEnd(traceAt,hr);
    if(SUCCEEDED(hr)&&out&&*out)adoptResource(static_cast<ID3D12Resource*>(*out));
    if(FAILED(hr)) {
        D3D12_DIAG_FAILED("CreateCommittedResource",resourceKey(d)+fmt("/%d/%x",int(state),heapFlags),
            fmt("heap=%s heapflags=0x%x state=%s(%d) %s",heap?heapText(heap->Type).c_str():"null",heapFlags,
                resourceStateName(state),int(state),resourceDescText(d).c_str()));
    }
    return hr;
}
static HRESULT STDMETHODCALLTYPE createHeap(DevicePtr self,const D3D12_HEAP_DESC* d,REFIID id,void** out) {
    using Fn=HRESULT(STDMETHODCALLTYPE*)(DevicePtr,const D3D12_HEAP_DESC*,REFIID,void**);
    D3D12_DIAG_HOOK(Fn,CreateHeap)HRESULT hr=call(self,d,id,out); traceEnd(traceAt,hr);
    if(d)D3D12_DIAG_FAILED("CreateHeap",fmt("%llu/%x/%d",(unsigned long long)d->SizeInBytes,d->Flags,int(d->Properties.Type)),
        fmt("bytes=%llu flags=0x%x heap=%s align=%llu",(unsigned long long)d->SizeInBytes,d->Flags,
            heapText(d->Properties.Type).c_str(),(unsigned long long)d->Alignment));
    else D3D12_DIAG_FAILED("CreateHeap","null","desc=null");
    return hr;
}
static HRESULT STDMETHODCALLTYPE createPlacedResource(DevicePtr self,ID3D12Heap* heap,UINT64 offset,const D3D12_RESOURCE_DESC* d,
        D3D12_RESOURCE_STATES state,const D3D12_CLEAR_VALUE* clear,REFIID id,void** out) {
    using Fn=HRESULT(STDMETHODCALLTYPE*)(DevicePtr,ID3D12Heap*,UINT64,const D3D12_RESOURCE_DESC*,D3D12_RESOURCE_STATES,const D3D12_CLEAR_VALUE*,REFIID,void**);
    D3D12_DIAG_HOOK(Fn,CreatePlacedResource)HRESULT hr=call(self,heap,offset,d,state,clear,id,out); traceEnd(traceAt,hr);
    if(SUCCEEDED(hr)&&out&&*out)adoptResource(static_cast<ID3D12Resource*>(*out));
    if(FAILED(hr))D3D12_DIAG_FAILED("CreatePlacedResource",resourceKey(d)+fmt("/%d",int(state)),
        fmt("heap=%d offset=%llu state=%s(%d) %s",heap!=nullptr,(unsigned long long)offset,resourceStateName(state),int(state),resourceDescText(d).c_str()));
    return hr;
}
static HRESULT STDMETHODCALLTYPE createReservedResource(DevicePtr self,const D3D12_RESOURCE_DESC* d,D3D12_RESOURCE_STATES state,
        const D3D12_CLEAR_VALUE* clear,REFIID id,void** out) {
    using Fn=HRESULT(STDMETHODCALLTYPE*)(DevicePtr,const D3D12_RESOURCE_DESC*,D3D12_RESOURCE_STATES,const D3D12_CLEAR_VALUE*,REFIID,void**);
    D3D12_DIAG_HOOK(Fn,CreateReservedResource)HRESULT hr=call(self,d,state,clear,id,out); traceEnd(traceAt,hr);
    if(SUCCEEDED(hr)&&out&&*out)adoptResource(static_cast<ID3D12Resource*>(*out));
    if(FAILED(hr))D3D12_DIAG_FAILED("CreateReservedResource",resourceKey(d)+fmt("/%d",int(state)),
        fmt("state=%s(%d) %s",resourceStateName(state),int(state),resourceDescText(d).c_str()));
    return hr;
}
static HRESULT STDMETHODCALLTYPE createFence(DevicePtr self,UINT64 value,D3D12_FENCE_FLAGS flags,REFIID id,void** out) {
    using Fn=HRESULT(STDMETHODCALLTYPE*)(DevicePtr,UINT64,D3D12_FENCE_FLAGS,REFIID,void**);
    D3D12_DIAG_HOOK(Fn,CreateFence)HRESULT hr=call(self,value,flags,id,out); traceEnd(traceAt,hr);
    if(SUCCEEDED(hr)&&out&&*out)adoptFence(static_cast<ID3D12Fence*>(*out));
    D3D12_DIAG_FAILED("CreateFence",fmt("%x",flags),fmt("value=%llu flags=0x%x",(unsigned long long)value,flags));
    return hr;
}
static HRESULT STDMETHODCALLTYPE createQueryHeap(DevicePtr self,const D3D12_QUERY_HEAP_DESC* d,REFIID id,void** out) {
    using Fn=HRESULT(STDMETHODCALLTYPE*)(DevicePtr,const D3D12_QUERY_HEAP_DESC*,REFIID,void**);
    D3D12_DIAG_HOOK(Fn,CreateQueryHeap)HRESULT hr=call(self,d,id,out); traceEnd(traceAt,hr);
    if(d)D3D12_DIAG_FAILED("CreateQueryHeap",fmt("%d/%u",int(d->Type),d->Count),fmt("type=%d count=%u node=%u",int(d->Type),d->Count,d->NodeMask));
    else D3D12_DIAG_FAILED("CreateQueryHeap","null","desc=null");
    return hr;
}
static HRESULT STDMETHODCALLTYPE createCommandSignature(DevicePtr self,const D3D12_COMMAND_SIGNATURE_DESC* d,ID3D12RootSignature* root,REFIID id,void** out) {
    using Fn=HRESULT(STDMETHODCALLTYPE*)(DevicePtr,const D3D12_COMMAND_SIGNATURE_DESC*,ID3D12RootSignature*,REFIID,void**);
    D3D12_DIAG_HOOK(Fn,CreateCommandSignature)HRESULT hr=call(self,d,root,id,out); traceEnd(traceAt,hr);
    if(d)D3D12_DIAG_FAILED("CreateCommandSignature",fmt("%u/%u",d->ByteStride,d->NumArgumentDescs),
        fmt("stride=%u args=%u root=%d",d->ByteStride,d->NumArgumentDescs,root!=nullptr));
    else D3D12_DIAG_FAILED("CreateCommandSignature","null","desc=null");
    return hr;
}
// Views share one shape: (resource, optional desc, dest handle). Only the
// description type differs. The device's view creators return void, so there is
// no status to report: the call is traced as "void" and never logs a failure.
template<int Slot,class Desc>
static void viewCall(DevicePtr self,const char* name,ID3D12Resource* resource,const Desc* d,D3D12_CPU_DESCRIPTOR_HANDLE handle) {
    using Fn=void(STDMETHODCALLTYPE*)(DevicePtr,ID3D12Resource*,const Desc*,D3D12_CPU_DESCRIPTOR_HANDLE);
    D3D12_DIAG_HOOK_VOID_AS(Fn,Slot,name)call(self,resource,d,handle); traceEndVoid(traceAt);
}
static void STDMETHODCALLTYPE createSrv(DevicePtr self,ID3D12Resource* r,const D3D12_SHADER_RESOURCE_VIEW_DESC* d,D3D12_CPU_DESCRIPTOR_HANDLE h) {
    viewCall<CreateShaderResourceView>(self,"CreateShaderResourceView",r,d,h);
}
// CreateUnorderedAccessView takes a counter resource before the description, so
// it cannot share viewCall's (resource, desc, handle) shape: forwarding that
// shape dropped the counter and shifted the description into the handle.
static void STDMETHODCALLTYPE createUav(DevicePtr self,ID3D12Resource* r,ID3D12Resource* counter,const D3D12_UNORDERED_ACCESS_VIEW_DESC* d,D3D12_CPU_DESCRIPTOR_HANDLE h) {
    using Fn=void(STDMETHODCALLTYPE*)(DevicePtr,ID3D12Resource*,ID3D12Resource*,const D3D12_UNORDERED_ACCESS_VIEW_DESC*,D3D12_CPU_DESCRIPTOR_HANDLE);
    D3D12_DIAG_HOOK_VOID(Fn,CreateUnorderedAccessView)call(self,r,counter,d,h); traceEndVoid(traceAt);
}
static void STDMETHODCALLTYPE createRtv(DevicePtr self,ID3D12Resource* r,const D3D12_RENDER_TARGET_VIEW_DESC* d,D3D12_CPU_DESCRIPTOR_HANDLE h) {
    viewCall<CreateRenderTargetView>(self,"CreateRenderTargetView",r,d,h);
}
static void STDMETHODCALLTYPE createDsv(DevicePtr self,ID3D12Resource* r,const D3D12_DEPTH_STENCIL_VIEW_DESC* d,D3D12_CPU_DESCRIPTOR_HANDLE h) {
    viewCall<CreateDepthStencilView>(self,"CreateDepthStencilView",r,d,h);
}
static void STDMETHODCALLTYPE createSampler(DevicePtr self,const D3D12_SAMPLER_DESC* d,D3D12_CPU_DESCRIPTOR_HANDLE h) {
    using Fn=void(STDMETHODCALLTYPE*)(DevicePtr,const D3D12_SAMPLER_DESC*,D3D12_CPU_DESCRIPTOR_HANDLE);
    D3D12_DIAG_HOOK_VOID(Fn,CreateSampler)call(self,d,h); traceEndVoid(traceAt);
}
static void STDMETHODCALLTYPE createCbv(DevicePtr self,const D3D12_CONSTANT_BUFFER_VIEW_DESC* d,D3D12_CPU_DESCRIPTOR_HANDLE h) {
    using Fn=void(STDMETHODCALLTYPE*)(DevicePtr,const D3D12_CONSTANT_BUFFER_VIEW_DESC*,D3D12_CPU_DESCRIPTOR_HANDLE);
    D3D12_DIAG_HOOK_VOID(Fn,CreateConstantBufferView)call(self,d,h); traceEndVoid(traceAt);
}

// ---- capability queries: the answers that pick a game's renderer path
static HRESULT STDMETHODCALLTYPE checkFeatureSupport(DevicePtr self,D3D12_FEATURE feature,void* data,UINT size) {
    using Fn=HRESULT(STDMETHODCALLTYPE*)(DevicePtr,D3D12_FEATURE,void*,UINT);
    D3D12_DIAG_HOOK(Fn,CheckFeatureSupport)HRESULT hr=call(self,feature,data,size); traceEnd(traceAt,hr);
    std::string detail=fmt("size=%u",size);
    // The answers a D3D12 game branches on before anything else: the shader
    // model it may use, whether the adapter is UMA, and the highest feature
    // level. Each is a plain field of the caller's struct.
    if(SUCCEEDED(hr)&&data) {
        if(feature==D3D12_FEATURE_SHADER_MODEL&&size>=sizeof(D3D12_FEATURE_DATA_SHADER_MODEL))
            detail=fmt("highest=0x%x",unsigned(static_cast<D3D12_FEATURE_DATA_SHADER_MODEL*>(data)->HighestShaderModel));
        else if(feature==D3D12_FEATURE_ARCHITECTURE&&size>=sizeof(D3D12_FEATURE_DATA_ARCHITECTURE)) {
            auto a=static_cast<D3D12_FEATURE_DATA_ARCHITECTURE*>(data);
            detail=fmt("node=%u tile=%d uma=%d ccnuma=%d",a->NodeIndex,a->TileBasedRenderer,a->UMA,a->CacheCoherentUMA);
        } else if(feature==D3D12_FEATURE_FEATURE_LEVELS&&size>=sizeof(D3D12_FEATURE_DATA_FEATURE_LEVELS)) {
            auto f=static_cast<D3D12_FEATURE_DATA_FEATURE_LEVELS*>(data);
            detail=fmt("max=0x%x",unsigned(f->MaxSupportedFeatureLevel));
        } else if(feature==D3D12_FEATURE_D3D12_OPTIONS5&&size>=sizeof(D3D12_FEATURE_DATA_D3D12_OPTIONS5)) {
            auto o=static_cast<D3D12_FEATURE_DATA_D3D12_OPTIONS5*>(data);
            detail=fmt("renderpasses=%d raytracing=%d",int(o->RenderPassesTier),int(o->RaytracingTier));
        } else if(feature==D3D12_FEATURE_GPU_VIRTUAL_ADDRESS_SUPPORT&&size>=sizeof(D3D12_FEATURE_DATA_GPU_VIRTUAL_ADDRESS_SUPPORT)) {
            auto g=static_cast<D3D12_FEATURE_DATA_GPU_VIRTUAL_ADDRESS_SUPPORT*>(data);
            detail=fmt("bits/resource=%u bits/process=%u",g->MaxGPUVirtualAddressBitsPerResource,g->MaxGPUVirtualAddressBitsPerProcess);
        }
    }
    std::string text=fmt("feature=%d(%s) size=%u %s",int(feature),featureName(feature),size,detail.c_str());
    if(FAILED(hr))report(false,fmt("CheckFeatureSupport %d/%u %s",int(feature),size,hex(hr).c_str()),"CheckFeatureSupport hr="+hex(hr)+" "+text);
    else report(true,fmt("CheckFeatureSupport %d/%u %s",int(feature),size,detail.c_str()),"CheckFeatureSupport "+text);
    return hr;
}

// ---- command queue: the calls whose failure leaves a frame never submitted
static void STDMETHODCALLTYPE queueExecuteCommandLists(DevicePtr self,UINT count,ID3D12CommandList* const* lists) {
    using Fn=void(STDMETHODCALLTYPE*)(DevicePtr,UINT,ID3D12CommandList* const*);
    D3D12_DIAG_HOOK_VOID(Fn,QueueExecuteCommandLists)call(self,count,lists); traceEndVoid(traceAt);
}
static HRESULT STDMETHODCALLTYPE queueSignal(DevicePtr self,ID3D12Fence* fence,UINT64 value) {
    using Fn=HRESULT(STDMETHODCALLTYPE*)(DevicePtr,ID3D12Fence*,UINT64);
    D3D12_DIAG_HOOK(Fn,QueueSignal)HRESULT hr=call(self,fence,value); traceEnd(traceAt,hr);
    D3D12_DIAG_FAILED("CommandQueue::Signal",fmt("%d",fence!=nullptr),fmt("fence=%d value=%llu",fence!=nullptr,(unsigned long long)value));
    return hr;
}
static HRESULT STDMETHODCALLTYPE queueWait(DevicePtr self,ID3D12Fence* fence,UINT64 value) {
    using Fn=HRESULT(STDMETHODCALLTYPE*)(DevicePtr,ID3D12Fence*,UINT64);
    D3D12_DIAG_HOOK(Fn,QueueWait)HRESULT hr=call(self,fence,value); traceEnd(traceAt,hr);
    D3D12_DIAG_FAILED("CommandQueue::Wait",fmt("%d",fence!=nullptr),fmt("fence=%d value=%llu",fence!=nullptr,(unsigned long long)value));
    return hr;
}

// ---- command list: Close/Reset decide whether a frame is ever submitted
static HRESULT STDMETHODCALLTYPE listClose(DevicePtr self) {
    using Fn=HRESULT(STDMETHODCALLTYPE*)(DevicePtr);
    D3D12_DIAG_HOOK(Fn,ListClose)HRESULT hr=call(self); traceEnd(traceAt,hr);
    D3D12_DIAG_FAILED("CommandList::Close","","");
    return hr;
}
static HRESULT STDMETHODCALLTYPE listReset(DevicePtr self,ID3D12CommandAllocator* allocator,ID3D12PipelineState* state) {
    using Fn=HRESULT(STDMETHODCALLTYPE*)(DevicePtr,ID3D12CommandAllocator*,ID3D12PipelineState*);
    D3D12_DIAG_HOOK(Fn,ListReset)HRESULT hr=call(self,allocator,state); traceEnd(traceAt,hr);
    D3D12_DIAG_FAILED("CommandList::Reset",fmt("%d/%d",allocator!=nullptr,state!=nullptr),fmt("allocator=%d state=%d",allocator!=nullptr,state!=nullptr));
    return hr;
}
static void STDMETHODCALLTYPE listSetPipelineState(DevicePtr self,ID3D12PipelineState* state) {
    using Fn=void(STDMETHODCALLTYPE*)(DevicePtr,ID3D12PipelineState*);
    D3D12_DIAG_HOOK_VOID(Fn,ListSetPipelineState)call(self,state); traceEndVoid(traceAt);
}
static void STDMETHODCALLTYPE listResourceBarrier(DevicePtr self,UINT count,const D3D12_RESOURCE_BARRIER* barriers) {
    using Fn=void(STDMETHODCALLTYPE*)(DevicePtr,UINT,const D3D12_RESOURCE_BARRIER*);
    D3D12_DIAG_HOOK_VOID(Fn,ListResourceBarrier)call(self,count,barriers); traceEndVoid(traceAt);
}
static void STDMETHODCALLTYPE listSetDescriptorHeaps(DevicePtr self,UINT count,ID3D12DescriptorHeap* const* heaps) {
    using Fn=void(STDMETHODCALLTYPE*)(DevicePtr,UINT,ID3D12DescriptorHeap* const*);
    D3D12_DIAG_HOOK_VOID(Fn,ListSetDescriptorHeaps)call(self,count,heaps); traceEndVoid(traceAt);
}
static void STDMETHODCALLTYPE listDrawInstanced(DevicePtr self,UINT vertices,UINT instances,UINT startVertex,UINT startInstance) {
    using Fn=void(STDMETHODCALLTYPE*)(DevicePtr,UINT,UINT,UINT,UINT);
    D3D12_DIAG_HOOK_VOID(Fn,ListDrawInstanced)call(self,vertices,instances,startVertex,startInstance); traceEndVoid(traceAt);
}
static void STDMETHODCALLTYPE listDrawIndexedInstanced(DevicePtr self,UINT indices,UINT instances,UINT startIndex,INT baseVertex,UINT startInstance) {
    using Fn=void(STDMETHODCALLTYPE*)(DevicePtr,UINT,UINT,UINT,INT,UINT);
    D3D12_DIAG_HOOK_VOID(Fn,ListDrawIndexedInstanced)call(self,indices,instances,startIndex,baseVertex,startInstance); traceEndVoid(traceAt);
}
static void STDMETHODCALLTYPE listDispatch(DevicePtr self,UINT x,UINT y,UINT z) {
    using Fn=void(STDMETHODCALLTYPE*)(DevicePtr,UINT,UINT,UINT);
    D3D12_DIAG_HOOK_VOID(Fn,ListDispatch)call(self,x,y,z); traceEndVoid(traceAt);
}
static void STDMETHODCALLTYPE listCopyResource(DevicePtr self,ID3D12Resource* dst,ID3D12Resource* src) {
    using Fn=void(STDMETHODCALLTYPE*)(DevicePtr,ID3D12Resource*,ID3D12Resource*);
    D3D12_DIAG_HOOK_VOID(Fn,ListCopyResource)call(self,dst,src); traceEndVoid(traceAt);
}
static void STDMETHODCALLTYPE listCopyBufferRegion(DevicePtr self,ID3D12Resource* dst,UINT64 dstOffset,ID3D12Resource* src,UINT64 srcOffset,UINT64 bytes) {
    using Fn=void(STDMETHODCALLTYPE*)(DevicePtr,ID3D12Resource*,UINT64,ID3D12Resource*,UINT64,UINT64);
    D3D12_DIAG_HOOK_VOID(Fn,ListCopyBufferRegion)call(self,dst,dstOffset,src,srcOffset,bytes); traceEndVoid(traceAt);
}
// CopyTextureRegion(pDst, DstX, DstY, DstZ, pSrc, pSrcBox): the destination
// position is three UINTs. The wrapper took one (a subresource index) before.
static void STDMETHODCALLTYPE listCopyTextureRegion(DevicePtr self,const D3D12_TEXTURE_COPY_LOCATION* dst,UINT dstX,UINT dstY,UINT dstZ,
        const D3D12_TEXTURE_COPY_LOCATION* src,const D3D12_BOX* box) {
    using Fn=void(STDMETHODCALLTYPE*)(DevicePtr,const D3D12_TEXTURE_COPY_LOCATION*,UINT,UINT,UINT,const D3D12_TEXTURE_COPY_LOCATION*,const D3D12_BOX*);
    D3D12_DIAG_HOOK_VOID(Fn,ListCopyTextureRegion)call(self,dst,dstX,dstY,dstZ,src,box); traceEndVoid(traceAt);
}
static void STDMETHODCALLTYPE listResolveSubresource(DevicePtr self,ID3D12Resource* dst,UINT dstSub,ID3D12Resource* src,UINT srcSub,DXGI_FORMAT format) {
    using Fn=void(STDMETHODCALLTYPE*)(DevicePtr,ID3D12Resource*,UINT,ID3D12Resource*,UINT,DXGI_FORMAT);
    D3D12_DIAG_HOOK_VOID(Fn,ListResolveSubresource)call(self,dst,dstSub,src,srcSub,format); traceEndVoid(traceAt);
}
static void STDMETHODCALLTYPE listOMSetRenderTargets(DevicePtr self,UINT count,const D3D12_CPU_DESCRIPTOR_HANDLE* rtvs,BOOL single,const D3D12_CPU_DESCRIPTOR_HANDLE* dsv) {
    using Fn=void(STDMETHODCALLTYPE*)(DevicePtr,UINT,const D3D12_CPU_DESCRIPTOR_HANDLE*,BOOL,const D3D12_CPU_DESCRIPTOR_HANDLE*);
    D3D12_DIAG_HOOK_VOID(Fn,ListOMSetRenderTargets)call(self,count,rtvs,single,dsv); traceEndVoid(traceAt);
}
static void STDMETHODCALLTYPE listClearRenderTargetView(DevicePtr self,D3D12_CPU_DESCRIPTOR_HANDLE rtv,const FLOAT colour[4],UINT rects,const D3D12_RECT* r) {
    using Fn=void(STDMETHODCALLTYPE*)(DevicePtr,D3D12_CPU_DESCRIPTOR_HANDLE,const FLOAT*,UINT,const D3D12_RECT*);
    D3D12_DIAG_HOOK_VOID(Fn,ListClearRenderTargetView)call(self,rtv,colour,rects,r); traceEndVoid(traceAt);
}
static void STDMETHODCALLTYPE listClearDepthStencilView(DevicePtr self,D3D12_CPU_DESCRIPTOR_HANDLE dsv,D3D12_CLEAR_FLAGS flags,FLOAT depth,UINT8 stencil,UINT rects,const D3D12_RECT* r) {
    using Fn=void(STDMETHODCALLTYPE*)(DevicePtr,D3D12_CPU_DESCRIPTOR_HANDLE,D3D12_CLEAR_FLAGS,FLOAT,UINT8,UINT,const D3D12_RECT*);
    D3D12_DIAG_HOOK_VOID(Fn,ListClearDepthStencilView)call(self,dsv,flags,depth,stencil,rects,r); traceEndVoid(traceAt);
}
static void STDMETHODCALLTYPE listExecuteIndirect(DevicePtr self,ID3D12CommandSignature* signature,UINT maxCount,ID3D12Resource* args,UINT64 argsOffset,ID3D12Resource* count,UINT64 countOffset) {
    using Fn=void(STDMETHODCALLTYPE*)(DevicePtr,ID3D12CommandSignature*,UINT,ID3D12Resource*,UINT64,ID3D12Resource*,UINT64);
    D3D12_DIAG_HOOK_VOID(Fn,ListExecuteIndirect)call(self,signature,maxCount,args,argsOffset,count,countOffset); traceEndVoid(traceAt);
}

// ---- fences and resources: the calls a frame's pacing and uploads go through
static HRESULT STDMETHODCALLTYPE fenceSetEventOnCompletion(DevicePtr self,UINT64 value,HANDLE event) {
    using Fn=HRESULT(STDMETHODCALLTYPE*)(DevicePtr,UINT64,HANDLE);
    D3D12_DIAG_HOOK(Fn,FenceSetEventOnCompletion)HRESULT hr=call(self,value,event); traceEnd(traceAt,hr);
    D3D12_DIAG_FAILED("Fence::SetEventOnCompletion",fmt("%llu/%d",(unsigned long long)value,event!=nullptr),
        fmt("value=%llu event=%d",(unsigned long long)value,event!=nullptr));
    return hr;
}
static HRESULT STDMETHODCALLTYPE fenceSignal(DevicePtr self,UINT64 value) {
    using Fn=HRESULT(STDMETHODCALLTYPE*)(DevicePtr,UINT64);
    D3D12_DIAG_HOOK(Fn,FenceSignal)HRESULT hr=call(self,value); traceEnd(traceAt,hr);
    D3D12_DIAG_FAILED("Fence::Signal",fmt("%llu",(unsigned long long)value),fmt("value=%llu",(unsigned long long)value));
    return hr;
}
static HRESULT STDMETHODCALLTYPE resourceMap(DevicePtr self,UINT sub,const D3D12_RANGE* read,void** data) {
    using Fn=HRESULT(STDMETHODCALLTYPE*)(DevicePtr,UINT,const D3D12_RANGE*,void**);
    D3D12_DIAG_HOOK(Fn,ResourceMap)HRESULT hr=call(self,sub,read,data); traceEnd(traceAt,hr);
    D3D12_DIAG_FAILED("Resource::Map",fmt("%u",sub),fmt("subresource=%u range=%d",sub,read!=nullptr));
    return hr;
}
static HRESULT STDMETHODCALLTYPE allocatorReset(DevicePtr self) {
    using Fn=HRESULT(STDMETHODCALLTYPE*)(DevicePtr);
    D3D12_DIAG_HOOK(Fn,AllocatorReset)HRESULT hr=call(self); traceEnd(traceAt,hr);
    D3D12_DIAG_FAILED("CommandAllocator::Reset","","");
    return hr;
}

// ---- the header decides each hooked slot's return kind ----
// Every hook's declared return type must equal the return type of the interface
// method it replaces in d3d12.h (C++ member declarations). A mismatch is a compile
// error, so a void method cannot be traced as HRESULT, and the reverse.
template<class M> struct MethodReturn;
template<class C,class R,class...A> struct MethodReturn<R(C::*)(A...)> { using type=R; };
template<class F> struct FunctionReturn;
template<class R,class...A> struct FunctionReturn<R(*)(A...)> { using type=R; };

// ---- the hooks each interface level gets
// ---- each hook matches its method in d3d12.h: arguments and return kind ----
// A hook takes (self, the method's arguments in order). Argument order, count and
// type are compared as types, so a wrapper that drops or swaps an argument is a
// compile error. The return type is not checked here.
template<class M> struct MethodArgs;
template<class C,class R,class...A> struct MethodArgs<R(C::*)(A...)> { using type=std::tuple<A...>; };
template<class F> struct HookArgs;
template<class R,class...A> struct HookArgs<R(*)(A...)> { using type=std::tuple<A...>; };
template<class T> struct DropSelf;
template<class H,class...T> struct DropSelf<std::tuple<H,T...>> { using type=std::tuple<T...>; using self=H; };
#define DIAG_PIN(Iface,Method,Hook) static_assert(\
    std::is_same<typename DropSelf<typename HookArgs<decltype(&Hook)>::type>::type,typename MethodArgs<decltype(&Iface::Method)>::type>::value&&\
    std::is_same<typename DropSelf<typename HookArgs<decltype(&Hook)>::type>::self,void*>::value&&\
    std::is_same<typename MethodReturn<decltype(&Iface::Method)>::type,typename FunctionReturn<decltype(&Hook)>::type>::value,\
    #Hook " must match " #Iface "::" #Method " in d3d12.h (arguments and return)")
DIAG_PIN(ID3D12Device,CreateCommandQueue,createCommandQueue);
DIAG_PIN(ID3D12Device,CreateCommandAllocator,createCommandAllocator);
DIAG_PIN(ID3D12Device,CreateCommandList,createCommandList);
DIAG_PIN(ID3D12Device,CreateGraphicsPipelineState,createGraphicsPipelineState);
DIAG_PIN(ID3D12Device,CreateComputePipelineState,createComputePipelineState);
DIAG_PIN(ID3D12Device,CheckFeatureSupport,checkFeatureSupport);
DIAG_PIN(ID3D12Device,CreateDescriptorHeap,createDescriptorHeap);
DIAG_PIN(ID3D12Device,CreateRootSignature,createRootSignature);
DIAG_PIN(ID3D12Device,CreateConstantBufferView,createCbv);
DIAG_PIN(ID3D12Device,CreateShaderResourceView,createSrv);
DIAG_PIN(ID3D12Device,CreateUnorderedAccessView,createUav);
DIAG_PIN(ID3D12Device,CreateRenderTargetView,createRtv);
DIAG_PIN(ID3D12Device,CreateDepthStencilView,createDsv);
DIAG_PIN(ID3D12Device,CreateSampler,createSampler);
DIAG_PIN(ID3D12Device,CreateCommittedResource,createCommittedResource);
DIAG_PIN(ID3D12Device,CreateHeap,createHeap);
DIAG_PIN(ID3D12Device,CreatePlacedResource,createPlacedResource);
DIAG_PIN(ID3D12Device,CreateReservedResource,createReservedResource);
DIAG_PIN(ID3D12Device,CreateFence,createFence);
DIAG_PIN(ID3D12Device,CreateQueryHeap,createQueryHeap);
DIAG_PIN(ID3D12Device,CreateCommandSignature,createCommandSignature);
DIAG_PIN(ID3D12Device2,CreatePipelineState,createPipelineStateStream);
DIAG_PIN(ID3D12CommandQueue,ExecuteCommandLists,queueExecuteCommandLists);
DIAG_PIN(ID3D12CommandQueue,Signal,queueSignal);
DIAG_PIN(ID3D12CommandQueue,Wait,queueWait);
DIAG_PIN(ID3D12GraphicsCommandList,Close,listClose);
DIAG_PIN(ID3D12GraphicsCommandList,Reset,listReset);
DIAG_PIN(ID3D12GraphicsCommandList,SetPipelineState,listSetPipelineState);
DIAG_PIN(ID3D12GraphicsCommandList,ResourceBarrier,listResourceBarrier);
DIAG_PIN(ID3D12GraphicsCommandList,SetDescriptorHeaps,listSetDescriptorHeaps);
DIAG_PIN(ID3D12GraphicsCommandList,DrawInstanced,listDrawInstanced);
DIAG_PIN(ID3D12GraphicsCommandList,DrawIndexedInstanced,listDrawIndexedInstanced);
DIAG_PIN(ID3D12GraphicsCommandList,Dispatch,listDispatch);
DIAG_PIN(ID3D12GraphicsCommandList,CopyResource,listCopyResource);
DIAG_PIN(ID3D12GraphicsCommandList,CopyBufferRegion,listCopyBufferRegion);
DIAG_PIN(ID3D12GraphicsCommandList,CopyTextureRegion,listCopyTextureRegion);
DIAG_PIN(ID3D12GraphicsCommandList,ResolveSubresource,listResolveSubresource);
DIAG_PIN(ID3D12GraphicsCommandList,OMSetRenderTargets,listOMSetRenderTargets);
DIAG_PIN(ID3D12GraphicsCommandList,ClearRenderTargetView,listClearRenderTargetView);
DIAG_PIN(ID3D12GraphicsCommandList,ClearDepthStencilView,listClearDepthStencilView);
DIAG_PIN(ID3D12GraphicsCommandList,ExecuteIndirect,listExecuteIndirect);
DIAG_PIN(ID3D12Fence,SetEventOnCompletion,fenceSetEventOnCompletion);
DIAG_PIN(ID3D12Fence,Signal,fenceSignal);
DIAG_PIN(ID3D12CommandAllocator,Reset,allocatorReset);
DIAG_PIN(ID3D12Resource,Map,resourceMap);

inline const Patch* devicePatches(size_t& count){
    static const Patch table[]={
        {CreateCommandQueue,(void*)&createCommandQueue},{CreateCommandAllocator,(void*)&createCommandAllocator},
        {CreateGraphicsPipelineState,(void*)&createGraphicsPipelineState},
        {CreateComputePipelineState,(void*)&createComputePipelineState},{CreateCommandList,(void*)&createCommandList},{CheckFeatureSupport,(void*)&checkFeatureSupport},
        {CreateDescriptorHeap,(void*)&createDescriptorHeap},{CreateRootSignature,(void*)&createRootSignature},
        {CreateConstantBufferView,(void*)&createCbv},{CreateShaderResourceView,(void*)&createSrv},
        {CreateUnorderedAccessView,(void*)&createUav},{CreateRenderTargetView,(void*)&createRtv},
        {CreateDepthStencilView,(void*)&createDsv},{CreateSampler,(void*)&createSampler},
        {CreateCommittedResource,(void*)&createCommittedResource},{CreateHeap,(void*)&createHeap},
        {CreatePlacedResource,(void*)&createPlacedResource},{CreateReservedResource,(void*)&createReservedResource},
        {CreateFence,(void*)&createFence},{CreateQueryHeap,(void*)&createQueryHeap},
        {CreateCommandSignature,(void*)&createCommandSignature}};
    count=sizeof table/sizeof *table;return table;
}
inline const Patch* queuePatches(size_t& count){
    static const Patch table[]={{QueueExecuteCommandLists,(void*)&queueExecuteCommandLists},
        {QueueSignal,(void*)&queueSignal},{QueueWait,(void*)&queueWait}};
    count=sizeof table/sizeof *table;return table;
}
inline const Patch* listPatches(size_t& count){
    static const Patch table[]={{ListClose,(void*)&listClose},{ListReset,(void*)&listReset},
        {ListSetPipelineState,(void*)&listSetPipelineState},{ListResourceBarrier,(void*)&listResourceBarrier},
        {ListSetDescriptorHeaps,(void*)&listSetDescriptorHeaps},{ListDrawInstanced,(void*)&listDrawInstanced},
        {ListDrawIndexedInstanced,(void*)&listDrawIndexedInstanced},{ListDispatch,(void*)&listDispatch},
        {ListCopyResource,(void*)&listCopyResource},{ListCopyBufferRegion,(void*)&listCopyBufferRegion},
        {ListCopyTextureRegion,(void*)&listCopyTextureRegion},{ListResolveSubresource,(void*)&listResolveSubresource},
        {ListOMSetRenderTargets,(void*)&listOMSetRenderTargets},{ListClearRenderTargetView,(void*)&listClearRenderTargetView},
        {ListClearDepthStencilView,(void*)&listClearDepthStencilView},{ListExecuteIndirect,(void*)&listExecuteIndirect}};
    count=sizeof table/sizeof *table;return table;
}
inline const Patch* fencePatches(size_t& count){
    static const Patch table[]={{FenceSetEventOnCompletion,(void*)&fenceSetEventOnCompletion},{FenceSignal,(void*)&fenceSignal}};
    count=sizeof table/sizeof *table;return table;
}
inline const Patch* resourcePatches(size_t& count){
    static const Patch table[]={{ResourceMap,(void*)&resourceMap}};
    count=sizeof table/sizeof *table;return table;
}
inline const Patch* allocatorPatches(size_t& count){
    static const Patch table[]={{AllocatorReset,(void*)&allocatorReset}};
    count=sizeof table/sizeof *table;return table;
}
// Patch the object class a successful creation returned, at the interface
// level the caller asked for. A creation the guest later QIs to a higher level
// is patched then, never by writing a slot the lower vtable lacks.
template<class T> inline void adoptObject(T* object,const Patch* patches,size_t count) {
    if(object&&patches&&count)patchClass(*reinterpret_cast<void***>(object),patches,count);
}
// The table is fetched before the call: passing queuePatches(n) and n in one
// argument list leaves the order unspecified, and the count read first is 0.
inline void adoptQueue(ID3D12CommandQueue* queue) {
    if(!queue)return;
    size_t n=0;const Patch* patches=queuePatches(n);adoptObject(queue,patches,n);
}
inline void adoptList(ID3D12GraphicsCommandList* list) {
    if(!list)return;
    size_t n=0;const Patch* patches=listPatches(n);adoptObject(list,patches,n);
}
inline void adoptFence(ID3D12Fence* fence) {
    if(!fence)return;
    size_t n=0;const Patch* patches=fencePatches(n);adoptObject(fence,patches,n);
}
inline void adoptAllocator(ID3D12CommandAllocator* allocator) {
    if(!allocator)return;
    size_t n=0;const Patch* patches=allocatorPatches(n);adoptObject(allocator,patches,n);
}
inline void adoptResource(ID3D12Resource* resource) {
    if(!resource)return;
    size_t n=0;const Patch* patches=resourcePatches(n);adoptObject(resource,patches,n);
}
// ---- entry points
inline void configure(Sink s){sink=s;}
inline void traceDxilProbe() {
    HMODULE module=GetModuleHandleW(L"dxil.dll");
    if(module){emit("trace dxil.dll probe=GetModuleHandleW success");return;}
    SetLastError(ERROR_MOD_NOT_FOUND);
    HMODULE probe=LoadLibraryW(L"dxil.dll");
    DWORD error=probe?ERROR_SUCCESS:GetLastError();
    emit(fmt("trace dxil.dll probe=LoadLibraryW %s error=%lu",probe?"success":"missing",(unsigned long)error));
    if(probe)FreeLibrary(probe);
}
inline std::atomic<bool> traceCapsLogged{false};
inline void traceCapabilities(ID3D12Device* device) {
    if(!traceOn.load(std::memory_order_acquire)||traceCapsLogged.exchange(true,std::memory_order_acq_rel))return;
    using CheckFn=HRESULT(STDMETHODCALLTYPE*)(ID3D12Device*,D3D12_FEATURE,void*,UINT);
    auto check=reinterpret_cast<CheckFn>(original(device,CheckFeatureSupport));
    if(!check){emit("trace caps CheckFeatureSupport unavailable");return;}
    const D3D_SHADER_MODEL models[]={static_cast<D3D_SHADER_MODEL>(0x68),D3D_SHADER_MODEL_6_7,
        D3D_SHADER_MODEL_6_6,D3D_SHADER_MODEL_6_5,D3D_SHADER_MODEL_6_4,D3D_SHADER_MODEL_6_3,
        D3D_SHADER_MODEL_6_2,D3D_SHADER_MODEL_6_1,D3D_SHADER_MODEL_6_0,D3D_SHADER_MODEL_5_1};
    D3D12_FEATURE_DATA_SHADER_MODEL shaderModel{};
    HRESULT shaderHr=E_FAIL;
    for(D3D_SHADER_MODEL model:models) {
        shaderModel.HighestShaderModel=model;
        shaderHr=check(device,D3D12_FEATURE_SHADER_MODEL,&shaderModel,sizeof shaderModel);
        if(SUCCEEDED(shaderHr))break;
    }
    D3D12_FEATURE_DATA_D3D12_OPTIONS options{};
    HRESULT optionsHr=check(device,D3D12_FEATURE_D3D12_OPTIONS,&options,sizeof options);
    D3D12_FEATURE_DATA_D3D12_OPTIONS1 options1{};
    HRESULT options1Hr=check(device,D3D12_FEATURE_D3D12_OPTIONS1,&options1,sizeof options1);
    D3D12_FEATURE_DATA_D3D12_OPTIONS4 options4{};
    HRESULT options4Hr=check(device,D3D12_FEATURE_D3D12_OPTIONS4,&options4,sizeof options4);
    const D3D_ROOT_SIGNATURE_VERSION rootVersions[]={static_cast<D3D_ROOT_SIGNATURE_VERSION>(0x3),
        D3D_ROOT_SIGNATURE_VERSION_1_1,D3D_ROOT_SIGNATURE_VERSION_1_0};
    D3D12_FEATURE_DATA_ROOT_SIGNATURE root{};
    HRESULT rootHr=E_FAIL;
    for(D3D_ROOT_SIGNATURE_VERSION version:rootVersions) {
        root.HighestVersion=version;
        rootHr=check(device,D3D12_FEATURE_ROOT_SIGNATURE,&root,sizeof root);
        if(SUCCEEDED(rootHr))break;
    }
    const unsigned sm=SUCCEEDED(shaderHr)?unsigned(shaderModel.HighestShaderModel):0;
    emit(fmt("trace caps shader-model=0x%x hr=%s binding-tier=%d options-hr=%s wave-ops=%d int64=%d options1-hr=%s native16=%d options4-hr=%s root-signature=0x%x root-hr=%s",
        sm,hex(shaderHr).c_str(),int(options.ResourceBindingTier),hex(optionsHr).c_str(),int(options1.WaveOps),int(options1.Int64ShaderOps),
        hex(options1Hr).c_str(),int(options4.Native16BitShaderOpsSupported),hex(options4Hr).c_str(),unsigned(root.HighestVersion),hex(rootHr).c_str()));
}
// The stream-path hook goes only through the vtable of a pointer that really
// implements ID3D12Device2. ID3D12Device has 44 methods (slots 0-43), so slot 47
// is not a slot of its table; a device without ID3D12Device2 is skipped, logged.
inline void adoptStreamPath(IUnknown* device) {
    ID3D12Device2* device2=nullptr;
    if(FAILED(device->QueryInterface(__uuidof(ID3D12Device2),reinterpret_cast<void**>(&device2)))||!device2) {
        emit("diagnostics: device has no ID3D12Device2; CreatePipelineState stream hook not installed");
        return;
    }
    const Patch stream{createPipelineStateStreamSlot,(void*)&createPipelineStateStream};
    patchClass(*reinterpret_cast<void***>(device2),&stream,1);
    device2->Release();
}
// Called with every device Play gives a guest. Logs the answers that pick a
// game's renderer path: shader model (SM6 availability), UMA/tile-based
// architecture, feature levels, and the adapter LUID.
inline void adopt(ID3D12Device* device) {
    if(!device||!sink)return;
    if(!traceChecked.exchange(true,std::memory_order_acq_rel)) {
        traceOn.store(set_trace_requested&&set_trace_requested(),std::memory_order_release);
        if(traceOn.load(std::memory_order_acquire)) {
            emit("trace on (LocalState\\d3d12trace.txt): the last hooked calls are kept and flushed after a fault");
            traceDxilProbe();
        }
        bool dumpReq=false;
        if(set_shader_dump_requested) dumpReq=set_shader_dump_requested();
        else {
            wchar_t envBuf[16]{};
            DWORD n=GetEnvironmentVariableW(L"D3D12_DIAG_SHADER_DUMP",envBuf,16);
            if(n==1&&envBuf[0]==L'1') dumpReq=true;
        }
        if(dumpReq) {
            shaderDumpOptIn.store(true,std::memory_order_release);
        }
        if(isShaderDumpEnabled()) {
            emit(dumpReq
                ?"pso-shader-dump on (LocalState\\d3d12shaderdump.txt): dumping rejected PSO shaders"
                :"pso-shader-dump on (via LocalState\\d3d12trace.txt): dumping rejected PSO shaders");
        }
    }
    size_t count=0;const Patch* patches=devicePatches(count);
    if(!patchClass(*reinterpret_cast<void***>(device),patches,count))return;
    adoptStreamPath(device);
    traceCapabilities(device);
    emit(fmt("diagnostics on: failed D3D12 create/query/submit calls are logged once per distinct call (caps %llu/%llu)",
        (unsigned long long)kMaxFailures,(unsigned long long)kMaxProbes));
    report(true,"device node count",fmt("device nodes=%u",device->GetNodeCount()));
    // Shader model decides whether a game may use SM6.x and mesh shaders; the
    // architecture answer (UMA, tile-based) picks the memory strategy.
    D3D12_FEATURE_DATA_SHADER_MODEL shaderModel{};
    shaderModel.HighestShaderModel=D3D_SHADER_MODEL_6_6;
    device->CheckFeatureSupport(D3D12_FEATURE_SHADER_MODEL,&shaderModel,sizeof shaderModel);
    D3D12_FEATURE_DATA_ARCHITECTURE architecture{};
    device->CheckFeatureSupport(D3D12_FEATURE_ARCHITECTURE,&architecture,sizeof architecture);
    D3D12_FEATURE_DATA_D3D12_OPTIONS options{};
    device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS,&options,sizeof options);
    D3D12_FEATURE_DATA_D3D12_OPTIONS5 options5{};
    device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5,&options5,sizeof options5);
    D3D12_FEATURE_DATA_GPU_VIRTUAL_ADDRESS_SUPPORT gpuVa{};
    device->CheckFeatureSupport(D3D12_FEATURE_GPU_VIRTUAL_ADDRESS_SUPPORT,&gpuVa,sizeof gpuVa);
    report(true,"device removed reason",fmt("device removed reason=0x%08lx",(unsigned long)device->GetDeviceRemovedReason()));
    LUID luid=device->GetAdapterLuid();
    report(true,"adapter luid",fmt("adapter luid=%08lx:%08lx",(unsigned long)luid.HighPart,(unsigned long)luid.LowPart));
}
#undef D3D12_DIAG_HOOK
#undef D3D12_DIAG_FAILED
}
