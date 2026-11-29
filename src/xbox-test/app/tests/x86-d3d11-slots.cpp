// SPDX-License-Identifier: GPL-3.0-or-later
// Build-time proof that the vtable slots and argument counts the x86 D3D11
// bridge names (host/x86/x86_d3d11.h) match the Windows SDK's own vtables.
// Slot: offsetof on the SDK's C-style vtbl structs. Argument count: the
// function-pointer type of each vtbl member, with every parameter counted in
// 32-bit stack slots (pointers and 4-byte scalars are one slot, an 8-byte value
// is two), plus `this`. The C-style vtbl structs exist only under CINTERFACE,
// so this TU never mixes with the C++ interface path.
#define CINTERFACE
#include <d3d11.h>
#include <dxgi.h>
#include <stddef.h>
#include <type_traits>
#include <utility>

#define SLOT(vtbl,method) (offsetof(vtbl,method)/sizeof(void*))

// 32-bit stack slots for one parameter. Pointers and references (REFIID, a
// const GUID&) are one slot; a scalar wider than 4 bytes (UINT64) is two. The
// bridged methods pass no by-value struct. This counts with the PE32 guest's
// widths, so it is evaluated on i686 only: on x64 SIZE_T is 8 bytes.
template<class T> struct slots32 { static constexpr unsigned value = (std::is_pointer<T>::value || std::is_reference<T>::value || sizeof(T) <= 4) ? 1u : 2u; };
template<class F> struct fn_slots;
template<class R, class... A> struct fn_slots<R(*)(A...)> { static constexpr unsigned value = (0u + ... + slots32<A>::value); };
#if defined(__i386__)
// On i686 STDMETHODCALLTYPE is __stdcall, which is part of the function type.
template<class R, class... A> struct fn_slots<R(__stdcall*)(A...)> { static constexpr unsigned value = (0u + ... + slots32<A>::value); };
#endif
#define ARGC(vtbl,method) (fn_slots<decltype(std::declval<vtbl&>().method)>::value)
#if defined(__i386__)
#define ARGC_CHECK(vtbl,method,n,msg) static_assert(ARGC(vtbl,method)==n,msg)
#else
#define ARGC_CHECK(vtbl,method,n,msg)
#endif

// ---- IDXGISwapChain
static_assert(SLOT(IDXGISwapChainVtbl,Present)==8,"IDXGISwapChain::Present");
ARGC_CHECK(IDXGISwapChainVtbl,Present,3,"IDXGISwapChain::Present argc");
static_assert(SLOT(IDXGISwapChainVtbl,GetBuffer)==9,"IDXGISwapChain::GetBuffer");
ARGC_CHECK(IDXGISwapChainVtbl,GetBuffer,4,"IDXGISwapChain::GetBuffer argc");
static_assert(SLOT(IDXGISwapChainVtbl,GetDesc)==12,"IDXGISwapChain::GetDesc");
ARGC_CHECK(IDXGISwapChainVtbl,GetDesc,2,"IDXGISwapChain::GetDesc argc");
static_assert(SLOT(IDXGISwapChainVtbl,ResizeBuffers)==13,"IDXGISwapChain::ResizeBuffers");
ARGC_CHECK(IDXGISwapChainVtbl,ResizeBuffers,6,"IDXGISwapChain::ResizeBuffers argc");

// ---- ID3D11Device (the creation set and the feature queries)
static_assert(SLOT(ID3D11DeviceVtbl,CreateBuffer)==3,"CreateBuffer");
ARGC_CHECK(ID3D11DeviceVtbl,CreateBuffer,4,"CreateBuffer argc");
static_assert(SLOT(ID3D11DeviceVtbl,CreateTexture2D)==5,"CreateTexture2D");
ARGC_CHECK(ID3D11DeviceVtbl,CreateTexture2D,4,"CreateTexture2D argc");
static_assert(SLOT(ID3D11DeviceVtbl,CreateShaderResourceView)==7,"CreateShaderResourceView");
ARGC_CHECK(ID3D11DeviceVtbl,CreateShaderResourceView,4,"CreateShaderResourceView argc");
static_assert(SLOT(ID3D11DeviceVtbl,CreateRenderTargetView)==9,"CreateRenderTargetView");
ARGC_CHECK(ID3D11DeviceVtbl,CreateRenderTargetView,4,"CreateRenderTargetView argc");
static_assert(SLOT(ID3D11DeviceVtbl,CreateInputLayout)==11,"CreateInputLayout");
ARGC_CHECK(ID3D11DeviceVtbl,CreateInputLayout,6,"CreateInputLayout argc");
static_assert(SLOT(ID3D11DeviceVtbl,CreateVertexShader)==12,"CreateVertexShader");
ARGC_CHECK(ID3D11DeviceVtbl,CreateVertexShader,5,"CreateVertexShader argc");
static_assert(SLOT(ID3D11DeviceVtbl,CreatePixelShader)==15,"CreatePixelShader");
ARGC_CHECK(ID3D11DeviceVtbl,CreatePixelShader,5,"CreatePixelShader argc");
static_assert(SLOT(ID3D11DeviceVtbl,CreateBlendState)==20,"CreateBlendState");
ARGC_CHECK(ID3D11DeviceVtbl,CreateBlendState,3,"CreateBlendState argc");
static_assert(SLOT(ID3D11DeviceVtbl,CreateDepthStencilState)==21,"CreateDepthStencilState");
ARGC_CHECK(ID3D11DeviceVtbl,CreateDepthStencilState,3,"CreateDepthStencilState argc");
static_assert(SLOT(ID3D11DeviceVtbl,CreateRasterizerState)==22,"CreateRasterizerState");
ARGC_CHECK(ID3D11DeviceVtbl,CreateRasterizerState,3,"CreateRasterizerState argc");
static_assert(SLOT(ID3D11DeviceVtbl,CreateSamplerState)==23,"CreateSamplerState");
ARGC_CHECK(ID3D11DeviceVtbl,CreateSamplerState,3,"CreateSamplerState argc");
static_assert(SLOT(ID3D11DeviceVtbl,CheckFormatSupport)==29,"CheckFormatSupport");
ARGC_CHECK(ID3D11DeviceVtbl,CheckFormatSupport,3,"CheckFormatSupport argc");
static_assert(SLOT(ID3D11DeviceVtbl,GetFeatureLevel)==37,"GetFeatureLevel");
ARGC_CHECK(ID3D11DeviceVtbl,GetFeatureLevel,1,"GetFeatureLevel argc");
static_assert(SLOT(ID3D11DeviceVtbl,GetImmediateContext)==40,"GetImmediateContext");
ARGC_CHECK(ID3D11DeviceVtbl,GetImmediateContext,2,"GetImmediateContext argc");

// ---- ID3D11DeviceContext (the draw path)
static_assert(SLOT(ID3D11DeviceContextVtbl,VSSetConstantBuffers)==7,"VSSetConstantBuffers");
ARGC_CHECK(ID3D11DeviceContextVtbl,VSSetConstantBuffers,4,"VSSetConstantBuffers argc");
static_assert(SLOT(ID3D11DeviceContextVtbl,PSSetShaderResources)==8,"PSSetShaderResources");
ARGC_CHECK(ID3D11DeviceContextVtbl,PSSetShaderResources,4,"PSSetShaderResources argc");
static_assert(SLOT(ID3D11DeviceContextVtbl,PSSetShader)==9,"PSSetShader");
ARGC_CHECK(ID3D11DeviceContextVtbl,PSSetShader,4,"PSSetShader argc");
static_assert(SLOT(ID3D11DeviceContextVtbl,PSSetSamplers)==10,"PSSetSamplers");
ARGC_CHECK(ID3D11DeviceContextVtbl,PSSetSamplers,4,"PSSetSamplers argc");
static_assert(SLOT(ID3D11DeviceContextVtbl,VSSetShader)==11,"VSSetShader");
ARGC_CHECK(ID3D11DeviceContextVtbl,VSSetShader,4,"VSSetShader argc");
static_assert(SLOT(ID3D11DeviceContextVtbl,DrawIndexed)==12,"DrawIndexed");
ARGC_CHECK(ID3D11DeviceContextVtbl,DrawIndexed,4,"DrawIndexed argc");
static_assert(SLOT(ID3D11DeviceContextVtbl,Draw)==13,"Draw");
ARGC_CHECK(ID3D11DeviceContextVtbl,Draw,3,"Draw argc");
static_assert(SLOT(ID3D11DeviceContextVtbl,Map)==14,"Map");
ARGC_CHECK(ID3D11DeviceContextVtbl,Map,6,"Map argc");
static_assert(SLOT(ID3D11DeviceContextVtbl,Unmap)==15,"Unmap");
ARGC_CHECK(ID3D11DeviceContextVtbl,Unmap,3,"Unmap argc");
static_assert(SLOT(ID3D11DeviceContextVtbl,PSSetConstantBuffers)==16,"PSSetConstantBuffers");
ARGC_CHECK(ID3D11DeviceContextVtbl,PSSetConstantBuffers,4,"PSSetConstantBuffers argc");
static_assert(SLOT(ID3D11DeviceContextVtbl,IASetInputLayout)==17,"IASetInputLayout");
ARGC_CHECK(ID3D11DeviceContextVtbl,IASetInputLayout,2,"IASetInputLayout argc");
static_assert(SLOT(ID3D11DeviceContextVtbl,IASetVertexBuffers)==18,"IASetVertexBuffers");
ARGC_CHECK(ID3D11DeviceContextVtbl,IASetVertexBuffers,6,"IASetVertexBuffers argc");
static_assert(SLOT(ID3D11DeviceContextVtbl,IASetIndexBuffer)==19,"IASetIndexBuffer");
ARGC_CHECK(ID3D11DeviceContextVtbl,IASetIndexBuffer,4,"IASetIndexBuffer argc");
static_assert(SLOT(ID3D11DeviceContextVtbl,IASetPrimitiveTopology)==24,"IASetPrimitiveTopology");
ARGC_CHECK(ID3D11DeviceContextVtbl,IASetPrimitiveTopology,2,"IASetPrimitiveTopology argc");
static_assert(SLOT(ID3D11DeviceContextVtbl,OMSetRenderTargets)==33,"OMSetRenderTargets");
ARGC_CHECK(ID3D11DeviceContextVtbl,OMSetRenderTargets,4,"OMSetRenderTargets argc");
static_assert(SLOT(ID3D11DeviceContextVtbl,OMSetBlendState)==35,"OMSetBlendState");
ARGC_CHECK(ID3D11DeviceContextVtbl,OMSetBlendState,4,"OMSetBlendState argc");
static_assert(SLOT(ID3D11DeviceContextVtbl,OMSetDepthStencilState)==36,"OMSetDepthStencilState");
ARGC_CHECK(ID3D11DeviceContextVtbl,OMSetDepthStencilState,3,"OMSetDepthStencilState argc");
static_assert(SLOT(ID3D11DeviceContextVtbl,RSSetState)==43,"RSSetState");
ARGC_CHECK(ID3D11DeviceContextVtbl,RSSetState,2,"RSSetState argc");
static_assert(SLOT(ID3D11DeviceContextVtbl,RSSetViewports)==44,"RSSetViewports");
ARGC_CHECK(ID3D11DeviceContextVtbl,RSSetViewports,3,"RSSetViewports argc");
static_assert(SLOT(ID3D11DeviceContextVtbl,RSSetScissorRects)==45,"RSSetScissorRects");
ARGC_CHECK(ID3D11DeviceContextVtbl,RSSetScissorRects,3,"RSSetScissorRects argc");
static_assert(SLOT(ID3D11DeviceContextVtbl,UpdateSubresource)==48,"UpdateSubresource");
ARGC_CHECK(ID3D11DeviceContextVtbl,UpdateSubresource,7,"UpdateSubresource argc");
static_assert(SLOT(ID3D11DeviceContextVtbl,ClearRenderTargetView)==50,"ClearRenderTargetView");
ARGC_CHECK(ID3D11DeviceContextVtbl,ClearRenderTargetView,3,"ClearRenderTargetView argc");
static_assert(SLOT(ID3D11DeviceContextVtbl,ClearState)==110,"ClearState");
ARGC_CHECK(ID3D11DeviceContextVtbl,ClearState,1,"ClearState argc");
static_assert(SLOT(ID3D11DeviceContextVtbl,FinishCommandList)==114,"FinishCommandList");
ARGC_CHECK(ID3D11DeviceContextVtbl,FinishCommandList,3,"FinishCommandList argc");

// ---- Phase 2: one line proves a slot (offsetof) and its argument count (i686 only).
#define PROVE(vtbl,method,slot,argc) static_assert(SLOT(vtbl,method)==slot,#vtbl "::" #method); ARGC_CHECK(vtbl,method,argc,#vtbl "::" #method " argc")
PROVE(IDXGISwapChainVtbl,SetFullscreenState,10,3);
PROVE(IDXGISwapChainVtbl,GetFullscreenState,11,3);
PROVE(IDXGISwapChainVtbl,ResizeTarget,14,2);
PROVE(ID3D11DeviceVtbl,CreateDepthStencilView,10,4);
PROVE(ID3D11DeviceVtbl,CreateQuery,24,3);
PROVE(ID3D11DeviceVtbl,CheckMultisampleQualityLevels,30,4);
PROVE(ID3D11DeviceVtbl,GetCreationFlags,38,1);
PROVE(ID3D11DeviceVtbl,GetDeviceRemovedReason,39,1);
PROVE(ID3D11DeviceContextVtbl,DrawIndexedInstanced,20,6);
PROVE(ID3D11DeviceContextVtbl,DrawInstanced,21,5);
PROVE(ID3D11DeviceContextVtbl,VSSetShaderResources,25,4);
PROVE(ID3D11DeviceContextVtbl,VSSetSamplers,26,4);
PROVE(ID3D11DeviceContextVtbl,Begin,27,2);
PROVE(ID3D11DeviceContextVtbl,End,28,2);
PROVE(ID3D11DeviceContextVtbl,GetData,29,5);
PROVE(ID3D11DeviceContextVtbl,CopySubresourceRegion,46,9);
PROVE(ID3D11DeviceContextVtbl,CopyResource,47,3);
PROVE(ID3D11DeviceContextVtbl,ClearDepthStencilView,53,5);
PROVE(ID3D11DeviceContextVtbl,GenerateMips,54,2);
PROVE(ID3D11DeviceContextVtbl,ResolveSubresource,57,6);
PROVE(ID3D11DeviceContextVtbl,Flush,111,1);
// ID3D11Buffer and ID3D11Texture2D share the ID3D11Resource layout.
PROVE(ID3D11BufferVtbl,GetType,7,2);
PROVE(ID3D11BufferVtbl,GetDesc,10,2);
PROVE(ID3D11Texture2DVtbl,GetType,7,2);
PROVE(ID3D11Texture2DVtbl,GetDesc,10,2);
// ID3D11Query is a DeviceChild (0-6) + Asynchronous::GetDataSize + Query::GetDesc: nine slots.
PROVE(ID3D11QueryVtbl,GetDataSize,7,1);
PROVE(ID3D11QueryVtbl,GetDesc,8,2);
static_assert(sizeof(ID3D11QueryVtbl)==9*sizeof(void*),"ID3D11Query has nine slots");
// ID3D11DepthStencilView is a View: GetResource 7, GetDesc 8.
PROVE(ID3D11DepthStencilViewVtbl,GetResource,7,2);
PROVE(ID3D11DepthStencilViewVtbl,GetDesc,8,2);
static_assert(sizeof(ID3D11DepthStencilViewVtbl)==9*sizeof(void*),"ID3D11DepthStencilView has nine slots");

// ---- Phase 3: 1D/3D textures, UAVs, geometry/compute shaders, stage binds, dispatch, feature queries, Get* readers.
PROVE(ID3D11DeviceVtbl,CreateTexture1D,4,4);
PROVE(ID3D11DeviceVtbl,CreateTexture3D,6,4);
PROVE(ID3D11DeviceVtbl,CreateUnorderedAccessView,8,4);
PROVE(ID3D11DeviceVtbl,CreateGeometryShader,13,5);
PROVE(ID3D11DeviceVtbl,CreateComputeShader,18,5);
PROVE(ID3D11DeviceVtbl,CheckFeatureSupport,33,4);
PROVE(ID3D11DeviceContextVtbl,GetDevice,3,2);
PROVE(ID3D11DeviceContextVtbl,GSSetConstantBuffers,22,4);
PROVE(ID3D11DeviceContextVtbl,GSSetShader,23,4);
PROVE(ID3D11DeviceContextVtbl,GSSetShaderResources,31,4);
PROVE(ID3D11DeviceContextVtbl,GSSetSamplers,32,4);
PROVE(ID3D11DeviceContextVtbl,OMSetRenderTargetsAndUnorderedAccessViews,34,8);
PROVE(ID3D11DeviceContextVtbl,DrawIndexedInstancedIndirect,39,3);
PROVE(ID3D11DeviceContextVtbl,DrawInstancedIndirect,40,3);
PROVE(ID3D11DeviceContextVtbl,Dispatch,41,4);
PROVE(ID3D11DeviceContextVtbl,DispatchIndirect,42,3);
PROVE(ID3D11DeviceContextVtbl,CSSetShaderResources,67,4);
PROVE(ID3D11DeviceContextVtbl,CSSetUnorderedAccessViews,68,5);
PROVE(ID3D11DeviceContextVtbl,CSSetShader,69,4);
PROVE(ID3D11DeviceContextVtbl,CSSetSamplers,70,4);
PROVE(ID3D11DeviceContextVtbl,CSSetConstantBuffers,71,4);
PROVE(ID3D11DeviceContextVtbl,IAGetInputLayout,78,2);
PROVE(ID3D11DeviceContextVtbl,IAGetIndexBuffer,80,4);
PROVE(ID3D11DeviceContextVtbl,IAGetPrimitiveTopology,83,2);
PROVE(ID3D11DeviceContextVtbl,OMGetRenderTargets,89,4);
PROVE(ID3D11DeviceContextVtbl,OMGetBlendState,91,4);
PROVE(ID3D11DeviceContextVtbl,OMGetDepthStencilState,92,3);
PROVE(ID3D11DeviceContextVtbl,RSGetState,94,2);
PROVE(ID3D11DeviceContextVtbl,RSGetViewports,95,3);
PROVE(ID3D11DeviceContextVtbl,RSGetScissorRects,96,3);
PROVE(ID3D11DeviceContextVtbl,GetType,112,1);
PROVE(ID3D11DeviceContextVtbl,GetContextFlags,113,1);
// ID3D11DeviceChild::GetDevice is slot 3 of every child.
PROVE(ID3D11BufferVtbl,GetDevice,3,2);
PROVE(ID3D11Texture1DVtbl,GetDevice,3,2);
PROVE(ID3D11Texture2DVtbl,GetDevice,3,2);
PROVE(ID3D11Texture3DVtbl,GetDevice,3,2);
PROVE(ID3D11RenderTargetViewVtbl,GetDevice,3,2);
PROVE(ID3D11ShaderResourceViewVtbl,GetDevice,3,2);
PROVE(ID3D11DepthStencilViewVtbl,GetDevice,3,2);
PROVE(ID3D11UnorderedAccessViewVtbl,GetDevice,3,2);
PROVE(ID3D11QueryVtbl,GetDevice,3,2);
PROVE(ID3D11VertexShaderVtbl,GetDevice,3,2);
PROVE(ID3D11PixelShaderVtbl,GetDevice,3,2);
PROVE(ID3D11GeometryShaderVtbl,GetDevice,3,2);
PROVE(ID3D11ComputeShaderVtbl,GetDevice,3,2);
PROVE(ID3D11InputLayoutVtbl,GetDevice,3,2);
PROVE(ID3D11BlendStateVtbl,GetDevice,3,2);
PROVE(ID3D11RasterizerStateVtbl,GetDevice,3,2);
PROVE(ID3D11DepthStencilStateVtbl,GetDevice,3,2);
PROVE(ID3D11SamplerStateVtbl,GetDevice,3,2);
PROVE(IDXGISwapChainVtbl,GetDevice,7,3);
// Views: GetResource 7, GetDesc 8 (nine slots). States: GetDesc 7 (eight slots). Shaders and the layout are a bare DeviceChild.
PROVE(ID3D11RenderTargetViewVtbl,GetResource,7,2);
PROVE(ID3D11RenderTargetViewVtbl,GetDesc,8,2);
PROVE(ID3D11ShaderResourceViewVtbl,GetResource,7,2);
PROVE(ID3D11ShaderResourceViewVtbl,GetDesc,8,2);
PROVE(ID3D11UnorderedAccessViewVtbl,GetResource,7,2);
PROVE(ID3D11UnorderedAccessViewVtbl,GetDesc,8,2);
PROVE(ID3D11BlendStateVtbl,GetDesc,7,2);
PROVE(ID3D11RasterizerStateVtbl,GetDesc,7,2);
PROVE(ID3D11DepthStencilStateVtbl,GetDesc,7,2);
PROVE(ID3D11SamplerStateVtbl,GetDesc,7,2);
static_assert(sizeof(ID3D11RenderTargetViewVtbl)==9*sizeof(void*),"ID3D11RenderTargetView has nine slots");
static_assert(sizeof(ID3D11ShaderResourceViewVtbl)==9*sizeof(void*),"ID3D11ShaderResourceView has nine slots");
static_assert(sizeof(ID3D11UnorderedAccessViewVtbl)==9*sizeof(void*),"ID3D11UnorderedAccessView has nine slots");
static_assert(sizeof(ID3D11BlendStateVtbl)==8*sizeof(void*) && sizeof(ID3D11RasterizerStateVtbl)==8*sizeof(void*)
    && sizeof(ID3D11DepthStencilStateVtbl)==8*sizeof(void*) && sizeof(ID3D11SamplerStateVtbl)==8*sizeof(void*),"the four states have eight slots");
static_assert(sizeof(ID3D11GeometryShaderVtbl)==7*sizeof(void*) && sizeof(ID3D11ComputeShaderVtbl)==7*sizeof(void*)
    && sizeof(ID3D11VertexShaderVtbl)==7*sizeof(void*) && sizeof(ID3D11PixelShaderVtbl)==7*sizeof(void*)
    && sizeof(ID3D11InputLayoutVtbl)==7*sizeof(void*),"shaders and the input layout are bare device children");
// ID3D11Texture1D and ID3D11Texture3D share the ID3D11Resource layout: GetType 7, GetDesc 10, eleven slots.
PROVE(ID3D11Texture1DVtbl,GetType,7,2);
PROVE(ID3D11Texture1DVtbl,GetDesc,10,2);
PROVE(ID3D11Texture3DVtbl,GetType,7,2);
PROVE(ID3D11Texture3DVtbl,GetDesc,10,2);
static_assert(sizeof(ID3D11Texture1DVtbl)==11*sizeof(void*) && sizeof(ID3D11Texture3DVtbl)==11*sizeof(void*),"the textures have eleven slots");

// ---- Phase 4: deferred contexts, command lists, UAV clears, the remaining GS/CS Get* readers.
PROVE(ID3D11DeviceVtbl,CreateDeferredContext,27,3);
PROVE(ID3D11DeviceContextVtbl,ClearUnorderedAccessViewUint,51,3);
PROVE(ID3D11DeviceContextVtbl,ClearUnorderedAccessViewFloat,52,3);
PROVE(ID3D11DeviceContextVtbl,ExecuteCommandList,58,3);
PROVE(ID3D11DeviceContextVtbl,GSGetConstantBuffers,81,4);
PROVE(ID3D11DeviceContextVtbl,GSGetShader,82,4);
PROVE(ID3D11DeviceContextVtbl,GSGetShaderResources,87,4);
PROVE(ID3D11DeviceContextVtbl,GSGetSamplers,88,4);
PROVE(ID3D11DeviceContextVtbl,CSGetShaderResources,105,4);
PROVE(ID3D11DeviceContextVtbl,CSGetUnorderedAccessViews,106,4);
PROVE(ID3D11DeviceContextVtbl,CSGetShader,107,4);
PROVE(ID3D11DeviceContextVtbl,CSGetSamplers,108,4);
PROVE(ID3D11DeviceContextVtbl,CSGetConstantBuffers,109,4);
PROVE(ID3D11DeviceContextVtbl,FinishCommandList,114,3);
// ID3D11CommandList is a DeviceChild (0-6) + GetContextFlags: eight slots.
PROVE(ID3D11CommandListVtbl,GetDevice,3,2);
PROVE(ID3D11CommandListVtbl,GetPrivateData,4,4);
PROVE(ID3D11CommandListVtbl,SetPrivateData,5,4);
PROVE(ID3D11CommandListVtbl,SetPrivateDataInterface,6,3);
PROVE(ID3D11CommandListVtbl,GetContextFlags,7,1);
static_assert(sizeof(ID3D11CommandListVtbl)==8*sizeof(void*),"ID3D11CommandList has eight slots");

// The descriptors the bridge copies by value hold only DWORDs (no pointers), so the guest and host layouts are equal:
// these sizes are the same under i686 and x86_64.
static_assert(sizeof(D3D11_TEXTURE1D_DESC)==32,"D3D11_TEXTURE1D_DESC is eight DWORDs");
static_assert(sizeof(D3D11_TEXTURE3D_DESC)==36,"D3D11_TEXTURE3D_DESC is nine DWORDs");
static_assert(sizeof(D3D11_UNORDERED_ACCESS_VIEW_DESC)==20,"D3D11_UNORDERED_ACCESS_VIEW_DESC is five DWORDs");
static_assert(sizeof(D3D11_RENDER_TARGET_VIEW_DESC)==20,"D3D11_RENDER_TARGET_VIEW_DESC is five DWORDs");
static_assert(sizeof(D3D11_SHADER_RESOURCE_VIEW_DESC)==24,"D3D11_SHADER_RESOURCE_VIEW_DESC is six DWORDs");
static_assert(sizeof(D3D11_DEPTH_STENCIL_VIEW_DESC)==24,"D3D11_DEPTH_STENCIL_VIEW_DESC is six DWORDs");
static_assert(sizeof(D3D11_BLEND_DESC)==264,"D3D11_BLEND_DESC is two BOOLs and eight 32-byte render target descs");
static_assert(sizeof(D3D11_DEPTH_STENCIL_DESC)==52,"D3D11_DEPTH_STENCIL_DESC is pointer-free");
static_assert(sizeof(D3D11_RASTERIZER_DESC)==40,"D3D11_RASTERIZER_DESC is ten DWORDs");
static_assert(sizeof(D3D11_SAMPLER_DESC)==52,"D3D11_SAMPLER_DESC is pointer-free");
static_assert(sizeof(D3D11_VIEWPORT)==24 && sizeof(D3D11_RECT)==16,"viewports and scissor rects are pointer-free");
// CheckFeatureSupport: the fixed-size plain-data feature structs the bridge forwards (all DWORD fields).
static_assert(sizeof(D3D11_FEATURE_DATA_THREADING)==8,"THREADING");
static_assert(sizeof(D3D11_FEATURE_DATA_DOUBLES)==4,"DOUBLES");
static_assert(sizeof(D3D11_FEATURE_DATA_FORMAT_SUPPORT)==8,"FORMAT_SUPPORT");
static_assert(sizeof(D3D11_FEATURE_DATA_FORMAT_SUPPORT2)==8,"FORMAT_SUPPORT2");
static_assert(sizeof(D3D11_FEATURE_DATA_D3D10_X_HARDWARE_OPTIONS)==4,"D3D10_X_HARDWARE_OPTIONS");
static_assert(sizeof(D3D11_FEATURE_DATA_D3D11_OPTIONS)==56,"D3D11_OPTIONS");
static_assert(sizeof(D3D11_FEATURE_DATA_ARCHITECTURE_INFO)==4,"ARCHITECTURE_INFO");
static_assert(sizeof(D3D11_FEATURE_DATA_D3D9_OPTIONS)==4,"D3D9_OPTIONS");
static_assert(sizeof(D3D11_FEATURE_DATA_SHADER_MIN_PRECISION_SUPPORT)==8,"SHADER_MIN_PRECISION_SUPPORT");
static_assert(sizeof(D3D11_FEATURE_DATA_D3D9_SHADOW_SUPPORT)==4,"D3D9_SHADOW_SUPPORT");
static_assert(sizeof(D3D11_FEATURE_DATA_D3D11_OPTIONS1)==16,"D3D11_OPTIONS1");
static_assert(sizeof(D3D11_FEATURE_DATA_D3D9_SIMPLE_INSTANCING_SUPPORT)==4,"D3D9_SIMPLE_INSTANCING_SUPPORT");
static_assert(sizeof(D3D11_FEATURE_DATA_MARKER_SUPPORT)==4,"MARKER_SUPPORT");
static_assert(sizeof(D3D11_FEATURE_DATA_D3D9_OPTIONS1)==16,"D3D9_OPTIONS1");

// ---- Phase 5: PrivateData/ExceptionMode, remaining stage/IA/OM getters, stream-out, MinLOD, tessellation (HS/DS).
PROVE(IDXGISwapChainVtbl,SetPrivateData,3,4);
PROVE(IDXGISwapChainVtbl,GetPrivateData,5,4);
PROVE(ID3D11DeviceVtbl,CreateGeometryShaderWithStreamOutput,14,10);
PROVE(ID3D11DeviceVtbl,CreateHullShader,16,5);
PROVE(ID3D11DeviceVtbl,CreateDomainShader,17,5);
PROVE(ID3D11DeviceVtbl,GetPrivateData,34,4);
PROVE(ID3D11DeviceVtbl,SetPrivateData,35,4);
PROVE(ID3D11DeviceVtbl,SetExceptionMode,41,2);
PROVE(ID3D11DeviceVtbl,GetExceptionMode,42,1);
PROVE(ID3D11HullShaderVtbl,GetDevice,3,2);
PROVE(ID3D11HullShaderVtbl,GetPrivateData,4,4);
PROVE(ID3D11HullShaderVtbl,SetPrivateData,5,4);
PROVE(ID3D11DomainShaderVtbl,GetDevice,3,2);
PROVE(ID3D11DomainShaderVtbl,GetPrivateData,4,4);
PROVE(ID3D11DomainShaderVtbl,SetPrivateData,5,4);
static_assert(sizeof(ID3D11HullShaderVtbl)==7*sizeof(void*) && sizeof(ID3D11DomainShaderVtbl)==7*sizeof(void*),"HS/DS are bare device children");
PROVE(ID3D11DeviceContextVtbl,GetPrivateData,4,4);
PROVE(ID3D11DeviceContextVtbl,SetPrivateData,5,4);
PROVE(ID3D11BufferVtbl,GetPrivateData,4,4);
PROVE(ID3D11BufferVtbl,SetPrivateData,5,4);
PROVE(ID3D11Texture1DVtbl,GetPrivateData,4,4);
PROVE(ID3D11Texture1DVtbl,SetPrivateData,5,4);
PROVE(ID3D11Texture2DVtbl,GetPrivateData,4,4);
PROVE(ID3D11Texture2DVtbl,SetPrivateData,5,4);
PROVE(ID3D11Texture3DVtbl,GetPrivateData,4,4);
PROVE(ID3D11Texture3DVtbl,SetPrivateData,5,4);
PROVE(ID3D11RenderTargetViewVtbl,GetPrivateData,4,4);
PROVE(ID3D11RenderTargetViewVtbl,SetPrivateData,5,4);
PROVE(ID3D11ShaderResourceViewVtbl,GetPrivateData,4,4);
PROVE(ID3D11ShaderResourceViewVtbl,SetPrivateData,5,4);
PROVE(ID3D11DepthStencilViewVtbl,GetPrivateData,4,4);
PROVE(ID3D11DepthStencilViewVtbl,SetPrivateData,5,4);
PROVE(ID3D11UnorderedAccessViewVtbl,GetPrivateData,4,4);
PROVE(ID3D11UnorderedAccessViewVtbl,SetPrivateData,5,4);
PROVE(ID3D11QueryVtbl,GetPrivateData,4,4);
PROVE(ID3D11QueryVtbl,SetPrivateData,5,4);
PROVE(ID3D11VertexShaderVtbl,GetPrivateData,4,4);
PROVE(ID3D11VertexShaderVtbl,SetPrivateData,5,4);
PROVE(ID3D11PixelShaderVtbl,GetPrivateData,4,4);
PROVE(ID3D11PixelShaderVtbl,SetPrivateData,5,4);
PROVE(ID3D11GeometryShaderVtbl,GetPrivateData,4,4);
PROVE(ID3D11GeometryShaderVtbl,SetPrivateData,5,4);
PROVE(ID3D11ComputeShaderVtbl,GetPrivateData,4,4);
PROVE(ID3D11ComputeShaderVtbl,SetPrivateData,5,4);
PROVE(ID3D11InputLayoutVtbl,GetPrivateData,4,4);
PROVE(ID3D11InputLayoutVtbl,SetPrivateData,5,4);
PROVE(ID3D11BlendStateVtbl,GetPrivateData,4,4);
PROVE(ID3D11BlendStateVtbl,SetPrivateData,5,4);
PROVE(ID3D11RasterizerStateVtbl,GetPrivateData,4,4);
PROVE(ID3D11RasterizerStateVtbl,SetPrivateData,5,4);
PROVE(ID3D11DepthStencilStateVtbl,GetPrivateData,4,4);
PROVE(ID3D11DepthStencilStateVtbl,SetPrivateData,5,4);
PROVE(ID3D11SamplerStateVtbl,GetPrivateData,4,4);
PROVE(ID3D11SamplerStateVtbl,SetPrivateData,5,4);
PROVE(ID3D11DeviceContextVtbl,SOSetTargets,37,4);
PROVE(ID3D11DeviceContextVtbl,DrawAuto,38,1);
PROVE(ID3D11DeviceContextVtbl,CopyStructureCount,49,4);
PROVE(ID3D11DeviceContextVtbl,SetResourceMinLOD,55,3);
PROVE(ID3D11DeviceContextVtbl,GetResourceMinLOD,56,2);
PROVE(ID3D11DeviceContextVtbl,HSSetShaderResources,59,4);
PROVE(ID3D11DeviceContextVtbl,HSSetShader,60,4);
PROVE(ID3D11DeviceContextVtbl,HSSetSamplers,61,4);
PROVE(ID3D11DeviceContextVtbl,HSSetConstantBuffers,62,4);
PROVE(ID3D11DeviceContextVtbl,DSSetShaderResources,63,4);
PROVE(ID3D11DeviceContextVtbl,DSSetShader,64,4);
PROVE(ID3D11DeviceContextVtbl,DSSetSamplers,65,4);
PROVE(ID3D11DeviceContextVtbl,DSSetConstantBuffers,66,4);
PROVE(ID3D11DeviceContextVtbl,VSGetConstantBuffers,72,4);
PROVE(ID3D11DeviceContextVtbl,PSGetShaderResources,73,4);
PROVE(ID3D11DeviceContextVtbl,PSGetShader,74,4);
PROVE(ID3D11DeviceContextVtbl,PSGetSamplers,75,4);
PROVE(ID3D11DeviceContextVtbl,VSGetShader,76,4);
PROVE(ID3D11DeviceContextVtbl,PSGetConstantBuffers,77,4);
PROVE(ID3D11DeviceContextVtbl,IAGetVertexBuffers,79,6);
PROVE(ID3D11DeviceContextVtbl,VSGetShaderResources,84,4);
PROVE(ID3D11DeviceContextVtbl,VSGetSamplers,85,4);
PROVE(ID3D11DeviceContextVtbl,OMGetRenderTargetsAndUnorderedAccessViews,90,7);
PROVE(ID3D11DeviceContextVtbl,SOGetTargets,93,3);
PROVE(ID3D11DeviceContextVtbl,HSGetShaderResources,97,4);
PROVE(ID3D11DeviceContextVtbl,HSGetShader,98,4);
PROVE(ID3D11DeviceContextVtbl,HSGetSamplers,99,4);
PROVE(ID3D11DeviceContextVtbl,HSGetConstantBuffers,100,4);
PROVE(ID3D11DeviceContextVtbl,DSGetShaderResources,101,4);
PROVE(ID3D11DeviceContextVtbl,DSGetShader,102,4);
PROVE(ID3D11DeviceContextVtbl,DSGetSamplers,103,4);
PROVE(ID3D11DeviceContextVtbl,DSGetConstantBuffers,104,4);
#if defined(__i386__)
static_assert(sizeof(D3D11_SO_DECLARATION_ENTRY)==16,"D3D11_SO_DECLARATION_ENTRY is 16 bytes on PE32");
static_assert(offsetof(D3D11_SO_DECLARATION_ENTRY,Stream)==0,"Stream offset");
static_assert(offsetof(D3D11_SO_DECLARATION_ENTRY,SemanticName)==4,"SemanticName offset");
static_assert(offsetof(D3D11_SO_DECLARATION_ENTRY,SemanticIndex)==8,"SemanticIndex offset");
static_assert(offsetof(D3D11_SO_DECLARATION_ENTRY,StartComponent)==12,"StartComponent offset");
static_assert(offsetof(D3D11_SO_DECLARATION_ENTRY,ComponentCount)==13,"ComponentCount offset");
static_assert(offsetof(D3D11_SO_DECLARATION_ENTRY,OutputSlot)==14,"OutputSlot offset");
#endif

// ---- Phase 6: the DXGI interfaces. IDXGIObject heads each vtable (SetPrivateData 3 .. GetParent 6).
PROVE(IDXGISwapChainVtbl,SetPrivateData,3,4);
PROVE(IDXGISwapChainVtbl,SetPrivateDataInterface,4,3);
PROVE(IDXGISwapChainVtbl,GetPrivateData,5,4);
PROVE(IDXGISwapChainVtbl,GetParent,6,3);
PROVE(IDXGISwapChainVtbl,GetDevice,7,3);
PROVE(IDXGISwapChainVtbl,GetContainingOutput,15,2);
#define PROVE_OBJECT(vtbl) PROVE(vtbl,SetPrivateData,3,4); PROVE(vtbl,SetPrivateDataInterface,4,3); PROVE(vtbl,GetPrivateData,5,4); PROVE(vtbl,GetParent,6,3)
PROVE_OBJECT(IDXGIFactoryVtbl);
PROVE(IDXGIFactoryVtbl,EnumAdapters,7,3);
PROVE(IDXGIFactoryVtbl,MakeWindowAssociation,8,3);
PROVE(IDXGIFactoryVtbl,GetWindowAssociation,9,2);
PROVE(IDXGIFactoryVtbl,CreateSwapChain,10,4);
PROVE(IDXGIFactoryVtbl,CreateSoftwareAdapter,11,3);
PROVE_OBJECT(IDXGIFactory1Vtbl);
PROVE(IDXGIFactory1Vtbl,EnumAdapters,7,3);
PROVE(IDXGIFactory1Vtbl,MakeWindowAssociation,8,3);
PROVE(IDXGIFactory1Vtbl,GetWindowAssociation,9,2);
PROVE(IDXGIFactory1Vtbl,CreateSwapChain,10,4);
PROVE(IDXGIFactory1Vtbl,CreateSoftwareAdapter,11,3);
PROVE(IDXGIFactory1Vtbl,EnumAdapters1,12,3);
PROVE(IDXGIFactory1Vtbl,IsCurrent,13,1);
PROVE_OBJECT(IDXGIAdapterVtbl);
PROVE(IDXGIAdapterVtbl,EnumOutputs,7,3);
PROVE(IDXGIAdapterVtbl,GetDesc,8,2);
PROVE(IDXGIAdapterVtbl,CheckInterfaceSupport,9,3);
PROVE_OBJECT(IDXGIAdapter1Vtbl);
PROVE(IDXGIAdapter1Vtbl,EnumOutputs,7,3);
PROVE(IDXGIAdapter1Vtbl,GetDesc,8,2);
PROVE(IDXGIAdapter1Vtbl,CheckInterfaceSupport,9,3);
PROVE(IDXGIAdapter1Vtbl,GetDesc1,10,2);
PROVE_OBJECT(IDXGIOutputVtbl);
PROVE(IDXGIOutputVtbl,GetDesc,7,2);
PROVE(IDXGIOutputVtbl,GetDisplayModeList,8,5);
PROVE(IDXGIOutputVtbl,FindClosestMatchingMode,9,4);
PROVE(IDXGIOutputVtbl,WaitForVBlank,10,1);
PROVE(IDXGIOutputVtbl,TakeOwnership,11,3);
PROVE(IDXGIOutputVtbl,ReleaseOwnership,12,1);
PROVE(IDXGIOutputVtbl,GetGammaControlCapabilities,13,2);
PROVE(IDXGIOutputVtbl,SetGammaControl,14,2);
PROVE(IDXGIOutputVtbl,GetGammaControl,15,2);
PROVE(IDXGIOutputVtbl,SetDisplaySurface,16,2);
PROVE(IDXGIOutputVtbl,GetDisplaySurfaceData,17,2);
PROVE(IDXGIOutputVtbl,GetFrameStatistics,18,2);
PROVE_OBJECT(IDXGIDeviceVtbl);
PROVE(IDXGIDeviceVtbl,GetAdapter,7,2);
PROVE(IDXGIDeviceVtbl,CreateSurface,8,6);
PROVE(IDXGIDeviceVtbl,QueryResourceResidency,9,4);
PROVE(IDXGIDeviceVtbl,SetGPUThreadPriority,10,2);
PROVE(IDXGIDeviceVtbl,GetGPUThreadPriority,11,2);
PROVE_OBJECT(IDXGIDevice1Vtbl);
PROVE(IDXGIDevice1Vtbl,GetAdapter,7,2);
PROVE(IDXGIDevice1Vtbl,CreateSurface,8,6);
PROVE(IDXGIDevice1Vtbl,QueryResourceResidency,9,4);
PROVE(IDXGIDevice1Vtbl,SetGPUThreadPriority,10,2);
PROVE(IDXGIDevice1Vtbl,GetGPUThreadPriority,11,2);
PROVE(IDXGIDevice1Vtbl,SetMaximumFrameLatency,12,2);
PROVE(IDXGIDevice1Vtbl,GetMaximumFrameLatency,13,2);
// Vtable sizes: the slot of the last method + 1 is the slot count the bridge registers.
static_assert(sizeof(IDXGIFactoryVtbl)/sizeof(void*)==12,"IDXGIFactory has 12 slots");
static_assert(sizeof(IDXGIFactory1Vtbl)/sizeof(void*)==14,"IDXGIFactory1 has 14 slots");
static_assert(sizeof(IDXGIAdapterVtbl)/sizeof(void*)==10,"IDXGIAdapter has 10 slots");
static_assert(sizeof(IDXGIAdapter1Vtbl)/sizeof(void*)==11,"IDXGIAdapter1 has 11 slots");
static_assert(sizeof(IDXGIOutputVtbl)/sizeof(void*)==19,"IDXGIOutput has 19 slots");
static_assert(sizeof(IDXGIDeviceVtbl)/sizeof(void*)==12,"IDXGIDevice has 12 slots");
static_assert(sizeof(IDXGIDevice1Vtbl)/sizeof(void*)==14,"IDXGIDevice1 has 14 slots");
// DXGI_MODE_DESC has no pointer: 28 bytes on both ABIs, so GetDisplayModeList and FindClosestMatchingMode copy it whole.
static_assert(sizeof(DXGI_MODE_DESC)==28,"DXGI_MODE_DESC is seven DWORDs on both ABIs");
static_assert(sizeof(DXGI_RESIDENCY)==4,"DXGI_RESIDENCY is one DWORD");
#if defined(__i386__)
// PE32 layouts the bridge writes field by field (SIZE_T and HMONITOR are 4 bytes here, 8 on x64).
static_assert(sizeof(SIZE_T)==4 && sizeof(HMONITOR)==4,"PE32 pointer-sized members are 4 bytes");
static_assert(sizeof(DXGI_ADAPTER_DESC)==292,"DXGI_ADAPTER_DESC is 292 bytes on PE32");
static_assert(offsetof(DXGI_ADAPTER_DESC,Description)==0,"Description offset");
static_assert(offsetof(DXGI_ADAPTER_DESC,VendorId)==256,"VendorId offset");
static_assert(offsetof(DXGI_ADAPTER_DESC,DeviceId)==260,"DeviceId offset");
static_assert(offsetof(DXGI_ADAPTER_DESC,SubSysId)==264,"SubSysId offset");
static_assert(offsetof(DXGI_ADAPTER_DESC,Revision)==268,"Revision offset");
static_assert(offsetof(DXGI_ADAPTER_DESC,DedicatedVideoMemory)==272,"DedicatedVideoMemory offset");
static_assert(offsetof(DXGI_ADAPTER_DESC,DedicatedSystemMemory)==276,"DedicatedSystemMemory offset");
static_assert(offsetof(DXGI_ADAPTER_DESC,SharedSystemMemory)==280,"SharedSystemMemory offset");
static_assert(offsetof(DXGI_ADAPTER_DESC,AdapterLuid)==284,"AdapterLuid offset");
static_assert(offsetof(LUID,LowPart)==0 && offsetof(LUID,HighPart)==4 && sizeof(LUID)==8,"LUID is {DWORD, LONG}");
static_assert(sizeof(DXGI_ADAPTER_DESC1)==296,"DXGI_ADAPTER_DESC1 is 296 bytes on PE32");
static_assert(offsetof(DXGI_ADAPTER_DESC1,Description)==0,"Description1 offset");
static_assert(offsetof(DXGI_ADAPTER_DESC1,DedicatedVideoMemory)==272,"DedicatedVideoMemory1 offset");
static_assert(offsetof(DXGI_ADAPTER_DESC1,SharedSystemMemory)==280,"SharedSystemMemory1 offset");
static_assert(offsetof(DXGI_ADAPTER_DESC1,AdapterLuid)==284,"AdapterLuid1 offset");
static_assert(offsetof(DXGI_ADAPTER_DESC1,Flags)==292,"Flags offset");
static_assert(sizeof(DXGI_OUTPUT_DESC)==92,"DXGI_OUTPUT_DESC is 92 bytes on PE32");
static_assert(offsetof(DXGI_OUTPUT_DESC,DeviceName)==0,"DeviceName offset");
static_assert(offsetof(DXGI_OUTPUT_DESC,DesktopCoordinates)==64,"DesktopCoordinates offset");
static_assert(offsetof(DXGI_OUTPUT_DESC,AttachedToDesktop)==80,"AttachedToDesktop offset");
static_assert(offsetof(DXGI_OUTPUT_DESC,Rotation)==84,"Rotation offset");
static_assert(offsetof(DXGI_OUTPUT_DESC,Monitor)==88,"Monitor offset");
#else
// On x64 the same structs are wider, which is why the bridge cannot copy them whole.
static_assert(sizeof(DXGI_ADAPTER_DESC)==304,"DXGI_ADAPTER_DESC is 304 bytes on x64");
static_assert(sizeof(DXGI_ADAPTER_DESC1)==312,"DXGI_ADAPTER_DESC1 is 312 bytes on x64");
static_assert(sizeof(DXGI_OUTPUT_DESC)==96,"DXGI_OUTPUT_DESC is 96 bytes on x64");
#endif

int main() { return 0; }
