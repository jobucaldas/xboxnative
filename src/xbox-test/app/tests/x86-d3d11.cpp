// SPDX-License-Identifier: GPL-3.0-or-later
// x86 D3D11 bridge audit: each registered interface has the SDK's slot count,
// every slot after IUnknown is registered (bridged or a named gap) with the
// argument count the table declares, the named slots read as their SDK methods,
// and the PE32 guest structs the marshallers copy have the sizes they assume.
// The SDK slot order itself is proven at build time by x86-d3d11-slots.cpp.
#include <cstdarg>
#include <cstdio>
#include <algorithm>
#include <array>
#include <cstring>
#include <cwchar>
#include <deque>
#include <iterator>
#include <map>
#include <tuple>
#include "../host/x86/x86_play.h"
// The bridged argument counts equal the SDK's, proven at build time by
// x86-d3d11-slots.cpp (ARGC on each vtbl member, 32-bit slots, plus this).
static_assert(x86::kD3D11SwapChainArgc[8]==3,"kD3D11SwapChainArgc[8] argc");
static_assert(x86::kD3D11SwapChainArgc[9]==4,"kD3D11SwapChainArgc[9] argc");
static_assert(x86::kD3D11SwapChainArgc[12]==2,"kD3D11SwapChainArgc[12] argc");
static_assert(x86::kD3D11SwapChainArgc[13]==6,"kD3D11SwapChainArgc[13] argc");
static_assert(x86::kD3D11DeviceArgc[3]==4,"kD3D11DeviceArgc[3] argc");
static_assert(x86::kD3D11DeviceArgc[5]==4,"kD3D11DeviceArgc[5] argc");
static_assert(x86::kD3D11DeviceArgc[7]==4,"kD3D11DeviceArgc[7] argc");
static_assert(x86::kD3D11DeviceArgc[9]==4,"kD3D11DeviceArgc[9] argc");
static_assert(x86::kD3D11DeviceArgc[11]==6,"kD3D11DeviceArgc[11] argc");
static_assert(x86::kD3D11DeviceArgc[12]==5,"kD3D11DeviceArgc[12] argc");
static_assert(x86::kD3D11DeviceArgc[15]==5,"kD3D11DeviceArgc[15] argc");
static_assert(x86::kD3D11DeviceArgc[20]==3,"kD3D11DeviceArgc[20] argc");
static_assert(x86::kD3D11DeviceArgc[21]==3,"kD3D11DeviceArgc[21] argc");
static_assert(x86::kD3D11DeviceArgc[22]==3,"kD3D11DeviceArgc[22] argc");
static_assert(x86::kD3D11DeviceArgc[23]==3,"kD3D11DeviceArgc[23] argc");
static_assert(x86::kD3D11DeviceArgc[29]==3,"kD3D11DeviceArgc[29] argc");
static_assert(x86::kD3D11DeviceArgc[37]==1,"kD3D11DeviceArgc[37] argc");
static_assert(x86::kD3D11DeviceArgc[40]==2,"kD3D11DeviceArgc[40] argc");
static_assert(x86::kD3D11ContextArgc[7]==4,"kD3D11ContextArgc[7] argc");
static_assert(x86::kD3D11ContextArgc[8]==4,"kD3D11ContextArgc[8] argc");
static_assert(x86::kD3D11ContextArgc[9]==4,"kD3D11ContextArgc[9] argc");
static_assert(x86::kD3D11ContextArgc[10]==4,"kD3D11ContextArgc[10] argc");
static_assert(x86::kD3D11ContextArgc[11]==4,"kD3D11ContextArgc[11] argc");
static_assert(x86::kD3D11ContextArgc[12]==4,"kD3D11ContextArgc[12] argc");
static_assert(x86::kD3D11ContextArgc[13]==3,"kD3D11ContextArgc[13] argc");
static_assert(x86::kD3D11ContextArgc[14]==6,"kD3D11ContextArgc[14] argc");
static_assert(x86::kD3D11ContextArgc[15]==3,"kD3D11ContextArgc[15] argc");
static_assert(x86::kD3D11ContextArgc[16]==4,"kD3D11ContextArgc[16] argc");
static_assert(x86::kD3D11ContextArgc[17]==2,"kD3D11ContextArgc[17] argc");
static_assert(x86::kD3D11ContextArgc[18]==6,"kD3D11ContextArgc[18] argc");
static_assert(x86::kD3D11ContextArgc[19]==4,"kD3D11ContextArgc[19] argc");
static_assert(x86::kD3D11ContextArgc[24]==2,"kD3D11ContextArgc[24] argc");
static_assert(x86::kD3D11ContextArgc[33]==4,"kD3D11ContextArgc[33] argc");
static_assert(x86::kD3D11ContextArgc[35]==4,"kD3D11ContextArgc[35] argc");
static_assert(x86::kD3D11ContextArgc[36]==3,"kD3D11ContextArgc[36] argc");
static_assert(x86::kD3D11ContextArgc[43]==2,"kD3D11ContextArgc[43] argc");
static_assert(x86::kD3D11ContextArgc[44]==3,"kD3D11ContextArgc[44] argc");
static_assert(x86::kD3D11ContextArgc[45]==3,"kD3D11ContextArgc[45] argc");
static_assert(x86::kD3D11ContextArgc[48]==7,"kD3D11ContextArgc[48] argc");
static_assert(x86::kD3D11ContextArgc[50]==3,"kD3D11ContextArgc[50] argc");
static_assert(x86::kD3D11ContextArgc[110]==1,"kD3D11ContextArgc[110] argc");
static_assert(x86::kD3D11ContextArgc[114]==3,"kD3D11ContextArgc[114] argc");
// Phase 2
static_assert(x86::kD3D11SwapChainArgc[10]==3,"kD3D11SwapChainArgc[10] argc");
static_assert(x86::kD3D11SwapChainArgc[11]==3,"kD3D11SwapChainArgc[11] argc");
static_assert(x86::kD3D11SwapChainArgc[14]==2,"kD3D11SwapChainArgc[14] argc");
static_assert(x86::kD3D11DeviceArgc[10]==4,"kD3D11DeviceArgc[10] argc");
static_assert(x86::kD3D11DeviceArgc[24]==3,"kD3D11DeviceArgc[24] argc");
static_assert(x86::kD3D11DeviceArgc[30]==4,"kD3D11DeviceArgc[30] argc");
static_assert(x86::kD3D11DeviceArgc[38]==1,"kD3D11DeviceArgc[38] argc");
static_assert(x86::kD3D11DeviceArgc[39]==1,"kD3D11DeviceArgc[39] argc");
static_assert(x86::kD3D11ContextArgc[20]==6,"kD3D11ContextArgc[20] argc");
static_assert(x86::kD3D11ContextArgc[21]==5,"kD3D11ContextArgc[21] argc");
static_assert(x86::kD3D11ContextArgc[25]==4,"kD3D11ContextArgc[25] argc");
static_assert(x86::kD3D11ContextArgc[26]==4,"kD3D11ContextArgc[26] argc");
static_assert(x86::kD3D11ContextArgc[27]==2,"kD3D11ContextArgc[27] argc");
static_assert(x86::kD3D11ContextArgc[28]==2,"kD3D11ContextArgc[28] argc");
static_assert(x86::kD3D11ContextArgc[29]==5,"kD3D11ContextArgc[29] argc");
static_assert(x86::kD3D11ContextArgc[46]==9,"kD3D11ContextArgc[46] argc");
static_assert(x86::kD3D11ContextArgc[47]==3,"kD3D11ContextArgc[47] argc");
static_assert(x86::kD3D11ContextArgc[53]==5,"kD3D11ContextArgc[53] argc");
static_assert(x86::kD3D11ContextArgc[54]==2,"kD3D11ContextArgc[54] argc");
static_assert(x86::kD3D11ContextArgc[57]==6,"kD3D11ContextArgc[57] argc");
static_assert(x86::kD3D11ContextArgc[111]==1,"kD3D11ContextArgc[111] argc");
static_assert(x86::kD3D11ResourceArgc[7]==2,"kD3D11ResourceArgc[7] argc");
static_assert(x86::kD3D11ResourceArgc[10]==2,"kD3D11ResourceArgc[10] argc");
static_assert(x86::kD3D11QueryArgc[7]==1 && x86::kD3D11QueryArgc[8]==2,"kD3D11QueryArgc argc");
static_assert(sizeof(x86::kD3D11QueryNames)/sizeof(x86::kD3D11QueryNames[0])==9,"ID3D11Query has nine slots");
// Phase 3
#define ARGC_IS(table, slot, n) static_assert(x86::table[slot]==n, #table "[" #slot "] argc")
ARGC_IS(kD3D11SwapChainArgc,7,3);
ARGC_IS(kD3D11DeviceArgc,4,4); ARGC_IS(kD3D11DeviceArgc,6,4); ARGC_IS(kD3D11DeviceArgc,8,4); ARGC_IS(kD3D11DeviceArgc,13,5);
ARGC_IS(kD3D11DeviceArgc,18,5); ARGC_IS(kD3D11DeviceArgc,33,4);
ARGC_IS(kD3D11ContextArgc,3,2); ARGC_IS(kD3D11ContextArgc,22,4); ARGC_IS(kD3D11ContextArgc,23,4); ARGC_IS(kD3D11ContextArgc,31,4);
ARGC_IS(kD3D11ContextArgc,32,4); ARGC_IS(kD3D11ContextArgc,34,8); ARGC_IS(kD3D11ContextArgc,39,3); ARGC_IS(kD3D11ContextArgc,40,3);
ARGC_IS(kD3D11ContextArgc,41,4); ARGC_IS(kD3D11ContextArgc,42,3); ARGC_IS(kD3D11ContextArgc,67,4); ARGC_IS(kD3D11ContextArgc,68,5);
ARGC_IS(kD3D11ContextArgc,69,4); ARGC_IS(kD3D11ContextArgc,70,4); ARGC_IS(kD3D11ContextArgc,71,4); ARGC_IS(kD3D11ContextArgc,78,2);
ARGC_IS(kD3D11ContextArgc,80,4); ARGC_IS(kD3D11ContextArgc,83,2); ARGC_IS(kD3D11ContextArgc,89,4); ARGC_IS(kD3D11ContextArgc,91,4);
ARGC_IS(kD3D11ContextArgc,92,3); ARGC_IS(kD3D11ContextArgc,94,2); ARGC_IS(kD3D11ContextArgc,95,3); ARGC_IS(kD3D11ContextArgc,96,3);
ARGC_IS(kD3D11ContextArgc,112,1); ARGC_IS(kD3D11ContextArgc,113,1);
ARGC_IS(kD3D11ChildArgc,3,2); ARGC_IS(kD3D11ResourceArgc,3,2); ARGC_IS(kD3D11ViewArgc,3,2); ARGC_IS(kD3D11ViewArgc,7,2);
ARGC_IS(kD3D11ViewArgc,8,2); ARGC_IS(kD3D11StateArgc,3,2); ARGC_IS(kD3D11StateArgc,7,2); ARGC_IS(kD3D11QueryArgc,3,2);
static_assert(sizeof(x86::kD3D11Features)/sizeof(x86::kD3D11Features[0])==14,"CheckFeatureSupport answers fourteen features");
// Phase 4
ARGC_IS(kD3D11DeviceArgc,27,3);
ARGC_IS(kD3D11ContextArgc,51,3); ARGC_IS(kD3D11ContextArgc,52,3); ARGC_IS(kD3D11ContextArgc,58,3);
ARGC_IS(kD3D11ContextArgc,81,4); ARGC_IS(kD3D11ContextArgc,82,4); ARGC_IS(kD3D11ContextArgc,87,4); ARGC_IS(kD3D11ContextArgc,88,4);
ARGC_IS(kD3D11ContextArgc,105,4); ARGC_IS(kD3D11ContextArgc,106,4); ARGC_IS(kD3D11ContextArgc,107,4); ARGC_IS(kD3D11ContextArgc,108,4);
ARGC_IS(kD3D11ContextArgc,109,4); ARGC_IS(kD3D11ContextArgc,114,3);
ARGC_IS(kD3D11CommandListArgc,3,2); ARGC_IS(kD3D11CommandListArgc,7,1);
static_assert(sizeof(x86::kD3D11CommandListNames)/sizeof(x86::kD3D11CommandListNames[0])==8,"ID3D11CommandList has eight slots");
// Phase 5
ARGC_IS(kD3D11SwapChainArgc,3,4); ARGC_IS(kD3D11SwapChainArgc,5,4);
ARGC_IS(kD3D11DeviceArgc,14,10); ARGC_IS(kD3D11DeviceArgc,16,5); ARGC_IS(kD3D11DeviceArgc,17,5);
ARGC_IS(kD3D11DeviceArgc,34,4); ARGC_IS(kD3D11DeviceArgc,35,4); ARGC_IS(kD3D11DeviceArgc,41,2); ARGC_IS(kD3D11DeviceArgc,42,1);
ARGC_IS(kD3D11ChildArgc,4,4); ARGC_IS(kD3D11ChildArgc,5,4);
ARGC_IS(kD3D11ResourceArgc,4,4); ARGC_IS(kD3D11ResourceArgc,5,4);
ARGC_IS(kD3D11ViewArgc,4,4); ARGC_IS(kD3D11ViewArgc,5,4);
ARGC_IS(kD3D11StateArgc,4,4); ARGC_IS(kD3D11StateArgc,5,4);
ARGC_IS(kD3D11QueryArgc,4,4); ARGC_IS(kD3D11QueryArgc,5,4);
ARGC_IS(kD3D11CommandListArgc,4,4); ARGC_IS(kD3D11CommandListArgc,5,4);
ARGC_IS(kD3D11ContextArgc,4,4); ARGC_IS(kD3D11ContextArgc,5,4);
ARGC_IS(kD3D11ContextArgc,37,4); ARGC_IS(kD3D11ContextArgc,38,1); ARGC_IS(kD3D11ContextArgc,49,4);
ARGC_IS(kD3D11ContextArgc,55,3); ARGC_IS(kD3D11ContextArgc,56,2);
ARGC_IS(kD3D11ContextArgc,59,4); ARGC_IS(kD3D11ContextArgc,60,4); ARGC_IS(kD3D11ContextArgc,61,4); ARGC_IS(kD3D11ContextArgc,62,4);
ARGC_IS(kD3D11ContextArgc,63,4); ARGC_IS(kD3D11ContextArgc,64,4); ARGC_IS(kD3D11ContextArgc,65,4); ARGC_IS(kD3D11ContextArgc,66,4);
ARGC_IS(kD3D11ContextArgc,72,4); ARGC_IS(kD3D11ContextArgc,73,4); ARGC_IS(kD3D11ContextArgc,74,4); ARGC_IS(kD3D11ContextArgc,75,4);
ARGC_IS(kD3D11ContextArgc,76,4); ARGC_IS(kD3D11ContextArgc,77,4); ARGC_IS(kD3D11ContextArgc,79,6);
ARGC_IS(kD3D11ContextArgc,84,4); ARGC_IS(kD3D11ContextArgc,85,4); ARGC_IS(kD3D11ContextArgc,90,7); ARGC_IS(kD3D11ContextArgc,93,3);
ARGC_IS(kD3D11ContextArgc,97,4); ARGC_IS(kD3D11ContextArgc,98,4); ARGC_IS(kD3D11ContextArgc,99,4); ARGC_IS(kD3D11ContextArgc,100,4);
ARGC_IS(kD3D11ContextArgc,101,4); ARGC_IS(kD3D11ContextArgc,102,4); ARGC_IS(kD3D11ContextArgc,103,4); ARGC_IS(kD3D11ContextArgc,104,4);

template<size_t N> static bool audit_iface(const x86::ComSpace& s, const char* iface, const char* const (&names)[N], const unsigned (&argc)[N]) {
    const auto& record = s.by_name(iface);
    size_t registered = 0;   // QueryInterface, AddRef and Release (slots 0-2) may be overridden: only slots 3 and up are counted
    for (const auto& method : record.methods) registered += method.first >= 3;
    if (record.slots != N || registered != N - 3) {
        std::fprintf(stderr, "X86-D3D11 FAIL: %s slots=%u methods=%zu expected=%zu\n", iface, record.slots, registered, N);
        return false;
    }
    for (unsigned slot = 3; slot < N; ++slot) {
        auto method = record.methods.find(slot);
        if (method == record.methods.end() || method->second.argc != argc[slot]) {
            std::fprintf(stderr, "X86-D3D11 FAIL: %s::%s argc table=%u registered=%u\n", iface, names[slot], argc[slot], method == record.methods.end() ? 0u : method->second.argc);
            return false;
        }
    }
    return true;
}
template<size_t N> static bool named(const char* iface, const char* const (&names)[N], unsigned slot, const char* expected) {
    if (slot >= N || std::strcmp(names[slot], expected) != 0) {
        std::fprintf(stderr, "X86-D3D11 FAIL: %s slot %u is %s, expected %s\n", iface, slot, slot < N ? names[slot] : "(out of range)", expected);
        return false;
    }
    return true;
}

// ---- Route tests: the guest-facing marshallers run against fake host COM objects.
// A fake is a vtable of plain functions in SDK slot order, filled by name from the bridge's
// own tables (which x86-d3d11-slots.cpp proves against the SDK). The bridge calls the real C++
// interfaces, so a call lands in the function for the slot the compiler derives from the SDK
// header; a wrong slot lands in f_trap and fails the log check.
static int failures = 0;
#define EXPECT(c, ...) do { if (!(c)) { ++failures; std::printf("X86-D3D11 FAIL %s:%d: ", __FILE__, __LINE__); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)
#define HR(got, want) EXPECT(uint32_t(got) == uint32_t(want), "hr 0x%08x, want 0x%08x", uint32_t(got), uint32_t(want))
static std::vector<std::string> g_log, g_gaps;
static HRESULT g_hr = S_OK;        // forced result for the next fake create/map/query call
static HRESULT take_hr() { HRESULT h = g_hr; g_hr = S_OK; return h; }
static std::string F(const char* fmt, ...) { char b[512]; va_list ap; va_start(ap, fmt); vsnprintf(b, sizeof b, fmt, ap); va_end(ap); return b; }
#define LOGF(...) g_log.push_back(F(__VA_ARGS__))
static void expect_log(int line, std::initializer_list<std::string> want) {
    bool ok = g_log.size() == want.size(); size_t i = 0;
    if (ok) for (const auto& w : want) ok = ok && g_log[i++] == w;
    if (!ok) {
        ++failures; std::printf("X86-D3D11 FAIL line %d: host call log differs\n", line);
        for (const auto& l : g_log) std::printf("   got  %s\n", l.c_str());
        for (const auto& w : want) std::printf("   want %s\n", w.c_str());
    }
    g_log.clear();
}
#define LOG(...) expect_log(__LINE__, {__VA_ARGS__})
static bool g_expect_fault = false;   // inside faults(), a guest fault is the expected result, not a failure
template<class Fn> static bool faults(Fn fn) {
    g_expect_fault = true;
    try { fn(); } catch (const x86::Fault&) { g_expect_fault = false; return true; }
    g_expect_fault = false; return false;
}
static uint32_t fbits(float f) { uint32_t u; std::memcpy(&u, &f, 4); return u; }

struct Fake {
    struct GuidLess { bool operator()(const GUID& a, const GUID& b) const { return std::memcmp(&a, &b, sizeof a) < 0; } };
    void** vtbl = nullptr; int id = 0; int refs = 1;
    D3D11_BUFFER_DESC buf{}; D3D11_TEXTURE2D_DESC tex{};
    D3D11_RESOURCE_DIMENSION dim = D3D11_RESOURCE_DIMENSION_UNKNOWN; D3D11_QUERY_DESC qdesc{};
    std::vector<uint8_t> mem; uint32_t row_pitch = 0;   // what Map hands out
    D3D11_TEXTURE1D_DESC tex1{}; D3D11_TEXTURE3D_DESC tex3{};
    Fake* link = nullptr;                               // a view's resource
    uint8_t raw[300] = {}; uint32_t raw_size = 0;       // the descriptor a view or state reports
    std::map<GUID, std::vector<uint8_t>, GuidLess> pdata;
    UINT exception_mode = 0; float min_lod = 0.0f;
    // Phase 6 (DXGI): what QueryInterface and GetParent hand out (each with a reference), what the enumerators list, and the answers
    std::vector<std::pair<GUID, Fake*>> qi; Fake* parent = nullptr; Fake* contained = nullptr;
    std::vector<Fake*> adapters, outputs;
    DXGI_ADAPTER_DESC1 adesc{}; DXGI_OUTPUT_DESC odesc{}; std::vector<DXGI_MODE_DESC> modes;
    HWND window = nullptr; BOOL current = TRUE; INT gpu_priority = 0; UINT latency = 3;
};
static std::deque<Fake> g_pool;
static void* vt_dev[std::size(x86::kD3D11DeviceNames)];
static void* vt_ctx[std::size(x86::kD3D11ContextNames)];
static void* vt_swap[std::size(x86::kD3D11SwapChainNames)];
static void* vt_buf[std::size(x86::kD3D11ResourceNames)];
static void* vt_tex[std::size(x86::kD3D11ResourceNames)];
static void* vt_view[std::size(x86::kD3D11ViewNames)];   // views: GetDevice, GetResource, GetDesc
static void* vt_query[std::size(x86::kD3D11QueryNames)];
static void* vt_tex1[std::size(x86::kD3D11ResourceNames)];
static void* vt_tex3[std::size(x86::kD3D11ResourceNames)];
static void* vt_child[std::size(x86::kD3D11ChildNames)];   // shaders and the input layout
static void* vt_state[std::size(x86::kD3D11StateNames)];
static void* vt_dctx[std::size(x86::kD3D11ContextNames)];    // a deferred context: vt_ctx's fakes, but GetType says deferred
static void* vt_clist[std::size(x86::kD3D11CommandListNames)];
static void* vt_factory[std::size(x86::kDxgiFactoryNames)];    // a host that predates IDXGIFactory1
static void* vt_factory1[std::size(x86::kDxgiFactory1Names)];
static void* vt_adapter[std::size(x86::kDxgiAdapterNames)];
static void* vt_adapter1[std::size(x86::kDxgiAdapter1Names)];
static void* vt_output[std::size(x86::kDxgiOutputNames)];
static void* vt_dxgidev[std::size(x86::kDxgiDeviceNames)];
static void* vt_dxgidev1[std::size(x86::kDxgiDevice1Names)];
static Fake* make(void** vt) { g_pool.emplace_back(); Fake* f = &g_pool.back(); f->vtbl = vt; f->id = int(g_pool.size()); return f; }
static int idof(const void* p) { return p ? static_cast<const Fake*>(p)->id : 0; }
static std::string boxs(const D3D11_BOX* b) { return b ? F("%u,%u,%u,%u,%u,%u", b->left, b->top, b->front, b->right, b->bottom, b->back) : "null"; }

static ULONG f_AddRef(Fake* f) { return ULONG(++f->refs); }
static ULONG f_Release(Fake* f) { return ULONG(--f->refs); }
static void f_trap() { g_log.push_back("TRAP"); }
// Hands a created object to the bridge the way COM does: one reference, owned by the caller. A null
// output is D3D11's validation-only call: nothing is handed out and a valid call answers S_FALSE.
template<class T> static HRESULT give(HRESULT hr, Fake* f, T** out) {
    if (!out) return FAILED(hr) ? hr : S_FALSE;
    *out = SUCCEEDED(hr) ? reinterpret_cast<T*>(f) : nullptr; return hr;
}

// ID3D11Device
static HRESULT d_CreateBuffer(Fake*, const D3D11_BUFFER_DESC* d, const D3D11_SUBRESOURCE_DATA* init, ID3D11Buffer** out) {
    LOGF("CreateBuffer bytes=%u usage=%u init=%s", d->ByteWidth, unsigned(d->Usage), init ? "ptr" : "null");
    Fake* b = make(vt_buf); b->dim = D3D11_RESOURCE_DIMENSION_BUFFER; b->buf = *d; b->mem.assign(d->ByteWidth, 0); b->row_pitch = d->ByteWidth;
    return give(take_hr(), b, out);
}
static HRESULT d_CreateTexture2D(Fake*, const D3D11_TEXTURE2D_DESC* d, const D3D11_SUBRESOURCE_DATA* init, ID3D11Texture2D** out) {
    std::string s = init ? "" : " init=null";
    if (init) {
        uint32_t mips = d->MipLevels; if (!mips) for (uint32_t m = std::max(d->Width, d->Height); m; m >>= 1) ++mips;
        s = F(" init=%u", mips * d->ArraySize);
        for (uint32_t i = 0; i < mips * d->ArraySize; ++i) s += F(" [%u:%u:%u]", init[i].SysMemPitch, init[i].SysMemSlicePitch, unsigned(static_cast<const uint8_t*>(init[i].pSysMem)[0]));
    }
    LOGF("CreateTexture2D %ux%u mips=%u arr=%u fmt=%u%s", d->Width, d->Height, d->MipLevels, d->ArraySize, unsigned(d->Format), s.c_str());
    HRESULT hr = take_hr(); Fake* t = make(vt_tex); t->dim = D3D11_RESOURCE_DIMENSION_TEXTURE2D; t->tex = *d;
    return give(hr, t, out);
}
static HRESULT d_CreateDepthStencilView(Fake*, ID3D11Resource* r, const D3D11_DEPTH_STENCIL_VIEW_DESC* d, ID3D11DepthStencilView** out) {
    LOGF("CreateDepthStencilView res=%d %s", idof(r), d ? F("fmt=%u dim=%u", unsigned(d->Format), unsigned(d->ViewDimension)).c_str() : "desc=null");
    return give(take_hr(), make(vt_view), out);
}
static HRESULT d_CreateQuery(Fake*, const D3D11_QUERY_DESC* d, ID3D11Query** out) {
    LOGF("CreateQuery q=%u misc=%u", unsigned(d->Query), d->MiscFlags);
    Fake* q = make(vt_query); q->qdesc = *d; return give(take_hr(), q, out);
}
static HRESULT d_CheckMultisampleQualityLevels(Fake*, DXGI_FORMAT f, UINT count, UINT* levels) {
    LOGF("CheckMultisampleQualityLevels fmt=%u count=%u", unsigned(f), count);
    HRESULT hr = take_hr(); if (SUCCEEDED(hr)) *levels = 3; return hr;
}
static UINT d_GetCreationFlags(Fake*) { return 0x22; }
static HRESULT d_GetDeviceRemovedReason(Fake*) { return HRESULT(0x887A0005u); }   // DXGI_ERROR_DEVICE_REMOVED

// ID3D11Query
static UINT q_GetDataSize(Fake* f) { return f->qdesc.Query == D3D11_QUERY_TIMESTAMP_DISJOINT ? 16 : 8; }
static void q_GetDesc(Fake* f, D3D11_QUERY_DESC* d) { *d = f->qdesc; }

// ID3D11Buffer / ID3D11Texture2D
static void r_GetType(Fake* f, D3D11_RESOURCE_DIMENSION* d) { *d = f->dim; }
static void r_GetDescBuffer(Fake* f, D3D11_BUFFER_DESC* d) { *d = f->buf; }
static void r_GetDescTexture(Fake* f, D3D11_TEXTURE2D_DESC* d) { *d = f->tex; }

// IDXGISwapChain
static HRESULT s_SetFullscreenState(Fake*, BOOL fs, IDXGIOutput* target) { LOGF("SetFullscreenState fs=%d target=%d", int(fs), idof(target)); return take_hr(); }
static BOOL g_fullscreen = FALSE;   // what the fake swap chain reports; fullscreen hands out an output
static Fake* g_output = nullptr;    // the last output handed out
static HRESULT s_GetFullscreenState(Fake*, BOOL* fs, IDXGIOutput** target) {
    LOGF("GetFullscreenState fs=%s target=%s", fs ? "ptr" : "null", target ? "ptr" : "null");
    if (fs) *fs = g_fullscreen;
    if (target && g_fullscreen) { g_output = make(vt_view); *target = reinterpret_cast<IDXGIOutput*>(g_output); }
    return S_OK;
}
static HRESULT s_ResizeTarget(Fake*, const DXGI_MODE_DESC* m) {
    LOGF("ResizeTarget %ux%u fmt=%u refresh=%u/%u scanline=%u scaling=%u", m->Width, m->Height, unsigned(m->Format), m->RefreshRate.Numerator, m->RefreshRate.Denominator, unsigned(m->ScanlineOrdering), unsigned(m->Scaling));
    return take_hr();
}

// ID3D11DeviceContext
static HRESULT c_Map(Fake*, ID3D11Resource* r, UINT sub, D3D11_MAP mode, UINT flags, D3D11_MAPPED_SUBRESOURCE* m) {
    LOGF("Map res=%d sub=%u mode=%u flags=%u", idof(r), sub, unsigned(mode), flags);
    HRESULT hr = take_hr(); if (FAILED(hr)) return hr;
    Fake* f = reinterpret_cast<Fake*>(r); m->pData = f->mem.data(); m->RowPitch = f->row_pitch; m->DepthPitch = 0; return hr;
}
static void c_Unmap(Fake*, ID3D11Resource* r, UINT sub) { LOGF("Unmap res=%d sub=%u", idof(r), sub); }
static void c_OMSetRenderTargets(Fake*, UINT n, ID3D11RenderTargetView* const* rtv, ID3D11DepthStencilView* dsv) {
    LOGF("OMSetRenderTargets n=%u rtv0=%d dsv=%d", n, n && rtv ? idof(rtv[0]) : 0, idof(dsv));
}
static void c_ClearDepthStencilView(Fake*, ID3D11DepthStencilView* v, UINT flags, FLOAT depth, UINT8 stencil) {
    LOGF("ClearDepthStencilView dsv=%d flags=%u depth=%.3f stencil=%u", idof(v), flags, double(depth), unsigned(stencil));
}
static void c_UpdateSubresource(Fake*, ID3D11Resource* dst, UINT sub, const D3D11_BOX* box, const void* data, UINT rp, UINT dp) {
    LOGF("UpdateSubresource dst=%d sub=%u box=%s rp=%u dp=%u first=%u", idof(dst), sub, boxs(box).c_str(), rp, dp, unsigned(static_cast<const uint8_t*>(data)[0]));
}
static void c_DrawIndexedInstanced(Fake*, UINT a, UINT b, UINT c, INT d, UINT e) { LOGF("DrawIndexedInstanced %u %u %u %d %u", a, b, c, int(d), e); }
static void c_DrawInstanced(Fake*, UINT a, UINT b, UINT c, UINT d) { LOGF("DrawInstanced %u %u %u %u", a, b, c, d); }
static void c_VSSetShaderResources(Fake*, UINT start, UINT n, ID3D11ShaderResourceView* const* v) {
    LOGF("VSSetShaderResources start=%u n=%u v0=%d v1=%d", start, n, n > 0 ? idof(v[0]) : 0, n > 1 ? idof(v[1]) : 0);
}
static void c_VSSetSamplers(Fake*, UINT start, UINT n, ID3D11SamplerState* const* v) {
    LOGF("VSSetSamplers start=%u n=%u v0=%d v1=%d", start, n, n > 0 ? idof(v[0]) : 0, n > 1 ? idof(v[1]) : 0);
}
static void c_Begin(Fake*, ID3D11Asynchronous* a) { LOGF("Begin async=%d", idof(a)); }
static void c_End(Fake*, ID3D11Asynchronous* a) { LOGF("End async=%d", idof(a)); }
static HRESULT c_GetData(Fake*, ID3D11Asynchronous* a, void* data, UINT size, UINT flags) {
    LOGF("GetData async=%d data=%s size=%u flags=%u", idof(a), data ? "ptr" : "null", size, flags);
    HRESULT hr = take_hr(); if (hr == S_OK && data) for (UINT i = 0; i < size; ++i) static_cast<uint8_t*>(data)[i] = uint8_t(0x11 + i);
    return hr;
}
static void c_CopySubresourceRegion(Fake*, ID3D11Resource* dst, UINT ds, UINT x, UINT y, UINT z, ID3D11Resource* src, UINT ss, const D3D11_BOX* box) {
    LOGF("CopySubresourceRegion dst=%d/%u at=%u,%u,%u src=%d/%u box=%s", idof(dst), ds, x, y, z, idof(src), ss, boxs(box).c_str());
}
static void c_CopyResource(Fake*, ID3D11Resource* dst, ID3D11Resource* src) { LOGF("CopyResource dst=%d src=%d", idof(dst), idof(src)); }
static void c_GenerateMips(Fake*, ID3D11ShaderResourceView* v) { LOGF("GenerateMips srv=%d", idof(v)); }
static void c_ResolveSubresource(Fake*, ID3D11Resource* dst, UINT ds, ID3D11Resource* src, UINT ss, DXGI_FORMAT f) {
    LOGF("ResolveSubresource dst=%d/%u src=%d/%u fmt=%u", idof(dst), ds, idof(src), ss, unsigned(f));
}
static void c_ClearState(Fake*) { LOGF("ClearState"); }
static void c_Flush(Fake*) { LOGF("Flush"); }

// ---- Phase 3 fakes
static Fake* g_dev_fake = nullptr;   // the device every GetDevice hands out (with the reference COM gives)
template<class T> static void hand_out(Fake* f, T** out) { if (f) ++f->refs; *out = reinterpret_cast<T*>(f); }
static void ch_GetDevice(Fake*, ID3D11Device** out) { hand_out(g_dev_fake, out); }
static Fake* g_dxgi_dev = nullptr; static Fake* g_dxgi_dev1 = nullptr;   // what GetDevice hands out for IDXGIDevice / IDXGIDevice1
static HRESULT s_GetDevice(Fake*, REFIID riid, void** out) {
    const bool d1 = IsEqualGUID(riid, __uuidof(IDXGIDevice1)), d0 = IsEqualGUID(riid, __uuidof(IDXGIDevice));
    LOGF("SwapChain GetDevice iid=%s", IsEqualGUID(riid, __uuidof(ID3D11Device)) ? "ID3D11Device" : d1 ? "IDXGIDevice1" : d0 ? "IDXGIDevice" : "other");
    HRESULT hr = take_hr(); *out = nullptr;
    if (SUCCEEDED(hr)) hand_out(d1 ? g_dxgi_dev1 : d0 ? g_dxgi_dev : g_dev_fake, reinterpret_cast<ID3D11Device**>(out));
    return hr;
}
static void v_GetResource(Fake* f, ID3D11Resource** out) { hand_out(f->link, out); }
static void v_GetDesc(Fake* f, void* d) { std::memcpy(d, f->raw, f->raw_size); }
static void r_GetDescTexture1D(Fake* f, D3D11_TEXTURE1D_DESC* d) { *d = f->tex1; }
static void r_GetDescTexture3D(Fake* f, D3D11_TEXTURE3D_DESC* d) { *d = f->tex3; }

static std::string init_log(const D3D11_SUBRESOURCE_DATA* init, uint32_t n) {
    if (!init) return " init=null";
    std::string s = F(" init=%u", n);
    for (uint32_t i = 0; i < n; ++i) s += F(" [%u:%u:%u]", init[i].SysMemPitch, init[i].SysMemSlicePitch, unsigned(static_cast<const uint8_t*>(init[i].pSysMem)[0]));
    return s;
}
static HRESULT d_CreateTexture1D(Fake*, const D3D11_TEXTURE1D_DESC* d, const D3D11_SUBRESOURCE_DATA* init, ID3D11Texture1D** out) {
    uint32_t mips = d->MipLevels; if (!mips) for (uint32_t m = d->Width; m; m >>= 1) ++mips;
    LOGF("CreateTexture1D w=%u mips=%u arr=%u fmt=%u%s", d->Width, d->MipLevels, d->ArraySize, unsigned(d->Format), init_log(init, mips * d->ArraySize).c_str());
    HRESULT hr = take_hr(); Fake* t = make(vt_tex1); t->dim = D3D11_RESOURCE_DIMENSION_TEXTURE1D; t->tex1 = *d;
    return give(hr, t, out);
}
static HRESULT d_CreateTexture3D(Fake*, const D3D11_TEXTURE3D_DESC* d, const D3D11_SUBRESOURCE_DATA* init, ID3D11Texture3D** out) {
    uint32_t mips = d->MipLevels; if (!mips) for (uint32_t m = std::max({d->Width, d->Height, d->Depth}); m; m >>= 1) ++mips;
    LOGF("CreateTexture3D %ux%ux%u mips=%u fmt=%u%s", d->Width, d->Height, d->Depth, d->MipLevels, unsigned(d->Format), init_log(init, mips).c_str());
    HRESULT hr = take_hr(); Fake* t = make(vt_tex3); t->dim = D3D11_RESOURCE_DIMENSION_TEXTURE3D; t->tex3 = *d;
    return give(hr, t, out);
}
static HRESULT d_CreateUnorderedAccessView(Fake*, ID3D11Resource* r, const D3D11_UNORDERED_ACCESS_VIEW_DESC* d, ID3D11UnorderedAccessView** out) {
    LOGF("CreateUnorderedAccessView res=%d %s", idof(r), d ? F("fmt=%u dim=%u", unsigned(d->Format), unsigned(d->ViewDimension)).c_str() : "desc=null");
    return give(take_hr(), make(vt_view), out);
}
static HRESULT d_CreateGeometryShader(Fake*, const void* code, SIZE_T len, ID3D11ClassLinkage* link, ID3D11GeometryShader** out) {
    LOGF("CreateGeometryShader len=%zu first=%u link=%s", size_t(len), unsigned(static_cast<const uint8_t*>(code)[0]), link ? "set" : "null");
    return give(take_hr(), make(vt_child), out);
}
static HRESULT d_CreateComputeShader(Fake*, const void* code, SIZE_T len, ID3D11ClassLinkage* link, ID3D11ComputeShader** out) {
    LOGF("CreateComputeShader len=%zu first=%u link=%s", size_t(len), unsigned(static_cast<const uint8_t*>(code)[0]), link ? "set" : "null");
    return give(take_hr(), make(vt_child), out);
}
// The host fills the whole struct with a pattern keyed by the feature, after logging the first input DWORD.
static HRESULT d_CheckFeatureSupport(Fake*, D3D11_FEATURE f, void* data, UINT size) {
    uint32_t* w = static_cast<uint32_t*>(data);
    LOGF("CheckFeatureSupport feature=%u size=%u in0=%u", unsigned(f), size, w[0]);
    HRESULT hr = take_hr();
    if (SUCCEEDED(hr)) for (UINT i = 0; i < size / 4; ++i) w[i] = 0xC0DE0000u + unsigned(f) * 16 + i;
    return hr;
}

static std::string counts_log(const UINT* counts, UINT n) {
    if (!counts) return "null";
    std::string s; for (UINT i = 0; i < n && i < 64; ++i) s += F("%s%u", i ? "," : "", counts[i]);
    return s;
}
#define STAGE_FAKES(P, SRV, SAMPLER, CBUF) \
    static void c_##P##SetConstantBuffers(Fake*, UINT start, UINT n, CBUF* const* v) { LOGF(#P "SetConstantBuffers start=%u n=%u v0=%d v1=%d", start, n, n > 0 ? idof(v[0]) : 0, n > 1 ? idof(v[1]) : 0); } \
    static void c_##P##SetShaderResources(Fake*, UINT start, UINT n, SRV* const* v) { LOGF(#P "SetShaderResources start=%u n=%u v0=%d v1=%d", start, n, n > 0 ? idof(v[0]) : 0, n > 1 ? idof(v[1]) : 0); } \
    static void c_##P##SetSamplers(Fake*, UINT start, UINT n, SAMPLER* const* v) { LOGF(#P "SetSamplers start=%u n=%u v0=%d v1=%d", start, n, n > 0 ? idof(v[0]) : 0, n > 1 ? idof(v[1]) : 0); }
STAGE_FAKES(GS, ID3D11ShaderResourceView, ID3D11SamplerState, ID3D11Buffer)
STAGE_FAKES(CS, ID3D11ShaderResourceView, ID3D11SamplerState, ID3D11Buffer)
static void c_GSSetShader(Fake*, ID3D11GeometryShader* sh, ID3D11ClassInstance* const* ci, UINT n) { LOGF("GSSetShader shader=%d ci=%s n=%u", idof(sh), ci ? "set" : "null", n); }
static void c_CSSetShader(Fake*, ID3D11ComputeShader* sh, ID3D11ClassInstance* const* ci, UINT n) { LOGF("CSSetShader shader=%d ci=%s n=%u", idof(sh), ci ? "set" : "null", n); }
static void c_CSSetUnorderedAccessViews(Fake*, UINT start, UINT n, ID3D11UnorderedAccessView* const* v, const UINT* counts) {
    LOGF("CSSetUnorderedAccessViews start=%u n=%u v0=%d v1=%d counts=%s", start, n, n > 0 ? idof(v[0]) : 0, n > 1 ? idof(v[1]) : 0, counts_log(counts, n).c_str());
}
static void c_Dispatch(Fake*, UINT x, UINT y, UINT z) { LOGF("Dispatch %u %u %u", x, y, z); }
static void c_DispatchIndirect(Fake*, ID3D11Buffer* b, UINT off) { LOGF("DispatchIndirect args=%d off=%u", idof(b), off); }
static void c_DrawIndexedInstancedIndirect(Fake*, ID3D11Buffer* b, UINT off) { LOGF("DrawIndexedInstancedIndirect args=%d off=%u", idof(b), off); }
static void c_DrawInstancedIndirect(Fake*, ID3D11Buffer* b, UINT off) { LOGF("DrawInstancedIndirect args=%d off=%u", idof(b), off); }
// With the keep sentinel the bridge must not forward the arrays, so only then is their presence logged.
static void c_OMSetRenderTargetsAndUnorderedAccessViews(Fake*, UINT nr, ID3D11RenderTargetView* const* rtv, ID3D11DepthStencilView* dsv, UINT slot, UINT nu, ID3D11UnorderedAccessView* const* uav, const UINT* counts) {
    const bool keep_r = nr == 0xFFFFFFFFu, keep_u = nu == 0xFFFFFFFFu;
    LOGF("OMSetRTAndUAV n=%u rtv=%s rtv0=%d dsv=%d slot=%u nuav=%u uav=%s uav0=%d counts=%s", nr, keep_r ? (rtv ? "ptr" : "null") : "-", !keep_r && nr ? idof(rtv[0]) : 0, idof(dsv),
         slot, nu, keep_u ? (uav ? "ptr" : "null") : "-", !keep_u && nu ? idof(uav[0]) : 0, counts_log(counts, keep_u ? 0 : nu).c_str());
}
static D3D11_DEVICE_CONTEXT_TYPE c_GetType(Fake* f) { return f->vtbl == vt_dctx ? D3D11_DEVICE_CONTEXT_DEFERRED : D3D11_DEVICE_CONTEXT_IMMEDIATE; }
static UINT c_GetContextFlags(Fake*) { return 0x5; }

// ---- Phase 4 fakes: deferred contexts and command lists, UAV clears, GS/CS readers
static HRESULT d_CreateDeferredContext(Fake*, UINT flags, ID3D11DeviceContext** out) {
    LOGF("CreateDeferredContext flags=%u out=%s", flags, out ? "ptr" : "null");
    return give(take_hr(), make(vt_dctx), out);
}
// Only a deferred context can finish a command list; an immediate one answers DXGI_ERROR_INVALID_CALL. A null output discards.
static HRESULT c_FinishCommandList(Fake* f, BOOL restore, ID3D11CommandList** out) {
    LOGF("FinishCommandList ctx=%d restore=%d out=%s", f->id, int(restore), out ? "ptr" : "null");
    HRESULT hr = f->vtbl == vt_dctx ? take_hr() : HRESULT(0x887A0001u);
    if (!out) return hr;
    return give(hr, make(vt_clist), out);
}
static void c_ExecuteCommandList(Fake*, ID3D11CommandList* list, BOOL restore) { LOGF("ExecuteCommandList list=%d restore=%d", idof(list), int(restore)); }
static UINT cl_GetContextFlags(Fake*) { return 0x7; }
static void c_ClearUnorderedAccessViewUint(Fake*, ID3D11UnorderedAccessView* v, const UINT values[4]) {
    LOGF("ClearUnorderedAccessViewUint uav=%d %u,%u,%u,%u", idof(v), values[0], values[1], values[2], values[3]);
}
static void c_ClearUnorderedAccessViewFloat(Fake*, ID3D11UnorderedAccessView* v, const FLOAT values[4]) {
    LOGF("ClearUnorderedAccessViewFloat uav=%d %.3f,%.3f,%.3f,%.3f", idof(v), double(values[0]), double(values[1]), double(values[2]), double(values[3]));
}
// What the fake GS (stage 0), CS (1), VS (2), PS (3), HS (4), DS (5) report bound; a slot past the array reads back unbound.
static struct {
    Fake *cb[6][4] = {}, *srv[6][4] = {}, *smp[6][4] = {}, *shader[6] = {}, *uav[4] = {}, *so[4] = {}; UINT classes = 0;
} g_bound;
#define STAGE_GET_FAKES(P, I) \
    static void c_##P##GetConstantBuffers(Fake*, UINT start, UINT n, ID3D11Buffer** v) { LOGF(#P "GetConstantBuffers start=%u n=%u", start, n); for (UINT i = 0; i < n; ++i) hand_out(start + i < 4 ? g_bound.cb[I][start + i] : nullptr, &v[i]); } \
    static void c_##P##GetShaderResources(Fake*, UINT start, UINT n, ID3D11ShaderResourceView** v) { LOGF(#P "GetShaderResources start=%u n=%u", start, n); for (UINT i = 0; i < n; ++i) hand_out(start + i < 4 ? g_bound.srv[I][start + i] : nullptr, &v[i]); } \
    static void c_##P##GetSamplers(Fake*, UINT start, UINT n, ID3D11SamplerState** v) { LOGF(#P "GetSamplers start=%u n=%u", start, n); for (UINT i = 0; i < n; ++i) hand_out(start + i < 4 ? g_bound.smp[I][start + i] : nullptr, &v[i]); }
STAGE_GET_FAKES(GS, 0)
STAGE_GET_FAKES(CS, 1)
STAGE_GET_FAKES(VS, 2)
STAGE_GET_FAKES(PS, 3)
STAGE_GET_FAKES(HS, 4)
STAGE_GET_FAKES(DS, 5)
// The bridge never asks for the instances themselves (it has no proxy for one), only for how many there are.
#define SHADER_GET_FAKE(P, I, SHADER) \
    static void c_##P##GetShader(Fake*, SHADER** sh, ID3D11ClassInstance** ci, UINT* n) { \
        LOGF(#P "GetShader shader=%s ci=%s n=%s", sh ? "ptr" : "null", ci ? "ptr" : "null", n ? "ptr" : "null"); \
        if (sh) hand_out(g_bound.shader[I], sh); \
        if (n) *n = g_bound.classes; }
SHADER_GET_FAKE(GS, 0, ID3D11GeometryShader)
SHADER_GET_FAKE(CS, 1, ID3D11ComputeShader)
SHADER_GET_FAKE(VS, 2, ID3D11VertexShader)
SHADER_GET_FAKE(PS, 3, ID3D11PixelShader)
SHADER_GET_FAKE(HS, 4, ID3D11HullShader)
SHADER_GET_FAKE(DS, 5, ID3D11DomainShader)
static void c_CSGetUnorderedAccessViews(Fake*, UINT start, UINT n, ID3D11UnorderedAccessView** v) {
    LOGF("CSGetUnorderedAccessViews start=%u n=%u", start, n);
    for (UINT i = 0; i < n; ++i) hand_out(start + i < 4 ? g_bound.uav[start + i] : nullptr, &v[i]);
}

// What the fake context reports bound, for the Get* readers.
static struct {
    std::vector<D3D11_VIEWPORT> viewports; std::vector<RECT> rects;
    Fake *rs = nullptr, *layout = nullptr, *index = nullptr, *rtv[3] = {}, *dsv = nullptr, *blend = nullptr, *depth_state = nullptr;
    Fake *vb[4] = {}; UINT vb_stride[4] = {}, vb_offset[4] = {};
    DXGI_FORMAT index_format = DXGI_FORMAT_UNKNOWN; UINT index_offset = 0; D3D11_PRIMITIVE_TOPOLOGY topology = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
    float factor[4] = {}; UINT mask = 0, stencil_ref = 0;
} g_st;
template<class T> static void fake_get_array(UINT* n, T* out, const std::vector<T>& bound) {
    if (out) for (UINT i = 0; i < *n; ++i) out[i] = i < bound.size() ? bound[i] : T{};   // an unbound entry reads back zero
    *n = UINT(bound.size());
}
static void c_RSGetViewports(Fake*, UINT* n, D3D11_VIEWPORT* v) { LOGF("RSGetViewports in=%u out=%s", *n, v ? "ptr" : "null"); fake_get_array(n, v, g_st.viewports); }
static void c_RSGetScissorRects(Fake*, UINT* n, D3D11_RECT* v) { LOGF("RSGetScissorRects in=%u out=%s", *n, v ? "ptr" : "null"); fake_get_array(n, v, g_st.rects); }
static void c_RSGetState(Fake*, ID3D11RasterizerState** out) { LOGF("RSGetState"); hand_out(g_st.rs, out); }
static void c_IAGetInputLayout(Fake*, ID3D11InputLayout** out) { LOGF("IAGetInputLayout"); hand_out(g_st.layout, out); }
static void c_IAGetPrimitiveTopology(Fake*, D3D11_PRIMITIVE_TOPOLOGY* t) { LOGF("IAGetPrimitiveTopology"); *t = g_st.topology; }
static void c_IAGetIndexBuffer(Fake*, ID3D11Buffer** b, DXGI_FORMAT* f, UINT* o) {
    LOGF("IAGetIndexBuffer buf=%s fmt=%s off=%s", b ? "ptr" : "null", f ? "ptr" : "null", o ? "ptr" : "null");
    if (b) hand_out(g_st.index, b);
    if (f) *f = g_st.index_format;
    if (o) *o = g_st.index_offset;
}
static void c_OMGetRenderTargets(Fake*, UINT n, ID3D11RenderTargetView** rtv, ID3D11DepthStencilView** dsv) {
    LOGF("OMGetRenderTargets n=%u rtv=%s dsv=%s", n, rtv ? "ptr" : "null", dsv ? "ptr" : "null");
    if (rtv) for (UINT i = 0; i < n; ++i) hand_out(i < 3 ? g_st.rtv[i] : nullptr, &rtv[i]);
    if (dsv) hand_out(g_st.dsv, dsv);
}
static void c_OMGetBlendState(Fake*, ID3D11BlendState** b, FLOAT factor[4], UINT* mask) {
    LOGF("OMGetBlendState state=%s factor=%s mask=%s", b ? "ptr" : "null", factor ? "ptr" : "null", mask ? "ptr" : "null");
    if (b) hand_out(g_st.blend, b);
    if (factor) std::memcpy(factor, g_st.factor, sizeof g_st.factor);
    if (mask) *mask = g_st.mask;
}
static void c_OMGetDepthStencilState(Fake*, ID3D11DepthStencilState** d, UINT* ref) {
    LOGF("OMGetDepthStencilState state=%s ref=%s", d ? "ptr" : "null", ref ? "ptr" : "null");
    if (d) hand_out(g_st.depth_state, d);
    if (ref) *ref = g_st.stencil_ref;
}

// ---- Phase 5 fakes: PrivateData, ExceptionMode, stream-out, MinLOD, CopyStructureCount, IA/OM/HS/DS
static HRESULT pd_GetPrivateData(Fake* f, REFGUID guid, UINT* size, void* data) {
    LOGF("GetPrivateData id=%d data=%s in=%u", f->id, data ? "ptr" : "null", *size);
    auto it = f->pdata.find(guid);
    if (it == f->pdata.end()) { *size = 0; return HRESULT(0x887A0002u); }
    const auto& v = it->second;
    if (!data) { *size = UINT(v.size()); return S_OK; }
    if (*size < v.size()) { *size = UINT(v.size()); return HRESULT(0x887A0003u); }
    if (!v.empty()) std::memcpy(data, v.data(), v.size());
    *size = UINT(v.size());
    return S_OK;
}
static HRESULT pd_SetPrivateData(Fake* f, REFGUID guid, UINT size, const void* data) {
    LOGF("SetPrivateData id=%d size=%u data=%s", f->id, size, data ? "ptr" : "null");
    if (!data) { f->pdata.erase(guid); return S_OK; }
    f->pdata[guid].assign(static_cast<const uint8_t*>(data), static_cast<const uint8_t*>(data) + size);
    return S_OK;
}
static HRESULT d_SetExceptionMode(Fake* f, UINT mode) { LOGF("SetExceptionMode mode=0x%x", mode); f->exception_mode = mode; return take_hr(); }
static UINT d_GetExceptionMode(Fake* f) { LOGF("GetExceptionMode"); return f->exception_mode; }
static HRESULT d_CreateHullShader(Fake*, const void* code, SIZE_T len, ID3D11ClassLinkage* link, ID3D11HullShader** out) {
    LOGF("CreateHullShader len=%zu first=%u link=%s", size_t(len), unsigned(static_cast<const uint8_t*>(code)[0]), link ? "set" : "null");
    return give(take_hr(), make(vt_child), out);
}
static HRESULT d_CreateDomainShader(Fake*, const void* code, SIZE_T len, ID3D11ClassLinkage* link, ID3D11DomainShader** out) {
    LOGF("CreateDomainShader len=%zu first=%u link=%s", size_t(len), unsigned(static_cast<const uint8_t*>(code)[0]), link ? "set" : "null");
    return give(take_hr(), make(vt_child), out);
}
static HRESULT d_CreateGeometryShaderWithStreamOutput(Fake*, const void* code, SIZE_T len, const D3D11_SO_DECLARATION_ENTRY* entries,
        UINT num_entries, const UINT* strides, UINT num_strides, UINT rasterized_stream, ID3D11ClassLinkage* link, ID3D11GeometryShader** out) {
    std::string es;
    for (UINT i = 0; i < num_entries; ++i)
        es += F(" [%u:%s#%u:%u+%u->%u]", entries[i].Stream, entries[i].SemanticName ? entries[i].SemanticName : "null",
                entries[i].SemanticIndex, unsigned(entries[i].StartComponent), unsigned(entries[i].ComponentCount), unsigned(entries[i].OutputSlot));
    std::string ss;
    for (UINT i = 0; i < num_strides; ++i) ss += F("%s%u", i ? "," : "", strides[i]);
    LOGF("CreateGSWithSO len=%zu first=%u entries=%u%s strides=%u(%s) rs=%u link=%s",
         size_t(len), unsigned(static_cast<const uint8_t*>(code)[0]), num_entries, es.c_str(), num_strides, ss.c_str(), rasterized_stream, link ? "set" : "null");
    return give(take_hr(), make(vt_child), out);
}
STAGE_FAKES(HS, ID3D11ShaderResourceView, ID3D11SamplerState, ID3D11Buffer)
STAGE_FAKES(DS, ID3D11ShaderResourceView, ID3D11SamplerState, ID3D11Buffer)
static void c_HSSetShader(Fake*, ID3D11HullShader* sh, ID3D11ClassInstance* const* ci, UINT n) { LOGF("HSSetShader shader=%d ci=%s n=%u", idof(sh), ci ? "set" : "null", n); }
static void c_DSSetShader(Fake*, ID3D11DomainShader* sh, ID3D11ClassInstance* const* ci, UINT n) { LOGF("DSSetShader shader=%d ci=%s n=%u", idof(sh), ci ? "set" : "null", n); }
static void c_SOSetTargets(Fake*, UINT n, ID3D11Buffer* const* v, const UINT* offsets) {
    LOGF("SOSetTargets n=%u v0=%d v1=%d offsets=%s", n, n > 0 ? idof(v[0]) : 0, n > 1 ? idof(v[1]) : 0, counts_log(offsets, n).c_str());
}
static void c_DrawAuto(Fake*) { LOGF("DrawAuto"); }
static void c_SOGetTargets(Fake*, UINT n, ID3D11Buffer** v) {
    LOGF("SOGetTargets n=%u", n);
    for (UINT i = 0; i < n; ++i) hand_out(i < 4 ? g_bound.so[i] : nullptr, &v[i]);
}
static void c_CopyStructureCount(Fake*, ID3D11Buffer* dst, UINT off, ID3D11UnorderedAccessView* src) {
    LOGF("CopyStructureCount dst=%d off=%u src=%d", idof(dst), off, idof(src));
}
static void c_SetResourceMinLOD(Fake*, ID3D11Resource* r, FLOAT lod) {
    LOGF("SetResourceMinLOD res=%d lod=%.3f", idof(r), double(lod));
    reinterpret_cast<Fake*>(r)->min_lod = lod;
}
static FLOAT c_GetResourceMinLOD(Fake*, ID3D11Resource* r) {
    LOGF("GetResourceMinLOD res=%d", idof(r));
    return reinterpret_cast<Fake*>(r)->min_lod;
}
static void c_IAGetVertexBuffers(Fake*, UINT start, UINT n, ID3D11Buffer** v, UINT* strides, UINT* offsets) {
    LOGF("IAGetVertexBuffers start=%u n=%u v=%s s=%s o=%s", start, n, v ? "ptr" : "null", strides ? "ptr" : "null", offsets ? "ptr" : "null");
    for (UINT i = 0; i < n; ++i) {
        const UINT slot = start + i;
        if (v) hand_out(slot < 4 ? g_st.vb[slot] : nullptr, &v[i]);
        if (strides) strides[i] = slot < 4 ? g_st.vb_stride[slot] : 0;
        if (offsets) offsets[i] = slot < 4 ? g_st.vb_offset[slot] : 0;
    }
}
static void c_OMGetRenderTargetsAndUnorderedAccessViews(Fake*, UINT nr, ID3D11RenderTargetView** rtv, ID3D11DepthStencilView** dsv,
        UINT uav_start, UINT nu, ID3D11UnorderedAccessView** uav) {
    LOGF("OMGetRTAndUAV nr=%u rtv=%s dsv=%s ustart=%u nu=%u uav=%s",
         nr, rtv ? "ptr" : "null", dsv ? "ptr" : "null", uav_start, nu, uav ? "ptr" : "null");
    if (rtv) for (UINT i = 0; i < nr; ++i) hand_out(i < 3 ? g_st.rtv[i] : nullptr, &rtv[i]);
    if (dsv) hand_out(g_st.dsv, dsv);
    if (uav) for (UINT i = 0; i < nu; ++i) hand_out(uav_start + i < 4 ? g_bound.uav[uav_start + i] : nullptr, &uav[i]);
}

// ---- Phase 6 fakes: DXGI factory, adapter, output and device. A fake's QueryInterface and GetParent hand out the objects
// named in its `qi` / `parent` (each with a reference), so a test builds the object graph a real host would have.
static const char* iid_name(REFIID iid) {
    static const struct { GUID id; const char* name; } names[] = {
        {__uuidof(IUnknown), "IUnknown"}, {__uuidof(IDXGIObject), "IDXGIObject"}, {__uuidof(IDXGIFactory), "IDXGIFactory"},
        {__uuidof(IDXGIFactory1), "IDXGIFactory1"}, {__uuidof(IDXGIAdapter), "IDXGIAdapter"}, {__uuidof(IDXGIAdapter1), "IDXGIAdapter1"},
        {__uuidof(IDXGIOutput), "IDXGIOutput"}, {__uuidof(IDXGIDevice), "IDXGIDevice"}, {__uuidof(IDXGIDevice1), "IDXGIDevice1"},
        {__uuidof(ID3D11Device), "ID3D11Device"}, {__uuidof(IDXGISwapChain), "IDXGISwapChain"}};
    for (const auto& n : names) if (IsEqualGUID(iid, n.id)) return n.name;
    return "other";
}
static HRESULT qi_lookup(Fake* f, REFIID iid, void** out) {
    *out = nullptr;
    for (auto& entry : f->qi) if (IsEqualGUID(iid, entry.first)) { ++entry.second->refs; *out = entry.second; return S_OK; }
    return E_NOINTERFACE;
}
static HRESULT x_QueryInterface(Fake* f, REFIID iid, void** out) { LOGF("QueryInterface id=%d iid=%s", f->id, iid_name(iid)); return qi_lookup(f, iid, out); }
static HRESULT x_GetParent(Fake* f, REFIID iid, void** out) {
    LOGF("GetParent id=%d iid=%s", f->id, iid_name(iid));
    *out = nullptr;
    return f->parent ? qi_lookup(f->parent, iid, out) : E_NOINTERFACE;
}
// Registers `object` as answering every IID in `iids`, itself.
static void answers(Fake* object, std::initializer_list<GUID> iids) { for (const GUID& g : iids) object->qi.push_back({g, object}); }
template<class T> static HRESULT enumerate(const std::vector<Fake*>& list, UINT i, T** out) {
    *out = nullptr;
    if (i >= list.size()) return HRESULT(0x887A0002u);   // DXGI_ERROR_NOT_FOUND
    hand_out(list[i], out); return S_OK;
}
static HRESULT x_EnumAdapters(Fake* f, UINT i, IDXGIAdapter** out) { LOGF("EnumAdapters id=%d i=%u", f->id, i); return enumerate(f->adapters, i, out); }
static HRESULT x_EnumAdapters1(Fake* f, UINT i, IDXGIAdapter1** out) { LOGF("EnumAdapters1 id=%d i=%u", f->id, i); return enumerate(f->adapters, i, out); }
static HRESULT x_EnumOutputs(Fake* f, UINT i, IDXGIOutput** out) { LOGF("EnumOutputs id=%d i=%u", f->id, i); return enumerate(f->outputs, i, out); }
static HRESULT x_MakeWindowAssociation(Fake* f, HWND w, UINT flags) { LOGF("MakeWindowAssociation id=%d hwnd=%llx flags=%u", f->id, (unsigned long long)uintptr_t(w), flags); f->window = w; return take_hr(); }
static HRESULT x_GetWindowAssociation(Fake* f, HWND* w) { LOGF("GetWindowAssociation id=%d", f->id); HRESULT hr = take_hr(); if (SUCCEEDED(hr)) *w = f->window; return hr; }
static Fake* g_chain = nullptr;   // the swap chain the last factory CreateSwapChain made
static HRESULT x_CreateSwapChain(Fake* f, IUnknown* device, DXGI_SWAP_CHAIN_DESC* d, IDXGISwapChain** out) {
    LOGF("FactoryCreateSwapChain id=%d device=%d %ux%u buffers=%u hwnd=%llx windowed=%d", f->id, idof(device), d->BufferDesc.Width, d->BufferDesc.Height, d->BufferCount,
         (unsigned long long)uintptr_t(d->OutputWindow), int(d->Windowed));
    HRESULT hr = take_hr(); g_chain = nullptr;
    if (SUCCEEDED(hr)) { g_chain = make(vt_swap); g_chain->parent = f; }
    return give(hr, g_chain, out);
}
static BOOL x_IsCurrent(Fake* f) { LOGF("IsCurrent id=%d", f->id); return f->current; }
static HRESULT a_GetDesc(Fake* f, DXGI_ADAPTER_DESC* d) {
    LOGF("AdapterGetDesc id=%d", f->id);
    HRESULT hr = take_hr(); if (FAILED(hr)) return hr;
    std::memcpy(d->Description, f->adesc.Description, sizeof d->Description);
    d->VendorId = f->adesc.VendorId; d->DeviceId = f->adesc.DeviceId; d->SubSysId = f->adesc.SubSysId; d->Revision = f->adesc.Revision;
    d->DedicatedVideoMemory = f->adesc.DedicatedVideoMemory; d->DedicatedSystemMemory = f->adesc.DedicatedSystemMemory;
    d->SharedSystemMemory = f->adesc.SharedSystemMemory; d->AdapterLuid = f->adesc.AdapterLuid;
    return hr;
}
static HRESULT a_GetDesc1(Fake* f, DXGI_ADAPTER_DESC1* d) { LOGF("AdapterGetDesc1 id=%d", f->id); HRESULT hr = take_hr(); if (SUCCEEDED(hr)) *d = f->adesc; return hr; }
static HRESULT a_CheckInterfaceSupport(Fake* f, REFGUID iid, LARGE_INTEGER* version) {
    LOGF("CheckInterfaceSupport id=%d iid=%s version=%s", f->id, iid_name(iid), version ? "ptr" : "null");
    HRESULT hr = take_hr(); if (SUCCEEDED(hr) && version) version->QuadPart = 0x000A000900080007ll;
    return hr;
}
static HRESULT o_GetDesc(Fake* f, DXGI_OUTPUT_DESC* d) { LOGF("OutputGetDesc id=%d", f->id); HRESULT hr = take_hr(); if (SUCCEEDED(hr)) *d = f->odesc; return hr; }
// DXGI's list contract: no array only counts; an array shorter than the list is filled and answers MORE_DATA; *n is left as asked.
static HRESULT o_GetDisplayModeList(Fake* f, DXGI_FORMAT fmt, UINT flags, UINT* n, DXGI_MODE_DESC* modes) {
    LOGF("GetDisplayModeList id=%d fmt=%u flags=%u n=%u modes=%s", f->id, unsigned(fmt), flags, *n, modes ? "ptr" : "null");
    HRESULT hr = take_hr(); if (FAILED(hr)) return hr;
    if (!modes) { *n = UINT(f->modes.size()); return S_OK; }
    for (UINT i = 0; i < *n && i < f->modes.size(); ++i) modes[i] = f->modes[i];
    if (*n < f->modes.size()) return HRESULT(0x887A0003u);   // DXGI_ERROR_MORE_DATA
    *n = UINT(f->modes.size()); return S_OK;
}
static HRESULT o_FindClosestMatchingMode(Fake* f, const DXGI_MODE_DESC* want, DXGI_MODE_DESC* closest, IUnknown* device) {
    LOGF("FindClosestMatchingMode id=%d %ux%u fmt=%u refresh=%u/%u device=%d", f->id, want->Width, want->Height, unsigned(want->Format), want->RefreshRate.Numerator, want->RefreshRate.Denominator, idof(device));
    HRESULT hr = take_hr(); if (FAILED(hr)) return hr;
    *closest = *want; closest->Width = 1920; closest->Height = 1080; closest->RefreshRate = {60000, 1000};
    return hr;
}
static HRESULT o_WaitForVBlank(Fake* f) { LOGF("WaitForVBlank id=%d", f->id); return take_hr(); }
static HRESULT g_GetAdapter(Fake* f, IDXGIAdapter** out) { LOGF("DeviceGetAdapter id=%d", f->id); HRESULT hr = take_hr(); *out = nullptr; if (SUCCEEDED(hr)) hand_out(f->adapters.at(0), out); return hr; }
static HRESULT g_QueryResourceResidency(Fake* f, IUnknown* const* res, DXGI_RESIDENCY* status, UINT n) {
    LOGF("QueryResourceResidency id=%d n=%u r0=%d r1=%d", f->id, n, n > 0 ? idof(res[0]) : 0, n > 1 ? idof(res[1]) : 0);
    HRESULT hr = take_hr(); if (FAILED(hr)) return hr;
    for (UINT i = 0; i < n; ++i) status[i] = DXGI_RESIDENCY(1 + i % 3);
    return hr;
}
static HRESULT g_SetGPUThreadPriority(Fake* f, INT p) { LOGF("SetGPUThreadPriority id=%d p=%d", f->id, int(p)); f->gpu_priority = p; return take_hr(); }
static HRESULT g_GetGPUThreadPriority(Fake* f, INT* p) { LOGF("GetGPUThreadPriority id=%d", f->id); HRESULT hr = take_hr(); if (SUCCEEDED(hr)) *p = f->gpu_priority; return hr; }
static HRESULT g_SetMaximumFrameLatency(Fake* f, UINT n) { LOGF("SetMaximumFrameLatency id=%d n=%u", f->id, n); f->latency = n; return take_hr(); }
static HRESULT g_GetMaximumFrameLatency(Fake* f, UINT* n) { LOGF("GetMaximumFrameLatency id=%d", f->id); HRESULT hr = take_hr(); if (SUCCEEDED(hr)) *n = f->latency; return hr; }
static HRESULT s_GetContainingOutput(Fake* f, IDXGIOutput** out) { LOGF("GetContainingOutput id=%d", f->id); HRESULT hr = take_hr(); *out = nullptr; if (SUCCEEDED(hr)) hand_out(f->contained, out); return hr; }

template<size_t N> static void fill(void* (&vt)[N]) {
    for (auto& s : vt) s = reinterpret_cast<void*>(&f_trap);
    vt[1] = reinterpret_cast<void*>(&f_AddRef); vt[2] = reinterpret_cast<void*>(&f_Release);
}
template<size_t N> static void put(void* (&vt)[N], const char* const (&names)[N], const char* name, void* fn) {
    for (size_t i = 0; i < N; ++i) if (!std::strcmp(names[i], name)) { vt[i] = fn; return; }
    ++failures; std::printf("X86-D3D11 FAIL: the fakes name a slot the tables lack: %s\n", name);
}
#define FN(f) reinterpret_cast<void*>(&f)
static void init_fakes() {
    fill(vt_dev); fill(vt_ctx); fill(vt_swap); fill(vt_buf); fill(vt_tex); fill(vt_view); fill(vt_query);
    put(vt_query, x86::kD3D11QueryNames, "GetDataSize", FN(q_GetDataSize)); put(vt_query, x86::kD3D11QueryNames, "GetDesc", FN(q_GetDesc));
    put(vt_dev, x86::kD3D11DeviceNames, "CreateBuffer", FN(d_CreateBuffer));
    const auto& dn = x86::kD3D11DeviceNames; const auto& cn = x86::kD3D11ContextNames;
    const auto& sn = x86::kD3D11SwapChainNames; const auto& rn = x86::kD3D11ResourceNames;
    put(vt_dev, dn, "CreateTexture2D", FN(d_CreateTexture2D)); put(vt_dev, dn, "CreateDepthStencilView", FN(d_CreateDepthStencilView));
    put(vt_dev, dn, "CreateQuery", FN(d_CreateQuery)); put(vt_dev, dn, "CheckMultisampleQualityLevels", FN(d_CheckMultisampleQualityLevels));
    put(vt_dev, dn, "GetCreationFlags", FN(d_GetCreationFlags)); put(vt_dev, dn, "GetDeviceRemovedReason", FN(d_GetDeviceRemovedReason));
    put(vt_buf, rn, "GetType", FN(r_GetType)); put(vt_buf, rn, "GetDesc", FN(r_GetDescBuffer));
    put(vt_tex, rn, "GetType", FN(r_GetType)); put(vt_tex, rn, "GetDesc", FN(r_GetDescTexture));
    put(vt_swap, sn, "SetFullscreenState", FN(s_SetFullscreenState)); put(vt_swap, sn, "GetFullscreenState", FN(s_GetFullscreenState));
    put(vt_swap, sn, "ResizeTarget", FN(s_ResizeTarget));
    put(vt_ctx, cn, "Map", FN(c_Map)); put(vt_ctx, cn, "Unmap", FN(c_Unmap)); put(vt_ctx, cn, "OMSetRenderTargets", FN(c_OMSetRenderTargets));
    put(vt_ctx, cn, "ClearDepthStencilView", FN(c_ClearDepthStencilView)); put(vt_ctx, cn, "UpdateSubresource", FN(c_UpdateSubresource));
    put(vt_ctx, cn, "DrawIndexedInstanced", FN(c_DrawIndexedInstanced)); put(vt_ctx, cn, "DrawInstanced", FN(c_DrawInstanced));
    put(vt_ctx, cn, "VSSetShaderResources", FN(c_VSSetShaderResources)); put(vt_ctx, cn, "VSSetSamplers", FN(c_VSSetSamplers));
    put(vt_ctx, cn, "Begin", FN(c_Begin)); put(vt_ctx, cn, "End", FN(c_End)); put(vt_ctx, cn, "GetData", FN(c_GetData));
    put(vt_ctx, cn, "CopySubresourceRegion", FN(c_CopySubresourceRegion)); put(vt_ctx, cn, "CopyResource", FN(c_CopyResource));
    put(vt_ctx, cn, "GenerateMips", FN(c_GenerateMips)); put(vt_ctx, cn, "ResolveSubresource", FN(c_ResolveSubresource));
    put(vt_ctx, cn, "ClearState", FN(c_ClearState)); put(vt_ctx, cn, "Flush", FN(c_Flush));

    // Phase 3
    fill(vt_tex1); fill(vt_tex3); fill(vt_child); fill(vt_state);
    const auto& vn = x86::kD3D11ViewNames; const auto& qn = x86::kD3D11QueryNames;
    const auto& chn = x86::kD3D11ChildNames; const auto& stn = x86::kD3D11StateNames;
    put(vt_tex1, rn, "GetType", FN(r_GetType)); put(vt_tex1, rn, "GetDesc", FN(r_GetDescTexture1D));
    put(vt_tex3, rn, "GetType", FN(r_GetType)); put(vt_tex3, rn, "GetDesc", FN(r_GetDescTexture3D));
    put(vt_buf, rn, "GetDevice", FN(ch_GetDevice)); put(vt_tex, rn, "GetDevice", FN(ch_GetDevice));
    put(vt_tex1, rn, "GetDevice", FN(ch_GetDevice)); put(vt_tex3, rn, "GetDevice", FN(ch_GetDevice));
    put(vt_view, vn, "GetDevice", FN(ch_GetDevice)); put(vt_view, vn, "GetResource", FN(v_GetResource)); put(vt_view, vn, "GetDesc", FN(v_GetDesc));
    put(vt_query, qn, "GetDevice", FN(ch_GetDevice)); put(vt_child, chn, "GetDevice", FN(ch_GetDevice));
    put(vt_state, stn, "GetDevice", FN(ch_GetDevice)); put(vt_state, stn, "GetDesc", FN(v_GetDesc));
    put(vt_ctx, cn, "GetDevice", FN(ch_GetDevice));
    put(vt_swap, sn, "GetDevice", FN(s_GetDevice));
    put(vt_dev, dn, "CreateTexture1D", FN(d_CreateTexture1D)); put(vt_dev, dn, "CreateTexture3D", FN(d_CreateTexture3D));
    put(vt_dev, dn, "CreateUnorderedAccessView", FN(d_CreateUnorderedAccessView));
    put(vt_dev, dn, "CreateGeometryShader", FN(d_CreateGeometryShader)); put(vt_dev, dn, "CreateComputeShader", FN(d_CreateComputeShader));
    put(vt_dev, dn, "CheckFeatureSupport", FN(d_CheckFeatureSupport));
    put(vt_ctx, cn, "GSSetConstantBuffers", FN(c_GSSetConstantBuffers)); put(vt_ctx, cn, "GSSetShader", FN(c_GSSetShader));
    put(vt_ctx, cn, "GSSetShaderResources", FN(c_GSSetShaderResources)); put(vt_ctx, cn, "GSSetSamplers", FN(c_GSSetSamplers));
    put(vt_ctx, cn, "CSSetShaderResources", FN(c_CSSetShaderResources)); put(vt_ctx, cn, "CSSetUnorderedAccessViews", FN(c_CSSetUnorderedAccessViews));
    put(vt_ctx, cn, "CSSetShader", FN(c_CSSetShader)); put(vt_ctx, cn, "CSSetSamplers", FN(c_CSSetSamplers));
    put(vt_ctx, cn, "CSSetConstantBuffers", FN(c_CSSetConstantBuffers));
    put(vt_ctx, cn, "Dispatch", FN(c_Dispatch)); put(vt_ctx, cn, "DispatchIndirect", FN(c_DispatchIndirect));
    put(vt_ctx, cn, "DrawIndexedInstancedIndirect", FN(c_DrawIndexedInstancedIndirect)); put(vt_ctx, cn, "DrawInstancedIndirect", FN(c_DrawInstancedIndirect));
    put(vt_ctx, cn, "OMSetRenderTargetsAndUnorderedAccessViews", FN(c_OMSetRenderTargetsAndUnorderedAccessViews));
    put(vt_ctx, cn, "GetType", FN(c_GetType)); put(vt_ctx, cn, "GetContextFlags", FN(c_GetContextFlags));
    put(vt_ctx, cn, "RSGetViewports", FN(c_RSGetViewports)); put(vt_ctx, cn, "RSGetScissorRects", FN(c_RSGetScissorRects));
    put(vt_ctx, cn, "RSGetState", FN(c_RSGetState)); put(vt_ctx, cn, "IAGetInputLayout", FN(c_IAGetInputLayout));
    put(vt_ctx, cn, "IAGetPrimitiveTopology", FN(c_IAGetPrimitiveTopology)); put(vt_ctx, cn, "IAGetIndexBuffer", FN(c_IAGetIndexBuffer));
    put(vt_ctx, cn, "OMGetRenderTargets", FN(c_OMGetRenderTargets)); put(vt_ctx, cn, "OMGetBlendState", FN(c_OMGetBlendState));
    put(vt_ctx, cn, "OMGetDepthStencilState", FN(c_OMGetDepthStencilState));

    // Phase 4
    fill(vt_clist); const auto& cln = x86::kD3D11CommandListNames;
    put(vt_clist, cln, "GetDevice", FN(ch_GetDevice)); put(vt_clist, cln, "GetContextFlags", FN(cl_GetContextFlags));
    put(vt_dev, dn, "CreateDeferredContext", FN(d_CreateDeferredContext));
    put(vt_ctx, cn, "FinishCommandList", FN(c_FinishCommandList)); put(vt_ctx, cn, "ExecuteCommandList", FN(c_ExecuteCommandList));
    put(vt_ctx, cn, "ClearUnorderedAccessViewUint", FN(c_ClearUnorderedAccessViewUint)); put(vt_ctx, cn, "ClearUnorderedAccessViewFloat", FN(c_ClearUnorderedAccessViewFloat));
    put(vt_ctx, cn, "GSGetConstantBuffers", FN(c_GSGetConstantBuffers)); put(vt_ctx, cn, "GSGetShader", FN(c_GSGetShader));
    put(vt_ctx, cn, "GSGetShaderResources", FN(c_GSGetShaderResources)); put(vt_ctx, cn, "GSGetSamplers", FN(c_GSGetSamplers));
    put(vt_ctx, cn, "CSGetShaderResources", FN(c_CSGetShaderResources)); put(vt_ctx, cn, "CSGetUnorderedAccessViews", FN(c_CSGetUnorderedAccessViews));
    put(vt_ctx, cn, "CSGetShader", FN(c_CSGetShader)); put(vt_ctx, cn, "CSGetSamplers", FN(c_CSGetSamplers));
    put(vt_ctx, cn, "CSGetConstantBuffers", FN(c_CSGetConstantBuffers));

    // Phase 5
    put(vt_buf, rn, "GetPrivateData", FN(pd_GetPrivateData)); put(vt_buf, rn, "SetPrivateData", FN(pd_SetPrivateData));
    put(vt_tex, rn, "GetPrivateData", FN(pd_GetPrivateData)); put(vt_tex, rn, "SetPrivateData", FN(pd_SetPrivateData));
    put(vt_tex1, rn, "GetPrivateData", FN(pd_GetPrivateData)); put(vt_tex1, rn, "SetPrivateData", FN(pd_SetPrivateData));
    put(vt_tex3, rn, "GetPrivateData", FN(pd_GetPrivateData)); put(vt_tex3, rn, "SetPrivateData", FN(pd_SetPrivateData));
    put(vt_view, vn, "GetPrivateData", FN(pd_GetPrivateData)); put(vt_view, vn, "SetPrivateData", FN(pd_SetPrivateData));
    put(vt_query, qn, "GetPrivateData", FN(pd_GetPrivateData)); put(vt_query, qn, "SetPrivateData", FN(pd_SetPrivateData));
    put(vt_child, chn, "GetPrivateData", FN(pd_GetPrivateData)); put(vt_child, chn, "SetPrivateData", FN(pd_SetPrivateData));
    put(vt_state, stn, "GetPrivateData", FN(pd_GetPrivateData)); put(vt_state, stn, "SetPrivateData", FN(pd_SetPrivateData));
    put(vt_clist, cln, "GetPrivateData", FN(pd_GetPrivateData)); put(vt_clist, cln, "SetPrivateData", FN(pd_SetPrivateData));
    put(vt_ctx, cn, "GetPrivateData", FN(pd_GetPrivateData)); put(vt_ctx, cn, "SetPrivateData", FN(pd_SetPrivateData));
    put(vt_dev, dn, "GetPrivateData", FN(pd_GetPrivateData)); put(vt_dev, dn, "SetPrivateData", FN(pd_SetPrivateData));
    put(vt_swap, sn, "GetPrivateData", FN(pd_GetPrivateData)); put(vt_swap, sn, "SetPrivateData", FN(pd_SetPrivateData));
    put(vt_dev, dn, "SetExceptionMode", FN(d_SetExceptionMode)); put(vt_dev, dn, "GetExceptionMode", FN(d_GetExceptionMode));
    put(vt_dev, dn, "CreateHullShader", FN(d_CreateHullShader)); put(vt_dev, dn, "CreateDomainShader", FN(d_CreateDomainShader));
    put(vt_dev, dn, "CreateGeometryShaderWithStreamOutput", FN(d_CreateGeometryShaderWithStreamOutput));
    put(vt_ctx, cn, "VSGetConstantBuffers", FN(c_VSGetConstantBuffers)); put(vt_ctx, cn, "PSGetShaderResources", FN(c_PSGetShaderResources));
    put(vt_ctx, cn, "PSGetShader", FN(c_PSGetShader)); put(vt_ctx, cn, "PSGetSamplers", FN(c_PSGetSamplers));
    put(vt_ctx, cn, "VSGetShader", FN(c_VSGetShader)); put(vt_ctx, cn, "PSGetConstantBuffers", FN(c_PSGetConstantBuffers));
    put(vt_ctx, cn, "VSGetShaderResources", FN(c_VSGetShaderResources)); put(vt_ctx, cn, "VSGetSamplers", FN(c_VSGetSamplers));
    put(vt_ctx, cn, "IAGetVertexBuffers", FN(c_IAGetVertexBuffers));
    put(vt_ctx, cn, "OMGetRenderTargetsAndUnorderedAccessViews", FN(c_OMGetRenderTargetsAndUnorderedAccessViews));
    put(vt_ctx, cn, "SOSetTargets", FN(c_SOSetTargets)); put(vt_ctx, cn, "DrawAuto", FN(c_DrawAuto));
    put(vt_ctx, cn, "SOGetTargets", FN(c_SOGetTargets)); put(vt_ctx, cn, "CopyStructureCount", FN(c_CopyStructureCount));
    put(vt_ctx, cn, "SetResourceMinLOD", FN(c_SetResourceMinLOD)); put(vt_ctx, cn, "GetResourceMinLOD", FN(c_GetResourceMinLOD));
    put(vt_ctx, cn, "HSSetShaderResources", FN(c_HSSetShaderResources)); put(vt_ctx, cn, "HSSetShader", FN(c_HSSetShader));
    put(vt_ctx, cn, "HSSetSamplers", FN(c_HSSetSamplers)); put(vt_ctx, cn, "HSSetConstantBuffers", FN(c_HSSetConstantBuffers));
    put(vt_ctx, cn, "DSSetShaderResources", FN(c_DSSetShaderResources)); put(vt_ctx, cn, "DSSetShader", FN(c_DSSetShader));
    put(vt_ctx, cn, "DSSetSamplers", FN(c_DSSetSamplers)); put(vt_ctx, cn, "DSSetConstantBuffers", FN(c_DSSetConstantBuffers));
    put(vt_ctx, cn, "HSGetShaderResources", FN(c_HSGetShaderResources)); put(vt_ctx, cn, "HSGetShader", FN(c_HSGetShader));
    put(vt_ctx, cn, "HSGetSamplers", FN(c_HSGetSamplers)); put(vt_ctx, cn, "HSGetConstantBuffers", FN(c_HSGetConstantBuffers));
    put(vt_ctx, cn, "DSGetShaderResources", FN(c_DSGetShaderResources)); put(vt_ctx, cn, "DSGetShader", FN(c_DSGetShader));
    put(vt_ctx, cn, "DSGetSamplers", FN(c_DSGetSamplers)); put(vt_ctx, cn, "DSGetConstantBuffers", FN(c_DSGetConstantBuffers));
    std::memcpy(vt_dctx, vt_ctx, sizeof vt_ctx);   // a deferred context records through the same fakes

    // Phase 6
    fill(vt_factory); fill(vt_factory1); fill(vt_adapter); fill(vt_adapter1); fill(vt_output); fill(vt_dxgidev); fill(vt_dxgidev1);
    vt_dev[0] = FN(x_QueryInterface);
    put(vt_swap, sn, "GetParent", FN(x_GetParent)); put(vt_swap, sn, "GetContainingOutput", FN(s_GetContainingOutput));
#define DXGI_OBJECT(vt, names) vt[0] = FN(x_QueryInterface); put(vt, names, "GetParent", FN(x_GetParent)); \
    put(vt, names, "SetPrivateData", FN(pd_SetPrivateData)); put(vt, names, "GetPrivateData", FN(pd_GetPrivateData))
#define DXGI_FACTORY(vt, names) DXGI_OBJECT(vt, names); put(vt, names, "EnumAdapters", FN(x_EnumAdapters)); \
    put(vt, names, "MakeWindowAssociation", FN(x_MakeWindowAssociation)); put(vt, names, "GetWindowAssociation", FN(x_GetWindowAssociation)); \
    put(vt, names, "CreateSwapChain", FN(x_CreateSwapChain))
#define DXGI_ADAPTER(vt, names) DXGI_OBJECT(vt, names); put(vt, names, "EnumOutputs", FN(x_EnumOutputs)); \
    put(vt, names, "GetDesc", FN(a_GetDesc)); put(vt, names, "CheckInterfaceSupport", FN(a_CheckInterfaceSupport))
#define DXGI_DEVICE(vt, names) DXGI_OBJECT(vt, names); put(vt, names, "GetAdapter", FN(g_GetAdapter)); \
    put(vt, names, "QueryResourceResidency", FN(g_QueryResourceResidency)); put(vt, names, "SetGPUThreadPriority", FN(g_SetGPUThreadPriority)); \
    put(vt, names, "GetGPUThreadPriority", FN(g_GetGPUThreadPriority))
    DXGI_FACTORY(vt_factory, x86::kDxgiFactoryNames);
    DXGI_FACTORY(vt_factory1, x86::kDxgiFactory1Names);
    put(vt_factory1, x86::kDxgiFactory1Names, "EnumAdapters1", FN(x_EnumAdapters1)); put(vt_factory1, x86::kDxgiFactory1Names, "IsCurrent", FN(x_IsCurrent));
    DXGI_ADAPTER(vt_adapter, x86::kDxgiAdapterNames);
    DXGI_ADAPTER(vt_adapter1, x86::kDxgiAdapter1Names);
    put(vt_adapter1, x86::kDxgiAdapter1Names, "GetDesc1", FN(a_GetDesc1));
    DXGI_OBJECT(vt_output, x86::kDxgiOutputNames);
    put(vt_output, x86::kDxgiOutputNames, "GetDesc", FN(o_GetDesc)); put(vt_output, x86::kDxgiOutputNames, "GetDisplayModeList", FN(o_GetDisplayModeList));
    put(vt_output, x86::kDxgiOutputNames, "FindClosestMatchingMode", FN(o_FindClosestMatchingMode)); put(vt_output, x86::kDxgiOutputNames, "WaitForVBlank", FN(o_WaitForVBlank));
    DXGI_DEVICE(vt_dxgidev, x86::kDxgiDeviceNames);
    DXGI_DEVICE(vt_dxgidev1, x86::kDxgiDevice1Names);
    put(vt_dxgidev1, x86::kDxgiDevice1Names, "SetMaximumFrameLatency", FN(g_SetMaximumFrameLatency)); put(vt_dxgidev1, x86::kDxgiDevice1Names, "GetMaximumFrameLatency", FN(g_GetMaximumFrameLatency));
#undef DXGI_DEVICE
#undef DXGI_ADAPTER
#undef DXGI_FACTORY
#undef DXGI_OBJECT
}

// A flat guest: stack, a data window, and a probe window that ends at an unmapped page, so a
// marshaller that reads one byte too many faults and one that reads one too few does not reach
// a byte that was placed on the unmapped page.
struct Env {
    x86::Memory mem; x86::ThunkTable thunks; x86::Host host; x86::Cpu cpu{mem, thunks};
    static constexpr uint32_t STACK = 0x30000, DATA = 0x40000, DATA_END = 0x140000, PROBE = 0x200000, PROBE_END = 0x220000;
    uint32_t top = DATA;
    Env() {
        thunks.base = 0x7FFC0000; x86::map_thunk_page(mem, thunks);
        mem.map(STACK, 0x1000, x86::PROT_R | x86::PROT_W); mem.map(DATA, DATA_END - DATA, x86::PROT_R | x86::PROT_W);
        mem.map(PROBE, PROBE_END - PROBE, x86::PROT_R | x86::PROT_W);
        host.tee = [](const std::string& s) { g_gaps.push_back(s); };
        x86::register_d3d11_com(host.com, host);
    }
    uint32_t put(const void* p, uint32_t n) { uint32_t a = (top + 15) & ~15u; mem.write_bytes(a, p, n); top = a + n; return a; }
    uint32_t alloc(uint32_t n) { std::vector<uint8_t> z(n); return put(z.data(), n); }
    uint32_t words(const std::vector<uint32_t>& w) { return put(w.data(), uint32_t(w.size() * 4)); }
    // `shift` bytes of `data` land on the unmapped page, so reading all of it must fault.
    uint32_t at_end(const std::vector<uint8_t>& data, uint32_t shift = 0) {
        uint32_t n = uint32_t(data.size()), at = PROBE_END - n + shift;
        mem.write_bytes(at, data.data(), n - shift); return at;
    }
    uint32_t proxy(const char* iface, Fake* f) { return host.com.create(cpu, iface, f, [f] { ++f->refs; }, [f] { --f->refs; }); }
    uint32_t call(const char* iface, unsigned slot, std::initializer_list<uint32_t> args) {
        const auto& m = host.com.by_name(iface).methods.at(slot);
        EXPECT(m.argc == args.size(), "%s slot %u registered argc %u, call passes %zu", iface, slot, m.argc, args.size());
        cpu.reg[x86::ESP] = STACK + 0x800; unsigned i = 0;
        for (uint32_t a : args) mem.w32(cpu.reg[x86::ESP] + 4 + 4 * i++, a);
        try { return m.fn(host.com.by_guest(*args.begin()), cpu); }
        catch (const std::exception& ex) {
            if (g_expect_fault) throw;
            ++failures; std::printf("X86-D3D11 FAIL: %s slot %u threw: %s\n", iface, slot, ex.what()); return 0xDEADC0DEu;
        }
    }
    const char* iface_of(uint32_t slot_addr) { uint32_t g = mem.r32(slot_addr); return g ? host.com.by_guest(g).iface : ""; }
};

static std::string subs_log(const std::vector<std::pair<uint32_t, uint32_t>>& subs) {
    std::string s; for (size_t i = 0; i < subs.size(); ++i) s += F(" [%u:%u:%u]", subs[i].first, unsigned(0x1000 + i), unsigned(i + 1));
    return F(" init=%zu", subs.size()) + s;
}

static void test_routes() {
    init_fakes();
    Env e;
    Fake* dev = make(vt_dev); Fake* ctx = make(vt_ctx); Fake* swap = make(vt_swap);
    const uint32_t dev_g = e.proxy("ID3D11Device", dev), ctx_g = e.proxy("ID3D11DeviceContext", ctx), sw_g = e.proxy("IDXGISwapChain", swap);
    Fake* buf = make(vt_buf); buf->dim = D3D11_RESOURCE_DIMENSION_BUFFER;
    buf->buf.ByteWidth = 64; buf->buf.Usage = D3D11_USAGE_DYNAMIC; buf->buf.BindFlags = D3D11_BIND_VERTEX_BUFFER; buf->buf.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    buf->mem.assign(64, 0xAA); buf->row_pitch = 64;
    Fake* tex = make(vt_tex); tex->dim = D3D11_RESOURCE_DIMENSION_TEXTURE2D;   // 16x16 RGBA8, 3 mips, 2 slices: 6 subresources
    tex->tex.Width = 16; tex->tex.Height = 16; tex->tex.MipLevels = 3; tex->tex.ArraySize = 2; tex->tex.Format = DXGI_FORMAT_R8G8B8A8_UNORM; tex->tex.SampleDesc.Count = 1;
    tex->mem.assign(1024, 0xAA); tex->row_pitch = 64;
    Fake* bc = make(vt_tex); bc->dim = D3D11_RESOURCE_DIMENSION_TEXTURE2D;     // 16x16 BC3: 4 block rows of 64 bytes
    bc->tex.Width = 16; bc->tex.Height = 16; bc->tex.MipLevels = 1; bc->tex.ArraySize = 1; bc->tex.Format = DXGI_FORMAT_BC3_UNORM; bc->tex.SampleDesc.Count = 1;
    bc->mem.assign(1024, 0xAA); bc->row_pitch = 64;
    const uint32_t buf_g = e.proxy("ID3D11Buffer", buf), tex_g = e.proxy("ID3D11Texture2D", tex), bc_g = e.proxy("ID3D11Texture2D", bc);
    Fake* nv = make(vt_tex); nv->dim = D3D11_RESOURCE_DIMENSION_TEXTURE2D;    // a planar video format has no row size to bridge
    nv->tex.Width = 16; nv->tex.Height = 16; nv->tex.MipLevels = 1; nv->tex.ArraySize = 1; nv->tex.Format = DXGI_FORMAT(103); nv->tex.SampleDesc.Count = 1;
    const uint32_t nv_g = e.proxy("ID3D11Texture2D", nv);
    Fake* dsv = make(vt_view); Fake* rtv = make(vt_view); Fake* srv = make(vt_view); Fake* srv2 = make(vt_view); Fake* smp = make(vt_view);
    Fake* qry = make(vt_query); qry->qdesc.Query = D3D11_QUERY_OCCLUSION;
    const uint32_t dsv_g = e.proxy("ID3D11DepthStencilView", dsv), rtv_g = e.proxy("ID3D11RenderTargetView", rtv);
    const uint32_t srv_g = e.proxy("ID3D11ShaderResourceView", srv), srv2_g = e.proxy("ID3D11ShaderResourceView", srv2);
    const uint32_t smp_g = e.proxy("ID3D11SamplerState", smp), qry_g = e.proxy("ID3D11Query", qry);
    uint32_t r, out = e.alloc(4);

    // ---- CreateDepthStencilView (device slot 10)
    r = e.call("ID3D11Device", 10, {dev_g, tex_g, e.words({45, 3, 0, 0, 0, 0}), out});
    HR(r, S_OK); LOG(F("CreateDepthStencilView res=%d fmt=45 dim=3", tex->id));
    EXPECT(std::string(e.iface_of(out)) == "ID3D11DepthStencilView", "DSV proxy is %s", e.iface_of(out));
    r = e.call("ID3D11Device", 10, {dev_g, tex_g, 0, out});
    HR(r, S_OK); LOG(F("CreateDepthStencilView res=%d desc=null", tex->id));
    r = e.call("ID3D11Device", 10, {dev_g, tex_g, 0, 0}); HR(r, S_FALSE);   // validation-only: a null output reaches the host
    LOG(F("CreateDepthStencilView res=%d desc=null", tex->id));
    {   // a bad guest output pointer faults before a proxy takes the host object, which is released, not leaked
        const unsigned live = e.host.com.live();
        EXPECT(faults([&] { e.call("ID3D11Device", 10, {dev_g, tex_g, 0, 0xDEAD0000u}); }), "a bad output pointer faults");
        LOG(F("CreateDepthStencilView res=%d desc=null", tex->id));
        EXPECT(g_pool.back().refs == 0 && e.host.com.live() == live, "bad output pointer leaked: refs=%d live %u -> %u", g_pool.back().refs, live, e.host.com.live());
    }
    e.mem.w32(out, 0x1234); g_hr = E_INVALIDARG;
    r = e.call("ID3D11Device", 10, {dev_g, tex_g, 0, out});
    HR(r, E_INVALIDARG); LOG(F("CreateDepthStencilView res=%d desc=null", tex->id)); EXPECT(e.mem.r32(out) == 0, "failed create leaves a null out");

    // ---- OMSetRenderTargets with a depth-stencil view (slot 33), ClearDepthStencilView (slot 53)
    uint32_t rtvs = e.words({rtv_g});
    r = e.call("ID3D11DeviceContext", 33, {ctx_g, 1, rtvs, dsv_g}); LOG(F("OMSetRenderTargets n=1 rtv0=%d dsv=%d", rtv->id, dsv->id));
    r = e.call("ID3D11DeviceContext", 33, {ctx_g, 1, rtvs, 0}); LOG(F("OMSetRenderTargets n=1 rtv0=%d dsv=0", rtv->id));
    r = e.call("ID3D11DeviceContext", 33, {ctx_g, 0, 0, dsv_g}); LOG(F("OMSetRenderTargets n=0 rtv0=0 dsv=%d", dsv->id));
    r = e.call("ID3D11DeviceContext", 53, {ctx_g, dsv_g, 3, fbits(0.5f), 0xFFFFFF7Fu});
    LOG(F("ClearDepthStencilView dsv=%d flags=3 depth=0.500 stencil=127", dsv->id));   // the high bytes of the stencil slot are ignored
    r = e.call("ID3D11DeviceContext", 53, {ctx_g, dsv_g, 1, fbits(1.0f), 0}); LOG(F("ClearDepthStencilView dsv=%d flags=1 depth=1.000 stencil=0", dsv->id));
    r = e.call("ID3D11DeviceContext", 53, {ctx_g, 0, 1, fbits(1.0f), 0}); HR(r, E_POINTER); LOG();

    // ---- CreateTexture2D initial data (device slot 5): every mip of every slice
    auto make_init = [&](const std::vector<std::pair<uint32_t, uint32_t>>& subs, uint32_t shift) {   // {pitch, bytes}
        std::vector<uint32_t> w;
        for (size_t i = 0; i < subs.size(); ++i) {
            std::vector<uint8_t> d(subs[i].second, uint8_t(i + 1));
            uint32_t at = i + 1 == subs.size() ? e.at_end(d, shift) : e.put(d.data(), uint32_t(d.size()));
            w.insert(w.end(), {at, subs[i].first, uint32_t(0x1000 + i)});
        }
        return e.put(w.data(), uint32_t(w.size() * 4));
    };
    auto tex_desc = [&](uint32_t w, uint32_t h, uint32_t mips, uint32_t arr, uint32_t fmt) { return e.words({w, h, mips, arr, fmt, 1, 0, 0, 8, 0, 0}); };
    auto create_tex = [&](uint32_t w, uint32_t h, uint32_t mips, uint32_t arr, uint32_t fmt, const std::vector<std::pair<uint32_t, uint32_t>>& subs, uint32_t shift) {
        return e.call("ID3D11Device", 5, {dev_g, tex_desc(w, h, mips, arr, fmt), make_init(subs, shift), out});
    };
    {   // 8x8 RGBA8, 4 mips, 2 slices: 8 entries, mip-major within each slice
        std::vector<std::pair<uint32_t, uint32_t>> s = {{32, 256}, {16, 64}, {8, 16}, {4, 4}, {32, 256}, {16, 64}, {8, 16}, {4, 4}};
        e.mem.w32(out, 0); r = create_tex(8, 8, 4, 2, 28, s, 0);
        HR(r, S_OK); LOG("CreateTexture2D 8x8 mips=4 arr=2 fmt=28" + subs_log(s));
        EXPECT(std::string(e.iface_of(out)) == "ID3D11Texture2D", "texture proxy is %s", e.iface_of(out));
        EXPECT(faults([&] { create_tex(8, 8, 4, 2, 28, s, 1); }), "the last subresource is read in full"); g_log.clear();
    }
    {   // MipLevels 0 is the full chain from max(Width, Height): 16x4 is 16,8,4,2,1 wide
        std::vector<std::pair<uint32_t, uint32_t>> s = {{64, 256}, {32, 64}, {16, 16}, {8, 8}, {4, 4}};
        r = create_tex(16, 4, 0, 1, 28, s, 0); HR(r, S_OK); LOG("CreateTexture2D 16x4 mips=0 arr=1 fmt=28" + subs_log(s));
    }
    {   // BC3: 8x8 is 2 block rows of 32 bytes; the 4x4 mip is one row of 16
        std::vector<std::pair<uint32_t, uint32_t>> s = {{32, 64}, {16, 16}};
        r = create_tex(8, 8, 2, 1, 77, s, 0); HR(r, S_OK); LOG("CreateTexture2D 8x8 mips=2 arr=1 fmt=77" + subs_log(s));
        EXPECT(faults([&] { create_tex(8, 8, 2, 1, 77, s, 1); }), "BC3 data is read to its last block row"); g_log.clear();
    }
    {   // BC mips below 4x4 still take one whole block: an 8x8 base is 8, 4, 2, 1 wide
        std::vector<std::pair<uint32_t, uint32_t>> s = {{32, 64}, {16, 16}, {16, 16}, {16, 16}};
        r = create_tex(8, 8, 4, 1, 77, s, 0); HR(r, S_OK); LOG("CreateTexture2D 8x8 mips=4 arr=1 fmt=77" + subs_log(s));
        EXPECT(faults([&] { create_tex(8, 8, 4, 1, 77, s, 1); }), "the 1x1 BC3 mip is a whole block"); g_log.clear();
        std::vector<std::pair<uint32_t, uint32_t>> b = {{16, 32}, {8, 8}, {8, 8}, {8, 8}};   // BC1 blocks are 8 bytes
        r = create_tex(8, 8, 4, 1, 71, b, 0); HR(r, S_OK); LOG("CreateTexture2D 8x8 mips=4 arr=1 fmt=71" + subs_log(b));
        EXPECT(faults([&] { create_tex(8, 8, 4, 1, 71, b, 1); }), "the 1x1 BC1 mip is a whole block"); g_log.clear();
    }
    {   // the last row spans only its texels: 8x8 BC3 at a 64-byte pitch is (2 - 1) * 64 + 32 = 96 bytes, not 128
        std::vector<std::pair<uint32_t, uint32_t>> s = {{64, 96}};
        r = create_tex(8, 8, 1, 1, 77, s, 0); HR(r, S_OK); LOG("CreateTexture2D 8x8 mips=1 arr=1 fmt=77" + subs_log(s));
        EXPECT(faults([&] { create_tex(8, 8, 1, 1, 77, s, 1); }), "the last block row's bytes are read"); g_log.clear();
        std::vector<std::pair<uint32_t, uint32_t>> rgba = {{64, 96}};   // 8x2 RGBA8 at a 64-byte pitch: 64 + 32
        r = create_tex(8, 2, 1, 1, 28, rgba, 0); HR(r, S_OK); LOG("CreateTexture2D 8x2 mips=1 arr=1 fmt=28" + subs_log(rgba));
    }
    {   // one subresource still works, and no data still reaches the host as null
        std::vector<std::pair<uint32_t, uint32_t>> s = {{16, 64}};
        r = create_tex(4, 4, 1, 1, 28, s, 0); HR(r, S_OK); LOG("CreateTexture2D 4x4 mips=1 arr=1 fmt=28" + subs_log(s));
        r = e.call("ID3D11Device", 5, {dev_g, tex_desc(4, 4, 1, 1, 28), 0, out}); HR(r, S_OK); LOG("CreateTexture2D 4x4 mips=1 arr=1 fmt=28 init=null");
    }
    {   // invalid input never reaches the host
        uint32_t good = e.put(std::vector<uint8_t>(64, 1).data(), 64);
        r = e.call("ID3D11Device", 5, {dev_g, tex_desc(4, 4, 1, 1, 28), e.words({0, 16, 0}), out}); HR(r, E_INVALIDARG);   // null pSysMem
        r = e.call("ID3D11Device", 5, {dev_g, tex_desc(4, 4, 1, 1, 28), e.words({good, 0, 0}), out}); HR(r, E_INVALIDARG);   // zero pitch
        r = e.call("ID3D11Device", 5, {dev_g, tex_desc(4, 4, 16, 1, 28), e.words({good, 16, 0}), out}); HR(r, E_INVALIDARG);   // 16 mips
        r = e.call("ID3D11Device", 5, {dev_g, tex_desc(4, 4, 1, 2049, 28), e.words({good, 16, 0}), out}); HR(r, E_INVALIDARG);   // 2049 slices
        r = e.call("ID3D11Device", 5, {dev_g, tex_desc(0, 4, 1, 1, 28), e.words({good, 16, 0}), out}); HR(r, E_INVALIDARG);   // empty
        r = e.call("ID3D11Device", 5, {dev_g, tex_desc(4096, 4096, 1, 1, 28), e.words({good, 16384, 0}), out}); HR(r, E_INVALIDARG);   // 64 MiB > guest window
        r = e.call("ID3D11Device", 5, {dev_g, tex_desc(4, 4, 1, 1, 28), e.words({good, 8, 0}), out}); HR(r, E_INVALIDARG);   // pitch 8 < the 16-byte row
        r = e.call("ID3D11Device", 5, {dev_g, tex_desc(8, 8, 1, 1, 77), e.words({good, 16, 0}), out}); HR(r, E_INVALIDARG);   // BC3 pitch 16 < the 32-byte block row
        g_gaps.clear(); r = e.call("ID3D11Device", 5, {dev_g, tex_desc(4, 4, 1, 1, 103), e.words({good, 16, 0}), out});   // NV12 is planar
        HR(r, x86::D3D11_GAP_HRESULT);
        EXPECT(g_gaps.size() == 1 && g_gaps[0] == "x86 D3D11 gap: ID3D11Device::CreateTexture2D initial data format", "gap line %s", g_gaps.empty() ? "(none)" : g_gaps[0].c_str());
        LOG();
        r = e.call("ID3D11Device", 5, {dev_g, tex_desc(4, 4, 1, 1, 28), 0, 0}); HR(r, S_FALSE);   // validation-only
        LOG("CreateTexture2D 4x4 mips=1 arr=1 fmt=28 init=null");
        std::vector<std::pair<uint32_t, uint32_t>> s = {{16, 64}};
        e.mem.w32(out, 0x1234); g_hr = E_OUTOFMEMORY; r = create_tex(4, 4, 1, 1, 28, s, 0);
        HR(r, E_OUTOFMEMORY); LOG("CreateTexture2D 4x4 mips=1 arr=1 fmt=28" + subs_log(s)); EXPECT(e.mem.r32(out) == 0, "failed create leaves a null out");
    }

    // ---- UpdateSubresource with a destination box (slot 48): {this, dst, sub, box, src, rowpitch, depthpitch}
    auto update = [&](uint32_t dst, uint32_t sub, const std::vector<uint32_t>& box, uint32_t bytes, uint32_t pitch, uint32_t shift) {
        std::vector<uint8_t> d(bytes, 0x77);
        return e.call("ID3D11DeviceContext", 48, {ctx_g, dst, sub, box.empty() ? 0 : e.words(box), e.at_end(d, shift), pitch, 0});
    };
    r = update(buf_g, 0, {8, 0, 0, 24, 1, 1}, 16, 0, 0);   // a buffer box is byte offsets: 16 bytes
    HR(r, S_OK); LOG(F("UpdateSubresource dst=%d sub=0 box=8,0,0,24,1,1 rp=0 dp=0 first=119", buf->id));
    EXPECT(faults([&] { update(buf_g, 0, {8, 0, 0, 24, 1, 1}, 16, 0, 1); }), "buffer box reads right - left bytes"); g_log.clear();
    r = update(buf_g, 0, {}, 64, 0, 0); HR(r, S_OK); LOG(F("UpdateSubresource dst=%d sub=0 box=null rp=0 dp=0 first=119", buf->id));
    r = update(tex_g, 0, {4, 4, 0, 12, 8, 1}, 128, 32, 0);   // 8x4 texels of RGBA8 in a 32-byte pitch
    HR(r, S_OK); LOG(F("UpdateSubresource dst=%d sub=0 box=4,4,0,12,8,1 rp=32 dp=0 first=119", tex->id));
    EXPECT(faults([&] { update(tex_g, 0, {4, 4, 0, 12, 8, 1}, 128, 32, 1); }), "texture box reads pitch * box rows"); g_log.clear();
    r = update(tex_g, 4, {0, 0, 0, 8, 8, 1}, 256, 32, 0);   // slice 1, mip 1 is 8x8
    HR(r, S_OK); LOG(F("UpdateSubresource dst=%d sub=4 box=0,0,0,8,8,1 rp=32 dp=0 first=119", tex->id));
    r = update(tex_g, 0, {}, 1024, 64, 0); HR(r, S_OK); LOG(F("UpdateSubresource dst=%d sub=0 box=null rp=64 dp=0 first=119", tex->id));
    r = update(bc_g, 0, {0, 0, 0, 8, 8, 1}, 64, 32, 0);   // BC3: 8 texel rows are 2 block rows
    HR(r, S_OK); LOG(F("UpdateSubresource dst=%d sub=0 box=0,0,0,8,8,1 rp=32 dp=0 first=119", bc->id));
    EXPECT(faults([&] { update(bc_g, 0, {0, 0, 0, 8, 8, 1}, 64, 32, 1); }), "BC box reads ceil(rows / 4) block rows"); g_log.clear();
    r = update(bc_g, 0, {}, 256, 64, 0); HR(r, S_OK); LOG(F("UpdateSubresource dst=%d sub=0 box=null rp=64 dp=0 first=119", bc->id));
    r = update(bc_g, 0, {0, 0, 0, 8, 8, 1}, 96, 64, 0);   // the last block row is 32 of the 64 pitch bytes: (2 - 1) * 64 + 32
    HR(r, S_OK); LOG(F("UpdateSubresource dst=%d sub=0 box=0,0,0,8,8,1 rp=64 dp=0 first=119", bc->id));
    EXPECT(faults([&] { update(bc_g, 0, {0, 0, 0, 8, 8, 1}, 96, 64, 1); }), "the last block row's bytes are read"); g_log.clear();
    r = update(tex_g, 0, {0, 0, 0, 8, 2, 1}, 96, 64, 0);   // 8x2 RGBA8 at a 64-byte pitch: 64 + 32
    HR(r, S_OK); LOG(F("UpdateSubresource dst=%d sub=0 box=0,0,0,8,2,1 rp=64 dp=0 first=119", tex->id));
    EXPECT(faults([&] { update(tex_g, 0, {0, 0, 0, 8, 2, 1}, 96, 64, 1); }), "the last row's texels are read"); g_log.clear();
    r = update(tex_g, 0, {0, 0, 0, 8, 1, 1}, 32, 0, 0);   // one row ignores the pitch
    HR(r, S_OK); LOG(F("UpdateSubresource dst=%d sub=0 box=0,0,0,8,1,1 rp=0 dp=0 first=119", tex->id));
    r = update(buf_g, 0, {8, 0, 0, 8, 1, 1}, 16, 0, 0); HR(r, S_OK); LOG();   // empty box: nothing to copy
    const std::vector<std::vector<uint32_t>> bad_buffer_boxes = {
        {24, 0, 0, 8, 1, 1}, {0, 1, 0, 8, 0, 1}, {0, 0, 1, 8, 1, 0}, {0, 0, 0, 65, 1, 1}, {0, 0, 0, 8, 2, 1}, {0, 0, 0, 8, 1, 2}};
    for (const auto& box : bad_buffer_boxes) { r = update(buf_g, 0, box, 16, 0, 0); HR(r, E_INVALIDARG); }
    r = update(buf_g, 1, {0, 0, 0, 8, 1, 1}, 16, 0, 0); HR(r, E_INVALIDARG);                 // a buffer has one subresource
    r = update(tex_g, 4, {0, 0, 0, 9, 8, 1}, 256, 32, 0); HR(r, E_INVALIDARG);               // 9 > the 8-wide mip 1
    r = update(tex_g, 0, {0, 0, 0, 17, 16, 1}, 256, 32, 0); HR(r, E_INVALIDARG);
    r = update(tex_g, 6, {0, 0, 0, 4, 4, 1}, 64, 16, 0); HR(r, E_INVALIDARG);                // 3 mips * 2 slices = 6 subresources
    r = update(tex_g, 6, {}, 64, 16, 0); HR(r, E_INVALIDARG);
    r = update(tex_g, 0, {0, 0, 0, 4, 4, 1}, 64, 0, 0); HR(r, E_INVALIDARG);                 // no pitch
    r = update(tex_g, 0, {0, 0, 0, 16, 16, 1}, 64, 0xFFFFFFFFu, 0); HR(r, E_INVALIDARG);     // pitch * rows beyond the window
    r = update(tex_g, 0, {}, 64, 0x10000000u, 0); HR(r, E_INVALIDARG);                       // 16 rows * 256 MiB overflows 32 bits
    r = update(bc_g, 0, {0, 0, 0, 8, 8, 1}, 64, 16, 0); HR(r, E_INVALIDARG);                 // BC3 block row is 32 bytes, pitch 16
    r = update(tex_g, 0, {0, 0, 0, 8, 8, 1}, 64, 16, 0); HR(r, E_INVALIDARG);                // 8 RGBA8 texels are 32 bytes, pitch 16
    r = update(tex_g, 0, {}, 64, 32, 0); HR(r, E_INVALIDARG);                                // a 16-texel row is 64 bytes
    g_gaps.clear(); r = update(nv_g, 0, {}, 64, 16, 0); HR(r, x86::D3D11_GAP_HRESULT);       // planar format: a named gap
    r = update(nv_g, 0, {0, 0, 0, 8, 8, 1}, 64, 16, 0); HR(r, x86::D3D11_GAP_HRESULT);
    EXPECT(g_gaps.size() == 2 && g_gaps[0] == "x86 D3D11 gap: ID3D11DeviceContext::UpdateSubresource format", "gap line %s", g_gaps.empty() ? "(none)" : g_gaps[0].c_str());
    r = e.call("ID3D11DeviceContext", 48, {ctx_g, buf_g, 0, 0, 0, 0, 0}); HR(r, E_INVALIDARG);   // no source
    r = e.call("ID3D11DeviceContext", 48, {ctx_g, 0, 0, 0, e.alloc(16), 0, 0}); HR(r, E_INVALIDARG);   // no destination
    LOG();

    // ---- Map / Unmap (slots 14 and 15): direction, shadow, scratch reuse, rollback
    auto map = [&](uint32_t res_g, uint32_t sub, uint32_t mode, uint32_t out_ptr) { return e.call("ID3D11DeviceContext", 14, {ctx_g, res_g, sub, mode, 0, out_ptr}); };
    auto unmap = [&](uint32_t res_g, uint32_t sub) { return e.call("ID3D11DeviceContext", 15, {ctx_g, res_g, sub}); };
    auto mlog = [&](Fake* f, uint32_t sub, uint32_t mode) { return F("Map res=%d sub=%u mode=%u flags=0", f->id, sub, mode); };
    auto ulog = [&](Fake* f, uint32_t sub) { return F("Unmap res=%d sub=%u", f->id, sub); };
    auto put_guest = [&](uint32_t at, uint32_t from, uint32_t n, uint8_t v) { std::vector<uint8_t> w(n, v); e.mem.write_bytes(at + from, w.data(), n); };
    auto guest_is = [&](uint32_t at, uint32_t from, uint32_t n, uint8_t v) { for (uint32_t i = from; i < from + n; ++i) if (e.mem.r8(at + i) != v) return false; return true; };
    auto host_is = [&](Fake* f, uint32_t from, uint32_t n, uint8_t v) { for (uint32_t i = from; i < from + n; ++i) if (f->mem[i] != v) return false; return true; };
    auto create_buffer = [&](uint32_t bytes, uint32_t usage, uint32_t access) {
        uint32_t o = e.alloc(4);
        uint32_t hr = e.call("ID3D11Device", 3, {dev_g, e.words({bytes, usage, D3D11_BIND_VERTEX_BUFFER, access, 0, 0}), 0, o});
        HR(hr, S_OK); LOG(F("CreateBuffer bytes=%u usage=%u init=null", bytes, usage));
        return std::make_pair(e.mem.r32(o), &g_pool.back());
    };
    const std::string no_nooverwrite = "x86 D3D11 gap: ID3D11DeviceContext::Map WRITE_NO_OVERWRITE without a prior write to seed from";
    const std::string no_write = "x86 D3D11 gap: ID3D11DeviceContext::Map WRITE without a prior write to seed from";
    uint32_t mapped = e.alloc(12), at = 0;
    {   // READ: host -> guest, and Unmap writes nothing back
        std::fill(buf->mem.begin(), buf->mem.end(), uint8_t(0xAA));
        r = map(buf_g, 0, D3D11_MAP_READ, mapped); HR(r, S_OK); LOG(mlog(buf, 0, 1)); at = e.mem.r32(mapped);
        EXPECT(e.mem.r32(mapped + 4) == 64 && e.mem.r32(mapped + 8) == 0, "pitches %u/%u", e.mem.r32(mapped + 4), e.mem.r32(mapped + 8));
        EXPECT(guest_is(at, 0, 64, 0xAA), "READ: the guest sees the host bytes");
        put_guest(at, 0, 64, 0x55); r = unmap(buf_g, 0); LOG(ulog(buf, 0));
        EXPECT(host_is(buf, 0, 64, 0xAA), "READ: Unmap writes nothing back");
        // READ_WRITE: host -> guest, then the whole scratch goes back
        r = map(buf_g, 0, D3D11_MAP_READ_WRITE, mapped); HR(r, S_OK); LOG(mlog(buf, 0, 3)); at = e.mem.r32(mapped);
        EXPECT(guest_is(at, 0, 64, 0xAA), "READ_WRITE: the guest sees the host bytes");
        put_guest(at, 0, 64, 0x55); r = unmap(buf_g, 0); LOG(ulog(buf, 0));
        EXPECT(host_is(buf, 0, 64, 0x55), "READ_WRITE: Unmap writes the scratch back");
    }
    {   // WRITE_DISCARD: the reused scratch is zeroed, not stale and not host bytes; the whole scratch goes back
        std::fill(buf->mem.begin(), buf->mem.end(), uint8_t(0xAA));
        r = map(buf_g, 0, D3D11_MAP_WRITE_DISCARD, mapped); HR(r, S_OK); LOG(mlog(buf, 0, 4)); at = e.mem.r32(mapped);
        EXPECT(guest_is(at, 0, 64, 0x00), "WRITE_DISCARD: the scratch is zeroed");
        put_guest(at, 0, 32, 0x11); r = unmap(buf_g, 0); LOG(ulog(buf, 0));
        EXPECT(host_is(buf, 0, 32, 0x11) && host_is(buf, 32, 32, 0x00), "WRITE_DISCARD: Unmap writes the scratch back");
        // WRITE_NO_OVERWRITE: seeded from what the guest last wrote, never from the host. Bytes 0..31 now
        // hold 0x99, as if another owner changed them; only the span the guest writes may reach the host.
        std::fill(buf->mem.begin(), buf->mem.begin() + 32, uint8_t(0x99));
        r = map(buf_g, 0, D3D11_MAP_WRITE_NO_OVERWRITE, mapped); HR(r, S_OK); LOG(mlog(buf, 0, 5)); at = e.mem.r32(mapped);
        EXPECT(guest_is(at, 0, 32, 0x11) && guest_is(at, 32, 32, 0x00), "WRITE_NO_OVERWRITE: the scratch is the shadow, not the host");
        put_guest(at, 32, 32, 0x22); r = unmap(buf_g, 0); LOG(ulog(buf, 0));
        EXPECT(host_is(buf, 0, 32, 0x99) && host_is(buf, 32, 32, 0x22), "WRITE_NO_OVERWRITE: bytes the guest did not touch are untouched (host %02x %02x)", buf->mem[0], buf->mem[32]);
        // a second append: only the one byte the guest changes is copied, not the whole shadow
        buf->mem[40] = 0x77;
        r = map(buf_g, 0, D3D11_MAP_WRITE_NO_OVERWRITE, mapped); HR(r, S_OK); LOG(mlog(buf, 0, 5)); at = e.mem.r32(mapped);
        EXPECT(guest_is(at, 0, 32, 0x11) && guest_is(at, 32, 32, 0x22), "the shadow keeps the guest's earlier writes");
        put_guest(at, 5, 1, 0x33); r = unmap(buf_g, 0); LOG(ulog(buf, 0));
        EXPECT(buf->mem[5] == 0x33 && buf->mem[40] == 0x77 && buf->mem[0] == 0x99 && buf->mem[32] == 0x22, "only the dirty byte is copied (host 5=%02x 40=%02x 0=%02x)", buf->mem[5], buf->mem[40], buf->mem[0]);
        // WRITE with a shadow takes the same path
        r = map(buf_g, 0, D3D11_MAP_WRITE, mapped); HR(r, S_OK); LOG(mlog(buf, 0, 2)); at = e.mem.r32(mapped);
        EXPECT(guest_is(at, 5, 1, 0x33), "WRITE: the scratch is the shadow");
        put_guest(at, 10, 2, 0x44); r = unmap(buf_g, 0); LOG(ulog(buf, 0));
        EXPECT(host_is(buf, 10, 2, 0x44) && buf->mem[40] == 0x77 && buf->mem[0] == 0x99, "WRITE: only the dirty span is copied");
        // a host-side update makes the shadow stale: WRITE_NO_OVERWRITE and WRITE fail closed, DISCARD starts over
        r = update(buf_g, 0, {}, 64, 0, 0); HR(r, S_OK); LOG(F("UpdateSubresource dst=%d sub=0 box=null rp=0 dp=0 first=119", buf->id));
        g_gaps.clear();
        r = map(buf_g, 0, D3D11_MAP_WRITE_NO_OVERWRITE, mapped); HR(r, x86::D3D11_GAP_HRESULT);
        r = map(buf_g, 0, D3D11_MAP_WRITE, mapped); HR(r, x86::D3D11_GAP_HRESULT);
        LOG(); EXPECT(g_gaps.size() == 2 && g_gaps[0] == no_nooverwrite && g_gaps[1] == no_write, "gap lines (%zu)", g_gaps.size());
        r = map(buf_g, 0, D3D11_MAP_WRITE_DISCARD, mapped); HR(r, S_OK); LOG(mlog(buf, 0, 4)); r = unmap(buf_g, 0); LOG(ulog(buf, 0));
    }
    {   // no shadow and no way to read the host: a fresh dynamic buffer fails closed instead of zeroing unknown bytes
        auto fresh = create_buffer(64, D3D11_USAGE_DYNAMIC, D3D11_CPU_ACCESS_WRITE);
        g_gaps.clear();
        r = map(fresh.first, 0, D3D11_MAP_WRITE_NO_OVERWRITE, mapped); HR(r, x86::D3D11_GAP_HRESULT);
        r = map(fresh.first, 0, D3D11_MAP_WRITE, mapped); HR(r, x86::D3D11_GAP_HRESULT);
        LOG(); EXPECT(g_gaps.size() == 2 && g_gaps[0] == no_nooverwrite && g_gaps[1] == no_write, "gap lines (%zu)", g_gaps.size());
        // a staging buffer the CPU can read seeds WRITE from the host, then copies back only what changed
        auto stg = create_buffer(32, D3D11_USAGE_STAGING, D3D11_CPU_ACCESS_READ | D3D11_CPU_ACCESS_WRITE);
        std::fill(stg.second->mem.begin(), stg.second->mem.end(), uint8_t(0xBB));
        r = map(stg.first, 0, D3D11_MAP_WRITE, mapped); HR(r, S_OK); LOG(mlog(stg.second, 0, 2)); at = e.mem.r32(mapped);
        EXPECT(guest_is(at, 0, 32, 0xBB), "staging WRITE: seeded from the host");
        put_guest(at, 3, 1, 0xCC); stg.second->mem[10] = 0xEE; r = unmap(stg.first, 0); LOG(ulog(stg.second, 0));
        EXPECT(stg.second->mem[3] == 0xCC && stg.second->mem[10] == 0xEE && stg.second->mem[0] == 0xBB, "staging WRITE: only the dirty byte is copied");
    }
    {   // a write-only staging buffer nothing has written: the first WRITE is zeroed and copied back whole
        auto stg = create_buffer(32, D3D11_USAGE_STAGING, D3D11_CPU_ACCESS_WRITE);
        std::fill(stg.second->mem.begin(), stg.second->mem.end(), uint8_t(0xAA));
        r = map(stg.first, 0, D3D11_MAP_WRITE, mapped); HR(r, S_OK); LOG(mlog(stg.second, 0, 2)); at = e.mem.r32(mapped);
        EXPECT(guest_is(at, 0, 32, 0x00), "write-only staging: the scratch is zeroed");
        put_guest(at, 0, 8, 0x11); r = unmap(stg.first, 0); LOG(ulog(stg.second, 0));
        EXPECT(host_is(stg.second, 0, 8, 0x11) && host_is(stg.second, 8, 24, 0x00), "write-only staging: the whole scratch is written back");
        stg.second->mem[20] = 0xEE;
        r = map(stg.first, 0, D3D11_MAP_WRITE, mapped); HR(r, S_OK); LOG(mlog(stg.second, 0, 2)); at = e.mem.r32(mapped);
        EXPECT(guest_is(at, 0, 8, 0x11) && guest_is(at, 8, 24, 0x00), "write-only staging: the next WRITE is seeded from the shadow");
        put_guest(at, 3, 1, 0xCC); r = unmap(stg.first, 0); LOG(ulog(stg.second, 0));
        EXPECT(stg.second->mem[3] == 0xCC && stg.second->mem[20] == 0xEE, "write-only staging: only the dirty byte is copied");
        // another context has no shadow of those bytes and must not zero over them
        Fake* other = make(vt_ctx); const uint32_t other_g = e.proxy("ID3D11DeviceContext", other);
        g_gaps.clear(); r = e.call("ID3D11DeviceContext", 14, {other_g, stg.first, 0, D3D11_MAP_WRITE, 0, mapped}); HR(r, x86::D3D11_GAP_HRESULT);
        LOG(); EXPECT(g_gaps.size() == 1 && g_gaps[0] == no_write, "gap lines (%zu)", g_gaps.size());
    }
    {   // initial data, an update or a copy leaves contents the bridge cannot read: WRITE stays a gap
        const uint32_t data = e.put(std::vector<uint8_t>(32, 0x5A).data(), 32), o = e.alloc(4);
        r = e.call("ID3D11Device", 3, {dev_g, e.words({32, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_WRITE, 0, 0}), e.words({data, 0, 0}), o});
        HR(r, S_OK); LOG("CreateBuffer bytes=32 usage=3 init=ptr");
        const uint32_t init_g = e.mem.r32(o);
        g_gaps.clear(); r = map(init_g, 0, D3D11_MAP_WRITE, mapped); HR(r, x86::D3D11_GAP_HRESULT); LOG();
        auto updated = create_buffer(32, D3D11_USAGE_STAGING, D3D11_CPU_ACCESS_WRITE);
        r = update(updated.first, 0, {}, 32, 0, 0); HR(r, S_OK); LOG(F("UpdateSubresource dst=%d sub=0 box=null rp=0 dp=0 first=119", updated.second->id));
        r = map(updated.first, 0, D3D11_MAP_WRITE, mapped); HR(r, x86::D3D11_GAP_HRESULT); LOG();
        auto copied = create_buffer(32, D3D11_USAGE_STAGING, D3D11_CPU_ACCESS_WRITE);
        r = e.call("ID3D11DeviceContext", 47, {ctx_g, copied.first, buf_g}); LOG(F("CopyResource dst=%d src=%d", copied.second->id, buf->id));
        r = map(copied.first, 0, D3D11_MAP_WRITE, mapped); HR(r, x86::D3D11_GAP_HRESULT); LOG();
        auto region = create_buffer(32, D3D11_USAGE_STAGING, D3D11_CPU_ACCESS_WRITE);
        r = e.call("ID3D11DeviceContext", 46, {ctx_g, region.first, 0, 0, 0, 0, buf_g, 0, 0});
        LOG(F("CopySubresourceRegion dst=%d/0 at=0,0,0 src=%d/0 box=null", region.second->id, buf->id));
        r = map(region.first, 0, D3D11_MAP_WRITE, mapped); HR(r, x86::D3D11_GAP_HRESULT); LOG();
        EXPECT(g_gaps.size() == 4 && std::count(g_gaps.begin(), g_gaps.end(), no_write) == 4, "gap lines (%zu)", g_gaps.size());
        // releasing a resource forgets its contents, so a later one at the same address starts fresh
        Fake* reused = copied.second;
        e.host.com.guest_release(e.host.com.by_guest(copied.first));
        const uint32_t reused_g = e.proxy("ID3D11Buffer", reused);
        r = map(reused_g, 0, D3D11_MAP_WRITE, mapped); HR(r, S_OK); LOG(mlog(reused, 0, 2)); r = unmap(reused_g, 0); LOG(ulog(reused, 0));
    }
    {   // a write-only staging texture tracks contents per subresource
        const uint32_t o = e.alloc(4);
        r = e.call("ID3D11Device", 5, {dev_g, e.words({4, 4, 1, 3, 28, 1, 0, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_WRITE, 0}), 0, o});
        HR(r, S_OK); LOG("CreateTexture2D 4x4 mips=1 arr=3 fmt=28 init=null");
        const uint32_t st_g = e.mem.r32(o); Fake* st = &g_pool.back();
        st->mem.assign(128, 0xAA); st->row_pitch = 32;
        r = e.call("ID3D11DeviceContext", 46, {ctx_g, st_g, 1, 0, 0, 0, tex_g, 0, 0});
        LOG(F("CopySubresourceRegion dst=%d/1 at=0,0,0 src=%d/0 box=null", st->id, tex->id));
        r = map(st_g, 0, D3D11_MAP_WRITE, mapped); HR(r, S_OK); LOG(mlog(st, 0, 2)); at = e.mem.r32(mapped);
        EXPECT(guest_is(at, 0, 112, 0x00), "write-only staging texture: the scratch is zeroed");
        put_guest(at, 32, 16, 0x22); r = unmap(st_g, 0); LOG(ulog(st, 0));
        EXPECT(host_is(st, 0, 32, 0x00) && host_is(st, 32, 16, 0x22) && host_is(st, 48, 64, 0x00) && host_is(st, 112, 16, 0xAA), "write-only staging texture: the image span is written back");
        g_gaps.clear(); r = map(st_g, 1, D3D11_MAP_WRITE, mapped); HR(r, x86::D3D11_GAP_HRESULT); LOG();
        r = map(st_g, 2, D3D11_MAP_WRITE, mapped); HR(r, S_OK); LOG(mlog(st, 2, 2)); r = unmap(st_g, 2); LOG(ulog(st, 2));
        EXPECT(g_gaps.size() == 1 && g_gaps[0] == no_write, "gap lines (%zu)", g_gaps.size());
    }
    {   // one active map per subresource, an Unmap with none is a no-op, and failures never leave the host mapped
        r = map(buf_g, 0, D3D11_MAP_WRITE_DISCARD, mapped); HR(r, S_OK); LOG(mlog(buf, 0, 4));
        r = map(buf_g, 0, D3D11_MAP_WRITE_DISCARD, mapped); HR(r, 0x887A0001u); LOG();   // DXGI_ERROR_INVALID_CALL, host not asked
        r = unmap(buf_g, 0); LOG(ulog(buf, 0));
        r = unmap(buf_g, 0); HR(r, S_OK); LOG();
        g_hr = HRESULT(0x887A000Au); r = map(buf_g, 0, D3D11_MAP_WRITE_DISCARD, mapped);   // DXGI_ERROR_WAS_STILL_DRAWING
        HR(r, 0x887A000Au); LOG(mlog(buf, 0, 4)); r = unmap(buf_g, 0); LOG();
        EXPECT(faults([&] { map(buf_g, 0, D3D11_MAP_WRITE_DISCARD, 0xDEAD0000u); }), "a bad output pointer faults");   // probed before the host Map
        LOG();
        r = map(buf_g, 0, D3D11_MAP_WRITE_DISCARD, 0); HR(r, E_POINTER);
        r = map(buf_g, 0, 0, mapped); HR(r, E_INVALIDARG); r = map(buf_g, 0, 6, mapped); HR(r, E_INVALIDARG); LOG();   // not a D3D11_MAP
        Fake* huge = make(vt_buf); huge->dim = D3D11_RESOURCE_DIMENSION_BUFFER; huge->buf.ByteWidth = 0x1000001; huge->buf.Usage = D3D11_USAGE_DYNAMIC; huge->mem.assign(1, 0);
        const uint32_t huge_g = e.proxy("ID3D11Buffer", huge);   // one byte past the guest scratch window: marshalling fails after the host Map
        EXPECT(faults([&] { map(huge_g, 0, D3D11_MAP_WRITE_DISCARD, mapped); }), "a map the scratch window cannot hold fails");
        LOG(mlog(huge, 0, 4), ulog(huge, 0));   // the host Map is undone
        r = unmap(huge_g, 0); LOG();
    }
    {   // a texture hands out its row pitch, and a BC mip is block rows (4 * 64 = 256 bytes), not texel rows
        r = map(tex_g, 0, D3D11_MAP_READ_WRITE, mapped); HR(r, S_OK); LOG(mlog(tex, 0, 3));
        EXPECT(e.mem.r32(mapped + 4) == 64 && e.mem.r8(e.mem.r32(mapped)) == 0xAA, "texture map pitch %u", e.mem.r32(mapped + 4));
        r = unmap(tex_g, 0); LOG(ulog(tex, 0));
        std::fill(bc->mem.begin(), bc->mem.end(), uint8_t(0xAA));
        r = map(bc_g, 0, D3D11_MAP_WRITE_DISCARD, mapped); HR(r, S_OK); LOG(mlog(bc, 0, 4));
        put_guest(e.mem.r32(mapped), 0, 256, 0x55); r = unmap(bc_g, 0); LOG(ulog(bc, 0));
        EXPECT(host_is(bc, 0, 256, 0x55) && host_is(bc, 256, 768, 0xAA), "BC map copies exactly 256 bytes");
    }
    {   // the scratch is reused: 300 maps of a 64 KiB buffer take one range, and a released buffer hands it on
        auto big = create_buffer(65536, D3D11_USAGE_DYNAMIC, D3D11_CPU_ACCESS_WRITE);
        r = map(big.first, 0, D3D11_MAP_WRITE_DISCARD, mapped); HR(r, S_OK); r = unmap(big.first, 0);
        const uint32_t top = e.host.d3d9_guest_top; g_log.clear();
        bool all_ok = true;
        for (unsigned i = 0; i < 300; ++i) {
            if (map(big.first, 0, D3D11_MAP_WRITE_DISCARD, mapped) != 0) { all_ok = false; break; }
            put_guest(e.mem.r32(mapped), 0, 1, uint8_t(i + 1)); unmap(big.first, 0);
            all_ok = all_ok && big.second->mem[0] == uint8_t(i + 1);
        }
        EXPECT(all_ok, "300 maps of one buffer all copy back");
        EXPECT(e.host.d3d9_guest_top == top, "the scratch window grew by %u bytes over 300 maps", e.host.d3d9_guest_top - top);
        EXPECT(g_log.size() == 600, "host calls %zu", g_log.size()); g_log.clear();
        e.host.com.guest_release(e.host.com.by_guest(big.first));   // the proxy dies: its scratch goes back to the free list
        auto next = create_buffer(65536, D3D11_USAGE_DYNAMIC, D3D11_CPU_ACCESS_WRITE);
        r = map(next.first, 0, D3D11_MAP_WRITE_DISCARD, mapped); HR(r, S_OK); r = unmap(next.first, 0); g_log.clear();
        EXPECT(e.host.d3d9_guest_top == top, "a new buffer did not reuse the released scratch (window grew %u)", e.host.d3d9_guest_top - top);
    }
    {   // released scratch is not stranded by its size: maps `sizes` together, releases them all, then maps `then_bytes`
        // in the same 16 MiB window. 8 MiB then 12 MiB grows the free range into the untouched window; two 6 MiB
        // ranges must merge into the 12 MiB one.
        auto cycle = [&](const std::vector<uint32_t>& sizes, uint32_t then_bytes, bool release_in_reverse) {
            std::vector<uint32_t> handles;
            for (uint32_t bytes : sizes) {
                g_log.clear();
                auto b = create_buffer(bytes, D3D11_USAGE_DYNAMIC, D3D11_CPU_ACCESS_WRITE);
                uint32_t hr = map(b.first, 0, D3D11_MAP_WRITE_DISCARD, mapped); HR(hr, S_OK); handles.push_back(b.first);
            }
            for (size_t i = 0; i < handles.size(); ++i) {   // each order merges from the other side
                const uint32_t g = handles[release_in_reverse ? handles.size() - 1 - i : i];
                unmap(g, 0); e.host.com.guest_release(e.host.com.by_guest(g));
            }
            g_log.clear();
            auto big = create_buffer(then_bytes, D3D11_USAGE_DYNAMIC, D3D11_CPU_ACCESS_WRITE);
            uint32_t hr = 0;
            const bool faulted = faults([&] { hr = map(big.first, 0, D3D11_MAP_WRITE_DISCARD, mapped); });
            EXPECT(!faulted && hr == S_OK, "a %u byte map after releasing the scratch of %zu buffers failed (hr 0x%08x)", then_bytes, sizes.size(), hr);
            if (!faulted) {
                put_guest(e.mem.r32(mapped), then_bytes - 1, 1, 0x5A); unmap(big.first, 0);
                EXPECT(big.second->mem[then_bytes - 1] == 0x5A, "the last byte of the %u byte map reached the host", then_bytes);
            }
            e.host.com.guest_release(e.host.com.by_guest(big.first)); g_log.clear();
        };
        cycle({0x800000}, 0xC00000, false);
        cycle({0x600000, 0x600000}, 0xC00000, false);
        cycle({0x600000, 0x600000}, 0xC00000, true);
        EXPECT(e.host.d3d9_guest_top <= 0x7D000000u + x86::D3D9_GUEST_SIZE, "the bump cursor stayed inside the window");
    }

    // ---- Queries: CreateQuery (device 24), Begin 27, End 28, GetData 29
    r = e.call("ID3D11Device", 24, {dev_g, e.words({1, 0}), out}); HR(r, S_OK); LOG("CreateQuery q=1 misc=0");
    EXPECT(std::string(e.iface_of(out)) == "ID3D11Query", "query proxy is %s", e.iface_of(out));
    {   // GetDataSize (slot 7) is a byte count, not a status; GetDesc (slot 8) writes the two-DWORD desc
        const uint32_t q_g = e.mem.r32(out), d = e.alloc(8);
        r = e.call("ID3D11Query", 7, {q_g}); HR(r, 8);
        r = e.call("ID3D11Query", 8, {q_g, d}); HR(r, 0);
        EXPECT(e.mem.r32(d) == D3D11_QUERY_OCCLUSION && e.mem.r32(d + 4) == 0, "query desc %u/%u", e.mem.r32(d), e.mem.r32(d + 4));
        r = e.call("ID3D11Query", 8, {q_g, 0}); HR(r, E_POINTER);
        r = e.call("ID3D11Device", 24, {dev_g, e.words({D3D11_QUERY_TIMESTAMP_DISJOINT, 1}), out}); HR(r, S_OK); LOG(F("CreateQuery q=%u misc=1", unsigned(D3D11_QUERY_TIMESTAMP_DISJOINT)));
        const uint32_t t_g = e.mem.r32(out);
        r = e.call("ID3D11Query", 7, {t_g}); HR(r, 16);
        r = e.call("ID3D11Query", 8, {t_g, d}); EXPECT(e.mem.r32(d) == D3D11_QUERY_TIMESTAMP_DISJOINT && e.mem.r32(d + 4) == 1, "disjoint desc %u/%u", e.mem.r32(d), e.mem.r32(d + 4));
    }
    r = e.call("ID3D11Device", 24, {dev_g, 0, out}); HR(r, E_POINTER); LOG();
    r = e.call("ID3D11Device", 24, {dev_g, e.words({1, 0}), 0}); HR(r, S_FALSE); LOG("CreateQuery q=1 misc=0");   // validation-only
    e.mem.w32(out, 0x1234); g_hr = E_OUTOFMEMORY; r = e.call("ID3D11Device", 24, {dev_g, e.words({0, 0}), out});
    HR(r, E_OUTOFMEMORY); LOG("CreateQuery q=0 misc=0"); EXPECT(e.mem.r32(out) == 0, "failed CreateQuery leaves a null out");
    r = e.call("ID3D11DeviceContext", 27, {ctx_g, qry_g}); LOG(F("Begin async=%d", qry->id));
    r = e.call("ID3D11DeviceContext", 28, {ctx_g, qry_g}); LOG(F("End async=%d", qry->id));
    r = e.call("ID3D11DeviceContext", 27, {ctx_g, 0}); HR(r, E_POINTER);
    r = e.call("ID3D11DeviceContext", 28, {ctx_g, 0}); HR(r, E_POINTER); LOG();
    {
        uint32_t data = e.put(std::vector<uint8_t>(8, 0xCC).data(), 8);
        g_hr = S_FALSE; r = e.call("ID3D11DeviceContext", 29, {ctx_g, qry_g, data, 8, 1});   // not ready: S_FALSE crosses, nothing is written
        HR(r, S_FALSE); LOG(F("GetData async=%d data=ptr size=8 flags=1", qry->id)); EXPECT(e.mem.r8(data) == 0xCC && e.mem.r8(data + 7) == 0xCC, "an unready query writes nothing");
        r = e.call("ID3D11DeviceContext", 29, {ctx_g, qry_g, data, 8, 0});
        HR(r, S_OK); LOG(F("GetData async=%d data=ptr size=8 flags=0", qry->id)); EXPECT(e.mem.r8(data) == 0x11 && e.mem.r8(data + 7) == 0x18, "a ready query copies host -> guest");
        r = e.call("ID3D11DeviceContext", 29, {ctx_g, qry_g, 0, 0, 0}); HR(r, S_OK); LOG(F("GetData async=%d data=null size=0 flags=0", qry->id));
        r = e.call("ID3D11DeviceContext", 29, {ctx_g, qry_g, data, 4097, 0}); HR(r, E_INVALIDARG);
        r = e.call("ID3D11DeviceContext", 29, {ctx_g, 0, data, 8, 0}); HR(r, E_POINTER); LOG();
    }

    // ---- Device queries: CheckMultisampleQualityLevels 30, GetCreationFlags 38, GetDeviceRemovedReason 39
    {
        uint32_t levels = e.words({0xFFFF});
        r = e.call("ID3D11Device", 30, {dev_g, 28, 4, levels}); HR(r, S_OK); LOG("CheckMultisampleQualityLevels fmt=28 count=4"); EXPECT(e.mem.r32(levels) == 3, "quality levels %u", e.mem.r32(levels));
        e.mem.w32(levels, 0xFFFF); g_hr = E_INVALIDARG; r = e.call("ID3D11Device", 30, {dev_g, 28, 3, levels});
        HR(r, E_INVALIDARG); LOG("CheckMultisampleQualityLevels fmt=28 count=3"); EXPECT(e.mem.r32(levels) == 0xFFFF, "a failed check writes nothing");
        r = e.call("ID3D11Device", 30, {dev_g, 28, 4, 0}); HR(r, E_POINTER); LOG();
        r = e.call("ID3D11Device", 38, {dev_g}); HR(r, 0x22);
        r = e.call("ID3D11Device", 39, {dev_g}); HR(r, 0x887A0005u);
    }

    // ---- Context: Flush 111, ClearState 110, copies, instancing, vertex-stage binds
    r = e.call("ID3D11DeviceContext", 111, {ctx_g}); LOG("Flush");
    r = e.call("ID3D11DeviceContext", 110, {ctx_g}); LOG("ClearState");
    r = e.call("ID3D11DeviceContext", 47, {ctx_g, buf_g, bc_g}); LOG(F("CopyResource dst=%d src=%d", buf->id, bc->id));
    r = e.call("ID3D11DeviceContext", 47, {ctx_g, 0, bc_g}); HR(r, E_POINTER);
    r = e.call("ID3D11DeviceContext", 47, {ctx_g, buf_g, 0}); HR(r, E_POINTER); LOG();
    r = e.call("ID3D11DeviceContext", 46, {ctx_g, tex_g, 1, 2, 3, 0, bc_g, 4, e.words({1, 2, 0, 9, 10, 1})});
    LOG(F("CopySubresourceRegion dst=%d/1 at=2,3,0 src=%d/4 box=1,2,0,9,10,1", tex->id, bc->id));
    r = e.call("ID3D11DeviceContext", 46, {ctx_g, tex_g, 1, 2, 3, 0, bc_g, 4, 0});
    LOG(F("CopySubresourceRegion dst=%d/1 at=2,3,0 src=%d/4 box=null", tex->id, bc->id));
    r = e.call("ID3D11DeviceContext", 46, {ctx_g, tex_g, 0, 0, 0, 0, 0, 0, 0}); HR(r, E_POINTER); LOG();
    r = e.call("ID3D11DeviceContext", 57, {ctx_g, tex_g, 2, bc_g, 3, 28}); LOG(F("ResolveSubresource dst=%d/2 src=%d/3 fmt=28", tex->id, bc->id));
    r = e.call("ID3D11DeviceContext", 57, {ctx_g, 0, 2, bc_g, 3, 28}); HR(r, E_POINTER); LOG();
    r = e.call("ID3D11DeviceContext", 54, {ctx_g, srv_g}); LOG(F("GenerateMips srv=%d", srv->id));
    r = e.call("ID3D11DeviceContext", 54, {ctx_g, 0}); HR(r, E_POINTER); LOG();
    r = e.call("ID3D11DeviceContext", 20, {ctx_g, 6, 3, 1, 0xFFFFFFFEu, 2}); LOG("DrawIndexedInstanced 6 3 1 -2 2");   // BaseVertexLocation is signed
    r = e.call("ID3D11DeviceContext", 21, {ctx_g, 4, 5, 6, 7}); LOG("DrawInstanced 4 5 6 7");
    r = e.call("ID3D11DeviceContext", 25, {ctx_g, 1, 2, e.words({srv_g, srv2_g})}); LOG(F("VSSetShaderResources start=1 n=2 v0=%d v1=%d", srv->id, srv2->id));
    r = e.call("ID3D11DeviceContext", 25, {ctx_g, 0, 129, e.words({srv_g})}); HR(r, E_INVALIDARG);
    r = e.call("ID3D11DeviceContext", 26, {ctx_g, 2, 2, e.words({smp_g, 0})}); LOG(F("VSSetSamplers start=2 n=2 v0=%d v1=0", smp->id));
    r = e.call("ID3D11DeviceContext", 26, {ctx_g, 0, 17, e.words({smp_g})}); HR(r, E_INVALIDARG); LOG();

    // ---- ID3D11Buffer / ID3D11Texture2D GetType (7) and GetDesc (10)
    {
        uint32_t o = e.alloc(64);
        r = e.call("ID3D11Buffer", 7, {buf_g, o}); EXPECT(e.mem.r32(o) == D3D11_RESOURCE_DIMENSION_BUFFER, "buffer type %u", e.mem.r32(o));
        r = e.call("ID3D11Texture2D", 7, {tex_g, o}); EXPECT(e.mem.r32(o) == D3D11_RESOURCE_DIMENSION_TEXTURE2D, "texture type %u", e.mem.r32(o));
        r = e.call("ID3D11Buffer", 7, {buf_g, 0}); HR(r, E_POINTER);
        r = e.call("ID3D11Buffer", 10, {buf_g, o}); auto b = e.mem.read_bytes(o, sizeof(D3D11_BUFFER_DESC));
        EXPECT(std::memcmp(b.data(), &buf->buf, sizeof buf->buf) == 0 && e.mem.r32(o) == 64, "buffer desc");
        r = e.call("ID3D11Texture2D", 10, {tex_g, o}); auto t = e.mem.read_bytes(o, sizeof(D3D11_TEXTURE2D_DESC));
        EXPECT(std::memcmp(t.data(), &tex->tex, sizeof tex->tex) == 0 && e.mem.r32(o) == 16 && e.mem.r32(o + 8) == 3, "texture desc");
        r = e.call("ID3D11Buffer", 10, {buf_g, 0}); HR(r, E_POINTER);
        r = e.call("ID3D11Texture2D", 10, {tex_g, 0}); HR(r, E_POINTER); LOG();
    }

    // ---- IDXGISwapChain: SetFullscreenState 10, GetFullscreenState 11, ResizeTarget 14
    r = e.call("IDXGISwapChain", 10, {sw_g, 1, 0}); HR(r, S_OK); LOG("SetFullscreenState fs=1 target=0");
    g_hr = HRESULT(0x887A0022u); r = e.call("IDXGISwapChain", 10, {sw_g, 0, 0}); HR(r, 0x887A0022u); LOG("SetFullscreenState fs=0 target=0");   // the host's HRESULT crosses
    {   // the target is an IDXGIOutput proxy; any other proxy is refused without asking the host
        Fake* target = make(vt_output); const uint32_t target_g = e.proxy("IDXGIOutput", target);
        r = e.call("IDXGISwapChain", 10, {sw_g, 1, target_g}); HR(r, S_OK); LOG(F("SetFullscreenState fs=1 target=%d", target->id));
        r = e.call("IDXGISwapChain", 10, {sw_g, 1, buf_g}); HR(r, E_INVALIDARG); LOG();
        e.host.com.guest_release(e.host.com.by_guest(target_g));
    }
    {
        uint32_t fs = e.words({0xFFFF, 0xDEADBEEFu});
        g_fullscreen = FALSE;   // windowed: S_OK, FALSE, and a null target
        r = e.call("IDXGISwapChain", 11, {sw_g, fs, fs + 4}); HR(r, S_OK); LOG("GetFullscreenState fs=ptr target=ptr");
        EXPECT(e.mem.r32(fs) == 0 && e.mem.r32(fs + 4) == 0, "windowed: fullscreen %u target 0x%08x", e.mem.r32(fs), e.mem.r32(fs + 4));
        g_fullscreen = TRUE;    // fullscreen: a BOOL-only query asks for no output; one that asks gets the output as an IDXGIOutput proxy
        e.mem.w32(fs + 4, 0xDEADBEEFu);
        r = e.call("IDXGISwapChain", 11, {sw_g, fs, 0}); HR(r, S_OK); LOG("GetFullscreenState fs=ptr target=null");
        EXPECT(e.mem.r32(fs) == 1, "fullscreen %u", e.mem.r32(fs));
        g_gaps.clear(); g_output = nullptr;
        r = e.call("IDXGISwapChain", 11, {sw_g, fs, fs + 4}); HR(r, S_OK); LOG("GetFullscreenState fs=ptr target=ptr");
        EXPECT(e.mem.r32(fs) == 1 && std::string(e.iface_of(fs + 4)) == "IDXGIOutput", "fullscreen %u target is %s", e.mem.r32(fs), e.iface_of(fs + 4));
        EXPECT(g_output && g_output->refs == 1, "the proxy owns the host output's one reference (refs %d)", g_output ? g_output->refs : -1);
        EXPECT(g_gaps.empty(), "the output is bridged, not a gap");
        e.host.com.guest_release(e.host.com.by_guest(e.mem.r32(fs + 4)));
        EXPECT(g_output->refs == 0, "releasing the output proxy releases the host output (refs %d)", g_output->refs);
        r = e.call("IDXGISwapChain", 11, {sw_g, 0, 0}); HR(r, S_OK); LOG("GetFullscreenState fs=ptr target=null");
        g_fullscreen = FALSE;
    }
    r = e.call("IDXGISwapChain", 14, {sw_g, e.words({1280, 720, 60, 1, 28, 0, 0})}); HR(r, S_OK); LOG("ResizeTarget 1280x720 fmt=28 refresh=60/1 scanline=0 scaling=0");
    r = e.call("IDXGISwapChain", 14, {sw_g, 0}); HR(r, E_POINTER); LOG();
}

// ---- Phase 3 routes: 1D/3D textures, UAVs, GS/CS, CheckFeatureSupport, stage binds, dispatch, Get* readers
static void test_phase3() {
    Env e;
    Fake* dev = make(vt_dev); g_dev_fake = dev; Fake* ctx = make(vt_ctx); Fake* swap = make(vt_swap);
    const uint32_t dev_g = e.proxy("ID3D11Device", dev), ctx_g = e.proxy("ID3D11DeviceContext", ctx), sw_g = e.proxy("IDXGISwapChain", swap);
    uint32_t r, out = e.alloc(4);
    auto gref = [&](uint32_t g) { return e.host.com.by_guest(g).guest_refs; };
    auto proxy_iface = [&](uint32_t slot_addr) { return std::string(e.iface_of(slot_addr)); };
    auto guest_equals = [&](uint32_t at, const void* p, size_t n) { auto b = e.mem.read_bytes(at, uint32_t(n)); return std::memcmp(b.data(), p, n) == 0; };
    const uint32_t gap = x86::D3D11_GAP_HRESULT;
    const uint32_t kKeep = 0xFFFFFFFFu;

    // ---- GetDevice (slot 3) on every device child: the same device proxy comes back, the host reference is
    // balanced (the proxy already holds one) and the guest gains one; a bad output pointer leaks neither.
    {
        struct Child { const char* iface; void** vt; };
        const Child kids[] = {{"ID3D11Buffer", vt_buf}, {"ID3D11Texture1D", vt_tex1}, {"ID3D11Texture2D", vt_tex}, {"ID3D11Texture3D", vt_tex3},
            {"ID3D11RenderTargetView", vt_view}, {"ID3D11ShaderResourceView", vt_view}, {"ID3D11DepthStencilView", vt_view}, {"ID3D11UnorderedAccessView", vt_view},
            {"ID3D11Query", vt_query}, {"ID3D11VertexShader", vt_child}, {"ID3D11PixelShader", vt_child}, {"ID3D11GeometryShader", vt_child},
            {"ID3D11ComputeShader", vt_child}, {"ID3D11HullShader", vt_child}, {"ID3D11DomainShader", vt_child},
            {"ID3D11InputLayout", vt_child}, {"ID3D11BlendState", vt_state}, {"ID3D11RasterizerState", vt_state},
            {"ID3D11DepthStencilState", vt_state}, {"ID3D11SamplerState", vt_state}, {"ID3D11DeviceContext", vt_ctx}, {"ID3D11CommandList", vt_clist}};
        for (const auto& k : kids) {
            const uint32_t g = e.proxy(k.iface, make(k.vt));
            const int refs = dev->refs; const unsigned guest = gref(dev_g);
            e.mem.w32(out, 0x1234);
            r = e.call(k.iface, 3, {g, out}); HR(r, S_OK);
            EXPECT(e.mem.r32(out) == dev_g, "%s::GetDevice gave 0x%08x, want the device proxy 0x%08x", k.iface, e.mem.r32(out), dev_g);
            EXPECT(dev->refs == refs && gref(dev_g) == guest + 1, "%s::GetDevice refs host %d->%d guest %u->%u", k.iface, refs, dev->refs, guest, gref(dev_g));
            r = e.call(k.iface, 3, {g, 0}); HR(r, E_POINTER);
            EXPECT(faults([&] { e.call(k.iface, 3, {g, 0xDEAD0000u}); }), "%s::GetDevice with a bad output pointer faults", k.iface);
            EXPECT(dev->refs == refs && gref(dev_g) == guest + 1, "%s::GetDevice bad pointer leaked (host %d->%d guest %u->%u)", k.iface, refs, dev->refs, guest, gref(dev_g));
        }
        LOG();
    }

    // ---- Shared helpers for the creation tests
    // `entries` are {bytes, pitch, slice}: each entry's data is filled with its 1-based index; the last one
    // ends `shift` bytes past the mapped page (shift 1 makes a full read fault).
    using Entries = std::vector<std::array<uint32_t, 3>>;
    auto make_entries = [&](const Entries& v, uint32_t shift = 0) {
        std::vector<uint32_t> w;
        for (size_t i = 0; i < v.size(); ++i) {
            std::vector<uint8_t> d(v[i][0], uint8_t(i + 1));
            uint32_t at = i + 1 == v.size() ? e.at_end(d, shift) : e.put(d.data(), uint32_t(d.size()));
            w.insert(w.end(), {at, v[i][1], v[i][2]});
        }
        return e.put(w.data(), uint32_t(w.size() * 4));
    };
    auto entries_log = [](const Entries& v) { std::string s = F(" init=%zu", v.size()); for (size_t i = 0; i < v.size(); ++i) s += F(" [%u:%u:%u]", v[i][1], v[i][2], unsigned(i + 1)); return s; };
    const std::string tex1_gap = "x86 D3D11 gap: ID3D11Device::CreateTexture1D initial data format";
    const std::string tex3_gap = "x86 D3D11 gap: ID3D11Device::CreateTexture3D initial data format";

    // ---- CreateTexture1D (device slot 4): {Width, MipLevels, ArraySize, Format, Usage, Bind, CPU, Misc}
    {
        auto desc = [&](uint32_t w, uint32_t mips, uint32_t arr, uint32_t fmt) { return e.words({w, mips, arr, fmt, 0, 8, 0, 0}); };
        auto create = [&](uint32_t w, uint32_t mips, uint32_t arr, uint32_t fmt, const Entries& v, uint32_t shift = 0) { return e.call("ID3D11Device", 4, {dev_g, desc(w, mips, arr, fmt), make_entries(v, shift), out}); };
        {   // 16 wide RGBA8, 3 mips, 2 slices: 64, 32, 16 bytes per slice, mip-major; pitches pass through
            Entries v = {{64, 64, 0}, {32, 32, 0}, {16, 16, 0}, {64, 64, 0}, {32, 32, 0}, {16, 16, 0}};
            e.mem.w32(out, 0); r = create(16, 3, 2, 28, v); HR(r, S_OK); LOG("CreateTexture1D w=16 mips=3 arr=2 fmt=28" + entries_log(v));
            EXPECT(proxy_iface(out) == "ID3D11Texture1D", "1D texture proxy is %s", proxy_iface(out).c_str());
            EXPECT(faults([&] { create(16, 3, 2, 28, v, 1); }), "the last 1D subresource is read in full"); g_log.clear();
        }
        {   // MipLevels 0 is the full chain from Width: 16, 8, 4, 2, 1 texels
            Entries v = {{64, 0, 0}, {32, 0, 0}, {16, 0, 0}, {8, 0, 0}, {4, 0, 0}};
            r = create(16, 0, 1, 28, v); HR(r, S_OK); LOG("CreateTexture1D w=16 mips=0 arr=1 fmt=28" + entries_log(v));
        }
        {   // BC1: 8 texels are two 8-byte blocks, then one block for every smaller mip
            Entries v = {{16, 0, 0}, {8, 0, 0}};
            r = create(8, 2, 1, 71, v); HR(r, S_OK); LOG("CreateTexture1D w=8 mips=2 arr=1 fmt=71" + entries_log(v));
            EXPECT(faults([&] { create(8, 2, 1, 71, v, 1); }), "the last BC1 block is read in full"); g_log.clear();
        }
        r = e.call("ID3D11Device", 4, {dev_g, desc(16, 1, 1, 28), 0, out}); HR(r, S_OK); LOG("CreateTexture1D w=16 mips=1 arr=1 fmt=28 init=null");   // no data reaches the host as null
        {   // invalid input never reaches the host
            const uint32_t good = e.put(std::vector<uint8_t>(64, 1).data(), 64);
            r = e.call("ID3D11Device", 4, {dev_g, desc(16, 1, 1, 28), e.words({0, 0, 0}), out}); HR(r, E_INVALIDARG);          // null pSysMem
            r = e.call("ID3D11Device", 4, {dev_g, desc(0, 1, 1, 28), e.words({good, 0, 0}), out}); HR(r, E_INVALIDARG);        // empty
            r = e.call("ID3D11Device", 4, {dev_g, desc(16385, 1, 1, 28), e.words({good, 0, 0}), out}); HR(r, E_INVALIDARG);    // wider than D3D11 allows
            r = e.call("ID3D11Device", 4, {dev_g, desc(16, 1, 2049, 28), e.words({good, 0, 0}), out}); HR(r, E_INVALIDARG);    // 2049 slices
            r = e.call("ID3D11Device", 4, {dev_g, desc(16, 1, 0, 28), e.words({good, 0, 0}), out}); HR(r, E_INVALIDARG);       // no slices
            r = e.call("ID3D11Device", 4, {dev_g, desc(16, 16, 1, 28), e.words({good, 0, 0}), out}); HR(r, E_INVALIDARG);      // 16 mips
            r = e.call("ID3D11Device", 4, {dev_g, 0, 0, out}); HR(r, E_POINTER);                                               // no descriptor
            g_gaps.clear(); r = e.call("ID3D11Device", 4, {dev_g, desc(16, 1, 1, 103), e.words({good, 0, 0}), out}); HR(r, gap);   // NV12 is planar
            EXPECT(g_gaps.size() == 1 && g_gaps[0] == tex1_gap, "gap line %s", g_gaps.empty() ? "(none)" : g_gaps[0].c_str());
            LOG();
        }
        r = e.call("ID3D11Device", 4, {dev_g, desc(16, 1, 1, 28), 0, 0}); HR(r, S_FALSE); LOG("CreateTexture1D w=16 mips=1 arr=1 fmt=28 init=null");   // validation-only
        Entries one = {{64, 64, 0}};
        e.mem.w32(out, 0x1234); g_hr = E_OUTOFMEMORY; r = create(16, 1, 1, 28, one);
        HR(r, E_OUTOFMEMORY); LOG("CreateTexture1D w=16 mips=1 arr=1 fmt=28" + entries_log(one)); EXPECT(e.mem.r32(out) == 0, "failed create leaves a null out");
        {   // a bad output pointer faults before a proxy takes the host texture, which is released
            const unsigned live = e.host.com.live();
            EXPECT(faults([&] { e.call("ID3D11Device", 4, {dev_g, desc(16, 1, 1, 28), 0, 0xDEAD0000u}); }), "a bad output pointer faults");
            LOG("CreateTexture1D w=16 mips=1 arr=1 fmt=28 init=null");
            EXPECT(g_pool.back().refs == 0 && e.host.com.live() == live, "bad output pointer leaked: refs=%d live %u -> %u", g_pool.back().refs, live, e.host.com.live());
        }
    }

    // ---- CreateTexture3D (device slot 6): {Width, Height, Depth, MipLevels, Format, Usage, Bind, CPU, Misc}
    {
        auto desc = [&](uint32_t w, uint32_t h, uint32_t d, uint32_t mips, uint32_t fmt) { return e.words({w, h, d, mips, fmt, 0, 8, 0, 0}); };
        auto create = [&](uint32_t w, uint32_t h, uint32_t d, uint32_t mips, uint32_t fmt, const Entries& v, uint32_t shift = 0) { return e.call("ID3D11Device", 6, {dev_g, desc(w, h, d, mips, fmt), make_entries(v, shift), out}); };
        {   // 8x8x4 RGBA8, 2 mips. Mip 0: 4 slices of 8 rows of 32 bytes = 3 * 256 + 256. Mip 1 (4x4x2): 64 + 64
            Entries v = {{1024, 32, 256}, {128, 16, 64}};
            e.mem.w32(out, 0); r = create(8, 8, 4, 2, 28, v); HR(r, S_OK); LOG("CreateTexture3D 8x8x4 mips=2 fmt=28" + entries_log(v));
            EXPECT(proxy_iface(out) == "ID3D11Texture3D", "3D texture proxy is %s", proxy_iface(out).c_str());
            EXPECT(faults([&] { create(8, 8, 4, 2, 28, v, 1); }), "the last 3D subresource is read in full"); g_log.clear();
        }
        {   // a one-slice mip ignores the slice pitch: 4x4x2 then 2x2x1 (a 2-row image at an 8-byte pitch is 16 bytes)
            Entries v = {{128, 16, 64}, {16, 8, 0}};
            r = create(4, 4, 2, 2, 28, v); HR(r, S_OK); LOG("CreateTexture3D 4x4x2 mips=2 fmt=28" + entries_log(v));
        }
        {   // MipLevels 0 is the chain from the largest of the three: 4x4x4, 2x2x2, 1x1x1
            Entries v = {{256, 16, 64}, {32, 8, 16}, {4, 0, 0}};
            r = create(4, 4, 4, 0, 28, v); HR(r, S_OK); LOG("CreateTexture3D 4x4x4 mips=0 fmt=28" + entries_log(v));
        }
        {   // BC3: 8x8 is two block rows of 32 bytes, so a slice is 32 + 32 and two slices are 64 + 64
            Entries v = {{128, 32, 64}};
            r = create(8, 8, 2, 1, 77, v); HR(r, S_OK); LOG("CreateTexture3D 8x8x2 mips=1 fmt=77" + entries_log(v));
            EXPECT(faults([&] { create(8, 8, 2, 1, 77, v, 1); }), "the last BC3 slice is read to its last row"); g_log.clear();
        }
        r = e.call("ID3D11Device", 6, {dev_g, desc(4, 4, 4, 1, 28), 0, out}); HR(r, S_OK); LOG("CreateTexture3D 4x4x4 mips=1 fmt=28 init=null");
        {   // invalid input never reaches the host
            const uint32_t good = e.put(std::vector<uint8_t>(64, 1).data(), 64);
            auto bad = [&](uint32_t w, uint32_t h, uint32_t d, uint32_t mips, uint32_t fmt, uint32_t at, uint32_t pitch, uint32_t slice) {
                return e.call("ID3D11Device", 6, {dev_g, desc(w, h, d, mips, fmt), e.words({at, pitch, slice}), out}); };
            r = bad(4, 4, 2, 1, 28, 0, 16, 64); HR(r, E_INVALIDARG);         // null pSysMem
            r = bad(4, 4, 2, 1, 28, good, 16, 32); HR(r, E_INVALIDARG);      // a slice pitch smaller than one 64-byte image
            r = bad(4, 4, 2, 1, 28, good, 16, 0); HR(r, E_INVALIDARG);       // no slice pitch for two slices
            r = bad(4, 4, 1, 1, 28, good, 0, 0); HR(r, E_INVALIDARG);        // no row pitch for four rows
            r = bad(4, 4, 1, 1, 28, good, 8, 0); HR(r, E_INVALIDARG);        // a pitch smaller than the 16-byte row
            r = bad(0, 4, 1, 1, 28, good, 16, 64); HR(r, E_INVALIDARG);      // empty
            r = bad(4, 0, 1, 1, 28, good, 16, 64); HR(r, E_INVALIDARG);
            r = bad(4, 4, 0, 1, 28, good, 16, 64); HR(r, E_INVALIDARG);
            r = bad(16385, 4, 1, 1, 28, good, 16, 64); HR(r, E_INVALIDARG);  // beyond D3D11's limits
            r = bad(4, 16385, 1, 1, 28, good, 16, 64); HR(r, E_INVALIDARG);
            r = bad(4, 4, 16385, 1, 28, good, 16, 64); HR(r, E_INVALIDARG);
            r = bad(4, 4, 4, 16, 28, good, 16, 64); HR(r, E_INVALIDARG);     // 16 mips
            r = bad(1024, 1024, 16, 1, 28, good, 4096, 4194304); HR(r, E_INVALIDARG);   // 64 MiB is past the guest window
            r = bad(4, 4, 2, 1, 28, good, 16, 0xFFFFFFFFu); HR(r, E_INVALIDARG);        // a slice pitch that overflows 32 bits
            r = e.call("ID3D11Device", 6, {dev_g, 0, 0, out}); HR(r, E_POINTER);
            g_gaps.clear(); r = bad(4, 4, 1, 1, 103, good, 16, 0); HR(r, gap);
            EXPECT(g_gaps.size() == 1 && g_gaps[0] == tex3_gap, "gap line %s", g_gaps.empty() ? "(none)" : g_gaps[0].c_str());
            LOG();
        }
        r = e.call("ID3D11Device", 6, {dev_g, desc(4, 4, 4, 1, 28), 0, 0}); HR(r, S_FALSE); LOG("CreateTexture3D 4x4x4 mips=1 fmt=28 init=null");
        Entries one = {{256, 16, 64}};
        e.mem.w32(out, 0x1234); g_hr = E_OUTOFMEMORY; r = create(4, 4, 4, 1, 28, one);
        HR(r, E_OUTOFMEMORY); LOG("CreateTexture3D 4x4x4 mips=1 fmt=28" + entries_log(one)); EXPECT(e.mem.r32(out) == 0, "failed create leaves a null out");
        {
            const unsigned live = e.host.com.live();
            EXPECT(faults([&] { e.call("ID3D11Device", 6, {dev_g, desc(4, 4, 4, 1, 28), 0, 0xDEAD0000u}); }), "a bad output pointer faults");
            LOG("CreateTexture3D 4x4x4 mips=1 fmt=28 init=null");
            EXPECT(g_pool.back().refs == 0 && e.host.com.live() == live, "bad output pointer leaked: refs=%d live %u -> %u", g_pool.back().refs, live, e.host.com.live());
        }
    }

    // ---- Shared fakes for the rest: a buffer, a texture of each dimension, views, states, shaders
    auto make_res = [&](const char* iface, void** vt, D3D11_RESOURCE_DIMENSION dim) { Fake* f = make(vt); f->dim = dim; return std::make_pair(f, e.proxy(iface, f)); };
    auto [buf, buf_g] = make_res("ID3D11Buffer", vt_buf, D3D11_RESOURCE_DIMENSION_BUFFER);
    auto [buf2, buf2_g] = make_res("ID3D11Buffer", vt_buf, D3D11_RESOURCE_DIMENSION_BUFFER);
    auto [t1, t1_g] = make_res("ID3D11Texture1D", vt_tex1, D3D11_RESOURCE_DIMENSION_TEXTURE1D);
    auto [t2, t2_g] = make_res("ID3D11Texture2D", vt_tex, D3D11_RESOURCE_DIMENSION_TEXTURE2D);
    auto [t3, t3_g] = make_res("ID3D11Texture3D", vt_tex3, D3D11_RESOURCE_DIMENSION_TEXTURE3D);
    (void)t1_g; (void)t2_g; (void)t3_g;
    auto fake_of = [&](const char* iface, void** vt) { Fake* f = make(vt); return std::make_pair(f, e.proxy(iface, f)); };
    auto [rtv, rtv_g] = fake_of("ID3D11RenderTargetView", vt_view);
    auto [rtv2, rtv2_g] = fake_of("ID3D11RenderTargetView", vt_view);
    auto [dsv, dsv_g] = fake_of("ID3D11DepthStencilView", vt_view);
    auto [srv, srv_g] = fake_of("ID3D11ShaderResourceView", vt_view);
    auto [srv2, srv2_g] = fake_of("ID3D11ShaderResourceView", vt_view);
    auto [uav, uav_g] = fake_of("ID3D11UnorderedAccessView", vt_view);
    auto [smp, smp_g] = fake_of("ID3D11SamplerState", vt_state);
    auto [gs, gs_g] = fake_of("ID3D11GeometryShader", vt_child);
    auto [cs, cs_g] = fake_of("ID3D11ComputeShader", vt_child);

    // ---- CreateUnorderedAccessView (device slot 8): desc is {Format, ViewDimension, three DWORDs of the union}
    {
        r = e.call("ID3D11Device", 8, {dev_g, buf_g, e.words({0, D3D11_UAV_DIMENSION_BUFFER, 0, 16, 0}), out}); HR(r, S_OK);
        LOG(F("CreateUnorderedAccessView res=%d fmt=0 dim=%u", buf->id, unsigned(D3D11_UAV_DIMENSION_BUFFER)));
        EXPECT(proxy_iface(out) == "ID3D11UnorderedAccessView", "UAV proxy is %s", proxy_iface(out).c_str());
        r = e.call("ID3D11Device", 8, {dev_g, t2_g, 0, out}); HR(r, S_OK); LOG(F("CreateUnorderedAccessView res=%d desc=null", t2->id));
        r = e.call("ID3D11Device", 8, {dev_g, t2_g, 0, 0}); HR(r, S_FALSE); LOG(F("CreateUnorderedAccessView res=%d desc=null", t2->id));   // validation-only
        e.mem.w32(out, 0x1234); g_hr = E_INVALIDARG; r = e.call("ID3D11Device", 8, {dev_g, t2_g, 0, out});
        HR(r, E_INVALIDARG); LOG(F("CreateUnorderedAccessView res=%d desc=null", t2->id)); EXPECT(e.mem.r32(out) == 0, "failed create leaves a null out");
        const unsigned live = e.host.com.live();
        EXPECT(faults([&] { e.call("ID3D11Device", 8, {dev_g, t2_g, 0, 0xDEAD0000u}); }), "a bad output pointer faults");
        LOG(F("CreateUnorderedAccessView res=%d desc=null", t2->id));
        EXPECT(g_pool.back().refs == 0 && e.host.com.live() == live, "bad output pointer leaked: refs=%d", g_pool.back().refs);
    }

    // ---- CreateGeometryShader (device slot 13) and CreateComputeShader (slot 18): {this, code, length, linkage, out}
    for (const auto& sh : {std::make_tuple(13u, "CreateGeometryShader", "ID3D11GeometryShader"), std::make_tuple(18u, "CreateComputeShader", "ID3D11ComputeShader")}) {
        const unsigned slot = std::get<0>(sh); const std::string name = std::get<1>(sh), iface = std::get<2>(sh);
        const uint32_t code = e.put(std::vector<uint8_t>(12, 0x5A).data(), 12);
        const std::string want = F("%s len=12 first=90 link=null", name.c_str());
        e.mem.w32(out, 0); r = e.call("ID3D11Device", slot, {dev_g, code, 12, 0, out}); HR(r, S_OK); LOG(want);
        EXPECT(proxy_iface(out) == iface, "%s proxy is %s", name.c_str(), proxy_iface(out).c_str());
        r = e.call("ID3D11Device", slot, {dev_g, code, 12, 0, 0}); HR(r, S_FALSE); LOG(want);   // validation-only
        g_gaps.clear(); r = e.call("ID3D11Device", slot, {dev_g, code, 12, 0x1234, out}); HR(r, gap); LOG();   // class linkage has no proxy
        EXPECT(g_gaps.size() == 1 && g_gaps[0] == "x86 D3D11 gap: ID3D11Device::" + name + " class linkage", "%s gap line %s", name.c_str(), g_gaps.empty() ? "(none)" : g_gaps[0].c_str());
        r = e.call("ID3D11Device", slot, {dev_g, 0, 12, 0, out}); HR(r, E_POINTER);
        r = e.call("ID3D11Device", slot, {dev_g, code, 0, 0, out}); HR(r, E_POINTER); LOG();
        std::vector<uint8_t> tail(12, 0x5A);
        EXPECT(faults([&] { e.call("ID3D11Device", slot, {dev_g, e.at_end(tail, 1), 12, 0, out}); }), "%s reads all of the bytecode", name.c_str()); LOG();
        e.mem.w32(out, 0x1234); g_hr = E_OUTOFMEMORY; r = e.call("ID3D11Device", slot, {dev_g, code, 12, 0, out});
        HR(r, E_OUTOFMEMORY); LOG(want); EXPECT(e.mem.r32(out) == 0, "failed %s leaves a null out", name.c_str());
        const unsigned live = e.host.com.live();
        EXPECT(faults([&] { e.call("ID3D11Device", slot, {dev_g, code, 12, 0, 0xDEAD0000u}); }), "a bad output pointer faults");
        LOG(want); EXPECT(g_pool.back().refs == 0 && e.host.com.live() == live, "%s bad output pointer leaked: refs=%d", name.c_str(), g_pool.back().refs);
    }

    // ---- CheckFeatureSupport (device slot 33): {this, feature, data, size}
    {
        const std::array<std::array<uint32_t, 2>, 14> feats = {{{0, 8}, {1, 4}, {2, 8}, {3, 8}, {4, 4}, {5, 56}, {6, 4}, {7, 4}, {8, 8}, {9, 4}, {10, 16}, {11, 4}, {12, 4}, {13, 16}}};
        const uint32_t data = e.alloc(64);
        auto fill_in = [&](uint32_t size) { std::vector<uint32_t> in(size / 4, 0x1111); e.mem.write_bytes(data, in.data(), size); };
        for (const auto& f : feats) {
            fill_in(f[1]);
            r = e.call("ID3D11Device", 33, {dev_g, f[0], data, f[1]}); HR(r, S_OK);
            LOG(F("CheckFeatureSupport feature=%u size=%u in0=%u", f[0], f[1], 0x1111u));   // the guest's input crosses
            bool pattern = true; for (uint32_t i = 0; i < f[1] / 4; ++i) pattern = pattern && e.mem.r32(data + 4 * i) == 0xC0DE0000u + f[0] * 16 + i;
            EXPECT(pattern, "feature %u: the host's %u bytes reach the guest", f[0], f[1]);
            r = e.call("ID3D11Device", 33, {dev_g, f[0], data, f[1] - 4}); HR(r, E_INVALIDARG);   // exact sizes only
            r = e.call("ID3D11Device", 33, {dev_g, f[0], data, f[1] + 4}); HR(r, E_INVALIDARG);
            r = e.call("ID3D11Device", 33, {dev_g, f[0], data, 0}); HR(r, E_INVALIDARG);
            r = e.call("ID3D11Device", 33, {dev_g, f[0], 0, f[1]}); HR(r, E_POINTER);
            LOG();
        }
        fill_in(56); g_hr = E_INVALIDARG; r = e.call("ID3D11Device", 33, {dev_g, 5, data, 56});   // a failed query writes nothing back
        HR(r, E_INVALIDARG); LOG(F("CheckFeatureSupport feature=5 size=56 in0=%u", 0x1111u)); EXPECT(e.mem.r32(data) == 0x1111 && e.mem.r32(data + 52) == 0x1111, "a failed query writes nothing");
        for (uint32_t unknown : {14u, 19u, 20u, 0x1234u, 0xFFFFFFFFu}) {   // OPTIONS2 and later, and junk, are named gaps
            g_gaps.clear(); r = e.call("ID3D11Device", 33, {dev_g, unknown, data, 4}); HR(r, gap);
            EXPECT(g_gaps.size() == 1 && g_gaps[0] == "x86 D3D11 gap: ID3D11Device::CheckFeatureSupport feature", "feature %u gap line %s", unknown, g_gaps.empty() ? "(none)" : g_gaps[0].c_str());
        }
        LOG();
        std::vector<uint8_t> tail(8, 0);   // the input read hits the unmapped page
        EXPECT(faults([&] { e.call("ID3D11Device", 33, {dev_g, 0, e.at_end(tail, 1), 8}); }), "the input struct is read in full"); LOG();
    }

    // ---- Stage binds: GS (22, 23, 31, 32) and CS (71, 69, 67, 70), CS UAVs (68)
    {
        struct Stage { const char* name; unsigned cb, shader, srv, samp; uint32_t shader_g; int shader_id; };
        const Stage stages[] = {{"GS", 22, 23, 31, 32, gs_g, gs->id}, {"CS", 71, 69, 67, 70, cs_g, cs->id}};
        for (const auto& st : stages) {
            r = e.call("ID3D11DeviceContext", st.cb, {ctx_g, 2, 2, e.words({buf_g, 0})}); HR(r, 0); LOG(F("%sSetConstantBuffers start=2 n=2 v0=%d v1=0", st.name, buf->id));
            r = e.call("ID3D11DeviceContext", st.cb, {ctx_g, 0, 14, e.words(std::vector<uint32_t>(14, buf2_g))}); HR(r, 0); g_log.clear();
            r = e.call("ID3D11DeviceContext", st.cb, {ctx_g, 0, 15, e.words(std::vector<uint32_t>(15, buf2_g))}); HR(r, E_INVALIDARG);   // 14 slots
            r = e.call("ID3D11DeviceContext", st.cb, {ctx_g, 0, 1, 0}); HR(r, E_INVALIDARG);                                         // a count with no array
            r = e.call("ID3D11DeviceContext", st.srv, {ctx_g, 1, 2, e.words({srv_g, srv2_g})}); HR(r, 0); LOG(F("%sSetShaderResources start=1 n=2 v0=%d v1=%d", st.name, srv->id, srv2->id));
            r = e.call("ID3D11DeviceContext", st.srv, {ctx_g, 0, 129, e.words({srv_g})}); HR(r, E_INVALIDARG);
            r = e.call("ID3D11DeviceContext", st.samp, {ctx_g, 2, 2, e.words({smp_g, 0})}); HR(r, 0); LOG(F("%sSetSamplers start=2 n=2 v0=%d v1=0", st.name, smp->id));
            r = e.call("ID3D11DeviceContext", st.samp, {ctx_g, 0, 17, e.words({smp_g})}); HR(r, E_INVALIDARG);
            r = e.call("ID3D11DeviceContext", st.shader, {ctx_g, st.shader_g, 0, 0}); HR(r, 0); LOG(F("%sSetShader shader=%d ci=null n=0", st.name, st.shader_id));
            r = e.call("ID3D11DeviceContext", st.shader, {ctx_g, 0, 0, 0}); HR(r, 0); LOG(F("%sSetShader shader=0 ci=null n=0", st.name));
            g_gaps.clear(); r = e.call("ID3D11DeviceContext", st.shader, {ctx_g, st.shader_g, 0x1234, 1}); HR(r, gap); LOG();   // class instances have no proxy
            EXPECT(g_gaps.size() == 1 && g_gaps[0] == F("x86 D3D11 gap: ID3D11DeviceContext::%sSetShader class instances", st.name), "%s gap line %s", st.name, g_gaps.empty() ? "(none)" : g_gaps[0].c_str());
        }
        r = e.call("ID3D11DeviceContext", 68, {ctx_g, 1, 2, e.words({uav_g, 0}), e.words({7, kKeep})}); HR(r, 0);
        LOG(F("CSSetUnorderedAccessViews start=1 n=2 v0=%d v1=0 counts=7,4294967295", uav->id));   // initial counts cross; -1 keeps a counter
        r = e.call("ID3D11DeviceContext", 68, {ctx_g, 0, 1, e.words({uav_g}), 0}); HR(r, 0); LOG(F("CSSetUnorderedAccessViews start=0 n=1 v0=%d v1=0 counts=null", uav->id));
        r = e.call("ID3D11DeviceContext", 68, {ctx_g, 0, 65, e.words({uav_g}), 0}); HR(r, E_INVALIDARG);
        r = e.call("ID3D11DeviceContext", 68, {ctx_g, 0, 1, 0, 0}); HR(r, E_INVALIDARG); LOG();
        std::vector<uint8_t> tail(8, 0);   // the initial counts array ends on the unmapped page
        EXPECT(faults([&] { e.call("ID3D11DeviceContext", 68, {ctx_g, 0, 2, e.words({uav_g, 0}), e.at_end(tail, 1)}); }), "the initial counts are read in full"); LOG();
    }

    // ---- Dispatch (41), DispatchIndirect (42), DrawIndexedInstancedIndirect (39), DrawInstancedIndirect (40), GetType (112), GetContextFlags (113)
    r = e.call("ID3D11DeviceContext", 41, {ctx_g, 3, 4, 5}); LOG("Dispatch 3 4 5");
    r = e.call("ID3D11DeviceContext", 42, {ctx_g, buf_g, 16}); LOG(F("DispatchIndirect args=%d off=16", buf->id));
    r = e.call("ID3D11DeviceContext", 39, {ctx_g, buf_g, 32}); LOG(F("DrawIndexedInstancedIndirect args=%d off=32", buf->id));
    r = e.call("ID3D11DeviceContext", 40, {ctx_g, buf2_g, 0}); LOG(F("DrawInstancedIndirect args=%d off=0", buf2->id));
    for (unsigned slot : {42u, 39u, 40u}) { r = e.call("ID3D11DeviceContext", slot, {ctx_g, 0, 0}); HR(r, E_POINTER); }
    LOG();
    r = e.call("ID3D11DeviceContext", 112, {ctx_g}); HR(r, D3D11_DEVICE_CONTEXT_IMMEDIATE);   // an enum, returned as is
    r = e.call("ID3D11DeviceContext", 113, {ctx_g}); HR(r, 0x5); LOG();

    // ---- OMSetRenderTargetsAndUnorderedAccessViews (34): {this, nrtv, rtvs, dsv, uav_start, nuav, uavs, counts}
    {
        r = e.call("ID3D11DeviceContext", 34, {ctx_g, 2, e.words({rtv_g, rtv2_g}), dsv_g, 1, 2, e.words({uav_g, 0}), e.words({3, kKeep})}); HR(r, 0);
        LOG(F("OMSetRTAndUAV n=2 rtv=- rtv0=%d dsv=%d slot=1 nuav=2 uav=- uav0=%d counts=3,4294967295", rtv->id, dsv->id, uav->id));
        r = e.call("ID3D11DeviceContext", 34, {ctx_g, 1, e.words({rtv_g}), 0, 0, 1, e.words({uav_g}), 0}); HR(r, 0);
        LOG(F("OMSetRTAndUAV n=1 rtv=- rtv0=%d dsv=0 slot=0 nuav=1 uav=- uav0=%d counts=null", rtv->id, uav->id));
        // both sentinels: the arrays and the depth view are not read at all (these pointers would fault or be unknown proxies)
        r = e.call("ID3D11DeviceContext", 34, {ctx_g, kKeep, 0xDEADBEEFu, 0xBAD0BAD0u, 3, kKeep, 0xDEADBEEFu, 0xDEADBEEFu}); HR(r, 0);
        LOG("OMSetRTAndUAV n=4294967295 rtv=null rtv0=0 dsv=0 slot=3 nuav=4294967295 uav=null uav0=0 counts=null");
        // keep the targets, set the UAVs
        r = e.call("ID3D11DeviceContext", 34, {ctx_g, kKeep, 0, 0xBAD0BAD0u, 2, 1, e.words({uav_g}), e.words({9})}); HR(r, 0);
        LOG(F("OMSetRTAndUAV n=4294967295 rtv=null rtv0=0 dsv=0 slot=2 nuav=1 uav=- uav0=%d counts=9", uav->id));
        // set the targets, keep the UAVs
        r = e.call("ID3D11DeviceContext", 34, {ctx_g, 1, e.words({rtv_g}), dsv_g, 0, kKeep, 0xDEADBEEFu, 0xDEADBEEFu}); HR(r, 0);
        LOG(F("OMSetRTAndUAV n=1 rtv=- rtv0=%d dsv=%d slot=0 nuav=4294967295 uav=null uav0=0 counts=null", rtv->id, dsv->id));
        r = e.call("ID3D11DeviceContext", 34, {ctx_g, 0, 0, 0, 0, 0, 0, 0}); HR(r, 0); LOG("OMSetRTAndUAV n=0 rtv=- rtv0=0 dsv=0 slot=0 nuav=0 uav=- uav0=0 counts=null");
        r = e.call("ID3D11DeviceContext", 34, {ctx_g, 9, e.words(std::vector<uint32_t>(9, rtv_g)), 0, 0, 0, 0, 0}); HR(r, E_INVALIDARG);   // 8 targets
        r = e.call("ID3D11DeviceContext", 34, {ctx_g, 1, 0, 0, 0, 0, 0, 0}); HR(r, E_INVALIDARG);                                          // a count with no array
        r = e.call("ID3D11DeviceContext", 34, {ctx_g, 0, 0, 0, 0, 65, e.words({uav_g}), 0}); HR(r, E_INVALIDARG);                           // 64 UAV slots
        r = e.call("ID3D11DeviceContext", 34, {ctx_g, 0, 0, 0, 0, 1, 0, 0}); HR(r, E_INVALIDARG); LOG();
    }

    // ---- State readers. What the fake context has bound:
    g_st.viewports = {{0, 0, 640, 480, 0, 1}, {10, 20, 30, 40, 0.25f, 0.75f}}; g_st.rects = {{1, 2, 3, 4}};
    g_st.topology = D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP; g_st.index_format = DXGI_FORMAT_R16_UINT; g_st.index_offset = 8;
    g_st.factor[0] = 0.1f; g_st.factor[1] = 0.2f; g_st.factor[2] = 0.3f; g_st.factor[3] = 0.4f; g_st.mask = 0xFFFFFFF0u; g_st.stencil_ref = 7;
    {   // RSGetViewports (95) / RSGetScissorRects (96): the count is the capacity in and the bound number out
        const uint32_t va = e.alloc(24 * 4), cnt = e.alloc(4);
        auto pre = [&](uint32_t at, uint32_t n, uint8_t v) { std::vector<uint8_t> f(n, v); e.mem.write_bytes(at, f.data(), n); };
        pre(va, 96, 0xEE); e.mem.w32(cnt, 4); r = e.call("ID3D11DeviceContext", 95, {ctx_g, cnt, va}); HR(r, 0); LOG("RSGetViewports in=4 out=ptr");
        EXPECT(e.mem.r32(cnt) == 2, "bound viewports %u", e.mem.r32(cnt));
        EXPECT(guest_equals(va, &g_st.viewports[0], 24) && guest_equals(va + 24, &g_st.viewports[1], 24), "the bound viewports are copied");
        { std::vector<uint8_t> zero(48, 0); EXPECT(guest_equals(va + 48, zero.data(), 48), "unbound viewports read back zero"); }
        pre(va, 96, 0xEE); e.mem.w32(cnt, 1); r = e.call("ID3D11DeviceContext", 95, {ctx_g, cnt, va}); HR(r, 0); LOG("RSGetViewports in=1 out=ptr");
        { std::vector<uint8_t> unwritten(24, 0xEE); EXPECT(e.mem.r32(cnt) == 2 && guest_equals(va, &g_st.viewports[0], 24) && guest_equals(va + 24, unwritten.data(), 24), "a short array gets only its capacity, and the count says 2"); }
        e.mem.w32(cnt, 9); r = e.call("ID3D11DeviceContext", 95, {ctx_g, cnt, 0}); HR(r, 0); LOG("RSGetViewports in=9 out=null");   // count only
        EXPECT(e.mem.r32(cnt) == 2, "the count of bound viewports %u", e.mem.r32(cnt));
        e.mem.w32(cnt, 17); r = e.call("ID3D11DeviceContext", 95, {ctx_g, cnt, va}); HR(r, E_INVALIDARG);   // 16 at most
        r = e.call("ID3D11DeviceContext", 95, {ctx_g, 0, va}); HR(r, E_POINTER); LOG();
        pre(va, 96, 0xEE); e.mem.w32(cnt, 2); r = e.call("ID3D11DeviceContext", 96, {ctx_g, cnt, va}); HR(r, 0); LOG("RSGetScissorRects in=2 out=ptr");
        { std::vector<uint8_t> zero(16, 0); EXPECT(e.mem.r32(cnt) == 1 && guest_equals(va, &g_st.rects[0], 16) && guest_equals(va + 16, zero.data(), 16), "the bound rect, then zero"); }
        e.mem.w32(cnt, 5); r = e.call("ID3D11DeviceContext", 96, {ctx_g, cnt, 0}); HR(r, 0); LOG("RSGetScissorRects in=5 out=null"); EXPECT(e.mem.r32(cnt) == 1, "the count of bound rects");
        e.mem.w32(cnt, 17); r = e.call("ID3D11DeviceContext", 96, {ctx_g, cnt, va}); HR(r, E_INVALIDARG);
        r = e.call("ID3D11DeviceContext", 96, {ctx_g, 0, va}); HR(r, E_POINTER); LOG();
    }
    // RSGetState (94) and IAGetInputLayout (78): one object in an optional slot
    auto object_getter = [&](const char* name, unsigned slot, Fake** field, const char* iface, void** vt) {
        Fake* known = make(vt); const uint32_t known_g = e.proxy(iface, known);
        *field = known; int refs = known->refs; const unsigned guest = gref(known_g);
        r = e.call("ID3D11DeviceContext", slot, {ctx_g, out}); HR(r, 0); LOG(name);
        EXPECT(e.mem.r32(out) == known_g && known->refs == refs && gref(known_g) == guest + 1, "%s: a proxied object is shared (host refs %d->%d, guest %u->%u)", name, refs, known->refs, guest, gref(known_g));
        Fake* fresh = make(vt); *field = fresh; const unsigned live = e.host.com.live();   // no proxy yet: the call makes one and keeps the host reference
        r = e.call("ID3D11DeviceContext", slot, {ctx_g, out}); HR(r, 0); LOG(name);
        const uint32_t g = e.mem.r32(out);
        EXPECT(g && proxy_iface(out) == iface && e.host.com.live() == live + 1 && fresh->refs == 2, "%s: a new proxy owns one host reference (live %u->%u refs %d)", name, live, e.host.com.live(), fresh->refs);
        e.host.com.guest_release(e.host.com.by_guest(g));
        EXPECT(fresh->refs == 1 && e.host.com.live() == live, "%s: releasing the proxy releases the host reference (refs %d)", name, fresh->refs);
        *field = nullptr; e.mem.w32(out, 0x1234); r = e.call("ID3D11DeviceContext", slot, {ctx_g, out}); HR(r, 0); LOG(name);
        EXPECT(e.mem.r32(out) == 0, "%s: an unbound slot reads back null", name);
        r = e.call("ID3D11DeviceContext", slot, {ctx_g, 0}); HR(r, E_POINTER); LOG();
        *field = known; refs = known->refs;
        EXPECT(faults([&] { e.call("ID3D11DeviceContext", slot, {ctx_g, 0xDEAD0000u}); }), "%s: a bad output pointer faults", name); LOG(name);
        EXPECT(known->refs == refs && gref(known_g) == guest + 1, "%s: a bad output pointer leaked (host refs %d->%d)", name, refs, known->refs);
        *field = nullptr;
    };
    object_getter("RSGetState", 94, &g_st.rs, "ID3D11RasterizerState", vt_state);
    object_getter("IAGetInputLayout", 78, &g_st.layout, "ID3D11InputLayout", vt_child);
    {   // IAGetPrimitiveTopology (83)
        e.mem.w32(out, 0); r = e.call("ID3D11DeviceContext", 83, {ctx_g, out}); HR(r, 0); LOG("IAGetPrimitiveTopology");
        EXPECT(e.mem.r32(out) == D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP, "topology %u", e.mem.r32(out));
        r = e.call("ID3D11DeviceContext", 83, {ctx_g, 0}); HR(r, E_POINTER); LOG();
    }
    {   // IAGetIndexBuffer (80): {this, buffer*, format*, offset*}, every output optional
        const uint32_t bo = e.words({0xAA}), fo = e.words({0xBB}), oo = e.words({0xCC});
        g_st.index = buf; const int refs = buf->refs; const unsigned guest = gref(buf_g);
        r = e.call("ID3D11DeviceContext", 80, {ctx_g, bo, fo, oo}); HR(r, 0); LOG("IAGetIndexBuffer buf=ptr fmt=ptr off=ptr");
        EXPECT(e.mem.r32(bo) == buf_g && e.mem.r32(fo) == DXGI_FORMAT_R16_UINT && e.mem.r32(oo) == 8, "index buffer 0x%08x fmt %u off %u", e.mem.r32(bo), e.mem.r32(fo), e.mem.r32(oo));
        EXPECT(buf->refs == refs && gref(buf_g) == guest + 1, "the index buffer proxy is shared (host refs %d->%d)", refs, buf->refs);
        e.mem.w32(fo, 0xBB); e.mem.w32(oo, 0xCC); r = e.call("ID3D11DeviceContext", 80, {ctx_g, 0, fo, 0}); HR(r, 0); LOG("IAGetIndexBuffer buf=null fmt=ptr off=null");   // only the format
        EXPECT(e.mem.r32(fo) == DXGI_FORMAT_R16_UINT && e.mem.r32(oo) == 0xCC && buf->refs == refs && gref(buf_g) == guest + 1, "an output left null is not asked for");
        r = e.call("ID3D11DeviceContext", 80, {ctx_g, 0, 0, 0}); HR(r, 0); LOG("IAGetIndexBuffer buf=null fmt=null off=null");
        g_st.index = nullptr; e.mem.w32(bo, 0xAA); r = e.call("ID3D11DeviceContext", 80, {ctx_g, bo, 0, 0}); HR(r, 0); LOG("IAGetIndexBuffer buf=ptr fmt=null off=null");
        EXPECT(e.mem.r32(bo) == 0, "no index buffer reads back null");
        g_st.index = buf2; const int refs2 = buf2->refs;   // a bad output pointer faults before the host hands out a reference
        EXPECT(faults([&] { e.call("ID3D11DeviceContext", 80, {ctx_g, 0xDEAD0000u, 0, 0}); }), "a bad buffer pointer faults"); LOG();
        EXPECT(buf2->refs == refs2, "a bad pointer leaked (host refs %d->%d)", refs2, buf2->refs);
        Fake* fresh = make(vt_buf); fresh->dim = D3D11_RESOURCE_DIMENSION_BUFFER; g_st.index = fresh;   // a new buffer proxy is hooked like a created one
        r = e.call("ID3D11DeviceContext", 80, {ctx_g, bo, 0, 0}); HR(r, 0); LOG("IAGetIndexBuffer buf=ptr fmt=null off=null");
        EXPECT(proxy_iface(bo) == "ID3D11Buffer" && fresh->refs == 2, "a new index buffer proxy (refs %d)", fresh->refs);
        e.host.com.guest_release(e.host.com.by_guest(e.mem.r32(bo))); EXPECT(fresh->refs == 1, "released with its proxy (refs %d)", fresh->refs);
        g_st.index = nullptr;
    }
    {   // OMGetRenderTargets (89): {this, count, rtvs, dsv}
        Fake* fresh = make(vt_view); g_st.rtv[0] = rtv; g_st.rtv[1] = nullptr; g_st.rtv[2] = fresh; g_st.dsv = dsv;
        const int refs = rtv->refs, dsv_refs = dsv->refs; const unsigned guest = gref(rtv_g), dsv_guest = gref(dsv_g);
        const uint32_t arr = e.words({kKeep, kKeep, kKeep}), dsvo = e.words({kKeep});
        r = e.call("ID3D11DeviceContext", 89, {ctx_g, 3, arr, dsvo}); HR(r, 0); LOG("OMGetRenderTargets n=3 rtv=ptr dsv=ptr");
        EXPECT(e.mem.r32(arr) == rtv_g && e.mem.r32(arr + 4) == 0 && e.mem.r32(arr + 8) != 0 && e.mem.r32(dsvo) == dsv_g, "targets 0x%08x 0x%08x 0x%08x depth 0x%08x", e.mem.r32(arr), e.mem.r32(arr + 4), e.mem.r32(arr + 8), e.mem.r32(dsvo));
        EXPECT(std::string(e.iface_of(arr + 8)) == "ID3D11RenderTargetView", "a new target gets its own proxy");
        EXPECT(rtv->refs == refs && gref(rtv_g) == guest + 1 && dsv->refs == dsv_refs && gref(dsv_g) == dsv_guest + 1 && fresh->refs == 2, "refs: rtv %d->%d dsv %d->%d new %d", refs, rtv->refs, dsv_refs, dsv->refs, fresh->refs);
        e.host.com.guest_release(e.host.com.by_guest(e.mem.r32(arr + 8))); EXPECT(fresh->refs == 1, "released with its proxy (refs %d)", fresh->refs);
        e.mem.w32(dsvo, kKeep); r = e.call("ID3D11DeviceContext", 89, {ctx_g, 0, 0, dsvo}); HR(r, 0); LOG("OMGetRenderTargets n=0 rtv=null dsv=ptr");   // depth only
        EXPECT(e.mem.r32(dsvo) == dsv_g, "depth only");
        e.mem.w32(arr, kKeep); e.mem.w32(arr + 4, kKeep); r = e.call("ID3D11DeviceContext", 89, {ctx_g, 2, arr, 0}); HR(r, 0); LOG("OMGetRenderTargets n=2 rtv=ptr dsv=null");   // targets only
        EXPECT(e.mem.r32(arr) == rtv_g && e.mem.r32(arr + 4) == 0, "targets only");
        r = e.call("ID3D11DeviceContext", 89, {ctx_g, 5, 0, 0}); HR(r, 0); LOG("OMGetRenderTargets n=0 rtv=null dsv=null");   // nothing asked for
        r = e.call("ID3D11DeviceContext", 89, {ctx_g, 9, arr, dsvo}); HR(r, E_INVALIDARG); LOG();   // 8 targets
        std::vector<uint8_t> tail(12, 0);   // the third slot is on the unmapped page: the call faults before the host hands out a reference
        EXPECT(faults([&] { e.call("ID3D11DeviceContext", 89, {ctx_g, 3, e.at_end(tail, 4), dsvo}); }), "an array that ends early faults"); LOG();
        EXPECT(rtv->refs == refs && dsv->refs == dsv_refs, "a bad array leaked (rtv %d->%d dsv %d->%d)", refs, rtv->refs, dsv_refs, dsv->refs);
        g_st.rtv[0] = g_st.rtv[2] = nullptr; g_st.dsv = nullptr;
        e.mem.w32(arr, kKeep); e.mem.w32(dsvo, kKeep); r = e.call("ID3D11DeviceContext", 89, {ctx_g, 1, arr, dsvo}); HR(r, 0); LOG("OMGetRenderTargets n=1 rtv=ptr dsv=ptr");
        EXPECT(e.mem.r32(arr) == 0 && e.mem.r32(dsvo) == 0, "nothing bound reads back null");
    }
    {   // OMGetBlendState (91): {this, state*, factor[4], mask*}; OMGetDepthStencilState (92): {this, state*, ref*}
        auto [blend, blend_g] = fake_of("ID3D11BlendState", vt_state); g_st.blend = blend; const int refs = blend->refs; const unsigned guest = gref(blend_g);
        const uint32_t so = e.words({kKeep}), fo = e.alloc(16), mo = e.words({kKeep});
        r = e.call("ID3D11DeviceContext", 91, {ctx_g, so, fo, mo}); HR(r, 0); LOG("OMGetBlendState state=ptr factor=ptr mask=ptr");
        EXPECT(e.mem.r32(so) == blend_g && guest_equals(fo, g_st.factor, 16) && e.mem.r32(mo) == 0xFFFFFFF0u, "blend state 0x%08x mask 0x%08x", e.mem.r32(so), e.mem.r32(mo));
        EXPECT(blend->refs == refs && gref(blend_g) == guest + 1, "the blend proxy is shared (host refs %d->%d)", refs, blend->refs);
        e.mem.w32(mo, 0); r = e.call("ID3D11DeviceContext", 91, {ctx_g, 0, 0, mo}); HR(r, 0); LOG("OMGetBlendState state=null factor=null mask=ptr");
        EXPECT(e.mem.r32(mo) == 0xFFFFFFF0u && blend->refs == refs, "only the mask is asked for");
        r = e.call("ID3D11DeviceContext", 91, {ctx_g, 0, 0, 0}); HR(r, 0); LOG("OMGetBlendState state=null factor=null mask=null");
        g_st.blend = nullptr; r = e.call("ID3D11DeviceContext", 91, {ctx_g, so, 0, 0}); HR(r, 0); LOG("OMGetBlendState state=ptr factor=null mask=null");
        EXPECT(e.mem.r32(so) == 0, "no blend state reads back null");
        g_st.blend = blend; std::vector<uint8_t> tail(16, 0);   // a bad factor pointer faults before the host hands out a reference
        EXPECT(faults([&] { e.call("ID3D11DeviceContext", 91, {ctx_g, so, e.at_end(tail, 1), 0}); }), "a bad factor pointer faults"); LOG();
        EXPECT(blend->refs == refs, "a bad pointer leaked (host refs %d->%d)", refs, blend->refs);
        auto [dss, dss_g] = fake_of("ID3D11DepthStencilState", vt_state); g_st.depth_state = dss; const int drefs = dss->refs;
        const uint32_t ro = e.words({kKeep});
        r = e.call("ID3D11DeviceContext", 92, {ctx_g, so, ro}); HR(r, 0); LOG("OMGetDepthStencilState state=ptr ref=ptr");
        EXPECT(e.mem.r32(so) == dss_g && e.mem.r32(ro) == 7 && dss->refs == drefs, "depth-stencil state 0x%08x ref %u", e.mem.r32(so), e.mem.r32(ro));
        e.mem.w32(ro, kKeep); r = e.call("ID3D11DeviceContext", 92, {ctx_g, 0, ro}); HR(r, 0); LOG("OMGetDepthStencilState state=null ref=ptr"); EXPECT(e.mem.r32(ro) == 7, "only the ref");
        r = e.call("ID3D11DeviceContext", 92, {ctx_g, 0, 0}); HR(r, 0); LOG("OMGetDepthStencilState state=null ref=null");
        EXPECT(faults([&] { e.call("ID3D11DeviceContext", 92, {ctx_g, 0xDEAD0000u, ro}); }), "a bad state pointer faults"); LOG();
        EXPECT(dss->refs == drefs, "a bad pointer leaked (host refs %d->%d)", drefs, dss->refs);
        g_st.depth_state = nullptr;
    }

    // ---- View GetResource (slot 7): the resource is wrapped as the interface its dimension names
    {
        for (const char* iface : {"ID3D11RenderTargetView", "ID3D11ShaderResourceView", "ID3D11DepthStencilView", "ID3D11UnorderedAccessView"}) {
            auto view = [&](Fake* res) { Fake* v = make(vt_view); v->link = res; return std::make_pair(v, e.proxy(iface, v)); };
            const std::pair<Fake*, const char*> cases[] = {{buf, "ID3D11Buffer"}, {t1, "ID3D11Texture1D"}, {t2, "ID3D11Texture2D"}, {t3, "ID3D11Texture3D"}};
            for (const auto& c : cases) {
                auto [v, v_g] = view(c.first); const int refs = c.first->refs;
                e.mem.w32(out, 0x1234); r = e.call(iface, 7, {v_g, out}); HR(r, 0);
                EXPECT(proxy_iface(out) == c.second, "%s::GetResource is %s, want %s", iface, proxy_iface(out).c_str(), c.second);
                EXPECT(c.first->refs == refs, "%s::GetResource of %s changed the host refs %d->%d (the resource's proxy already holds one)", iface, c.second, refs, c.first->refs);
            }
            {   // a resource no proxy exists for yet gets one, which keeps the host reference and drops it on release
                Fake* fresh = make(vt_tex3); fresh->dim = D3D11_RESOURCE_DIMENSION_TEXTURE3D; auto [v, v_g] = view(fresh);
                r = e.call(iface, 7, {v_g, out}); HR(r, 0);
                EXPECT(proxy_iface(out) == "ID3D11Texture3D" && fresh->refs == 2, "%s::GetResource of a new resource (refs %d)", iface, fresh->refs);
                e.host.com.guest_release(e.host.com.by_guest(e.mem.r32(out))); EXPECT(fresh->refs == 1, "released with its proxy (refs %d)", fresh->refs);
            }
            {   // a dimension with no proxy is a named gap, and the host reference is released
                Fake* odd = make(vt_buf); auto [v, v_g] = view(odd); g_gaps.clear(); e.mem.w32(out, 0x1234);
                r = e.call(iface, 7, {v_g, out}); HR(r, 0);
                EXPECT(e.mem.r32(out) == 0 && odd->refs == 1, "%s::GetResource of an unknown dimension (out 0x%08x refs %d)", iface, e.mem.r32(out), odd->refs);
                EXPECT(g_gaps.size() == 1 && g_gaps[0] == F("x86 D3D11 gap: %s::GetResource resource type", iface), "gap line %s", g_gaps.empty() ? "(none)" : g_gaps[0].c_str());
            }
            {   // no resource, no output, and a bad output pointer
                auto [v, v_g] = view(nullptr); e.mem.w32(out, 0x1234);
                r = e.call(iface, 7, {v_g, out}); HR(r, 0); EXPECT(e.mem.r32(out) == 0, "a view with no resource reads back null");
                r = e.call(iface, 7, {v_g, 0}); HR(r, E_POINTER);
                auto [v2, v2_g] = view(buf); const int refs = buf->refs; const unsigned guest = gref(buf_g);
                EXPECT(faults([&] { e.call(iface, 7, {v2_g, 0xDEAD0000u}); }), "%s::GetResource with a bad output pointer faults", iface);
                EXPECT(buf->refs == refs && gref(buf_g) == guest, "%s::GetResource bad pointer leaked (host %d->%d guest %u->%u)", iface, refs, buf->refs, guest, gref(buf_g));
            }
        }
    }

    // ---- GetDesc: views at slot 8, states at slot 7, 1D/3D textures at slot 10; each copies the host's descriptor
    {
        struct Case { const char* iface; void** vt; unsigned slot; uint32_t size; };
        const Case cases[] = {{"ID3D11RenderTargetView", vt_view, 8, sizeof(D3D11_RENDER_TARGET_VIEW_DESC)}, {"ID3D11ShaderResourceView", vt_view, 8, sizeof(D3D11_SHADER_RESOURCE_VIEW_DESC)},
            {"ID3D11DepthStencilView", vt_view, 8, sizeof(D3D11_DEPTH_STENCIL_VIEW_DESC)}, {"ID3D11UnorderedAccessView", vt_view, 8, sizeof(D3D11_UNORDERED_ACCESS_VIEW_DESC)},
            {"ID3D11BlendState", vt_state, 7, sizeof(D3D11_BLEND_DESC)}, {"ID3D11RasterizerState", vt_state, 7, sizeof(D3D11_RASTERIZER_DESC)},
            {"ID3D11DepthStencilState", vt_state, 7, sizeof(D3D11_DEPTH_STENCIL_DESC)}, {"ID3D11SamplerState", vt_state, 7, sizeof(D3D11_SAMPLER_DESC)}};
        for (const auto& c : cases) {
            Fake* f = make(c.vt); f->raw_size = c.size; for (uint32_t i = 0; i < c.size; ++i) f->raw[i] = uint8_t(i * 3 + 1);
            const uint32_t g = e.proxy(c.iface, f), o = e.alloc(c.size + 8);
            e.mem.w32(o + c.size, 0xFEEDFACEu);
            r = e.call(c.iface, c.slot, {g, o}); HR(r, 0);
            EXPECT(guest_equals(o, f->raw, c.size) && e.mem.r32(o + c.size) == 0xFEEDFACEu, "%s::GetDesc copies exactly %u bytes", c.iface, c.size);
            r = e.call(c.iface, c.slot, {g, 0}); HR(r, E_POINTER);
            std::vector<uint8_t> tail(c.size, 0);
            EXPECT(faults([&] { e.call(c.iface, c.slot, {g, e.at_end(tail, 1)}); }), "%s::GetDesc writes all %u bytes", c.iface, c.size);
        }
        // ID3D11Texture1D / ID3D11Texture3D: GetType (7) and GetDesc (10)
        const uint32_t t1_g2 = e.proxy("ID3D11Texture1D", t1), t3_g2 = e.proxy("ID3D11Texture3D", t3), o = e.alloc(64);
        t1->tex1.Width = 256; t1->tex1.MipLevels = 5; t1->tex1.ArraySize = 3; t1->tex1.Format = DXGI_FORMAT_R8_UNORM; t1->tex1.BindFlags = 8;
        t3->tex3.Width = 32; t3->tex3.Height = 16; t3->tex3.Depth = 8; t3->tex3.MipLevels = 4; t3->tex3.Format = DXGI_FORMAT_R16_FLOAT; t3->tex3.MiscFlags = 1;
        r = e.call("ID3D11Texture1D", 7, {t1_g2, o}); EXPECT(e.mem.r32(o) == D3D11_RESOURCE_DIMENSION_TEXTURE1D, "1D type %u", e.mem.r32(o));
        r = e.call("ID3D11Texture3D", 7, {t3_g2, o}); EXPECT(e.mem.r32(o) == D3D11_RESOURCE_DIMENSION_TEXTURE3D, "3D type %u", e.mem.r32(o));
        r = e.call("ID3D11Texture1D", 7, {t1_g2, 0}); HR(r, E_POINTER);
        r = e.call("ID3D11Texture1D", 10, {t1_g2, o}); EXPECT(guest_equals(o, &t1->tex1, sizeof t1->tex1) && e.mem.r32(o) == 256, "1D desc");
        r = e.call("ID3D11Texture3D", 10, {t3_g2, o}); EXPECT(guest_equals(o, &t3->tex3, sizeof t3->tex3) && e.mem.r32(o + 8) == 8, "3D desc");
        r = e.call("ID3D11Texture1D", 10, {t1_g2, 0}); HR(r, E_POINTER);
        r = e.call("ID3D11Texture3D", 10, {t3_g2, 0}); HR(r, E_POINTER);
    }

    // ---- IDXGISwapChain::GetDevice (slot 7): {this, riid, out}
    {
        const GUID dev_iid = __uuidof(ID3D11Device), unk_iid = __uuidof(IUnknown), other_iid = __uuidof(ID3D11DeviceContext);   // a context is not the swap chain's device
        const uint32_t dev_iid_g = e.put(&dev_iid, sizeof dev_iid), unk_iid_g = e.put(&unk_iid, sizeof unk_iid), other_iid_g = e.put(&other_iid, sizeof other_iid);
        const int refs = dev->refs; const unsigned guest = gref(dev_g);
        e.mem.w32(out, 0x1234); r = e.call("IDXGISwapChain", 7, {sw_g, dev_iid_g, out}); HR(r, S_OK); LOG("SwapChain GetDevice iid=ID3D11Device");
        EXPECT(e.mem.r32(out) == dev_g && dev->refs == refs && gref(dev_g) == guest + 1, "ID3D11Device: out 0x%08x host refs %d->%d", e.mem.r32(out), refs, dev->refs);
        e.mem.w32(out, 0x1234); r = e.call("IDXGISwapChain", 7, {sw_g, unk_iid_g, out}); HR(r, S_OK); LOG("SwapChain GetDevice iid=ID3D11Device");   // IUnknown is the same device proxy
        EXPECT(e.mem.r32(out) == dev_g && dev->refs == refs && gref(dev_g) == guest + 2, "IUnknown: out 0x%08x host refs %d->%d", e.mem.r32(out), refs, dev->refs);
        e.mem.w32(out, 0x1234); r = e.call("IDXGISwapChain", 7, {sw_g, other_iid_g, out}); HR(r, E_NOINTERFACE); LOG();   // no proxy for it: not asked, nothing leaked
        EXPECT(e.mem.r32(out) == 0 && dev->refs == refs && gref(dev_g) == guest + 2, "unbridged IID: out 0x%08x host refs %d->%d", e.mem.r32(out), refs, dev->refs);
        r = e.call("IDXGISwapChain", 7, {sw_g, 0, out}); HR(r, E_POINTER);
        r = e.call("IDXGISwapChain", 7, {sw_g, dev_iid_g, 0}); HR(r, E_POINTER); LOG();
        EXPECT(faults([&] { e.call("IDXGISwapChain", 7, {sw_g, dev_iid_g, 0xDEAD0000u}); }), "a bad output pointer faults"); LOG();
        EXPECT(dev->refs == refs && gref(dev_g) == guest + 2, "a bad output pointer leaked (host refs %d->%d)", refs, dev->refs);
        std::vector<uint8_t> iid_bytes(16, 0);
        EXPECT(faults([&] { e.call("IDXGISwapChain", 7, {sw_g, e.at_end(iid_bytes, 1), out}); }), "the riid is read in full"); LOG();
        e.mem.w32(out, 0x1234); g_hr = E_FAIL; r = e.call("IDXGISwapChain", 7, {sw_g, dev_iid_g, out});
        HR(r, E_FAIL); LOG("SwapChain GetDevice iid=ID3D11Device"); EXPECT(e.mem.r32(out) == 0 && dev->refs == refs, "a failed GetDevice leaves a null out");
    }

    // ---- Phase 4: deferred contexts and command lists. The deferred context is a context proxy over its own host
    // context; record -> FinishCommandList -> ExecuteCommandList on the immediate one; every reference is returned.
    {
        const GUID unk_iid = __uuidof(IUnknown), child_iid = __uuidof(ID3D11DeviceChild), list_iid = __uuidof(ID3D11CommandList), other_iid = __uuidof(ID3D11Buffer);
        const uint32_t unk_g = e.put(&unk_iid, sizeof unk_iid), child_g = e.put(&child_iid, sizeof child_iid);
        const uint32_t list_iid_g = e.put(&list_iid, sizeof list_iid), other_g = e.put(&other_iid, sizeof other_iid);
        const uint32_t vsrv = srv_g, vdsv = dsv_g, vuav = uav_g, vbuf = buf_g;
        const unsigned live = e.host.com.live();
        // CreateDeferredContext (device 27): {this, flags, out}
        e.mem.w32(out, 0x1234); r = e.call("ID3D11Device", 27, {dev_g, 0, out}); HR(r, S_OK); LOG("CreateDeferredContext flags=0 out=ptr");
        Fake* dctx = &g_pool.back(); const uint32_t dctx_g = e.mem.r32(out);
        EXPECT(dctx_g && dctx_g != ctx_g && proxy_iface(out) == "ID3D11DeviceContext" && dctx->refs == 1 && e.host.com.live() == live + 1,
               "a deferred context has its own context proxy (0x%08x, host refs %d)", dctx_g, dctx->refs);
        r = e.call("ID3D11Device", 27, {dev_g, 0, 0}); HR(r, S_FALSE); LOG("CreateDeferredContext flags=0 out=null");   // validation only
        e.mem.w32(out, 0x1234); g_hr = E_INVALIDARG; r = e.call("ID3D11Device", 27, {dev_g, 5, out}); HR(r, E_INVALIDARG); LOG("CreateDeferredContext flags=5 out=ptr");
        EXPECT(e.mem.r32(out) == 0 && e.host.com.live() == live + 1, "a failed create leaves a null out and no proxy");
        EXPECT(faults([&] { e.call("ID3D11Device", 27, {dev_g, 0, 0xDEAD0000u}); }), "a bad output pointer faults"); LOG("CreateDeferredContext flags=0 out=ptr");
        EXPECT(g_pool.back().refs == 0 && e.host.com.live() == live + 1, "a bad output pointer released the host context (refs %d)", g_pool.back().refs);

        // The type tells the two contexts apart; the flags go to whichever host context the proxy wraps.
        r = e.call("ID3D11DeviceContext", 112, {ctx_g}); HR(r, D3D11_DEVICE_CONTEXT_IMMEDIATE);
        r = e.call("ID3D11DeviceContext", 112, {dctx_g}); HR(r, D3D11_DEVICE_CONTEXT_DEFERRED);
        r = e.call("ID3D11DeviceContext", 113, {ctx_g}); HR(r, 0x5);
        r = e.call("ID3D11DeviceContext", 113, {dctx_g}); HR(r, 0x5); LOG();

        // Record on the deferred context: binds, a depth clear, a UAV clear and a draw reach its host context.
        r = e.call("ID3D11DeviceContext", 25, {dctx_g, 0, 1, e.words({vsrv})}); LOG(F("VSSetShaderResources start=0 n=1 v0=%d v1=0", srv->id));
        r = e.call("ID3D11DeviceContext", 53, {dctx_g, vdsv, 1, fbits(1.0f), 0}); LOG(F("ClearDepthStencilView dsv=%d flags=1 depth=1.000 stencil=0", dsv->id));
        r = e.call("ID3D11DeviceContext", 51, {dctx_g, vuav, e.words({9, 8, 7, 6})}); LOG(F("ClearUnorderedAccessViewUint uav=%d 9,8,7,6", uav->id));
        r = e.call("ID3D11DeviceContext", 21, {dctx_g, 3, 1, 0, 0}); LOG("DrawInstanced 3 1 0 0");

        // FinishCommandList (114): {this, restore, out}
        e.mem.w32(out, 0x1234); r = e.call("ID3D11DeviceContext", 114, {dctx_g, 1, out}); HR(r, S_OK); LOG(F("FinishCommandList ctx=%d restore=1 out=ptr", dctx->id));
        Fake* list = &g_pool.back(); const uint32_t list_g = e.mem.r32(out);
        EXPECT(list_g && proxy_iface(out) == "ID3D11CommandList" && list->refs == 1 && e.host.com.live() == live + 2,
               "the command list has its own proxy (0x%08x, host refs %d)", list_g, list->refs);
        r = e.call("ID3D11CommandList", 7, {list_g}); HR(r, 0x7);   // GetContextFlags
        {   // GetDevice: the device proxy comes back with a guest reference, the host's reference is balanced
            const int refs = dev->refs; const unsigned guest = gref(dev_g);
            e.mem.w32(out, 0x1234); r = e.call("ID3D11CommandList", 3, {list_g, out}); HR(r, S_OK);
            EXPECT(e.mem.r32(out) == dev_g && dev->refs == refs && gref(dev_g) == guest + 1, "CommandList::GetDevice 0x%08x host %d->%d", e.mem.r32(out), refs, dev->refs);
            e.host.com.guest_release(e.host.com.by_guest(dev_g));
        }
        {   // QueryInterface (slot 0): IUnknown, ID3D11DeviceChild and ID3D11CommandList answer the same proxy with a guest reference
            const unsigned guest = gref(list_g);
            for (uint32_t iid_g : {unk_g, child_g, list_iid_g}) {
                e.mem.w32(out, 0x1234); r = e.call("ID3D11CommandList", 0, {list_g, iid_g, out}); HR(r, S_OK);
                EXPECT(e.mem.r32(out) == list_g, "QueryInterface answered 0x%08x, want 0x%08x", e.mem.r32(out), list_g);
            }
            EXPECT(gref(list_g) == guest + 3 && list->refs == 1, "QueryInterface refs guest %u->%u host %d", guest, gref(list_g), list->refs);
            e.mem.w32(out, 0x1234); r = e.call("ID3D11CommandList", 0, {list_g, other_g, out}); HR(r, E_NOINTERFACE);   // another interface: nothing handed out
            EXPECT(e.mem.r32(out) == 0 && gref(list_g) == guest + 3, "an unknown IID leaves a null out and takes no reference");
            r = e.call("ID3D11CommandList", 0, {list_g, 0, out}); HR(r, E_POINTER);
            r = e.call("ID3D11CommandList", 0, {list_g, list_iid_g, 0}); HR(r, E_POINTER);
            EXPECT(faults([&] { e.call("ID3D11CommandList", 0, {list_g, list_iid_g, 0xDEAD0000u}); }), "a bad output pointer faults");
            std::vector<uint8_t> iid_bytes(16, 0);
            EXPECT(faults([&] { e.call("ID3D11CommandList", 0, {list_g, e.at_end(iid_bytes, 1), out}); }), "the riid is read in full");
            EXPECT(gref(list_g) == guest + 3, "failed QueryInterface calls took no reference (%u->%u)", guest, gref(list_g));
        }

        // ExecuteCommandList (58): {this, list, restore}; the list may run more than once
        r = e.call("ID3D11DeviceContext", 58, {ctx_g, list_g, 1}); HR(r, 0); LOG(F("ExecuteCommandList list=%d restore=1", list->id));
        r = e.call("ID3D11DeviceContext", 58, {ctx_g, list_g, 0}); HR(r, 0); LOG(F("ExecuteCommandList list=%d restore=0", list->id));
        r = e.call("ID3D11DeviceContext", 58, {ctx_g, 0, 0}); HR(r, E_POINTER);
        r = e.call("ID3D11DeviceContext", 58, {ctx_g, vbuf, 0}); HR(r, E_INVALIDARG); LOG();   // a proxy that is not a command list never reaches the host

        // FinishCommandList edges: an immediate context cannot finish, a null output discards, a failure leaves a null out
        e.mem.w32(out, 0x1234); r = e.call("ID3D11DeviceContext", 114, {ctx_g, 0, out}); HR(r, 0x887A0001u); LOG(F("FinishCommandList ctx=%d restore=0 out=ptr", ctx->id));
        EXPECT(e.mem.r32(out) == 0, "a refused finish leaves a null out");
        r = e.call("ID3D11DeviceContext", 114, {dctx_g, 0, 0}); HR(r, S_OK); LOG(F("FinishCommandList ctx=%d restore=0 out=null", dctx->id));
        e.mem.w32(out, 0x1234); g_hr = E_FAIL; r = e.call("ID3D11DeviceContext", 114, {dctx_g, 0, out}); HR(r, E_FAIL); LOG(F("FinishCommandList ctx=%d restore=0 out=ptr", dctx->id));
        EXPECT(e.mem.r32(out) == 0 && e.host.com.live() == live + 2, "a failed finish leaves a null out and no proxy");
        EXPECT(faults([&] { e.call("ID3D11DeviceContext", 114, {dctx_g, 0, 0xDEAD0000u}); }), "a bad output pointer faults"); LOG();   // before the host consumes the recorded commands

        // Per-context Map state: immediate and deferred contexts can Map(WRITE_DISCARD) the same dynamic buffer
        // simultaneously without colliding, get distinct scratch windows, and keep independent NO_OVERWRITE shadows.
        {
            Fake* mbuf = make(vt_buf); mbuf->dim = D3D11_RESOURCE_DIMENSION_BUFFER;
            mbuf->buf.ByteWidth = 32; mbuf->buf.Usage = D3D11_USAGE_DYNAMIC; mbuf->buf.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
            mbuf->mem.assign(32, 0xCC); mbuf->row_pitch = 32;
            const uint32_t mbuf_g = e.proxy("ID3D11Buffer", mbuf), map1 = e.alloc(12), map2 = e.alloc(12);
            r = e.call("ID3D11DeviceContext", 14, {ctx_g, mbuf_g, 0, D3D11_MAP_WRITE_DISCARD, 0, map1}); HR(r, S_OK);
            r = e.call("ID3D11DeviceContext", 14, {dctx_g, mbuf_g, 0, D3D11_MAP_WRITE_DISCARD, 0, map2}); HR(r, S_OK);
            LOG(F("Map res=%d sub=0 mode=4 flags=0", mbuf->id), F("Map res=%d sub=0 mode=4 flags=0", mbuf->id));
            const uint32_t p1 = e.mem.r32(map1), p2 = e.mem.r32(map2);
            EXPECT(p1 && p2 && p1 != p2, "immediate and deferred maps get distinct scratch (0x%08x vs 0x%08x)", p1, p2);
            // Each context writes distinct bytes; immediate writes 0x11 at offset 0, deferred writes 0x22 at offset 4.
            e.mem.w8(p1, 0x11); e.mem.w8(p2 + 4, 0x22);
            r = e.call("ID3D11DeviceContext", 15, {ctx_g, mbuf_g, 0}); HR(r, 0);
            r = e.call("ID3D11DeviceContext", 15, {dctx_g, mbuf_g, 0}); HR(r, 0);
            LOG(F("Unmap res=%d sub=0", mbuf->id), F("Unmap res=%d sub=0", mbuf->id));
            // Immediate NO_OVERWRITE seeds from immediate's shadow (byte 0 == 0x11, byte 4 == 0x00), not deferred's (0x22).
            r = e.call("ID3D11DeviceContext", 14, {ctx_g, mbuf_g, 0, D3D11_MAP_WRITE_NO_OVERWRITE, 0, map1}); HR(r, S_OK);
            LOG(F("Map res=%d sub=0 mode=5 flags=0", mbuf->id));
            EXPECT(e.mem.r8(e.mem.r32(map1)) == 0x11 && e.mem.r8(e.mem.r32(map1) + 4) == 0x00,
                   "immediate NO_OVERWRITE shadow is isolated from deferred writes (got 0x%02x 0x%02x)",
                   e.mem.r8(e.mem.r32(map1)), e.mem.r8(e.mem.r32(map1) + 4));
            r = e.call("ID3D11DeviceContext", 15, {ctx_g, mbuf_g, 0}); HR(r, 0); LOG(F("Unmap res=%d sub=0", mbuf->id));
            // FinishCommandList invalidates the deferred context's shadow, leaving the immediate context's shadow valid.
            e.mem.w32(out, 0x1234); r = e.call("ID3D11DeviceContext", 114, {dctx_g, 0, out}); HR(r, S_OK);
            LOG(F("FinishCommandList ctx=%d restore=0 out=ptr", dctx->id));
            const uint32_t mlist_g = e.mem.r32(out);
            g_gaps.clear();
            r = e.call("ID3D11DeviceContext", 14, {dctx_g, mbuf_g, 0, D3D11_MAP_WRITE_NO_OVERWRITE, 0, map2}); HR(r, gap); LOG();
            r = e.call("ID3D11DeviceContext", 14, {ctx_g, mbuf_g, 0, D3D11_MAP_WRITE_NO_OVERWRITE, 0, map1}); HR(r, S_OK);
            LOG(F("Map res=%d sub=0 mode=5 flags=0", mbuf->id));
            r = e.call("ID3D11DeviceContext", 15, {ctx_g, mbuf_g, 0}); HR(r, 0); LOG(F("Unmap res=%d sub=0", mbuf->id));
            // ExecuteCommandList invalidates all shadows (including immediate).
            r = e.call("ID3D11DeviceContext", 58, {ctx_g, mlist_g, 0}); HR(r, 0);
            LOG(F("ExecuteCommandList list=%d restore=0", g_pool.back().id));
            g_gaps.clear();
            r = e.call("ID3D11DeviceContext", 14, {ctx_g, mbuf_g, 0, D3D11_MAP_WRITE_NO_OVERWRITE, 0, map1}); HR(r, gap); LOG();
            e.host.com.guest_release(e.host.com.by_guest(mlist_g));
            e.host.com.guest_release(e.host.com.by_guest(mbuf_g));
        }

        // Every reference comes back: the list's four guest references (create and three QueryInterface) drop its host one.
        for (unsigned i = 0; i < 3; ++i) e.host.com.guest_release(e.host.com.by_guest(list_g));
        EXPECT(list->refs == 1 && e.host.com.live() == live + 2, "the list lives while a guest reference is left (host refs %d)", list->refs);
        e.host.com.guest_release(e.host.com.by_guest(list_g));
        EXPECT(list->refs == 0 && e.host.com.live() == live + 1, "releasing the last guest reference drops the host command list (refs %d)", list->refs);
        e.host.com.guest_release(e.host.com.by_guest(dctx_g));
        EXPECT(dctx->refs == 0 && e.host.com.live() == live, "releasing the deferred context drops its host context (refs %d)", dctx->refs);
    }

    // ---- Phase 4: ClearUnorderedAccessViewUint (51) / Float (52): {this, uav, values*}, four 32-bit values read from the guest
    {
        const uint32_t vuav = uav_g;
        r = e.call("ID3D11DeviceContext", 51, {ctx_g, vuav, e.words({1, 2, kKeep, 4})}); HR(r, 0); LOG(F("ClearUnorderedAccessViewUint uav=%d 1,2,4294967295,4", uav->id));
        r = e.call("ID3D11DeviceContext", 52, {ctx_g, vuav, e.words({fbits(0.5f), fbits(-1.0f), fbits(2.25f), fbits(0.0f)})}); HR(r, 0);
        LOG(F("ClearUnorderedAccessViewFloat uav=%d 0.500,-1.000,2.250,0.000", uav->id));
        for (unsigned slot : {51u, 52u}) {
            r = e.call("ID3D11DeviceContext", slot, {ctx_g, 0, e.words({1, 2, 3, 4})}); HR(r, E_POINTER);   // no view
            r = e.call("ID3D11DeviceContext", slot, {ctx_g, vuav, 0}); HR(r, E_POINTER);                  // no values
            r = e.call("ID3D11DeviceContext", slot, {ctx_g, srv_g, e.words({1, 2, 3, 4})}); HR(r, E_INVALIDARG); LOG();   // wrong proxy interface
            std::vector<uint8_t> tail(16, 0);
            EXPECT(faults([&] { e.call("ID3D11DeviceContext", slot, {ctx_g, vuav, e.at_end(tail, 1)}); }), "slot %u reads all four values", slot); LOG();
        }
    }

    // ---- Phase 4: GS (81, 82, 87, 88) and CS (105-109) readers
    {
        // {this, start, count, out*}: the array is zeroed, then one reference per bound object comes back
        auto bound_getter = [&](const char* name, unsigned slot, Fake** bound, Fake* known, uint32_t known_g, const char* iface, void** vt, uint32_t limit) {
            Fake* fresh = make(vt); if (!std::strcmp(iface, "ID3D11Buffer")) fresh->dim = D3D11_RESOURCE_DIMENSION_BUFFER;
            bound[0] = known; bound[1] = nullptr; bound[2] = fresh; bound[3] = nullptr;
            const int refs = known->refs; const unsigned guest = gref(known_g);
            const uint32_t arr = e.words({kKeep, kKeep, kKeep, kKeep});
            r = e.call("ID3D11DeviceContext", slot, {ctx_g, 0, 3, arr}); HR(r, 0); LOG(F("%s start=0 n=3", name));
            EXPECT(e.mem.r32(arr) == known_g && e.mem.r32(arr + 4) == 0 && e.mem.r32(arr + 8) != 0 && e.mem.r32(arr + 12) == kKeep,
                   "%s: 0x%08x 0x%08x 0x%08x 0x%08x (the fourth is not asked for)", name, e.mem.r32(arr), e.mem.r32(arr + 4), e.mem.r32(arr + 8), e.mem.r32(arr + 12));
            EXPECT(proxy_iface(arr + 8) == iface && known->refs == refs && gref(known_g) == guest + 1 && fresh->refs == 2,
                   "%s: proxy %s, host refs %d->%d guest %u->%u, new object refs %d", name, proxy_iface(arr + 8).c_str(), refs, known->refs, guest, gref(known_g), fresh->refs);
            e.host.com.guest_release(e.host.com.by_guest(e.mem.r32(arr + 8)));
            EXPECT(fresh->refs == 1, "%s: a new object's proxy owns one host reference (refs %d)", name, fresh->refs);
            e.mem.w32(arr, kKeep); e.mem.w32(arr + 4, kKeep);   // a start offset reads the slots from there
            r = e.call("ID3D11DeviceContext", slot, {ctx_g, 1, 2, arr}); HR(r, 0); LOG(F("%s start=1 n=2", name));
            EXPECT(e.mem.r32(arr) == 0 && e.mem.r32(arr + 4) != 0, "%s: start 1 reads slot 1 (null) and slot 2", name);
            e.host.com.guest_release(e.host.com.by_guest(e.mem.r32(arr + 4)));
            EXPECT(fresh->refs == 1, "%s: released with its proxy (refs %d)", name, fresh->refs);
            e.host.com.guest_release(e.host.com.by_guest(known_g));
            bound[0] = bound[2] = nullptr;
            // The slot limit: the whole range is fine, one past it never reaches the host, and neither does a huge count or start.
            const uint32_t big = e.alloc(4 * limit);
            r = e.call("ID3D11DeviceContext", slot, {ctx_g, 0, limit, big}); HR(r, 0); LOG(F("%s start=0 n=%u", name, limit));
            r = e.call("ID3D11DeviceContext", slot, {ctx_g, limit - 1, 1, big}); HR(r, 0); LOG(F("%s start=%u n=1", name, limit - 1));
            r = e.call("ID3D11DeviceContext", slot, {ctx_g, 0, limit + 1, big}); HR(r, E_INVALIDARG);
            r = e.call("ID3D11DeviceContext", slot, {ctx_g, limit, 1, big}); HR(r, E_INVALIDARG);
            r = e.call("ID3D11DeviceContext", slot, {ctx_g, 1, limit, big}); HR(r, E_INVALIDARG);
            r = e.call("ID3D11DeviceContext", slot, {ctx_g, 0, kKeep, big}); HR(r, E_INVALIDARG);
            r = e.call("ID3D11DeviceContext", slot, {ctx_g, kKeep, 2, big}); HR(r, E_INVALIDARG);
            r = e.call("ID3D11DeviceContext", slot, {ctx_g, 0, 0, 0}); HR(r, 0);               // nothing asked for
            r = e.call("ID3D11DeviceContext", slot, {ctx_g, 0, 2, 0}); HR(r, E_POINTER); LOG();   // a count with no array
            bound[0] = known; std::vector<uint8_t> tail(12, 0);   // the third slot is on the unmapped page: the call faults before the host hands out a reference
            EXPECT(faults([&] { e.call("ID3D11DeviceContext", slot, {ctx_g, 0, 3, e.at_end(tail, 4)}); }), "%s: an array that ends early faults", name); LOG();
            EXPECT(known->refs == refs && gref(known_g) == guest, "%s: a bad array leaked (host %d->%d guest %u->%u)", name, refs, known->refs, guest, gref(known_g));
            bound[0] = nullptr;
        };
        bound_getter("GSGetConstantBuffers", 81, g_bound.cb[0], buf, buf_g, "ID3D11Buffer", vt_buf, 14);
        bound_getter("GSGetShaderResources", 87, g_bound.srv[0], srv, srv_g, "ID3D11ShaderResourceView", vt_view, 128);
        bound_getter("GSGetSamplers", 88, g_bound.smp[0], smp, smp_g, "ID3D11SamplerState", vt_state, 16);
        bound_getter("CSGetShaderResources", 105, g_bound.srv[1], srv, srv_g, "ID3D11ShaderResourceView", vt_view, 128);
        bound_getter("CSGetUnorderedAccessViews", 106, g_bound.uav, uav, uav_g, "ID3D11UnorderedAccessView", vt_view, 64);
        bound_getter("CSGetSamplers", 108, g_bound.smp[1], smp, smp_g, "ID3D11SamplerState", vt_state, 16);
        bound_getter("CSGetConstantBuffers", 109, g_bound.cb[1], buf, buf_g, "ID3D11Buffer", vt_buf, 14);

        // {this, shader*, class instances*, num*}: the host is only asked how many class instances there are
        auto shader_getter = [&](const char* name, unsigned slot, Fake** bound, Fake* known, uint32_t known_g) {
            *bound = known; g_bound.classes = 0;
            const int refs = known->refs; const unsigned guest = gref(known_g);
            const uint32_t so = e.words({kKeep}), no = e.words({4}), arr = e.words({kKeep, kKeep, kKeep});
            r = e.call("ID3D11DeviceContext", slot, {ctx_g, so, 0, no}); HR(r, 0); LOG(F("%s shader=ptr ci=null n=ptr", name));
            EXPECT(e.mem.r32(so) == known_g && e.mem.r32(no) == 0 && known->refs == refs && gref(known_g) == guest + 1,
                   "%s: shader 0x%08x count %u host refs %d->%d guest %u->%u", name, e.mem.r32(so), e.mem.r32(no), refs, known->refs, guest, gref(known_g));
            e.mem.w32(no, 4); r = e.call("ID3D11DeviceContext", slot, {ctx_g, so, arr, no}); HR(r, 0); LOG(F("%s shader=ptr ci=null n=ptr", name));
            EXPECT(e.mem.r32(no) == 0 && e.mem.r32(arr) == kKeep, "%s: no class instances leaves the array alone", name);
            r = e.call("ID3D11DeviceContext", slot, {ctx_g, so, 0, 0}); HR(r, 0); LOG(F("%s shader=ptr ci=null n=null", name));
            r = e.call("ID3D11DeviceContext", slot, {ctx_g, 0, 0, no}); HR(r, 0); LOG(F("%s shader=null ci=null n=ptr", name));
            r = e.call("ID3D11DeviceContext", slot, {ctx_g, 0, 0, 0}); HR(r, 0); LOG(F("%s shader=null ci=null n=null", name));
            // class instances are bound: their count is reported, the entries the guest has room for are zeroed, and the gap is named
            g_bound.classes = 2; g_gaps.clear(); e.mem.w32(no, 4);
            r = e.call("ID3D11DeviceContext", slot, {ctx_g, so, arr, no}); HR(r, gap); LOG(F("%s shader=ptr ci=null n=ptr", name));
            EXPECT(e.mem.r32(no) == 2 && e.mem.r32(arr) == 0 && e.mem.r32(arr + 4) == 0 && e.mem.r32(arr + 8) == kKeep && e.mem.r32(so) == known_g,
                   "%s: count %u entries 0x%08x 0x%08x 0x%08x", name, e.mem.r32(no), e.mem.r32(arr), e.mem.r32(arr + 4), e.mem.r32(arr + 8));
            EXPECT(g_gaps.size() == 1 && g_gaps[0] == F("x86 D3D11 gap: ID3D11DeviceContext::%s class instances", name), "%s gap line %s", name, g_gaps.empty() ? "(none)" : g_gaps[0].c_str());
            for (uint32_t i = 0; i < 3; ++i) e.mem.w32(arr + 4 * i, kKeep);
            e.mem.w32(no, 1); r = e.call("ID3D11DeviceContext", slot, {ctx_g, so, arr, no}); HR(r, gap); LOG(F("%s shader=ptr ci=null n=ptr", name));
            EXPECT(e.mem.r32(no) == 2 && e.mem.r32(arr) == 0 && e.mem.r32(arr + 4) == kKeep, "%s: only the capacity of one is written", name);
            // a class-instance array that faults onto an unmapped page must not leak the host shader reference
            {
                std::vector<uint8_t> tail(8, 0);
                e.mem.w32(no, 2);
                EXPECT(faults([&] { e.call("ID3D11DeviceContext", slot, {ctx_g, so, e.at_end(tail, 4), no}); }), "%s: a bad class-instance array faults", name);
                LOG(F("%s shader=ptr ci=null n=ptr", name));
                EXPECT(known->refs == refs, "%s: bad class-instance array leaked host reference (%d->%d)", name, refs, known->refs);
            }
            g_bound.classes = 0;
            r = e.call("ID3D11DeviceContext", slot, {ctx_g, so, arr, 0}); HR(r, E_POINTER); LOG();   // an array needs its capacity
            *bound = nullptr; e.mem.w32(so, 0x1234); r = e.call("ID3D11DeviceContext", slot, {ctx_g, so, 0, 0}); HR(r, 0); LOG(F("%s shader=ptr ci=null n=null", name));
            EXPECT(e.mem.r32(so) == 0, "%s: no shader reads back null", name);
            *bound = known;
            EXPECT(faults([&] { e.call("ID3D11DeviceContext", slot, {ctx_g, 0xDEAD0000u, 0, 0}); }), "%s: a bad shader pointer faults", name); LOG();
            while (gref(known_g) > guest) e.host.com.guest_release(e.host.com.by_guest(known_g));
            EXPECT(known->refs == refs, "%s leaked host references (%d->%d)", name, refs, known->refs);
            *bound = nullptr;
        };
        shader_getter("GSGetShader", 82, &g_bound.shader[0], gs, gs_g);
        shader_getter("CSGetShader", 107, &g_bound.shader[1], cs, cs_g);

        // A count read from the guest never sizes a host allocation: the existing readers refuse a huge one up front too.
        const uint32_t va = e.alloc(24 * 16), cnt = e.words({kKeep}), arr = e.words({kKeep});
        r = e.call("ID3D11DeviceContext", 95, {ctx_g, cnt, va}); HR(r, E_INVALIDARG);
        r = e.call("ID3D11DeviceContext", 96, {ctx_g, cnt, va}); HR(r, E_INVALIDARG);
        r = e.call("ID3D11DeviceContext", 89, {ctx_g, kKeep, arr, 0}); HR(r, E_INVALIDARG); LOG();
    }
}

// ---- Phase 5 routes: PrivateData, ExceptionMode, VS/PS/IA/OM getters, stream-out, MinLOD, CopyStructureCount, tessellation
static void test_phase5() {
    Env e;
    Fake* dev = make(vt_dev); g_dev_fake = dev; Fake* ctx = make(vt_ctx); Fake* swap = make(vt_swap);
    const uint32_t dev_g = e.proxy("ID3D11Device", dev), ctx_g = e.proxy("ID3D11DeviceContext", ctx), sw_g = e.proxy("IDXGISwapChain", swap);
    auto gref = [&](uint32_t g) { return e.host.com.by_guest(g).guest_refs; };
    auto proxy_iface = [&](uint32_t slot_addr) { return std::string(e.iface_of(slot_addr)); };
    auto make_res = [&](const char* iface, void** vt, D3D11_RESOURCE_DIMENSION dim) { Fake* f = make(vt); f->dim = dim; return std::make_pair(f, e.proxy(iface, f)); };
    auto fake_of = [&](const char* iface, void** vt) { Fake* f = make(vt); return std::make_pair(f, e.proxy(iface, f)); };
    auto [buf, buf_g] = make_res("ID3D11Buffer", vt_buf, D3D11_RESOURCE_DIMENSION_BUFFER);
    buf->buf.ByteWidth = 64; buf->buf.Usage = D3D11_USAGE_DYNAMIC; buf->mem.assign(64, 0); buf->row_pitch = 64;
    auto [buf2, buf2_g] = make_res("ID3D11Buffer", vt_buf, D3D11_RESOURCE_DIMENSION_BUFFER);
    auto [rtv, rtv_g] = fake_of("ID3D11RenderTargetView", vt_view);
    auto [rtv2, rtv2_g] = fake_of("ID3D11RenderTargetView", vt_view);
    auto [dsv, dsv_g] = fake_of("ID3D11DepthStencilView", vt_view);
    auto [srv, srv_g] = fake_of("ID3D11ShaderResourceView", vt_view);
    auto [srv2, srv2_g] = fake_of("ID3D11ShaderResourceView", vt_view);
    auto [uav, uav_g] = fake_of("ID3D11UnorderedAccessView", vt_view);
    auto [smp, smp_g] = fake_of("ID3D11SamplerState", vt_state);
    auto [vs, vs_g] = fake_of("ID3D11VertexShader", vt_child);
    auto [ps, ps_g] = fake_of("ID3D11PixelShader", vt_child);
    auto [hs, hs_g] = fake_of("ID3D11HullShader", vt_child);
    auto [ds, ds_g] = fake_of("ID3D11DomainShader", vt_child);
    auto [cl, cl_g] = fake_of("ID3D11CommandList", vt_clist);
    uint32_t r = 0, out = e.alloc(4);
    const uint32_t gap = x86::D3D11_GAP_HRESULT;
    const uint32_t kKeep = 0xFFFFFFFFu;
    const uint32_t kNotFound = 0x887A0002u, kMoreData = 0x887A0003u;

    // ---- PrivateData: Device (34/35), SwapChain (5/3), DeviceChild (4/5)
    {
        const GUID g1 = {0x12345678u, 0x1111u, 0x2222u, {1, 2, 3, 4, 5, 6, 7, 8}};
        const GUID g2 = {0x87654321u, 0x3333u, 0x4444u, {8, 7, 6, 5, 4, 3, 2, 1}};
        const uint32_t g1_ptr = e.put(&g1, sizeof g1), g2_ptr = e.put(&g2, sizeof g2);
        const uint8_t payload[5] = {0x11, 0x22, 0x33, 0x44, 0x55};
        const uint32_t pay_ptr = e.put(payload, sizeof payload);
        const uint32_t sz = e.alloc(4), dst = e.alloc(16);

        struct Target { const char* iface; uint32_t guest; Fake* fake; unsigned get_slot, set_slot; };
        const Target targets[] = {
            {"ID3D11Device", dev_g, dev, 34, 35},
            {"IDXGISwapChain", sw_g, swap, 5, 3},
            {"ID3D11DeviceContext", ctx_g, ctx, 4, 5},
            {"ID3D11Buffer", buf_g, buf, 4, 5},
            {"ID3D11HullShader", hs_g, hs, 4, 5},
            {"ID3D11DomainShader", ds_g, ds, 4, 5},
            {"ID3D11CommandList", cl_g, cl, 4, 5},
        };
        for (const auto& t : targets) {
            e.mem.w32(sz, 16);
            r = e.call(t.iface, t.get_slot, {t.guest, g1_ptr, sz, dst}); HR(r, kNotFound);
            LOG(F("GetPrivateData id=%d data=ptr in=16", t.fake->id));
            EXPECT(e.mem.r32(sz) == 0, "%s: missing guid zeroes size (%u)", t.iface, e.mem.r32(sz));

            r = e.call(t.iface, t.set_slot, {t.guest, g1_ptr, 5, pay_ptr}); HR(r, S_OK);
            LOG(F("SetPrivateData id=%d size=5 data=ptr", t.fake->id));

            // Null pData size query (garbage initial size is ignored)
            e.mem.w32(sz, 0x12345678u);
            r = e.call(t.iface, t.get_slot, {t.guest, g1_ptr, sz, 0}); HR(r, S_OK);
            LOG(F("GetPrivateData id=%d data=null in=305419896", t.fake->id));
            EXPECT(e.mem.r32(sz) == 5, "%s: size query gave %u", t.iface, e.mem.r32(sz));

            // Non-null pData with size == 0 passes a non-null buffer -> MORE_DATA (not treated as size query)
            e.mem.w32(sz, 0);
            r = e.call(t.iface, t.get_slot, {t.guest, g1_ptr, sz, dst}); HR(r, kMoreData);
            LOG(F("GetPrivateData id=%d data=ptr in=0", t.fake->id));
            EXPECT(e.mem.r32(sz) == 5, "%s: 0-size non-null query gave required %u", t.iface, e.mem.r32(sz));

            // Too small buffer -> MORE_DATA, buffer untouched
            std::vector<uint8_t> guard(8, 0xCC); e.mem.write_bytes(dst, guard.data(), 8);
            e.mem.w32(sz, 3);
            r = e.call(t.iface, t.get_slot, {t.guest, g1_ptr, sz, dst}); HR(r, kMoreData);
            LOG(F("GetPrivateData id=%d data=ptr in=3", t.fake->id));
            EXPECT(e.mem.r32(sz) == 5 && e.mem.r8(dst) == 0xCC, "%s: small buffer untouched", t.iface);

            // Exact/larger buffer -> S_OK, only actual 5 bytes written
            e.mem.w32(sz, 8);
            r = e.call(t.iface, t.get_slot, {t.guest, g1_ptr, sz, dst}); HR(r, S_OK);
            LOG(F("GetPrivateData id=%d data=ptr in=8", t.fake->id));
            auto got = e.mem.read_bytes(dst, 8);
            EXPECT(e.mem.r32(sz) == 5 && std::memcmp(got.data(), payload, 5) == 0 && got[5] == 0xCC, "%s: payload copied", t.iface);

            // Clear with DataSize == 0 and pData == nullptr
            r = e.call(t.iface, t.set_slot, {t.guest, g1_ptr, 0, 0}); HR(r, S_OK);
            LOG(F("SetPrivateData id=%d size=0 data=null", t.fake->id));
            e.mem.w32(sz, 8);
            r = e.call(t.iface, t.get_slot, {t.guest, g1_ptr, sz, dst}); HR(r, kNotFound);
            LOG(F("GetPrivateData id=%d data=ptr in=8", t.fake->id));

            // Clear/set with DataSize == 0 and non-null pData
            r = e.call(t.iface, t.set_slot, {t.guest, g2_ptr, 0, pay_ptr}); HR(r, S_OK);
            LOG(F("SetPrivateData id=%d size=0 data=ptr", t.fake->id));
            e.mem.w32(sz, 8);
            r = e.call(t.iface, t.get_slot, {t.guest, g2_ptr, sz, dst}); HR(r, S_OK);
            LOG(F("GetPrivateData id=%d data=ptr in=8", t.fake->id));
            EXPECT(e.mem.r32(sz) == 0, "%s: 0-byte entry size %u", t.iface, e.mem.r32(sz));
            r = e.call(t.iface, t.set_slot, {t.guest, g2_ptr, 0, 0}); HR(r, S_OK);
            LOG(F("SetPrivateData id=%d size=0 data=null", t.fake->id));
        }

        // Validation and bounds checks on PrivateData
        r = e.call("ID3D11Device", 34, {dev_g, 0, sz, dst}); HR(r, E_POINTER);
        r = e.call("ID3D11Device", 34, {dev_g, g1_ptr, 0, dst}); HR(r, E_POINTER);
        e.mem.w32(sz, x86::D3D9_GUEST_SIZE + 1);
        r = e.call("ID3D11Device", 34, {dev_g, g1_ptr, sz, dst}); HR(r, E_INVALIDARG);
        r = e.call("ID3D11Device", 35, {dev_g, 0, 4, pay_ptr}); HR(r, E_POINTER);
        r = e.call("ID3D11Device", 35, {dev_g, g1_ptr, 4, 0}); HR(r, E_INVALIDARG);
        r = e.call("ID3D11Device", 35, {dev_g, g1_ptr, x86::D3D9_GUEST_SIZE + 1, pay_ptr}); HR(r, E_INVALIDARG);
        LOG();
        std::vector<uint8_t> tail(16, 0);
        EXPECT(faults([&] { e.call("ID3D11Device", 35, {dev_g, e.at_end(tail, 1), 4, pay_ptr}); }), "SetPrivateData reads GUID in full");
        EXPECT(faults([&] { e.call("ID3D11Device", 35, {dev_g, g1_ptr, 16, e.at_end(tail, 1)}); }), "SetPrivateData reads pData in full");
        r = e.call("ID3D11Device", 35, {dev_g, g1_ptr, 5, pay_ptr}); HR(r, S_OK);
        e.mem.w32(sz, 16);
        EXPECT(faults([&] { e.call("ID3D11Device", 34, {dev_g, g1_ptr, sz, e.at_end(tail, 12)}); }), "GetPrivateData faults on truncated pData");
        r = e.call("ID3D11Device", 35, {dev_g, g1_ptr, 0, 0}); HR(r, S_OK);
        g_log.clear();
    }

    // ---- SetExceptionMode (41) / GetExceptionMode (42)
    {
        r = e.call("ID3D11Device", 42, {dev_g}); HR(r, 0); LOG("GetExceptionMode");
        r = e.call("ID3D11Device", 41, {dev_g, 0x13}); HR(r, S_OK); LOG("SetExceptionMode mode=0x13");
        r = e.call("ID3D11Device", 42, {dev_g}); HR(r, 0x13); LOG("GetExceptionMode");
        g_hr = E_INVALIDARG;
        r = e.call("ID3D11Device", 41, {dev_g, 0}); HR(r, E_INVALIDARG); LOG("SetExceptionMode mode=0x0");
    }

    // ---- CreateHullShader (16), CreateDomainShader (17), CreateGeometryShaderWithStreamOutput (14)
    for (const auto& sh : {std::make_tuple(16u, "CreateHullShader", "ID3D11HullShader"), std::make_tuple(17u, "CreateDomainShader", "ID3D11DomainShader")}) {
        const unsigned slot = std::get<0>(sh); const std::string name = std::get<1>(sh), iface = std::get<2>(sh);
        const uint32_t code = e.put(std::vector<uint8_t>(12, 0x5A).data(), 12);
        const std::string want = F("%s len=12 first=90 link=null", name.c_str());
        e.mem.w32(out, 0); r = e.call("ID3D11Device", slot, {dev_g, code, 12, 0, out}); HR(r, S_OK); LOG(want);
        EXPECT(proxy_iface(out) == iface, "%s proxy is %s", name.c_str(), proxy_iface(out).c_str());
        r = e.call("ID3D11Device", slot, {dev_g, code, 12, 0, 0}); HR(r, S_FALSE); LOG(want);
        g_gaps.clear(); r = e.call("ID3D11Device", slot, {dev_g, code, 12, 0x1234, out}); HR(r, gap); LOG();
        EXPECT(g_gaps.size() == 1 && g_gaps[0] == "x86 D3D11 gap: ID3D11Device::" + name + " class linkage", "%s gap", name.c_str());
        r = e.call("ID3D11Device", slot, {dev_g, 0, 12, 0, out}); HR(r, E_POINTER);
        r = e.call("ID3D11Device", slot, {dev_g, code, 0, 0, out}); HR(r, E_POINTER);
        r = e.call("ID3D11Device", slot, {dev_g, code, x86::D3D9_GUEST_SIZE + 1, 0, out}); HR(r, E_INVALIDARG); LOG();
        std::vector<uint8_t> tail(12, 0x5A);
        EXPECT(faults([&] { e.call("ID3D11Device", slot, {dev_g, e.at_end(tail, 1), 12, 0, out}); }), "%s reads bytecode in full", name.c_str()); LOG();
        e.mem.w32(out, 0x1234); g_hr = E_OUTOFMEMORY; r = e.call("ID3D11Device", slot, {dev_g, code, 12, 0, out});
        HR(r, E_OUTOFMEMORY); LOG(want); EXPECT(e.mem.r32(out) == 0, "failed %s leaves null out", name.c_str());
        const unsigned live = e.host.com.live();
        EXPECT(faults([&] { e.call("ID3D11Device", slot, {dev_g, code, 12, 0, 0xDEAD0000u}); }), "bad out faults");
        LOG(want); EXPECT(g_pool.back().refs == 0 && e.host.com.live() == live, "%s bad out leaked", name.c_str());
    }
    {   // CreateGeometryShaderWithStreamOutput (device slot 14): 10 args
        const uint32_t code = e.put(std::vector<uint8_t>(8, 0x33).data(), 8);
        const uint32_t pos = e.put("POSITION", 9);
        // Two 16-byte PE32 D3D11_SO_DECLARATION_ENTRY: {Stream, SemanticName, SemanticIndex, bytes(Start, Count, Slot, pad)}
        const uint32_t entries = e.words({
            0, pos, 0, 0x00000400u,
            0, 0,   0, 0x00010200u,
        });
        const uint32_t strides = e.words({16, 8});
        const std::string want = "CreateGSWithSO len=8 first=51 entries=2 [0:POSITION#0:0+4->0] [0:null#0:0+2->1] strides=2(16,8) rs=0 link=null";
        e.mem.w32(out, 0); r = e.call("ID3D11Device", 14, {dev_g, code, 8, entries, 2, strides, 2, 0, 0, out}); HR(r, S_OK); LOG(want);
        EXPECT(proxy_iface(out) == "ID3D11GeometryShader", "CreateGSWithSO proxy is %s", proxy_iface(out).c_str());
        r = e.call("ID3D11Device", 14, {dev_g, code, 8, entries, 2, strides, 2, 0, 0, 0}); HR(r, S_FALSE); LOG(want);
        r = e.call("ID3D11Device", 14, {dev_g, code, 8, 0, 0, 0, 0, 0, 0, out}); HR(r, S_OK);
        LOG("CreateGSWithSO len=8 first=51 entries=0 strides=0() rs=0 link=null");
        g_gaps.clear(); r = e.call("ID3D11Device", 14, {dev_g, code, 8, entries, 2, strides, 2, 0, 0x1234, out}); HR(r, gap); LOG();
        EXPECT(g_gaps.size() == 1 && g_gaps[0] == "x86 D3D11 gap: ID3D11Device::CreateGeometryShaderWithStreamOutput class linkage", "SO linkage gap");
        r = e.call("ID3D11Device", 14, {dev_g, 0, 8, entries, 2, strides, 2, 0, 0, out}); HR(r, E_POINTER);
        r = e.call("ID3D11Device", 14, {dev_g, code, 0, entries, 2, strides, 2, 0, 0, out}); HR(r, E_POINTER);
        r = e.call("ID3D11Device", 14, {dev_g, code, x86::D3D9_GUEST_SIZE + 1, 0, 0, 0, 0, 0, 0, out}); HR(r, E_INVALIDARG);
        r = e.call("ID3D11Device", 14, {dev_g, code, 8, entries, 129, strides, 2, 0, 0, out}); HR(r, E_INVALIDARG);
        r = e.call("ID3D11Device", 14, {dev_g, code, 8, 0, 1, strides, 2, 0, 0, out}); HR(r, E_INVALIDARG);
        r = e.call("ID3D11Device", 14, {dev_g, code, 8, entries, 2, strides, 5, 0, 0, out}); HR(r, E_INVALIDARG);
        r = e.call("ID3D11Device", 14, {dev_g, code, 8, entries, 2, 0, 1, 0, 0, out}); HR(r, E_INVALIDARG); LOG();
        std::vector<uint8_t> tail(8, 0x33);
        EXPECT(faults([&] { e.call("ID3D11Device", 14, {dev_g, e.at_end(tail, 1), 8, 0, 0, 0, 0, 0, 0, out}); }), "CreateGSWithSO reads bytecode in full");
        e.mem.w32(out, 0x1234); g_hr = E_OUTOFMEMORY; r = e.call("ID3D11Device", 14, {dev_g, code, 8, entries, 2, strides, 2, 0, 0, out});
        HR(r, E_OUTOFMEMORY); LOG(want); EXPECT(e.mem.r32(out) == 0, "failed CreateGSWithSO leaves null out");
        const unsigned live = e.host.com.live();
        EXPECT(faults([&] { e.call("ID3D11Device", 14, {dev_g, code, 8, entries, 2, strides, 2, 0, 0, 0xDEAD0000u}); }), "bad out faults");
        LOG(want); EXPECT(g_pool.back().refs == 0 && e.host.com.live() == live, "CreateGSWithSO bad out leaked");
    }

    // ---- HS (59..62) and DS (63..66) stage binds
    {
        struct Stage { const char* name; unsigned srv, shader, smp, cb; uint32_t shader_g; int shader_id; };
        const Stage stages[] = {{"HS", 59, 60, 61, 62, hs_g, hs->id}, {"DS", 63, 64, 65, 66, ds_g, ds->id}};
        for (const auto& st : stages) {
            r = e.call("ID3D11DeviceContext", st.cb, {ctx_g, 2, 2, e.words({buf_g, 0})}); HR(r, 0); LOG(F("%sSetConstantBuffers start=2 n=2 v0=%d v1=0", st.name, buf->id));
            r = e.call("ID3D11DeviceContext", st.cb, {ctx_g, 0, 15, e.words(std::vector<uint32_t>(15, buf2_g))}); HR(r, E_INVALIDARG);
            r = e.call("ID3D11DeviceContext", st.srv, {ctx_g, 1, 2, e.words({srv_g, srv2_g})}); HR(r, 0); LOG(F("%sSetShaderResources start=1 n=2 v0=%d v1=%d", st.name, srv->id, srv2->id));
            r = e.call("ID3D11DeviceContext", st.srv, {ctx_g, 0, 129, e.words({srv_g})}); HR(r, E_INVALIDARG);
            r = e.call("ID3D11DeviceContext", st.smp, {ctx_g, 2, 2, e.words({smp_g, 0})}); HR(r, 0); LOG(F("%sSetSamplers start=2 n=2 v0=%d v1=0", st.name, smp->id));
            r = e.call("ID3D11DeviceContext", st.smp, {ctx_g, 0, 17, e.words({smp_g})}); HR(r, E_INVALIDARG);
            r = e.call("ID3D11DeviceContext", st.shader, {ctx_g, st.shader_g, 0, 0}); HR(r, 0); LOG(F("%sSetShader shader=%d ci=null n=0", st.name, st.shader_id));
            r = e.call("ID3D11DeviceContext", st.shader, {ctx_g, 0, 0, 0}); HR(r, 0); LOG(F("%sSetShader shader=0 ci=null n=0", st.name));
            g_gaps.clear(); r = e.call("ID3D11DeviceContext", st.shader, {ctx_g, st.shader_g, 0x1234, 1}); HR(r, gap); LOG();
            EXPECT(g_gaps.size() == 1 && g_gaps[0] == F("x86 D3D11 gap: ID3D11DeviceContext::%sSetShader class instances", st.name), "%sSetShader gap", st.name);
        }
    }

    // ---- VS (72, 84, 85, 76), PS (77, 73, 75, 74), HS (100, 97, 99, 98), DS (104, 101, 103, 102) readers
    {
        auto bound_getter = [&](const char* name, unsigned slot, Fake** bound, Fake* known, uint32_t known_g, const char* iface, void** vt, uint32_t limit) {
            Fake* fresh = make(vt); if (!std::strcmp(iface, "ID3D11Buffer")) fresh->dim = D3D11_RESOURCE_DIMENSION_BUFFER;
            bound[0] = known; bound[1] = nullptr; bound[2] = fresh; bound[3] = nullptr;
            const int refs = known->refs; const unsigned guest = gref(known_g);
            const uint32_t arr = e.words({kKeep, kKeep, kKeep, kKeep});
            r = e.call("ID3D11DeviceContext", slot, {ctx_g, 0, 3, arr}); HR(r, 0); LOG(F("%s start=0 n=3", name));
            EXPECT(e.mem.r32(arr) == known_g && e.mem.r32(arr + 4) == 0 && e.mem.r32(arr + 8) != 0 && e.mem.r32(arr + 12) == kKeep,
                   "%s: 0x%08x 0x%08x 0x%08x", name, e.mem.r32(arr), e.mem.r32(arr + 4), e.mem.r32(arr + 8));
            EXPECT(proxy_iface(arr + 8) == iface && known->refs == refs && gref(known_g) == guest + 1 && fresh->refs == 2,
                   "%s: refs %d->%d fresh %d", name, refs, known->refs, fresh->refs);
            e.host.com.guest_release(e.host.com.by_guest(e.mem.r32(arr + 8)));
            EXPECT(fresh->refs == 1, "%s: new object proxy owns one host ref", name);
            e.host.com.guest_release(e.host.com.by_guest(known_g));
            bound[0] = bound[2] = nullptr;
            const uint32_t big = e.alloc(4 * limit);
            r = e.call("ID3D11DeviceContext", slot, {ctx_g, 0, limit + 1, big}); HR(r, E_INVALIDARG);
            r = e.call("ID3D11DeviceContext", slot, {ctx_g, limit, 1, big}); HR(r, E_INVALIDARG);
            r = e.call("ID3D11DeviceContext", slot, {ctx_g, 0, 0, 0}); HR(r, 0);
            r = e.call("ID3D11DeviceContext", slot, {ctx_g, 0, 2, 0}); HR(r, E_POINTER); LOG();
            bound[0] = known; std::vector<uint8_t> tail(12, 0);
            EXPECT(faults([&] { e.call("ID3D11DeviceContext", slot, {ctx_g, 0, 3, e.at_end(tail, 4)}); }), "%s faults on bad array", name); LOG();
            EXPECT(known->refs == refs && gref(known_g) == guest, "%s leaked refs on fault", name);
            bound[0] = nullptr;
        };
        bound_getter("VSGetConstantBuffers", 72, g_bound.cb[2], buf, buf_g, "ID3D11Buffer", vt_buf, 14);
        bound_getter("PSGetShaderResources", 73, g_bound.srv[3], srv, srv_g, "ID3D11ShaderResourceView", vt_view, 128);
        bound_getter("PSGetSamplers", 75, g_bound.smp[3], smp, smp_g, "ID3D11SamplerState", vt_state, 16);
        bound_getter("PSGetConstantBuffers", 77, g_bound.cb[3], buf, buf_g, "ID3D11Buffer", vt_buf, 14);
        bound_getter("VSGetShaderResources", 84, g_bound.srv[2], srv, srv_g, "ID3D11ShaderResourceView", vt_view, 128);
        bound_getter("VSGetSamplers", 85, g_bound.smp[2], smp, smp_g, "ID3D11SamplerState", vt_state, 16);
        bound_getter("HSGetShaderResources", 97, g_bound.srv[4], srv, srv_g, "ID3D11ShaderResourceView", vt_view, 128);
        bound_getter("HSGetSamplers", 99, g_bound.smp[4], smp, smp_g, "ID3D11SamplerState", vt_state, 16);
        bound_getter("HSGetConstantBuffers", 100, g_bound.cb[4], buf, buf_g, "ID3D11Buffer", vt_buf, 14);
        bound_getter("DSGetShaderResources", 101, g_bound.srv[5], srv, srv_g, "ID3D11ShaderResourceView", vt_view, 128);
        bound_getter("DSGetSamplers", 103, g_bound.smp[5], smp, smp_g, "ID3D11SamplerState", vt_state, 16);
        bound_getter("DSGetConstantBuffers", 104, g_bound.cb[5], buf, buf_g, "ID3D11Buffer", vt_buf, 14);

        auto shader_getter = [&](const char* name, unsigned slot, Fake** bound, Fake* known, uint32_t known_g) {
            *bound = known; g_bound.classes = 0;
            const int refs = known->refs; const unsigned guest = gref(known_g);
            const uint32_t so = e.words({kKeep}), no = e.words({4}), arr = e.words({kKeep, kKeep, kKeep});
            r = e.call("ID3D11DeviceContext", slot, {ctx_g, so, 0, no}); HR(r, 0); LOG(F("%s shader=ptr ci=null n=ptr", name));
            EXPECT(e.mem.r32(so) == known_g && e.mem.r32(no) == 0 && known->refs == refs && gref(known_g) == guest + 1, "%s: matched", name);
            g_bound.classes = 2; g_gaps.clear(); e.mem.w32(no, 4);
            r = e.call("ID3D11DeviceContext", slot, {ctx_g, so, arr, no}); HR(r, gap); LOG(F("%s shader=ptr ci=null n=ptr", name));
            EXPECT(e.mem.r32(no) == 2 && e.mem.r32(arr) == 0 && e.mem.r32(arr + 4) == 0 && g_gaps.size() == 1, "%s: class instances gap", name);
            g_bound.classes = 0; *bound = nullptr;
            r = e.call("ID3D11DeviceContext", slot, {ctx_g, so, 0, 0}); HR(r, 0); LOG(F("%s shader=ptr ci=null n=null", name));
            EXPECT(e.mem.r32(so) == 0, "%s: unbound shader reads null", name);
            while (gref(known_g) > guest) e.host.com.guest_release(e.host.com.by_guest(known_g));
            EXPECT(known->refs == refs, "%s leaked refs", name);
        };
        shader_getter("PSGetShader", 74, &g_bound.shader[3], ps, ps_g);
        shader_getter("VSGetShader", 76, &g_bound.shader[2], vs, vs_g);
        shader_getter("HSGetShader", 98, &g_bound.shader[4], hs, hs_g);
        shader_getter("DSGetShader", 102, &g_bound.shader[5], ds, ds_g);
    }

    // ---- IAGetVertexBuffers (79)
    {
        Fake* fresh = make(vt_buf); fresh->dim = D3D11_RESOURCE_DIMENSION_BUFFER;
        g_st.vb[1] = buf; g_st.vb[2] = fresh;
        g_st.vb_stride[1] = 24; g_st.vb_stride[2] = 32;
        g_st.vb_offset[1] = 4; g_st.vb_offset[2] = 16;
        const int refs = buf->refs; const unsigned guest = gref(buf_g);
        const uint32_t vbs = e.words({kKeep, kKeep}), strs = e.words({kKeep, kKeep}), offs = e.words({kKeep, kKeep});
        r = e.call("ID3D11DeviceContext", 79, {ctx_g, 1, 2, vbs, strs, offs}); HR(r, 0);
        LOG("IAGetVertexBuffers start=1 n=2 v=ptr s=ptr o=ptr");
        EXPECT(e.mem.r32(vbs) == buf_g && e.mem.r32(vbs + 4) != 0 && proxy_iface(vbs + 4) == "ID3D11Buffer" && fresh->refs == 2,
               "IAGetVertexBuffers returned proxies");
        EXPECT(e.mem.r32(strs) == 24 && e.mem.r32(strs + 4) == 32 && e.mem.r32(offs) == 4 && e.mem.r32(offs + 4) == 16,
               "IAGetVertexBuffers strides/offsets");
        e.host.com.guest_release(e.host.com.by_guest(e.mem.r32(vbs + 4)));
        EXPECT(fresh->refs == 1, "IAGetVertexBuffers fresh buffer released cleanly");
        e.host.com.guest_release(e.host.com.by_guest(buf_g));

        // Subsets of non-null outputs
        e.mem.w32(strs, 0); e.mem.w32(strs + 4, 0);
        r = e.call("ID3D11DeviceContext", 79, {ctx_g, 1, 2, 0, strs, 0}); HR(r, 0);
        LOG("IAGetVertexBuffers start=1 n=2 v=null s=ptr o=null");
        EXPECT(e.mem.r32(strs) == 24 && e.mem.r32(strs + 4) == 32, "IAGetVertexBuffers strides-only");
        r = e.call("ID3D11DeviceContext", 79, {ctx_g, 1, 2, 0, 0, offs}); HR(r, 0);
        LOG("IAGetVertexBuffers start=1 n=2 v=null s=null o=ptr");
        EXPECT(e.mem.r32(offs) == 4 && e.mem.r32(offs + 4) == 16, "IAGetVertexBuffers offsets-only");
        r = e.call("ID3D11DeviceContext", 79, {ctx_g, 0, 0, vbs, strs, offs}); HR(r, 0);
        r = e.call("ID3D11DeviceContext", 79, {ctx_g, 32, 1, vbs, 0, 0}); HR(r, E_INVALIDARG);
        r = e.call("ID3D11DeviceContext", 79, {ctx_g, 0, 33, vbs, 0, 0}); HR(r, E_INVALIDARG);
        r = e.call("ID3D11DeviceContext", 79, {ctx_g, 1, 32, vbs, 0, 0}); HR(r, E_INVALIDARG); LOG();

        // Faulting pointers never leak COM references
        std::vector<uint8_t> tail(8, 0);
        EXPECT(faults([&] { e.call("ID3D11DeviceContext", 79, {ctx_g, 1, 2, e.at_end(tail, 4), strs, offs}); }), "bad vbs faults");
        EXPECT(faults([&] { e.call("ID3D11DeviceContext", 79, {ctx_g, 1, 2, vbs, e.at_end(tail, 4), offs}); }), "bad strides faults");
        EXPECT(faults([&] { e.call("ID3D11DeviceContext", 79, {ctx_g, 1, 2, vbs, strs, e.at_end(tail, 4)}); }), "bad offsets faults");
        LOG();
        EXPECT(buf->refs == refs && gref(buf_g) == guest, "IAGetVertexBuffers bad pointers leaked");
        g_st.vb[1] = g_st.vb[2] = nullptr;
    }

    // ---- OMGetRenderTargetsAndUnorderedAccessViews (90)
    {
        g_st.rtv[0] = rtv; g_st.rtv[1] = rtv2; g_st.dsv = dsv;
        g_bound.uav[1] = uav; g_bound.uav[2] = nullptr;
        const int rtv_refs = rtv->refs, dsv_refs = dsv->refs, uav_refs = uav->refs;
        const unsigned rtv_g_refs = gref(rtv_g), dsv_g_refs = gref(dsv_g), uav_g_refs = gref(uav_g);
        const uint32_t rtvs = e.words({kKeep, kKeep}), dsv_out = e.words({kKeep}), uavs = e.words({kKeep, kKeep});
        r = e.call("ID3D11DeviceContext", 90, {ctx_g, 2, rtvs, dsv_out, 1, 2, uavs}); HR(r, 0);
        LOG("OMGetRTAndUAV nr=2 rtv=ptr dsv=ptr ustart=1 nu=2 uav=ptr");
        EXPECT(e.mem.r32(rtvs) == rtv_g && e.mem.r32(rtvs + 4) == rtv2_g && e.mem.r32(dsv_out) == dsv_g
               && e.mem.r32(uavs) == uav_g && e.mem.r32(uavs + 4) == 0, "OMGetRTAndUAV outputs");
        e.host.com.guest_release(e.host.com.by_guest(rtv_g));
        e.host.com.guest_release(e.host.com.by_guest(rtv2_g));
        e.host.com.guest_release(e.host.com.by_guest(dsv_g));
        e.host.com.guest_release(e.host.com.by_guest(uav_g));

        // Null subsets & limits
        r = e.call("ID3D11DeviceContext", 90, {ctx_g, 0, 0, 0, 1, 1, uavs}); HR(r, 0);
        LOG("OMGetRTAndUAV nr=0 rtv=null dsv=null ustart=1 nu=1 uav=ptr");
        EXPECT(e.mem.r32(uavs) == uav_g, "OMGetRTAndUAV UAV-only");
        e.host.com.guest_release(e.host.com.by_guest(uav_g));
        r = e.call("ID3D11DeviceContext", 90, {ctx_g, 9, rtvs, 0, 0, 0, 0}); HR(r, E_INVALIDARG);
        r = e.call("ID3D11DeviceContext", 90, {ctx_g, 0, 0, 0, 65, 0, 0}); HR(r, E_INVALIDARG);
        r = e.call("ID3D11DeviceContext", 90, {ctx_g, 0, 0, 0, 64, 1, uavs}); HR(r, E_INVALIDARG);
        r = e.call("ID3D11DeviceContext", 90, {ctx_g, 0, 0, 0, 0, 65, uavs}); HR(r, E_INVALIDARG); LOG();

        // Faulting pointers never leak COM references
        std::vector<uint8_t> tail(8, 0);
        EXPECT(faults([&] { e.call("ID3D11DeviceContext", 90, {ctx_g, 2, e.at_end(tail, 4), dsv_out, 1, 2, uavs}); }), "bad rtvs faults");
        EXPECT(faults([&] { e.call("ID3D11DeviceContext", 90, {ctx_g, 2, rtvs, 0xDEAD0000u, 1, 2, uavs}); }), "bad dsv faults");
        EXPECT(faults([&] { e.call("ID3D11DeviceContext", 90, {ctx_g, 2, rtvs, dsv_out, 1, 2, e.at_end(tail, 4)}); }), "bad uavs faults");
        LOG();
        EXPECT(rtv->refs == rtv_refs && dsv->refs == dsv_refs && uav->refs == uav_refs
               && gref(rtv_g) == rtv_g_refs && gref(dsv_g) == dsv_g_refs && gref(uav_g) == uav_g_refs,
               "OMGetRTAndUAV bad pointers leaked");
        g_st.rtv[0] = g_st.rtv[1] = g_st.dsv = nullptr; g_bound.uav[1] = nullptr;
    }

    // ---- Stream-out: SOSetTargets (37), DrawAuto (38), SOGetTargets (93)
    {
        r = e.call("ID3D11DeviceContext", 37, {ctx_g, 2, e.words({buf_g, buf2_g}), e.words({0, 16})}); HR(r, 0);
        LOG(F("SOSetTargets n=2 v0=%d v1=%d offsets=0,16", buf->id, buf2->id));
        r = e.call("ID3D11DeviceContext", 37, {ctx_g, 1, e.words({buf_g}), 0}); HR(r, 0);
        LOG(F("SOSetTargets n=1 v0=%d v1=0 offsets=null", buf->id));
        r = e.call("ID3D11DeviceContext", 37, {ctx_g, 0, 0, 0}); HR(r, 0);
        LOG("SOSetTargets n=0 v0=0 v1=0 offsets=null");
        r = e.call("ID3D11DeviceContext", 37, {ctx_g, 5, e.words(std::vector<uint32_t>(5, buf_g)), 0}); HR(r, E_INVALIDARG);
        r = e.call("ID3D11DeviceContext", 37, {ctx_g, 1, 0, 0}); HR(r, E_INVALIDARG); LOG();
        std::vector<uint8_t> tail(8, 0);
        EXPECT(faults([&] { e.call("ID3D11DeviceContext", 37, {ctx_g, 2, e.words({buf_g, 0}), e.at_end(tail, 4)}); }), "SOSetTargets reads offsets in full"); LOG();

        r = e.call("ID3D11DeviceContext", 38, {ctx_g}); HR(r, 0); LOG("DrawAuto");

        Fake* fresh = make(vt_buf); fresh->dim = D3D11_RESOURCE_DIMENSION_BUFFER;
        g_bound.so[0] = buf; g_bound.so[1] = nullptr; g_bound.so[2] = fresh;
        const int refs = buf->refs; const unsigned guest = gref(buf_g);
        const uint32_t arr = e.words({kKeep, kKeep, kKeep});
        r = e.call("ID3D11DeviceContext", 93, {ctx_g, 3, arr}); HR(r, 0); LOG("SOGetTargets n=3");
        EXPECT(e.mem.r32(arr) == buf_g && e.mem.r32(arr + 4) == 0 && e.mem.r32(arr + 8) != 0 && proxy_iface(arr + 8) == "ID3D11Buffer", "SOGetTargets");
        e.host.com.guest_release(e.host.com.by_guest(e.mem.r32(arr + 8)));
        e.host.com.guest_release(e.host.com.by_guest(buf_g));
        r = e.call("ID3D11DeviceContext", 93, {ctx_g, 5, arr}); HR(r, E_INVALIDARG);
        r = e.call("ID3D11DeviceContext", 93, {ctx_g, 2, 0}); HR(r, E_POINTER);
        r = e.call("ID3D11DeviceContext", 93, {ctx_g, 0, 0}); HR(r, 0); LOG();
        EXPECT(faults([&] { e.call("ID3D11DeviceContext", 93, {ctx_g, 2, e.at_end(tail, 4)}); }), "SOGetTargets faults on bad array"); LOG();
        EXPECT(buf->refs == refs && gref(buf_g) == guest, "SOGetTargets leaked on fault");
        g_bound.so[0] = g_bound.so[2] = nullptr;
    }

    // ---- CopyStructureCount (49): validates proxy types and invalidates dst map shadow
    {
        const uint32_t mapped = e.alloc(12);
        r = e.call("ID3D11DeviceContext", 14, {ctx_g, buf_g, 0, D3D11_MAP_WRITE_DISCARD, 0, mapped}); HR(r, S_OK);
        r = e.call("ID3D11DeviceContext", 15, {ctx_g, buf_g, 0}); HR(r, 0);
        g_log.clear();

        r = e.call("ID3D11DeviceContext", 49, {ctx_g, buf_g, 16, uav_g}); HR(r, 0);
        LOG(F("CopyStructureCount dst=%d off=16 src=%d", buf->id, uav->id));
        g_gaps.clear();
        r = e.call("ID3D11DeviceContext", 14, {ctx_g, buf_g, 0, D3D11_MAP_WRITE_NO_OVERWRITE, 0, mapped}); HR(r, gap); LOG();
        EXPECT(g_gaps.size() == 1, "CopyStructureCount invalidated buffer map shadow");

        r = e.call("ID3D11DeviceContext", 49, {ctx_g, 0, 0, uav_g}); HR(r, E_POINTER);
        r = e.call("ID3D11DeviceContext", 49, {ctx_g, buf_g, 0, 0}); HR(r, E_POINTER);
        r = e.call("ID3D11DeviceContext", 49, {ctx_g, srv_g, 0, uav_g}); HR(r, E_INVALIDARG);
        r = e.call("ID3D11DeviceContext", 49, {ctx_g, buf_g, 0, srv_g}); HR(r, E_INVALIDARG); LOG();
    }

    // ---- SetResourceMinLOD (55) / GetResourceMinLOD (56): float stack bitcast & x87 st(0) return
    {
        r = e.call("ID3D11DeviceContext", 55, {ctx_g, buf_g, fbits(2.5f)}); HR(r, 0);
        LOG(F("SetResourceMinLOD res=%d lod=2.500", buf->id));
        EXPECT(buf->min_lod == 2.5f, "SetResourceMinLOD stored %.3f", double(buf->min_lod));

        r = e.call("ID3D11DeviceContext", 56, {ctx_g, buf_g}); HR(r, 0);
        LOG(F("GetResourceMinLOD res=%d", buf->id));
        EXPECT(!e.cpu.fpu.is_empty(0) && float(e.cpu.fpu.get(0)) == 2.5f, "GetResourceMinLOD st0=%f", double(e.cpu.fpu.get(0)));
        e.cpu.fpu.pop();

        r = e.call("ID3D11DeviceContext", 55, {ctx_g, 0, fbits(1.0f)}); HR(r, E_POINTER);
        r = e.call("ID3D11DeviceContext", 56, {ctx_g, 0}); HR(r, 0);
        EXPECT(!e.cpu.fpu.is_empty(0) && float(e.cpu.fpu.get(0)) == 0.0f, "GetResourceMinLOD(null) pushes 0");
        e.cpu.fpu.pop();
        LOG();
    }
}

// ---- Phase 6 routes: dxgi.dll exports, the factory/adapter/output/device proxies and their links to the D3D11 proxies
static void test_phase6() {
    Env e;
    x86::Registry reg; x86::register_d3d11(reg, e.host);   // re-registers the interfaces (no proxy exists yet) and adds the exports
    auto release = [&](uint32_t g) { e.host.com.guest_release(e.host.com.by_guest(g)); };
    auto gref = [&](uint32_t g) { return e.host.com.by_guest(g).guest_refs; };
    auto iface_at = [&](uint32_t slot_addr) { return std::string(e.iface_of(slot_addr)); };
    auto export_call = [&](const char* dll, const char* name, std::initializer_list<uint32_t> args) {
        const auto& t = reg.map.at({dll, x86::Registry::key_sym(name)});
        EXPECT(t.argc == args.size(), "%s registered argc %u, call passes %zu", name, t.argc, args.size());
        e.cpu.reg[x86::ESP] = Env::STACK + 0x800; unsigned i = 0;
        for (uint32_t a : args) e.mem.w32(e.cpu.reg[x86::ESP] + 4 + 4 * i++, a);
        return t.fn(e.cpu);
    };
    auto guest_equals = [&](uint32_t at, const void* p, size_t n) { auto b = e.mem.read_bytes(at, uint32_t(n)); return std::memcmp(b.data(), p, n) == 0; };
    auto all_bytes = [&](uint32_t at, uint32_t n, uint8_t v) { auto b = e.mem.read_bytes(at, n); return std::all_of(b.begin(), b.end(), [v](uint8_t x) { return x == v; }); };
    auto filled = [&](uint32_t n, uint8_t v = 0xEE) { std::vector<uint8_t> bytes(n, v); return e.put(bytes.data(), n); };
    const GUID I_UNK = __uuidof(IUnknown), I_OBJ = __uuidof(IDXGIObject), I_FAC = __uuidof(IDXGIFactory), I_FAC1 = __uuidof(IDXGIFactory1);
    const GUID I_AD = __uuidof(IDXGIAdapter), I_AD1 = __uuidof(IDXGIAdapter1), I_OUT = __uuidof(IDXGIOutput);
    const GUID I_DXD = __uuidof(IDXGIDevice), I_DXD1 = __uuidof(IDXGIDevice1), I_D3D = __uuidof(ID3D11Device), I_CTX = __uuidof(ID3D11DeviceContext);
    const GUID I_SWAP = __uuidof(IDXGISwapChain);
    const GUID I_FAC2 = {0x50c83a1c, 0xe072, 0x4c48, {0x87, 0xb0, 0x36, 0x30, 0xfa, 0x36, 0xa6, 0xd0}};   // IDXGIFactory2: no proxy
    auto guid_g = [&](const GUID& g) { return e.put(&g, sizeof g); };
    const uint32_t INVALID_CALL = 0x887A0001u, NOT_FOUND = 0x887A0002u, MORE_DATA = 0x887A0003u, UNSUPPORTED = 0x887A0004u;

    // The object graph a real host has: factory <- adapters <- output, device -> adapter, each interface answering for its IIDs.
    Fake* fac = make(vt_factory1); Fake* fac0 = make(vt_factory);   // fac0 is a host that predates IDXGIFactory1
    Fake* ad = make(vt_adapter1); Fake* ad2 = make(vt_adapter1); Fake* ad0 = make(vt_adapter);
    Fake* out0 = make(vt_output); Fake* dev = make(vt_dev); Fake* dx = make(vt_dxgidev); Fake* dx1 = make(vt_dxgidev1);
    g_dev_fake = dev; g_dxgi_dev = dx; g_dxgi_dev1 = dx1;
    answers(fac, {I_UNK, I_OBJ, I_FAC, I_FAC1}); answers(fac0, {I_UNK, I_OBJ, I_FAC});
    answers(ad, {I_UNK, I_OBJ, I_AD, I_AD1}); answers(ad2, {I_UNK, I_OBJ, I_AD, I_AD1}); answers(ad0, {I_UNK, I_OBJ, I_AD});
    answers(out0, {I_UNK, I_OBJ, I_OUT});
    auto wire_devices = [&] {
        dev->qi.clear(); dx->qi.clear(); dx1->qi.clear();
        answers(dev, {I_UNK, I_D3D}); dev->qi.push_back({I_DXD, dx}); dev->qi.push_back({I_DXD1, dx1});
        answers(dx, {I_UNK, I_OBJ, I_DXD}); dx->qi.push_back({I_DXD1, dx1}); dx->qi.push_back({I_D3D, dev});
        answers(dx1, {I_UNK, I_OBJ, I_DXD, I_DXD1}); dx1->qi.push_back({I_D3D, dev});
    };
    wire_devices();
    fac->adapters = {ad, ad2}; fac0->adapters = {ad0};
    ad->parent = fac; ad2->parent = fac; ad0->parent = fac0; out0->parent = ad; dx->parent = ad; dx1->parent = ad;
    dx->adapters = {ad}; dx1->adapters = {ad}; ad->outputs = {out0}; ad0->outputs = {out0};
    DXGI_ADAPTER_DESC1& d1 = ad->adesc;
    std::wcsncpy(d1.Description, L"Xbox Test GPU", 127);
    d1.VendorId = 0x1002; d1.DeviceId = 0x73BF; d1.SubSysId = 0xA1B2C3D4u; d1.Revision = 0xC1;
    d1.DedicatedVideoMemory = 0x180000000ull;                                   // 6 GiB: more than a PE32 SIZE_T holds
    d1.DedicatedSystemMemory = 0x1234; d1.SharedSystemMemory = 0x200000000ull;  // 8 GiB
    d1.AdapterLuid.LowPart = 0xAABBCCDDu; d1.AdapterLuid.HighPart = 0x11223344; d1.Flags = 2;
    ad0->adesc = d1; ad0->adesc.DedicatedVideoMemory = 0x100000000ull;           // exactly 4 GiB is already one past UINT32_MAX
    ad2->adesc = d1; ad2->adesc.DedicatedVideoMemory = 0x40000000u; ad2->adesc.SharedSystemMemory = 0xFFFFFFFFull;   // fits: copied, not clamped
    std::wcsncpy(out0->odesc.DeviceName, L"\\\\.\\DISPLAY1", 31);
    out0->odesc.DesktopCoordinates = {0, 0, 1920, 1080}; out0->odesc.AttachedToDesktop = TRUE;
    out0->odesc.Rotation = DXGI_MODE_ROTATION_IDENTITY; out0->odesc.Monitor = reinterpret_cast<HMONITOR>(uintptr_t(0x123456789ull));   // wider than a guest HMONITOR
    for (UINT i = 0; i < 3; ++i) { DXGI_MODE_DESC m{}; m.Width = 1280 + 320 * i; m.Height = 720 + 180 * i; m.RefreshRate = {60 + i, 1}; m.Format = DXGI_FORMAT_R8G8B8A8_UNORM; out0->modes.push_back(m); }

    e.host.window_handles[0x1000] = 0x77AA;
    e.host.d3d9_window = [&](uint32_t t) -> uintptr_t { auto it = e.host.window_handles.find(t); return it == e.host.window_handles.end() ? 0 : it->second; };
    e.host.dxgi_create_factory = [&](const void* iid, void** o, bool factory1) -> uint32_t {
        LOGF("host CreateDXGIFactory%s iid=%s", factory1 ? "1" : "", iid_name(*static_cast<const GUID*>(iid)));
        HRESULT hr = take_hr(); *o = nullptr;
        if (SUCCEEDED(hr)) hand_out(fac, o);
        return uint32_t(hr);
    };
    uint32_t r, out = e.alloc(4);

    // ---- dxgi.dll!CreateDXGIFactory / CreateDXGIFactory1 {riid, ppFactory}
    for (bool one : {false, true}) {
        const char* name = one ? "CreateDXGIFactory1" : "CreateDXGIFactory";
        const std::string tag = one ? "1" : "";
        for (const GUID* iid : {&I_FAC, &I_FAC1, &I_OBJ, &I_UNK}) {
            const bool wants1 = IsEqualGUID(*iid, I_FAC1);
            const int refs = fac->refs;
            e.mem.w32(out, 0x1234); r = export_call("dxgi.dll", name, {guid_g(*iid), out});
            HR(r, S_OK); LOG(F("host CreateDXGIFactory%s iid=%s", tag.c_str(), wants1 ? "IDXGIFactory1" : "IDXGIFactory"));
            const uint32_t g = e.mem.r32(out);
            EXPECT(g && iface_at(out) == (wants1 ? "IDXGIFactory1" : "IDXGIFactory"), "%s(%s): proxy %s", name, iid_name(*iid), g ? iface_at(out).c_str() : "(null)");
            EXPECT(fac->refs == refs + 1, "%s(%s): the proxy owns one host reference (refs %d -> %d)", name, iid_name(*iid), refs, fac->refs);
            if (g) release(g);
            EXPECT(fac->refs == refs, "%s(%s): releasing the proxy returns the host factory (refs %d)", name, iid_name(*iid), fac->refs);
        }
        e.mem.w32(out, 0x1234); r = export_call("dxgi.dll", name, {guid_g(I_FAC2), out});   // a newer factory has no proxy: the host is not asked
        HR(r, E_NOINTERFACE); LOG(); EXPECT(e.mem.r32(out) == 0, "%s IDXGIFactory2 leaves a null out", name);
        e.mem.w32(out, 0x1234); r = export_call("dxgi.dll", name, {guid_g(I_DXD), out});
        HR(r, E_NOINTERFACE); LOG(); EXPECT(e.mem.r32(out) == 0, "%s IDXGIDevice leaves a null out", name);
        r = export_call("dxgi.dll", name, {guid_g(I_FAC), 0}); HR(r, E_POINTER); LOG();
        e.mem.w32(out, 0x1234); r = export_call("dxgi.dll", name, {0, out}); HR(r, E_INVALIDARG); LOG(); EXPECT(e.mem.r32(out) == 0, "%s null riid zeroes the out", name);
        g_hr = HRESULT(UNSUPPORTED); e.mem.w32(out, 0x1234); r = export_call("dxgi.dll", name, {guid_g(I_FAC1), out});
        HR(r, UNSUPPORTED); LOG(F("host CreateDXGIFactory%s iid=IDXGIFactory1", tag.c_str()));
        EXPECT(e.mem.r32(out) == 0 && fac->refs == 1, "%s: a failed create leaves a null out and no reference", name);
        // a bad out pointer faults before the host creates a factory, and a short riid faults before the host is asked
        EXPECT(faults([&] { export_call("dxgi.dll", name, {guid_g(I_FAC), 0xDEAD0000u}); }), "%s: a bad out pointer faults", name); LOG();
        std::vector<uint8_t> iid_bytes(16, 0);
        EXPECT(faults([&] { export_call("dxgi.dll", name, {e.at_end(iid_bytes, 1), out}); }), "%s: the riid is read in full", name); LOG();
        EXPECT(fac->refs == 1, "%s: faults leaked a host reference (refs %d)", name, fac->refs);
    }
    {   // no host callback: the export is the named gap, with the output zeroed
        auto saved = e.host.dxgi_create_factory; e.host.dxgi_create_factory = nullptr; g_gaps.clear();
        e.mem.w32(out, 0x1234); r = export_call("dxgi.dll", "CreateDXGIFactory1", {guid_g(I_FAC1), out});
        HR(r, x86::D3D11_GAP_HRESULT);
        EXPECT(e.mem.r32(out) == 0 && g_gaps.size() == 1 && g_gaps[0] == "x86 D3D11 gap: CreateDXGIFactory1", "no-host gap line %s", g_gaps.empty() ? "(none)" : g_gaps[0].c_str());
        e.host.dxgi_create_factory = saved;
    }

    // ---- the proxies under test
    const uint32_t fac_g = e.proxy("IDXGIFactory", fac), fac1_g = e.proxy("IDXGIFactory1", fac), fac0_g = e.proxy("IDXGIFactory", fac0);
    const uint32_t ad_g = e.proxy("IDXGIAdapter", ad), ad1_g = e.proxy("IDXGIAdapter1", ad), ad2_g = e.proxy("IDXGIAdapter1", ad2), ad0_g = e.proxy("IDXGIAdapter", ad0);
    const uint32_t out_g = e.proxy("IDXGIOutput", out0), dev_g = e.proxy("ID3D11Device", dev);
    const uint32_t dx_g = e.proxy("IDXGIDevice", dx), dx1_g = e.proxy("IDXGIDevice1", dx1);
    Fake* bufx = make(vt_buf); bufx->dim = D3D11_RESOURCE_DIMENSION_BUFFER; const uint32_t bufx_g = e.proxy("ID3D11Buffer", bufx);
    Fake* texx = make(vt_tex); texx->dim = D3D11_RESOURCE_DIMENSION_TEXTURE2D; const uint32_t texx_g = e.proxy("ID3D11Texture2D", texx);

    // ---- QueryInterface (slot 0): the proxy itself for the interface and its bases, a proxy of the 1.1 interface when the host has it
    auto qi = [&](uint32_t g, const GUID& iid) {
        e.mem.w32(out, 0x1234);
        return e.call(e.host.com.by_guest(g).iface, 0, {g, guid_g(iid), out});
    };
    {
        const unsigned guest = gref(fac_g);
        for (const GUID* iid : {&I_UNK, &I_OBJ, &I_FAC}) { r = qi(fac_g, *iid); HR(r, S_OK); LOG(); EXPECT(e.mem.r32(out) == fac_g, "factory QI %s", iid_name(*iid)); }
        EXPECT(gref(fac_g) == guest + 3, "each self answer takes one guest reference (%u -> %u)", guest, gref(fac_g));
        const int refs = fac->refs;
        r = qi(fac_g, I_FAC1); HR(r, S_OK); LOG(F("QueryInterface id=%d iid=IDXGIFactory1", fac->id));
        EXPECT(e.mem.r32(out) == fac1_g && gref(fac1_g) == 2 && fac->refs == refs, "IDXGIFactory -> IDXGIFactory1: proxy 0x%08x guest refs %u host refs %d->%d", e.mem.r32(out), gref(fac1_g), refs, fac->refs);
        for (const GUID* iid : {&I_UNK, &I_OBJ, &I_FAC, &I_FAC1}) { r = qi(fac1_g, *iid); HR(r, S_OK); LOG(); EXPECT(e.mem.r32(out) == fac1_g, "factory1 QI %s", iid_name(*iid)); }
        r = qi(fac0_g, I_FAC1); HR(r, E_NOINTERFACE); LOG(F("QueryInterface id=%d iid=IDXGIFactory1", fac0->id));   // a host without it says so; nothing leaks
        EXPECT(e.mem.r32(out) == 0 && fac0->refs == 2, "a host without IDXGIFactory1: out 0x%08x host refs %d", e.mem.r32(out), fac0->refs);
        r = qi(fac_g, I_FAC2); HR(r, E_NOINTERFACE); LOG(); EXPECT(e.mem.r32(out) == 0, "IDXGIFactory2 has no proxy");
        r = qi(fac_g, I_AD); HR(r, E_NOINTERFACE); LOG();
        r = e.call("IDXGIFactory", 0, {fac_g, 0, out}); HR(r, E_POINTER); r = e.call("IDXGIFactory", 0, {fac_g, guid_g(I_FAC), 0}); HR(r, E_POINTER);
        EXPECT(faults([&] { e.call("IDXGIFactory", 0, {fac_g, guid_g(I_FAC), 0xDEAD0000u}); }), "a bad out pointer faults"); LOG();
        std::vector<uint8_t> iid_bytes(16, 0);
        EXPECT(faults([&] { e.call("IDXGIFactory", 0, {fac_g, e.at_end(iid_bytes, 1), out}); }), "the riid is read in full"); LOG();
    }
    {
        const unsigned guest = gref(ad_g);
        for (const GUID* iid : {&I_UNK, &I_OBJ, &I_AD}) { r = qi(ad_g, *iid); HR(r, S_OK); LOG(); EXPECT(e.mem.r32(out) == ad_g, "adapter QI %s", iid_name(*iid)); }
        EXPECT(gref(ad_g) == guest + 3, "adapter self answers take guest references");
        r = qi(ad_g, I_AD1); HR(r, S_OK); LOG(F("QueryInterface id=%d iid=IDXGIAdapter1", ad->id)); EXPECT(e.mem.r32(out) == ad1_g, "IDXGIAdapter -> IDXGIAdapter1");
        for (const GUID* iid : {&I_UNK, &I_OBJ, &I_AD, &I_AD1}) { r = qi(ad1_g, *iid); HR(r, S_OK); LOG(); EXPECT(e.mem.r32(out) == ad1_g, "adapter1 QI %s", iid_name(*iid)); }
        r = qi(ad0_g, I_AD1); HR(r, E_NOINTERFACE); LOG(F("QueryInterface id=%d iid=IDXGIAdapter1", ad0->id)); EXPECT(e.mem.r32(out) == 0, "an adapter without 1.1");
        r = qi(ad_g, I_OUT); HR(r, E_NOINTERFACE); LOG();
        for (const GUID* iid : {&I_UNK, &I_OBJ, &I_OUT}) { r = qi(out_g, *iid); HR(r, S_OK); LOG(); EXPECT(e.mem.r32(out) == out_g, "output QI %s", iid_name(*iid)); }
        r = qi(out_g, I_AD); HR(r, E_NOINTERFACE); LOG();
        for (const GUID* iid : {&I_UNK, &I_OBJ, &I_DXD}) { r = qi(dx_g, *iid); HR(r, S_OK); LOG(); EXPECT(e.mem.r32(out) == dx_g, "dxgi device QI %s", iid_name(*iid)); }
        r = qi(dx_g, I_DXD1); HR(r, S_OK); LOG(F("QueryInterface id=%d iid=IDXGIDevice1", dx->id)); EXPECT(e.mem.r32(out) == dx1_g, "IDXGIDevice -> IDXGIDevice1");
        for (const GUID* iid : {&I_UNK, &I_OBJ, &I_DXD, &I_DXD1}) { r = qi(dx1_g, *iid); HR(r, S_OK); LOG(); EXPECT(e.mem.r32(out) == dx1_g, "device1 QI %s", iid_name(*iid)); }
    }
    // ID3D11Device <-> IDXGIDevice / IDXGIDevice1: the host decides which IDXGIDevice a device is, and the way back is the same proxy
    {
        const unsigned guest = gref(dev_g);
        r = qi(dev_g, I_UNK); HR(r, S_OK); LOG(); EXPECT(e.mem.r32(out) == dev_g, "ID3D11Device QI IUnknown is itself");
        r = qi(dev_g, I_D3D); HR(r, S_OK); LOG(); EXPECT(e.mem.r32(out) == dev_g && gref(dev_g) == guest + 2, "ID3D11Device QI ID3D11Device is itself");
        r = qi(dev_g, I_DXD); HR(r, S_OK); LOG(F("QueryInterface id=%d iid=IDXGIDevice", dev->id));
        EXPECT(e.mem.r32(out) == dx_g && iface_at(out) == "IDXGIDevice", "ID3D11Device -> IDXGIDevice (0x%08x)", e.mem.r32(out));
        r = qi(dev_g, I_DXD1); HR(r, S_OK); LOG(F("QueryInterface id=%d iid=IDXGIDevice1", dev->id));
        EXPECT(e.mem.r32(out) == dx1_g && iface_at(out) == "IDXGIDevice1", "ID3D11Device -> IDXGIDevice1 (0x%08x)", e.mem.r32(out));
        const int refs = dev->refs;
        r = qi(dx_g, I_D3D); HR(r, S_OK); LOG(F("QueryInterface id=%d iid=ID3D11Device", dx->id));
        EXPECT(e.mem.r32(out) == dev_g && dev->refs == refs, "IDXGIDevice -> ID3D11Device is the same proxy (0x%08x, host refs %d->%d)", e.mem.r32(out), refs, dev->refs);
        r = qi(dx1_g, I_D3D); HR(r, S_OK); LOG(F("QueryInterface id=%d iid=ID3D11Device", dx1->id)); EXPECT(e.mem.r32(out) == dev_g, "IDXGIDevice1 -> ID3D11Device is the same proxy");
        r = qi(dev_g, I_CTX); HR(r, E_NOINTERFACE); LOG(); EXPECT(e.mem.r32(out) == 0, "an unrelated interface is not asked of the host");
        r = qi(dev_g, I_FAC); HR(r, E_NOINTERFACE); LOG();
        r = e.call("ID3D11Device", 0, {dev_g, 0, out}); HR(r, E_POINTER);
        EXPECT(faults([&] { e.call("ID3D11Device", 0, {dev_g, guid_g(I_DXD), 0xDEAD0000u}); }), "a bad out pointer faults"); LOG();
        dx->qi.clear(); const int dev_refs = dev->refs;   // a host that refuses the way back leaks nothing
        r = qi(dx_g, I_D3D); HR(r, E_NOINTERFACE); LOG(F("QueryInterface id=%d iid=ID3D11Device", dx->id));
        EXPECT(e.mem.r32(out) == 0 && dev->refs == dev_refs, "a refused QueryInterface leaks nothing (refs %d -> %d)", dev_refs, dev->refs);
        wire_devices();
    }

    // ---- IDXGIObject slots 3/4/5/6 on every DXGI interface: private data crosses, the interface variant is a named gap, GetParent is typed
    {
        struct Kind { const char* name; void** vt; };
        for (const Kind& k : {Kind{"IDXGIFactory", vt_factory}, Kind{"IDXGIFactory1", vt_factory1}, Kind{"IDXGIAdapter", vt_adapter}, Kind{"IDXGIAdapter1", vt_adapter1},
                              Kind{"IDXGIOutput", vt_output}, Kind{"IDXGIDevice", vt_dxgidev}, Kind{"IDXGIDevice1", vt_dxgidev1}}) {
            Fake* f = make(k.vt); const uint32_t g = e.proxy(k.name, f); const GUID tag = {0xABCD0001, 1, 2, {3, 4, 5, 6, 7, 8, 9, 10}};
            const uint32_t data = e.words({0xCAFEF00Du}), size_p = e.words({4}), got = e.alloc(4);
            r = e.call(k.name, 3, {g, guid_g(tag), 4, data}); HR(r, S_OK); LOG(F("SetPrivateData id=%d size=4 data=ptr", f->id));
            r = e.call(k.name, 5, {g, guid_g(tag), size_p, got}); HR(r, S_OK); LOG(F("GetPrivateData id=%d data=ptr in=4", f->id));
            EXPECT(e.mem.r32(got) == 0xCAFEF00Du && e.mem.r32(size_p) == 4, "%s private data round trip 0x%08x", k.name, e.mem.r32(got));
            r = e.call(k.name, 3, {g, 0, 4, data}); HR(r, E_POINTER); LOG();
            g_gaps.clear(); r = e.call(k.name, 4, {g, guid_g(tag), 0x1234}); HR(r, x86::D3D11_GAP_HRESULT);
            EXPECT(g_gaps.size() == 1 && g_gaps[0] == F("x86 D3D11 gap: %s::SetPrivateDataInterface", k.name), "%s SetPrivateDataInterface gap line %s", k.name, g_gaps.empty() ? "(none)" : g_gaps[0].c_str());
            r = e.call(k.name, 6, {g, 0, out}); HR(r, E_POINTER); r = e.call(k.name, 6, {g, guid_g(I_FAC), 0}); HR(r, E_POINTER); LOG();
            e.mem.w32(out, 0x1234); r = e.call(k.name, 6, {g, guid_g(I_SWAP), out});   // an interface with no proxy is not asked
            HR(r, E_NOINTERFACE); LOG(); EXPECT(e.mem.r32(out) == 0, "%s GetParent of an unbridged IID leaves a null out", k.name);
            release(g); EXPECT(f->refs == 1, "%s: releasing the proxy returns the host object (refs %d)", k.name, f->refs);
        }
    }

    // ---- GetParent: adapter -> factory, output -> adapter, device -> adapter
    {
        const int refs = fac->refs;
        e.mem.w32(out, 0x1234); r = e.call("IDXGIAdapter1", 6, {ad1_g, guid_g(I_FAC), out}); HR(r, S_OK); LOG(F("GetParent id=%d iid=IDXGIFactory", ad->id));
        EXPECT(iface_at(out) == "IDXGIFactory" && e.mem.r32(out) == fac_g && fac->refs == refs, "adapter GetParent(IDXGIFactory): %s host refs %d->%d", iface_at(out).c_str(), refs, fac->refs);
        r = e.call("IDXGIAdapter1", 6, {ad1_g, guid_g(I_FAC1), out}); HR(r, S_OK); LOG(F("GetParent id=%d iid=IDXGIFactory1", ad->id));
        EXPECT(iface_at(out) == "IDXGIFactory1" && e.mem.r32(out) == fac1_g, "adapter GetParent(IDXGIFactory1)");
        r = e.call("IDXGIAdapter1", 6, {ad1_g, guid_g(I_UNK), out}); HR(r, S_OK); LOG(F("GetParent id=%d iid=IDXGIObject", ad->id), F("QueryInterface id=%d iid=IDXGIFactory1", fac->id));
        EXPECT(iface_at(out) == "IDXGIFactory1" && fac->refs == refs, "adapter GetParent(IUnknown) is the factory's richest proxy (%s, host refs %d->%d)", iface_at(out).c_str(), refs, fac->refs);
        r = e.call("IDXGIAdapter1", 6, {ad1_g, guid_g(I_OBJ), out}); HR(r, S_OK); LOG(F("GetParent id=%d iid=IDXGIObject", ad->id), F("QueryInterface id=%d iid=IDXGIFactory1", fac->id));
        e.mem.w32(out, 0x1234); r = e.call("IDXGIAdapter1", 6, {ad1_g, guid_g(I_AD), out}); HR(r, E_NOINTERFACE); LOG(F("GetParent id=%d iid=IDXGIAdapter", ad->id));   // the factory is not an adapter
        EXPECT(e.mem.r32(out) == 0 && fac->refs == refs, "a failed GetParent leaves a null out and no reference (host refs %d->%d)", refs, fac->refs);
        r = e.call("IDXGIOutput", 6, {out_g, guid_g(I_AD1), out}); HR(r, S_OK); LOG(F("GetParent id=%d iid=IDXGIAdapter1", out0->id));
        EXPECT(iface_at(out) == "IDXGIAdapter1" && e.mem.r32(out) == ad1_g, "output GetParent(IDXGIAdapter1)");
        r = e.call("IDXGIOutput", 6, {out_g, guid_g(I_AD), out}); HR(r, S_OK); LOG(F("GetParent id=%d iid=IDXGIAdapter", out0->id));
        EXPECT(iface_at(out) == "IDXGIAdapter" && e.mem.r32(out) == ad_g, "output GetParent(IDXGIAdapter)");
        r = e.call("IDXGIDevice", 6, {dx_g, guid_g(I_AD), out}); HR(r, S_OK); LOG(F("GetParent id=%d iid=IDXGIAdapter", dx->id));
        EXPECT(e.mem.r32(out) == ad_g, "device GetParent(IDXGIAdapter)");
        EXPECT(faults([&] { e.call("IDXGIAdapter1", 6, {ad1_g, guid_g(I_FAC), 0xDEAD0000u}); }), "a bad out pointer faults"); LOG();
    }

    // ---- IDXGIFactory: EnumAdapters (7), EnumAdapters1 (12), IsCurrent (13), CreateSoftwareAdapter (11, a gap)
    {
        const int refs = ad->refs;
        e.mem.w32(out, 0x1234); r = e.call("IDXGIFactory", 7, {fac_g, 0, out}); HR(r, S_OK); LOG(F("EnumAdapters id=%d i=0", fac->id));
        EXPECT(iface_at(out) == "IDXGIAdapter" && e.mem.r32(out) == ad_g && ad->refs == refs, "EnumAdapters(0): %s host refs %d->%d", iface_at(out).c_str(), refs, ad->refs);
        r = e.call("IDXGIFactory", 7, {fac_g, 1, out}); HR(r, S_OK); LOG(F("EnumAdapters id=%d i=1", fac->id));
        EXPECT(iface_at(out) == "IDXGIAdapter" && e.mem.r32(out) != ad_g, "EnumAdapters(1) is another adapter");
        e.mem.w32(out, 0x1234); r = e.call("IDXGIFactory", 7, {fac_g, 2, out}); HR(r, NOT_FOUND); LOG(F("EnumAdapters id=%d i=2", fac->id)); EXPECT(e.mem.r32(out) == 0, "past the last adapter the out is null");
        r = e.call("IDXGIFactory", 7, {fac_g, 0, 0}); HR(r, E_POINTER); LOG();
        { const int before = ad->refs; EXPECT(faults([&] { e.call("IDXGIFactory", 7, {fac_g, 0, 0xDEAD0000u}); }), "a bad out pointer faults"); LOG(F("EnumAdapters id=%d i=0", fac->id)); EXPECT(ad->refs == before, "the faulted adapter is released (refs %d->%d)", before, ad->refs); }
        e.mem.w32(out, 0x1234); r = e.call("IDXGIFactory1", 12, {fac1_g, 0, out}); HR(r, S_OK); LOG(F("EnumAdapters1 id=%d i=0", fac->id));
        EXPECT(iface_at(out) == "IDXGIAdapter1" && e.mem.r32(out) == ad1_g, "EnumAdapters1(0): %s", iface_at(out).c_str());
        r = e.call("IDXGIFactory1", 12, {fac1_g, 1, out}); HR(r, S_OK); LOG(F("EnumAdapters1 id=%d i=1", fac->id)); EXPECT(e.mem.r32(out) == ad2_g, "EnumAdapters1(1)");
        e.mem.w32(out, 0x1234); r = e.call("IDXGIFactory1", 12, {fac1_g, 9, out}); HR(r, NOT_FOUND); LOG(F("EnumAdapters1 id=%d i=9", fac->id)); EXPECT(e.mem.r32(out) == 0, "EnumAdapters1 past the end");
        r = e.call("IDXGIFactory1", 12, {fac1_g, 0, 0}); HR(r, E_POINTER); LOG();
        r = e.call("IDXGIFactory1", 7, {fac1_g, 0, out}); HR(r, S_OK); LOG(F("EnumAdapters id=%d i=0", fac->id)); EXPECT(iface_at(out) == "IDXGIAdapter", "the 1.1 factory still enumerates 1.0 adapters");
        fac->current = TRUE; r = e.call("IDXGIFactory1", 13, {fac1_g}); HR(r, 1); LOG(F("IsCurrent id=%d", fac->id));
        fac->current = FALSE; r = e.call("IDXGIFactory1", 13, {fac1_g}); HR(r, 0); LOG(F("IsCurrent id=%d", fac->id));
        g_gaps.clear(); r = e.call("IDXGIFactory", 11, {fac_g, 0, out}); HR(r, x86::D3D11_GAP_HRESULT);
        EXPECT(g_gaps.size() == 1 && g_gaps[0] == "x86 D3D11 gap: IDXGIFactory::CreateSoftwareAdapter", "CreateSoftwareAdapter is a gap");
    }

    // ---- MakeWindowAssociation (8) / GetWindowAssociation (9): the window is a guest token
    {
        const uint32_t w = e.alloc(4);
        r = e.call("IDXGIFactory", 8, {fac_g, 0x1000, 3}); HR(r, S_OK); LOG(F("MakeWindowAssociation id=%d hwnd=77aa flags=3", fac->id));
        e.mem.w32(w, 0x9999); r = e.call("IDXGIFactory", 9, {fac_g, w}); HR(r, S_OK); LOG(F("GetWindowAssociation id=%d", fac->id));
        EXPECT(e.mem.r32(w) == 0x1000, "the host window maps back to its guest token (0x%08x)", e.mem.r32(w));
        r = e.call("IDXGIFactory", 8, {fac_g, 0, 0}); HR(r, S_OK); LOG(F("MakeWindowAssociation id=%d hwnd=0 flags=0", fac->id));   // the null window clears it
        e.mem.w32(w, 0x9999); r = e.call("IDXGIFactory", 9, {fac_g, w}); HR(r, S_OK); LOG(F("GetWindowAssociation id=%d", fac->id)); EXPECT(e.mem.r32(w) == 0, "no association reads back as the null window");
        r = e.call("IDXGIFactory", 8, {fac_g, 0x4242, 0}); HR(r, INVALID_CALL); LOG();   // no guest window owns it: refused, the host is not asked
        fac->window = reinterpret_cast<HWND>(uintptr_t(0x66)); e.mem.w32(w, 0x9999);   // a host window no guest token maps to
        r = e.call("IDXGIFactory", 9, {fac_g, w}); HR(r, S_OK); LOG(F("GetWindowAssociation id=%d", fac->id)); EXPECT(e.mem.r32(w) == 0, "an unmapped host window reads back as 0");
        g_hr = HRESULT(INVALID_CALL); e.mem.w32(w, 0x9999); r = e.call("IDXGIFactory1", 9, {fac1_g, w}); HR(r, INVALID_CALL); LOG(F("GetWindowAssociation id=%d", fac->id));
        EXPECT(e.mem.r32(w) == 0, "a failed read leaves a null window");
        r = e.call("IDXGIFactory", 9, {fac_g, 0}); HR(r, E_POINTER); LOG();
        g_hr = HRESULT(INVALID_CALL); r = e.call("IDXGIFactory1", 8, {fac1_g, 0x1000, 0}); HR(r, INVALID_CALL); LOG(F("MakeWindowAssociation id=%d hwnd=77aa flags=0", fac->id));
    }

    // ---- IDXGIFactory::CreateSwapChain (10) {this, device, desc, out}
    const std::vector<uint32_t> desc = {1280, 720, 60, 1, DXGI_FORMAT_R8G8B8A8_UNORM, 0, 0, 1, 0, DXGI_USAGE_RENDER_TARGET_OUTPUT, 2, 0x1000, 1, 0, 0};
    const uint32_t desc_g = e.words(desc);
    const std::string chain_log = F("FactoryCreateSwapChain id=%d device=%%d 1280x720 buffers=2 hwnd=77aa windowed=1", fac->id);
    auto chain_for = [&](const Fake* device) { return F(chain_log.c_str(), device->id); };
    {
        e.mem.w32(out, 0x1234); r = e.call("IDXGIFactory", 10, {fac_g, dev_g, desc_g, out}); HR(r, S_OK); LOG(chain_for(dev));
        const uint32_t sc = e.mem.r32(out);
        EXPECT(sc && iface_at(out) == "IDXGISwapChain", "CreateSwapChain proxy %s", sc ? iface_at(out).c_str() : "(null)");
        EXPECT(sc && e.host.com.by_guest(sc).d3d9_focus_window == 0x1000, "the guest's OutputWindow token is kept for GetDesc (0x%08x)", sc ? e.host.com.by_guest(sc).d3d9_focus_window : 0);
        Fake* chain = g_chain;
        r = e.call("IDXGISwapChain", 6, {sc, guid_g(I_FAC), out}); HR(r, S_OK); LOG(F("GetParent id=%d iid=IDXGIFactory", chain->id));   // GetParent leads back to the creating factory
        EXPECT(e.mem.r32(out) == fac_g, "IDXGISwapChain::GetParent(IDXGIFactory) is the creating factory");
        release(sc); EXPECT(chain->refs == 0, "releasing the chain proxy releases the host chain (refs %d)", chain->refs);
        // an IDXGIDevice / IDXGIDevice1 proxy is accepted as the device too, and the host receives that object
        r = e.call("IDXGIFactory1", 10, {fac1_g, dx_g, desc_g, out}); HR(r, S_OK); LOG(chain_for(dx)); release(e.mem.r32(out));
        r = e.call("IDXGIFactory1", 10, {fac1_g, dx1_g, desc_g, out}); HR(r, S_OK); LOG(chain_for(dx1)); release(e.mem.r32(out));
        // a null or unmapped OutputWindow reaches the host as the null window
        std::vector<uint32_t> nowin = desc; nowin[11] = 0; nowin[12] = 0;
        r = e.call("IDXGIFactory", 10, {fac_g, dev_g, e.words(nowin), out}); HR(r, S_OK);
        LOG(F("FactoryCreateSwapChain id=%d device=%d 1280x720 buffers=2 hwnd=0 windowed=0", fac->id, dev->id));
        EXPECT(e.host.com.by_guest(e.mem.r32(out)).d3d9_focus_window == 0, "a null OutputWindow token is kept as 0"); release(e.mem.r32(out));
        // refusals: the output is zeroed and the host is never asked
        e.mem.w32(out, 0x1234); r = e.call("IDXGIFactory", 10, {fac_g, 0, desc_g, out}); HR(r, E_INVALIDARG); LOG(); EXPECT(e.mem.r32(out) == 0, "a null device zeroes the out");
        e.mem.w32(out, 0x1234); r = e.call("IDXGIFactory", 10, {fac_g, dev_g, 0, out}); HR(r, E_INVALIDARG); LOG(); EXPECT(e.mem.r32(out) == 0, "a null desc zeroes the out");
        r = e.call("IDXGIFactory", 10, {fac_g, dev_g, desc_g, 0}); HR(r, E_INVALIDARG); LOG();
        e.mem.w32(out, 0x1234); r = e.call("IDXGIFactory", 10, {fac_g, bufx_g, desc_g, out}); HR(r, E_INVALIDARG); LOG(); EXPECT(e.mem.r32(out) == 0, "a buffer is not a device");
        EXPECT(faults([&] { e.call("IDXGIFactory", 10, {fac_g, 0x12345678u, desc_g, out}); }), "a foreign device pointer is a named fault"); LOG();
        EXPECT(faults([&] { e.call("IDXGIFactory", 10, {fac_g, dev_g, desc_g, 0xDEAD0000u}); }), "a bad out pointer faults before the host creates a chain"); LOG();
        std::vector<uint8_t> desc_bytes(60, 0);
        EXPECT(faults([&] { e.call("IDXGIFactory", 10, {fac_g, dev_g, e.at_end(desc_bytes, 1), out}); }), "the swap chain desc is read in full"); LOG();
        g_hr = HRESULT(INVALID_CALL); e.mem.w32(out, 0x1234); const unsigned live = e.host.com.live();
        r = e.call("IDXGIFactory", 10, {fac_g, dev_g, desc_g, out}); HR(r, INVALID_CALL); LOG(chain_for(dev));
        EXPECT(e.mem.r32(out) == 0 && e.host.com.live() == live, "a failed create leaves a null out and no proxy");
    }

    // ---- IDXGIAdapter / IDXGIAdapter1: EnumOutputs (7), GetDesc (8), CheckInterfaceSupport (9), GetDesc1 (10)
    {
        const int refs = out0->refs;
        for (const char* name : {"IDXGIAdapter", "IDXGIAdapter1"}) {
            const uint32_t g = std::strcmp(name, "IDXGIAdapter") == 0 ? ad_g : ad1_g;
            e.mem.w32(out, 0x1234); r = e.call(name, 7, {g, 0, out}); HR(r, S_OK); LOG(F("EnumOutputs id=%d i=0", ad->id));
            EXPECT(iface_at(out) == "IDXGIOutput" && e.mem.r32(out) == out_g && out0->refs == refs, "%s EnumOutputs(0): %s host refs %d->%d", name, iface_at(out).c_str(), refs, out0->refs);
            e.mem.w32(out, 0x1234); r = e.call(name, 7, {g, 1, out}); HR(r, NOT_FOUND); LOG(F("EnumOutputs id=%d i=1", ad->id)); EXPECT(e.mem.r32(out) == 0, "%s past the last output", name);
            r = e.call(name, 7, {g, 0, 0}); HR(r, E_POINTER); LOG();
            EXPECT(faults([&] { e.call(name, 7, {g, 0, 0xDEAD0000u}); }), "%s: a bad out pointer faults", name); LOG(F("EnumOutputs id=%d i=0", ad->id));
            EXPECT(out0->refs == refs, "%s: the faulted output is released (refs %d->%d)", name, refs, out0->refs);
        }
        // GetDesc: 292 bytes, SIZE_T narrowed (6 GiB and 8 GiB saturate), the LUID split, nothing written past the struct
        const uint32_t g292 = filled(320);
        r = e.call("IDXGIAdapter", 8, {ad_g, g292}); HR(r, S_OK); LOG(F("AdapterGetDesc id=%d", ad->id));
        EXPECT(guest_equals(g292, d1.Description, 256), "the description is copied whole");
        EXPECT(e.mem.r32(g292 + 256) == 0x1002 && e.mem.r32(g292 + 260) == 0x73BF && e.mem.r32(g292 + 264) == 0xA1B2C3D4u && e.mem.r32(g292 + 268) == 0xC1,
               "ids at 256..268: %08x %08x %08x %08x", e.mem.r32(g292 + 256), e.mem.r32(g292 + 260), e.mem.r32(g292 + 264), e.mem.r32(g292 + 268));
        EXPECT(e.mem.r32(g292 + 272) == 0xFFFFFFFFu, "6 GiB dedicated video memory saturates (0x%08x)", e.mem.r32(g292 + 272));
        EXPECT(e.mem.r32(g292 + 276) == 0x1234, "dedicated system memory 0x%08x", e.mem.r32(g292 + 276));
        EXPECT(e.mem.r32(g292 + 280) == 0xFFFFFFFFu, "8 GiB shared system memory saturates (0x%08x)", e.mem.r32(g292 + 280));
        EXPECT(e.mem.r32(g292 + 284) == 0xAABBCCDDu && e.mem.r32(g292 + 288) == 0x11223344u, "luid %08x:%08x", e.mem.r32(g292 + 288), e.mem.r32(g292 + 284));
        EXPECT(all_bytes(g292 + 292, 28, 0xEE), "DXGI_ADAPTER_DESC is 292 bytes: nothing is written after it");
        r = e.call("IDXGIAdapter1", 8, {ad1_g, g292}); HR(r, S_OK); LOG(F("AdapterGetDesc id=%d", ad->id));   // the 1.1 adapter still answers the 1.0 descriptor
        const uint32_t gdesc0 = filled(320);
        r = e.call("IDXGIAdapter", 8, {ad0_g, gdesc0}); HR(r, S_OK); LOG(F("AdapterGetDesc id=%d", ad0->id));
        EXPECT(e.mem.r32(gdesc0 + 272) == 0xFFFFFFFFu, "exactly 4 GiB saturates instead of wrapping to 0 (0x%08x)", e.mem.r32(gdesc0 + 272));
        const uint32_t gdesc2 = filled(320);
        r = e.call("IDXGIAdapter1", 8, {ad2_g, gdesc2}); HR(r, S_OK); LOG(F("AdapterGetDesc id=%d", ad2->id));
        EXPECT(e.mem.r32(gdesc2 + 272) == 0x40000000u && e.mem.r32(gdesc2 + 280) == 0xFFFFFFFFu, "sizes that fit are copied exactly (%08x, %08x)", e.mem.r32(gdesc2 + 272), e.mem.r32(gdesc2 + 280));
        // GetDesc1: 296 bytes, Flags at 292
        const uint32_t g296 = filled(320);
        r = e.call("IDXGIAdapter1", 10, {ad1_g, g296}); HR(r, S_OK); LOG(F("AdapterGetDesc1 id=%d", ad->id));
        EXPECT(e.mem.read_bytes(g296, 292) == e.mem.read_bytes(g292, 292), "GetDesc1 shares the GetDesc layout for the first 292 bytes");
        EXPECT(e.mem.r32(g296 + 292) == 2, "Flags at 292 (0x%08x)", e.mem.r32(g296 + 292));
        EXPECT(all_bytes(g296 + 296, 24, 0xEE), "DXGI_ADAPTER_DESC1 is 296 bytes: nothing is written after it");
        // refusals and faults
        r = e.call("IDXGIAdapter", 8, {ad_g, 0}); HR(r, E_POINTER); LOG(); r = e.call("IDXGIAdapter1", 10, {ad1_g, 0}); HR(r, E_POINTER); LOG();
        const uint32_t untouched = filled(320); g_hr = HRESULT(UNSUPPORTED);
        r = e.call("IDXGIAdapter", 8, {ad_g, untouched}); HR(r, UNSUPPORTED); LOG(F("AdapterGetDesc id=%d", ad->id)); EXPECT(all_bytes(untouched, 320, 0xEE), "a failed GetDesc writes nothing");
        g_hr = HRESULT(UNSUPPORTED); r = e.call("IDXGIAdapter1", 10, {ad1_g, untouched}); HR(r, UNSUPPORTED); LOG(F("AdapterGetDesc1 id=%d", ad->id)); EXPECT(all_bytes(untouched, 320, 0xEE), "a failed GetDesc1 writes nothing");
        EXPECT(faults([&] { e.call("IDXGIAdapter", 8, {ad_g, e.at_end(std::vector<uint8_t>(292, 0), 1)}); }), "the 292-byte descriptor is written in full"); LOG(F("AdapterGetDesc id=%d", ad->id));
        EXPECT(faults([&] { e.call("IDXGIAdapter1", 10, {ad1_g, e.at_end(std::vector<uint8_t>(296, 0), 1)}); }), "the 296-byte descriptor is written in full"); LOG(F("AdapterGetDesc1 id=%d", ad->id));
        // CheckInterfaceSupport: the version is a LARGE_INTEGER, written only when asked for and only on success
        const uint32_t ver = filled(16);
        for (const char* name : {"IDXGIAdapter", "IDXGIAdapter1"}) {
            const uint32_t g = std::strcmp(name, "IDXGIAdapter") == 0 ? ad_g : ad1_g;
            r = e.call(name, 9, {g, guid_g(I_D3D), ver}); HR(r, S_OK); LOG(F("CheckInterfaceSupport id=%d iid=ID3D11Device version=ptr", ad->id));
            EXPECT(e.mem.r32(ver) == 0x00080007u && e.mem.r32(ver + 4) == 0x000A0009u && all_bytes(ver + 8, 8, 0xEE), "%s UMD version %08x:%08x", name, e.mem.r32(ver + 4), e.mem.r32(ver));
        }
        e.mem.write_bytes(ver, std::vector<uint8_t>(16, 0xEE).data(), 16);
        r = e.call("IDXGIAdapter", 9, {ad_g, guid_g(I_D3D), 0}); HR(r, S_OK); LOG(F("CheckInterfaceSupport id=%d iid=ID3D11Device version=null", ad->id));
        g_hr = HRESULT(UNSUPPORTED); r = e.call("IDXGIAdapter", 9, {ad_g, guid_g(I_D3D), ver}); HR(r, UNSUPPORTED); LOG(F("CheckInterfaceSupport id=%d iid=ID3D11Device version=ptr", ad->id));
        EXPECT(all_bytes(ver, 16, 0xEE), "an unsupported interface leaves the version alone");
        r = e.call("IDXGIAdapter", 9, {ad_g, 0, ver}); HR(r, E_POINTER); LOG();
        EXPECT(faults([&] { e.call("IDXGIAdapter", 9, {ad_g, e.at_end(std::vector<uint8_t>(16, 0), 1), ver}); }), "the interface GUID is read in full"); LOG();
    }

    // ---- IDXGIOutput: GetDesc (7), GetDisplayModeList (8), FindClosestMatchingMode (9), WaitForVBlank (10), the gaps (11-18)
    {
        const uint32_t g100 = filled(100);
        r = e.call("IDXGIOutput", 7, {out_g, g100}); HR(r, S_OK); LOG(F("OutputGetDesc id=%d", out0->id));
        EXPECT(guest_equals(g100, out0->odesc.DeviceName, 64), "the device name is copied whole");
        EXPECT(e.mem.r32(g100 + 64) == 0 && e.mem.r32(g100 + 68) == 0 && e.mem.r32(g100 + 72) == 1920 && e.mem.r32(g100 + 76) == 1080, "desktop rect %d %d %d %d",
               int(e.mem.r32(g100 + 64)), int(e.mem.r32(g100 + 68)), int(e.mem.r32(g100 + 72)), int(e.mem.r32(g100 + 76)));
        EXPECT(e.mem.r32(g100 + 80) == 1 && e.mem.r32(g100 + 84) == uint32_t(DXGI_MODE_ROTATION_IDENTITY), "attached %u rotation %u", e.mem.r32(g100 + 80), e.mem.r32(g100 + 84));
        EXPECT(e.mem.r32(g100 + 88) == x86::kDxgiGuestMonitor, "a 64-bit host monitor becomes the 32-bit virtual monitor (0x%08x)", e.mem.r32(g100 + 88));
        EXPECT(all_bytes(g100 + 92, 8, 0xEE), "DXGI_OUTPUT_DESC is 92 bytes: nothing is written after it");
        out0->odesc.Monitor = nullptr; r = e.call("IDXGIOutput", 7, {out_g, g100}); HR(r, S_OK); LOG(F("OutputGetDesc id=%d", out0->id));
        EXPECT(e.mem.r32(g100 + 88) == 0, "no monitor stays 0"); out0->odesc.Monitor = reinterpret_cast<HMONITOR>(uintptr_t(0x123456789ull));
        r = e.call("IDXGIOutput", 7, {out_g, 0}); HR(r, E_POINTER); LOG();
        const uint32_t untouched = filled(100); g_hr = HRESULT(UNSUPPORTED); r = e.call("IDXGIOutput", 7, {out_g, untouched}); HR(r, UNSUPPORTED); LOG(F("OutputGetDesc id=%d", out0->id));
        EXPECT(all_bytes(untouched, 100, 0xEE), "a failed GetDesc writes nothing");
        EXPECT(faults([&] { e.call("IDXGIOutput", 7, {out_g, e.at_end(std::vector<uint8_t>(92, 0), 1)}); }), "the 92-byte descriptor is written in full"); LOG(F("OutputGetDesc id=%d", out0->id));

        // GetDisplayModeList {this, format, flags, num*, modes*}
        const uint32_t cnt = e.alloc(4), arr = filled(3 * 28 + 28);
        auto modes_log = [&](unsigned n, const char* modes) { return F("GetDisplayModeList id=%d fmt=%u flags=0 n=%u modes=%s", out0->id, unsigned(DXGI_FORMAT_R8G8B8A8_UNORM), n, modes); };
        e.mem.w32(cnt, 0); r = e.call("IDXGIOutput", 8, {out_g, DXGI_FORMAT_R8G8B8A8_UNORM, 0, cnt, 0}); HR(r, S_OK); LOG(modes_log(0, "null"));
        EXPECT(e.mem.r32(cnt) == 3, "a null array only counts (%u)", e.mem.r32(cnt));
        e.mem.w32(cnt, 8); r = e.call("IDXGIOutput", 8, {out_g, DXGI_FORMAT_R8G8B8A8_UNORM, 0, cnt, arr}); HR(r, S_OK); LOG(modes_log(8, "ptr"));
        EXPECT(e.mem.r32(cnt) == 3 && guest_equals(arr, out0->modes.data(), 3 * 28) && all_bytes(arr + 84, 28, 0xEE), "the whole list is written, and the count says 3 (%u)", e.mem.r32(cnt));
        e.mem.write_bytes(arr, std::vector<uint8_t>(112, 0xEE).data(), 112);
        e.mem.w32(cnt, 2); r = e.call("IDXGIOutput", 8, {out_g, DXGI_FORMAT_R8G8B8A8_UNORM, 0, cnt, arr}); HR(r, MORE_DATA); LOG(modes_log(2, "ptr"));
        EXPECT(e.mem.r32(cnt) == 2 && guest_equals(arr, out0->modes.data(), 56) && all_bytes(arr + 56, 56, 0xEE), "a short array is filled to capacity with MORE_DATA (count %u)", e.mem.r32(cnt));
        e.mem.write_bytes(arr, std::vector<uint8_t>(112, 0xEE).data(), 112);
        e.mem.w32(cnt, 0); r = e.call("IDXGIOutput", 8, {out_g, DXGI_FORMAT_R8G8B8A8_UNORM, 0, cnt, arr}); HR(r, MORE_DATA); LOG(modes_log(0, "ptr"));
        EXPECT(e.mem.r32(cnt) == 0 && all_bytes(arr, 112, 0xEE), "a zero-capacity array receives nothing");
        e.mem.w32(cnt, 0xFFFFFFFFu); r = e.call("IDXGIOutput", 8, {out_g, DXGI_FORMAT_R8G8B8A8_UNORM, 0, cnt, arr}); HR(r, S_OK);
        LOG(modes_log(x86::D3D9_GUEST_SIZE / sizeof(DXGI_MODE_DESC), "ptr"));   // a wild capacity is bounded by the guest window before it sizes a host buffer
        EXPECT(e.mem.r32(cnt) == 3 && guest_equals(arr, out0->modes.data(), 84), "a wild capacity still reports 3 modes (%u)", e.mem.r32(cnt));
        r = e.call("IDXGIOutput", 8, {out_g, DXGI_FORMAT_R8G8B8A8_UNORM, 0, 0, arr}); HR(r, E_POINTER); LOG();
        e.mem.w32(cnt, 8); g_hr = HRESULT(UNSUPPORTED); r = e.call("IDXGIOutput", 8, {out_g, DXGI_FORMAT_R8G8B8A8_UNORM, 0, cnt, arr}); HR(r, UNSUPPORTED); LOG(modes_log(8, "ptr"));
        EXPECT(e.mem.r32(cnt) == 8, "a failed list leaves the count alone");
        e.mem.w32(cnt, 8); EXPECT(faults([&] { e.call("IDXGIOutput", 8, {out_g, DXGI_FORMAT_R8G8B8A8_UNORM, 0, cnt, 0xDEAD0000u}); }), "a bad array pointer faults"); LOG(modes_log(8, "ptr"));

        // FindClosestMatchingMode {this, wanted, closest, device}
        const std::vector<uint32_t> wanted = {800, 600, 0, 0, DXGI_FORMAT_R8G8B8A8_UNORM, 1, 2};
        const uint32_t want_g = e.words(wanted), closest_g = filled(40);
        auto closest_log = [&](int device) { return F("FindClosestMatchingMode id=%d 800x600 fmt=28 refresh=0/0 device=%d", out0->id, device); };
        r = e.call("IDXGIOutput", 9, {out_g, want_g, closest_g, 0}); HR(r, S_OK); LOG(closest_log(0));
        EXPECT(e.mem.r32(closest_g) == 1920 && e.mem.r32(closest_g + 4) == 1080 && e.mem.r32(closest_g + 8) == 60000 && e.mem.r32(closest_g + 12) == 1000
               && e.mem.r32(closest_g + 16) == 28 && e.mem.r32(closest_g + 20) == 1 && e.mem.r32(closest_g + 24) == 2 && all_bytes(closest_g + 28, 12, 0xEE),
               "the closest mode is written as 28 bytes (%ux%u)", e.mem.r32(closest_g), e.mem.r32(closest_g + 4));
        r = e.call("IDXGIOutput", 9, {out_g, want_g, closest_g, dev_g}); HR(r, S_OK); LOG(closest_log(dev->id));
        r = e.call("IDXGIOutput", 9, {out_g, want_g, closest_g, dx_g}); HR(r, S_OK); LOG(closest_log(dx->id));
        r = e.call("IDXGIOutput", 9, {out_g, want_g, closest_g, dx1_g}); HR(r, S_OK); LOG(closest_log(dx1->id));
        r = e.call("IDXGIOutput", 9, {out_g, want_g, closest_g, bufx_g}); HR(r, E_INVALIDARG); LOG();
        r = e.call("IDXGIOutput", 9, {out_g, 0, closest_g, 0}); HR(r, E_POINTER); r = e.call("IDXGIOutput", 9, {out_g, want_g, 0, 0}); HR(r, E_POINTER); LOG();
        const uint32_t keep = filled(28); g_hr = HRESULT(UNSUPPORTED); r = e.call("IDXGIOutput", 9, {out_g, want_g, keep, 0}); HR(r, UNSUPPORTED); LOG(closest_log(0));
        EXPECT(all_bytes(keep, 28, 0xEE), "a failed lookup writes nothing");
        EXPECT(faults([&] { e.call("IDXGIOutput", 9, {out_g, e.at_end(std::vector<uint8_t>(28, 0), 1), closest_g, 0}); }), "the wanted mode is read in full"); LOG();
        EXPECT(faults([&] { e.call("IDXGIOutput", 9, {out_g, want_g, e.at_end(std::vector<uint8_t>(28, 0), 1), 0}); }), "the closest mode is written in full"); LOG(closest_log(0));

        r = e.call("IDXGIOutput", 10, {out_g}); HR(r, S_OK); LOG(F("WaitForVBlank id=%d", out0->id));
        g_hr = HRESULT(UNSUPPORTED); r = e.call("IDXGIOutput", 10, {out_g}); HR(r, UNSUPPORTED); LOG(F("WaitForVBlank id=%d", out0->id));
        // ownership, gamma, display surface and frame statistics stay named gaps
        const struct { unsigned slot; const char* name; std::vector<uint32_t> args; } gaps[] = {
            {11, "TakeOwnership", {out_g, 0, 0}}, {12, "ReleaseOwnership", {out_g}}, {13, "GetGammaControlCapabilities", {out_g, 0}}, {14, "SetGammaControl", {out_g, 0}},
            {15, "GetGammaControl", {out_g, 0}}, {16, "SetDisplaySurface", {out_g, 0}}, {17, "GetDisplaySurfaceData", {out_g, 0}}, {18, "GetFrameStatistics", {out_g, 0}}};
        for (const auto& gap : gaps) {
            g_gaps.clear(); r = 0;
            const auto& m = e.host.com.by_name("IDXGIOutput").methods.at(gap.slot);
            EXPECT(m.argc == gap.args.size(), "IDXGIOutput::%s argc %u", gap.name, m.argc);
            e.cpu.reg[x86::ESP] = Env::STACK + 0x800; for (size_t i = 0; i < gap.args.size(); ++i) e.mem.w32(e.cpu.reg[x86::ESP] + 4 + 4 * uint32_t(i), gap.args[i]);
            r = m.fn(e.host.com.by_guest(out_g), e.cpu); HR(r, x86::D3D11_GAP_HRESULT);
            EXPECT(g_gaps.size() == 1 && g_gaps[0] == F("x86 D3D11 gap: IDXGIOutput::%s", gap.name), "IDXGIOutput::%s gap line %s", gap.name, g_gaps.empty() ? "(none)" : g_gaps[0].c_str());
        }
    }

    // ---- IDXGIDevice / IDXGIDevice1: GetAdapter (7), CreateSurface (8, gap), QueryResourceResidency (9), GPU thread priority (10, 11), frame latency (12, 13)
    for (const char* name : {"IDXGIDevice", "IDXGIDevice1"}) {
        const bool one = std::strcmp(name, "IDXGIDevice1") == 0;
        Fake* host = one ? dx1 : dx; const uint32_t g = one ? dx1_g : dx_g;
        const int refs = ad->refs;
        e.mem.w32(out, 0x1234); r = e.call(name, 7, {g, out}); HR(r, S_OK); LOG(F("DeviceGetAdapter id=%d", host->id));
        EXPECT(iface_at(out) == "IDXGIAdapter" && e.mem.r32(out) == ad_g && ad->refs == refs, "%s::GetAdapter: %s host refs %d->%d", name, iface_at(out).c_str(), refs, ad->refs);
        r = e.call(name, 7, {g, 0}); HR(r, E_POINTER); LOG();
        g_hr = HRESULT(UNSUPPORTED); e.mem.w32(out, 0x1234); r = e.call(name, 7, {g, out}); HR(r, UNSUPPORTED); LOG(F("DeviceGetAdapter id=%d", host->id)); EXPECT(e.mem.r32(out) == 0, "a failed GetAdapter leaves a null out");
        EXPECT(faults([&] { e.call(name, 7, {g, 0xDEAD0000u}); }), "%s: a bad out pointer faults", name); LOG(F("DeviceGetAdapter id=%d", host->id));
        EXPECT(ad->refs == refs, "%s: the faulted adapter is released (refs %d->%d)", name, refs, ad->refs);
        g_gaps.clear(); r = e.call(name, 8, {g, 0, 0, 0, 0, 0}); HR(r, x86::D3D11_GAP_HRESULT);
        EXPECT(g_gaps.size() == 1 && g_gaps[0] == F("x86 D3D11 gap: %s::CreateSurface", name), "%s CreateSurface gap line", name);

        // QueryResourceResidency {this, resources**, status*, count}: buffers and textures cross, anything else is refused
        const uint32_t arr = e.words({bufx_g, texx_g}), status = filled(16);
        r = e.call(name, 9, {g, arr, status, 2}); HR(r, S_OK); LOG(F("QueryResourceResidency id=%d n=2 r0=%d r1=%d", host->id, bufx->id, texx->id));
        EXPECT(e.mem.r32(status) == 1 && e.mem.r32(status + 4) == 2 && all_bytes(status + 8, 8, 0xEE), "residency statuses %u %u", e.mem.r32(status), e.mem.r32(status + 4));
        r = e.call(name, 9, {g, 0, 0, 0}); HR(r, S_OK); LOG(F("QueryResourceResidency id=%d n=0 r0=0 r1=0", host->id));
        r = e.call(name, 9, {g, arr, status, 0x10001}); HR(r, E_INVALIDARG); LOG();
        r = e.call(name, 9, {g, 0, status, 2}); HR(r, E_POINTER); r = e.call(name, 9, {g, arr, 0, 2}); HR(r, E_POINTER); LOG();
        r = e.call(name, 9, {g, e.words({bufx_g, 0}), status, 2}); HR(r, E_INVALIDARG); LOG();
        r = e.call(name, 9, {g, e.words({bufx_g, out_g}), status, 2}); HR(r, E_INVALIDARG); LOG();   // an output is not a resource
        EXPECT(faults([&] { e.call(name, 9, {g, e.words({bufx_g, 0x12345678u}), status, 2}); }), "a foreign resource pointer is a named fault"); LOG();
        const uint32_t keep = filled(16); g_hr = HRESULT(UNSUPPORTED);
        r = e.call(name, 9, {g, arr, keep, 2}); HR(r, UNSUPPORTED); LOG(F("QueryResourceResidency id=%d n=2 r0=%d r1=%d", host->id, bufx->id, texx->id));
        EXPECT(all_bytes(keep, 16, 0xEE), "a failed query writes no statuses");

        // SetGPUThreadPriority / GetGPUThreadPriority: a signed INT
        r = e.call(name, 10, {g, uint32_t(-3)}); HR(r, S_OK); LOG(F("SetGPUThreadPriority id=%d p=-3", host->id));
        const uint32_t pri = filled(4);
        r = e.call(name, 11, {g, pri}); HR(r, S_OK); LOG(F("GetGPUThreadPriority id=%d", host->id)); EXPECT(e.mem.r32(pri) == uint32_t(-3), "priority reads back as -3 (0x%08x)", e.mem.r32(pri));
        r = e.call(name, 11, {g, 0}); HR(r, E_POINTER); LOG();
        e.mem.w32(pri, 0xEEEEEEEEu); g_hr = HRESULT(UNSUPPORTED); r = e.call(name, 11, {g, pri}); HR(r, UNSUPPORTED); LOG(F("GetGPUThreadPriority id=%d", host->id)); EXPECT(e.mem.r32(pri) == 0xEEEEEEEEu, "a failed Get writes nothing");
        g_hr = HRESULT(UNSUPPORTED); r = e.call(name, 10, {g, 1}); HR(r, UNSUPPORTED); LOG(F("SetGPUThreadPriority id=%d p=1", host->id));
    }
    {
        const uint32_t lat = filled(4);
        r = e.call("IDXGIDevice1", 13, {dx1_g, lat}); HR(r, S_OK); LOG(F("GetMaximumFrameLatency id=%d", dx1->id)); EXPECT(e.mem.r32(lat) == 3, "the default frame latency is 3 (%u)", e.mem.r32(lat));
        r = e.call("IDXGIDevice1", 12, {dx1_g, 1}); HR(r, S_OK); LOG(F("SetMaximumFrameLatency id=%d n=1", dx1->id));
        r = e.call("IDXGIDevice1", 13, {dx1_g, lat}); HR(r, S_OK); LOG(F("GetMaximumFrameLatency id=%d", dx1->id)); EXPECT(e.mem.r32(lat) == 1, "the latency reads back (%u)", e.mem.r32(lat));
        r = e.call("IDXGIDevice1", 13, {dx1_g, 0}); HR(r, E_POINTER); LOG();
        e.mem.w32(lat, 0xEEEEEEEEu); g_hr = HRESULT(UNSUPPORTED); r = e.call("IDXGIDevice1", 13, {dx1_g, lat}); HR(r, UNSUPPORTED); LOG(F("GetMaximumFrameLatency id=%d", dx1->id));
        EXPECT(e.mem.r32(lat) == 0xEEEEEEEEu, "a failed Get writes nothing");
        g_hr = HRESULT(UNSUPPORTED); r = e.call("IDXGIDevice1", 12, {dx1_g, 99}); HR(r, UNSUPPORTED); LOG(F("SetMaximumFrameLatency id=%d n=99", dx1->id));
    }

    // ---- IDXGISwapChain links: GetDevice answers the DXGI devices, GetContainingOutput hands out an IDXGIOutput proxy
    {
        Fake* sw = make(vt_swap); sw->contained = out0; sw->parent = fac; const uint32_t sw_g = e.proxy("IDXGISwapChain", sw);
        e.mem.w32(out, 0x1234); r = e.call("IDXGISwapChain", 7, {sw_g, guid_g(I_DXD), out}); HR(r, S_OK); LOG("SwapChain GetDevice iid=IDXGIDevice");
        EXPECT(e.mem.r32(out) == dx_g && iface_at(out) == "IDXGIDevice", "GetDevice(IDXGIDevice): %s", iface_at(out).c_str());
        e.mem.w32(out, 0x1234); r = e.call("IDXGISwapChain", 7, {sw_g, guid_g(I_DXD1), out}); HR(r, S_OK); LOG("SwapChain GetDevice iid=IDXGIDevice1");
        EXPECT(e.mem.r32(out) == dx1_g && iface_at(out) == "IDXGIDevice1", "GetDevice(IDXGIDevice1): %s", iface_at(out).c_str());
        e.mem.w32(out, 0x1234); r = e.call("IDXGISwapChain", 7, {sw_g, guid_g(I_D3D), out}); HR(r, S_OK); LOG("SwapChain GetDevice iid=ID3D11Device");
        EXPECT(e.mem.r32(out) == dev_g, "GetDevice(ID3D11Device) is still the device proxy");
        e.mem.w32(out, 0x1234); r = e.call("IDXGISwapChain", 7, {sw_g, guid_g(I_UNK), out}); HR(r, S_OK); LOG("SwapChain GetDevice iid=ID3D11Device");
        EXPECT(e.mem.r32(out) == dev_g, "GetDevice(IUnknown) is the device proxy");
        e.mem.w32(out, 0x1234); r = e.call("IDXGISwapChain", 7, {sw_g, guid_g(I_FAC), out}); HR(r, E_NOINTERFACE); LOG(); EXPECT(e.mem.r32(out) == 0, "a factory is not the chain's device");
        // GetParent is the shared IDXGIObject one
        e.mem.w32(out, 0x1234); r = e.call("IDXGISwapChain", 6, {sw_g, guid_g(I_FAC1), out}); HR(r, S_OK); LOG(F("GetParent id=%d iid=IDXGIFactory1", sw->id));
        EXPECT(e.mem.r32(out) == fac1_g, "IDXGISwapChain::GetParent(IDXGIFactory1)");
        e.mem.w32(out, 0x1234); r = e.call("IDXGISwapChain", 6, {sw_g, guid_g(I_AD), out}); HR(r, E_NOINTERFACE); LOG(F("GetParent id=%d iid=IDXGIAdapter", sw->id)); EXPECT(e.mem.r32(out) == 0, "a chain's parent is not an adapter");
        // GetContainingOutput {this, out}
        const int refs = out0->refs;
        e.mem.w32(out, 0x1234); r = e.call("IDXGISwapChain", 15, {sw_g, out}); HR(r, S_OK); LOG(F("GetContainingOutput id=%d", sw->id));
        EXPECT(iface_at(out) == "IDXGIOutput" && e.mem.r32(out) == out_g && out0->refs == refs, "GetContainingOutput: %s host refs %d->%d", iface_at(out).c_str(), refs, out0->refs);
        r = e.call("IDXGISwapChain", 15, {sw_g, 0}); HR(r, E_POINTER); LOG();
        g_hr = HRESULT(UNSUPPORTED); e.mem.w32(out, 0x1234); r = e.call("IDXGISwapChain", 15, {sw_g, out}); HR(r, UNSUPPORTED); LOG(F("GetContainingOutput id=%d", sw->id)); EXPECT(e.mem.r32(out) == 0, "a failed lookup leaves a null out");
        EXPECT(faults([&] { e.call("IDXGISwapChain", 15, {sw_g, 0xDEAD0000u}); }), "a bad out pointer faults"); LOG(F("GetContainingOutput id=%d", sw->id));
        EXPECT(out0->refs == refs, "the faulted output is released (refs %d->%d)", refs, out0->refs);
        // SetFullscreenState with the proxy of the output the chain reported
        r = e.call("IDXGISwapChain", 10, {sw_g, 1, out_g}); HR(r, S_OK); LOG(F("SetFullscreenState fs=1 target=%d", out0->id));
    }

    // ---- D3D11CreateDevice / D3D11CreateDeviceAndSwapChain with an explicit adapter (D3D_DRIVER_TYPE_UNKNOWN)
    {
        e.host.d3d11_create = [&](x86::D3D11CreateArgs& a) -> uint32_t {
            LOGF("d3d11_create adapter=%d driver=%u chain=%s", idof(a.adapter), a.driver, a.swapchain_desc ? "yes" : "no");
            HRESULT hr = take_hr(); if (FAILED(hr)) return uint32_t(hr);
            a.device = make(vt_dev); a.context = make(vt_ctx); a.feature_level = 0xB000;
            if (a.swapchain_desc) a.swapchain = make(vt_swap);
            return uint32_t(hr);
        };
        const uint32_t dev_out = filled(4), ctx_out = filled(4), lvl_out = filled(4), sw_out = filled(4);
        for (uint32_t adapter : {ad_g, ad1_g, ad0_g}) {
            const Fake* want = adapter == ad0_g ? ad0 : ad;
            r = export_call("d3d11.dll", "D3D11CreateDevice", {adapter, 0, 0, 0, 0, 0, 7, dev_out, lvl_out, ctx_out}); HR(r, S_OK);
            LOG(F("d3d11_create adapter=%d driver=0 chain=no", want->id));
            EXPECT(iface_at(dev_out) == "ID3D11Device" && iface_at(ctx_out) == "ID3D11DeviceContext" && e.mem.r32(lvl_out) == 0xB000, "device %s context %s level 0x%x", iface_at(dev_out).c_str(), iface_at(ctx_out).c_str(), e.mem.r32(lvl_out));
        }
        r = export_call("d3d11.dll", "D3D11CreateDevice", {0, 1, 0, 0, 0, 0, 7, dev_out, lvl_out, ctx_out}); HR(r, S_OK); LOG("d3d11_create adapter=0 driver=1 chain=no");   // the default adapter still works
        // a proxy that is not an adapter is refused with every output zeroed, and nothing is created
        e.mem.w32(dev_out, 0x1234); e.mem.w32(ctx_out, 0x1234);
        r = export_call("d3d11.dll", "D3D11CreateDevice", {bufx_g, 0, 0, 0, 0, 0, 7, dev_out, lvl_out, ctx_out}); HR(r, E_INVALIDARG); LOG();
        EXPECT(e.mem.r32(dev_out) == 0 && e.mem.r32(ctx_out) == 0, "a refused adapter zeroes the outputs");
        r = export_call("d3d11.dll", "D3D11CreateDevice", {out_g, 0, 0, 0, 0, 0, 7, dev_out, lvl_out, ctx_out}); HR(r, E_INVALIDARG); LOG();   // an output is not an adapter
        EXPECT(faults([&] { export_call("d3d11.dll", "D3D11CreateDevice", {0x12345678u, 0, 0, 0, 0, 0, 7, dev_out, lvl_out, ctx_out}); }), "a foreign adapter pointer is a named fault"); LOG();
        g_hr = HRESULT(UNSUPPORTED); r = export_call("d3d11.dll", "D3D11CreateDevice", {ad_g, 0, 0, 0, 0, 0, 7, dev_out, lvl_out, ctx_out}); HR(r, UNSUPPORTED);
        LOG(F("d3d11_create adapter=%d driver=0 chain=no", ad->id)); EXPECT(e.mem.r32(dev_out) == 0 && e.mem.r32(ctx_out) == 0, "a failed create leaves null outputs");
        // the chain variant: {adapter, driver, software, flags, levels*, count, sdk, desc*, ppSwapChain, ppDevice, pLevel, ppContext}
        r = export_call("d3d11.dll", "D3D11CreateDeviceAndSwapChain", {ad1_g, 0, 0, 0, 0, 0, 7, desc_g, sw_out, dev_out, lvl_out, ctx_out}); HR(r, S_OK);
        LOG(F("d3d11_create adapter=%d driver=0 chain=yes", ad->id));
        EXPECT(iface_at(sw_out) == "IDXGISwapChain" && e.host.com.by_guest(e.mem.r32(sw_out)).d3d9_focus_window == 0x1000, "the chain proxy keeps the guest window token");
        r = export_call("d3d11.dll", "D3D11CreateDeviceAndSwapChain", {bufx_g, 0, 0, 0, 0, 0, 7, desc_g, sw_out, dev_out, lvl_out, ctx_out}); HR(r, E_INVALIDARG); LOG();
        EXPECT(e.mem.r32(sw_out) == 0 && e.mem.r32(dev_out) == 0 && e.mem.r32(ctx_out) == 0, "a refused adapter zeroes the chain variant's outputs too");
    }

    // ---- the canonical 32-bit D3D11 startup: device -> IDXGIDevice -> adapter -> factory -> swap chain
    {
        e.host.d3d11_create = nullptr;
        const uint32_t a_out = e.alloc(4), f_out = e.alloc(4), d_out = e.alloc(4), c_out = e.alloc(4);
        r = e.call("ID3D11Device", 0, {dev_g, guid_g(I_DXD), d_out}); HR(r, S_OK); LOG(F("QueryInterface id=%d iid=IDXGIDevice", dev->id));
        const uint32_t dxgi = e.mem.r32(d_out); EXPECT(dxgi == dx_g, "the device's IDXGIDevice");
        r = e.call("IDXGIDevice", 7, {dxgi, a_out}); HR(r, S_OK); LOG(F("DeviceGetAdapter id=%d", dx->id));
        const uint32_t adapter = e.mem.r32(a_out); EXPECT(iface_at(a_out) == "IDXGIAdapter", "GetAdapter: %s", iface_at(a_out).c_str());
        r = e.call("IDXGIAdapter", 6, {adapter, guid_g(I_FAC), f_out}); HR(r, S_OK); LOG(F("GetParent id=%d iid=IDXGIFactory", ad->id));
        const uint32_t factory = e.mem.r32(f_out); EXPECT(iface_at(f_out) == "IDXGIFactory", "GetParent: %s", iface_at(f_out).c_str());
        r = e.call("IDXGIFactory", 10, {factory, dev_g, desc_g, c_out}); HR(r, S_OK); LOG(chain_for(dev));
        const uint32_t chain = e.mem.r32(c_out); EXPECT(iface_at(c_out) == "IDXGISwapChain" && e.host.com.by_guest(chain).d3d9_focus_window == 0x1000, "CreateSwapChain: %s", iface_at(c_out).c_str());
        const Fake* made = g_chain;
        r = e.call("IDXGISwapChain", 6, {chain, guid_g(I_FAC), f_out}); HR(r, S_OK); LOG(F("GetParent id=%d iid=IDXGIFactory", made->id)); EXPECT(e.mem.r32(f_out) == factory, "the chain's factory is the one that made it");
    }

    // ---- no host reference survives the proxies: destroying the space returns every fake to the test's own reference
    e.host.com.destroy_all();
    for (const Fake* f : {fac, fac0, ad, ad2, ad0, out0, dev, dx, dx1, bufx, texx})
        EXPECT(f->refs == 1, "fake %d leaked a host reference (refs %d)", f->id, f->refs);
    LOG();
}

int main() {
    // PE32 guest layouts: every field the marshallers copy is a DWORD, so these
    // host sizes equal the 32-bit ones. DXGI_SWAP_CHAIN_DESC is read field by
    // field (15 DWORDs = 60 bytes), built from these components.
    static_assert(sizeof(DXGI_MODE_DESC) == 28, "DXGI_MODE_DESC is seven DWORDs");
    static_assert(sizeof(DXGI_SAMPLE_DESC) == 8, "DXGI_SAMPLE_DESC is two DWORDs");
    static_assert(sizeof(D3D11_BUFFER_DESC) == 24, "D3D11_BUFFER_DESC is six DWORDs");
    static_assert(sizeof(D3D11_TEXTURE2D_DESC) == 44, "D3D11_TEXTURE2D_DESC is eleven DWORDs");
    static_assert(sizeof(D3D11_VIEWPORT) == 24, "D3D11_VIEWPORT is six floats");
    static_assert(sizeof(D3D11_SAMPLER_DESC) == 52, "D3D11_SAMPLER_DESC is pointer-free");
    static_assert(sizeof(RECT) == 16, "RECT is four LONGs");
    static_assert(sizeof(D3D11_DEPTH_STENCIL_VIEW_DESC) == 24, "D3D11_DEPTH_STENCIL_VIEW_DESC is six DWORDs");
    static_assert(sizeof(D3D11_QUERY_DESC) == 8, "D3D11_QUERY_DESC is two DWORDs");
    static_assert(sizeof(D3D11_BOX) == 24, "D3D11_BOX is six UINTs");
    static_assert(sizeof(D3D11_TEXTURE1D_DESC) == 32, "D3D11_TEXTURE1D_DESC is eight DWORDs");
    static_assert(sizeof(D3D11_TEXTURE3D_DESC) == 36, "D3D11_TEXTURE3D_DESC is nine DWORDs");
    static_assert(sizeof(D3D11_UNORDERED_ACCESS_VIEW_DESC) == 20, "D3D11_UNORDERED_ACCESS_VIEW_DESC is five DWORDs");
    // DXGI_ADAPTER_DESC(1) and DXGI_OUTPUT_DESC hold SIZE_T / HMONITOR members, so the 64-bit host structs are wider than the guest's:
    // the bridge writes the PE32 layouts field by field at these sizes (x86-d3d11-slots.cpp proves the i686 offsets).
    static_assert(x86::kDxgiAdapterDescSize == 256 + 7 * 4 + 8 && x86::kDxgiAdapterDesc1Size == x86::kDxgiAdapterDescSize + 4, "PE32 adapter descriptors are 292 and 296 bytes");
    static_assert(x86::kDxgiOutputDescSize == 64 + 16 + 3 * 4, "the PE32 output descriptor is 92 bytes");
    static_assert(sizeof(DXGI_ADAPTER_DESC) > x86::kDxgiAdapterDescSize && sizeof(DXGI_OUTPUT_DESC) > x86::kDxgiOutputDescSize, "the 64-bit host structs are wider, so they cannot be copied whole");
    static_assert(sizeof(DXGI_RESIDENCY) == 4 && sizeof(LUID) == 8, "DXGI_RESIDENCY is a DWORD and LUID is {DWORD, LONG}");

    x86::Host host;
    x86::register_d3d11_com(host.com, host);
    x86::Registry registry;
    x86::register_d3d11(registry, host);

    bool ok = audit_iface(host.com, "IDXGISwapChain", x86::kD3D11SwapChainNames, x86::kD3D11SwapChainArgc)
        && audit_iface(host.com, "ID3D11Device", x86::kD3D11DeviceNames, x86::kD3D11DeviceArgc)
        && audit_iface(host.com, "ID3D11DeviceContext", x86::kD3D11ContextNames, x86::kD3D11ContextArgc)
        && audit_iface(host.com, "ID3D11Texture2D", x86::kD3D11ResourceNames, x86::kD3D11ResourceArgc)
        && audit_iface(host.com, "ID3D11Buffer", x86::kD3D11ResourceNames, x86::kD3D11ResourceArgc)
        && audit_iface(host.com, "ID3D11RenderTargetView", x86::kD3D11ViewNames, x86::kD3D11ViewArgc)
        && audit_iface(host.com, "ID3D11ShaderResourceView", x86::kD3D11ViewNames, x86::kD3D11ViewArgc)
        && audit_iface(host.com, "ID3D11DepthStencilView", x86::kD3D11ViewNames, x86::kD3D11ViewArgc)
        && audit_iface(host.com, "ID3D11Query", x86::kD3D11QueryNames, x86::kD3D11QueryArgc)
        && audit_iface(host.com, "ID3D11VertexShader", x86::kD3D11ChildNames, x86::kD3D11ChildArgc)
        && audit_iface(host.com, "ID3D11PixelShader", x86::kD3D11ChildNames, x86::kD3D11ChildArgc)
        && audit_iface(host.com, "ID3D11HullShader", x86::kD3D11ChildNames, x86::kD3D11ChildArgc)
        && audit_iface(host.com, "ID3D11DomainShader", x86::kD3D11ChildNames, x86::kD3D11ChildArgc)
        && audit_iface(host.com, "ID3D11InputLayout", x86::kD3D11ChildNames, x86::kD3D11ChildArgc)
        && audit_iface(host.com, "ID3D11BlendState", x86::kD3D11StateNames, x86::kD3D11StateArgc)
        && audit_iface(host.com, "ID3D11RasterizerState", x86::kD3D11StateNames, x86::kD3D11StateArgc)
        && audit_iface(host.com, "ID3D11DepthStencilState", x86::kD3D11StateNames, x86::kD3D11StateArgc)
        && audit_iface(host.com, "ID3D11SamplerState", x86::kD3D11StateNames, x86::kD3D11StateArgc)
        && audit_iface(host.com, "ID3D11Texture1D", x86::kD3D11ResourceNames, x86::kD3D11ResourceArgc)
        && audit_iface(host.com, "ID3D11Texture3D", x86::kD3D11ResourceNames, x86::kD3D11ResourceArgc)
        && audit_iface(host.com, "ID3D11UnorderedAccessView", x86::kD3D11ViewNames, x86::kD3D11ViewArgc)
        && audit_iface(host.com, "ID3D11GeometryShader", x86::kD3D11ChildNames, x86::kD3D11ChildArgc)
        && audit_iface(host.com, "ID3D11ComputeShader", x86::kD3D11ChildNames, x86::kD3D11ChildArgc)
        && audit_iface(host.com, "ID3D11CommandList", x86::kD3D11CommandListNames, x86::kD3D11CommandListArgc)
        && audit_iface(host.com, "IDXGIFactory", x86::kDxgiFactoryNames, x86::kDxgiFactoryArgc)
        && audit_iface(host.com, "IDXGIFactory1", x86::kDxgiFactory1Names, x86::kDxgiFactory1Argc)
        && audit_iface(host.com, "IDXGIAdapter", x86::kDxgiAdapterNames, x86::kDxgiAdapterArgc)
        && audit_iface(host.com, "IDXGIAdapter1", x86::kDxgiAdapter1Names, x86::kDxgiAdapter1Argc)
        && audit_iface(host.com, "IDXGIOutput", x86::kDxgiOutputNames, x86::kDxgiOutputArgc)
        && audit_iface(host.com, "IDXGIDevice", x86::kDxgiDeviceNames, x86::kDxgiDeviceArgc)
        && audit_iface(host.com, "IDXGIDevice1", x86::kDxgiDevice1Names, x86::kDxgiDevice1Argc);
    ok = ok
        && named("ID3D11Device", x86::kD3D11DeviceNames, 27, "CreateDeferredContext")
        && named("ID3D11DeviceContext", x86::kD3D11ContextNames, 51, "ClearUnorderedAccessViewUint")
        && named("ID3D11DeviceContext", x86::kD3D11ContextNames, 52, "ClearUnorderedAccessViewFloat")
        && named("ID3D11DeviceContext", x86::kD3D11ContextNames, 58, "ExecuteCommandList")
        && named("ID3D11DeviceContext", x86::kD3D11ContextNames, 81, "GSGetConstantBuffers")
        && named("ID3D11DeviceContext", x86::kD3D11ContextNames, 82, "GSGetShader")
        && named("ID3D11DeviceContext", x86::kD3D11ContextNames, 87, "GSGetShaderResources")
        && named("ID3D11DeviceContext", x86::kD3D11ContextNames, 88, "GSGetSamplers")
        && named("ID3D11DeviceContext", x86::kD3D11ContextNames, 105, "CSGetShaderResources")
        && named("ID3D11DeviceContext", x86::kD3D11ContextNames, 106, "CSGetUnorderedAccessViews")
        && named("ID3D11DeviceContext", x86::kD3D11ContextNames, 107, "CSGetShader")
        && named("ID3D11DeviceContext", x86::kD3D11ContextNames, 108, "CSGetSamplers")
        && named("ID3D11DeviceContext", x86::kD3D11ContextNames, 109, "CSGetConstantBuffers")
        && named("ID3D11CommandList", x86::kD3D11CommandListNames, 3, "GetDevice")
        && named("ID3D11CommandList", x86::kD3D11CommandListNames, 7, "GetContextFlags")
        && named("IDXGISwapChain", x86::kD3D11SwapChainNames, 8, "Present")
        && named("IDXGISwapChain", x86::kD3D11SwapChainNames, 9, "GetBuffer")
        && named("IDXGISwapChain", x86::kD3D11SwapChainNames, 12, "GetDesc")
        && named("IDXGISwapChain", x86::kD3D11SwapChainNames, 13, "ResizeBuffers")
        && named("ID3D11Device", x86::kD3D11DeviceNames, 3, "CreateBuffer")
        && named("ID3D11Device", x86::kD3D11DeviceNames, 12, "CreateVertexShader")
        && named("ID3D11Device", x86::kD3D11DeviceNames, 29, "CheckFormatSupport")
        && named("ID3D11Device", x86::kD3D11DeviceNames, 37, "GetFeatureLevel")
        && named("ID3D11DeviceContext", x86::kD3D11ContextNames, 14, "Map")
        && named("ID3D11DeviceContext", x86::kD3D11ContextNames, 15, "Unmap")
        && named("ID3D11DeviceContext", x86::kD3D11ContextNames, 33, "OMSetRenderTargets")
        && named("ID3D11DeviceContext", x86::kD3D11ContextNames, 48, "UpdateSubresource")
        && named("ID3D11DeviceContext", x86::kD3D11ContextNames, 50, "ClearRenderTargetView")
        && named("ID3D11DeviceContext", x86::kD3D11ContextNames, 114, "FinishCommandList")
        && named("IDXGISwapChain", x86::kD3D11SwapChainNames, 10, "SetFullscreenState")
        && named("IDXGISwapChain", x86::kD3D11SwapChainNames, 11, "GetFullscreenState")
        && named("IDXGISwapChain", x86::kD3D11SwapChainNames, 14, "ResizeTarget")
        && named("ID3D11Device", x86::kD3D11DeviceNames, 10, "CreateDepthStencilView")
        && named("ID3D11Device", x86::kD3D11DeviceNames, 24, "CreateQuery")
        && named("ID3D11Device", x86::kD3D11DeviceNames, 30, "CheckMultisampleQualityLevels")
        && named("ID3D11Device", x86::kD3D11DeviceNames, 38, "GetCreationFlags")
        && named("ID3D11Device", x86::kD3D11DeviceNames, 39, "GetDeviceRemovedReason")
        && named("ID3D11DeviceContext", x86::kD3D11ContextNames, 20, "DrawIndexedInstanced")
        && named("ID3D11DeviceContext", x86::kD3D11ContextNames, 21, "DrawInstanced")
        && named("ID3D11DeviceContext", x86::kD3D11ContextNames, 25, "VSSetShaderResources")
        && named("ID3D11DeviceContext", x86::kD3D11ContextNames, 26, "VSSetSamplers")
        && named("ID3D11DeviceContext", x86::kD3D11ContextNames, 27, "Begin")
        && named("ID3D11DeviceContext", x86::kD3D11ContextNames, 28, "End")
        && named("ID3D11DeviceContext", x86::kD3D11ContextNames, 29, "GetData")
        && named("ID3D11DeviceContext", x86::kD3D11ContextNames, 46, "CopySubresourceRegion")
        && named("ID3D11DeviceContext", x86::kD3D11ContextNames, 47, "CopyResource")
        && named("ID3D11DeviceContext", x86::kD3D11ContextNames, 53, "ClearDepthStencilView")
        && named("ID3D11DeviceContext", x86::kD3D11ContextNames, 54, "GenerateMips")
        && named("ID3D11DeviceContext", x86::kD3D11ContextNames, 57, "ResolveSubresource")
        && named("ID3D11DeviceContext", x86::kD3D11ContextNames, 110, "ClearState")
        && named("ID3D11DeviceContext", x86::kD3D11ContextNames, 111, "Flush")
        && named("ID3D11Buffer", x86::kD3D11ResourceNames, 7, "GetType")
        && named("ID3D11Texture2D", x86::kD3D11ResourceNames, 10, "GetDesc")
        && named("ID3D11Query", x86::kD3D11QueryNames, 7, "GetDataSize")
        && named("ID3D11Query", x86::kD3D11QueryNames, 8, "GetDesc")
        && named("IDXGISwapChain", x86::kD3D11SwapChainNames, 7, "GetDevice")
        && named("ID3D11Device", x86::kD3D11DeviceNames, 4, "CreateTexture1D")
        && named("ID3D11Device", x86::kD3D11DeviceNames, 6, "CreateTexture3D")
        && named("ID3D11Device", x86::kD3D11DeviceNames, 8, "CreateUnorderedAccessView")
        && named("ID3D11Device", x86::kD3D11DeviceNames, 13, "CreateGeometryShader")
        && named("ID3D11Device", x86::kD3D11DeviceNames, 18, "CreateComputeShader")
        && named("ID3D11Device", x86::kD3D11DeviceNames, 33, "CheckFeatureSupport")
        && named("ID3D11DeviceContext", x86::kD3D11ContextNames, 3, "GetDevice")
        && named("ID3D11DeviceContext", x86::kD3D11ContextNames, 22, "GSSetConstantBuffers")
        && named("ID3D11DeviceContext", x86::kD3D11ContextNames, 23, "GSSetShader")
        && named("ID3D11DeviceContext", x86::kD3D11ContextNames, 31, "GSSetShaderResources")
        && named("ID3D11DeviceContext", x86::kD3D11ContextNames, 32, "GSSetSamplers")
        && named("ID3D11DeviceContext", x86::kD3D11ContextNames, 34, "OMSetRenderTargetsAndUnorderedAccessViews")
        && named("ID3D11DeviceContext", x86::kD3D11ContextNames, 39, "DrawIndexedInstancedIndirect")
        && named("ID3D11DeviceContext", x86::kD3D11ContextNames, 40, "DrawInstancedIndirect")
        && named("ID3D11DeviceContext", x86::kD3D11ContextNames, 41, "Dispatch")
        && named("ID3D11DeviceContext", x86::kD3D11ContextNames, 42, "DispatchIndirect")
        && named("ID3D11DeviceContext", x86::kD3D11ContextNames, 67, "CSSetShaderResources")
        && named("ID3D11DeviceContext", x86::kD3D11ContextNames, 68, "CSSetUnorderedAccessViews")
        && named("ID3D11DeviceContext", x86::kD3D11ContextNames, 69, "CSSetShader")
        && named("ID3D11DeviceContext", x86::kD3D11ContextNames, 70, "CSSetSamplers")
        && named("ID3D11DeviceContext", x86::kD3D11ContextNames, 71, "CSSetConstantBuffers")
        && named("ID3D11DeviceContext", x86::kD3D11ContextNames, 78, "IAGetInputLayout")
        && named("ID3D11DeviceContext", x86::kD3D11ContextNames, 80, "IAGetIndexBuffer")
        && named("ID3D11DeviceContext", x86::kD3D11ContextNames, 83, "IAGetPrimitiveTopology")
        && named("ID3D11DeviceContext", x86::kD3D11ContextNames, 89, "OMGetRenderTargets")
        && named("ID3D11DeviceContext", x86::kD3D11ContextNames, 91, "OMGetBlendState")
        && named("ID3D11DeviceContext", x86::kD3D11ContextNames, 92, "OMGetDepthStencilState")
        && named("ID3D11DeviceContext", x86::kD3D11ContextNames, 94, "RSGetState")
        && named("ID3D11DeviceContext", x86::kD3D11ContextNames, 95, "RSGetViewports")
        && named("ID3D11DeviceContext", x86::kD3D11ContextNames, 96, "RSGetScissorRects")
        && named("ID3D11DeviceContext", x86::kD3D11ContextNames, 112, "GetType")
        && named("ID3D11DeviceContext", x86::kD3D11ContextNames, 113, "GetContextFlags")
        && named("ID3D11Texture1D", x86::kD3D11ResourceNames, 10, "GetDesc")
        && named("ID3D11Texture3D", x86::kD3D11ResourceNames, 10, "GetDesc")
        && named("ID3D11RenderTargetView", x86::kD3D11ViewNames, 7, "GetResource")
        && named("ID3D11UnorderedAccessView", x86::kD3D11ViewNames, 8, "GetDesc")
        && named("ID3D11BlendState", x86::kD3D11StateNames, 7, "GetDesc")
        && named("ID3D11GeometryShader", x86::kD3D11ChildNames, 3, "GetDevice")
        // Phase 5
        && named("IDXGISwapChain", x86::kD3D11SwapChainNames, 3, "SetPrivateData")
        && named("IDXGISwapChain", x86::kD3D11SwapChainNames, 5, "GetPrivateData")
        && named("ID3D11Device", x86::kD3D11DeviceNames, 14, "CreateGeometryShaderWithStreamOutput")
        && named("ID3D11Device", x86::kD3D11DeviceNames, 16, "CreateHullShader")
        && named("ID3D11Device", x86::kD3D11DeviceNames, 17, "CreateDomainShader")
        && named("ID3D11Device", x86::kD3D11DeviceNames, 34, "GetPrivateData")
        && named("ID3D11Device", x86::kD3D11DeviceNames, 35, "SetPrivateData")
        && named("ID3D11Device", x86::kD3D11DeviceNames, 41, "SetExceptionMode")
        && named("ID3D11Device", x86::kD3D11DeviceNames, 42, "GetExceptionMode")
        && named("ID3D11HullShader", x86::kD3D11ChildNames, 3, "GetDevice")
        && named("ID3D11DomainShader", x86::kD3D11ChildNames, 4, "GetPrivateData")
        && named("ID3D11DeviceContext", x86::kD3D11ContextNames, 37, "SOSetTargets")
        && named("ID3D11DeviceContext", x86::kD3D11ContextNames, 38, "DrawAuto")
        && named("ID3D11DeviceContext", x86::kD3D11ContextNames, 49, "CopyStructureCount")
        && named("ID3D11DeviceContext", x86::kD3D11ContextNames, 55, "SetResourceMinLOD")
        && named("ID3D11DeviceContext", x86::kD3D11ContextNames, 56, "GetResourceMinLOD")
        && named("ID3D11DeviceContext", x86::kD3D11ContextNames, 59, "HSSetShaderResources")
        && named("ID3D11DeviceContext", x86::kD3D11ContextNames, 60, "HSSetShader")
        && named("ID3D11DeviceContext", x86::kD3D11ContextNames, 64, "DSSetShader")
        && named("ID3D11DeviceContext", x86::kD3D11ContextNames, 72, "VSGetConstantBuffers")
        && named("ID3D11DeviceContext", x86::kD3D11ContextNames, 73, "PSGetShaderResources")
        && named("ID3D11DeviceContext", x86::kD3D11ContextNames, 74, "PSGetShader")
        && named("ID3D11DeviceContext", x86::kD3D11ContextNames, 75, "PSGetSamplers")
        && named("ID3D11DeviceContext", x86::kD3D11ContextNames, 76, "VSGetShader")
        && named("ID3D11DeviceContext", x86::kD3D11ContextNames, 77, "PSGetConstantBuffers")
        && named("ID3D11DeviceContext", x86::kD3D11ContextNames, 79, "IAGetVertexBuffers")
        && named("ID3D11DeviceContext", x86::kD3D11ContextNames, 84, "VSGetShaderResources")
        && named("ID3D11DeviceContext", x86::kD3D11ContextNames, 85, "VSGetSamplers")
        && named("ID3D11DeviceContext", x86::kD3D11ContextNames, 90, "OMGetRenderTargetsAndUnorderedAccessViews")
        && named("ID3D11DeviceContext", x86::kD3D11ContextNames, 93, "SOGetTargets")
        && named("ID3D11DeviceContext", x86::kD3D11ContextNames, 97, "HSGetShaderResources")
        && named("ID3D11DeviceContext", x86::kD3D11ContextNames, 98, "HSGetShader")
        && named("ID3D11DeviceContext", x86::kD3D11ContextNames, 102, "DSGetShader")
        && named("ID3D11DeviceContext", x86::kD3D11ContextNames, 104, "DSGetConstantBuffers")
        // Phase 6
        && named("IDXGISwapChain", x86::kD3D11SwapChainNames, 6, "GetParent")
        && named("IDXGISwapChain", x86::kD3D11SwapChainNames, 15, "GetContainingOutput")
        && named("IDXGIFactory", x86::kDxgiFactoryNames, 6, "GetParent")
        && named("IDXGIFactory", x86::kDxgiFactoryNames, 7, "EnumAdapters")
        && named("IDXGIFactory", x86::kDxgiFactoryNames, 8, "MakeWindowAssociation")
        && named("IDXGIFactory", x86::kDxgiFactoryNames, 9, "GetWindowAssociation")
        && named("IDXGIFactory", x86::kDxgiFactoryNames, 10, "CreateSwapChain")
        && named("IDXGIFactory", x86::kDxgiFactoryNames, 11, "CreateSoftwareAdapter")
        && named("IDXGIFactory1", x86::kDxgiFactory1Names, 12, "EnumAdapters1")
        && named("IDXGIFactory1", x86::kDxgiFactory1Names, 13, "IsCurrent")
        && named("IDXGIAdapter", x86::kDxgiAdapterNames, 7, "EnumOutputs")
        && named("IDXGIAdapter", x86::kDxgiAdapterNames, 8, "GetDesc")
        && named("IDXGIAdapter", x86::kDxgiAdapterNames, 9, "CheckInterfaceSupport")
        && named("IDXGIAdapter1", x86::kDxgiAdapter1Names, 10, "GetDesc1")
        && named("IDXGIOutput", x86::kDxgiOutputNames, 7, "GetDesc")
        && named("IDXGIOutput", x86::kDxgiOutputNames, 8, "GetDisplayModeList")
        && named("IDXGIOutput", x86::kDxgiOutputNames, 9, "FindClosestMatchingMode")
        && named("IDXGIOutput", x86::kDxgiOutputNames, 10, "WaitForVBlank")
        && named("IDXGIOutput", x86::kDxgiOutputNames, 18, "GetFrameStatistics")
        && named("IDXGIDevice", x86::kDxgiDeviceNames, 7, "GetAdapter")
        && named("IDXGIDevice", x86::kDxgiDeviceNames, 9, "QueryResourceResidency")
        && named("IDXGIDevice", x86::kDxgiDeviceNames, 10, "SetGPUThreadPriority")
        && named("IDXGIDevice", x86::kDxgiDeviceNames, 11, "GetGPUThreadPriority")
        && named("IDXGIDevice1", x86::kDxgiDevice1Names, 12, "SetMaximumFrameLatency")
        && named("IDXGIDevice1", x86::kDxgiDevice1Names, 13, "GetMaximumFrameLatency");
    if (!ok) return 1;
    test_routes();
    test_phase3();
    test_phase5();
    test_phase6();
    if (failures) { std::fprintf(stderr, "X86-D3D11 FAIL: %d route check(s) failed\n", failures); return 1; }
    std::puts("X86-D3D11 PASS: 31 interfaces match the SDK slot tables, bridged arities match, PE32 struct sizes hold, Phase 2, 3, 4, 5 and 6 routes marshal");
    return 0;
}
