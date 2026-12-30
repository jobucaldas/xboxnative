// SPDX-License-Identifier: GPL-3.0-or-later
// PE32 D3D9 imports and COM proxy marshalling onto Play's in-process D3D9 shim.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <memory>
#include "x86com.h"
#include "x86_win32.h"
namespace x86 {
// PIX instrumentation exports. A release runtime answers without recording, as the console d3d9 shim does:
// events and markers return 0, the repeat-frame query answers FALSE, and the status word is 0 (no profiler attached).
inline void register_d3d9_perf(Registry& r) {
    struct Perf {const char* name;unsigned argc;};
    static constexpr Perf table[]={{"D3DPERF_BeginEvent",2},{"D3DPERF_EndEvent",0},{"D3DPERF_SetMarker",2},{"D3DPERF_SetRegion",2},
        {"D3DPERF_QueryRepeatFrame",0},{"D3DPERF_SetOptions",1},{"D3DPERF_GetStatus",0}};
    for(const auto& entry:table)r.add("d3d9.dll",entry.name,Conv::Stdcall,entry.argc,[](Cpu&)->uint32_t{return 0;});
}
// The one guest HMONITOR: any valid host monitor is the virtual display, as MonitorFromWindow and DXGI_OUTPUT_DESC report it.
inline constexpr uint32_t kD3d9PrimaryMonitor = 0xCE000001u;
inline uint32_t d3d9_guest_monitor_handle(bool valid) { return valid ? kD3d9PrimaryMonitor : 0u; }
// Every adapter below the adapter count reports the one guest monitor, even when the host returns no HMONITOR for it.
inline uint32_t d3d9_adapter_monitor_handle(bool host_valid, uint32_t adapter, uint32_t adapter_count) { return d3d9_guest_monitor_handle(host_valid || adapter < adapter_count); }
// The mode and device-type queries run in hot loops, so their trace is capped. d3d9_trace_admit() passes the first
// kD3d9TraceCap lines of each counter and refuses the rest. The caller formats a line only after it is admitted.
inline constexpr uint32_t kD3d9TraceCap = 64u;
inline bool d3d9_trace_admit(uint32_t& emitted) {
    if (emitted >= kD3d9TraceCap) return false;
    ++emitted;
    return true;
}
// A capped trace line goes to route_trace when it is bound, else to the guest diagnostics while they are on. The cap is
// spent only when a sink takes the line, and `line` formats it only then.
template<class Line> inline void d3d9_trace(Cpu& c, const std::function<void(const std::string&)>& route_trace, uint32_t& emitted, Line line) {
    if (route_trace) { if (d3d9_trace_admit(emitted)) route_trace(line()); }
    else if (c.diag_enabled() && d3d9_trace_admit(emitted)) c.diag(line());
}
inline std::string d3d9_mode_count_trace(uint32_t adapter, uint32_t format, uint32_t modes) {
    char line[128];
    snprintf(line, sizeof line, "D3D9 GetAdapterModeCount adapter=%u fmt=%u -> %u", adapter, format, modes);
    return line;
}
inline std::string d3d9_check_device_type_trace(uint32_t adapter, uint32_t type, uint32_t adapter_format, uint32_t back_format, uint32_t windowed, uint32_t hr) {
    char line[192];
    snprintf(line, sizeof line, "D3D9 CheckDeviceType adapter=%u type=%u afmt=%u bfmt=%u win=%u -> 0x%08x", adapter, type, adapter_format, back_format, windowed, hr);
    return line;
}
inline std::string d3d9_enum_mode_trace(uint32_t adapter, uint32_t format, uint32_t index, uint32_t hr, uint32_t w, uint32_t h, uint32_t hz) {
    char line[192];
    snprintf(line, sizeof line, "D3D9 EnumAdapterModes adapter=%u fmt=%u index=%u -> 0x%08x mode=%ux%u@%uHz", adapter, format, index, hr, w, h, hz);
    return line;
}
inline std::string d3d9_multisample_trace(uint32_t adapter, uint32_t type, uint32_t format, uint32_t windowed, uint32_t ms, uint32_t hr) {
    char line[192];
    snprintf(line, sizeof line, "D3D9 CheckDeviceMultiSampleType adapter=%u type=%u fmt=%u win=%u ms=%u -> 0x%08x", adapter, type, format, windowed, ms, hr);
    return line;
}
inline std::string d3d9_depth_match_trace(uint32_t adapter, uint32_t type, uint32_t adapter_format, uint32_t rt_format, uint32_t ds_format, uint32_t hr) {
    char line[192];
    snprintf(line, sizeof line, "D3D9 CheckDepthStencilMatch adapter=%u type=%u afmt=%u rtfmt=%u dsfmt=%u -> 0x%08x", adapter, type, adapter_format, rt_format, ds_format, hr);
    return line;
}
inline std::string d3d9_monitor_trace(uint32_t adapter, uint32_t handle) {
    char line[96];
    snprintf(line, sizeof line, "D3D9 GetAdapterMonitor adapter=%u -> 0x%08x", adapter, handle);
    return line;
}
inline std::string d3d9_create_device_trace(bool ex, uint32_t adapter, uint32_t type, uint32_t focus, uint32_t flags, uint32_t w, uint32_t h, uint32_t fmt, uint32_t count, uint32_t ms, uint32_t swap, uint32_t windowed, uint32_t autods, uint32_t dsfmt, uint32_t ppflags, uint32_t hz, uint32_t interval, uint32_t hr) {
    char line[512];
    snprintf(line, sizeof line, "D3D9 %s adapter=%u type=%u focus=0x%08x flags=0x%08x size=%ux%u fmt=%u count=%u ms=%u swap=%u win=%u autods=%u dsfmt=%u ppflags=0x%08x hz=%u interval=%u -> 0x%08x",
        ex ? "CreateDeviceEx" : "CreateDevice", adapter, type, focus, flags, w, h, fmt, count, ms, swap, windowed, autods, dsfmt, ppflags, hz, interval, hr);
    return line;
}
// The byte length of a D3D9 shader blob in guest memory, found by the same walk as bytecodeWords in
// uwph/d3d9/d3d9.cpp: END is the exact token 0x0000FFFF, a comment payload is skipped whole, SM 2.0+
// instructions give their length in bits 24-27, and SM 1.x operand tokens (bit 31 set) and `def` constants
// are stepped over. The walk stops at kD3d9ShaderScanWords, so a blob with no END in that window faults.
inline constexpr uint32_t kD3d9ShaderScanWords = 1u << 18;
inline uint32_t d3d9_shader_bytes(Cpu& c, uint32_t address) {
    const uint32_t major = (c.mem.r32(address) >> 8) & 0xFFu;
    uint32_t i = 1;
    while (i < kD3d9ShaderScanWords) {
        const uint32_t token = c.mem.r32(address + i * 4);
        if (major < 2u && (token & 0x80000000u)) { ++i; continue; }
        if (token == 0x0000FFFFu) return (i + 1) * 4;
        if ((token & 0xFFFFu) == 0xFFFEu) { i += 1u + ((token >> 16) & 0x7FFFu); continue; }
        if (major >= 2u) i += 1u + ((token >> 24) & 0xFu);
        else i += (token & 0xFFFFu) == 0x51u ? 6u : 1u;
    }
    throw Fault(FaultKind::Unsupported, c.eip, address, "D3D9 shader bytecode has no END token");
}

// The guest window for host data copied to the guest: locked resources, mapped subresources and callback strings.
inline constexpr uint32_t D3D9_GUEST_BASE = 0x7D000000u;
inline constexpr uint32_t D3D9_GUEST_SIZE = 0x01000000u;
// Takes fresh bytes at the bump cursor, which only moves up.
inline uint32_t d3d9_guest_buffer(Host& h, Cpu& c, uint32_t size) {
    if (!size || size > D3D9_GUEST_SIZE) throw Fault(FaultKind::AccessViolation,c.eip,h.d3d9_guest_top,"D3D9 guest buffer size");
    uint32_t address=(h.d3d9_guest_top+15u)&~15u;
    uint64_t end=uint64_t(address)+size;
    if(end>D3D9_GUEST_BASE+D3D9_GUEST_SIZE)throw Fault(FaultKind::AccessViolation,c.eip,address,"D3D9 guest buffer window exhausted");
    uint32_t mapped=(uint32_t(end)+0xFFFu)&~0xFFFu;
    uint32_t previous=(h.d3d9_guest_top+0xFFFu)&~0xFFFu;
    if(mapped>previous)c.mem.map(previous,mapped-previous,PROT_R|PROT_W);
    h.d3d9_guest_top=uint32_t(end);
    return address;
}
// A range that d3d9_guest_free can take back: the smallest free range that fits, else the free range ending at the
// bump cursor grown into the untouched window, else fresh window.
inline uint32_t d3d9_guest_alloc(Host& h, Cpu& c, uint32_t size) {
    if (!size || size > D3D9_GUEST_SIZE) throw Fault(FaultKind::AccessViolation, c.eip, h.d3d9_guest_top, "D3D9 guest buffer size");
    const uint32_t need = (size + 15u) & ~15u;
    auto& ranges = h.d3d9_guest_free;
    auto best = ranges.end();
    for (auto it = ranges.begin(); it != ranges.end(); ++it)
        if (it->second >= need && (best == ranges.end() || it->second < best->second)) best = it;
    if (best != ranges.end()) {
        const uint32_t at = best->first;
        if (best->second > need) *best = {at + need, best->second - need};
        else ranges.erase(best);
        return at;
    }
    if (!ranges.empty() && (h.d3d9_guest_top & 15u) == 0 && ranges.back().first + ranges.back().second == h.d3d9_guest_top) {
        const uint32_t at = ranges.back().first;
        d3d9_guest_buffer(h, c, need - ranges.back().second);   // may fault, so the range is popped afterwards
        ranges.pop_back();
        return at;
    }
    return d3d9_guest_buffer(h, c, need);
}
// Returns a d3d9_guest_alloc range. A range that is misaligned, outside the used window or already free is ignored.
inline void d3d9_guest_free(Host& h, uint32_t addr, uint32_t size) {
    if (!addr || !size || size > D3D9_GUEST_SIZE) return;
    const uint32_t need = (size + 15u) & ~15u;
    const uint64_t end = uint64_t(addr) + need;
    if (addr < D3D9_GUEST_BASE || (addr & 15u) || end > ((uint64_t(h.d3d9_guest_top) + 15u) & ~uint64_t(15))) return;
    auto& ranges = h.d3d9_guest_free;
    const auto next = std::lower_bound(ranges.begin(), ranges.end(), std::make_pair(addr, 0u));
    if (next != ranges.end() && end > next->first) return;
    if (next != ranges.begin() && std::prev(next)->first + std::prev(next)->second > addr) return;
    const bool joins_prev = next != ranges.begin() && std::prev(next)->first + std::prev(next)->second == addr;
    const bool joins_next = next != ranges.end() && end == next->first;
    if (joins_prev) {
        std::prev(next)->second += need + (joins_next ? next->second : 0u);
        if (joins_next) ranges.erase(next);
    } else if (joins_next) *next = {addr, need + next->second};
    else ranges.insert(next, {addr, need});
}
// Lends the guest a copy of host bytes for the lifetime of this object.
struct D3d9GuestCopy {
    Host& host;
    uint32_t size, at;
    D3d9GuestCopy(Host& h, Cpu& c, const void* data, uint32_t bytes) : host(h), size(bytes), at(d3d9_guest_alloc(h, c, bytes)) {
        c.mem.write_bytes(at, data, bytes);
    }
    ~D3d9GuestCopy() { d3d9_guest_free(host, at, size); }
    D3d9GuestCopy(const D3d9GuestCopy&) = delete;
    D3d9GuestCopy& operator=(const D3d9GuestCopy&) = delete;
};
// Forgets the lock tracked for (resource proxy, subresource key) and recycles its guest range.
inline void d3d9_drop_lock(Host& h, uint32_t guest, uint32_t key) {
    const auto it = h.d3d9_locks.find({guest, key});
    if (it == h.d3d9_locks.end()) return;
    d3d9_guest_free(h, it->second.guest, it->second.alloc_size);
    h.d3d9_locks.erase(it);
}
// Gives the guest a copy of `size` locked host bytes, replacing any lock already tracked under the key.
inline uint32_t d3d9_track_lock(Host& h, Cpu& c, uint32_t guest, uint32_t key, void* bits, uint32_t size, bool read_only) {
    d3d9_drop_lock(h, guest, key);
    const uint32_t at = d3d9_guest_alloc(h, c, size);
    c.mem.write_bytes(at, bits, size);
    h.d3d9_locks[{guest, key}] = {read_only ? nullptr : bits, read_only ? 0u : size, at, size};
    return at;
}
// Copies the guest's writes back to the host before Unlock; a read-only or unknown lock copies nothing.
inline void d3d9_write_back_lock(Host& h, Cpu& c, uint32_t guest, uint32_t key) {
    const auto it = h.d3d9_locks.find({guest, key});
    if (it == h.d3d9_locks.end() || !it->second.host || !it->second.write_size) return;
    const auto bytes = c.mem.read_bytes(it->second.guest, it->second.write_size);
    std::memcpy(it->second.host, bytes.data(), bytes.size());
}
// Release (slot 2) of a lockable resource. The last one recycles its open locks before the proxy address can be reused.
inline uint32_t d3d9_release_lockable(Host& h, Proxy& p, Cpu& c) {
    if (p.guest_refs == 1) {
        auto it = h.d3d9_locks.lower_bound({p.guest, 0u});
        while (it != h.d3d9_locks.end() && it->first.first == p.guest) {
            d3d9_guest_free(h, it->second.guest, it->second.alloc_size);
            it = h.d3d9_locks.erase(it);
        }
    }
    return p.space->guest_release(p, c.eip);
}
}
#if defined(_WIN32)
#include <windows.h>
#pragma push_macro("WINAPI_FAMILY")
#undef WINAPI_FAMILY
#define WINAPI_FAMILY WINAPI_FAMILY_DESKTOP_APP
#include <d3d9.h>
#pragma pop_macro("WINAPI_FAMILY")
namespace x86 {
inline constexpr uint32_t D3D9_E_NOTIMPL = 0x80004001u;
inline constexpr GUID D3D9_IID_TEXTURE = {0x85c31227,0x3de5,0x4f00,{0x9b,0x3a,0xf1,0x1a,0xc3,0x8c,0x18,0xb5}};
inline constexpr GUID D3D9_IID_CUBETEXTURE = {0xfff32f81,0xd953,0x473a,{0x92,0x23,0x93,0xd6,0x52,0xab,0xa9,0x3f}};
// Windows SDK d3d9types.h applies pack(4) only on x86/IA64, so x64 hosts
// pad D3DADAPTER_IDENTIFIER9 to 1104 bytes; the 32-bit guest layout is 1100.
constexpr uint32_t kD3dAdapterIdentifier9Bytes32 = 1100u;
static_assert(offsetof(D3DADAPTER_IDENTIFIER9, DriverVersion) == 1056u &&
              offsetof(D3DADAPTER_IDENTIFIER9, WHQLLevel) + sizeof(DWORD) == kD3dAdapterIdentifier9Bytes32 &&
              sizeof(D3DADAPTER_IDENTIFIER9) >= kD3dAdapterIdentifier9Bytes32,
              "D3DADAPTER_IDENTIFIER9 32-bit layout");

inline void d3d9_gap(Host& h, Proxy& p, Cpu&, const char* method) {
    char line[192]; snprintf(line, sizeof line, "x86 D3D9 gap: %s::%s", p.iface, method);
    if (h.tee) h.tee(line);
}
template<size_t N> inline void d3d9_register_gaps(ComSpace& s, Host& h, const char* iface, const unsigned (&arities)[N]) {
    for (unsigned slot = 3; slot < N; ++slot) {
        auto registered = s.ifaces.at(iface).methods.find(slot);
        if (registered != s.ifaces.at(iface).methods.end()) {
            if (registered->second.argc != arities[slot]) throw std::logic_error("D3D9 COM slot arity mismatch");
            continue;
        }
        s.method(iface, slot, arities[slot], [&h, slot](Proxy& p, Cpu& c) -> uint32_t {
            char name[24]; snprintf(name, sizeof name, "slot %u", slot);
            d3d9_gap(h, p, c, name);
            return D3D9_E_NOTIMPL;
        });
    }
}
inline uint32_t d3d9_wrap(Cpu& c, Proxy& p, const char* iface, IUnknown* object) {
    if (!object) return 0;
    auto addref = [object]() { object->AddRef(); };
    auto release = [object]() { object->Release(); };
    uint32_t guest = p.space->create(c, iface, object, addref, release);
    object->Release(); // transfer the returned COM reference into the proxy
    return guest;
}
inline uint32_t d3d9_wrap(ComSpace& space, Cpu& c, const char* iface, IUnknown* object) {
    if (!object) return 0;
    uint32_t guest = space.create(c, iface, object, [object]() { object->AddRef(); }, [object]() { object->Release(); });
    object->Release();
    return guest;
}
inline uint32_t d3d9_wrap_device(ComSpace& space, Cpu& c, IDirect3DDevice9* object) {
    if (!object) return 0;
    bool live = space.has_proxy_for(object);
    uint32_t guest = d3d9_wrap(space, c, "IDirect3DDevice9", object);
    auto focus = space.d3d9_focus_windows.find(object);
    if (focus != space.d3d9_focus_windows.end()) {
        space.by_guest(guest).d3d9_focus_window = focus->second.focus_window;
        if (!live && focus->second.host_release) {
            focus->second.host_release();
            focus->second.host_release = {};
        }
    }
    return guest;
}
inline void d3d9_format_block(D3DFORMAT format, uint32_t& edge, uint32_t& bytes) {
    edge = 1;
    switch (format) {
    case D3DFMT_DXT1: edge = 4; bytes = 8; return;
    case D3DFMT_DXT2: case D3DFMT_DXT3: case D3DFMT_DXT4: case D3DFMT_DXT5: edge = 4; bytes = 16; return;
    case D3DFMT_A32B32G32R32F: bytes = 16; return;
    case D3DFMT_A16B16G16R16: case D3DFMT_A16B16G16R16F: case D3DFMT_G32R32F: bytes = 8; return;
    case D3DFMT_A8R8G8B8: case D3DFMT_X8R8G8B8: case D3DFMT_A8B8G8R8: case D3DFMT_X8B8G8R8:
    case D3DFMT_A2B10G10R10: case D3DFMT_A2R10G10B10: case D3DFMT_G16R16:
    case D3DFMT_R32F: case D3DFMT_G16R16F: case D3DFMT_Q8W8V8U8: case D3DFMT_V16U16:
    case D3DFMT_D32: case D3DFMT_D32F_LOCKABLE: case D3DFMT_D24S8: case D3DFMT_D24X8:
    case D3DFMT_D24X4S4: case D3DFMT_D24FS8: bytes = 4; return;
    case D3DFMT_R8G8B8: bytes = 3; return;
    case D3DFMT_R5G6B5: case D3DFMT_A1R5G5B5: case D3DFMT_X1R5G5B5: case D3DFMT_A4R4G4B4:
    case D3DFMT_R16F: case D3DFMT_V8U8:
    case D3DFMT_A8L8: case D3DFMT_L16: case D3DFMT_D16_LOCKABLE: case D3DFMT_D16: bytes = 2; return;
    case D3DFMT_A8: case D3DFMT_L8: bytes = 1; return;
    default: bytes = 0; return;
    }
}
inline uint64_t d3d9_lock_bytes(const D3DSURFACE_DESC& desc, const RECT* region, int pitch_signed) {
    uint32_t edge = 1, bpp = 0;
    d3d9_format_block(desc.Format, edge, bpp);
    uint32_t pitch = uint32_t(std::abs(pitch_signed));
    if (!pitch) return 0;
    if (!region) {
        uint32_t rows = edge == 4 ? (desc.Height + 3) / 4 : desc.Height;
        return uint64_t(pitch) * rows;
    }
    if (region->left >= region->right || region->top >= region->bottom) return 0;
    uint32_t cols = uint32_t(region->right - region->left);
    uint32_t rows = uint32_t(region->bottom - region->top);
    if (edge == 4) {
        cols = (cols + 3) / 4;
        rows = (rows + 3) / 4;
    }
    if (!rows || !cols) return 0;
    if (bpp) return uint64_t(pitch) * (rows - 1) + uint64_t(cols) * bpp;
    return uint64_t(pitch) * rows;
}
inline HRESULT d3d9_present_parameters(Host& h, Cpu& c, uint32_t guest, D3DPRESENT_PARAMETERS& host) {
    if (!guest) return E_POINTER;
    uint32_t v[14]{};
    for (unsigned i = 0; i < 14; ++i) v[i] = c.mem.r32(guest + i * 4);
    host.BackBufferWidth=v[0]; host.BackBufferHeight=v[1]; host.BackBufferFormat=D3DFORMAT(v[2]);
    host.BackBufferCount=v[3]; host.MultiSampleType=D3DMULTISAMPLE_TYPE(v[4]); host.MultiSampleQuality=v[5];
    host.SwapEffect=D3DSWAPEFFECT(v[6]); host.hDeviceWindow=reinterpret_cast<HWND>(h.d3d9_window?h.d3d9_window(v[7]):0);
    host.Windowed=v[8]; host.EnableAutoDepthStencil=v[9]; host.AutoDepthStencilFormat=D3DFORMAT(v[10]);
    host.Flags=v[11]; host.FullScreen_RefreshRateInHz=v[12]; host.PresentationInterval=v[13];
    return S_OK;
}
inline void d3d9_write_present_parameters(Cpu& c, uint32_t guest, const D3DPRESENT_PARAMETERS& p) {
    const uint32_t v[14]={p.BackBufferWidth,p.BackBufferHeight,uint32_t(p.BackBufferFormat),p.BackBufferCount,
        uint32_t(p.MultiSampleType),p.MultiSampleQuality,uint32_t(p.SwapEffect),c.mem.r32(guest+28),uint32_t(p.Windowed),uint32_t(p.EnableAutoDepthStencil),uint32_t(p.AutoDepthStencilFormat),p.Flags,
        p.FullScreen_RefreshRateInHz,p.PresentationInterval};
    for (unsigned i=0;i<14;++i)c.mem.w32(guest+i*4,v[i]);
}
template<class T> inline T d3d9_read_struct(Cpu& c,uint32_t address) {
    auto bytes=c.mem.read_bytes(address,sizeof(T));T value{};memcpy(&value,bytes.data(),sizeof(T));return value;
}
inline float d3d9_float_slot(Cpu& c,unsigned slot) {
    uint32_t bits=c.arg(slot);float value;memcpy(&value,&bits,sizeof(value));return value;
}
inline constexpr uint64_t d3d9_up_index_count(D3DPRIMITIVETYPE type,uint32_t primitives) {
    switch(type) {
    case D3DPT_POINTLIST: return primitives;
    case D3DPT_LINELIST: return uint64_t(primitives)*2;
    case D3DPT_LINESTRIP: return primitives?uint64_t(primitives)+1:0;
    case D3DPT_TRIANGLELIST: return uint64_t(primitives)*3;
    case D3DPT_TRIANGLESTRIP:
    case D3DPT_TRIANGLEFAN: return primitives?uint64_t(primitives)+2:0;
    default: return 0;
    }
}
inline void register_d3d9_com(ComSpace& s, Host& h) {
    s.interface_("IDirect3D9",17);
    s.interface_("IDirect3D9Ex",22);
    s.interface_("IDirect3DDevice9",119);
    s.interface_("IDirect3DDevice9Ex",134);
    s.interface_("IDirect3DSurface9",17);
    s.interface_("IDirect3DVertexBuffer9",14);
    s.interface_("IDirect3DIndexBuffer9",14);
    s.interface_("IDirect3DTexture9",22);
    s.interface_("IDirect3DCubeTexture9",22);
    s.interface_("IDirect3DSwapChain9",10);
    s.interface_("IDirect3DStateBlock9",6);
    s.interface_("IDirect3DVertexDeclaration9",5);
    s.interface_("IDirect3DVertexShader9",5);
    s.interface_("IDirect3DPixelShader9",5);
    s.interface_("IDirect3DQuery9",8);
    auto method=[&](const char* iface,unsigned slot,unsigned argc,Marshaller fn){
        if(s.ifaces.at(iface).methods.count(slot))throw std::logic_error("duplicate D3D9 COM slot registration");
        s.method(iface,slot,argc,std::move(fn));
    };
    auto d3d9=[&](Proxy& p)->IDirect3D9* { return static_cast<IDirect3D9*>(p.host); };
    auto dev=[&](Proxy& p)->IDirect3DDevice9* { return static_cast<IDirect3DDevice9*>(p.host); };
    // IDirect3D9 and the shared IDirect3D9Ex prefix. Pointer-bearing output
    // structures are copied through guest Memory; no PE32 address escapes.
    method("IDirect3D9",4,1,[d3d9](Proxy& p,Cpu&){return d3d9(p)->GetAdapterCount();});
    method("IDirect3D9Ex",4,1,[d3d9](Proxy& p,Cpu&){return d3d9(p)->GetAdapterCount();});
    method("IDirect3D9",5,4,[d3d9](Proxy& p,Cpu& c)->uint32_t { uint32_t a=c.arg(3); if(!a) return uint32_t(D3DERR_INVALIDCALL); D3DADAPTER_IDENTIFIER9 x{}; HRESULT hr=d3d9(p)->GetAdapterIdentifier(c.arg(1),c.arg(2),&x); if(SUCCEEDED(hr)){c.mem.write_bytes(a,&x,kD3dAdapterIdentifier9Bytes32);}return uint32_t(hr);});
    method("IDirect3D9Ex",5,4,[d3d9](Proxy& p,Cpu& c)->uint32_t { uint32_t a=c.arg(3); if(!a) return uint32_t(D3DERR_INVALIDCALL); D3DADAPTER_IDENTIFIER9 x{};HRESULT hr=d3d9(p)->GetAdapterIdentifier(c.arg(1),c.arg(2),&x);if(SUCCEEDED(hr))c.mem.write_bytes(a,&x,kD3dAdapterIdentifier9Bytes32);return uint32_t(hr);});
    auto mode_traces=std::make_shared<uint32_t>(0u),check_traces=std::make_shared<uint32_t>(0u);
    auto enum_traces=std::make_shared<uint32_t>(0u),multisample_traces=std::make_shared<uint32_t>(0u),depth_traces=std::make_shared<uint32_t>(0u);
    auto monitor_traces=std::make_shared<uint32_t>(0u),device_traces=std::make_shared<uint32_t>(0u);
    method("IDirect3D9",6,3,[d3d9,&h,mode_traces](Proxy& p,Cpu& c)->uint32_t{UINT n=d3d9(p)->GetAdapterModeCount(c.arg(1),D3DFORMAT(c.arg(2)));d3d9_trace(c,h.route_trace,*mode_traces,[&]{return d3d9_mode_count_trace(c.arg(1),c.arg(2),n);});return n;});
    method("IDirect3D9Ex",6,3,[d3d9,&h,mode_traces](Proxy& p,Cpu& c)->uint32_t{UINT n=d3d9(p)->GetAdapterModeCount(c.arg(1),D3DFORMAT(c.arg(2)));d3d9_trace(c,h.route_trace,*mode_traces,[&]{return d3d9_mode_count_trace(c.arg(1),c.arg(2),n);});return n;});
    method("IDirect3D9",7,5,[d3d9,&h,enum_traces](Proxy& p,Cpu& c)->uint32_t { D3DDISPLAYMODE m{};HRESULT hr=d3d9(p)->EnumAdapterModes(c.arg(1),D3DFORMAT(c.arg(2)),c.arg(3),&m);if(SUCCEEDED(hr)&&c.arg(4))c.mem.write_bytes(c.arg(4),&m,sizeof(m));d3d9_trace(c,h.route_trace,*enum_traces,[&]{return d3d9_enum_mode_trace(c.arg(1),c.arg(2),c.arg(3),uint32_t(hr),uint32_t(m.Width),uint32_t(m.Height),uint32_t(m.RefreshRate));});return uint32_t(hr);});
    method("IDirect3D9Ex",7,5,[d3d9,&h,enum_traces](Proxy& p,Cpu& c)->uint32_t { D3DDISPLAYMODE m{};HRESULT hr=d3d9(p)->EnumAdapterModes(c.arg(1),D3DFORMAT(c.arg(2)),c.arg(3),&m);if(SUCCEEDED(hr)&&c.arg(4))c.mem.write_bytes(c.arg(4),&m,sizeof(m));d3d9_trace(c,h.route_trace,*enum_traces,[&]{return d3d9_enum_mode_trace(c.arg(1),c.arg(2),c.arg(3),uint32_t(hr),uint32_t(m.Width),uint32_t(m.Height),uint32_t(m.RefreshRate));});return uint32_t(hr);});
    method("IDirect3D9",8,3,[d3d9](Proxy& p,Cpu& c)->uint32_t {D3DDISPLAYMODE m{};HRESULT hr=d3d9(p)->GetAdapterDisplayMode(c.arg(1),&m);if(SUCCEEDED(hr))c.mem.write_bytes(c.arg(2),&m,sizeof(m));return uint32_t(hr);});
    method("IDirect3D9Ex",8,3,[d3d9](Proxy& p,Cpu& c)->uint32_t {D3DDISPLAYMODE m{};HRESULT hr=d3d9(p)->GetAdapterDisplayMode(c.arg(1),&m);if(SUCCEEDED(hr))c.mem.write_bytes(c.arg(2),&m,sizeof(m));return uint32_t(hr);});
    method("IDirect3D9",9,6,[d3d9,&h,check_traces](Proxy& p,Cpu& c)->uint32_t{uint32_t hr=uint32_t(d3d9(p)->CheckDeviceType(c.arg(1),D3DDEVTYPE(c.arg(2)),D3DFORMAT(c.arg(3)),D3DFORMAT(c.arg(4)),c.arg(5)));d3d9_trace(c,h.route_trace,*check_traces,[&]{return d3d9_check_device_type_trace(c.arg(1),c.arg(2),c.arg(3),c.arg(4),c.arg(5),hr);});return hr;});
    method("IDirect3D9Ex",9,6,[d3d9,&h,check_traces](Proxy& p,Cpu& c)->uint32_t{uint32_t hr=uint32_t(d3d9(p)->CheckDeviceType(c.arg(1),D3DDEVTYPE(c.arg(2)),D3DFORMAT(c.arg(3)),D3DFORMAT(c.arg(4)),c.arg(5)));d3d9_trace(c,h.route_trace,*check_traces,[&]{return d3d9_check_device_type_trace(c.arg(1),c.arg(2),c.arg(3),c.arg(4),c.arg(5),hr);});return hr;});
    method("IDirect3D9",10,7,[d3d9,&h](Proxy& p,Cpu& c){if(h.route_trace)h.route_trace("D3D9 CheckDeviceFormat");return uint32_t(d3d9(p)->CheckDeviceFormat(c.arg(1),D3DDEVTYPE(c.arg(2)),D3DFORMAT(c.arg(3)),c.arg(4),D3DRESOURCETYPE(c.arg(5)),D3DFORMAT(c.arg(6))));});
    method("IDirect3D9Ex",10,7,[d3d9](Proxy& p,Cpu& c){return uint32_t(d3d9(p)->CheckDeviceFormat(c.arg(1),D3DDEVTYPE(c.arg(2)),D3DFORMAT(c.arg(3)),c.arg(4),D3DRESOURCETYPE(c.arg(5)),D3DFORMAT(c.arg(6))));});
    auto check_multisample=[&](const char* iface){method(iface,11,7,[d3d9,&h,multisample_traces](Proxy& p,Cpu& c)->uint32_t {DWORD quality=0;HRESULT hr=d3d9(p)->CheckDeviceMultiSampleType(c.arg(1),D3DDEVTYPE(c.arg(2)),D3DFORMAT(c.arg(3)),c.arg(4),D3DMULTISAMPLE_TYPE(c.arg(5)),c.arg(6)?&quality:nullptr);if(SUCCEEDED(hr)&&c.arg(6))c.mem.w32(c.arg(6),quality);d3d9_trace(c,h.route_trace,*multisample_traces,[&]{return d3d9_multisample_trace(c.arg(1),c.arg(2),c.arg(3),c.arg(4),c.arg(5),uint32_t(hr));});return uint32_t(hr);});method(iface,12,6,[d3d9,&h,depth_traces](Proxy& p,Cpu& c){uint32_t hr=uint32_t(d3d9(p)->CheckDepthStencilMatch(c.arg(1),D3DDEVTYPE(c.arg(2)),D3DFORMAT(c.arg(3)),D3DFORMAT(c.arg(4)),D3DFORMAT(c.arg(5))));d3d9_trace(c,h.route_trace,*depth_traces,[&]{return d3d9_depth_match_trace(c.arg(1),c.arg(2),c.arg(3),c.arg(4),c.arg(5),hr);});return hr;});};
    check_multisample("IDirect3D9");check_multisample("IDirect3D9Ex");
    method("IDirect3D9",14,4,[d3d9](Proxy& p,Cpu& c)->uint32_t {D3DCAPS9 x{};HRESULT hr=d3d9(p)->GetDeviceCaps(c.arg(1),D3DDEVTYPE(c.arg(2)),&x);if(SUCCEEDED(hr))c.mem.write_bytes(c.arg(3),&x,sizeof(x));return uint32_t(hr);});
    method("IDirect3D9Ex",14,4,[d3d9](Proxy& p,Cpu& c)->uint32_t {D3DCAPS9 x{};HRESULT hr=d3d9(p)->GetDeviceCaps(c.arg(1),D3DDEVTYPE(c.arg(2)),&x);if(SUCCEEDED(hr))c.mem.write_bytes(c.arg(3),&x,sizeof(x));return uint32_t(hr);});
    // GetAdapterMonitor: the host HMONITOR is never truncated, it becomes the guest's one virtual monitor (or 0 for NULL).
    method("IDirect3D9",15,2,[d3d9,&h,monitor_traces](Proxy& p,Cpu& c)->uint32_t {uint32_t adapter=c.arg(1);uint32_t handle=d3d9_adapter_monitor_handle(d3d9(p)->GetAdapterMonitor(adapter)!=nullptr,adapter,d3d9(p)->GetAdapterCount());d3d9_trace(c,h.route_trace,*monitor_traces,[&]{return d3d9_monitor_trace(adapter,handle);});return handle;});
    method("IDirect3D9Ex",15,2,[d3d9,&h,monitor_traces](Proxy& p,Cpu& c)->uint32_t {uint32_t adapter=c.arg(1);uint32_t handle=d3d9_adapter_monitor_handle(d3d9(p)->GetAdapterMonitor(adapter)!=nullptr,adapter,d3d9(p)->GetAdapterCount());d3d9_trace(c,h.route_trace,*monitor_traces,[&]{return d3d9_monitor_trace(adapter,handle);});return handle;});
    // IDirect3D9Ex slots 17..21: the mode and LUID queries, and CreateDeviceEx at slot 20.
    auto d3d9ex=[](Proxy& p)->IDirect3D9Ex* { return static_cast<IDirect3D9Ex*>(p.host); };
    method("IDirect3D9Ex",17,3,[d3d9ex](Proxy& p,Cpu& c)->uint32_t {D3DDISPLAYMODEFILTER filter{};const D3DDISPLAYMODEFILTER* fp=nullptr;if(c.arg(2)){filter=d3d9_read_struct<D3DDISPLAYMODEFILTER>(c,c.arg(2));fp=&filter;}return d3d9ex(p)->GetAdapterModeCountEx(c.arg(1),fp);});
    method("IDirect3D9Ex",18,5,[d3d9ex](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(4))return E_POINTER;D3DDISPLAYMODEFILTER filter{};const D3DDISPLAYMODEFILTER* fp=nullptr;if(c.arg(2)){filter=d3d9_read_struct<D3DDISPLAYMODEFILTER>(c,c.arg(2));fp=&filter;}D3DDISPLAYMODEEX mode=d3d9_read_struct<D3DDISPLAYMODEEX>(c,c.arg(4));mode.Size=UINT(sizeof(mode));HRESULT hr=d3d9ex(p)->EnumAdapterModesEx(c.arg(1),fp,c.arg(3),&mode);if(SUCCEEDED(hr))c.mem.write_bytes(c.arg(4),&mode,sizeof(mode));return uint32_t(hr);});
    method("IDirect3D9Ex",19,4,[d3d9ex](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(2))return E_POINTER;D3DDISPLAYMODEEX mode=d3d9_read_struct<D3DDISPLAYMODEEX>(c,c.arg(2));mode.Size=UINT(sizeof(mode));D3DDISPLAYROTATION rotation=D3DDISPLAYROTATION_IDENTITY;HRESULT hr=d3d9ex(p)->GetAdapterDisplayModeEx(c.arg(1),&mode,c.arg(3)?&rotation:nullptr);if(SUCCEEDED(hr)){c.mem.write_bytes(c.arg(2),&mode,sizeof(mode));if(c.arg(3))c.mem.w32(c.arg(3),uint32_t(rotation));}return uint32_t(hr);});
    method("IDirect3D9Ex",20,8,[d3d9ex,&s,&h,device_traces](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(7))return E_POINTER;c.mem.w32(c.arg(7),0);D3DPRESENT_PARAMETERS pp{};if(FAILED(d3d9_present_parameters(h,c,c.arg(5),pp)))return E_POINTER;D3DDISPLAYMODEEX mode{};D3DDISPLAYMODEEX* mode_ptr=nullptr;if(c.arg(6)){mode=d3d9_read_struct<D3DDISPLAYMODEEX>(c,c.arg(6));if(mode.Size!=UINT(sizeof(mode)))return D3DERR_INVALIDCALL;mode_ptr=&mode;}HWND focus=reinterpret_cast<HWND>(h.d3d9_window?h.d3d9_window(c.arg(3)):0);IDirect3DDevice9Ex* object=nullptr;const D3DPRESENT_PARAMETERS requested=pp;HRESULT hr=d3d9ex(p)->CreateDeviceEx(c.arg(1),D3DDEVTYPE(c.arg(2)),focus,c.arg(4),&pp,mode_ptr,&object);d3d9_write_present_parameters(c,c.arg(5),pp);d3d9_trace(c,h.route_trace,*device_traces,[&]{return d3d9_create_device_trace(true,c.arg(1),c.arg(2),c.arg(3),c.arg(4),uint32_t(requested.BackBufferWidth),uint32_t(requested.BackBufferHeight),uint32_t(requested.BackBufferFormat),requested.BackBufferCount,uint32_t(requested.MultiSampleType),uint32_t(requested.SwapEffect),uint32_t(requested.Windowed),uint32_t(requested.EnableAutoDepthStencil),uint32_t(requested.AutoDepthStencilFormat),requested.Flags,requested.FullScreen_RefreshRateInHz,uint32_t(requested.PresentationInterval),uint32_t(hr));});if(SUCCEEDED(hr)&&object){object->AddRef();s.d3d9_focus_windows[object]={c.arg(3),[object](){object->Release();}};uint32_t guest=d3d9_wrap(s,c,"IDirect3DDevice9Ex",object);s.by_guest(guest).d3d9_focus_window=c.arg(3);c.mem.w32(c.arg(7),guest);}return uint32_t(hr);});
    method("IDirect3D9Ex",21,3,[d3d9ex](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(2))return E_POINTER;LUID luid{};HRESULT hr=d3d9ex(p)->GetAdapterLUID(c.arg(1),&luid);if(SUCCEEDED(hr))c.mem.write_bytes(c.arg(2),&luid,sizeof(luid));return uint32_t(hr);});
    auto create_device=[&](const char* iface) { method(iface,16,7,[d3d9,&s,&h,device_traces](Proxy& p,Cpu& c)->uint32_t {
        if(!c.arg(6))return E_POINTER;
        D3DPRESENT_PARAMETERS pp{};if(FAILED(d3d9_present_parameters(h,c,c.arg(5),pp)))return E_POINTER;
        const D3DPRESENT_PARAMETERS requested=pp;
        IDirect3DDevice9* object=nullptr;HWND focus=reinterpret_cast<HWND>(h.d3d9_window?h.d3d9_window(c.arg(3)):0);HRESULT hr=d3d9(p)->CreateDevice(c.arg(1),D3DDEVTYPE(c.arg(2)),focus,c.arg(4),&pp,&object);
        d3d9_write_present_parameters(c,c.arg(5),pp);
        d3d9_trace(c,h.route_trace,*device_traces,[&]{return d3d9_create_device_trace(false,c.arg(1),c.arg(2),c.arg(3),c.arg(4),uint32_t(requested.BackBufferWidth),uint32_t(requested.BackBufferHeight),uint32_t(requested.BackBufferFormat),requested.BackBufferCount,uint32_t(requested.MultiSampleType),uint32_t(requested.SwapEffect),uint32_t(requested.Windowed),uint32_t(requested.EnableAutoDepthStencil),uint32_t(requested.AutoDepthStencilFormat),requested.Flags,requested.FullScreen_RefreshRateInHz,uint32_t(requested.PresentationInterval),uint32_t(hr));});
        if(SUCCEEDED(hr)&&object){object->AddRef();s.d3d9_focus_windows[object]={c.arg(3),[object](){object->Release();}};uint32_t guest=d3d9_wrap(s,c,"IDirect3DDevice9",object);s.by_guest(guest).d3d9_focus_window=c.arg(3);c.mem.w32(c.arg(6),guest);}else if(c.arg(6))c.mem.w32(c.arg(6),0);
        return uint32_t(hr);
    });};
    create_device("IDirect3D9");create_device("IDirect3D9Ex");

    // IDirect3DDevice9 methods. Slots follow the order in d3d9.h; argc counts
    // x86 stdcall DWORD slots, including both halves of any 64-bit by-value arg.
    // IDirect3DDevice9Ex inherits every base slot, so the whole list is registered once per interface.
    auto device_methods=[&](const char* iface){
    method(iface,4,1,[dev](Proxy& p,Cpu&){return dev(p)->GetAvailableTextureMem();});
    method(iface,5,1,[dev](Proxy& p,Cpu&){return uint32_t(dev(p)->EvictManagedResources());});
    method(iface,6,2,[dev,&s,&h](Proxy& p,Cpu& c)->uint32_t {if(h.route_trace)h.route_trace("D3D9 Device GetDirect3D");if(!c.arg(1))return E_POINTER;IDirect3D9* x=nullptr;HRESULT hr=dev(p)->GetDirect3D(&x);if(SUCCEEDED(hr))c.mem.w32(c.arg(1),d3d9_wrap(s,c,"IDirect3D9",x));else c.mem.w32(c.arg(1),0);return uint32_t(hr);});
    method(iface,7,2,[dev,&h](Proxy& p,Cpu& c)->uint32_t {if(h.route_trace)h.route_trace("D3D9 Device GetDeviceCaps");if(!c.arg(1))return E_POINTER;D3DCAPS9 x{};HRESULT hr=dev(p)->GetDeviceCaps(&x);if(SUCCEEDED(hr))c.mem.write_bytes(c.arg(1),&x,sizeof(x));return uint32_t(hr);});
    method(iface,8,3,[dev,&h](Proxy& p,Cpu& c)->uint32_t {if(h.route_trace)h.route_trace("D3D9 Device GetDisplayMode");if(!c.arg(2))return E_POINTER;D3DDISPLAYMODE x{};HRESULT hr=dev(p)->GetDisplayMode(c.arg(1),&x);if(SUCCEEDED(hr))c.mem.write_bytes(c.arg(2),&x,sizeof(x));return uint32_t(hr);});
    method(iface,9,2,[dev,&h](Proxy& p,Cpu& c)->uint32_t {if(h.route_trace)h.route_trace("D3D9 Device GetCreationParameters");if(!c.arg(1))return E_POINTER;D3DDEVICE_CREATION_PARAMETERS x{};HRESULT hr=dev(p)->GetCreationParameters(&x);if(SUCCEEDED(hr)){uint32_t a=c.arg(1);c.mem.w32(a,x.AdapterOrdinal);c.mem.w32(a+4,uint32_t(x.DeviceType));c.mem.w32(a+8,p.d3d9_focus_window);c.mem.w32(a+12,x.BehaviorFlags);}return uint32_t(hr);});
    method(iface,10,4,[dev,&s](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(3))return E_POINTER;auto* bitmap=static_cast<IDirect3DSurface9*>(s.by_guest(c.arg(3)).host);return uint32_t(dev(p)->SetCursorProperties(c.arg(1),c.arg(2),bitmap));});
    method(iface,11,4,[dev](Proxy& p,Cpu& c)->uint32_t {dev(p)->SetCursorPosition(int32_t(c.arg(1)),int32_t(c.arg(2)),c.arg(3));return 0;});
    method(iface,12,2,[dev](Proxy& p,Cpu& c){return uint32_t(dev(p)->ShowCursor(c.arg(1)!=0));});
    method(iface,14,3,[dev,&s](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(2))return E_POINTER;IDirect3DSwapChain9* x=nullptr;HRESULT hr=dev(p)->GetSwapChain(c.arg(1),&x);if(SUCCEEDED(hr))c.mem.w32(c.arg(2),d3d9_wrap(s,c,"IDirect3DSwapChain9",x));else c.mem.w32(c.arg(2),0);return uint32_t(hr);});
    method(iface,15,1,[dev](Proxy& p,Cpu&){return dev(p)->GetNumberOfSwapChains();});
    method(iface,21,4,[dev](Proxy& p,Cpu& c){D3DGAMMARAMP ramp{};if(c.arg(3)){auto b=c.mem.read_bytes(c.arg(3),sizeof(ramp));memcpy(&ramp,b.data(),sizeof(ramp));}dev(p)->SetGammaRamp(c.arg(1),c.arg(2),c.arg(3)?&ramp:nullptr);return 0u;});
    method(iface,22,3,[dev](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(2))return E_POINTER;D3DGAMMARAMP ramp{};dev(p)->GetGammaRamp(c.arg(1),&ramp);c.mem.write_bytes(c.arg(2),&ramp,sizeof(ramp));return 0;});
    method(iface,23,9,[dev,&s,&h](Proxy& p,Cpu& c)->uint32_t {if(h.route_trace)h.route_trace("D3D9 Device CreateTexture out=0x"+std::to_string(c.arg(7))+" format=0x"+std::to_string(c.arg(5)));if(!c.arg(7))return E_POINTER;IDirect3DTexture9* x=nullptr;HRESULT hr=dev(p)->CreateTexture(c.arg(1),c.arg(2),c.arg(3),c.arg(4),D3DFORMAT(c.arg(5)),D3DPOOL(c.arg(6)),&x,nullptr);if(h.route_trace)h.route_trace("D3D9 Device CreateTexture hr=0x"+std::to_string(uint32_t(hr)));if(SUCCEEDED(hr))c.mem.w32(c.arg(7),d3d9_wrap(s,c,"IDirect3DTexture9",x));else c.mem.w32(c.arg(7),0);return uint32_t(hr);});
    method(iface,25,8,[dev,&s](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(6))return E_POINTER;IDirect3DCubeTexture9* x=nullptr;HRESULT hr=dev(p)->CreateCubeTexture(c.arg(1),c.arg(2),c.arg(3),D3DFORMAT(c.arg(4)),D3DPOOL(c.arg(5)),&x,nullptr);if(SUCCEEDED(hr))c.mem.w32(c.arg(6),d3d9_wrap(s,c,"IDirect3DCubeTexture9",x));else c.mem.w32(c.arg(6),0);return uint32_t(hr);});
    method(iface,27,7,[dev,&s](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(5))return E_POINTER;IDirect3DIndexBuffer9* x=nullptr;HRESULT hr=dev(p)->CreateIndexBuffer(c.arg(1),c.arg(2),D3DFORMAT(c.arg(3)),D3DPOOL(c.arg(4)),&x,nullptr);if(SUCCEEDED(hr))c.mem.w32(c.arg(5),d3d9_wrap(s,c,"IDirect3DIndexBuffer9",x));else c.mem.w32(c.arg(5),0);return uint32_t(hr);});
    method(iface,28,9,[dev,&s](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(7))return E_POINTER;IDirect3DSurface9* x=nullptr;HRESULT hr=dev(p)->CreateRenderTarget(c.arg(1),c.arg(2),D3DFORMAT(c.arg(3)),D3DMULTISAMPLE_TYPE(c.arg(4)),c.arg(5),c.arg(6),&x,nullptr);if(SUCCEEDED(hr))c.mem.w32(c.arg(7),d3d9_wrap(s,c,"IDirect3DSurface9",x));else c.mem.w32(c.arg(7),0);return uint32_t(hr);});
    method(iface,29,9,[dev,&s](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(7))return E_POINTER;IDirect3DSurface9* x=nullptr;HRESULT hr=dev(p)->CreateDepthStencilSurface(c.arg(1),c.arg(2),D3DFORMAT(c.arg(3)),D3DMULTISAMPLE_TYPE(c.arg(4)),c.arg(5),c.arg(6),&x,nullptr);if(SUCCEEDED(hr))c.mem.w32(c.arg(7),d3d9_wrap(s,c,"IDirect3DSurface9",x));else c.mem.w32(c.arg(7),0);return uint32_t(hr);});
    method(iface,30,5,[dev,&s](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(1)||!c.arg(3))return E_POINTER;auto* src=static_cast<IDirect3DSurface9*>(s.by_guest(c.arg(1)).host);auto* dst=static_cast<IDirect3DSurface9*>(s.by_guest(c.arg(3)).host);RECT rect{};RECT* rp=nullptr;POINT point{};POINT* pp=nullptr;if(c.arg(2)){rect=d3d9_read_struct<RECT>(c,c.arg(2));rp=&rect;}if(c.arg(4)){point=d3d9_read_struct<POINT>(c,c.arg(4));pp=&point;}return uint32_t(dev(p)->UpdateSurface(src,rp,dst,pp));});
    method(iface,31,3,[dev,&s](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(1)||!c.arg(2))return E_POINTER;return uint32_t(dev(p)->UpdateTexture(static_cast<IDirect3DBaseTexture9*>(s.by_guest(c.arg(1)).host),static_cast<IDirect3DBaseTexture9*>(s.by_guest(c.arg(2)).host)));});
    method(iface,34,6,[dev,&s](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(1)||!c.arg(3))return E_POINTER;RECT a{},b{};RECT* ap=nullptr;RECT* bp=nullptr;if(c.arg(2)){a=d3d9_read_struct<RECT>(c,c.arg(2));ap=&a;}if(c.arg(4)){b=d3d9_read_struct<RECT>(c,c.arg(4));bp=&b;}return uint32_t(dev(p)->StretchRect(static_cast<IDirect3DSurface9*>(s.by_guest(c.arg(1)).host),ap,static_cast<IDirect3DSurface9*>(s.by_guest(c.arg(3)).host),bp,D3DTEXTUREFILTERTYPE(c.arg(5))));});
    method(iface,35,4,[dev,&s](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(1))return E_POINTER;RECT r{},*rp=nullptr;if(c.arg(2)){r=d3d9_read_struct<RECT>(c,c.arg(2));rp=&r;}return uint32_t(dev(p)->ColorFill(static_cast<IDirect3DSurface9*>(s.by_guest(c.arg(1)).host),rp,D3DCOLOR(c.arg(3))));});
    method(iface,37,3,[dev,&s](Proxy& p,Cpu& c)->uint32_t {if(c.arg(2)==0)return uint32_t(dev(p)->SetRenderTarget(c.arg(1),nullptr));return uint32_t(dev(p)->SetRenderTarget(c.arg(1),static_cast<IDirect3DSurface9*>(s.by_guest(c.arg(2)).host)));});
    method(iface,38,3,[dev,&s](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(2))return E_POINTER;IDirect3DSurface9* x=nullptr;HRESULT hr=dev(p)->GetRenderTarget(c.arg(1),&x);if(SUCCEEDED(hr))c.mem.w32(c.arg(2),d3d9_wrap(s,c,"IDirect3DSurface9",x));else c.mem.w32(c.arg(2),0);return uint32_t(hr);});
    method(iface,39,2,[dev,&s](Proxy& p,Cpu& c)->uint32_t {auto* x=c.arg(1)?static_cast<IDirect3DSurface9*>(s.by_guest(c.arg(1)).host):nullptr;return uint32_t(dev(p)->SetDepthStencilSurface(x));});
    method(iface,40,2,[dev,&s](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(1))return E_POINTER;IDirect3DSurface9* x=nullptr;HRESULT hr=dev(p)->GetDepthStencilSurface(&x);if(SUCCEEDED(hr))c.mem.w32(c.arg(1),d3d9_wrap(s,c,"IDirect3DSurface9",x));else c.mem.w32(c.arg(1),0);return uint32_t(hr);});
    method(iface,45,3,[dev](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(2))return E_POINTER;D3DMATRIX x{};HRESULT hr=dev(p)->GetTransform(D3DTRANSFORMSTATETYPE(c.arg(1)),&x);if(SUCCEEDED(hr))c.mem.write_bytes(c.arg(2),&x,sizeof(x));return uint32_t(hr);});
    method(iface,46,3,[dev](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(2))return E_POINTER;D3DMATRIX x=d3d9_read_struct<D3DMATRIX>(c,c.arg(2));return uint32_t(dev(p)->MultiplyTransform(D3DTRANSFORMSTATETYPE(c.arg(1)),&x));});
    method(iface,48,2,[dev](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(1))return E_POINTER;D3DVIEWPORT9 x{};HRESULT hr=dev(p)->GetViewport(&x);if(SUCCEEDED(hr))c.mem.write_bytes(c.arg(1),&x,sizeof(x));return uint32_t(hr);});
    method(iface,49,2,[dev](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(1))return E_POINTER;D3DMATERIAL9 x=d3d9_read_struct<D3DMATERIAL9>(c,c.arg(1));return uint32_t(dev(p)->SetMaterial(&x));});
    method(iface,50,2,[dev](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(1))return E_POINTER;D3DMATERIAL9 x{};HRESULT hr=dev(p)->GetMaterial(&x);if(SUCCEEDED(hr))c.mem.write_bytes(c.arg(1),&x,sizeof(x));return uint32_t(hr);});
    method(iface,51,3,[dev](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(2))return E_POINTER;D3DLIGHT9 x=d3d9_read_struct<D3DLIGHT9>(c,c.arg(2));return uint32_t(dev(p)->SetLight(c.arg(1),&x));});
    method(iface,52,3,[dev](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(2))return E_POINTER;D3DLIGHT9 x{};HRESULT hr=dev(p)->GetLight(c.arg(1),&x);if(SUCCEEDED(hr))c.mem.write_bytes(c.arg(2),&x,sizeof(x));return uint32_t(hr);});
    method(iface,53,3,[dev](Proxy& p,Cpu& c){return uint32_t(dev(p)->LightEnable(c.arg(1),c.arg(2)));});
    method(iface,54,3,[dev](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(2))return E_POINTER;BOOL x=FALSE;HRESULT hr=dev(p)->GetLightEnable(c.arg(1),&x);if(SUCCEEDED(hr))c.mem.w32(c.arg(2),x);return uint32_t(hr);});
    method(iface,55,3,[dev](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(2))return E_POINTER;auto b=c.mem.read_bytes(c.arg(2),16);float plane[4]{};memcpy(plane,b.data(),sizeof(plane));return uint32_t(dev(p)->SetClipPlane(c.arg(1),plane));});
    method(iface,56,3,[dev](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(2))return E_POINTER;float plane[4]{};HRESULT hr=dev(p)->GetClipPlane(c.arg(1),plane);if(SUCCEEDED(hr))c.mem.write_bytes(c.arg(2),plane,sizeof(plane));return uint32_t(hr);});
    method(iface,58,3,[dev](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(2))return E_POINTER;DWORD x=0;HRESULT hr=dev(p)->GetRenderState(D3DRENDERSTATETYPE(c.arg(1)),&x);if(SUCCEEDED(hr))c.mem.w32(c.arg(2),x);return uint32_t(hr);});
    method(iface,59,3,[dev,&s](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(2))return E_POINTER;IDirect3DStateBlock9* x=nullptr;HRESULT hr=dev(p)->CreateStateBlock(D3DSTATEBLOCKTYPE(c.arg(1)),&x);if(SUCCEEDED(hr))c.mem.w32(c.arg(2),d3d9_wrap(s,c,"IDirect3DStateBlock9",x));else c.mem.w32(c.arg(2),0);return uint32_t(hr);});
    method(iface,60,1,[dev](Proxy& p,Cpu&){return uint32_t(dev(p)->BeginStateBlock());});
    method(iface,61,2,[dev,&s](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(1))return E_POINTER;IDirect3DStateBlock9* x=nullptr;HRESULT hr=dev(p)->EndStateBlock(&x);if(SUCCEEDED(hr))c.mem.w32(c.arg(1),d3d9_wrap(s,c,"IDirect3DStateBlock9",x));else c.mem.w32(c.arg(1),0);return uint32_t(hr);});
    method(iface,64,3,[dev,&s](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(2))return E_POINTER;IDirect3DBaseTexture9* x=nullptr;HRESULT hr=dev(p)->GetTexture(c.arg(1),&x);if(SUCCEEDED(hr)){const char* iface=x&&x->GetType()==D3DRTYPE_CUBETEXTURE?"IDirect3DCubeTexture9":"IDirect3DTexture9";c.mem.w32(c.arg(2),x?d3d9_wrap(s,c,iface,x):0);}else c.mem.w32(c.arg(2),0);return uint32_t(hr);});
    method(iface,65,3,[dev,&s](Proxy& p,Cpu& c)->uint32_t {auto* x=c.arg(2)?static_cast<IDirect3DBaseTexture9*>(s.by_guest(c.arg(2)).host):nullptr;return uint32_t(dev(p)->SetTexture(c.arg(1),x));});
    method(iface,66,4,[dev](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(3))return E_POINTER;DWORD x=0;HRESULT hr=dev(p)->GetTextureStageState(c.arg(1),D3DTEXTURESTAGESTATETYPE(c.arg(2)),&x);if(SUCCEEDED(hr))c.mem.w32(c.arg(3),x);return uint32_t(hr);});
    method(iface,67,4,[dev](Proxy& p,Cpu& c){return uint32_t(dev(p)->SetTextureStageState(c.arg(1),D3DTEXTURESTAGESTATETYPE(c.arg(2)),c.arg(3)));});
    method(iface,68,4,[dev](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(3))return E_POINTER;DWORD x=0;HRESULT hr=dev(p)->GetSamplerState(c.arg(1),D3DSAMPLERSTATETYPE(c.arg(2)),&x);if(SUCCEEDED(hr))c.mem.w32(c.arg(3),x);return uint32_t(hr);});
    method(iface,69,4,[dev](Proxy& p,Cpu& c){return uint32_t(dev(p)->SetSamplerState(c.arg(1),D3DSAMPLERSTATETYPE(c.arg(2)),c.arg(3)));});
    method(iface,70,2,[dev](Proxy& p,Cpu& c)->uint32_t {DWORD passes=0;HRESULT hr=dev(p)->ValidateDevice(c.arg(1)?&passes:nullptr);if(SUCCEEDED(hr)&&c.arg(1))c.mem.w32(c.arg(1),passes);return uint32_t(hr);});
    method(iface,75,2,[dev](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(1))return E_POINTER;RECT x=d3d9_read_struct<RECT>(c,c.arg(1));return uint32_t(dev(p)->SetScissorRect(&x));});
    method(iface,76,2,[dev](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(1))return E_POINTER;RECT x{};HRESULT hr=dev(p)->GetScissorRect(&x);if(SUCCEEDED(hr))c.mem.write_bytes(c.arg(1),&x,sizeof(x));return uint32_t(hr);});
    method(iface,77,2,[dev](Proxy& p,Cpu& c){return uint32_t(dev(p)->SetSoftwareVertexProcessing(c.arg(1)!=0));});
    method(iface,78,1,[dev](Proxy& p,Cpu&){return uint32_t(dev(p)->GetSoftwareVertexProcessing());});
    method(iface,79,2,[dev](Proxy& p,Cpu& c){return uint32_t(dev(p)->SetNPatchMode(d3d9_float_slot(c,1)));});
    method(iface,82,7,[dev](Proxy& p,Cpu& c){return uint32_t(dev(p)->DrawIndexedPrimitive(D3DPRIMITIVETYPE(c.arg(1)),int32_t(c.arg(2)),c.arg(3),c.arg(4),c.arg(5),c.arg(6)));});
    method(iface,84,9,[dev](Proxy& p,Cpu& c)->uint32_t {uint32_t pc=c.arg(4),format=c.arg(6),stride=c.arg(8);uint64_t indices=d3d9_up_index_count(D3DPRIMITIVETYPE(c.arg(1)),pc);uint64_t index_bytes=indices*(format==D3DFMT_INDEX16?2:format==D3DFMT_INDEX32?4:0),vertex_bytes=(uint64_t(c.arg(2))+c.arg(3))*stride;if(!stride||!index_bytes||index_bytes>D3D9_GUEST_SIZE||vertex_bytes>D3D9_GUEST_SIZE)return D3DERR_INVALIDCALL;auto ib=c.mem.read_bytes(c.arg(5),uint32_t(index_bytes));auto vb=c.mem.read_bytes(c.arg(7),uint32_t(vertex_bytes));return uint32_t(dev(p)->DrawIndexedPrimitiveUP(D3DPRIMITIVETYPE(c.arg(1)),c.arg(2),c.arg(3),pc,ib.data(),D3DFORMAT(format),vb.data(),stride));});
    method(iface,86,3,[dev,&s](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(1)||!c.arg(2))return E_POINTER;std::vector<D3DVERTEXELEMENT9> elements;for(unsigned i=0;i<65;++i){auto x=d3d9_read_struct<D3DVERTEXELEMENT9>(c,c.arg(1)+i*sizeof(D3DVERTEXELEMENT9));elements.push_back(x);if(x.Stream==0xFF)break;}if(elements.empty()||elements.back().Stream!=0xFF)return D3DERR_INVALIDCALL;IDirect3DVertexDeclaration9* x=nullptr;HRESULT hr=dev(p)->CreateVertexDeclaration(elements.data(),&x);if(SUCCEEDED(hr))c.mem.w32(c.arg(2),d3d9_wrap(s,c,"IDirect3DVertexDeclaration9",x));else c.mem.w32(c.arg(2),0);return uint32_t(hr);});
    method(iface,87,2,[dev,&s](Proxy& p,Cpu& c)->uint32_t {auto* x=c.arg(1)?static_cast<IDirect3DVertexDeclaration9*>(s.by_guest(c.arg(1)).host):nullptr;return uint32_t(dev(p)->SetVertexDeclaration(x));});
    method(iface,88,2,[dev,&s](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(1))return E_POINTER;IDirect3DVertexDeclaration9* x=nullptr;HRESULT hr=dev(p)->GetVertexDeclaration(&x);if(SUCCEEDED(hr))c.mem.w32(c.arg(1),d3d9_wrap(s,c,"IDirect3DVertexDeclaration9",x));else c.mem.w32(c.arg(1),0);return uint32_t(hr);});
    method(iface,90,2,[dev](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(1))return E_POINTER;DWORD x=0;HRESULT hr=dev(p)->GetFVF(&x);if(SUCCEEDED(hr))c.mem.w32(c.arg(1),x);return uint32_t(hr);});
    method(iface,93,2,[dev,&s](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(1))return E_POINTER;IDirect3DVertexShader9* x=nullptr;HRESULT hr=dev(p)->GetVertexShader(&x);if(SUCCEEDED(hr))c.mem.w32(c.arg(1),d3d9_wrap(s,c,"IDirect3DVertexShader9",x));else c.mem.w32(c.arg(1),0);return uint32_t(hr);});
    method(iface,95,4,[dev](Proxy& p,Cpu& c)->uint32_t {uint32_t n=c.arg(3);if(n>256)return D3DERR_INVALIDCALL;if(!c.arg(2))return E_POINTER;std::vector<float> b(std::max<uint32_t>(n,1)*4);HRESULT hr=dev(p)->GetVertexShaderConstantF(c.arg(1),b.data(),n);if(SUCCEEDED(hr)&&n)c.mem.write_bytes(c.arg(2),b.data(),n*16);return uint32_t(hr);});
    method(iface,96,4,[dev](Proxy& p,Cpu& c)->uint32_t {uint32_t n=c.arg(3);if(n>256)return D3DERR_INVALIDCALL;auto b=c.mem.read_bytes(c.arg(2),n*16);return uint32_t(dev(p)->SetVertexShaderConstantI(c.arg(1),reinterpret_cast<const int*>(b.data()),n));});
    method(iface,97,4,[dev](Proxy& p,Cpu& c)->uint32_t {uint32_t n=c.arg(3);if(n>256)return D3DERR_INVALIDCALL;if(!c.arg(2))return E_POINTER;std::vector<int> b(std::max<uint32_t>(n,1)*4);HRESULT hr=dev(p)->GetVertexShaderConstantI(c.arg(1),b.data(),n);if(SUCCEEDED(hr)&&n)c.mem.write_bytes(c.arg(2),b.data(),n*16);return uint32_t(hr);});
    method(iface,98,4,[dev](Proxy& p,Cpu& c)->uint32_t {uint32_t n=c.arg(3);if(n>256)return D3DERR_INVALIDCALL;auto b=c.mem.read_bytes(c.arg(2),n*4);return uint32_t(dev(p)->SetVertexShaderConstantB(c.arg(1),reinterpret_cast<const BOOL*>(b.data()),n));});
    method(iface,99,4,[dev](Proxy& p,Cpu& c)->uint32_t {uint32_t n=c.arg(3);if(n>256)return D3DERR_INVALIDCALL;if(!c.arg(2))return E_POINTER;std::vector<BOOL> b(std::max<uint32_t>(n,1));HRESULT hr=dev(p)->GetVertexShaderConstantB(c.arg(1),b.data(),n);if(SUCCEEDED(hr)&&n)c.mem.write_bytes(c.arg(2),b.data(),n*4);return uint32_t(hr);});
    method(iface,101,5,[dev,&s](Proxy& p,Cpu& c)->uint32_t {IDirect3DVertexBuffer9* x=nullptr;UINT offset=0,stride=0;HRESULT hr=dev(p)->GetStreamSource(c.arg(1),c.arg(2)?&x:nullptr,c.arg(3)?&offset:nullptr,c.arg(4)?&stride:nullptr);if(SUCCEEDED(hr)){if(c.arg(2))c.mem.w32(c.arg(2),d3d9_wrap(s,c,"IDirect3DVertexBuffer9",x));if(c.arg(3))c.mem.w32(c.arg(3),offset);if(c.arg(4))c.mem.w32(c.arg(4),stride);}else{if(x)x->Release();if(c.arg(2))c.mem.w32(c.arg(2),0);}return uint32_t(hr);});
    method(iface,102,3,[dev](Proxy& p,Cpu& c){return uint32_t(dev(p)->SetStreamSourceFreq(c.arg(1),c.arg(2)));});
    method(iface,103,3,[dev](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(2))return E_POINTER;UINT x=0;HRESULT hr=dev(p)->GetStreamSourceFreq(c.arg(1),&x);if(SUCCEEDED(hr))c.mem.w32(c.arg(2),x);return uint32_t(hr);});
    method(iface,104,2,[dev,&s](Proxy& p,Cpu& c)->uint32_t {auto* x=c.arg(1)?static_cast<IDirect3DIndexBuffer9*>(s.by_guest(c.arg(1)).host):nullptr;return uint32_t(dev(p)->SetIndices(x));});
    method(iface,105,2,[dev,&s](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(1))return E_POINTER;IDirect3DIndexBuffer9* x=nullptr;HRESULT hr=dev(p)->GetIndices(&x);if(SUCCEEDED(hr))c.mem.w32(c.arg(1),d3d9_wrap(s,c,"IDirect3DIndexBuffer9",x));else c.mem.w32(c.arg(1),0);return uint32_t(hr);});
    method(iface,108,2,[dev,&s](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(1))return E_POINTER;IDirect3DPixelShader9* x=nullptr;HRESULT hr=dev(p)->GetPixelShader(&x);if(SUCCEEDED(hr))c.mem.w32(c.arg(1),d3d9_wrap(s,c,"IDirect3DPixelShader9",x));else c.mem.w32(c.arg(1),0);return uint32_t(hr);});
    method(iface,109,4,[dev](Proxy& p,Cpu& c)->uint32_t {uint32_t n=c.arg(3);if(n>256)return D3DERR_INVALIDCALL;auto b=c.mem.read_bytes(c.arg(2),n*16);return uint32_t(dev(p)->SetPixelShaderConstantF(c.arg(1),reinterpret_cast<const float*>(b.data()),n));});
    method(iface,110,4,[dev](Proxy& p,Cpu& c)->uint32_t {uint32_t n=c.arg(3);if(n>256)return D3DERR_INVALIDCALL;if(!c.arg(2))return E_POINTER;std::vector<float> b(std::max<uint32_t>(n,1)*4);HRESULT hr=dev(p)->GetPixelShaderConstantF(c.arg(1),b.data(),n);if(SUCCEEDED(hr)&&n)c.mem.write_bytes(c.arg(2),b.data(),n*16);return uint32_t(hr);});
    method(iface,111,4,[dev](Proxy& p,Cpu& c)->uint32_t {uint32_t n=c.arg(3);if(n>256)return D3DERR_INVALIDCALL;auto b=c.mem.read_bytes(c.arg(2),n*16);return uint32_t(dev(p)->SetPixelShaderConstantI(c.arg(1),reinterpret_cast<const int*>(b.data()),n));});
    method(iface,112,4,[dev](Proxy& p,Cpu& c)->uint32_t {uint32_t n=c.arg(3);if(n>256)return D3DERR_INVALIDCALL;if(!c.arg(2))return E_POINTER;std::vector<int> b(std::max<uint32_t>(n,1)*4);HRESULT hr=dev(p)->GetPixelShaderConstantI(c.arg(1),b.data(),n);if(SUCCEEDED(hr)&&n)c.mem.write_bytes(c.arg(2),b.data(),n*16);return uint32_t(hr);});
    method(iface,113,4,[dev](Proxy& p,Cpu& c)->uint32_t {uint32_t n=c.arg(3);if(n>256)return D3DERR_INVALIDCALL;auto b=c.mem.read_bytes(c.arg(2),n*4);return uint32_t(dev(p)->SetPixelShaderConstantB(c.arg(1),reinterpret_cast<const BOOL*>(b.data()),n));});
    method(iface,114,4,[dev](Proxy& p,Cpu& c)->uint32_t {uint32_t n=c.arg(3);if(n>256)return D3DERR_INVALIDCALL;if(!c.arg(2))return E_POINTER;std::vector<BOOL> b(std::max<uint32_t>(n,1));HRESULT hr=dev(p)->GetPixelShaderConstantB(c.arg(1),b.data(),n);if(SUCCEEDED(hr)&&n)c.mem.write_bytes(c.arg(2),b.data(),n*4);return uint32_t(hr);});
    method(iface,118,3,[dev,&s](Proxy& p,Cpu& c)->uint32_t {IDirect3DQuery9* x=nullptr;HRESULT hr=dev(p)->CreateQuery(D3DQUERYTYPE(c.arg(1)),c.arg(2)?&x:nullptr);if(c.arg(2)){if(SUCCEEDED(hr))c.mem.w32(c.arg(2),d3d9_wrap(s,c,"IDirect3DQuery9",x));else c.mem.w32(c.arg(2),0);}return uint32_t(hr);});
    method(iface,3,1,[dev](Proxy& p,Cpu&){return uint32_t(dev(p)->TestCooperativeLevel());});
    method(iface,16,2,[dev,&h](Proxy& p,Cpu& c)->uint32_t {D3DPRESENT_PARAMETERS pp{};if(FAILED(d3d9_present_parameters(h,c,c.arg(1),pp)))return E_POINTER;HRESULT hr=dev(p)->Reset(&pp);d3d9_write_present_parameters(c,c.arg(1),pp);return uint32_t(hr);});
    method(iface,17,5,[dev,&h](Proxy& p,Cpu& c)->uint32_t {if(c.arg(4)){d3d9_gap(h,p,c,"Present dirty-region");return D3D9_E_NOTIMPL;}RECT src{},dst{};RECT* src_ptr=nullptr;RECT* dst_ptr=nullptr;if(c.arg(1)){src=d3d9_read_struct<RECT>(c,c.arg(1));src_ptr=&src;}if(c.arg(2)){dst=d3d9_read_struct<RECT>(c,c.arg(2));dst_ptr=&dst;}HWND window=reinterpret_cast<HWND>(h.d3d9_window?h.d3d9_window(c.arg(3)):0);return uint32_t(dev(p)->Present(src_ptr,dst_ptr,window,nullptr));});
    method(iface,18,5,[dev,&s](Proxy& p,Cpu& c)->uint32_t {IDirect3DSurface9* x=nullptr;HRESULT hr=dev(p)->GetBackBuffer(c.arg(1),c.arg(2),D3DBACKBUFFER_TYPE(c.arg(3)),&x);if(SUCCEEDED(hr))c.mem.w32(c.arg(4),d3d9_wrap(s,c,"IDirect3DSurface9",x));else if(c.arg(4))c.mem.w32(c.arg(4),0);return uint32_t(hr);});
    method(iface,26,7,[dev,&s](Proxy& p,Cpu& c)->uint32_t {IDirect3DVertexBuffer9* x=nullptr;HRESULT hr=dev(p)->CreateVertexBuffer(c.arg(1),c.arg(2),c.arg(3),D3DPOOL(c.arg(4)),&x,nullptr);if(SUCCEEDED(hr))c.mem.w32(c.arg(5),d3d9_wrap(s,c,"IDirect3DVertexBuffer9",x));else if(c.arg(5))c.mem.w32(c.arg(5),0);return uint32_t(hr);});
    method(iface,32,3,[dev,&s](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(1)||!c.arg(2))return E_POINTER;auto& src=s.by_guest(c.arg(1));auto& dst=s.by_guest(c.arg(2));return uint32_t(dev(p)->GetRenderTargetData(static_cast<IDirect3DSurface9*>(src.host),static_cast<IDirect3DSurface9*>(dst.host)));});
    method(iface,36,7,[dev,&s](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(5))return E_POINTER;IDirect3DSurface9* x=nullptr;HRESULT hr=dev(p)->CreateOffscreenPlainSurface(c.arg(1),c.arg(2),D3DFORMAT(c.arg(3)),D3DPOOL(c.arg(4)),&x,nullptr);if(SUCCEEDED(hr))c.mem.w32(c.arg(5),d3d9_wrap(s,c,"IDirect3DSurface9",x));else c.mem.w32(c.arg(5),0);return uint32_t(hr);});
    method(iface,41,1,[dev](Proxy& p,Cpu&){return uint32_t(dev(p)->BeginScene());});
    method(iface,42,1,[dev](Proxy& p,Cpu&){return uint32_t(dev(p)->EndScene());});
    method(iface,43,7,[dev](Proxy& p,Cpu& c)->uint32_t {uint32_t count=c.arg(1);if(count>4096)return D3DERR_INVALIDCALL;std::vector<D3DRECT> rects(count);if(count){auto bytes=c.mem.read_bytes(c.arg(2),count*sizeof(D3DRECT));memcpy(rects.data(),bytes.data(),bytes.size());}uint32_t zbits=c.arg(5);float z;memcpy(&z,&zbits,sizeof(z));return uint32_t(dev(p)->Clear(count,rects.empty()?nullptr:rects.data(),c.arg(3),D3DCOLOR(c.arg(4)),z,c.arg(6)));});
    method(iface,44,3,[dev](Proxy& p,Cpu& c)->uint32_t {D3DMATRIX m=d3d9_read_struct<D3DMATRIX>(c,c.arg(2));return uint32_t(dev(p)->SetTransform(D3DTRANSFORMSTATETYPE(c.arg(1)),&m));});
    method(iface,47,2,[dev](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(1))return E_POINTER;D3DVIEWPORT9 v=d3d9_read_struct<D3DVIEWPORT9>(c,c.arg(1));return uint32_t(dev(p)->SetViewport(&v));});
    method(iface,57,3,[dev](Proxy& p,Cpu& c){return uint32_t(dev(p)->SetRenderState(D3DRENDERSTATETYPE(c.arg(1)),c.arg(2)));});
    method(iface,81,4,[dev](Proxy& p,Cpu& c){return uint32_t(dev(p)->DrawPrimitive(D3DPRIMITIVETYPE(c.arg(1)),c.arg(2),c.arg(3)));});
    method(iface,83,5,[dev](Proxy& p,Cpu& c)->uint32_t {uint32_t primitive_count=c.arg(2),stride=c.arg(4);uint64_t vertices=primitive_count;if(c.arg(1)==D3DPT_TRIANGLELIST)vertices*=3;else if(c.arg(1)==D3DPT_TRIANGLESTRIP||c.arg(1)==D3DPT_TRIANGLEFAN)vertices+=2;else if(c.arg(1)==D3DPT_LINELIST)vertices*=2;else if(c.arg(1)==D3DPT_LINESTRIP)vertices+=1;uint64_t bytes=vertices*stride;if(!stride||bytes>D3D9_GUEST_SIZE)return D3DERR_INVALIDCALL;auto data=c.mem.read_bytes(c.arg(3),uint32_t(bytes));return uint32_t(dev(p)->DrawPrimitiveUP(D3DPRIMITIVETYPE(c.arg(1)),primitive_count,data.data(),stride));});
    method(iface,89,2,[dev](Proxy& p,Cpu& c){return uint32_t(dev(p)->SetFVF(c.arg(1)));});
    method(iface,91,3,[dev,&s](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(2))return E_POINTER;IDirect3DVertexShader9* x=nullptr;uint32_t n=d3d9_shader_bytes(c,c.arg(1));auto b=c.mem.read_bytes(c.arg(1),n);HRESULT hr=dev(p)->CreateVertexShader(reinterpret_cast<const DWORD*>(b.data()),&x);if(SUCCEEDED(hr)&&c.arg(2))c.mem.w32(c.arg(2),d3d9_wrap(s,c,"IDirect3DVertexShader9",x));return uint32_t(hr);});
    method(iface,92,2,[dev,&s](Proxy& p,Cpu& c)->uint32_t {auto* x=c.arg(1)?static_cast<IDirect3DVertexShader9*>(s.by_guest(c.arg(1)).host):nullptr;return uint32_t(dev(p)->SetVertexShader(x));});
    method(iface,94,4,[dev](Proxy& p,Cpu& c)->uint32_t {uint32_t n=c.arg(3);if(n>256)return D3DERR_INVALIDCALL;auto bits=c.mem.read_bytes(c.arg(2),n*16);return uint32_t(dev(p)->SetVertexShaderConstantF(c.arg(1),reinterpret_cast<const float*>(bits.data()),n));});
    method(iface,100,5,[dev,&s](Proxy& p,Cpu& c)->uint32_t {auto* x=c.arg(2)?static_cast<IDirect3DVertexBuffer9*>(s.by_guest(c.arg(2)).host):nullptr;return uint32_t(dev(p)->SetStreamSource(c.arg(1),x,c.arg(3),c.arg(4)));});
    method(iface,106,3,[dev,&s](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(2))return E_POINTER;IDirect3DPixelShader9* x=nullptr;uint32_t n=d3d9_shader_bytes(c,c.arg(1));auto b=c.mem.read_bytes(c.arg(1),n);HRESULT hr=dev(p)->CreatePixelShader(reinterpret_cast<const DWORD*>(b.data()),&x);if(SUCCEEDED(hr)&&c.arg(2))c.mem.w32(c.arg(2),d3d9_wrap(s,c,"IDirect3DPixelShader9",x));return uint32_t(hr);});
    method(iface,107,2,[dev,&s](Proxy& p,Cpu& c)->uint32_t {auto* x=c.arg(1)?static_cast<IDirect3DPixelShader9*>(s.by_guest(c.arg(1)).host):nullptr;return uint32_t(dev(p)->SetPixelShader(x));});
    };
    device_methods("IDirect3DDevice9");
    device_methods("IDirect3DDevice9Ex");
    // IDirect3DDevice9Ex slots 121..133. Slots 119, 120 and 125 have no bridge, so they fall to the gap stubs.
    auto devex=[](Proxy& p)->IDirect3DDevice9Ex* { return static_cast<IDirect3DDevice9Ex*>(p.host); };
    method("IDirect3DDevice9Ex",121,6,[devex,&h](Proxy& p,Cpu& c)->uint32_t {if(c.arg(4)){d3d9_gap(h,p,c,"PresentEx dirty-region");return D3D9_E_NOTIMPL;}RECT src{},dst{};RECT* src_ptr=nullptr;RECT* dst_ptr=nullptr;if(c.arg(1)){src=d3d9_read_struct<RECT>(c,c.arg(1));src_ptr=&src;}if(c.arg(2)){dst=d3d9_read_struct<RECT>(c,c.arg(2));dst_ptr=&dst;}HWND window=reinterpret_cast<HWND>(h.d3d9_window?h.d3d9_window(c.arg(3)):0);return uint32_t(devex(p)->PresentEx(src_ptr,dst_ptr,window,nullptr,c.arg(5)));});
    method("IDirect3DDevice9Ex",122,2,[devex](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(1))return E_POINTER;INT priority=0;HRESULT hr=devex(p)->GetGPUThreadPriority(&priority);if(SUCCEEDED(hr))c.mem.w32(c.arg(1),uint32_t(priority));return uint32_t(hr);});
    method("IDirect3DDevice9Ex",123,2,[devex](Proxy& p,Cpu& c)->uint32_t {return uint32_t(devex(p)->SetGPUThreadPriority(int32_t(c.arg(1))));});
    method("IDirect3DDevice9Ex",124,2,[devex](Proxy& p,Cpu& c)->uint32_t {return uint32_t(devex(p)->WaitForVBlank(c.arg(1)));});
    method("IDirect3DDevice9Ex",126,2,[devex](Proxy& p,Cpu& c)->uint32_t {return uint32_t(devex(p)->SetMaximumFrameLatency(c.arg(1)));});
    method("IDirect3DDevice9Ex",127,2,[devex](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(1))return E_POINTER;UINT latency=0;HRESULT hr=devex(p)->GetMaximumFrameLatency(&latency);if(SUCCEEDED(hr))c.mem.w32(c.arg(1),latency);return uint32_t(hr);});
    method("IDirect3DDevice9Ex",128,2,[devex,&h](Proxy& p,Cpu& c)->uint32_t {HWND window=reinterpret_cast<HWND>(h.d3d9_window?h.d3d9_window(c.arg(1)):0);return uint32_t(devex(p)->CheckDeviceState(window));});
    method("IDirect3DDevice9Ex",129,10,[devex,&s](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(7))return E_POINTER;IDirect3DSurface9* x=nullptr;HRESULT hr=devex(p)->CreateRenderTargetEx(c.arg(1),c.arg(2),D3DFORMAT(c.arg(3)),D3DMULTISAMPLE_TYPE(c.arg(4)),c.arg(5),c.arg(6),&x,nullptr,c.arg(9));if(SUCCEEDED(hr))c.mem.w32(c.arg(7),d3d9_wrap(s,c,"IDirect3DSurface9",x));else c.mem.w32(c.arg(7),0);return uint32_t(hr);});
    method("IDirect3DDevice9Ex",130,8,[devex,&s](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(5))return E_POINTER;IDirect3DSurface9* x=nullptr;HRESULT hr=devex(p)->CreateOffscreenPlainSurfaceEx(c.arg(1),c.arg(2),D3DFORMAT(c.arg(3)),D3DPOOL(c.arg(4)),&x,nullptr,c.arg(7));if(SUCCEEDED(hr))c.mem.w32(c.arg(5),d3d9_wrap(s,c,"IDirect3DSurface9",x));else c.mem.w32(c.arg(5),0);return uint32_t(hr);});
    method("IDirect3DDevice9Ex",131,10,[devex,&s](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(7))return E_POINTER;IDirect3DSurface9* x=nullptr;HRESULT hr=devex(p)->CreateDepthStencilSurfaceEx(c.arg(1),c.arg(2),D3DFORMAT(c.arg(3)),D3DMULTISAMPLE_TYPE(c.arg(4)),c.arg(5),c.arg(6),&x,nullptr,c.arg(9));if(SUCCEEDED(hr))c.mem.w32(c.arg(7),d3d9_wrap(s,c,"IDirect3DSurface9",x));else c.mem.w32(c.arg(7),0);return uint32_t(hr);});
    method("IDirect3DDevice9Ex",132,3,[devex,&h](Proxy& p,Cpu& c)->uint32_t {D3DPRESENT_PARAMETERS pp{};if(FAILED(d3d9_present_parameters(h,c,c.arg(1),pp)))return E_POINTER;D3DDISPLAYMODEEX mode{};D3DDISPLAYMODEEX* mode_ptr=nullptr;if(c.arg(2)){mode=d3d9_read_struct<D3DDISPLAYMODEEX>(c,c.arg(2));if(mode.Size!=UINT(sizeof(mode)))return D3DERR_INVALIDCALL;mode_ptr=&mode;}HRESULT hr=devex(p)->ResetEx(&pp,mode_ptr);d3d9_write_present_parameters(c,c.arg(1),pp);return uint32_t(hr);});
    method("IDirect3DDevice9Ex",133,4,[devex](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(2))return E_POINTER;D3DDISPLAYMODEEX mode=d3d9_read_struct<D3DDISPLAYMODEEX>(c,c.arg(2));mode.Size=UINT(sizeof(mode));D3DDISPLAYROTATION rotation=D3DDISPLAYROTATION_IDENTITY;HRESULT hr=devex(p)->GetDisplayModeEx(c.arg(1),&mode,c.arg(3)?&rotation:nullptr);if(SUCCEEDED(hr)){c.mem.write_bytes(c.arg(2),&mode,sizeof(mode));if(c.arg(3))c.mem.w32(c.arg(3),uint32_t(rotation));}return uint32_t(hr);});
    auto register_resource = [&](const char* iface, auto resource_of) {
        method(iface,3,2,[&s,resource_of](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(1))return E_POINTER;IDirect3DDevice9* x=nullptr;HRESULT hr=resource_of(static_cast<IUnknown*>(p.host))->GetDevice(&x);if(SUCCEEDED(hr))c.mem.w32(c.arg(1),d3d9_wrap_device(s,c,x));else c.mem.w32(c.arg(1),0);return uint32_t(hr);});
        method(iface,4,5,[resource_of](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(1))return E_POINTER;DWORD size=c.arg(3);if(size&&!c.arg(2))return E_POINTER;GUID key=d3d9_read_struct<GUID>(c,c.arg(1));auto bytes=size?c.mem.read_bytes(c.arg(2),size):std::vector<uint8_t>{};return uint32_t(resource_of(static_cast<IUnknown*>(p.host))->SetPrivateData(key,size?bytes.data():nullptr,size,c.arg(4)));});
        method(iface,5,4,[resource_of](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(1)||!c.arg(3))return E_POINTER;GUID key=d3d9_read_struct<GUID>(c,c.arg(1));DWORD requested=c.mem.r32(c.arg(3)),size=requested;auto bytes=requested?std::vector<uint8_t>(requested):std::vector<uint8_t>{};HRESULT hr=resource_of(static_cast<IUnknown*>(p.host))->GetPrivateData(key,requested?bytes.data():nullptr,&size);if(c.arg(2)&&size)c.mem.write_bytes(c.arg(2),bytes.data(),std::min<DWORD>(size,requested));c.mem.w32(c.arg(3),size);return uint32_t(hr);});
        method(iface,6,2,[resource_of](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(1))return E_POINTER;GUID key=d3d9_read_struct<GUID>(c,c.arg(1));return uint32_t(resource_of(static_cast<IUnknown*>(p.host))->FreePrivateData(key));});
        method(iface,7,2,[resource_of](Proxy& p,Cpu& c){return resource_of(static_cast<IUnknown*>(p.host))->SetPriority(c.arg(1));});
        method(iface,8,1,[resource_of](Proxy& p,Cpu&){return resource_of(static_cast<IUnknown*>(p.host))->GetPriority();});
        method(iface,9,1,[resource_of](Proxy& p,Cpu&){resource_of(static_cast<IUnknown*>(p.host))->PreLoad();return 0u;});
        method(iface,10,1,[resource_of](Proxy& p,Cpu&){return uint32_t(resource_of(static_cast<IUnknown*>(p.host))->GetType());});
    };
    register_resource("IDirect3DSurface9",[](IUnknown* object){return static_cast<IDirect3DResource9*>(static_cast<IDirect3DSurface9*>(object));});
    register_resource("IDirect3DTexture9",[](IUnknown* object){return static_cast<IDirect3DResource9*>(static_cast<IDirect3DTexture9*>(object));});
    register_resource("IDirect3DCubeTexture9",[](IUnknown* object){return static_cast<IDirect3DResource9*>(static_cast<IDirect3DCubeTexture9*>(object));});
    register_resource("IDirect3DVertexBuffer9",[](IUnknown* object){return static_cast<IDirect3DResource9*>(static_cast<IDirect3DVertexBuffer9*>(object));});
    register_resource("IDirect3DIndexBuffer9",[](IUnknown* object){return static_cast<IDirect3DResource9*>(static_cast<IDirect3DIndexBuffer9*>(object));});
    method("IDirect3DSurface9",11,3,[&s](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(1)||!c.arg(2))return E_POINTER;GUID iid=d3d9_read_struct<GUID>(c,c.arg(1));void* raw=nullptr;HRESULT hr=static_cast<IDirect3DSurface9*>(p.host)->GetContainer(iid,&raw);IUnknown* x=static_cast<IUnknown*>(raw);if(SUCCEEDED(hr)&&IsEqualGUID(iid,D3D9_IID_TEXTURE))c.mem.w32(c.arg(2),d3d9_wrap(s,c,"IDirect3DTexture9",x));else if(SUCCEEDED(hr)&&IsEqualGUID(iid,D3D9_IID_CUBETEXTURE))c.mem.w32(c.arg(2),d3d9_wrap(s,c,"IDirect3DCubeTexture9",x));else {if(x)x->Release();c.mem.w32(c.arg(2),0);if(SUCCEEDED(hr))hr=E_NOINTERFACE;}return uint32_t(hr);});
    method("IDirect3DSurface9",12,2,[](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(1))return E_POINTER;D3DSURFACE_DESC x{};HRESULT hr=static_cast<IDirect3DSurface9*>(p.host)->GetDesc(&x);if(SUCCEEDED(hr))c.mem.write_bytes(c.arg(1),&x,sizeof(x));return uint32_t(hr);});
    method("IDirect3DSurface9",13,4,[&h](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(1))return E_POINTER;RECT rect{};RECT* region=nullptr;if(c.arg(2)){rect=d3d9_read_struct<RECT>(c,c.arg(2));region=&rect;}D3DLOCKED_RECT x{};auto* surface=static_cast<IDirect3DSurface9*>(p.host);HRESULT hr=surface->LockRect(&x,region,c.arg(3));if(SUCCEEDED(hr)){D3DSURFACE_DESC desc{};if(FAILED(surface->GetDesc(&desc))){surface->UnlockRect();return D3DERR_INVALIDCALL;}uint64_t bytes=d3d9_lock_bytes(desc,region,x.Pitch);if(!x.pBits||!bytes||bytes>D3D9_GUEST_SIZE){surface->UnlockRect();return D3DERR_INVALIDCALL;}uint32_t at=d3d9_track_lock(h,c,p.guest,0,x.pBits,uint32_t(bytes),(c.arg(3)&D3DLOCK_READONLY)!=0);c.mem.w32(c.arg(1),uint32_t(x.Pitch));c.mem.w32(c.arg(1)+4,at);}return uint32_t(hr);});
    method("IDirect3DSurface9",14,1,[&h](Proxy& p,Cpu& c)->uint32_t {d3d9_write_back_lock(h,c,p.guest,0);HRESULT hr=static_cast<IDirect3DSurface9*>(p.host)->UnlockRect();d3d9_drop_lock(h,p.guest,0);return uint32_t(hr);});
    method("IDirect3DSurface9",15,2,[&h](Proxy& p,Cpu& c)->uint32_t {d3d9_gap(h,p,c,"GetDC unsupported");return D3D9_E_NOTIMPL;});
    method("IDirect3DSurface9",16,2,[&h](Proxy& p,Cpu& c)->uint32_t {d3d9_gap(h,p,c,"ReleaseDC unsupported");return D3D9_E_NOTIMPL;});
    method("IDirect3DTexture9",11,2,[](Proxy& p,Cpu& c){return static_cast<IDirect3DTexture9*>(p.host)->SetLOD(c.arg(1));});
    method("IDirect3DTexture9",12,1,[](Proxy& p,Cpu&){return static_cast<IDirect3DTexture9*>(p.host)->GetLOD();});
    method("IDirect3DTexture9",13,1,[](Proxy& p,Cpu&){return static_cast<IDirect3DTexture9*>(p.host)->GetLevelCount();});
    method("IDirect3DTexture9",14,2,[](Proxy& p,Cpu& c)->uint32_t {return uint32_t(static_cast<IDirect3DTexture9*>(p.host)->SetAutoGenFilterType(D3DTEXTUREFILTERTYPE(c.arg(1))));});
    method("IDirect3DTexture9",15,1,[](Proxy& p,Cpu&){return uint32_t(static_cast<IDirect3DTexture9*>(p.host)->GetAutoGenFilterType());});
    method("IDirect3DTexture9",16,1,[](Proxy& p,Cpu&){static_cast<IDirect3DTexture9*>(p.host)->GenerateMipSubLevels();return 0u;});
    method("IDirect3DTexture9",17,3,[](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(2))return E_POINTER;D3DSURFACE_DESC x{};HRESULT hr=static_cast<IDirect3DTexture9*>(p.host)->GetLevelDesc(c.arg(1),&x);if(SUCCEEDED(hr))c.mem.write_bytes(c.arg(2),&x,sizeof(x));return uint32_t(hr);});
    method("IDirect3DTexture9",18,3,[&s](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(2))return E_POINTER;IDirect3DSurface9* x=nullptr;HRESULT hr=static_cast<IDirect3DTexture9*>(p.host)->GetSurfaceLevel(c.arg(1),&x);if(SUCCEEDED(hr))c.mem.w32(c.arg(2),d3d9_wrap(s,c,"IDirect3DSurface9",x));else c.mem.w32(c.arg(2),0);return uint32_t(hr);});
    method("IDirect3DTexture9",19,5,[&h](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(2))return E_POINTER;RECT rect{};RECT* region=nullptr;if(c.arg(3)){rect=d3d9_read_struct<RECT>(c,c.arg(3));region=&rect;}D3DLOCKED_RECT x{};auto* texture=static_cast<IDirect3DTexture9*>(p.host);HRESULT hr=texture->LockRect(c.arg(1),&x,region,c.arg(4));if(SUCCEEDED(hr)){D3DSURFACE_DESC desc{};if(FAILED(texture->GetLevelDesc(c.arg(1),&desc))){texture->UnlockRect(c.arg(1));return D3DERR_INVALIDCALL;}uint64_t bytes=d3d9_lock_bytes(desc,region,x.Pitch);if(!x.pBits||!bytes||bytes>D3D9_GUEST_SIZE){texture->UnlockRect(c.arg(1));return D3DERR_INVALIDCALL;}uint32_t at=d3d9_track_lock(h,c,p.guest,c.arg(1),x.pBits,uint32_t(bytes),(c.arg(4)&D3DLOCK_READONLY)!=0);c.mem.w32(c.arg(2),uint32_t(x.Pitch));c.mem.w32(c.arg(2)+4,at);}return uint32_t(hr);});
    method("IDirect3DTexture9",20,2,[&h](Proxy& p,Cpu& c)->uint32_t {d3d9_write_back_lock(h,c,p.guest,c.arg(1));HRESULT hr=static_cast<IDirect3DTexture9*>(p.host)->UnlockRect(c.arg(1));d3d9_drop_lock(h,p.guest,c.arg(1));return uint32_t(hr);});
    method("IDirect3DTexture9",21,2,[](Proxy& p,Cpu& c)->uint32_t {RECT x{},*r=nullptr;if(c.arg(1)){x=d3d9_read_struct<RECT>(c,c.arg(1));r=&x;}return uint32_t(static_cast<IDirect3DTexture9*>(p.host)->AddDirtyRect(r));});
    method("IDirect3DCubeTexture9",11,2,[](Proxy& p,Cpu& c){return static_cast<IDirect3DCubeTexture9*>(p.host)->SetLOD(c.arg(1));});
    method("IDirect3DCubeTexture9",12,1,[](Proxy& p,Cpu&){return static_cast<IDirect3DCubeTexture9*>(p.host)->GetLOD();});
    method("IDirect3DCubeTexture9",13,1,[](Proxy& p,Cpu&){return static_cast<IDirect3DCubeTexture9*>(p.host)->GetLevelCount();});
    method("IDirect3DCubeTexture9",14,2,[](Proxy& p,Cpu& c)->uint32_t {return uint32_t(static_cast<IDirect3DCubeTexture9*>(p.host)->SetAutoGenFilterType(D3DTEXTUREFILTERTYPE(c.arg(1))));});
    method("IDirect3DCubeTexture9",15,1,[](Proxy& p,Cpu&){return uint32_t(static_cast<IDirect3DCubeTexture9*>(p.host)->GetAutoGenFilterType());});
    method("IDirect3DCubeTexture9",16,1,[](Proxy& p,Cpu&){static_cast<IDirect3DCubeTexture9*>(p.host)->GenerateMipSubLevels();return 0u;});
    method("IDirect3DCubeTexture9",17,3,[](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(2))return E_POINTER;D3DSURFACE_DESC x{};HRESULT hr=static_cast<IDirect3DCubeTexture9*>(p.host)->GetLevelDesc(c.arg(1),&x);if(SUCCEEDED(hr))c.mem.write_bytes(c.arg(2),&x,sizeof(x));return uint32_t(hr);});
    method("IDirect3DCubeTexture9",18,4,[&s](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(3))return E_POINTER;IDirect3DSurface9* x=nullptr;HRESULT hr=static_cast<IDirect3DCubeTexture9*>(p.host)->GetCubeMapSurface(D3DCUBEMAP_FACES(c.arg(1)),c.arg(2),&x);if(SUCCEEDED(hr))c.mem.w32(c.arg(3),d3d9_wrap(s,c,"IDirect3DSurface9",x));else c.mem.w32(c.arg(3),0);return uint32_t(hr);});
    method("IDirect3DCubeTexture9",19,6,[&h](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(3))return E_POINTER;uint32_t face=c.arg(1),level=c.arg(2);if(face>5||level>=65536u)return D3DERR_INVALIDCALL;RECT rect{};RECT* region=nullptr;if(c.arg(4)){rect=d3d9_read_struct<RECT>(c,c.arg(4));region=&rect;}D3DLOCKED_RECT x{};auto* cube=static_cast<IDirect3DCubeTexture9*>(p.host);HRESULT hr=cube->LockRect(D3DCUBEMAP_FACES(face),level,&x,region,c.arg(5));if(SUCCEEDED(hr)){D3DSURFACE_DESC desc{};if(FAILED(cube->GetLevelDesc(level,&desc))){cube->UnlockRect(D3DCUBEMAP_FACES(face),level);return D3DERR_INVALIDCALL;}uint64_t bytes=d3d9_lock_bytes(desc,region,x.Pitch);if(!x.pBits||!bytes||bytes>D3D9_GUEST_SIZE){cube->UnlockRect(D3DCUBEMAP_FACES(face),level);return D3DERR_INVALIDCALL;}uint32_t at=d3d9_track_lock(h,c,p.guest,(face<<16)|level,x.pBits,uint32_t(bytes),(c.arg(5)&D3DLOCK_READONLY)!=0);c.mem.w32(c.arg(3),uint32_t(x.Pitch));c.mem.w32(c.arg(3)+4,at);}return uint32_t(hr);});
    method("IDirect3DCubeTexture9",20,3,[&h](Proxy& p,Cpu& c)->uint32_t {uint32_t face=c.arg(1),level=c.arg(2);if(face>5||level>=65536u)return D3DERR_INVALIDCALL;uint32_t key=(face<<16)|level;d3d9_write_back_lock(h,c,p.guest,key);HRESULT hr=static_cast<IDirect3DCubeTexture9*>(p.host)->UnlockRect(D3DCUBEMAP_FACES(face),level);d3d9_drop_lock(h,p.guest,key);return uint32_t(hr);});
    method("IDirect3DCubeTexture9",21,3,[](Proxy& p,Cpu& c)->uint32_t {RECT x{},*r=nullptr;if(c.arg(2)){x=d3d9_read_struct<RECT>(c,c.arg(2));r=&x;}return uint32_t(static_cast<IDirect3DCubeTexture9*>(p.host)->AddDirtyRect(D3DCUBEMAP_FACES(c.arg(1)),r));});
    method("IDirect3DIndexBuffer9",11,5,[&h](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(3))return E_POINTER;auto* buffer=static_cast<IDirect3DIndexBuffer9*>(p.host);D3DINDEXBUFFER_DESC desc{};if(FAILED(buffer->GetDesc(&desc))||c.arg(1)>desc.Size||(c.arg(2)&&c.arg(2)>desc.Size-c.arg(1)))return D3DERR_INVALIDCALL;void* x=nullptr;HRESULT hr=buffer->Lock(c.arg(1),c.arg(2),&x,c.arg(4));if(SUCCEEDED(hr)){uint32_t size=c.arg(2)?c.arg(2):desc.Size-c.arg(1);if(!x||!size){buffer->Unlock();return D3DERR_INVALIDCALL;}uint32_t at=d3d9_track_lock(h,c,p.guest,0,x,size,(c.arg(4)&D3DLOCK_READONLY)!=0);c.mem.w32(c.arg(3),at);}return uint32_t(hr);});
    method("IDirect3DIndexBuffer9",12,1,[&h](Proxy& p,Cpu& c)->uint32_t {d3d9_write_back_lock(h,c,p.guest,0);HRESULT hr=static_cast<IDirect3DIndexBuffer9*>(p.host)->Unlock();d3d9_drop_lock(h,p.guest,0);return uint32_t(hr);});
    method("IDirect3DIndexBuffer9",13,2,[](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(1))return E_POINTER;D3DINDEXBUFFER_DESC x{};HRESULT hr=static_cast<IDirect3DIndexBuffer9*>(p.host)->GetDesc(&x);if(SUCCEEDED(hr))c.mem.write_bytes(c.arg(1),&x,sizeof(x));return uint32_t(hr);});
    method("IDirect3DSwapChain9",3,6,[&h](Proxy& p,Cpu& c)->uint32_t {if(c.arg(4)){d3d9_gap(h,p,c,"Present dirty-region");return D3D9_E_NOTIMPL;}RECT a{},b{};RECT* ap=nullptr;RECT* bp=nullptr;if(c.arg(1)){a=d3d9_read_struct<RECT>(c,c.arg(1));ap=&a;}if(c.arg(2)){b=d3d9_read_struct<RECT>(c,c.arg(2));bp=&b;}HWND window=reinterpret_cast<HWND>(h.d3d9_window?h.d3d9_window(c.arg(3)):(c.arg(3)?0:0));return uint32_t(static_cast<IDirect3DSwapChain9*>(p.host)->Present(ap,bp,window,nullptr,c.arg(5)));});
    method("IDirect3DSwapChain9",5,4,[&s](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(3))return E_POINTER;IDirect3DSurface9* x=nullptr;HRESULT hr=static_cast<IDirect3DSwapChain9*>(p.host)->GetBackBuffer(c.arg(1),D3DBACKBUFFER_TYPE(c.arg(2)),&x);if(SUCCEEDED(hr))c.mem.w32(c.arg(3),d3d9_wrap(s,c,"IDirect3DSurface9",x));else c.mem.w32(c.arg(3),0);return uint32_t(hr);});
    method("IDirect3DSwapChain9",7,2,[](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(1))return E_POINTER;D3DDISPLAYMODE x{};HRESULT hr=static_cast<IDirect3DSwapChain9*>(p.host)->GetDisplayMode(&x);if(SUCCEEDED(hr))c.mem.write_bytes(c.arg(1),&x,sizeof(x));return uint32_t(hr);});
    method("IDirect3DSwapChain9",8,2,[&s](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(1))return E_POINTER;IDirect3DDevice9* x=nullptr;HRESULT hr=static_cast<IDirect3DSwapChain9*>(p.host)->GetDevice(&x);if(SUCCEEDED(hr))c.mem.w32(c.arg(1),d3d9_wrap_device(s,c,x));else c.mem.w32(c.arg(1),0);return uint32_t(hr);});
    method("IDirect3DSwapChain9",9,2,[](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(1))return E_POINTER;D3DPRESENT_PARAMETERS x{};HRESULT hr=static_cast<IDirect3DSwapChain9*>(p.host)->GetPresentParameters(&x);if(SUCCEEDED(hr))d3d9_write_present_parameters(c,c.arg(1),x);return uint32_t(hr);});
    method("IDirect3DStateBlock9",3,2,[&s](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(1))return E_POINTER;IDirect3DDevice9* x=nullptr;HRESULT hr=static_cast<IDirect3DStateBlock9*>(p.host)->GetDevice(&x);if(SUCCEEDED(hr))c.mem.w32(c.arg(1),d3d9_wrap_device(s,c,x));else c.mem.w32(c.arg(1),0);return uint32_t(hr);});
    method("IDirect3DStateBlock9",4,1,[](Proxy& p,Cpu&){return uint32_t(static_cast<IDirect3DStateBlock9*>(p.host)->Capture());});
    method("IDirect3DStateBlock9",5,1,[](Proxy& p,Cpu&){return uint32_t(static_cast<IDirect3DStateBlock9*>(p.host)->Apply());});
    method("IDirect3DVertexDeclaration9",3,2,[&s](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(1))return E_POINTER;IDirect3DDevice9* x=nullptr;HRESULT hr=static_cast<IDirect3DVertexDeclaration9*>(p.host)->GetDevice(&x);if(SUCCEEDED(hr))c.mem.w32(c.arg(1),d3d9_wrap_device(s,c,x));else c.mem.w32(c.arg(1),0);return uint32_t(hr);});
    method("IDirect3DVertexDeclaration9",4,3,[](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(2))return E_POINTER;auto* decl=static_cast<IDirect3DVertexDeclaration9*>(p.host);UINT needed=0;HRESULT hr=decl->GetDeclaration(nullptr,&needed);if(FAILED(hr))return uint32_t(hr);if(!c.arg(1)){c.mem.w32(c.arg(2),needed);return uint32_t(hr);}std::vector<D3DVERTEXELEMENT9> elems(needed);UINT count=needed;hr=decl->GetDeclaration(elems.data(),&count);if(SUCCEEDED(hr)){if(count)c.mem.write_bytes(c.arg(1),elems.data(),count*sizeof(D3DVERTEXELEMENT9));c.mem.w32(c.arg(2),count);}return uint32_t(hr);});
    method("IDirect3DVertexShader9",3,2,[&s](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(1))return E_POINTER;IDirect3DDevice9* x=nullptr;HRESULT hr=static_cast<IDirect3DVertexShader9*>(p.host)->GetDevice(&x);if(SUCCEEDED(hr))c.mem.w32(c.arg(1),d3d9_wrap_device(s,c,x));else c.mem.w32(c.arg(1),0);return uint32_t(hr);});
    method("IDirect3DVertexShader9",4,3,[](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(2))return E_POINTER;auto* shader=static_cast<IDirect3DVertexShader9*>(p.host);UINT needed=0;HRESULT hr=shader->GetFunction(nullptr,&needed);if(FAILED(hr))return uint32_t(hr);if(!c.arg(1)){c.mem.w32(c.arg(2),needed);return uint32_t(hr);}UINT cap=c.mem.r32(c.arg(2));if(cap<needed)return D3DERR_INVALIDCALL;std::vector<uint8_t> bytes(needed);UINT size=needed;hr=shader->GetFunction(bytes.data(),&size);if(SUCCEEDED(hr)&&size)c.mem.write_bytes(c.arg(1),bytes.data(),size);return uint32_t(hr);});
    method("IDirect3DPixelShader9",3,2,[&s](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(1))return E_POINTER;IDirect3DDevice9* x=nullptr;HRESULT hr=static_cast<IDirect3DPixelShader9*>(p.host)->GetDevice(&x);if(SUCCEEDED(hr))c.mem.w32(c.arg(1),d3d9_wrap_device(s,c,x));else c.mem.w32(c.arg(1),0);return uint32_t(hr);});
    method("IDirect3DPixelShader9",4,3,[](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(2))return E_POINTER;auto* shader=static_cast<IDirect3DPixelShader9*>(p.host);UINT needed=0;HRESULT hr=shader->GetFunction(nullptr,&needed);if(FAILED(hr))return uint32_t(hr);if(!c.arg(1)){c.mem.w32(c.arg(2),needed);return uint32_t(hr);}UINT cap=c.mem.r32(c.arg(2));if(cap<needed)return D3DERR_INVALIDCALL;std::vector<uint8_t> bytes(needed);UINT size=needed;hr=shader->GetFunction(bytes.data(),&size);if(SUCCEEDED(hr)&&size)c.mem.write_bytes(c.arg(1),bytes.data(),size);return uint32_t(hr);});
    method("IDirect3DQuery9",3,2,[&s](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(1))return E_POINTER;IDirect3DDevice9* x=nullptr;HRESULT hr=static_cast<IDirect3DQuery9*>(p.host)->GetDevice(&x);if(SUCCEEDED(hr))c.mem.w32(c.arg(1),d3d9_wrap_device(s,c,x));else c.mem.w32(c.arg(1),0);return uint32_t(hr);});
    method("IDirect3DQuery9",4,1,[](Proxy& p,Cpu&){return uint32_t(static_cast<IDirect3DQuery9*>(p.host)->GetType());});
    method("IDirect3DQuery9",5,1,[](Proxy& p,Cpu&){return static_cast<IDirect3DQuery9*>(p.host)->GetDataSize();});
    method("IDirect3DQuery9",6,2,[](Proxy& p,Cpu& c){return uint32_t(static_cast<IDirect3DQuery9*>(p.host)->Issue(c.arg(1)));});
    method("IDirect3DQuery9",7,4,[](Proxy& p,Cpu& c)->uint32_t {uint32_t guest_data=c.arg(1),size=c.arg(2),flags=c.arg(3);if(size&&!guest_data)return D3DERR_INVALIDCALL;auto* query=static_cast<IDirect3DQuery9*>(p.host);if(!guest_data||!size)return uint32_t(query->GetData(nullptr,0,flags));DWORD query_size=query->GetDataSize();DWORD host_size=std::min<DWORD>(size,std::max<DWORD>(query_size,64u));std::vector<uint8_t> data(host_size);HRESULT hr=query->GetData(data.data(),host_size,flags);if(hr==S_OK){DWORD copy=query_size?std::min<DWORD>(size,query_size):host_size;if(copy)c.mem.write_bytes(guest_data,data.data(),copy);}return uint32_t(hr);});
    method("IDirect3DVertexBuffer9",11,5,[&h](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(3))return E_POINTER;auto* buffer=static_cast<IDirect3DVertexBuffer9*>(p.host);D3DVERTEXBUFFER_DESC desc{};if(FAILED(buffer->GetDesc(&desc))||c.arg(1)>desc.Size||(c.arg(2)&&c.arg(2)>desc.Size-c.arg(1)))return D3DERR_INVALIDCALL;void* x=nullptr;HRESULT hr=buffer->Lock(c.arg(1),c.arg(2),&x,c.arg(4));if(SUCCEEDED(hr)){uint32_t size=c.arg(2)?c.arg(2):desc.Size-c.arg(1);if(!x||!size){buffer->Unlock();return D3DERR_INVALIDCALL;}uint32_t at=d3d9_track_lock(h,c,p.guest,0,x,size,(c.arg(4)&D3DLOCK_READONLY)!=0);c.mem.w32(c.arg(3),at);}return uint32_t(hr);});
    method("IDirect3DVertexBuffer9",12,1,[&h](Proxy& p,Cpu& c)->uint32_t {d3d9_write_back_lock(h,c,p.guest,0);HRESULT hr=static_cast<IDirect3DVertexBuffer9*>(p.host)->Unlock();d3d9_drop_lock(h,p.guest,0);return uint32_t(hr);});
    method("IDirect3DVertexBuffer9",13,2,[](Proxy& p,Cpu& c)->uint32_t {if(!c.arg(1))return E_POINTER;D3DVERTEXBUFFER_DESC x{};HRESULT hr=static_cast<IDirect3DVertexBuffer9*>(p.host)->GetDesc(&x);if(SUCCEEDED(hr))c.mem.write_bytes(c.arg(1),&x,sizeof(x));return uint32_t(hr);});
    static constexpr unsigned d3d9_arities[]={3,1,1,2,1,4,3,5,3,6,7,7,6,5,4,2,7};
    static constexpr unsigned d3d9ex_arities[]={3,1,1,2,1,4,3,5,3,6,7,7,6,5,4,2,7,3,5,4,8,3};
    static constexpr unsigned device_arities[]={3,1,1,1,1,1,2,2,3,2,4,4,2,3,3,1,2,5,5,3,2,4,3,9,10,8,7,7,9,9,5,3,3,3,6,4,7,3,3,2,2,1,1,7,3,3,3,2,2,2,2,3,3,3,3,3,3,3,3,3,1,2,2,2,3,3,4,4,4,4,2,3,3,2,2,2,2,2,1,2,1,4,7,5,9,7,3,2,2,2,2,3,2,2,4,4,4,4,4,4,5,5,3,3,2,2,3,2,2,4,4,4,4,4,4,4,4,2,3};
    // IDirect3DDevice9Ex: the 119 IDirect3DDevice9 slots, then SetConvolutionMonoKernel (119) through GetDisplayModeEx (133).
    static constexpr unsigned deviceex_arities[]={3,1,1,1,1,1,2,2,3,2,4,4,2,3,3,1,2,5,5,3,2,4,3,9,10,8,7,7,9,9,5,3,3,3,6,4,7,3,3,2,2,1,1,7,3,3,3,2,2,2,2,3,3,3,3,3,3,3,3,3,1,2,2,2,3,3,4,4,4,4,2,3,3,2,2,2,2,2,1,2,1,4,7,5,9,7,3,2,2,2,2,3,2,2,4,4,4,4,4,4,5,5,3,3,2,2,3,2,2,4,4,4,4,4,4,4,4,2,3,5,9,6,2,2,2,3,2,2,2,10,8,10,3,4};
    static constexpr unsigned surface_arities[]={3,1,1,2,5,4,2,2,1,1,1,3,2,4,1,2,2};
    static constexpr unsigned buffer_arities[]={3,1,1,2,5,4,2,2,1,1,1,5,1,2};
    static constexpr unsigned shader_arities[]={3,1,1,2,3};
    static constexpr unsigned texture_arities[]={3,1,1,2,5,4,2,2,1,1,1,2,1,1,2,1,1,3,3,5,2,2};
    static constexpr unsigned cubetexture_arities[]={3,1,1,2,5,4,2,2,1,1,1,2,1,1,2,1,1,3,4,6,3,3};
    static constexpr unsigned swapchain_arities[]={3,1,1,6,2,4,2,2,2,2};
    static constexpr unsigned stateblock_arities[]={3,1,1,2,1,1};
    static constexpr unsigned declaration_arities[]={3,1,1,2,3};
    static constexpr unsigned query_arities[]={3,1,1,2,1,1,2,4};
    d3d9_register_gaps(s,h,"IDirect3D9",d3d9_arities);
    d3d9_register_gaps(s,h,"IDirect3D9Ex",d3d9ex_arities);
    d3d9_register_gaps(s,h,"IDirect3DDevice9",device_arities);
    d3d9_register_gaps(s,h,"IDirect3DDevice9Ex",deviceex_arities);
    d3d9_register_gaps(s,h,"IDirect3DSurface9",surface_arities);
    d3d9_register_gaps(s,h,"IDirect3DVertexBuffer9",buffer_arities);
    d3d9_register_gaps(s,h,"IDirect3DIndexBuffer9",buffer_arities);
    d3d9_register_gaps(s,h,"IDirect3DTexture9",texture_arities);
    d3d9_register_gaps(s,h,"IDirect3DCubeTexture9",cubetexture_arities);
    d3d9_register_gaps(s,h,"IDirect3DSwapChain9",swapchain_arities);
    d3d9_register_gaps(s,h,"IDirect3DStateBlock9",stateblock_arities);
    d3d9_register_gaps(s,h,"IDirect3DVertexDeclaration9",declaration_arities);
    d3d9_register_gaps(s,h,"IDirect3DVertexShader9",shader_arities);
    d3d9_register_gaps(s,h,"IDirect3DPixelShader9",shader_arities);
    d3d9_register_gaps(s,h,"IDirect3DQuery9",query_arities);
}
inline void register_d3d9(Registry& r, Host& h) {
    register_d3d9_com(h.com,h);
    // IUnknown::Release overrides, kept apart from register_d3d9_com so that it holds only the slots after IUnknown.
    for(const char* iface:{"IDirect3DSurface9","IDirect3DTexture9","IDirect3DCubeTexture9","IDirect3DVertexBuffer9","IDirect3DIndexBuffer9"})
        h.com.method(iface,2,1,[&h](Proxy& p,Cpu& c){return d3d9_release_lockable(h,p,c);});
    register_d3d9_perf(r);
    r.add("d3d9.dll","Direct3DCreate9",Conv::Stdcall,1,[&h](Cpu& c)->uint32_t {if(!h.d3d9_factory)return 0;uintptr_t result=0;h.d3d9_factory(false,c.arg(0)==0x80000020u?0x20u:c.arg(0),&result);return result?d3d9_wrap(h.com,c,"IDirect3D9",reinterpret_cast<IUnknown*>(result)):0;});
    r.add("d3d9.dll","Direct3DCreate9Ex",Conv::Stdcall,2,[&h](Cpu& c)->uint32_t {if(!c.arg(1))return E_POINTER;if(!h.d3d9_factory){c.mem.w32(c.arg(1),0);return E_NOTIMPL;}uintptr_t result=0;HRESULT hr=HRESULT(h.d3d9_factory(true,c.arg(0)==0x80000020u?0x20u:c.arg(0),&result));c.mem.w32(c.arg(1),result?d3d9_wrap(h.com,c,"IDirect3D9Ex",reinterpret_cast<IUnknown*>(result)):0);return uint32_t(hr);});
}
} // namespace x86
#else
namespace x86 { inline void register_d3d9(Registry& r, Host&) { register_d3d9_perf(r); } }
#endif
