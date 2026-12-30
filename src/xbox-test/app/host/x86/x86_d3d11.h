// SPDX-License-Identifier: GPL-3.0-or-later
// PE32 D3D11 imports and COM proxy marshalling onto the host's 64-bit D3D11.
// Phase 1 is device and swapchain creation plus the draw path a 2D game uses.
// Phase 2 adds depth-stencil views, mip/array/BC textures and boxed updates,
// direction-aware Map, queries, copies, instancing and swapchain fullscreen state.
// Phase 3 adds 1D/3D textures, UAVs, geometry/compute shaders, the GS/CS stage binds, compute and
// indirect dispatch, CheckFeatureSupport, the common Get* state readers and GetDevice/GetResource/GetDesc.
// Phase 4 adds deferred contexts and command lists, UAV clears and the remaining GS/CS Get* readers.
// Phase 5 adds PrivateData/ExceptionMode, remaining stage/IA/OM getters, stream-out, MinLOD and tessellation (HS/DS).
// Phase 6 adds dxgi.dll (CreateDXGIFactory/1) and the IDXGIFactory/1, IDXGIAdapter/1, IDXGIOutput and IDXGIDevice/1 proxies,
// the shared IDXGIObject slots, and the device/adapter/output links between them and ID3D11Device and IDXGISwapChain.
// Every other vtable slot is a named gap: it logs "x86 D3D11 gap: Interface::Method"
// and returns E_NOTIMPL, the same rule the D3D9 bridge applies.
//
// Slot order comes from the SDK vtables (see tests/x86-d3d11-slots.cpp, which
// proves each bridged slot with offsetof under CINTERFACE). Argument counts are
// x86 stdcall DWORD slots, this included.
#pragma once
#include <algorithm>
#include <cstring>
#include <initializer_list>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <tuple>
#include <vector>
#include "x86com.h"
#include "x86_d3d9.h"
#if defined(_WIN32)
#include <windows.h>
#pragma push_macro("WINAPI_FAMILY")
#undef WINAPI_FAMILY
#define WINAPI_FAMILY WINAPI_FAMILY_DESKTOP_APP
#include <d3d11.h>
#include <dxgi.h>
#pragma pop_macro("WINAPI_FAMILY")
namespace x86 {
inline constexpr uint32_t D3D11_GAP_HRESULT = 0x80004001u;

// Vtable member order (IUnknown first) and stack-slot counts, from the SDK.
inline constexpr const char* const kD3D11SwapChainNames[] = {"QueryInterface","AddRef","Release","SetPrivateData","SetPrivateDataInterface","GetPrivateData","GetParent","GetDevice","Present","GetBuffer","SetFullscreenState","GetFullscreenState","GetDesc","ResizeBuffers","ResizeTarget","GetContainingOutput","GetFrameStatistics","GetLastPresentCount"};
inline constexpr unsigned kD3D11SwapChainArgc[] = {3,1,1,4,3,4,3,3,3,4,3,3,2,6,2,2,2,2};
inline constexpr const char* const kD3D11DeviceNames[] = {"QueryInterface","AddRef","Release","CreateBuffer","CreateTexture1D","CreateTexture2D","CreateTexture3D","CreateShaderResourceView","CreateUnorderedAccessView","CreateRenderTargetView","CreateDepthStencilView","CreateInputLayout","CreateVertexShader","CreateGeometryShader","CreateGeometryShaderWithStreamOutput","CreatePixelShader","CreateHullShader","CreateDomainShader","CreateComputeShader","CreateClassLinkage","CreateBlendState","CreateDepthStencilState","CreateRasterizerState","CreateSamplerState","CreateQuery","CreatePredicate","CreateCounter","CreateDeferredContext","OpenSharedResource","CheckFormatSupport","CheckMultisampleQualityLevels","CheckCounterInfo","CheckCounter","CheckFeatureSupport","GetPrivateData","SetPrivateData","SetPrivateDataInterface","GetFeatureLevel","GetCreationFlags","GetDeviceRemovedReason","GetImmediateContext","SetExceptionMode","GetExceptionMode"};
inline constexpr unsigned kD3D11DeviceArgc[] = {3,1,1,4,4,4,4,4,4,4,4,6,5,5,10,5,5,5,5,2,3,3,3,3,3,3,3,3,4,3,4,2,10,4,4,4,3,1,1,1,2,2,1};
inline constexpr const char* const kD3D11ContextNames[] = {"QueryInterface","AddRef","Release","GetDevice","GetPrivateData","SetPrivateData","SetPrivateDataInterface","VSSetConstantBuffers","PSSetShaderResources","PSSetShader","PSSetSamplers","VSSetShader","DrawIndexed","Draw","Map","Unmap","PSSetConstantBuffers","IASetInputLayout","IASetVertexBuffers","IASetIndexBuffer","DrawIndexedInstanced","DrawInstanced","GSSetConstantBuffers","GSSetShader","IASetPrimitiveTopology","VSSetShaderResources","VSSetSamplers","Begin","End","GetData","SetPredication","GSSetShaderResources","GSSetSamplers","OMSetRenderTargets","OMSetRenderTargetsAndUnorderedAccessViews","OMSetBlendState","OMSetDepthStencilState","SOSetTargets","DrawAuto","DrawIndexedInstancedIndirect","DrawInstancedIndirect","Dispatch","DispatchIndirect","RSSetState","RSSetViewports","RSSetScissorRects","CopySubresourceRegion","CopyResource","UpdateSubresource","CopyStructureCount","ClearRenderTargetView","ClearUnorderedAccessViewUint","ClearUnorderedAccessViewFloat","ClearDepthStencilView","GenerateMips","SetResourceMinLOD","GetResourceMinLOD","ResolveSubresource","ExecuteCommandList","HSSetShaderResources","HSSetShader","HSSetSamplers","HSSetConstantBuffers","DSSetShaderResources","DSSetShader","DSSetSamplers","DSSetConstantBuffers","CSSetShaderResources","CSSetUnorderedAccessViews","CSSetShader","CSSetSamplers","CSSetConstantBuffers","VSGetConstantBuffers","PSGetShaderResources","PSGetShader","PSGetSamplers","VSGetShader","PSGetConstantBuffers","IAGetInputLayout","IAGetVertexBuffers","IAGetIndexBuffer","GSGetConstantBuffers","GSGetShader","IAGetPrimitiveTopology","VSGetShaderResources","VSGetSamplers","GetPredication","GSGetShaderResources","GSGetSamplers","OMGetRenderTargets","OMGetRenderTargetsAndUnorderedAccessViews","OMGetBlendState","OMGetDepthStencilState","SOGetTargets","RSGetState","RSGetViewports","RSGetScissorRects","HSGetShaderResources","HSGetShader","HSGetSamplers","HSGetConstantBuffers","DSGetShaderResources","DSGetShader","DSGetSamplers","DSGetConstantBuffers","CSGetShaderResources","CSGetUnorderedAccessViews","CSGetShader","CSGetSamplers","CSGetConstantBuffers","ClearState","Flush","GetType","GetContextFlags","FinishCommandList"};
inline constexpr unsigned kD3D11ContextArgc[] = {3,1,1,2,4,4,3,4,4,4,4,4,4,3,6,3,4,2,6,4,6,5,4,4,2,4,4,2,2,5,3,4,4,4,8,4,3,4,1,3,3,4,3,2,3,3,9,3,7,4,3,3,3,5,2,3,2,6,3,4,4,4,4,4,4,4,4,4,5,4,4,4,4,4,4,4,4,4,2,6,4,4,4,2,4,4,3,4,4,4,7,4,3,3,2,3,3,4,4,4,4,4,4,4,4,4,4,4,4,4,1,1,1,1,3};
inline constexpr const char* const kD3D11ResourceNames[] = {"QueryInterface","AddRef","Release","GetDevice","GetPrivateData","SetPrivateData","SetPrivateDataInterface","GetType","SetEvictionPriority","GetEvictionPriority","GetDesc"};
inline constexpr unsigned kD3D11ResourceArgc[] = {3,1,1,2,4,4,3,2,2,1,2};
inline constexpr const char* const kD3D11ViewNames[] = {"QueryInterface","AddRef","Release","GetDevice","GetPrivateData","SetPrivateData","SetPrivateDataInterface","GetResource","GetDesc"};
inline constexpr unsigned kD3D11ViewArgc[] = {3,1,1,2,4,4,3,2,2};
// ID3D11Query: ID3D11DeviceChild + ID3D11Asynchronous::GetDataSize + ID3D11Query::GetDesc.
inline constexpr const char* const kD3D11QueryNames[] = {"QueryInterface","AddRef","Release","GetDevice","GetPrivateData","SetPrivateData","SetPrivateDataInterface","GetDataSize","GetDesc"};
inline constexpr unsigned kD3D11QueryArgc[] = {3,1,1,2,4,4,3,1,2};
inline constexpr const char* const kD3D11ChildNames[] = {"QueryInterface","AddRef","Release","GetDevice","GetPrivateData","SetPrivateData","SetPrivateDataInterface"};
inline constexpr unsigned kD3D11ChildArgc[] = {3,1,1,2,4,4,3};
// ID3D11CommandList: ID3D11DeviceChild + GetContextFlags.
inline constexpr const char* const kD3D11CommandListNames[] = {"QueryInterface","AddRef","Release","GetDevice","GetPrivateData","SetPrivateData","SetPrivateDataInterface","GetContextFlags"};
inline constexpr unsigned kD3D11CommandListArgc[] = {3,1,1,2,4,4,3,1};
inline constexpr const char* const kD3D11StateNames[] = {"QueryInterface","AddRef","Release","GetDevice","GetPrivateData","SetPrivateData","SetPrivateDataInterface","GetDesc"};
inline constexpr unsigned kD3D11StateArgc[] = {3,1,1,2,4,4,3,2};
// Phase 6: every DXGI interface starts with IDXGIObject (SetPrivateData, SetPrivateDataInterface, GetPrivateData, GetParent).
inline constexpr const char* const kDxgiFactoryNames[] = {"QueryInterface","AddRef","Release","SetPrivateData","SetPrivateDataInterface","GetPrivateData","GetParent","EnumAdapters","MakeWindowAssociation","GetWindowAssociation","CreateSwapChain","CreateSoftwareAdapter"};
inline constexpr unsigned kDxgiFactoryArgc[] = {3,1,1,4,3,4,3,3,3,2,4,3};
inline constexpr const char* const kDxgiFactory1Names[] = {"QueryInterface","AddRef","Release","SetPrivateData","SetPrivateDataInterface","GetPrivateData","GetParent","EnumAdapters","MakeWindowAssociation","GetWindowAssociation","CreateSwapChain","CreateSoftwareAdapter","EnumAdapters1","IsCurrent"};
inline constexpr unsigned kDxgiFactory1Argc[] = {3,1,1,4,3,4,3,3,3,2,4,3,3,1};
inline constexpr const char* const kDxgiAdapterNames[] = {"QueryInterface","AddRef","Release","SetPrivateData","SetPrivateDataInterface","GetPrivateData","GetParent","EnumOutputs","GetDesc","CheckInterfaceSupport"};
inline constexpr unsigned kDxgiAdapterArgc[] = {3,1,1,4,3,4,3,3,2,3};
inline constexpr const char* const kDxgiAdapter1Names[] = {"QueryInterface","AddRef","Release","SetPrivateData","SetPrivateDataInterface","GetPrivateData","GetParent","EnumOutputs","GetDesc","CheckInterfaceSupport","GetDesc1"};
inline constexpr unsigned kDxgiAdapter1Argc[] = {3,1,1,4,3,4,3,3,2,3,2};
inline constexpr const char* const kDxgiOutputNames[] = {"QueryInterface","AddRef","Release","SetPrivateData","SetPrivateDataInterface","GetPrivateData","GetParent","GetDesc","GetDisplayModeList","FindClosestMatchingMode","WaitForVBlank","TakeOwnership","ReleaseOwnership","GetGammaControlCapabilities","SetGammaControl","GetGammaControl","SetDisplaySurface","GetDisplaySurfaceData","GetFrameStatistics"};
inline constexpr unsigned kDxgiOutputArgc[] = {3,1,1,4,3,4,3,2,5,4,1,3,1,2,2,2,2,2,2};
inline constexpr const char* const kDxgiDeviceNames[] = {"QueryInterface","AddRef","Release","SetPrivateData","SetPrivateDataInterface","GetPrivateData","GetParent","GetAdapter","CreateSurface","QueryResourceResidency","SetGPUThreadPriority","GetGPUThreadPriority"};
inline constexpr unsigned kDxgiDeviceArgc[] = {3,1,1,4,3,4,3,2,6,4,2,2};
inline constexpr const char* const kDxgiDevice1Names[] = {"QueryInterface","AddRef","Release","SetPrivateData","SetPrivateDataInterface","GetPrivateData","GetParent","GetAdapter","CreateSurface","QueryResourceResidency","SetGPUThreadPriority","GetGPUThreadPriority","SetMaximumFrameLatency","GetMaximumFrameLatency"};
inline constexpr unsigned kDxgiDevice1Argc[] = {3,1,1,4,3,4,3,2,6,4,2,2,2,2};
// DXGI_ADAPTER_DESC, DXGI_ADAPTER_DESC1 and DXGI_OUTPUT_DESC hold SIZE_T / HMONITOR members, which the 64-bit host
// widens, so the PE32 guest's structs are written field by field at these sizes (tests/x86-d3d11-slots.cpp proves them on i686).
inline constexpr uint32_t kDxgiAdapterDescSize = 292, kDxgiAdapterDesc1Size = 296, kDxgiOutputDescSize = 92;
// The one virtual monitor the x86 user32 routes report (MonitorFromWindow, GetMonitorInfo): what any host HMONITOR becomes.
inline constexpr uint32_t kDxgiGuestMonitor = 0xCE000001u;
inline constexpr uint32_t kDxgiErrorInvalidCall = 0x887A0001u, kDxgiErrorMoreData = 0x887A0003u;
// CheckFeatureSupport answers the plain-data queries below, each with the host struct's size. Every field is a
// DWORD (BOOL, UINT, enum or DXGI_FORMAT), so the PE32 guest layout is the host layout. Other features are gaps.
struct D3d11FeatureSize { D3D11_FEATURE feature; uint32_t size; };
inline constexpr D3d11FeatureSize kD3D11Features[] = {
    {D3D11_FEATURE_THREADING, sizeof(D3D11_FEATURE_DATA_THREADING)},
    {D3D11_FEATURE_DOUBLES, sizeof(D3D11_FEATURE_DATA_DOUBLES)},
    {D3D11_FEATURE_FORMAT_SUPPORT, sizeof(D3D11_FEATURE_DATA_FORMAT_SUPPORT)},
    {D3D11_FEATURE_FORMAT_SUPPORT2, sizeof(D3D11_FEATURE_DATA_FORMAT_SUPPORT2)},
    {D3D11_FEATURE_D3D10_X_HARDWARE_OPTIONS, sizeof(D3D11_FEATURE_DATA_D3D10_X_HARDWARE_OPTIONS)},
    {D3D11_FEATURE_D3D11_OPTIONS, sizeof(D3D11_FEATURE_DATA_D3D11_OPTIONS)},
    {D3D11_FEATURE_ARCHITECTURE_INFO, sizeof(D3D11_FEATURE_DATA_ARCHITECTURE_INFO)},
    {D3D11_FEATURE_D3D9_OPTIONS, sizeof(D3D11_FEATURE_DATA_D3D9_OPTIONS)},
    {D3D11_FEATURE_SHADER_MIN_PRECISION_SUPPORT, sizeof(D3D11_FEATURE_DATA_SHADER_MIN_PRECISION_SUPPORT)},
    {D3D11_FEATURE_D3D9_SHADOW_SUPPORT, sizeof(D3D11_FEATURE_DATA_D3D9_SHADOW_SUPPORT)},
    {D3D11_FEATURE_D3D11_OPTIONS1, sizeof(D3D11_FEATURE_DATA_D3D11_OPTIONS1)},
    {D3D11_FEATURE_D3D9_SIMPLE_INSTANCING_SUPPORT, sizeof(D3D11_FEATURE_DATA_D3D9_SIMPLE_INSTANCING_SUPPORT)},
    {D3D11_FEATURE_MARKER_SUPPORT, sizeof(D3D11_FEATURE_DATA_MARKER_SUPPORT)},
    {D3D11_FEATURE_D3D9_OPTIONS1, sizeof(D3D11_FEATURE_DATA_D3D9_OPTIONS1)},
};

// The gap for an unbridged slot, and for a bridged slot's unsupported input.
inline uint32_t d3d11_unbridged(Host& h, Proxy& p, const char* method) {
    std::string where = std::string(p.iface) + "::" + method;
    char line[256]; snprintf(line, sizeof line, "x86 D3D11 gap: %s", where.c_str());
    if (h.tee) h.tee(line);
    return D3D11_GAP_HRESULT;
}
inline void d3d11_gap_text(Host& h, const char* where) {
    char line[256]; snprintf(line, sizeof line, "x86 D3D11 gap: %s", where);
    if (h.tee) h.tee(line);
}
template<class T> inline T* d3d11_as(void* host) { return static_cast<T*>(static_cast<IUnknown*>(host)); }
inline ID3D11Device* d3d11_device(Proxy& p) { return d3d11_as<ID3D11Device>(p.host); }
inline ID3D11DeviceContext* d3d11_context(Proxy& p) { return d3d11_as<ID3D11DeviceContext>(p.host); }
template<class T> inline T* d3d11_obj(ComSpace& s, uint32_t guest) { return guest ? d3d11_as<T>(s.by_guest(guest).host) : nullptr; }
// Reads a guest array of interface pointers (a count bounded by the API's slot limit).
template<class T> inline bool d3d11_objects(ComSpace& s, Cpu& c, uint32_t array, uint32_t count, std::vector<T*>& out, uint32_t limit) {
    if (count > limit || (count && !array)) return false;
    out.assign(count, nullptr);
    for (uint32_t i = 0; i < count; ++i) { uint32_t g = c.mem.r32(array + 4 * i); out[i] = g ? d3d11_as<T>(s.by_guest(g).host) : nullptr; }
    return true;
}
// Writes a created object's guest proxy to `out`; a null out drops the host reference.
template<class T> inline uint32_t d3d11_out(ComSpace& s, Cpu& c, uint32_t out, const char* iface, HRESULT hr, T* object) {
    if (!out) { if (object) object->Release(); return uint32_t(hr); }
    // A bad guest pointer faults here, before a proxy takes the host reference, so nothing leaks.
    try { c.mem.w32(out, 0); } catch (...) { if (object) object->Release(); throw; }
    c.mem.w32(out, SUCCEEDED(hr) && object ? d3d9_wrap(s, c, iface, object) : 0);
    return uint32_t(hr);
}
inline std::string d3d11_cstring(Cpu& c, uint32_t address) {
    std::string s;
    for (uint32_t i = 0; address && i < 256; ++i) { uint8_t ch = c.mem.r8(address + i); if (!ch) break; s.push_back(char(ch)); }
    return s;
}
inline bool d3d11_is_bc(DXGI_FORMAT f) {
    return (f >= DXGI_FORMAT_BC1_TYPELESS && f <= DXGI_FORMAT_BC5_SNORM) || (f >= DXGI_FORMAT_BC6H_TYPELESS && f <= DXGI_FORMAT_BC7_UNORM_SRGB);
}
// Rows of pixel data in one mip: BC formats store 4x4 blocks, so ceil(height / 4) block rows.
inline uint32_t d3d11_mip_rows(const D3D11_TEXTURE2D_DESC& d, uint32_t level) {
    uint32_t h = std::max<uint32_t>(1, d.Height >> level);
    return d3d11_is_bc(d.Format) ? (h + 3) / 4 : h;
}
// Bits per element of an uncompressed format; 0 for BC (sized per block), planar/video and unknown formats.
inline uint32_t d3d11_format_bits(DXGI_FORMAT f) {
    const unsigned v = unsigned(f);
    if (v >= 1 && v <= 4) return 128;
    if (v >= 5 && v <= 8) return 96;
    if (v >= 9 && v <= 22) return 64;
    if (v >= 23 && v <= 47) return 32;
    if (v >= 48 && v <= 59) return 16;
    if (v >= 60 && v <= 65) return 8;
    if (v == 66) return 1;
    if (v == 67 || (v >= 87 && v <= 93)) return 32;
    if (v == 85 || v == 86 || v == 115) return 16;
    return 0;
}
// Bytes of one row of `width` texels. BC formats are 4x4 blocks of 8 bytes (BC1, BC4) or 16 (the rest),
// so a row is ceil(width / 4) blocks; the packed 4:2:2 formats hold two texels per 4 bytes. 0 is unsupported.
inline uint64_t d3d11_row_bytes(DXGI_FORMAT f, uint32_t width) {
    const unsigned v = unsigned(f);
    if (!width) return 0;
    if (d3d11_is_bc(f)) return uint64_t((width + 3) / 4) * (((v >= 70 && v <= 72) || (v >= 79 && v <= 81)) ? 8 : 16);
    if (v == 68 || v == 69) return uint64_t((width + 1) / 2) * 4;
    const uint32_t bits = d3d11_format_bits(f);
    return bits ? (uint64_t(bits) * width + 7) / 8 : 0;
}
// The bytes an image copy touches: every row but the last spans a pitch, the last only its texels.
// 0 is invalid: no rows, a pitch smaller than a row, no pitch for several rows, or past the guest window.
inline uint64_t d3d11_image_span(uint64_t row_bytes, uint32_t rows, uint32_t pitch) {
    if (!row_bytes || !rows || (pitch && pitch < row_bytes) || (rows > 1 && !pitch)) return 0;
    uint64_t span = uint64_t(rows - 1) * pitch + row_bytes;
    return span > D3D9_GUEST_SIZE ? 0 : span;
}
// Bytes of one subresource: buffers are ByteWidth, 2D textures are the image span of that mip at the
// given pitch. 0 means unsupported, out of range, a bad pitch, or larger than the guest scratch window.
inline uint32_t d3d11_subresource_bytes(ID3D11Resource* r, uint32_t sub, uint32_t row_pitch) {
    D3D11_RESOURCE_DIMENSION dim = D3D11_RESOURCE_DIMENSION_UNKNOWN; r->GetType(&dim);
    if (dim == D3D11_RESOURCE_DIMENSION_BUFFER) { D3D11_BUFFER_DESC d{}; static_cast<ID3D11Buffer*>(r)->GetDesc(&d); return d.ByteWidth; }
    if (dim == D3D11_RESOURCE_DIMENSION_TEXTURE2D) {
        D3D11_TEXTURE2D_DESC d{}; static_cast<ID3D11Texture2D*>(r)->GetDesc(&d);
        uint32_t mips = d.MipLevels ? d.MipLevels : 1;
        if (mips > 15 || sub >= uint64_t(mips) * d.ArraySize) return 0;
        uint32_t level = sub % mips;
        return uint32_t(d3d11_image_span(d3d11_row_bytes(d.Format, std::max<uint32_t>(1, d.Width >> level)), d3d11_mip_rows(d, level), row_pitch));
    }
    return 0;
}
// True when the CPU may read the resource back: a staging resource with read access.
inline bool d3d11_cpu_readable(ID3D11Resource* r) {
    D3D11_RESOURCE_DIMENSION dim = D3D11_RESOURCE_DIMENSION_UNKNOWN; r->GetType(&dim);
    D3D11_USAGE usage = D3D11_USAGE_DEFAULT; UINT access = 0;
    if (dim == D3D11_RESOURCE_DIMENSION_BUFFER) { D3D11_BUFFER_DESC d{}; static_cast<ID3D11Buffer*>(r)->GetDesc(&d); usage = d.Usage; access = d.CPUAccessFlags; }
    else if (dim == D3D11_RESOURCE_DIMENSION_TEXTURE2D) { D3D11_TEXTURE2D_DESC d{}; static_cast<ID3D11Texture2D*>(r)->GetDesc(&d); usage = d.Usage; access = d.CPUAccessFlags; }
    return usage == D3D11_USAGE_STAGING && (access & D3D11_CPU_ACCESS_READ);
}
// True for a staging resource the CPU may write but not read back. Only the dimensions Map can size are covered.
inline bool d3d11_staging_write_only(ID3D11Resource* r) {
    D3D11_RESOURCE_DIMENSION dim = D3D11_RESOURCE_DIMENSION_UNKNOWN; r->GetType(&dim);
    D3D11_USAGE usage = D3D11_USAGE_DEFAULT; UINT access = 0;
    if (dim == D3D11_RESOURCE_DIMENSION_BUFFER) { D3D11_BUFFER_DESC d{}; static_cast<ID3D11Buffer*>(r)->GetDesc(&d); usage = d.Usage; access = d.CPUAccessFlags; }
    else if (dim == D3D11_RESOURCE_DIMENSION_TEXTURE2D) { D3D11_TEXTURE2D_DESC d{}; static_cast<ID3D11Texture2D*>(r)->GetDesc(&d); usage = d.Usage; access = d.CPUAccessFlags; }
    return usage == D3D11_USAGE_STAGING && (access & D3D11_CPU_ACCESS_WRITE) && !(access & D3D11_CPU_ACCESS_READ);
}
// Guest bytes an UpdateSubresource reads: the whole subresource, or the box of it.
// -1 is an invalid box, pitch or subresource; -2 an unsupported format; 0 is an empty box (a no-op in D3D11).
inline int64_t d3d11_update_bytes(ID3D11Resource* r, uint32_t sub, const D3D11_BOX* box, uint32_t row_pitch) {
    if (!box) {
        uint32_t n = d3d11_subresource_bytes(r, sub, row_pitch);
        if (n) return int64_t(n);
        D3D11_RESOURCE_DIMENSION dim = D3D11_RESOURCE_DIMENSION_UNKNOWN; r->GetType(&dim);
        if (dim == D3D11_RESOURCE_DIMENSION_TEXTURE2D) { D3D11_TEXTURE2D_DESC d{}; static_cast<ID3D11Texture2D*>(r)->GetDesc(&d); if (!d3d11_row_bytes(d.Format, std::max<uint32_t>(1, d.Width))) return -2; }
        return -1;
    }
    if (box->left > box->right || box->top > box->bottom || box->front > box->back) return -1;
    D3D11_RESOURCE_DIMENSION dim = D3D11_RESOURCE_DIMENSION_UNKNOWN; r->GetType(&dim);
    uint32_t width = 0, height = 1, level = 0; const D3D11_TEXTURE2D_DESC* tex = nullptr; D3D11_TEXTURE2D_DESC d{};
    if (dim == D3D11_RESOURCE_DIMENSION_BUFFER) {
        D3D11_BUFFER_DESC b{}; static_cast<ID3D11Buffer*>(r)->GetDesc(&b); width = b.ByteWidth;
        if (sub != 0) return -1;
    } else if (dim == D3D11_RESOURCE_DIMENSION_TEXTURE2D) {
        static_cast<ID3D11Texture2D*>(r)->GetDesc(&d); tex = &d;
        uint32_t mips = d.MipLevels ? d.MipLevels : 1;
        if (mips > 15 || sub >= uint64_t(mips) * d.ArraySize) return -1;
        level = sub % mips; width = std::max<uint32_t>(1, d.Width >> level); height = std::max<uint32_t>(1, d.Height >> level);
    } else return -1;
    if (box->right > width || box->bottom > height || box->back > 1) return -1;
    if (box->left == box->right || box->top == box->bottom || box->front == box->back) return 0;
    if (!tex) return int64_t(box->right - box->left);
    uint32_t rows = d3d11_is_bc(d.Format) ? (box->bottom - box->top + 3) / 4 : box->bottom - box->top;
    uint64_t row_bytes = d3d11_row_bytes(d.Format, box->right - box->left);
    if (!row_bytes) return -2;
    uint64_t span = d3d11_image_span(row_bytes, rows, row_pitch);
    return span ? int64_t(span) : -1;
}
// CreateTexture2D initial data: pInitialData is MipLevels * ArraySize guest D3D11_SUBRESOURCE_DATA
// entries of 12 bytes ({pSysMem, SysMemPitch, SysMemSlicePitch}), mip-major within each array slice.
// MipLevels 0 is the full chain down to 1x1. Each entry reads its image span (the last row only its
// texels) and the total stays inside the guest scratch window. A format with no row size (planar and
// video formats) answers the gap HRESULT.
inline HRESULT d3d11_read_texture_init(Cpu& c, uint32_t guest, const D3D11_TEXTURE2D_DESC& desc,
                                       std::vector<std::vector<uint8_t>>& bytes, std::vector<D3D11_SUBRESOURCE_DATA>& subs) {
    if (!desc.Width || !desc.Height || !desc.ArraySize || desc.ArraySize > 2048 || desc.MipLevels > 15) return E_INVALIDARG;
    uint32_t mips = desc.MipLevels;
    if (!mips) for (uint32_t m = std::max(desc.Width, desc.Height); m; m >>= 1) ++mips;
    uint32_t count = mips * desc.ArraySize;
    bytes.assign(count, {}); subs.assign(count, D3D11_SUBRESOURCE_DATA{});
    uint64_t total = 0;
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t entry = guest + 12 * i, at = c.mem.r32(entry), pitch = c.mem.r32(entry + 4);
        uint32_t level = i % mips;
        uint64_t row_bytes = d3d11_row_bytes(desc.Format, std::max<uint32_t>(1, desc.Width >> level));
        if (!row_bytes) return HRESULT(D3D11_GAP_HRESULT);
        uint64_t size = d3d11_image_span(row_bytes, d3d11_mip_rows(desc, level), pitch);
        total += size;
        if (!at || !size || total > D3D9_GUEST_SIZE) return E_INVALIDARG;
        bytes[i] = c.mem.read_bytes(at, uint32_t(size));
        subs[i].pSysMem = bytes[i].data(); subs[i].SysMemPitch = pitch; subs[i].SysMemSlicePitch = c.mem.r32(entry + 8);
    }
    return S_OK;
}
// CreateTexture1D / CreateTexture3D initial data: the same 12-byte {pSysMem, SysMemPitch, SysMemSlicePitch}
// entries as 2D, `count` of them, entry i being mip `i % mips`. `size_of(level, pitch, slice)` is the guest bytes the
// entry reads: 0 is invalid and ~0 a format with no row size (the gap). The total stays inside the guest window.
template<class SizeOf> inline HRESULT d3d11_read_init_entries(Cpu& c, uint32_t guest, uint32_t count, uint32_t mips, SizeOf size_of,
                                                              std::vector<std::vector<uint8_t>>& bytes, std::vector<D3D11_SUBRESOURCE_DATA>& subs) {
    bytes.assign(count, {}); subs.assign(count, D3D11_SUBRESOURCE_DATA{});
    uint64_t total = 0;
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t entry = guest + 12 * i, at = c.mem.r32(entry), pitch = c.mem.r32(entry + 4), slice = c.mem.r32(entry + 8);
        uint64_t size = size_of(i % mips, pitch, slice);
        if (size == ~0ull) return HRESULT(D3D11_GAP_HRESULT);
        total += size;
        if (!at || !size || total > D3D9_GUEST_SIZE) return E_INVALIDARG;
        bytes[i] = c.mem.read_bytes(at, uint32_t(size));
        subs[i].pSysMem = bytes[i].data(); subs[i].SysMemPitch = pitch; subs[i].SysMemSlicePitch = slice;
    }
    return S_OK;
}
// A 1D mip is one row of texels; the pitches are unused, so only the row's bytes are read.
inline HRESULT d3d11_read_texture1d_init(Cpu& c, uint32_t guest, const D3D11_TEXTURE1D_DESC& d,
                                         std::vector<std::vector<uint8_t>>& bytes, std::vector<D3D11_SUBRESOURCE_DATA>& subs) {
    if (!d.Width || d.Width > 16384 || !d.ArraySize || d.ArraySize > 2048 || d.MipLevels > 15) return E_INVALIDARG;
    uint32_t mips = d.MipLevels;
    if (!mips) for (uint32_t m = d.Width; m; m >>= 1) ++mips;
    return d3d11_read_init_entries(c, guest, mips * d.ArraySize, mips, [&](uint32_t level, uint32_t, uint32_t) -> uint64_t {
        uint64_t row = d3d11_row_bytes(d.Format, std::max<uint32_t>(1, d.Width >> level));
        return row ? row : ~0ull;
    }, bytes, subs);
}
// A 3D mip is Depth slices of one 2D image each: (Depth - 1) slice pitches plus the last slice's image span.
// With one slice the slice pitch is unused; with more it must hold a whole image.
inline HRESULT d3d11_read_texture3d_init(Cpu& c, uint32_t guest, const D3D11_TEXTURE3D_DESC& d,
                                         std::vector<std::vector<uint8_t>>& bytes, std::vector<D3D11_SUBRESOURCE_DATA>& subs) {
    if (!d.Width || !d.Height || !d.Depth || d.Width > 16384 || d.Height > 16384 || d.Depth > 16384 || d.MipLevels > 15) return E_INVALIDARG;
    uint32_t mips = d.MipLevels;
    if (!mips) for (uint32_t m = std::max({d.Width, d.Height, d.Depth}); m; m >>= 1) ++mips;
    return d3d11_read_init_entries(c, guest, mips, mips, [&](uint32_t level, uint32_t pitch, uint32_t slice) -> uint64_t {
        uint64_t row = d3d11_row_bytes(d.Format, std::max<uint32_t>(1, d.Width >> level));
        if (!row) return ~0ull;
        uint32_t h = std::max<uint32_t>(1, d.Height >> level), depth = std::max<uint32_t>(1, d.Depth >> level);
        uint64_t image = d3d11_image_span(row, d3d11_is_bc(d.Format) ? (h + 3) / 4 : h, pitch);
        if (!image || (depth > 1 && slice < image)) return 0;
        return uint64_t(depth - 1) * slice + image;
    }, bytes, subs);
}
// DXGI_SWAP_CHAIN_DESC as the PE32 guest lays it out: 15 DWORDs, 60 bytes, no pointers
// except OutputWindow (an HWND, mapped to the host window like the D3D9 hDeviceWindow).
inline DXGI_SWAP_CHAIN_DESC d3d11_read_swapchain_desc(Host& h, Cpu& c, uint32_t guest) {
    uint32_t v[15]{};
    for (unsigned i = 0; i < 15; ++i) v[i] = c.mem.r32(guest + i * 4);
    DXGI_SWAP_CHAIN_DESC d{};
    d.BufferDesc.Width = v[0]; d.BufferDesc.Height = v[1];
    d.BufferDesc.RefreshRate.Numerator = v[2]; d.BufferDesc.RefreshRate.Denominator = v[3];
    d.BufferDesc.Format = DXGI_FORMAT(v[4]); d.BufferDesc.ScanlineOrdering = DXGI_MODE_SCANLINE_ORDER(v[5]); d.BufferDesc.Scaling = DXGI_MODE_SCALING(v[6]);
    d.SampleDesc.Count = v[7]; d.SampleDesc.Quality = v[8];
    d.BufferUsage = v[9]; d.BufferCount = v[10];
    d.OutputWindow = reinterpret_cast<HWND>(h.d3d9_window ? h.d3d9_window(v[11]) : 0);
    d.Windowed = v[12]; d.SwapEffect = DXGI_SWAP_EFFECT(v[13]); d.Flags = v[14];
    return d;
}
inline void d3d11_write_swapchain_desc(Cpu& c, uint32_t guest, const DXGI_SWAP_CHAIN_DESC& d, uint32_t guest_window) {
    const uint32_t v[15] = {d.BufferDesc.Width, d.BufferDesc.Height, d.BufferDesc.RefreshRate.Numerator, d.BufferDesc.RefreshRate.Denominator,
        uint32_t(d.BufferDesc.Format), uint32_t(d.BufferDesc.ScanlineOrdering), uint32_t(d.BufferDesc.Scaling),
        d.SampleDesc.Count, d.SampleDesc.Quality, d.BufferUsage, d.BufferCount, guest_window,
        uint32_t(d.Windowed), uint32_t(d.SwapEffect), d.Flags};
    for (unsigned i = 0; i < 15; ++i) c.mem.w32(guest + i * 4, v[i]);
}

// Map state per (host resource, subresource, host context). Guest memory is a bump window that never frees, so each
// entry keeps one scratch range (grown only when a bigger map needs it) and a dropped resource or context
// hands its ranges back to a coalescing free list for reuse. Keying by context allows immediate and deferred contexts
// to map the same dynamic resource independently without colliding or cross-contaminating NO_OVERWRITE shadows.
// The shadow is host RAM: what that context last wrote, so a WRITE or NO_OVERWRITE map seeds its scratch from it
// (never reading the host's possibly write-combined memory) and Unmap copies back only the bytes that differ from it,
// leaving earlier data and GPU-owned bytes alone. The exception is the first WRITE map of a write-only staging
// subresource nothing has written: its contents are undefined, so the whole zeroed scratch is copied back.
struct D3d11MapState {
    struct Entry {
        uint32_t scratch = 0, capacity = 0, size = 0, mode = 0; void* host = nullptr; bool active = false;
        std::vector<uint8_t> shadow; bool shadow_valid = false;
        bool full_writeback = false;                           // the active map has no shadow to diff against
    };
    using Key = std::tuple<void*, uint32_t, void*>;
    std::map<Key, Entry> entries;
    std::set<void*> hooked;                                    // resources whose proxy release drops their entries
    std::set<void*> hooked_contexts;                           // deferred contexts whose proxy release drops their entries
    // {resource, subresource} pairs that hold contents: initial data, an update, a copy or an earlier write map.
    static constexpr uint32_t kAllSubresources = ~0u;
    std::set<std::pair<void*, uint32_t>> written;
    void mark_written(void* resource, uint32_t sub = kAllSubresources) { written.insert({resource, sub}); }
    bool is_written(void* resource, uint32_t sub) const { return written.count({resource, sub}) || written.count({resource, kAllSubresources}); }
    // {guest address, capacity} ranges no resource owns: sorted by address and never adjacent, because
    // give_back merges neighbours. Ranges are multiples of 16 bytes, like the bump window's alignment.
    std::vector<std::pair<uint32_t, uint32_t>> free_scratch;
    void give_back(uint32_t at, uint32_t capacity) {
        auto it = free_scratch.insert(std::lower_bound(free_scratch.begin(), free_scratch.end(), std::make_pair(at, 0u)), {at, capacity});
        if (it + 1 != free_scratch.end() && it->first + it->second == (it + 1)->first) { it->second += (it + 1)->second; free_scratch.erase(it + 1); }
        if (it != free_scratch.begin() && (it - 1)->first + (it - 1)->second == it->first) { (it - 1)->second += it->second; free_scratch.erase(it); }
    }
    // One range per (resource, subresource, context), reused while it is big enough. A bigger map takes the smallest free range
    // that fits (splitting off the rest); failing that, a free range that ends at the bump cursor grows
    // into the untouched window, so released scratch never strands the 16 MiB window. A throw (the window
    // cannot hold it) leaves the entry with no scratch and the list consistent.
    uint32_t acquire(Host& h, Cpu& c, Entry& e, uint32_t size) {
        if (size > D3D9_GUEST_SIZE) return d3d9_guest_buffer(h, c, size);   // the window fault
        const uint32_t need = (size + 15) & ~15u;
        if (e.scratch && e.capacity >= need) return e.scratch;
        if (e.scratch) { give_back(e.scratch, e.capacity); e.scratch = 0; e.capacity = 0; }
        size_t best = free_scratch.size();
        for (size_t i = 0; i < free_scratch.size(); ++i)
            if (free_scratch[i].second >= need && (best == free_scratch.size() || free_scratch[i].second < free_scratch[best].second)) best = i;
        uint32_t at = 0;
        if (best != free_scratch.size()) {
            at = free_scratch[best].first;
            if (free_scratch[best].second > need) free_scratch[best] = {at + need, free_scratch[best].second - need};
            else free_scratch.erase(free_scratch.begin() + best);
        } else if (!free_scratch.empty() && (h.d3d9_guest_top & 15) == 0 && free_scratch.back().first + free_scratch.back().second == h.d3d9_guest_top) {
            at = free_scratch.back().first;
            d3d9_guest_buffer(h, c, need - free_scratch.back().second);   // lands at the cursor, right after the free range
            free_scratch.pop_back();
        } else at = d3d9_guest_buffer(h, c, need);
        e.scratch = at; e.capacity = need;
        return at;
    }
    // The guest no longer holds the resource: its scratch ranges go back to the free list.
    void drop(void* resource) {
        hooked.erase(resource);
        for (auto it = written.lower_bound({resource, 0u}); it != written.end() && it->first == resource;) it = written.erase(it);
        for (auto it = entries.lower_bound({resource, 0u, nullptr}); it != entries.end() && std::get<0>(it->first) == resource; it = entries.erase(it))
            if (it->second.scratch) give_back(it->second.scratch, it->second.capacity);
    }
    // The guest released a deferred context: return its scratch ranges to the free list.
    void drop_context(void* context) {
        hooked_contexts.erase(context);
        for (auto it = entries.begin(); it != entries.end();) {
            if (std::get<2>(it->first) == context) {
                if (it->second.scratch) give_back(it->second.scratch, it->second.capacity);
                it = entries.erase(it);
            } else ++it;
        }
    }
    // The host copy changed behind the shadow (an update or a copy), so the shadow no longer says what is there.
    void invalidate(void* resource, uint32_t sub = kAllSubresources) {
        mark_written(resource, sub);
        for (auto it = entries.lower_bound({resource, 0u, nullptr}); it != entries.end() && std::get<0>(it->first) == resource; ++it) it->second.shadow_valid = false;
    }
    // A deferred context finished recording its command list: subsequent maps start a new recording.
    void invalidate_context(void* context) {
        for (auto& entry : entries) if (std::get<2>(entry.first) == context) entry.second.shadow_valid = false;
    }
    // A command list ran: it may have changed any resource it recorded work on.
    void invalidate_all() { for (auto& entry : entries) entry.second.shadow_valid = false; }
};
// Like d3d11_out for a buffer or texture: also drops the resource's map state when its proxy is released.
template<class T> inline uint32_t d3d11_out_resource(const std::shared_ptr<D3d11MapState>& maps, ComSpace& s, Cpu& c, uint32_t out, const char* iface, HRESULT hr, T* object) {
    uint32_t result = d3d11_out(s, c, out, iface, hr, object);
    if (!out || FAILED(hr) || !object) return result;
    uint32_t guest = c.mem.r32(out);
    if (!guest) return result;
    Proxy& p = s.by_guest(guest);
    if (maps->hooked.insert(p.host).second) {
        auto previous = p.host_release;
        p.host_release = [maps, host = p.host, previous]() { maps->drop(host); if (previous) previous(); };
    }
    return result;
}
// Like d3d11_out for a deferred context: drops its per-context map state when its proxy is released.
inline uint32_t d3d11_out_context(const std::shared_ptr<D3d11MapState>& maps, ComSpace& s, Cpu& c, uint32_t out, HRESULT hr, ID3D11DeviceContext* object) {
    uint32_t result = d3d11_out(s, c, out, "ID3D11DeviceContext", hr, object);
    if (!out || FAILED(hr) || !object) return result;
    uint32_t guest = c.mem.r32(out);
    if (!guest) return result;
    Proxy& p = s.by_guest(guest);
    if (maps->hooked_contexts.insert(p.host).second) {
        auto previous = p.host_release;
        p.host_release = [maps, host = p.host, previous]() { maps->drop_context(host); if (previous) previous(); };
    }
    return result;
}
// GetDesc of a view or state: the descriptor is pointer-free, so the host struct is copied as is.
template<class Obj, class Desc> inline uint32_t d3d11_get_desc(Proxy& p, Cpu& c) {
    if (!c.arg(1)) return uint32_t(E_POINTER);
    Desc d{}; d3d11_as<Obj>(p.host)->GetDesc(&d);
    c.mem.write_bytes(c.arg(1), &d, sizeof d); return 0;
}
// ID3D11DeviceChild::GetDevice: the device comes back with a reference the guest proxy takes (or shares).
inline uint32_t d3d11_get_device(ComSpace& s, Proxy& p, Cpu& c) {
    if (!c.arg(1)) return uint32_t(E_POINTER);
    ID3D11Device* device = nullptr;
    d3d11_as<ID3D11DeviceChild>(p.host)->GetDevice(&device);
    return d3d11_out(s, c, c.arg(1), "ID3D11Device", S_OK, device);
}
// GetPrivateData / SetPrivateData: handles null pData size queries, DXGI_ERROR_MORE_DATA, clearing
// with DataSize == 0 / pData == nullptr, and caps guest-sized transfers at D3D9_GUEST_SIZE.
template<class T> inline uint32_t d3d11_get_private_data(Proxy& p, Cpu& c) {
    const uint32_t guid_ptr = c.arg(1), size_ptr = c.arg(2), data_ptr = c.arg(3);
    if (!guid_ptr || !size_ptr) return uint32_t(E_POINTER);
    const GUID guid = d3d9_read_struct<GUID>(c, guid_ptr);
    UINT requested = c.mem.r32(size_ptr);
    c.mem.w32(size_ptr, requested);
    if (data_ptr && requested > D3D9_GUEST_SIZE) return uint32_t(E_INVALIDARG);
    UINT size = requested;
    std::vector<uint8_t> bytes(data_ptr && requested ? requested : 0);
    uint8_t empty = 0;
    void* dst = data_ptr ? (requested ? bytes.data() : &empty) : nullptr;
    const HRESULT hr = d3d11_as<T>(p.host)->GetPrivateData(guid, &size, dst);
    if (SUCCEEDED(hr) && data_ptr && size) c.mem.write_bytes(data_ptr, bytes.data(), std::min<UINT>(size, requested));
    c.mem.w32(size_ptr, size);
    return uint32_t(hr);
}
template<class T> inline uint32_t d3d11_set_private_data(Proxy& p, Cpu& c) {
    const uint32_t guid_ptr = c.arg(1), size = c.arg(2), data_ptr = c.arg(3);
    if (!guid_ptr) return uint32_t(E_POINTER);
    if (size > D3D9_GUEST_SIZE) return uint32_t(E_INVALIDARG);
    if (size && !data_ptr) return uint32_t(E_INVALIDARG);
    const GUID guid = d3d9_read_struct<GUID>(c, guid_ptr);
    std::vector<uint8_t> bytes = size ? c.mem.read_bytes(data_ptr, size) : std::vector<uint8_t>{};
    uint8_t empty = 0;
    const void* src = size ? bytes.data() : (data_ptr ? &empty : nullptr);
    return uint32_t(d3d11_as<T>(p.host)->SetPrivateData(guid, size, src));
}
// A Get* reader of a bound array (constant buffers, shader resources, samplers, UAVs): `count` slots from `start`.
// The range is checked against the API's slot `limit` before anything is sized, so a guest count cannot size a host
// allocation. The guest array is zeroed first: a bad pointer faults before the host hands out a reference, and an
// unbound slot reads back null. Each returned object comes with a reference its proxy takes (or shares); `maps`
// hooks the map state of buffer proxies and is null for everything else.
template<class T, class Get> inline uint32_t d3d11_get_bound(const std::shared_ptr<D3d11MapState>& maps, ComSpace& s, Cpu& c, uint32_t start,
                                                             uint32_t count, uint32_t out, uint32_t limit, const char* iface, Get get) {
    if (start > limit || count > limit - start) return uint32_t(E_INVALIDARG);
    if (!count) return 0;
    if (!out) return uint32_t(E_POINTER);
    for (uint32_t i = 0; i < count; ++i) c.mem.w32(out + 4 * i, 0);
    std::vector<T*> objects(count, nullptr);
    get(start, count, objects.data());
    for (uint32_t i = 0; i < count; ++i) {
        if (maps) d3d11_out_resource(maps, s, c, out + 4 * i, iface, S_OK, objects[i]);
        else d3d11_out(s, c, out + 4 * i, iface, S_OK, objects[i]);
    }
    return 0;
}
// GSGetShader / CSGetShader {this, shader*, class instances*, num*}. Class instances have no guest proxy and the bridge
// never binds one, so the host is only asked how many there are: a non-zero count with an array asked for is the named gap.
// Wrap the returned shader reference before writing the class-instance array so a faulting array pointer never leaks it.
template<class Shader, class Get> inline uint32_t d3d11_get_shader(ComSpace& s, Host& h, Proxy& p, Cpu& c, const char* iface, const char* gap, Get get) {
    const uint32_t shader_out = c.arg(1), array_out = c.arg(2), num_out = c.arg(3);
    if (array_out && !num_out) return uint32_t(E_POINTER);
    const uint32_t capacity = num_out ? c.mem.r32(num_out) : 0;
    if (num_out) c.mem.w32(num_out, capacity);
    if (shader_out) c.mem.w32(shader_out, 0);
    Shader* shader = nullptr; UINT count = 0;
    get(shader_out ? &shader : nullptr, num_out ? &count : nullptr);
    const uint32_t result = d3d11_out(s, c, shader_out, iface, S_OK, shader);
    if (num_out) c.mem.w32(num_out, count);
    if (array_out) for (uint32_t i = 0; i < count && i < capacity; ++i) c.mem.w32(array_out + 4 * i, 0);
    return array_out && count ? d3d11_unbridged(h, p, gap) : result;
}
// The proxy interface that exposes a resource of this dimension; null for one the bridge has no proxy for.
inline const char* d3d11_resource_iface(D3D11_RESOURCE_DIMENSION dim) {
    switch (dim) {
        case D3D11_RESOURCE_DIMENSION_BUFFER: return "ID3D11Buffer";
        case D3D11_RESOURCE_DIMENSION_TEXTURE1D: return "ID3D11Texture1D";
        case D3D11_RESOURCE_DIMENSION_TEXTURE2D: return "ID3D11Texture2D";
        case D3D11_RESOURCE_DIMENSION_TEXTURE3D: return "ID3D11Texture3D";
        default: return nullptr;
    }
}

// ---- Phase 6 helpers (DXGI)
// A size the PE32 guest holds in 4 bytes: a SIZE_T above 4 GiB saturates, so a 4 GiB+ GPU never wraps to a small number.
inline uint32_t dxgi_size32(uint64_t v) { return v > 0xFFFFFFFFull ? 0xFFFFFFFFu : uint32_t(v); }
// DXGI_ADAPTER_DESC (292 bytes) / DXGI_ADAPTER_DESC1 (296 bytes, plus Flags) as the PE32 guest lays them out.
inline void dxgi_write_adapter(Cpu& c, uint32_t guest, const WCHAR* description, UINT vendor, UINT device, UINT subsys, UINT revision,
                               uint64_t video, uint64_t system, uint64_t shared, LUID luid, const UINT* flags) {
    uint8_t b[kDxgiAdapterDesc1Size]{};
    std::memcpy(b, description, 128 * sizeof(WCHAR));
    const uint32_t v[7] = {vendor, device, subsys, revision, dxgi_size32(video), dxgi_size32(system), dxgi_size32(shared)};
    std::memcpy(b + 256, v, sizeof v);
    std::memcpy(b + 284, &luid.LowPart, 4); std::memcpy(b + 288, &luid.HighPart, 4);
    if (flags) std::memcpy(b + 292, flags, 4);
    c.mem.write_bytes(guest, b, flags ? kDxgiAdapterDesc1Size : kDxgiAdapterDescSize);
}
inline void dxgi_write_adapter_desc(Cpu& c, uint32_t guest, const DXGI_ADAPTER_DESC& d) {
    dxgi_write_adapter(c, guest, d.Description, d.VendorId, d.DeviceId, d.SubSysId, d.Revision, d.DedicatedVideoMemory, d.DedicatedSystemMemory, d.SharedSystemMemory, d.AdapterLuid, nullptr);
}
inline void dxgi_write_adapter_desc1(Cpu& c, uint32_t guest, const DXGI_ADAPTER_DESC1& d) {
    dxgi_write_adapter(c, guest, d.Description, d.VendorId, d.DeviceId, d.SubSysId, d.Revision, d.DedicatedVideoMemory, d.DedicatedSystemMemory, d.SharedSystemMemory, d.AdapterLuid, &d.Flags);
}
// DXGI_OUTPUT_DESC (92 bytes): the HMONITOR is 4 bytes in the guest, and any host monitor is the one virtual monitor.
inline void dxgi_write_output_desc(Cpu& c, uint32_t guest, const DXGI_OUTPUT_DESC& d) {
    uint8_t b[kDxgiOutputDescSize]{};
    std::memcpy(b, d.DeviceName, 32 * sizeof(WCHAR)); std::memcpy(b + 64, &d.DesktopCoordinates, sizeof(RECT));
    const uint32_t v[3] = {uint32_t(d.AttachedToDesktop), uint32_t(d.Rotation), d.Monitor ? kDxgiGuestMonitor : 0u};
    std::memcpy(b + 80, v, sizeof v);
    c.mem.write_bytes(guest, b, sizeof b);
}
// A guest window token as the host window the swapchain code uses (0 for a null token or an unmapped one), and back.
inline uintptr_t dxgi_native_window(Host& h, uint32_t token) { return token && h.d3d9_window ? h.d3d9_window(token) : 0; }
inline uint32_t dxgi_guest_window(Host& h, uintptr_t native) {
    if (native) for (const auto& item : h.window_handles) if (item.second == native) return item.first;
    return 0;
}
// A guest device argument (CreateSwapChain, FindClosestMatchingMode): the proxy of an ID3D11Device, IDXGIDevice or
// IDXGIDevice1, as its host object. Null is allowed and gives a null object; any other proxy is refused.
inline bool dxgi_device_arg(ComSpace& s, uint32_t guest, IUnknown*& object) {
    object = nullptr;
    if (!guest) return true;
    Proxy& d = s.by_guest(guest);
    if (std::strcmp(d.iface, "ID3D11Device") != 0 && std::strcmp(d.iface, "IDXGIDevice") != 0 && std::strcmp(d.iface, "IDXGIDevice1") != 0) return false;
    object = d3d11_as<IUnknown>(d.host);
    return true;
}
// True for the proxy of a buffer or texture, the resources IDXGIDevice::QueryResourceResidency can ask about.
inline bool dxgi_is_resource(const char* iface) {
    return !std::strcmp(iface, "ID3D11Buffer") || !std::strcmp(iface, "ID3D11Texture1D") || !std::strcmp(iface, "ID3D11Texture2D") || !std::strcmp(iface, "ID3D11Texture3D");
}
// QueryInterface {this, riid, out}. Each answer is the proxy itself (iface null: its vtable already has the interface's
// slots) or a proxy of `iface` over the host object's own QueryInterface, so a host that lacks the interface says so. An
// interface with no entry is E_NOINTERFACE with the output zeroed and the host not asked, so nothing is leaked.
struct DxgiQi { GUID iid; const char* iface; };
inline uint32_t dxgi_query_interface(ComSpace& s, Proxy& p, Cpu& c, std::initializer_list<DxgiQi> answers) {
    if (!c.arg(1) || !c.arg(2)) return uint32_t(E_POINTER);
    const GUID iid = d3d9_read_struct<GUID>(c, c.arg(1));
    c.mem.w32(c.arg(2), 0);   // a bad output pointer faults here, before a reference is taken
    for (const DxgiQi& a : answers) {
        if (!IsEqualGUID(iid, a.iid)) continue;
        if (!a.iface) { ++p.guest_refs; c.mem.w32(c.arg(2), p.guest); return 0; }
        void* raw = nullptr;
        const HRESULT hr = d3d11_as<IUnknown>(p.host)->QueryInterface(iid, &raw);
        return d3d11_out(s, c, c.arg(2), a.iface, hr, static_cast<IUnknown*>(raw));
    }
    return uint32_t(E_NOINTERFACE);
}
// IDXGIObject::GetParent {this, riid, out}: a swap chain's, adapter's, output's or device's parent is a factory or an
// adapter. A factory or adapter IID gets that proxy; IUnknown and IDXGIObject get the proxy of what the host's parent
// really is. Any other IID has no proxy, so it is E_NOINTERFACE and the host is not asked.
inline uint32_t dxgi_get_parent(ComSpace& s, Proxy& p, Cpu& c) {
    if (!c.arg(1) || !c.arg(2)) return uint32_t(E_POINTER);
    const GUID iid = d3d9_read_struct<GUID>(c, c.arg(1));
    c.mem.w32(c.arg(2), 0);
    const struct { GUID iid; const char* iface; } kinds[] = {
        {__uuidof(IDXGIFactory1), "IDXGIFactory1"}, {__uuidof(IDXGIFactory), "IDXGIFactory"},
        {__uuidof(IDXGIAdapter1), "IDXGIAdapter1"}, {__uuidof(IDXGIAdapter), "IDXGIAdapter"}};
    const char* iface = nullptr;
    for (const auto& k : kinds) if (IsEqualGUID(iid, k.iid)) iface = k.iface;
    const bool generic = IsEqualGUID(iid, __uuidof(IUnknown)) || IsEqualGUID(iid, __uuidof(IDXGIObject));
    if (!iface && !generic) return uint32_t(E_NOINTERFACE);
    void* raw = nullptr;
    HRESULT hr = d3d11_as<IDXGIObject>(p.host)->GetParent(iface ? iid : __uuidof(IDXGIObject), &raw);
    IUnknown* parent = static_cast<IUnknown*>(raw);
    if (SUCCEEDED(hr) && parent && !iface) {
        IUnknown* refined = nullptr;
        for (const auto& k : kinds) {
            void* q = nullptr;
            if (SUCCEEDED(parent->QueryInterface(k.iid, &q)) && q) { refined = static_cast<IUnknown*>(q); iface = k.iface; break; }
        }
        parent->Release(); parent = refined;
        if (!parent) hr = E_NOINTERFACE;
    }
    return d3d11_out(s, c, c.arg(2), iface ? iface : "IDXGIFactory", hr, parent);
}
// dxgi.dll!CreateDXGIFactory / CreateDXGIFactory1 {riid, out}. Only the factory interfaces this bridge has a proxy for
// (and the IIDs every COM object answers) are accepted; a newer factory IID is E_NOINTERFACE without asking the host.
inline uint32_t dxgi_create_factory_export(Host& h, ComSpace& s, Cpu& c, bool factory1) {
    const char* api = factory1 ? "CreateDXGIFactory1" : "CreateDXGIFactory";
    if (!c.arg(1)) return uint32_t(E_POINTER);
    c.mem.w32(c.arg(1), 0);
    if (!c.arg(0)) return uint32_t(E_INVALIDARG);
    const GUID iid = d3d9_read_struct<GUID>(c, c.arg(0));
    const bool one = IsEqualGUID(iid, __uuidof(IDXGIFactory1));
    if (!one && !IsEqualGUID(iid, __uuidof(IDXGIFactory)) && !IsEqualGUID(iid, __uuidof(IDXGIObject)) && !IsEqualGUID(iid, __uuidof(IUnknown)))
        return uint32_t(E_NOINTERFACE);
    if (!h.dxgi_create_factory) { d3d11_gap_text(h, api); return D3D11_GAP_HRESULT; }
    const GUID ask = one ? __uuidof(IDXGIFactory1) : __uuidof(IDXGIFactory);
    void* raw = nullptr;
    const HRESULT hr = HRESULT(h.dxgi_create_factory(&ask, &raw, factory1));
    return d3d11_out(s, c, c.arg(1), one ? "IDXGIFactory1" : "IDXGIFactory", hr, static_cast<IUnknown*>(raw));
}

template<size_t N> inline void d3d11_iface(ComSpace& s, Host& h, const char* iface, const char* const (&names)[N], const unsigned (&argc)[N]) {
    s.interface_(iface, unsigned(N));
    for (unsigned slot = 3; slot < N; ++slot) {
        std::string where = std::string(iface) + "::" + names[slot];
        s.method(iface, slot, argc[slot], [&h, where](Proxy&, Cpu&) -> uint32_t { d3d11_gap_text(h, where.c_str()); return D3D11_GAP_HRESULT; });
    }
}

// Shared by D3D11CreateDevice (10 stack slots) and ...AndSwapChain (12). The
// chain variant inserts pSwapChainDesc at slot 7 and ppSwapChain at slot 8.
inline uint32_t d3d11_create_device(Host& h, ComSpace& s, Cpu& c, bool chain) {
    const unsigned desc_slot = 7, swap_slot = 8, dev_slot = chain ? 9 : 7, level_slot = chain ? 10 : 8, ctx_slot = chain ? 11 : 9;
    auto fail = [&](uint32_t hr) {
        if (chain && c.arg(swap_slot)) c.mem.w32(c.arg(swap_slot), 0);
        if (c.arg(dev_slot)) c.mem.w32(c.arg(dev_slot), 0);
        if (c.arg(ctx_slot)) c.mem.w32(c.arg(ctx_slot), 0);
        return hr;
    };
    const char* api = chain ? "D3D11CreateDeviceAndSwapChain" : "D3D11CreateDevice";
    // A non-default adapter is the proxy of an IDXGIAdapter or IDXGIAdapter1 the guest got from a bridged factory; any other proxy is refused.
    void* adapter = nullptr;
    if (c.arg(0)) {
        Proxy& ap = s.by_guest(c.arg(0));
        if (std::strcmp(ap.iface, "IDXGIAdapter") != 0 && std::strcmp(ap.iface, "IDXGIAdapter1") != 0) return fail(uint32_t(E_INVALIDARG));
        adapter = d3d11_as<IDXGIAdapter>(ap.host);
    }
    if (c.arg(5) > 16 || (c.arg(5) && !c.arg(4))) return fail(uint32_t(E_INVALIDARG));
    if (chain && (!c.arg(desc_slot) || !c.arg(swap_slot))) return fail(uint32_t(E_INVALIDARG));
    x86::D3D11CreateArgs a;
    a.adapter = adapter;
    a.driver = c.arg(1); a.flags = c.arg(3); a.sdk = c.arg(6);
    for (uint32_t i = 0; i < c.arg(5); ++i) a.levels.push_back(c.mem.r32(c.arg(4) + 4 * i));
    DXGI_SWAP_CHAIN_DESC desc{};
    if (chain) { desc = d3d11_read_swapchain_desc(h, c, c.arg(desc_slot)); a.swapchain_desc = &desc; }
    if (!h.d3d11_create) { d3d11_gap_text(h, api); return fail(D3D11_GAP_HRESULT); }
    uint32_t hr = h.d3d11_create(a);
    if (int32_t(hr) < 0) return fail(hr);
    if (chain) {
        uint32_t swap = a.swapchain ? d3d9_wrap(s, c, "IDXGISwapChain", static_cast<IUnknown*>(a.swapchain)) : 0;
        if (swap) s.by_guest(swap).d3d9_focus_window = c.mem.r32(c.arg(desc_slot) + 44);
        c.mem.w32(c.arg(swap_slot), swap);
    }
    if (c.arg(dev_slot)) c.mem.w32(c.arg(dev_slot), a.device ? d3d9_wrap(s, c, "ID3D11Device", static_cast<IUnknown*>(a.device)) : 0);
    else if (a.device) static_cast<IUnknown*>(a.device)->Release();
    if (c.arg(ctx_slot)) c.mem.w32(c.arg(ctx_slot), a.context ? d3d9_wrap(s, c, "ID3D11DeviceContext", static_cast<IUnknown*>(a.context)) : 0);
    else if (a.context) static_cast<IUnknown*>(a.context)->Release();
    if (c.arg(level_slot)) c.mem.w32(c.arg(level_slot), a.feature_level);
    return hr;
}

inline void register_d3d11_com(ComSpace& s, Host& h) {
    d3d11_iface(s, h, "IDXGISwapChain", kD3D11SwapChainNames, kD3D11SwapChainArgc);
    d3d11_iface(s, h, "ID3D11Device", kD3D11DeviceNames, kD3D11DeviceArgc);
    d3d11_iface(s, h, "ID3D11DeviceContext", kD3D11ContextNames, kD3D11ContextArgc);
    d3d11_iface(s, h, "ID3D11Buffer", kD3D11ResourceNames, kD3D11ResourceArgc);
    d3d11_iface(s, h, "ID3D11Texture1D", kD3D11ResourceNames, kD3D11ResourceArgc);
    d3d11_iface(s, h, "ID3D11Texture2D", kD3D11ResourceNames, kD3D11ResourceArgc);
    d3d11_iface(s, h, "ID3D11Texture3D", kD3D11ResourceNames, kD3D11ResourceArgc);
    d3d11_iface(s, h, "ID3D11RenderTargetView", kD3D11ViewNames, kD3D11ViewArgc);
    d3d11_iface(s, h, "ID3D11ShaderResourceView", kD3D11ViewNames, kD3D11ViewArgc);
    d3d11_iface(s, h, "ID3D11DepthStencilView", kD3D11ViewNames, kD3D11ViewArgc);
    d3d11_iface(s, h, "ID3D11UnorderedAccessView", kD3D11ViewNames, kD3D11ViewArgc);
    d3d11_iface(s, h, "ID3D11Query", kD3D11QueryNames, kD3D11QueryArgc);
    d3d11_iface(s, h, "ID3D11VertexShader", kD3D11ChildNames, kD3D11ChildArgc);
    d3d11_iface(s, h, "ID3D11PixelShader", kD3D11ChildNames, kD3D11ChildArgc);
    d3d11_iface(s, h, "ID3D11GeometryShader", kD3D11ChildNames, kD3D11ChildArgc);
    d3d11_iface(s, h, "ID3D11ComputeShader", kD3D11ChildNames, kD3D11ChildArgc);
    d3d11_iface(s, h, "ID3D11HullShader", kD3D11ChildNames, kD3D11ChildArgc);
    d3d11_iface(s, h, "ID3D11DomainShader", kD3D11ChildNames, kD3D11ChildArgc);
    d3d11_iface(s, h, "ID3D11InputLayout", kD3D11ChildNames, kD3D11ChildArgc);
    d3d11_iface(s, h, "ID3D11BlendState", kD3D11StateNames, kD3D11StateArgc);
    d3d11_iface(s, h, "ID3D11RasterizerState", kD3D11StateNames, kD3D11StateArgc);
    d3d11_iface(s, h, "ID3D11DepthStencilState", kD3D11StateNames, kD3D11StateArgc);
    d3d11_iface(s, h, "ID3D11SamplerState", kD3D11StateNames, kD3D11StateArgc);
    d3d11_iface(s, h, "ID3D11CommandList", kD3D11CommandListNames, kD3D11CommandListArgc);
    d3d11_iface(s, h, "IDXGIFactory", kDxgiFactoryNames, kDxgiFactoryArgc);
    d3d11_iface(s, h, "IDXGIFactory1", kDxgiFactory1Names, kDxgiFactory1Argc);
    d3d11_iface(s, h, "IDXGIAdapter", kDxgiAdapterNames, kDxgiAdapterArgc);
    d3d11_iface(s, h, "IDXGIAdapter1", kDxgiAdapter1Names, kDxgiAdapter1Argc);
    d3d11_iface(s, h, "IDXGIOutput", kDxgiOutputNames, kDxgiOutputArgc);
    d3d11_iface(s, h, "IDXGIDevice", kDxgiDeviceNames, kDxgiDeviceArgc);
    d3d11_iface(s, h, "IDXGIDevice1", kDxgiDevice1Names, kDxgiDevice1Argc);
    const auto maps = std::make_shared<D3d11MapState>();

    // ---- IDXGISwapChain
    s.method("IDXGISwapChain", 3, 4, [](Proxy& p, Cpu& c) -> uint32_t { return d3d11_set_private_data<IDXGISwapChain>(p, c); });
    s.method("IDXGISwapChain", 5, 4, [](Proxy& p, Cpu& c) -> uint32_t { return d3d11_get_private_data<IDXGISwapChain>(p, c); });
    s.method("IDXGISwapChain", 8, 3, [&h](Proxy& p, Cpu& c) -> uint32_t {
        if (h.route_trace) h.route_trace("D3D11 SwapChain Present");
        return uint32_t(d3d11_as<IDXGISwapChain>(p.host)->Present(c.arg(1), c.arg(2)));
    });
    s.method("IDXGISwapChain", 9, 4, [&s, maps](Proxy& p, Cpu& c) -> uint32_t {
        if (!c.arg(2) || !c.arg(3)) return uint32_t(E_POINTER);
        GUID iid = d3d9_read_struct<GUID>(c, c.arg(2));
        void* raw = nullptr;
        HRESULT hr = d3d11_as<IDXGISwapChain>(p.host)->GetBuffer(c.arg(1), iid, &raw);
        IUnknown* object = static_cast<IUnknown*>(raw);
        if (SUCCEEDED(hr) && !IsEqualGUID(iid, __uuidof(ID3D11Texture2D))) { object->Release(); object = nullptr; hr = E_NOINTERFACE; }
        return d3d11_out_resource(maps, s, c, c.arg(3), "ID3D11Texture2D", hr, object);
    });
    s.method("IDXGISwapChain", 12, 2, [&h](Proxy& p, Cpu& c) -> uint32_t {
        if (!c.arg(1)) return uint32_t(E_POINTER);
        DXGI_SWAP_CHAIN_DESC d{};
        HRESULT hr = d3d11_as<IDXGISwapChain>(p.host)->GetDesc(&d);
        if (SUCCEEDED(hr)) d3d11_write_swapchain_desc(c, c.arg(1), d, p.d3d9_focus_window);
        return uint32_t(hr);
    });
    s.method("IDXGISwapChain", 13, 6, [](Proxy& p, Cpu& c) -> uint32_t {
        return uint32_t(d3d11_as<IDXGISwapChain>(p.host)->ResizeBuffers(c.arg(1), c.arg(2), c.arg(3), DXGI_FORMAT(c.arg(4)), c.arg(5)));
    });
    // The target output is null (the default) or the proxy of an IDXGIOutput; any other proxy is refused.
    s.method("IDXGISwapChain", 10, 3, [&s](Proxy& p, Cpu& c) -> uint32_t {
        IDXGIOutput* target = nullptr;
        if (c.arg(2)) {
            Proxy& output = s.by_guest(c.arg(2));
            if (std::strcmp(output.iface, "IDXGIOutput") != 0) return uint32_t(E_INVALIDARG);
            target = d3d11_as<IDXGIOutput>(output.host);
        }
        return uint32_t(d3d11_as<IDXGISwapChain>(p.host)->SetFullscreenState(c.arg(1), target));
    });
    // Windowed answers S_OK with a null target; fullscreen hands back the output as a proxy (a BOOL-only query asks for none).
    s.method("IDXGISwapChain", 11, 3, [&s](Proxy& p, Cpu& c) -> uint32_t {
        BOOL fullscreen = FALSE; IDXGIOutput* target = nullptr;
        HRESULT hr = d3d11_as<IDXGISwapChain>(p.host)->GetFullscreenState(&fullscreen, c.arg(2) ? &target : nullptr);
        if (FAILED(hr)) { if (target) target->Release(); return uint32_t(hr); }
        if (c.arg(1)) c.mem.w32(c.arg(1), uint32_t(fullscreen));
        return c.arg(2) ? d3d11_out(s, c, c.arg(2), "IDXGIOutput", hr, target) : uint32_t(hr);
    });
    s.method("IDXGISwapChain", 15, 2, [&s](Proxy& p, Cpu& c) -> uint32_t {
        if (!c.arg(1)) return uint32_t(E_POINTER);
        IDXGIOutput* output = nullptr;
        HRESULT hr = d3d11_as<IDXGISwapChain>(p.host)->GetContainingOutput(&output);
        return d3d11_out(s, c, c.arg(1), "IDXGIOutput", hr, output);
    });
    s.method("IDXGISwapChain", 14, 2, [](Proxy& p, Cpu& c) -> uint32_t {
        if (!c.arg(1)) return uint32_t(E_POINTER);
        DXGI_MODE_DESC mode = d3d9_read_struct<DXGI_MODE_DESC>(c, c.arg(1));
        return uint32_t(d3d11_as<IDXGISwapChain>(p.host)->ResizeTarget(&mode));
    });
    // GetDevice(riid, out): the proxy of the swap chain's device answers ID3D11Device, IDXGIDevice, IDXGIDevice1 and IUnknown
    // (the last as the ID3D11Device proxy). Any other interface has no proxy, so it is E_NOINTERFACE with the output zeroed
    // and the host not asked.
    s.method("IDXGISwapChain", 7, 3, [&s](Proxy& p, Cpu& c) -> uint32_t {
        if (!c.arg(1) || !c.arg(2)) return uint32_t(E_POINTER);
        GUID iid = d3d9_read_struct<GUID>(c, c.arg(1));
        c.mem.w32(c.arg(2), 0);
        const char* iface = nullptr; GUID ask = __uuidof(ID3D11Device);
        if (IsEqualGUID(iid, __uuidof(ID3D11Device)) || IsEqualGUID(iid, __uuidof(IUnknown))) iface = "ID3D11Device";
        else if (IsEqualGUID(iid, __uuidof(IDXGIDevice))) { iface = "IDXGIDevice"; ask = iid; }
        else if (IsEqualGUID(iid, __uuidof(IDXGIDevice1))) { iface = "IDXGIDevice1"; ask = iid; }
        if (!iface) return uint32_t(E_NOINTERFACE);
        void* raw = nullptr;
        HRESULT hr = d3d11_as<IDXGISwapChain>(p.host)->GetDevice(ask, &raw);
        return d3d11_out(s, c, c.arg(2), iface, hr, static_cast<IUnknown*>(raw));
    });
    s.method("IDXGISwapChain", 6, 3, [&s](Proxy& p, Cpu& c) -> uint32_t { return dxgi_get_parent(s, p, c); });

    // ---- ID3D11Device creation (the 2D game set) and feature queries
    // A null output pointer is D3D11's validation-only call: the host checks the arguments and answers
    // S_FALSE when they are valid, so each creation passes its null output straight through.
    s.method("ID3D11Device", 3, 4, [&s, maps](Proxy& p, Cpu& c) -> uint32_t {
        if (!c.arg(1)) return uint32_t(E_POINTER);
        D3D11_BUFFER_DESC desc = d3d9_read_struct<D3D11_BUFFER_DESC>(c, c.arg(1));
        if (desc.ByteWidth > D3D9_GUEST_SIZE) return uint32_t(E_INVALIDARG);
        std::vector<uint8_t> init; D3D11_SUBRESOURCE_DATA sub{};
        if (c.arg(2)) { init = c.mem.read_bytes(c.mem.r32(c.arg(2)), desc.ByteWidth); sub.pSysMem = init.data(); }
        ID3D11Buffer* x = nullptr;
        HRESULT hr = d3d11_device(p)->CreateBuffer(&desc, c.arg(2) ? &sub : nullptr, c.arg(3) ? &x : nullptr);
        const uint32_t result = d3d11_out_resource(maps, s, c, c.arg(3), "ID3D11Buffer", hr, x);
        if (c.arg(2) && SUCCEEDED(hr) && x) maps->mark_written(x);
        return result;
    });
    s.method("ID3D11Device", 4, 4, [&s, &h, maps](Proxy& p, Cpu& c) -> uint32_t {
        if (!c.arg(1)) return uint32_t(E_POINTER);
        D3D11_TEXTURE1D_DESC desc = d3d9_read_struct<D3D11_TEXTURE1D_DESC>(c, c.arg(1));
        std::vector<std::vector<uint8_t>> init; std::vector<D3D11_SUBRESOURCE_DATA> subs;
        if (c.arg(2)) {
            HRESULT bad = d3d11_read_texture1d_init(c, c.arg(2), desc, init, subs);
            if (bad == HRESULT(D3D11_GAP_HRESULT)) return d3d11_unbridged(h, p, "CreateTexture1D initial data format");
            if (FAILED(bad)) return uint32_t(bad);
        }
        ID3D11Texture1D* x = nullptr;
        HRESULT hr = d3d11_device(p)->CreateTexture1D(&desc, c.arg(2) ? subs.data() : nullptr, c.arg(3) ? &x : nullptr);
        return d3d11_out_resource(maps, s, c, c.arg(3), "ID3D11Texture1D", hr, x);
    });
    s.method("ID3D11Device", 6, 4, [&s, &h, maps](Proxy& p, Cpu& c) -> uint32_t {
        if (!c.arg(1)) return uint32_t(E_POINTER);
        D3D11_TEXTURE3D_DESC desc = d3d9_read_struct<D3D11_TEXTURE3D_DESC>(c, c.arg(1));
        std::vector<std::vector<uint8_t>> init; std::vector<D3D11_SUBRESOURCE_DATA> subs;
        if (c.arg(2)) {
            HRESULT bad = d3d11_read_texture3d_init(c, c.arg(2), desc, init, subs);
            if (bad == HRESULT(D3D11_GAP_HRESULT)) return d3d11_unbridged(h, p, "CreateTexture3D initial data format");
            if (FAILED(bad)) return uint32_t(bad);
        }
        ID3D11Texture3D* x = nullptr;
        HRESULT hr = d3d11_device(p)->CreateTexture3D(&desc, c.arg(2) ? subs.data() : nullptr, c.arg(3) ? &x : nullptr);
        return d3d11_out_resource(maps, s, c, c.arg(3), "ID3D11Texture3D", hr, x);
    });
    s.method("ID3D11Device", 5, 4, [&s, &h, maps](Proxy& p, Cpu& c) -> uint32_t {
        if (!c.arg(1)) return uint32_t(E_POINTER);
        D3D11_TEXTURE2D_DESC desc = d3d9_read_struct<D3D11_TEXTURE2D_DESC>(c, c.arg(1));
        std::vector<std::vector<uint8_t>> init; std::vector<D3D11_SUBRESOURCE_DATA> subs;
        if (c.arg(2)) {
            HRESULT bad = d3d11_read_texture_init(c, c.arg(2), desc, init, subs);
            if (bad == HRESULT(D3D11_GAP_HRESULT)) return d3d11_unbridged(h, p, "CreateTexture2D initial data format");
            if (FAILED(bad)) return uint32_t(bad);
        }
        ID3D11Texture2D* x = nullptr;
        HRESULT hr = d3d11_device(p)->CreateTexture2D(&desc, c.arg(2) ? subs.data() : nullptr, c.arg(3) ? &x : nullptr);
        const uint32_t result = d3d11_out_resource(maps, s, c, c.arg(3), "ID3D11Texture2D", hr, x);
        if (c.arg(2) && SUCCEEDED(hr) && x) maps->mark_written(x);
        return result;
    });
    s.method("ID3D11Device", 7, 4, [&s](Proxy& p, Cpu& c) -> uint32_t {
        D3D11_SHADER_RESOURCE_VIEW_DESC desc{}; D3D11_SHADER_RESOURCE_VIEW_DESC* dp = nullptr;
        if (c.arg(2)) { desc = d3d9_read_struct<D3D11_SHADER_RESOURCE_VIEW_DESC>(c, c.arg(2)); dp = &desc; }
        ID3D11ShaderResourceView* x = nullptr;
        HRESULT hr = d3d11_device(p)->CreateShaderResourceView(d3d11_obj<ID3D11Resource>(s, c.arg(1)), dp, c.arg(3) ? &x : nullptr);
        return d3d11_out(s, c, c.arg(3), "ID3D11ShaderResourceView", hr, x);
    });
    s.method("ID3D11Device", 8, 4, [&s](Proxy& p, Cpu& c) -> uint32_t {
        D3D11_UNORDERED_ACCESS_VIEW_DESC desc{}; D3D11_UNORDERED_ACCESS_VIEW_DESC* dp = nullptr;
        if (c.arg(2)) { desc = d3d9_read_struct<D3D11_UNORDERED_ACCESS_VIEW_DESC>(c, c.arg(2)); dp = &desc; }
        ID3D11UnorderedAccessView* x = nullptr;
        HRESULT hr = d3d11_device(p)->CreateUnorderedAccessView(d3d11_obj<ID3D11Resource>(s, c.arg(1)), dp, c.arg(3) ? &x : nullptr);
        return d3d11_out(s, c, c.arg(3), "ID3D11UnorderedAccessView", hr, x);
    });
    s.method("ID3D11Device", 9, 4, [&s](Proxy& p, Cpu& c) -> uint32_t {
        D3D11_RENDER_TARGET_VIEW_DESC desc{}; D3D11_RENDER_TARGET_VIEW_DESC* dp = nullptr;
        if (c.arg(2)) { desc = d3d9_read_struct<D3D11_RENDER_TARGET_VIEW_DESC>(c, c.arg(2)); dp = &desc; }
        ID3D11RenderTargetView* x = nullptr;
        HRESULT hr = d3d11_device(p)->CreateRenderTargetView(d3d11_obj<ID3D11Resource>(s, c.arg(1)), dp, c.arg(3) ? &x : nullptr);
        return d3d11_out(s, c, c.arg(3), "ID3D11RenderTargetView", hr, x);
    });
    s.method("ID3D11Device", 10, 4, [&s](Proxy& p, Cpu& c) -> uint32_t {
        D3D11_DEPTH_STENCIL_VIEW_DESC desc{}; D3D11_DEPTH_STENCIL_VIEW_DESC* dp = nullptr;
        if (c.arg(2)) { desc = d3d9_read_struct<D3D11_DEPTH_STENCIL_VIEW_DESC>(c, c.arg(2)); dp = &desc; }
        ID3D11DepthStencilView* x = nullptr;
        HRESULT hr = d3d11_device(p)->CreateDepthStencilView(d3d11_obj<ID3D11Resource>(s, c.arg(1)), dp, c.arg(3) ? &x : nullptr);
        return d3d11_out(s, c, c.arg(3), "ID3D11DepthStencilView", hr, x);
    });
    s.method("ID3D11Device", 11, 6, [&s](Proxy& p, Cpu& c) -> uint32_t {
        // D3D11_INPUT_ELEMENT_DESC is 28 bytes in PE32 (SemanticName is a guest pointer).
        if (!c.arg(1) || !c.arg(3) || !c.arg(2) || c.arg(2) > 32 || !c.arg(4)) return uint32_t(E_INVALIDARG);
        uint32_t n = c.arg(2);
        std::vector<std::string> names(n);
        std::vector<D3D11_INPUT_ELEMENT_DESC> elements(n);
        for (uint32_t i = 0; i < n; ++i) {
            uint32_t a = c.arg(1) + 28 * i;
            names[i] = d3d11_cstring(c, c.mem.r32(a));
            D3D11_INPUT_ELEMENT_DESC& e = elements[i];
            e.SemanticName = names[i].c_str(); e.SemanticIndex = c.mem.r32(a + 4);
            e.Format = DXGI_FORMAT(c.mem.r32(a + 8)); e.InputSlot = c.mem.r32(a + 12);
            e.AlignedByteOffset = c.mem.r32(a + 16); e.InputSlotClass = D3D11_INPUT_CLASSIFICATION(c.mem.r32(a + 20));
            e.InstanceDataStepRate = c.mem.r32(a + 24);
        }
        std::vector<uint8_t> code = c.mem.read_bytes(c.arg(3), c.arg(4));
        ID3D11InputLayout* x = nullptr;
        HRESULT hr = d3d11_device(p)->CreateInputLayout(elements.data(), n, code.data(), c.arg(4), c.arg(5) ? &x : nullptr);
        return d3d11_out(s, c, c.arg(5), "ID3D11InputLayout", hr, x);
    });
    s.method("ID3D11Device", 12, 5, [&s, &h](Proxy& p, Cpu& c) -> uint32_t {
        if (!c.arg(1) || !c.arg(2)) return uint32_t(E_POINTER);
        if (c.arg(3)) return d3d11_unbridged(h, p, "CreateVertexShader class linkage");
        std::vector<uint8_t> code = c.mem.read_bytes(c.arg(1), c.arg(2));
        ID3D11VertexShader* x = nullptr;
        HRESULT hr = d3d11_device(p)->CreateVertexShader(code.data(), c.arg(2), nullptr, c.arg(4) ? &x : nullptr);
        return d3d11_out(s, c, c.arg(4), "ID3D11VertexShader", hr, x);
    });
    s.method("ID3D11Device", 13, 5, [&s, &h](Proxy& p, Cpu& c) -> uint32_t {
        if (!c.arg(1) || !c.arg(2)) return uint32_t(E_POINTER);
        if (c.arg(3)) return d3d11_unbridged(h, p, "CreateGeometryShader class linkage");
        std::vector<uint8_t> code = c.mem.read_bytes(c.arg(1), c.arg(2));
        ID3D11GeometryShader* x = nullptr;
        HRESULT hr = d3d11_device(p)->CreateGeometryShader(code.data(), c.arg(2), nullptr, c.arg(4) ? &x : nullptr);
        return d3d11_out(s, c, c.arg(4), "ID3D11GeometryShader", hr, x);
    });
    s.method("ID3D11Device", 14, 10, [&s, &h](Proxy& p, Cpu& c) -> uint32_t {
        if (!c.arg(1) || !c.arg(2)) return uint32_t(E_POINTER);
        if (c.arg(2) > D3D9_GUEST_SIZE || c.arg(4) > 128 || (c.arg(4) && !c.arg(3)) || c.arg(6) > 4 || (c.arg(6) && !c.arg(5)))
            return uint32_t(E_INVALIDARG);
        if (c.arg(8)) return d3d11_unbridged(h, p, "CreateGeometryShaderWithStreamOutput class linkage");
        const uint32_t n = c.arg(4), ns = c.arg(6);
        std::vector<std::string> names(n);
        std::vector<D3D11_SO_DECLARATION_ENTRY> entries(n);
        for (uint32_t i = 0; i < n; ++i) {
            const uint32_t a = c.arg(3) + 16 * i;
            D3D11_SO_DECLARATION_ENTRY& e = entries[i];
            e.Stream = c.mem.r32(a);
            const uint32_t name_ptr = c.mem.r32(a + 4);
            if (name_ptr) { names[i] = d3d11_cstring(c, name_ptr); e.SemanticName = names[i].c_str(); }
            else e.SemanticName = nullptr;
            e.SemanticIndex = c.mem.r32(a + 8);
            e.StartComponent = c.mem.r8(a + 12);
            e.ComponentCount = c.mem.r8(a + 13);
            e.OutputSlot = c.mem.r8(a + 14);
        }
        std::vector<UINT> strides(ns);
        for (uint32_t i = 0; i < ns; ++i) strides[i] = c.mem.r32(c.arg(5) + 4 * i);
        std::vector<uint8_t> code = c.mem.read_bytes(c.arg(1), c.arg(2));
        ID3D11GeometryShader* x = nullptr;
        HRESULT hr = d3d11_device(p)->CreateGeometryShaderWithStreamOutput(
            code.data(), c.arg(2), entries.empty() ? nullptr : entries.data(), n,
            strides.empty() ? nullptr : strides.data(), ns, c.arg(7), nullptr, c.arg(9) ? &x : nullptr);
        return d3d11_out(s, c, c.arg(9), "ID3D11GeometryShader", hr, x);
    });
    s.method("ID3D11Device", 16, 5, [&s, &h](Proxy& p, Cpu& c) -> uint32_t {
        if (!c.arg(1) || !c.arg(2)) return uint32_t(E_POINTER);
        if (c.arg(2) > D3D9_GUEST_SIZE) return uint32_t(E_INVALIDARG);
        if (c.arg(3)) return d3d11_unbridged(h, p, "CreateHullShader class linkage");
        std::vector<uint8_t> code = c.mem.read_bytes(c.arg(1), c.arg(2));
        ID3D11HullShader* x = nullptr;
        HRESULT hr = d3d11_device(p)->CreateHullShader(code.data(), c.arg(2), nullptr, c.arg(4) ? &x : nullptr);
        return d3d11_out(s, c, c.arg(4), "ID3D11HullShader", hr, x);
    });
    s.method("ID3D11Device", 17, 5, [&s, &h](Proxy& p, Cpu& c) -> uint32_t {
        if (!c.arg(1) || !c.arg(2)) return uint32_t(E_POINTER);
        if (c.arg(2) > D3D9_GUEST_SIZE) return uint32_t(E_INVALIDARG);
        if (c.arg(3)) return d3d11_unbridged(h, p, "CreateDomainShader class linkage");
        std::vector<uint8_t> code = c.mem.read_bytes(c.arg(1), c.arg(2));
        ID3D11DomainShader* x = nullptr;
        HRESULT hr = d3d11_device(p)->CreateDomainShader(code.data(), c.arg(2), nullptr, c.arg(4) ? &x : nullptr);
        return d3d11_out(s, c, c.arg(4), "ID3D11DomainShader", hr, x);
    });
    s.method("ID3D11Device", 18, 5, [&s, &h](Proxy& p, Cpu& c) -> uint32_t {
        if (!c.arg(1) || !c.arg(2)) return uint32_t(E_POINTER);
        if (c.arg(3)) return d3d11_unbridged(h, p, "CreateComputeShader class linkage");
        std::vector<uint8_t> code = c.mem.read_bytes(c.arg(1), c.arg(2));
        ID3D11ComputeShader* x = nullptr;
        HRESULT hr = d3d11_device(p)->CreateComputeShader(code.data(), c.arg(2), nullptr, c.arg(4) ? &x : nullptr);
        return d3d11_out(s, c, c.arg(4), "ID3D11ComputeShader", hr, x);
    });
    s.method("ID3D11Device", 15, 5, [&s, &h](Proxy& p, Cpu& c) -> uint32_t {
        if (!c.arg(1) || !c.arg(2)) return uint32_t(E_POINTER);
        if (c.arg(3)) return d3d11_unbridged(h, p, "CreatePixelShader class linkage");
        std::vector<uint8_t> code = c.mem.read_bytes(c.arg(1), c.arg(2));
        ID3D11PixelShader* x = nullptr;
        HRESULT hr = d3d11_device(p)->CreatePixelShader(code.data(), c.arg(2), nullptr, c.arg(4) ? &x : nullptr);
        return d3d11_out(s, c, c.arg(4), "ID3D11PixelShader", hr, x);
    });
    s.method("ID3D11Device", 20, 3, [&s](Proxy& p, Cpu& c) -> uint32_t {
        if (!c.arg(1)) return uint32_t(E_POINTER);
        D3D11_BLEND_DESC d = d3d9_read_struct<D3D11_BLEND_DESC>(c, c.arg(1));
        ID3D11BlendState* x = nullptr; HRESULT hr = d3d11_device(p)->CreateBlendState(&d, c.arg(2) ? &x : nullptr);
        return d3d11_out(s, c, c.arg(2), "ID3D11BlendState", hr, x);
    });
    s.method("ID3D11Device", 21, 3, [&s](Proxy& p, Cpu& c) -> uint32_t {
        if (!c.arg(1)) return uint32_t(E_POINTER);
        D3D11_DEPTH_STENCIL_DESC d = d3d9_read_struct<D3D11_DEPTH_STENCIL_DESC>(c, c.arg(1));
        ID3D11DepthStencilState* x = nullptr; HRESULT hr = d3d11_device(p)->CreateDepthStencilState(&d, c.arg(2) ? &x : nullptr);
        return d3d11_out(s, c, c.arg(2), "ID3D11DepthStencilState", hr, x);
    });
    s.method("ID3D11Device", 22, 3, [&s](Proxy& p, Cpu& c) -> uint32_t {
        if (!c.arg(1)) return uint32_t(E_POINTER);
        D3D11_RASTERIZER_DESC d = d3d9_read_struct<D3D11_RASTERIZER_DESC>(c, c.arg(1));
        ID3D11RasterizerState* x = nullptr; HRESULT hr = d3d11_device(p)->CreateRasterizerState(&d, c.arg(2) ? &x : nullptr);
        return d3d11_out(s, c, c.arg(2), "ID3D11RasterizerState", hr, x);
    });
    s.method("ID3D11Device", 23, 3, [&s](Proxy& p, Cpu& c) -> uint32_t {
        if (!c.arg(1)) return uint32_t(E_POINTER);
        D3D11_SAMPLER_DESC d = d3d9_read_struct<D3D11_SAMPLER_DESC>(c, c.arg(1));
        ID3D11SamplerState* x = nullptr; HRESULT hr = d3d11_device(p)->CreateSamplerState(&d, c.arg(2) ? &x : nullptr);
        return d3d11_out(s, c, c.arg(2), "ID3D11SamplerState", hr, x);
    });
    s.method("ID3D11Device", 24, 3, [&s](Proxy& p, Cpu& c) -> uint32_t {
        if (!c.arg(1)) return uint32_t(E_POINTER);
        D3D11_QUERY_DESC desc = d3d9_read_struct<D3D11_QUERY_DESC>(c, c.arg(1));
        ID3D11Query* x = nullptr; HRESULT hr = d3d11_device(p)->CreateQuery(&desc, c.arg(2) ? &x : nullptr);
        return d3d11_out(s, c, c.arg(2), "ID3D11Query", hr, x);
    });
    s.method("ID3D11Device", 29, 3, [](Proxy& p, Cpu& c) -> uint32_t {
        if (!c.arg(2)) return uint32_t(E_POINTER);
        UINT support = 0;
        HRESULT hr = d3d11_device(p)->CheckFormatSupport(DXGI_FORMAT(c.arg(1)), &support);
        if (SUCCEEDED(hr)) c.mem.w32(c.arg(2), support);
        return uint32_t(hr);
    });
    s.method("ID3D11Device", 30, 4, [](Proxy& p, Cpu& c) -> uint32_t {
        if (!c.arg(3)) return uint32_t(E_POINTER);
        UINT levels = 0;
        HRESULT hr = d3d11_device(p)->CheckMultisampleQualityLevels(DXGI_FORMAT(c.arg(1)), c.arg(2), &levels);
        if (SUCCEEDED(hr)) c.mem.w32(c.arg(3), levels);
        return uint32_t(hr);
    });
    // CheckFeatureSupport: one of the plain-data features, with exactly the host struct's size. The guest's
    // input is forwarded (FORMAT_SUPPORT reads InFormat) and the output copied back only on success.
    s.method("ID3D11Device", 33, 4, [&h](Proxy& p, Cpu& c) -> uint32_t {
        const D3d11FeatureSize* known = nullptr;
        for (const auto& f : kD3D11Features) if (uint32_t(f.feature) == c.arg(1)) known = &f;
        if (!known) return d3d11_unbridged(h, p, "CheckFeatureSupport feature");
        if (!c.arg(2)) return uint32_t(E_POINTER);
        if (c.arg(3) != known->size) return uint32_t(E_INVALIDARG);
        std::vector<uint8_t> data = c.mem.read_bytes(c.arg(2), known->size);
        HRESULT hr = d3d11_device(p)->CheckFeatureSupport(known->feature, data.data(), known->size);
        if (SUCCEEDED(hr)) c.mem.write_bytes(c.arg(2), data.data(), known->size);
        return uint32_t(hr);
    });
    s.method("ID3D11Device", 34, 4, [](Proxy& p, Cpu& c) -> uint32_t { return d3d11_get_private_data<ID3D11Device>(p, c); });
    s.method("ID3D11Device", 35, 4, [](Proxy& p, Cpu& c) -> uint32_t { return d3d11_set_private_data<ID3D11Device>(p, c); });
    s.method("ID3D11Device", 37, 1, [](Proxy& p, Cpu&) -> uint32_t { return uint32_t(d3d11_device(p)->GetFeatureLevel()); });
    s.method("ID3D11Device", 38, 1, [](Proxy& p, Cpu&) -> uint32_t { return d3d11_device(p)->GetCreationFlags(); });
    s.method("ID3D11Device", 39, 1, [](Proxy& p, Cpu&) -> uint32_t { return uint32_t(d3d11_device(p)->GetDeviceRemovedReason()); });
    s.method("ID3D11Device", 40, 2, [&s](Proxy& p, Cpu& c) -> uint32_t {
        if (!c.arg(1)) return uint32_t(E_POINTER);
        ID3D11DeviceContext* x = nullptr; d3d11_device(p)->GetImmediateContext(&x);
        return d3d11_out(s, c, c.arg(1), "ID3D11DeviceContext", S_OK, x);
    });
    s.method("ID3D11Device", 41, 2, [](Proxy& p, Cpu& c) -> uint32_t { return uint32_t(d3d11_device(p)->SetExceptionMode(c.arg(1))); });
    s.method("ID3D11Device", 42, 1, [](Proxy& p, Cpu&) -> uint32_t { return d3d11_device(p)->GetExceptionMode(); });

    // ---- ID3D11Buffer / ID3D11Texture2D: both descriptors are pointer-free DWORDs (24 and 44 bytes)
    for (const char* iface : {"ID3D11Buffer", "ID3D11Texture1D", "ID3D11Texture2D", "ID3D11Texture3D"})
        s.method(iface, 7, 2, [](Proxy& p, Cpu& c) -> uint32_t {
            if (!c.arg(1)) return uint32_t(E_POINTER);
            D3D11_RESOURCE_DIMENSION dim = D3D11_RESOURCE_DIMENSION_UNKNOWN; d3d11_as<ID3D11Resource>(p.host)->GetType(&dim);
            c.mem.w32(c.arg(1), uint32_t(dim)); return 0;
        });
    s.method("ID3D11Buffer", 10, 2, [](Proxy& p, Cpu& c) -> uint32_t {
        if (!c.arg(1)) return uint32_t(E_POINTER);
        D3D11_BUFFER_DESC d{}; d3d11_as<ID3D11Buffer>(p.host)->GetDesc(&d);
        c.mem.write_bytes(c.arg(1), &d, sizeof d); return 0;
    });
    s.method("ID3D11Texture2D", 10, 2, [](Proxy& p, Cpu& c) -> uint32_t {
        if (!c.arg(1)) return uint32_t(E_POINTER);
        D3D11_TEXTURE2D_DESC d{}; d3d11_as<ID3D11Texture2D>(p.host)->GetDesc(&d);
        c.mem.write_bytes(c.arg(1), &d, sizeof d); return 0;
    });
    s.method("ID3D11Texture1D", 10, 2, d3d11_get_desc<ID3D11Texture1D, D3D11_TEXTURE1D_DESC>);
    s.method("ID3D11Texture3D", 10, 2, d3d11_get_desc<ID3D11Texture3D, D3D11_TEXTURE3D_DESC>);

    // ---- GetDevice (3), GetPrivateData (4), SetPrivateData (5) on every device child, view GetResource (7)/GetDesc (8), state GetDesc (7)
    for (const char* iface : {"ID3D11Buffer", "ID3D11Texture1D", "ID3D11Texture2D", "ID3D11Texture3D", "ID3D11RenderTargetView",
                              "ID3D11ShaderResourceView", "ID3D11DepthStencilView", "ID3D11UnorderedAccessView", "ID3D11Query",
                              "ID3D11VertexShader", "ID3D11PixelShader", "ID3D11GeometryShader", "ID3D11ComputeShader",
                              "ID3D11HullShader", "ID3D11DomainShader", "ID3D11InputLayout", "ID3D11BlendState",
                              "ID3D11RasterizerState", "ID3D11DepthStencilState", "ID3D11SamplerState", "ID3D11DeviceContext",
                              "ID3D11CommandList"}) {
        s.method(iface, 3, 2, [&s](Proxy& p, Cpu& c) -> uint32_t { return d3d11_get_device(s, p, c); });
        s.method(iface, 4, 4, [](Proxy& p, Cpu& c) -> uint32_t { return d3d11_get_private_data<ID3D11DeviceChild>(p, c); });
        s.method(iface, 5, 4, [](Proxy& p, Cpu& c) -> uint32_t { return d3d11_set_private_data<ID3D11DeviceChild>(p, c); });
    }
    // The resource comes back with a reference and is wrapped as the interface its dimension names. A resource
    // the guest has released is wrapped again, so its map state is hooked like any created resource.
    for (const char* iface : {"ID3D11RenderTargetView", "ID3D11ShaderResourceView", "ID3D11DepthStencilView", "ID3D11UnorderedAccessView"})
        s.method(iface, 7, 2, [&s, &h, maps](Proxy& p, Cpu& c) -> uint32_t {
            if (!c.arg(1)) return uint32_t(E_POINTER);
            ID3D11Resource* resource = nullptr;
            d3d11_as<ID3D11View>(p.host)->GetResource(&resource);
            D3D11_RESOURCE_DIMENSION dim = D3D11_RESOURCE_DIMENSION_UNKNOWN;
            if (resource) resource->GetType(&dim);
            const char* name = d3d11_resource_iface(dim);
            if (resource && !name) {
                resource->Release(); resource = nullptr;
                d3d11_gap_text(h, (std::string(p.iface) + "::GetResource resource type").c_str());
            }
            return d3d11_out_resource(maps, s, c, c.arg(1), name ? name : "ID3D11Buffer", S_OK, resource);
        });
    s.method("ID3D11RenderTargetView", 8, 2, d3d11_get_desc<ID3D11RenderTargetView, D3D11_RENDER_TARGET_VIEW_DESC>);
    s.method("ID3D11ShaderResourceView", 8, 2, d3d11_get_desc<ID3D11ShaderResourceView, D3D11_SHADER_RESOURCE_VIEW_DESC>);
    s.method("ID3D11DepthStencilView", 8, 2, d3d11_get_desc<ID3D11DepthStencilView, D3D11_DEPTH_STENCIL_VIEW_DESC>);
    s.method("ID3D11UnorderedAccessView", 8, 2, d3d11_get_desc<ID3D11UnorderedAccessView, D3D11_UNORDERED_ACCESS_VIEW_DESC>);
    s.method("ID3D11BlendState", 7, 2, d3d11_get_desc<ID3D11BlendState, D3D11_BLEND_DESC>);
    s.method("ID3D11RasterizerState", 7, 2, d3d11_get_desc<ID3D11RasterizerState, D3D11_RASTERIZER_DESC>);
    s.method("ID3D11DepthStencilState", 7, 2, d3d11_get_desc<ID3D11DepthStencilState, D3D11_DEPTH_STENCIL_DESC>);
    s.method("ID3D11SamplerState", 7, 2, d3d11_get_desc<ID3D11SamplerState, D3D11_SAMPLER_DESC>);

    // ---- ID3D11Query: GetDataSize (a byte count, returned as is) and GetDesc (two DWORDs)
    s.method("ID3D11Query", 7, 1, [](Proxy& p, Cpu&) -> uint32_t { return d3d11_as<ID3D11Query>(p.host)->GetDataSize(); });
    s.method("ID3D11Query", 8, 2, [](Proxy& p, Cpu& c) -> uint32_t {
        if (!c.arg(1)) return uint32_t(E_POINTER);
        D3D11_QUERY_DESC d{}; d3d11_as<ID3D11Query>(p.host)->GetDesc(&d);
        c.mem.write_bytes(c.arg(1), &d, sizeof d); return 0;
    });

    // ---- ID3D11DeviceContext: the draw path (state binds, uploads, clears, draws)
    s.method("ID3D11DeviceContext", 7, 4, [&s](Proxy& p, Cpu& c) -> uint32_t {
        std::vector<ID3D11Buffer*> buffers;
        if (!d3d11_objects(s, c, c.arg(3), c.arg(2), buffers, 14)) return uint32_t(E_INVALIDARG);
        d3d11_context(p)->VSSetConstantBuffers(c.arg(1), c.arg(2), buffers.data()); return 0;
    });
    s.method("ID3D11DeviceContext", 16, 4, [&s](Proxy& p, Cpu& c) -> uint32_t {
        std::vector<ID3D11Buffer*> buffers;
        if (!d3d11_objects(s, c, c.arg(3), c.arg(2), buffers, 14)) return uint32_t(E_INVALIDARG);
        d3d11_context(p)->PSSetConstantBuffers(c.arg(1), c.arg(2), buffers.data()); return 0;
    });
    s.method("ID3D11DeviceContext", 8, 4, [&s](Proxy& p, Cpu& c) -> uint32_t {
        std::vector<ID3D11ShaderResourceView*> views;
        if (!d3d11_objects(s, c, c.arg(3), c.arg(2), views, 128)) return uint32_t(E_INVALIDARG);
        d3d11_context(p)->PSSetShaderResources(c.arg(1), c.arg(2), views.data()); return 0;
    });
    s.method("ID3D11DeviceContext", 10, 4, [&s](Proxy& p, Cpu& c) -> uint32_t {
        std::vector<ID3D11SamplerState*> samplers;
        if (!d3d11_objects(s, c, c.arg(3), c.arg(2), samplers, 16)) return uint32_t(E_INVALIDARG);
        d3d11_context(p)->PSSetSamplers(c.arg(1), c.arg(2), samplers.data()); return 0;
    });
    s.method("ID3D11DeviceContext", 9, 4, [&s, &h](Proxy& p, Cpu& c) -> uint32_t {
        if (c.arg(2) || c.arg(3)) return d3d11_unbridged(h, p, "PSSetShader class instances");
        d3d11_context(p)->PSSetShader(d3d11_obj<ID3D11PixelShader>(s, c.arg(1)), nullptr, 0); return 0;
    });
    s.method("ID3D11DeviceContext", 11, 4, [&s, &h](Proxy& p, Cpu& c) -> uint32_t {
        if (c.arg(2) || c.arg(3)) return d3d11_unbridged(h, p, "VSSetShader class instances");
        d3d11_context(p)->VSSetShader(d3d11_obj<ID3D11VertexShader>(s, c.arg(1)), nullptr, 0); return 0;
    });
    s.method("ID3D11DeviceContext", 12, 4, [](Proxy& p, Cpu& c) -> uint32_t { d3d11_context(p)->DrawIndexed(c.arg(1), c.arg(2), int32_t(c.arg(3))); return 0; });
    s.method("ID3D11DeviceContext", 13, 3, [](Proxy& p, Cpu& c) -> uint32_t { d3d11_context(p)->Draw(c.arg(1), c.arg(2)); return 0; });
    // Map direction follows the mode, and the host's memory is read only when the guest may read it:
    //   READ, READ_WRITE   host -> scratch now; READ_WRITE copies the whole scratch back on Unmap.
    //   WRITE_DISCARD      scratch zeroed (contents are undefined); the whole scratch is copied back.
    //   WRITE_NO_OVERWRITE scratch seeded from the shadow of the last write, never from the host; Unmap
    //                      copies back only the bytes the guest changed, so earlier data and bytes the GPU
    //                      may still read are untouched. With no shadow to seed from it is a named gap.
    //   WRITE              the same, and a staging resource the CPU can read is seeded from the host instead.
    //                      A write-only staging subresource nothing has written yet is zeroed, and the whole
    //                      scratch is copied back.
    // The scratch is one guest range per subresource, reused by every map. The guest's output struct is
    // probed before the host Map, and a failure after it unmaps again, so the host is never left mapped.
    s.method("ID3D11DeviceContext", 14, 6, [&s, &h, maps](Proxy& p, Cpu& c) -> uint32_t {
        if (!c.arg(1) || !c.arg(5)) return uint32_t(E_POINTER);
        Proxy& rp = s.by_guest(c.arg(1));
        ID3D11Resource* resource = d3d11_as<ID3D11Resource>(rp.host);
        const uint32_t sub = c.arg(2), mode = c.arg(3);
        if (mode < D3D11_MAP_READ || mode > D3D11_MAP_WRITE_NO_OVERWRITE) return uint32_t(E_INVALIDARG);
        { const uint8_t zero[12] = {}; c.mem.write_bytes(c.arg(5), zero, sizeof zero); }
        D3d11MapState::Entry& e = maps->entries[{rp.host, sub, p.host}];
        if (e.active) return 0x887A0001u;   // DXGI_ERROR_INVALID_CALL: already mapped
        const bool diff = mode == D3D11_MAP_WRITE || mode == D3D11_MAP_WRITE_NO_OVERWRITE;
        bool seed_from_host = false, full_writeback = false;
        if (mode == D3D11_MAP_WRITE_NO_OVERWRITE && !e.shadow_valid) return d3d11_unbridged(h, p, "Map WRITE_NO_OVERWRITE without a prior write to seed from");
        if (mode == D3D11_MAP_WRITE && !e.shadow_valid) {
            if (d3d11_cpu_readable(resource)) seed_from_host = true;
            else if (d3d11_staging_write_only(resource) && !maps->is_written(rp.host, sub)) full_writeback = true;
            else return d3d11_unbridged(h, p, "Map WRITE without a prior write to seed from");
        }
        D3D11_MAPPED_SUBRESOURCE m{};
        HRESULT hr = d3d11_context(p)->Map(resource, sub, D3D11_MAP(mode), c.arg(4), &m);
        if (FAILED(hr)) return uint32_t(hr);
        try {
            uint32_t size = d3d11_subresource_bytes(resource, sub, m.RowPitch);
            if (!size || !m.pData) { d3d11_context(p)->Unmap(resource, sub); return d3d11_unbridged(h, p, "Map resource type"); }
            if (diff && e.shadow_valid && e.shadow.size() != size) { d3d11_context(p)->Unmap(resource, sub); return d3d11_unbridged(h, p, "Map size changed since the last write"); }
            uint32_t at = maps->acquire(h, c, e, size);
            if (mode == D3D11_MAP_READ || mode == D3D11_MAP_READ_WRITE) c.mem.write_bytes(at, m.pData, size);
            else if (mode == D3D11_MAP_WRITE_DISCARD || full_writeback) { std::vector<uint8_t> zeros(size); c.mem.write_bytes(at, zeros.data(), size); }
            else {
                if (seed_from_host) { e.shadow.assign(static_cast<uint8_t*>(m.pData), static_cast<uint8_t*>(m.pData) + size); e.shadow_valid = true; }
                c.mem.write_bytes(at, e.shadow.data(), size);
            }
            c.mem.w32(c.arg(5), at); c.mem.w32(c.arg(5) + 4, m.RowPitch); c.mem.w32(c.arg(5) + 8, m.DepthPitch);
            e.active = true; e.host = m.pData; e.size = size; e.mode = mode; e.full_writeback = full_writeback;
        } catch (...) { e.active = false; e.full_writeback = false; d3d11_context(p)->Unmap(resource, sub); throw; }
        return uint32_t(hr);
    });
    // Unmap writes back through the mode's rule before the host Unmap; one with no active map is a no-op.
    // A full_writeback map has no shadow, so all of its scratch goes back.
    s.method("ID3D11DeviceContext", 15, 3, [&s, maps](Proxy& p, Cpu& c) -> uint32_t {
        if (!c.arg(1)) return 0;
        Proxy& rp = s.by_guest(c.arg(1));
        auto it = maps->entries.find({rp.host, c.arg(2), p.host});
        if (it == maps->entries.end() || !it->second.active) return 0;
        D3d11MapState::Entry& e = it->second;
        if (e.mode != D3D11_MAP_READ) {
            std::vector<uint8_t> bytes = c.mem.read_bytes(e.scratch, e.size);
            uint8_t* host = static_cast<uint8_t*>(e.host);
            if (!e.full_writeback && (e.mode == D3D11_MAP_WRITE || e.mode == D3D11_MAP_WRITE_NO_OVERWRITE)) {
                for (size_t i = 0; i < bytes.size();) {
                    if (bytes[i] == e.shadow[i]) { ++i; continue; }
                    size_t j = i; while (j < bytes.size() && bytes[j] != e.shadow[j]) ++j;
                    memcpy(host + i, bytes.data() + i, j - i); i = j;
                }
            } else memcpy(host, bytes.data(), bytes.size());
            e.shadow = std::move(bytes); e.shadow_valid = true; e.full_writeback = false;
            maps->mark_written(rp.host, c.arg(2));
        }
        e.active = false;
        d3d11_as<ID3D11DeviceContext>(p.host)->Unmap(d3d11_as<ID3D11Resource>(rp.host), c.arg(2));
        return 0;
    });
    s.method("ID3D11DeviceContext", 17, 2, [&s](Proxy& p, Cpu& c) -> uint32_t { d3d11_context(p)->IASetInputLayout(d3d11_obj<ID3D11InputLayout>(s, c.arg(1))); return 0; });
    s.method("ID3D11DeviceContext", 18, 6, [&s](Proxy& p, Cpu& c) -> uint32_t {
        std::vector<ID3D11Buffer*> buffers;
        if (!d3d11_objects(s, c, c.arg(3), c.arg(2), buffers, 32) || (c.arg(2) && (!c.arg(4) || !c.arg(5)))) return uint32_t(E_INVALIDARG);
        std::vector<UINT> strides(c.arg(2)), offsets(c.arg(2));
        for (uint32_t i = 0; i < c.arg(2); ++i) { strides[i] = c.mem.r32(c.arg(4) + 4 * i); offsets[i] = c.mem.r32(c.arg(5) + 4 * i); }
        d3d11_context(p)->IASetVertexBuffers(c.arg(1), c.arg(2), buffers.data(), strides.data(), offsets.data());
        return 0;
    });
    s.method("ID3D11DeviceContext", 19, 4, [&s](Proxy& p, Cpu& c) -> uint32_t {
        d3d11_context(p)->IASetIndexBuffer(d3d11_obj<ID3D11Buffer>(s, c.arg(1)), DXGI_FORMAT(c.arg(2)), c.arg(3)); return 0;
    });
    s.method("ID3D11DeviceContext", 24, 2, [](Proxy& p, Cpu& c) -> uint32_t { d3d11_context(p)->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY(c.arg(1))); return 0; });
    s.method("ID3D11DeviceContext", 33, 4, [&s](Proxy& p, Cpu& c) -> uint32_t {
        std::vector<ID3D11RenderTargetView*> targets;
        if (!d3d11_objects(s, c, c.arg(2), c.arg(1), targets, 8)) return uint32_t(E_INVALIDARG);
        d3d11_context(p)->OMSetRenderTargets(c.arg(1), targets.data(), d3d11_obj<ID3D11DepthStencilView>(s, c.arg(3))); return 0;
    });
    s.method("ID3D11DeviceContext", 35, 4, [&s](Proxy& p, Cpu& c) -> uint32_t {
        float factor[4]{1, 1, 1, 1};
        if (c.arg(2)) { auto bytes = c.mem.read_bytes(c.arg(2), sizeof(factor)); memcpy(factor, bytes.data(), sizeof(factor)); }
        d3d11_context(p)->OMSetBlendState(d3d11_obj<ID3D11BlendState>(s, c.arg(1)), c.arg(2) ? factor : nullptr, c.arg(3)); return 0;
    });
    s.method("ID3D11DeviceContext", 36, 3, [&s](Proxy& p, Cpu& c) -> uint32_t {
        d3d11_context(p)->OMSetDepthStencilState(d3d11_obj<ID3D11DepthStencilState>(s, c.arg(1)), c.arg(2)); return 0;
    });
    s.method("ID3D11DeviceContext", 43, 2, [&s](Proxy& p, Cpu& c) -> uint32_t { d3d11_context(p)->RSSetState(d3d11_obj<ID3D11RasterizerState>(s, c.arg(1))); return 0; });
    s.method("ID3D11DeviceContext", 44, 3, [](Proxy& p, Cpu& c) -> uint32_t {
        if (c.arg(1) > 16 || (c.arg(1) && !c.arg(2))) return uint32_t(E_INVALIDARG);
        std::vector<D3D11_VIEWPORT> viewports(c.arg(1));
        for (uint32_t i = 0; i < c.arg(1); ++i) viewports[i] = d3d9_read_struct<D3D11_VIEWPORT>(c, c.arg(2) + i * sizeof(D3D11_VIEWPORT));
        d3d11_context(p)->RSSetViewports(c.arg(1), viewports.data()); return 0;
    });
    s.method("ID3D11DeviceContext", 45, 3, [](Proxy& p, Cpu& c) -> uint32_t {
        if (c.arg(1) > 16 || (c.arg(1) && !c.arg(2))) return uint32_t(E_INVALIDARG);
        std::vector<RECT> rects(c.arg(1));
        for (uint32_t i = 0; i < c.arg(1); ++i) rects[i] = d3d9_read_struct<RECT>(c, c.arg(2) + i * sizeof(D3D11_RECT));
        d3d11_context(p)->RSSetScissorRects(c.arg(1), rects.data()); return 0;
    });
    s.method("ID3D11DeviceContext", 48, 7, [&s, &h, maps](Proxy& p, Cpu& c) -> uint32_t {
        ID3D11Resource* dst = d3d11_obj<ID3D11Resource>(s, c.arg(1));
        D3D11_BOX box{}; const D3D11_BOX* region = nullptr;
        if (c.arg(3)) { box = d3d9_read_struct<D3D11_BOX>(c, c.arg(3)); region = &box; }
        int64_t size = dst && c.arg(4) ? d3d11_update_bytes(dst, c.arg(2), region, c.arg(5)) : -1;
        if (size == -2) return d3d11_unbridged(h, p, "UpdateSubresource format");
        if (size < 0) return uint32_t(E_INVALIDARG);
        if (size == 0) return 0;
        std::vector<uint8_t> data = c.mem.read_bytes(c.arg(4), uint32_t(size));
        d3d11_context(p)->UpdateSubresource(dst, c.arg(2), region, data.data(), c.arg(5), c.arg(6));
        maps->invalidate(s.by_guest(c.arg(1)).host, c.arg(2)); return 0;
    });
    s.method("ID3D11DeviceContext", 50, 3, [&s](Proxy& p, Cpu& c) -> uint32_t {
        if (!c.arg(2)) return uint32_t(E_POINTER);
        float color[4];
        auto bytes = c.mem.read_bytes(c.arg(2), sizeof(color)); memcpy(color, bytes.data(), sizeof(color));
        d3d11_context(p)->ClearRenderTargetView(d3d11_obj<ID3D11RenderTargetView>(s, c.arg(1)), color);
        return 0;
    });
    // Depth is a float and Stencil a UINT8, each passed in a 4-byte stack slot.
    s.method("ID3D11DeviceContext", 53, 5, [&s](Proxy& p, Cpu& c) -> uint32_t {
        ID3D11DepthStencilView* view = d3d11_obj<ID3D11DepthStencilView>(s, c.arg(1));
        if (!view) return uint32_t(E_POINTER);
        float depth; uint32_t bits = c.arg(3); memcpy(&depth, &bits, sizeof depth);
        d3d11_context(p)->ClearDepthStencilView(view, c.arg(2), depth, uint8_t(c.arg(4) & 0xFF));
        return 0;
    });

    // ---- ID3D11DeviceContext: instancing, vertex-stage binds, queries, copies, state
    s.method("ID3D11DeviceContext", 20, 6, [](Proxy& p, Cpu& c) -> uint32_t {
        d3d11_context(p)->DrawIndexedInstanced(c.arg(1), c.arg(2), c.arg(3), int32_t(c.arg(4)), c.arg(5)); return 0;
    });
    s.method("ID3D11DeviceContext", 21, 5, [](Proxy& p, Cpu& c) -> uint32_t {
        d3d11_context(p)->DrawInstanced(c.arg(1), c.arg(2), c.arg(3), c.arg(4)); return 0;
    });
    s.method("ID3D11DeviceContext", 25, 4, [&s](Proxy& p, Cpu& c) -> uint32_t {
        std::vector<ID3D11ShaderResourceView*> views;
        if (!d3d11_objects(s, c, c.arg(3), c.arg(2), views, 128)) return uint32_t(E_INVALIDARG);
        d3d11_context(p)->VSSetShaderResources(c.arg(1), c.arg(2), views.data()); return 0;
    });
    s.method("ID3D11DeviceContext", 26, 4, [&s](Proxy& p, Cpu& c) -> uint32_t {
        std::vector<ID3D11SamplerState*> samplers;
        if (!d3d11_objects(s, c, c.arg(3), c.arg(2), samplers, 16)) return uint32_t(E_INVALIDARG);
        d3d11_context(p)->VSSetSamplers(c.arg(1), c.arg(2), samplers.data()); return 0;
    });
    s.method("ID3D11DeviceContext", 27, 2, [&s](Proxy& p, Cpu& c) -> uint32_t {
        ID3D11Asynchronous* async = d3d11_obj<ID3D11Asynchronous>(s, c.arg(1));
        if (!async) return uint32_t(E_POINTER);
        d3d11_context(p)->Begin(async); return 0;
    });
    s.method("ID3D11DeviceContext", 28, 2, [&s](Proxy& p, Cpu& c) -> uint32_t {
        ID3D11Asynchronous* async = d3d11_obj<ID3D11Asynchronous>(s, c.arg(1));
        if (!async) return uint32_t(E_POINTER);
        d3d11_context(p)->End(async); return 0;
    });
    // GetData: S_FALSE (not ready) crosses unchanged and writes nothing; query results are
    // small (the largest, pipeline statistics, is 88 bytes), so a big DataSize is invalid.
    s.method("ID3D11DeviceContext", 29, 5, [&s](Proxy& p, Cpu& c) -> uint32_t {
        ID3D11Asynchronous* async = d3d11_obj<ID3D11Asynchronous>(s, c.arg(1));
        if (!async) return uint32_t(E_POINTER);
        uint32_t size = c.arg(3);
        if (size > 4096) return uint32_t(E_INVALIDARG);
        std::vector<uint8_t> data(c.arg(2) ? size : 0);
        HRESULT hr = d3d11_context(p)->GetData(async, c.arg(2) ? data.data() : nullptr, size, c.arg(4));
        if (hr == S_OK && !data.empty()) c.mem.write_bytes(c.arg(2), data.data(), uint32_t(data.size()));
        return uint32_t(hr);
    });
    s.method("ID3D11DeviceContext", 46, 9, [&s, maps](Proxy& p, Cpu& c) -> uint32_t {
        ID3D11Resource* dst = d3d11_obj<ID3D11Resource>(s, c.arg(1));
        ID3D11Resource* src = d3d11_obj<ID3D11Resource>(s, c.arg(6));
        if (!dst || !src) return uint32_t(E_POINTER);
        D3D11_BOX box{}; const D3D11_BOX* region = nullptr;
        if (c.arg(8)) { box = d3d9_read_struct<D3D11_BOX>(c, c.arg(8)); region = &box; }
        d3d11_context(p)->CopySubresourceRegion(dst, c.arg(2), c.arg(3), c.arg(4), c.arg(5), src, c.arg(7), region);
        maps->invalidate(s.by_guest(c.arg(1)).host, c.arg(2)); return 0;
    });
    s.method("ID3D11DeviceContext", 47, 3, [&s, maps](Proxy& p, Cpu& c) -> uint32_t {
        ID3D11Resource* dst = d3d11_obj<ID3D11Resource>(s, c.arg(1));
        ID3D11Resource* src = d3d11_obj<ID3D11Resource>(s, c.arg(2));
        if (!dst || !src) return uint32_t(E_POINTER);
        d3d11_context(p)->CopyResource(dst, src);
        maps->invalidate(s.by_guest(c.arg(1)).host); return 0;
    });
    s.method("ID3D11DeviceContext", 54, 2, [&s](Proxy& p, Cpu& c) -> uint32_t {
        ID3D11ShaderResourceView* view = d3d11_obj<ID3D11ShaderResourceView>(s, c.arg(1));
        if (!view) return uint32_t(E_POINTER);
        d3d11_context(p)->GenerateMips(view); return 0;
    });
    s.method("ID3D11DeviceContext", 57, 6, [&s, maps](Proxy& p, Cpu& c) -> uint32_t {
        ID3D11Resource* dst = d3d11_obj<ID3D11Resource>(s, c.arg(1));
        ID3D11Resource* src = d3d11_obj<ID3D11Resource>(s, c.arg(3));
        if (!dst || !src) return uint32_t(E_POINTER);
        d3d11_context(p)->ResolveSubresource(dst, c.arg(2), src, c.arg(4), DXGI_FORMAT(c.arg(5)));
        maps->invalidate(s.by_guest(c.arg(1)).host, c.arg(2)); return 0;
    });
    s.method("ID3D11DeviceContext", 110, 1, [](Proxy& p, Cpu&) -> uint32_t { d3d11_context(p)->ClearState(); return 0; });
    s.method("ID3D11DeviceContext", 111, 1, [](Proxy& p, Cpu&) -> uint32_t { d3d11_context(p)->Flush(); return 0; });

    // ---- ID3D11DeviceContext: geometry and compute stage binds, dispatch, indirect draws, UAV output merger
    s.method("ID3D11DeviceContext", 22, 4, [&s](Proxy& p, Cpu& c) -> uint32_t {
        std::vector<ID3D11Buffer*> buffers;
        if (!d3d11_objects(s, c, c.arg(3), c.arg(2), buffers, 14)) return uint32_t(E_INVALIDARG);
        d3d11_context(p)->GSSetConstantBuffers(c.arg(1), c.arg(2), buffers.data()); return 0;
    });
    s.method("ID3D11DeviceContext", 23, 4, [&s, &h](Proxy& p, Cpu& c) -> uint32_t {
        if (c.arg(2) || c.arg(3)) return d3d11_unbridged(h, p, "GSSetShader class instances");
        d3d11_context(p)->GSSetShader(d3d11_obj<ID3D11GeometryShader>(s, c.arg(1)), nullptr, 0); return 0;
    });
    s.method("ID3D11DeviceContext", 31, 4, [&s](Proxy& p, Cpu& c) -> uint32_t {
        std::vector<ID3D11ShaderResourceView*> views;
        if (!d3d11_objects(s, c, c.arg(3), c.arg(2), views, 128)) return uint32_t(E_INVALIDARG);
        d3d11_context(p)->GSSetShaderResources(c.arg(1), c.arg(2), views.data()); return 0;
    });
    s.method("ID3D11DeviceContext", 32, 4, [&s](Proxy& p, Cpu& c) -> uint32_t {
        std::vector<ID3D11SamplerState*> samplers;
        if (!d3d11_objects(s, c, c.arg(3), c.arg(2), samplers, 16)) return uint32_t(E_INVALIDARG);
        d3d11_context(p)->GSSetSamplers(c.arg(1), c.arg(2), samplers.data()); return 0;
    });
    s.method("ID3D11DeviceContext", 67, 4, [&s](Proxy& p, Cpu& c) -> uint32_t {
        std::vector<ID3D11ShaderResourceView*> views;
        if (!d3d11_objects(s, c, c.arg(3), c.arg(2), views, 128)) return uint32_t(E_INVALIDARG);
        d3d11_context(p)->CSSetShaderResources(c.arg(1), c.arg(2), views.data()); return 0;
    });
    // UAV slots: 8 on D3D11.0, 64 with D3D11.1; the host checks the exact range. A null initial-counts array keeps counters.
    s.method("ID3D11DeviceContext", 68, 5, [&s](Proxy& p, Cpu& c) -> uint32_t {
        std::vector<ID3D11UnorderedAccessView*> views;
        if (!d3d11_objects(s, c, c.arg(3), c.arg(2), views, 64)) return uint32_t(E_INVALIDARG);
        std::vector<UINT> counts;
        if (c.arg(4)) for (uint32_t i = 0; i < c.arg(2); ++i) counts.push_back(c.mem.r32(c.arg(4) + 4 * i));
        d3d11_context(p)->CSSetUnorderedAccessViews(c.arg(1), c.arg(2), views.data(), c.arg(4) ? counts.data() : nullptr); return 0;
    });
    s.method("ID3D11DeviceContext", 69, 4, [&s, &h](Proxy& p, Cpu& c) -> uint32_t {
        if (c.arg(2) || c.arg(3)) return d3d11_unbridged(h, p, "CSSetShader class instances");
        d3d11_context(p)->CSSetShader(d3d11_obj<ID3D11ComputeShader>(s, c.arg(1)), nullptr, 0); return 0;
    });
    s.method("ID3D11DeviceContext", 70, 4, [&s](Proxy& p, Cpu& c) -> uint32_t {
        std::vector<ID3D11SamplerState*> samplers;
        if (!d3d11_objects(s, c, c.arg(3), c.arg(2), samplers, 16)) return uint32_t(E_INVALIDARG);
        d3d11_context(p)->CSSetSamplers(c.arg(1), c.arg(2), samplers.data()); return 0;
    });
    s.method("ID3D11DeviceContext", 71, 4, [&s](Proxy& p, Cpu& c) -> uint32_t {
        std::vector<ID3D11Buffer*> buffers;
        if (!d3d11_objects(s, c, c.arg(3), c.arg(2), buffers, 14)) return uint32_t(E_INVALIDARG);
        d3d11_context(p)->CSSetConstantBuffers(c.arg(1), c.arg(2), buffers.data()); return 0;
    });
    s.method("ID3D11DeviceContext", 41, 4, [](Proxy& p, Cpu& c) -> uint32_t { d3d11_context(p)->Dispatch(c.arg(1), c.arg(2), c.arg(3)); return 0; });
    s.method("ID3D11DeviceContext", 42, 3, [&s](Proxy& p, Cpu& c) -> uint32_t {
        ID3D11Buffer* args = d3d11_obj<ID3D11Buffer>(s, c.arg(1));
        if (!args) return uint32_t(E_POINTER);
        d3d11_context(p)->DispatchIndirect(args, c.arg(2)); return 0;
    });
    s.method("ID3D11DeviceContext", 39, 3, [&s](Proxy& p, Cpu& c) -> uint32_t {
        ID3D11Buffer* args = d3d11_obj<ID3D11Buffer>(s, c.arg(1));
        if (!args) return uint32_t(E_POINTER);
        d3d11_context(p)->DrawIndexedInstancedIndirect(args, c.arg(2)); return 0;
    });
    s.method("ID3D11DeviceContext", 40, 3, [&s](Proxy& p, Cpu& c) -> uint32_t {
        ID3D11Buffer* args = d3d11_obj<ID3D11Buffer>(s, c.arg(1));
        if (!args) return uint32_t(E_POINTER);
        d3d11_context(p)->DrawInstancedIndirect(args, c.arg(2)); return 0;
    });
    // NumRTVs and NumUAVs of 0xFFFFFFFF mean "keep what is bound": their arrays (and the depth view) are ignored.
    s.method("ID3D11DeviceContext", 34, 8, [&s](Proxy& p, Cpu& c) -> uint32_t {
        constexpr uint32_t keep = 0xFFFFFFFFu;
        const bool keep_targets = c.arg(1) == keep, keep_views = c.arg(5) == keep;
        std::vector<ID3D11RenderTargetView*> targets; std::vector<ID3D11UnorderedAccessView*> views; std::vector<UINT> counts;
        if (!keep_targets && !d3d11_objects(s, c, c.arg(2), c.arg(1), targets, 8)) return uint32_t(E_INVALIDARG);
        if (!keep_views && !d3d11_objects(s, c, c.arg(6), c.arg(5), views, 64)) return uint32_t(E_INVALIDARG);
        if (!keep_views && c.arg(7)) for (uint32_t i = 0; i < c.arg(5); ++i) counts.push_back(c.mem.r32(c.arg(7) + 4 * i));
        d3d11_context(p)->OMSetRenderTargetsAndUnorderedAccessViews(c.arg(1), keep_targets ? nullptr : targets.data(),
            keep_targets ? nullptr : d3d11_obj<ID3D11DepthStencilView>(s, c.arg(3)), c.arg(4), c.arg(5),
            keep_views ? nullptr : views.data(), keep_views || !c.arg(7) ? nullptr : counts.data());
        return 0;
    });
    s.method("ID3D11DeviceContext", 112, 1, [](Proxy& p, Cpu&) -> uint32_t { return uint32_t(d3d11_context(p)->GetType()); });
    s.method("ID3D11DeviceContext", 113, 1, [](Proxy& p, Cpu&) -> uint32_t { return d3d11_context(p)->GetContextFlags(); });

    // ---- ID3D11DeviceContext: state readers. A returned object comes with a reference that its proxy takes (or
    // shares with the guest's existing one); an output the guest leaves null is not asked for, so nothing leaks.
    // Outputs that can hold several references are zeroed first, so a bad guest pointer faults before the host
    // hands any out, and an unbound slot reads back as null.
    s.method("ID3D11DeviceContext", 94, 2, [&s](Proxy& p, Cpu& c) -> uint32_t {
        if (!c.arg(1)) return uint32_t(E_POINTER);
        ID3D11RasterizerState* x = nullptr; d3d11_context(p)->RSGetState(&x);
        return d3d11_out(s, c, c.arg(1), "ID3D11RasterizerState", S_OK, x);
    });
    s.method("ID3D11DeviceContext", 78, 2, [&s](Proxy& p, Cpu& c) -> uint32_t {
        if (!c.arg(1)) return uint32_t(E_POINTER);
        ID3D11InputLayout* x = nullptr; d3d11_context(p)->IAGetInputLayout(&x);
        return d3d11_out(s, c, c.arg(1), "ID3D11InputLayout", S_OK, x);
    });
    s.method("ID3D11DeviceContext", 83, 2, [](Proxy& p, Cpu& c) -> uint32_t {
        if (!c.arg(1)) return uint32_t(E_POINTER);
        D3D11_PRIMITIVE_TOPOLOGY topology = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED; d3d11_context(p)->IAGetPrimitiveTopology(&topology);
        c.mem.w32(c.arg(1), uint32_t(topology)); return 0;
    });
    s.method("ID3D11DeviceContext", 80, 4, [&s, maps](Proxy& p, Cpu& c) -> uint32_t {
        for (uint32_t out : {c.arg(1), c.arg(2), c.arg(3)}) if (out) c.mem.w32(out, 0);
        ID3D11Buffer* buffer = nullptr; DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN; UINT offset = 0;
        d3d11_context(p)->IAGetIndexBuffer(c.arg(1) ? &buffer : nullptr, c.arg(2) ? &format : nullptr, c.arg(3) ? &offset : nullptr);
        if (c.arg(2)) c.mem.w32(c.arg(2), uint32_t(format));
        if (c.arg(3)) c.mem.w32(c.arg(3), offset);
        return d3d11_out_resource(maps, s, c, c.arg(1), "ID3D11Buffer", S_OK, buffer);
    });
    s.method("ID3D11DeviceContext", 89, 4, [&s](Proxy& p, Cpu& c) -> uint32_t {
        const uint32_t count = c.arg(1), targets_out = c.arg(2), depth_out = c.arg(3);
        if (count > 8) return uint32_t(E_INVALIDARG);
        if (targets_out) for (uint32_t i = 0; i < count; ++i) c.mem.w32(targets_out + 4 * i, 0);
        if (depth_out) c.mem.w32(depth_out, 0);
        std::vector<ID3D11RenderTargetView*> targets(targets_out ? count : 0);
        ID3D11DepthStencilView* depth = nullptr;
        d3d11_context(p)->OMGetRenderTargets(UINT(targets.size()), targets.empty() ? nullptr : targets.data(), depth_out ? &depth : nullptr);
        for (uint32_t i = 0; i < targets.size(); ++i) d3d11_out(s, c, targets_out + 4 * i, "ID3D11RenderTargetView", S_OK, targets[i]);
        return d3d11_out(s, c, depth_out, "ID3D11DepthStencilView", S_OK, depth);
    });
    s.method("ID3D11DeviceContext", 91, 4, [&s](Proxy& p, Cpu& c) -> uint32_t {
        const uint32_t state_out = c.arg(1), factor_out = c.arg(2), mask_out = c.arg(3);
        const float zero[4]{};
        if (state_out) c.mem.w32(state_out, 0);
        if (factor_out) c.mem.write_bytes(factor_out, zero, sizeof zero);
        if (mask_out) c.mem.w32(mask_out, 0);
        ID3D11BlendState* state = nullptr; float factor[4]{}; UINT mask = 0;
        d3d11_context(p)->OMGetBlendState(state_out ? &state : nullptr, factor_out ? factor : nullptr, mask_out ? &mask : nullptr);
        if (factor_out) c.mem.write_bytes(factor_out, factor, sizeof factor);
        if (mask_out) c.mem.w32(mask_out, mask);
        return d3d11_out(s, c, state_out, "ID3D11BlendState", S_OK, state);
    });
    s.method("ID3D11DeviceContext", 92, 3, [&s](Proxy& p, Cpu& c) -> uint32_t {
        const uint32_t state_out = c.arg(1), ref_out = c.arg(2);
        if (state_out) c.mem.w32(state_out, 0);
        if (ref_out) c.mem.w32(ref_out, 0);
        ID3D11DepthStencilState* state = nullptr; UINT ref = 0;
        d3d11_context(p)->OMGetDepthStencilState(state_out ? &state : nullptr, ref_out ? &ref : nullptr);
        if (ref_out) c.mem.w32(ref_out, ref);
        return d3d11_out(s, c, state_out, "ID3D11DepthStencilState", S_OK, state);
    });
    // RSGetViewports / RSGetScissorRects: *count is the capacity of the array in and the number bound out; with no
    // array it only asks for the number bound. The host fills at most the capacity, so the guest array is bounded by it.
    s.method("ID3D11DeviceContext", 95, 3, [](Proxy& p, Cpu& c) -> uint32_t {
        if (!c.arg(1)) return uint32_t(E_POINTER);
        UINT count = c.mem.r32(c.arg(1));
        if (c.arg(2) && count > 16) return uint32_t(E_INVALIDARG);
        std::vector<D3D11_VIEWPORT> viewports(c.arg(2) ? count : 0);
        d3d11_context(p)->RSGetViewports(&count, viewports.empty() ? nullptr : viewports.data());
        c.mem.w32(c.arg(1), count);
        if (!viewports.empty()) c.mem.write_bytes(c.arg(2), viewports.data(), uint32_t(viewports.size() * sizeof(D3D11_VIEWPORT)));
        return 0;
    });
    s.method("ID3D11DeviceContext", 96, 3, [](Proxy& p, Cpu& c) -> uint32_t {
        if (!c.arg(1)) return uint32_t(E_POINTER);
        UINT count = c.mem.r32(c.arg(1));
        if (c.arg(2) && count > 16) return uint32_t(E_INVALIDARG);
        std::vector<D3D11_RECT> rects(c.arg(2) ? count : 0);
        d3d11_context(p)->RSGetScissorRects(&count, rects.empty() ? nullptr : rects.data());
        c.mem.w32(c.arg(1), count);
        if (!rects.empty()) c.mem.write_bytes(c.arg(2), rects.data(), uint32_t(rects.size() * sizeof(D3D11_RECT)));
        return 0;
    });

    // ---- Phase 4: GS and CS state readers. Slot limits match the setters: 14 constant buffers, 128 shader
    // resources, 16 samplers, 64 UAVs; a start/count past them is E_INVALIDARG, a count with no array E_POINTER.
    s.method("ID3D11DeviceContext", 81, 4, [&s, maps](Proxy& p, Cpu& c) -> uint32_t {
        return d3d11_get_bound<ID3D11Buffer>(maps, s, c, c.arg(1), c.arg(2), c.arg(3), 14, "ID3D11Buffer",
            [&](UINT start, UINT n, ID3D11Buffer** out) { d3d11_context(p)->GSGetConstantBuffers(start, n, out); });
    });
    s.method("ID3D11DeviceContext", 87, 4, [&s](Proxy& p, Cpu& c) -> uint32_t {
        return d3d11_get_bound<ID3D11ShaderResourceView>(nullptr, s, c, c.arg(1), c.arg(2), c.arg(3), 128, "ID3D11ShaderResourceView",
            [&](UINT start, UINT n, ID3D11ShaderResourceView** out) { d3d11_context(p)->GSGetShaderResources(start, n, out); });
    });
    s.method("ID3D11DeviceContext", 88, 4, [&s](Proxy& p, Cpu& c) -> uint32_t {
        return d3d11_get_bound<ID3D11SamplerState>(nullptr, s, c, c.arg(1), c.arg(2), c.arg(3), 16, "ID3D11SamplerState",
            [&](UINT start, UINT n, ID3D11SamplerState** out) { d3d11_context(p)->GSGetSamplers(start, n, out); });
    });
    s.method("ID3D11DeviceContext", 82, 4, [&s, &h](Proxy& p, Cpu& c) -> uint32_t {
        return d3d11_get_shader<ID3D11GeometryShader>(s, h, p, c, "ID3D11GeometryShader", "GSGetShader class instances",
            [&](ID3D11GeometryShader** shader, UINT* n) { d3d11_context(p)->GSGetShader(shader, nullptr, n); });
    });
    s.method("ID3D11DeviceContext", 109, 4, [&s, maps](Proxy& p, Cpu& c) -> uint32_t {
        return d3d11_get_bound<ID3D11Buffer>(maps, s, c, c.arg(1), c.arg(2), c.arg(3), 14, "ID3D11Buffer",
            [&](UINT start, UINT n, ID3D11Buffer** out) { d3d11_context(p)->CSGetConstantBuffers(start, n, out); });
    });
    s.method("ID3D11DeviceContext", 105, 4, [&s](Proxy& p, Cpu& c) -> uint32_t {
        return d3d11_get_bound<ID3D11ShaderResourceView>(nullptr, s, c, c.arg(1), c.arg(2), c.arg(3), 128, "ID3D11ShaderResourceView",
            [&](UINT start, UINT n, ID3D11ShaderResourceView** out) { d3d11_context(p)->CSGetShaderResources(start, n, out); });
    });
    s.method("ID3D11DeviceContext", 106, 4, [&s](Proxy& p, Cpu& c) -> uint32_t {
        return d3d11_get_bound<ID3D11UnorderedAccessView>(nullptr, s, c, c.arg(1), c.arg(2), c.arg(3), 64, "ID3D11UnorderedAccessView",
            [&](UINT start, UINT n, ID3D11UnorderedAccessView** out) { d3d11_context(p)->CSGetUnorderedAccessViews(start, n, out); });
    });
    s.method("ID3D11DeviceContext", 108, 4, [&s](Proxy& p, Cpu& c) -> uint32_t {
        return d3d11_get_bound<ID3D11SamplerState>(nullptr, s, c, c.arg(1), c.arg(2), c.arg(3), 16, "ID3D11SamplerState",
            [&](UINT start, UINT n, ID3D11SamplerState** out) { d3d11_context(p)->CSGetSamplers(start, n, out); });
    });
    s.method("ID3D11DeviceContext", 107, 4, [&s, &h](Proxy& p, Cpu& c) -> uint32_t {
        return d3d11_get_shader<ID3D11ComputeShader>(s, h, p, c, "ID3D11ComputeShader", "CSGetShader class instances",
            [&](ID3D11ComputeShader** shader, UINT* n) { d3d11_context(p)->CSGetShader(shader, nullptr, n); });
    });

    // ---- Phase 4: UAV clears. Both read four 32-bit values from the guest; the view and the values are required.
    s.method("ID3D11DeviceContext", 51, 3, [&s](Proxy& p, Cpu& c) -> uint32_t {
        if (!c.arg(1) || !c.arg(2)) return uint32_t(E_POINTER);
        Proxy& vp = s.by_guest(c.arg(1));
        if (std::strcmp(vp.iface, "ID3D11UnorderedAccessView") != 0) return uint32_t(E_INVALIDARG);
        UINT values[4]; auto bytes = c.mem.read_bytes(c.arg(2), sizeof values); memcpy(values, bytes.data(), sizeof values);
        d3d11_context(p)->ClearUnorderedAccessViewUint(d3d11_as<ID3D11UnorderedAccessView>(vp.host), values); return 0;
    });
    s.method("ID3D11DeviceContext", 52, 3, [&s](Proxy& p, Cpu& c) -> uint32_t {
        if (!c.arg(1) || !c.arg(2)) return uint32_t(E_POINTER);
        Proxy& vp = s.by_guest(c.arg(1));
        if (std::strcmp(vp.iface, "ID3D11UnorderedAccessView") != 0) return uint32_t(E_INVALIDARG);
        float values[4]; auto bytes = c.mem.read_bytes(c.arg(2), sizeof values); memcpy(values, bytes.data(), sizeof values);
        d3d11_context(p)->ClearUnorderedAccessViewFloat(d3d11_as<ID3D11UnorderedAccessView>(vp.host), values); return 0;
    });

    // ---- Phase 4: deferred contexts and command lists. A deferred context is an ID3D11DeviceContext proxy like the
    // immediate one, so every context method (GetType and GetContextFlags included) runs against its host context.
    // A null output is passed to the host (validation only, like every other create). FinishCommandList probes the
    // guest output first: it consumes the recorded commands, so a bad pointer must fault before the host is asked.
    s.method("ID3D11Device", 27, 3, [&s, maps](Proxy& p, Cpu& c) -> uint32_t {
        ID3D11DeviceContext* x = nullptr;
        HRESULT hr = d3d11_device(p)->CreateDeferredContext(c.arg(1), c.arg(2) ? &x : nullptr);
        return d3d11_out_context(maps, s, c, c.arg(2), hr, x);
    });
    s.method("ID3D11DeviceContext", 114, 3, [&s, maps](Proxy& p, Cpu& c) -> uint32_t {
        if (c.arg(2)) c.mem.w32(c.arg(2), 0);
        ID3D11CommandList* x = nullptr;
        HRESULT hr = d3d11_context(p)->FinishCommandList(c.arg(1), c.arg(2) ? &x : nullptr);
        if (SUCCEEDED(hr)) maps->invalidate_context(p.host);
        return d3d11_out(s, c, c.arg(2), "ID3D11CommandList", hr, x);
    });
    s.method("ID3D11DeviceContext", 58, 3, [&s, maps](Proxy& p, Cpu& c) -> uint32_t {
        if (!c.arg(1)) return uint32_t(E_POINTER);
        Proxy& list = s.by_guest(c.arg(1));
        if (std::strcmp(list.iface, "ID3D11CommandList") != 0) return uint32_t(E_INVALIDARG);
        d3d11_context(p)->ExecuteCommandList(d3d11_as<ID3D11CommandList>(list.host), c.arg(2));
        maps->invalidate_all(); return 0;
    });
    // ID3D11CommandList: QueryInterface answers itself for IUnknown, ID3D11DeviceChild and ID3D11CommandList (taking a
    // guest reference); the host reference is dropped with the proxy, when the guest's count reaches zero.
    s.method("ID3D11CommandList", 0, 3, [](Proxy& p, Cpu& c) -> uint32_t {
        if (!c.arg(1) || !c.arg(2)) return uint32_t(E_POINTER);
        GUID iid = d3d9_read_struct<GUID>(c, c.arg(1));
        c.mem.w32(c.arg(2), 0);
        if (!IsEqualGUID(iid, __uuidof(IUnknown)) && !IsEqualGUID(iid, __uuidof(ID3D11DeviceChild)) && !IsEqualGUID(iid, __uuidof(ID3D11CommandList)))
            return uint32_t(E_NOINTERFACE);
        ++p.guest_refs; c.mem.w32(c.arg(2), p.guest); return 0;
    });
    s.method("ID3D11CommandList", 7, 1, [](Proxy& p, Cpu&) -> uint32_t { return d3d11_as<ID3D11CommandList>(p.host)->GetContextFlags(); });

    // ---- Phase 5: remaining VS/PS/IA/OM getters, stream-out, MinLOD, CopyStructureCount, tessellation (HS/DS)
    s.method("ID3D11DeviceContext", 72, 4, [&s, maps](Proxy& p, Cpu& c) -> uint32_t {
        return d3d11_get_bound<ID3D11Buffer>(maps, s, c, c.arg(1), c.arg(2), c.arg(3), 14, "ID3D11Buffer",
            [&](UINT start, UINT n, ID3D11Buffer** out) { d3d11_context(p)->VSGetConstantBuffers(start, n, out); });
    });
    s.method("ID3D11DeviceContext", 73, 4, [&s](Proxy& p, Cpu& c) -> uint32_t {
        return d3d11_get_bound<ID3D11ShaderResourceView>(nullptr, s, c, c.arg(1), c.arg(2), c.arg(3), 128, "ID3D11ShaderResourceView",
            [&](UINT start, UINT n, ID3D11ShaderResourceView** out) { d3d11_context(p)->PSGetShaderResources(start, n, out); });
    });
    s.method("ID3D11DeviceContext", 74, 4, [&s, &h](Proxy& p, Cpu& c) -> uint32_t {
        return d3d11_get_shader<ID3D11PixelShader>(s, h, p, c, "ID3D11PixelShader", "PSGetShader class instances",
            [&](ID3D11PixelShader** shader, UINT* n) { d3d11_context(p)->PSGetShader(shader, nullptr, n); });
    });
    s.method("ID3D11DeviceContext", 75, 4, [&s](Proxy& p, Cpu& c) -> uint32_t {
        return d3d11_get_bound<ID3D11SamplerState>(nullptr, s, c, c.arg(1), c.arg(2), c.arg(3), 16, "ID3D11SamplerState",
            [&](UINT start, UINT n, ID3D11SamplerState** out) { d3d11_context(p)->PSGetSamplers(start, n, out); });
    });
    s.method("ID3D11DeviceContext", 76, 4, [&s, &h](Proxy& p, Cpu& c) -> uint32_t {
        return d3d11_get_shader<ID3D11VertexShader>(s, h, p, c, "ID3D11VertexShader", "VSGetShader class instances",
            [&](ID3D11VertexShader** shader, UINT* n) { d3d11_context(p)->VSGetShader(shader, nullptr, n); });
    });
    s.method("ID3D11DeviceContext", 77, 4, [&s, maps](Proxy& p, Cpu& c) -> uint32_t {
        return d3d11_get_bound<ID3D11Buffer>(maps, s, c, c.arg(1), c.arg(2), c.arg(3), 14, "ID3D11Buffer",
            [&](UINT start, UINT n, ID3D11Buffer** out) { d3d11_context(p)->PSGetConstantBuffers(start, n, out); });
    });
    s.method("ID3D11DeviceContext", 84, 4, [&s](Proxy& p, Cpu& c) -> uint32_t {
        return d3d11_get_bound<ID3D11ShaderResourceView>(nullptr, s, c, c.arg(1), c.arg(2), c.arg(3), 128, "ID3D11ShaderResourceView",
            [&](UINT start, UINT n, ID3D11ShaderResourceView** out) { d3d11_context(p)->VSGetShaderResources(start, n, out); });
    });
    s.method("ID3D11DeviceContext", 85, 4, [&s](Proxy& p, Cpu& c) -> uint32_t {
        return d3d11_get_bound<ID3D11SamplerState>(nullptr, s, c, c.arg(1), c.arg(2), c.arg(3), 16, "ID3D11SamplerState",
            [&](UINT start, UINT n, ID3D11SamplerState** out) { d3d11_context(p)->VSGetSamplers(start, n, out); });
    });
    s.method("ID3D11DeviceContext", 79, 6, [&s, maps](Proxy& p, Cpu& c) -> uint32_t {
        const uint32_t start = c.arg(1), count = c.arg(2), buffers_out = c.arg(3), strides_out = c.arg(4), offsets_out = c.arg(5);
        if (start > 32 || count > 32 - start) return uint32_t(E_INVALIDARG);
        if (!count) return 0;
        for (uint32_t i = 0; i < count; ++i) {
            if (buffers_out) c.mem.w32(buffers_out + 4 * i, 0);
            if (strides_out) c.mem.w32(strides_out + 4 * i, 0);
            if (offsets_out) c.mem.w32(offsets_out + 4 * i, 0);
        }
        std::vector<ID3D11Buffer*> buffers(buffers_out ? count : 0, nullptr);
        std::vector<UINT> strides(strides_out ? count : 0, 0), offsets(offsets_out ? count : 0, 0);
        d3d11_context(p)->IAGetVertexBuffers(start, count, buffers.empty() ? nullptr : buffers.data(),
            strides.empty() ? nullptr : strides.data(), offsets.empty() ? nullptr : offsets.data());
        for (uint32_t i = 0; i < count; ++i) {
            if (strides_out) c.mem.w32(strides_out + 4 * i, strides[i]);
            if (offsets_out) c.mem.w32(offsets_out + 4 * i, offsets[i]);
            if (buffers_out) d3d11_out_resource(maps, s, c, buffers_out + 4 * i, "ID3D11Buffer", S_OK, buffers[i]);
        }
        return 0;
    });
    s.method("ID3D11DeviceContext", 90, 7, [&s](Proxy& p, Cpu& c) -> uint32_t {
        const uint32_t num_rtvs = c.arg(1), rtvs_out = c.arg(2), dsv_out = c.arg(3);
        const uint32_t uav_start = c.arg(4), num_uavs = c.arg(5), uavs_out = c.arg(6);
        if (num_rtvs > 8 || uav_start > 64 || num_uavs > 64 - uav_start) return uint32_t(E_INVALIDARG);
        if (rtvs_out) for (uint32_t i = 0; i < num_rtvs; ++i) c.mem.w32(rtvs_out + 4 * i, 0);
        if (dsv_out) c.mem.w32(dsv_out, 0);
        if (uavs_out) for (uint32_t i = 0; i < num_uavs; ++i) c.mem.w32(uavs_out + 4 * i, 0);
        std::vector<ID3D11RenderTargetView*> rtvs(rtvs_out ? num_rtvs : 0, nullptr);
        ID3D11DepthStencilView* dsv = nullptr;
        std::vector<ID3D11UnorderedAccessView*> uavs(uavs_out ? num_uavs : 0, nullptr);
        d3d11_context(p)->OMGetRenderTargetsAndUnorderedAccessViews(
            UINT(rtvs.size()), rtvs.empty() ? nullptr : rtvs.data(), dsv_out ? &dsv : nullptr,
            uav_start, UINT(uavs.size()), uavs.empty() ? nullptr : uavs.data());
        for (uint32_t i = 0; i < rtvs.size(); ++i) d3d11_out(s, c, rtvs_out + 4 * i, "ID3D11RenderTargetView", S_OK, rtvs[i]);
        d3d11_out(s, c, dsv_out, "ID3D11DepthStencilView", S_OK, dsv);
        for (uint32_t i = 0; i < uavs.size(); ++i) d3d11_out(s, c, uavs_out + 4 * i, "ID3D11UnorderedAccessView", S_OK, uavs[i]);
        return 0;
    });
    s.method("ID3D11DeviceContext", 37, 4, [&s](Proxy& p, Cpu& c) -> uint32_t {
        std::vector<ID3D11Buffer*> buffers;
        if (!d3d11_objects(s, c, c.arg(2), c.arg(1), buffers, 4)) return uint32_t(E_INVALIDARG);
        std::vector<UINT> offsets;
        if (c.arg(3)) for (uint32_t i = 0; i < c.arg(1); ++i) offsets.push_back(c.mem.r32(c.arg(3) + 4 * i));
        d3d11_context(p)->SOSetTargets(c.arg(1), buffers.empty() ? nullptr : buffers.data(), offsets.empty() ? nullptr : offsets.data());
        return 0;
    });
    s.method("ID3D11DeviceContext", 38, 1, [](Proxy& p, Cpu&) -> uint32_t { d3d11_context(p)->DrawAuto(); return 0; });
    s.method("ID3D11DeviceContext", 93, 3, [&s, maps](Proxy& p, Cpu& c) -> uint32_t {
        return d3d11_get_bound<ID3D11Buffer>(maps, s, c, 0, c.arg(1), c.arg(2), 4, "ID3D11Buffer",
            [&](UINT, UINT n, ID3D11Buffer** out) { d3d11_context(p)->SOGetTargets(n, out); });
    });
    s.method("ID3D11DeviceContext", 49, 4, [&s, maps](Proxy& p, Cpu& c) -> uint32_t {
        if (!c.arg(1) || !c.arg(3)) return uint32_t(E_POINTER);
        Proxy& dst = s.by_guest(c.arg(1));
        Proxy& src = s.by_guest(c.arg(3));
        if (std::strcmp(dst.iface, "ID3D11Buffer") != 0 || std::strcmp(src.iface, "ID3D11UnorderedAccessView") != 0)
            return uint32_t(E_INVALIDARG);
        d3d11_context(p)->CopyStructureCount(d3d11_as<ID3D11Buffer>(dst.host), c.arg(2), d3d11_as<ID3D11UnorderedAccessView>(src.host));
        maps->invalidate(dst.host);
        return 0;
    });
    s.method("ID3D11DeviceContext", 55, 3, [&s](Proxy& p, Cpu& c) -> uint32_t {
        ID3D11Resource* res = d3d11_obj<ID3D11Resource>(s, c.arg(1));
        if (!res) return uint32_t(E_POINTER);
        float lod = 0.0f; uint32_t bits = c.arg(2); memcpy(&lod, &bits, sizeof lod);
        d3d11_context(p)->SetResourceMinLOD(res, lod);
        return 0;
    });
    s.method("ID3D11DeviceContext", 56, 2, [&s](Proxy& p, Cpu& c) -> uint32_t {
        ID3D11Resource* res = d3d11_obj<ID3D11Resource>(s, c.arg(1));
        float lod = res ? d3d11_context(p)->GetResourceMinLOD(res) : 0.0f;
        c.fpu.push(Wide(lod));
        return 0;
    });
    s.method("ID3D11DeviceContext", 59, 4, [&s](Proxy& p, Cpu& c) -> uint32_t {
        std::vector<ID3D11ShaderResourceView*> views;
        if (!d3d11_objects(s, c, c.arg(3), c.arg(2), views, 128)) return uint32_t(E_INVALIDARG);
        d3d11_context(p)->HSSetShaderResources(c.arg(1), c.arg(2), views.data()); return 0;
    });
    s.method("ID3D11DeviceContext", 60, 4, [&s, &h](Proxy& p, Cpu& c) -> uint32_t {
        if (c.arg(2) || c.arg(3)) return d3d11_unbridged(h, p, "HSSetShader class instances");
        d3d11_context(p)->HSSetShader(d3d11_obj<ID3D11HullShader>(s, c.arg(1)), nullptr, 0); return 0;
    });
    s.method("ID3D11DeviceContext", 61, 4, [&s](Proxy& p, Cpu& c) -> uint32_t {
        std::vector<ID3D11SamplerState*> samplers;
        if (!d3d11_objects(s, c, c.arg(3), c.arg(2), samplers, 16)) return uint32_t(E_INVALIDARG);
        d3d11_context(p)->HSSetSamplers(c.arg(1), c.arg(2), samplers.data()); return 0;
    });
    s.method("ID3D11DeviceContext", 62, 4, [&s](Proxy& p, Cpu& c) -> uint32_t {
        std::vector<ID3D11Buffer*> buffers;
        if (!d3d11_objects(s, c, c.arg(3), c.arg(2), buffers, 14)) return uint32_t(E_INVALIDARG);
        d3d11_context(p)->HSSetConstantBuffers(c.arg(1), c.arg(2), buffers.data()); return 0;
    });
    s.method("ID3D11DeviceContext", 63, 4, [&s](Proxy& p, Cpu& c) -> uint32_t {
        std::vector<ID3D11ShaderResourceView*> views;
        if (!d3d11_objects(s, c, c.arg(3), c.arg(2), views, 128)) return uint32_t(E_INVALIDARG);
        d3d11_context(p)->DSSetShaderResources(c.arg(1), c.arg(2), views.data()); return 0;
    });
    s.method("ID3D11DeviceContext", 64, 4, [&s, &h](Proxy& p, Cpu& c) -> uint32_t {
        if (c.arg(2) || c.arg(3)) return d3d11_unbridged(h, p, "DSSetShader class instances");
        d3d11_context(p)->DSSetShader(d3d11_obj<ID3D11DomainShader>(s, c.arg(1)), nullptr, 0); return 0;
    });
    s.method("ID3D11DeviceContext", 65, 4, [&s](Proxy& p, Cpu& c) -> uint32_t {
        std::vector<ID3D11SamplerState*> samplers;
        if (!d3d11_objects(s, c, c.arg(3), c.arg(2), samplers, 16)) return uint32_t(E_INVALIDARG);
        d3d11_context(p)->DSSetSamplers(c.arg(1), c.arg(2), samplers.data()); return 0;
    });
    s.method("ID3D11DeviceContext", 66, 4, [&s](Proxy& p, Cpu& c) -> uint32_t {
        std::vector<ID3D11Buffer*> buffers;
        if (!d3d11_objects(s, c, c.arg(3), c.arg(2), buffers, 14)) return uint32_t(E_INVALIDARG);
        d3d11_context(p)->DSSetConstantBuffers(c.arg(1), c.arg(2), buffers.data()); return 0;
    });
    s.method("ID3D11DeviceContext", 97, 4, [&s](Proxy& p, Cpu& c) -> uint32_t {
        return d3d11_get_bound<ID3D11ShaderResourceView>(nullptr, s, c, c.arg(1), c.arg(2), c.arg(3), 128, "ID3D11ShaderResourceView",
            [&](UINT start, UINT n, ID3D11ShaderResourceView** out) { d3d11_context(p)->HSGetShaderResources(start, n, out); });
    });
    s.method("ID3D11DeviceContext", 98, 4, [&s, &h](Proxy& p, Cpu& c) -> uint32_t {
        return d3d11_get_shader<ID3D11HullShader>(s, h, p, c, "ID3D11HullShader", "HSGetShader class instances",
            [&](ID3D11HullShader** shader, UINT* n) { d3d11_context(p)->HSGetShader(shader, nullptr, n); });
    });
    s.method("ID3D11DeviceContext", 99, 4, [&s](Proxy& p, Cpu& c) -> uint32_t {
        return d3d11_get_bound<ID3D11SamplerState>(nullptr, s, c, c.arg(1), c.arg(2), c.arg(3), 16, "ID3D11SamplerState",
            [&](UINT start, UINT n, ID3D11SamplerState** out) { d3d11_context(p)->HSGetSamplers(start, n, out); });
    });
    s.method("ID3D11DeviceContext", 100, 4, [&s, maps](Proxy& p, Cpu& c) -> uint32_t {
        return d3d11_get_bound<ID3D11Buffer>(maps, s, c, c.arg(1), c.arg(2), c.arg(3), 14, "ID3D11Buffer",
            [&](UINT start, UINT n, ID3D11Buffer** out) { d3d11_context(p)->HSGetConstantBuffers(start, n, out); });
    });
    s.method("ID3D11DeviceContext", 101, 4, [&s](Proxy& p, Cpu& c) -> uint32_t {
        return d3d11_get_bound<ID3D11ShaderResourceView>(nullptr, s, c, c.arg(1), c.arg(2), c.arg(3), 128, "ID3D11ShaderResourceView",
            [&](UINT start, UINT n, ID3D11ShaderResourceView** out) { d3d11_context(p)->DSGetShaderResources(start, n, out); });
    });
    s.method("ID3D11DeviceContext", 102, 4, [&s, &h](Proxy& p, Cpu& c) -> uint32_t {
        return d3d11_get_shader<ID3D11DomainShader>(s, h, p, c, "ID3D11DomainShader", "DSGetShader class instances",
            [&](ID3D11DomainShader** shader, UINT* n) { d3d11_context(p)->DSGetShader(shader, nullptr, n); });
    });
    s.method("ID3D11DeviceContext", 103, 4, [&s](Proxy& p, Cpu& c) -> uint32_t {
        return d3d11_get_bound<ID3D11SamplerState>(nullptr, s, c, c.arg(1), c.arg(2), c.arg(3), 16, "ID3D11SamplerState",
            [&](UINT start, UINT n, ID3D11SamplerState** out) { d3d11_context(p)->DSGetSamplers(start, n, out); });
    });
    s.method("ID3D11DeviceContext", 104, 4, [&s, maps](Proxy& p, Cpu& c) -> uint32_t {
        return d3d11_get_bound<ID3D11Buffer>(maps, s, c, c.arg(1), c.arg(2), c.arg(3), 14, "ID3D11Buffer",
            [&](UINT start, UINT n, ID3D11Buffer** out) { d3d11_context(p)->DSGetConstantBuffers(start, n, out); });
    });

    // ---- Phase 6: DXGI. QueryInterface links the device proxies both ways (ID3D11Device <-> IDXGIDevice/1) and a factory,
    // adapter or device to its 1.1 interface when the host has it. The proxies are per interface, so two interfaces of one
    // host object are two guest pointers (the same trade the swap chain and device proxies already make).
    s.method("ID3D11Device", 0, 3, [&s](Proxy& p, Cpu& c) -> uint32_t {
        return dxgi_query_interface(s, p, c, {{__uuidof(IUnknown), nullptr}, {__uuidof(ID3D11Device), nullptr},
            {__uuidof(IDXGIDevice), "IDXGIDevice"}, {__uuidof(IDXGIDevice1), "IDXGIDevice1"}});
    });
    s.method("IDXGIFactory", 0, 3, [&s](Proxy& p, Cpu& c) -> uint32_t {
        return dxgi_query_interface(s, p, c, {{__uuidof(IUnknown), nullptr}, {__uuidof(IDXGIObject), nullptr}, {__uuidof(IDXGIFactory), nullptr},
            {__uuidof(IDXGIFactory1), "IDXGIFactory1"}});
    });
    s.method("IDXGIFactory1", 0, 3, [&s](Proxy& p, Cpu& c) -> uint32_t {
        return dxgi_query_interface(s, p, c, {{__uuidof(IUnknown), nullptr}, {__uuidof(IDXGIObject), nullptr}, {__uuidof(IDXGIFactory), nullptr},
            {__uuidof(IDXGIFactory1), nullptr}});
    });
    s.method("IDXGIAdapter", 0, 3, [&s](Proxy& p, Cpu& c) -> uint32_t {
        return dxgi_query_interface(s, p, c, {{__uuidof(IUnknown), nullptr}, {__uuidof(IDXGIObject), nullptr}, {__uuidof(IDXGIAdapter), nullptr},
            {__uuidof(IDXGIAdapter1), "IDXGIAdapter1"}});
    });
    s.method("IDXGIAdapter1", 0, 3, [&s](Proxy& p, Cpu& c) -> uint32_t {
        return dxgi_query_interface(s, p, c, {{__uuidof(IUnknown), nullptr}, {__uuidof(IDXGIObject), nullptr}, {__uuidof(IDXGIAdapter), nullptr},
            {__uuidof(IDXGIAdapter1), nullptr}});
    });
    s.method("IDXGIOutput", 0, 3, [&s](Proxy& p, Cpu& c) -> uint32_t {
        return dxgi_query_interface(s, p, c, {{__uuidof(IUnknown), nullptr}, {__uuidof(IDXGIObject), nullptr}, {__uuidof(IDXGIOutput), nullptr}});
    });
    s.method("IDXGIDevice", 0, 3, [&s](Proxy& p, Cpu& c) -> uint32_t {
        return dxgi_query_interface(s, p, c, {{__uuidof(IUnknown), nullptr}, {__uuidof(IDXGIObject), nullptr}, {__uuidof(IDXGIDevice), nullptr},
            {__uuidof(IDXGIDevice1), "IDXGIDevice1"}, {__uuidof(ID3D11Device), "ID3D11Device"}});
    });
    s.method("IDXGIDevice1", 0, 3, [&s](Proxy& p, Cpu& c) -> uint32_t {
        return dxgi_query_interface(s, p, c, {{__uuidof(IUnknown), nullptr}, {__uuidof(IDXGIObject), nullptr}, {__uuidof(IDXGIDevice), nullptr},
            {__uuidof(IDXGIDevice1), nullptr}, {__uuidof(ID3D11Device), "ID3D11Device"}});
    });

    // IDXGIObject: SetPrivateData (3), GetPrivateData (5), GetParent (6). SetPrivateDataInterface (4) takes a guest interface
    // the host cannot hold, so it stays a named gap.
    for (const char* iface : {"IDXGIFactory", "IDXGIFactory1", "IDXGIAdapter", "IDXGIAdapter1", "IDXGIOutput", "IDXGIDevice", "IDXGIDevice1"}) {
        s.method(iface, 3, 4, [](Proxy& p, Cpu& c) -> uint32_t { return d3d11_set_private_data<IDXGIObject>(p, c); });
        s.method(iface, 5, 4, [](Proxy& p, Cpu& c) -> uint32_t { return d3d11_get_private_data<IDXGIObject>(p, c); });
        s.method(iface, 6, 3, [&s](Proxy& p, Cpu& c) -> uint32_t { return dxgi_get_parent(s, p, c); });
    }

    // ---- IDXGIFactory (7-11) and IDXGIFactory1 (12-13). CreateSoftwareAdapter (11) needs a guest module: a named gap.
    for (const char* iface : {"IDXGIFactory", "IDXGIFactory1"}) {
        s.method(iface, 7, 3, [&s](Proxy& p, Cpu& c) -> uint32_t {
            if (!c.arg(2)) return uint32_t(E_POINTER);
            IDXGIAdapter* adapter = nullptr;
            HRESULT hr = d3d11_as<IDXGIFactory>(p.host)->EnumAdapters(c.arg(1), &adapter);
            return d3d11_out(s, c, c.arg(2), "IDXGIAdapter", hr, adapter);
        });
        // The window is a guest token: 0 is the null window, a token no guest window owns is refused.
        s.method(iface, 8, 3, [&h](Proxy& p, Cpu& c) -> uint32_t {
            const uintptr_t window = dxgi_native_window(h, c.arg(1));
            if (c.arg(1) && !window) return kDxgiErrorInvalidCall;
            return uint32_t(d3d11_as<IDXGIFactory>(p.host)->MakeWindowAssociation(reinterpret_cast<HWND>(window), c.arg(2)));
        });
        s.method(iface, 9, 2, [&h](Proxy& p, Cpu& c) -> uint32_t {
            if (!c.arg(1)) return uint32_t(E_POINTER);
            HWND window = nullptr;
            HRESULT hr = d3d11_as<IDXGIFactory>(p.host)->GetWindowAssociation(&window);
            c.mem.w32(c.arg(1), SUCCEEDED(hr) ? dxgi_guest_window(h, reinterpret_cast<uintptr_t>(window)) : 0);
            return uint32_t(hr);
        });
        // The device is an ID3D11Device or IDXGIDevice proxy. The output pointer is probed before the host creates anything,
        // so a bad one faults without leaving a swap chain behind; the guest's OutputWindow token is kept for GetDesc.
        s.method(iface, 10, 4, [&s, &h](Proxy& p, Cpu& c) -> uint32_t {
            if (c.arg(3)) c.mem.w32(c.arg(3), 0);
            if (!c.arg(1) || !c.arg(2) || !c.arg(3)) return uint32_t(E_INVALIDARG);
            IUnknown* device = nullptr;
            if (!dxgi_device_arg(s, c.arg(1), device)) return uint32_t(E_INVALIDARG);
            DXGI_SWAP_CHAIN_DESC desc = d3d11_read_swapchain_desc(h, c, c.arg(2));
            IDXGISwapChain* chain = nullptr;
            HRESULT hr = d3d11_as<IDXGIFactory>(p.host)->CreateSwapChain(device, &desc, &chain);
            const bool made = SUCCEEDED(hr) && chain;
            const uint32_t result = d3d11_out(s, c, c.arg(3), "IDXGISwapChain", hr, chain);
            if (made) if (uint32_t guest = c.mem.r32(c.arg(3))) s.by_guest(guest).d3d9_focus_window = c.mem.r32(c.arg(2) + 44);
            return result;
        });
    }
    s.method("IDXGIFactory1", 12, 3, [&s](Proxy& p, Cpu& c) -> uint32_t {
        if (!c.arg(2)) return uint32_t(E_POINTER);
        IDXGIAdapter1* adapter = nullptr;
        HRESULT hr = d3d11_as<IDXGIFactory1>(p.host)->EnumAdapters1(c.arg(1), &adapter);
        return d3d11_out(s, c, c.arg(2), "IDXGIAdapter1", hr, adapter);
    });
    s.method("IDXGIFactory1", 13, 1, [](Proxy& p, Cpu&) -> uint32_t { return uint32_t(d3d11_as<IDXGIFactory1>(p.host)->IsCurrent()); });

    // ---- IDXGIAdapter (7-9) and IDXGIAdapter1 (10): the descriptors are written field by field (PE32 layout)
    for (const char* iface : {"IDXGIAdapter", "IDXGIAdapter1"}) {
        s.method(iface, 7, 3, [&s](Proxy& p, Cpu& c) -> uint32_t {
            if (!c.arg(2)) return uint32_t(E_POINTER);
            IDXGIOutput* output = nullptr;
            HRESULT hr = d3d11_as<IDXGIAdapter>(p.host)->EnumOutputs(c.arg(1), &output);
            return d3d11_out(s, c, c.arg(2), "IDXGIOutput", hr, output);
        });
        s.method(iface, 8, 2, [](Proxy& p, Cpu& c) -> uint32_t {
            if (!c.arg(1)) return uint32_t(E_POINTER);
            DXGI_ADAPTER_DESC d{};
            HRESULT hr = d3d11_as<IDXGIAdapter>(p.host)->GetDesc(&d);
            if (SUCCEEDED(hr)) dxgi_write_adapter_desc(c, c.arg(1), d);
            return uint32_t(hr);
        });
        // The UMD version is optional here; when asked for it is the 8 bytes of a LARGE_INTEGER, written only on success.
        s.method(iface, 9, 3, [](Proxy& p, Cpu& c) -> uint32_t {
            if (!c.arg(1)) return uint32_t(E_POINTER);
            const GUID iid = d3d9_read_struct<GUID>(c, c.arg(1));
            LARGE_INTEGER version{};
            HRESULT hr = d3d11_as<IDXGIAdapter>(p.host)->CheckInterfaceSupport(iid, c.arg(2) ? &version : nullptr);
            if (SUCCEEDED(hr) && c.arg(2)) c.mem.write_bytes(c.arg(2), &version, 8);
            return uint32_t(hr);
        });
    }
    s.method("IDXGIAdapter1", 10, 2, [](Proxy& p, Cpu& c) -> uint32_t {
        if (!c.arg(1)) return uint32_t(E_POINTER);
        DXGI_ADAPTER_DESC1 d{};
        HRESULT hr = d3d11_as<IDXGIAdapter1>(p.host)->GetDesc1(&d);
        if (SUCCEEDED(hr)) dxgi_write_adapter_desc1(c, c.arg(1), d);
        return uint32_t(hr);
    });

    // ---- IDXGIOutput. The gamma, ownership, display-surface and frame-statistics slots (11-18) stay named gaps:
    // they take guest surfaces or 64-bit-aligned structs the bridge does not marshal.
    s.method("IDXGIOutput", 7, 2, [](Proxy& p, Cpu& c) -> uint32_t {
        if (!c.arg(1)) return uint32_t(E_POINTER);
        DXGI_OUTPUT_DESC d{};
        HRESULT hr = d3d11_as<IDXGIOutput>(p.host)->GetDesc(&d);
        if (SUCCEEDED(hr)) dxgi_write_output_desc(c, c.arg(1), d);
        return uint32_t(hr);
    });
    // GetDisplayModeList {this, format, flags, num*, modes*}: a null array only counts. Otherwise *num is the capacity going
    // in (bounded by the guest window, so a wild count cannot size a host allocation) and the modes returned coming out;
    // a list longer than the capacity fills it and answers DXGI_ERROR_MORE_DATA. DXGI_MODE_DESC has no pointers: 28 bytes.
    s.method("IDXGIOutput", 8, 5, [](Proxy& p, Cpu& c) -> uint32_t {
        const uint32_t count_ptr = c.arg(3), array = c.arg(4);
        if (!count_ptr) return uint32_t(E_POINTER);
        const uint32_t capacity = c.mem.r32(count_ptr);
        auto* output = d3d11_as<IDXGIOutput>(p.host);
        if (!array) {
            UINT count = capacity;
            HRESULT hr = output->GetDisplayModeList(DXGI_FORMAT(c.arg(1)), c.arg(2), &count, nullptr);
            if (SUCCEEDED(hr)) c.mem.w32(count_ptr, count);
            return uint32_t(hr);
        }
        const UINT asked = std::min<uint32_t>(capacity, D3D9_GUEST_SIZE / sizeof(DXGI_MODE_DESC));
        std::vector<DXGI_MODE_DESC> modes(std::max<UINT>(asked, 1));
        UINT count = asked;
        HRESULT hr = output->GetDisplayModeList(DXGI_FORMAT(c.arg(1)), c.arg(2), &count, modes.data());
        if (SUCCEEDED(hr) || uint32_t(hr) == kDxgiErrorMoreData) {
            const UINT written = uint32_t(hr) == kDxgiErrorMoreData ? asked : std::min(count, asked);
            if (written) c.mem.write_bytes(array, modes.data(), written * sizeof(DXGI_MODE_DESC));
            c.mem.w32(count_ptr, written);
        }
        return uint32_t(hr);
    });
    s.method("IDXGIOutput", 9, 4, [&s](Proxy& p, Cpu& c) -> uint32_t {
        if (!c.arg(1) || !c.arg(2)) return uint32_t(E_POINTER);
        IUnknown* device = nullptr;
        if (!dxgi_device_arg(s, c.arg(3), device)) return uint32_t(E_INVALIDARG);
        const DXGI_MODE_DESC wanted = d3d9_read_struct<DXGI_MODE_DESC>(c, c.arg(1));
        DXGI_MODE_DESC closest{};
        HRESULT hr = d3d11_as<IDXGIOutput>(p.host)->FindClosestMatchingMode(&wanted, &closest, device);
        if (SUCCEEDED(hr)) c.mem.write_bytes(c.arg(2), &closest, sizeof closest);
        return uint32_t(hr);
    });
    s.method("IDXGIOutput", 10, 1, [](Proxy& p, Cpu&) -> uint32_t { return uint32_t(d3d11_as<IDXGIOutput>(p.host)->WaitForVBlank()); });

    // ---- IDXGIDevice (7-11) and IDXGIDevice1 (12-13). CreateSurface (8) makes guest-visible surfaces: a named gap.
    for (const char* iface : {"IDXGIDevice", "IDXGIDevice1"}) {
        s.method(iface, 7, 2, [&s](Proxy& p, Cpu& c) -> uint32_t {
            if (!c.arg(1)) return uint32_t(E_POINTER);
            IDXGIAdapter* adapter = nullptr;
            HRESULT hr = d3d11_as<IDXGIDevice>(p.host)->GetAdapter(&adapter);
            return d3d11_out(s, c, c.arg(1), "IDXGIAdapter", hr, adapter);
        });
        // {this, resources**, status*, count}: every resource is the proxy of a buffer or texture. The count is bounded
        // before it sizes anything, and the statuses are written (one DWORD each) only when the host answers.
        s.method(iface, 9, 4, [&s](Proxy& p, Cpu& c) -> uint32_t {
            const uint32_t array = c.arg(1), status_out = c.arg(2), count = c.arg(3);
            if (count > 0x10000) return uint32_t(E_INVALIDARG);
            if (count && (!array || !status_out)) return uint32_t(E_POINTER);
            std::vector<IUnknown*> resources(count, nullptr);
            for (uint32_t i = 0; i < count; ++i) {
                const uint32_t guest = c.mem.r32(array + 4 * i);
                if (!guest) return uint32_t(E_INVALIDARG);
                Proxy& r = s.by_guest(guest);
                if (!dxgi_is_resource(r.iface)) return uint32_t(E_INVALIDARG);
                resources[i] = d3d11_as<IUnknown>(r.host);
            }
            std::vector<DXGI_RESIDENCY> status(std::max<uint32_t>(count, 1), DXGI_RESIDENCY(0));
            HRESULT hr = d3d11_as<IDXGIDevice>(p.host)->QueryResourceResidency(resources.data(), status.data(), count);
            if (SUCCEEDED(hr)) for (uint32_t i = 0; i < count; ++i) c.mem.w32(status_out + 4 * i, uint32_t(status[i]));
            return uint32_t(hr);
        });
        s.method(iface, 10, 2, [](Proxy& p, Cpu& c) -> uint32_t { return uint32_t(d3d11_as<IDXGIDevice>(p.host)->SetGPUThreadPriority(INT(c.arg(1)))); });
        s.method(iface, 11, 2, [](Proxy& p, Cpu& c) -> uint32_t {
            if (!c.arg(1)) return uint32_t(E_POINTER);
            INT priority = 0;
            HRESULT hr = d3d11_as<IDXGIDevice>(p.host)->GetGPUThreadPriority(&priority);
            if (SUCCEEDED(hr)) c.mem.w32(c.arg(1), uint32_t(priority));
            return uint32_t(hr);
        });
    }
    s.method("IDXGIDevice1", 12, 2, [](Proxy& p, Cpu& c) -> uint32_t { return uint32_t(d3d11_as<IDXGIDevice1>(p.host)->SetMaximumFrameLatency(c.arg(1))); });
    s.method("IDXGIDevice1", 13, 2, [](Proxy& p, Cpu& c) -> uint32_t {
        if (!c.arg(1)) return uint32_t(E_POINTER);
        UINT latency = 0;
        HRESULT hr = d3d11_as<IDXGIDevice1>(p.host)->GetMaximumFrameLatency(&latency);
        if (SUCCEEDED(hr)) c.mem.w32(c.arg(1), latency);
        return uint32_t(hr);
    });
}
inline void register_d3d11(Registry& r, Host& h) {
    register_d3d11_com(h.com, h);
    r.add("dxgi.dll", "CreateDXGIFactory", Conv::Stdcall, 2, [&h](Cpu& c) -> uint32_t { return dxgi_create_factory_export(h, h.com, c, false); });
    r.add("dxgi.dll", "CreateDXGIFactory1", Conv::Stdcall, 2, [&h](Cpu& c) -> uint32_t { return dxgi_create_factory_export(h, h.com, c, true); });
    r.add("d3d11.dll", "D3D11CreateDevice", Conv::Stdcall, 10, [&h](Cpu& c) -> uint32_t { return d3d11_create_device(h, h.com, c, false); });
    r.add("d3d11.dll", "D3D11CreateDeviceAndSwapChain", Conv::Stdcall, 12, [&h](Cpu& c) -> uint32_t { return d3d11_create_device(h, h.com, c, true); });
}
} // namespace x86
#else
namespace x86 { inline void register_d3d11(Registry&, Host&) {} }
#endif
