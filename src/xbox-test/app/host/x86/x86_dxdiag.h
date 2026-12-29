// SPDX-License-Identifier: GPL-3.0-or-later
// DxDiag COM stand-in: CLSID_DxDiagProvider through ole32!CoCreateInstance.
//
// The guest gets a real IDxDiagProvider (5 vtable slots) and IDxDiagContainer
// (9 slots) with exact stdcall arity. The tree is fixed and comes from no host
// probe: the root container holds one child, DxDiag_SystemInfo, which reports
// the DirectX 9 version (dwDirectXVersionMajor 9, dwDirectXVersionMinor 0,
// szDirectXVersionLetter "c"). Any other container or property is absent and
// answers E_INVALIDARG. Every host object counts in alive(), so a test can check
// that the last Release frees everything.
#pragma once
#include <atomic>
#include <cstring>
#include <functional>
#include <iterator>
#include <memory>
#include <string_view>
#include "x86com.h"

namespace x86 {
namespace dxdiag {
// {A65B8071-3BFE-4213-9A5B-491DA4461CA7}, CLSID_DxDiagProvider
inline constexpr uint8_t clsid_provider[16] = {0x71,0x80,0x5b,0xa6,0xfe,0x3b,0x13,0x42,0x9a,0x5b,0x49,0x1d,0xa4,0x46,0x1c,0xa7};
// {9C6B4CB0-23F8-49CC-A3ED-45A55000A6D2}, IID_IDxDiagProvider
inline constexpr uint8_t iid_provider[16] = {0xb0,0x4c,0x6b,0x9c,0xf8,0x23,0xcc,0x49,0xa3,0xed,0x45,0xa5,0x50,0x00,0xa6,0xd2};
// {7D0F462F-4064-4862-BC7F-933E5058C10F}, IID_IDxDiagContainer
inline constexpr uint8_t iid_container[16] = {0x2f,0x46,0x0f,0x7d,0x64,0x40,0x62,0x48,0xbc,0x7f,0x93,0x3e,0x50,0x58,0xc1,0x0f};
inline constexpr uint8_t iid_unknown[16] = {0,0,0,0,0,0,0,0,0xc0,0,0,0,0,0,0,0x46};
inline constexpr uint32_t dx9_sdk_version = 111;      // DXDIAG_DX9_SDK_VERSION: the header version Initialize checks
inline constexpr uint32_t init_params_min_size = 16;  // DXDIAG_INIT_PARAMS: dwSize, dwDxDiagHeaderVersion, bAllowWHQLChecks, pReserved
inline constexpr uint32_t e_pointer = 0x80004003u, e_nointerface = 0x80004002u, e_invalidarg = 0x80070057u, e_outofmemory = 0x8007000Eu;
inline constexpr uint32_t class_not_registered = 0x80040154u, no_aggregation = 0x80040110u;
inline constexpr uint32_t co_not_initialized = 0x800401F0u;   // CO_E_NOTINITIALIZED
inline constexpr uint32_t insufficient_buffer = 0x8007007Au;  // DXDIAG_E_INSUFFICIENT_BUFFER
inline constexpr uint16_t vt_ui4 = 19, vt_bstr = 8;

// Live host objects of both interfaces. Each object drops one count when it is deleted.
inline std::atomic<unsigned>& alive() { static std::atomic<unsigned> n; return n; }

struct Provider {
    bool initialized = false;
    Provider() { ++alive(); }
    ~Provider() { --alive(); }
};

// Root holds DxDiag_SystemInfo, and DxDiag_SystemInfo holds the three properties.
enum class Kind : uint8_t { Root, SystemInfo };
struct Container {
    explicit Container(Kind k) : kind(k) { ++alive(); }
    ~Container() { --alive(); }
    Kind kind;
};

inline constexpr std::u16string_view system_info_name = u"DxDiag_SystemInfo";
inline constexpr std::u16string_view prop_names[] = {u"dwDirectXVersionMajor", u"dwDirectXVersionMinor", u"szDirectXVersionLetter"};

inline bool guid_at(Cpu& cpu, uint32_t address, uint8_t* out) {
    if (!address) return false;
    const auto bytes = cpu.mem.read_bytes(address, 16);
    std::memcpy(out, bytes.data(), 16);
    return true;
}
inline bool guid_is(const uint8_t* value, const uint8_t* expected) { return std::memcmp(value, expected, 16) == 0; }

// ASCII case folding: every name here is ASCII.
inline char16_t fold(char16_t ch) { return ch >= u'A' && ch <= u'Z' ? char16_t(ch + 32) : ch; }

// True when the guest string at `address` equals `want` ignoring ASCII case. A null pointer never matches.
inline bool wide_is(Cpu& cpu, uint32_t address, std::u16string_view want) {
    if (!address) return false;
    for (size_t i = 0; i <= want.size(); ++i) {
        const auto ch = char16_t(cpu.mem.r(address + uint32_t(i * 2), 2));
        if (i == want.size()) return ch == 0;
        if (fold(ch) != fold(want[i])) return false;
    }
    return false;
}

// Copies `text` and its NUL into the guest buffer. A buffer too short for both keeps the prefix that fits and
// reports DXDIAG_E_INSUFFICIENT_BUFFER. The caller rejects cch == 0.
inline uint32_t write_wide(Cpu& cpu, uint32_t out, uint32_t cch, std::u16string_view text) {
    const bool fits = cch > text.size();
    const uint32_t count = fits ? uint32_t(text.size()) : cch - 1;
    for (uint32_t i = 0; i < count; ++i) cpu.mem.w(out + i * 2, text[i], 2);
    cpu.mem.w(out + count * 2, 0, 2);
    return fits ? 0 : insufficient_buffer;
}

inline Kind kind_of(const Proxy& p) { return static_cast<const Container*>(p.host)->kind; }
inline uint32_t child_count(Kind kind) { return kind == Kind::Root ? 1u : 0u; }
inline uint32_t prop_count(Kind kind) { return kind == Kind::SystemInfo ? uint32_t(std::size(prop_names)) : 0u; }

// QueryInterface(riid, out). IUnknown and the interface itself both answer with the caller's proxy, which gains a reference.
inline uint32_t query_interface(Proxy& proxy, Cpu& cpu, const uint8_t* own_iid, const char* iface) {
    const uint32_t out = cpu.arg(2);
    if (!out) return e_pointer;
    cpu.mem.w32(out, 0);
    uint8_t iid[16];
    if (!guid_at(cpu, cpu.arg(1), iid)) return e_pointer;
    if (!guid_is(iid, iid_unknown) && !guid_is(iid, own_iid)) return e_nointerface;
    // create() dedupes on (host, iface), so this is the same proxy with one more guest reference.
    cpu.mem.w32(out, proxy.space->create(cpu, iface, proxy.host, [] {}, [] {}));
    return 0;
}

// Each new proxy owns a freshly allocated host object. Ownership moves to the proxy once create() succeeds.
inline uint32_t new_provider(ComSpace& space, Cpu& cpu) {
    auto host = std::make_unique<Provider>();
    Provider* raw = host.get();
    const uint32_t guest = space.create(cpu, "IDxDiagProvider", raw, [] {}, [raw] { delete raw; });
    host.release();  // the proxy deletes it at the last Release
    return guest;
}
inline uint32_t new_container(ComSpace& space, Cpu& cpu, Kind kind) {
    auto host = std::make_unique<Container>(kind);
    Container* raw = host.get();
    const uint32_t guest = space.create(cpu, "IDxDiagContainer", raw, [] {}, [raw] { delete raw; });
    host.release();  // the proxy deletes it at the last Release
    return guest;
}

// Slot order and stack-dword counts (this included) follow IDxDiagProvider and IDxDiagContainer in the DirectX SDK.
// The BSTR for szDirectXVersionLetter comes from `alloc`, the guest heap, so VariantClear and SysFreeString release it.
inline void register_com(ComSpace& space, std::function<uint32_t(uint32_t)> alloc) {
    space.interface_("IDxDiagProvider", 5);
    space.method("IDxDiagProvider", 0, 3, [](Proxy& p, Cpu& c) { return query_interface(p, c, iid_provider, "IDxDiagProvider"); });
    space.method("IDxDiagProvider", 3, 2, [](Proxy& p, Cpu& c) -> uint32_t {  // Initialize(DXDIAG_INIT_PARAMS*)
        const uint32_t params = c.arg(1);
        if (!params) return e_invalidarg;
        if (c.mem.r32(params) < init_params_min_size || c.mem.r32(params + 4) != dx9_sdk_version) return e_invalidarg;
        static_cast<Provider*>(p.host)->initialized = true;
        return 0;
    });
    space.method("IDxDiagProvider", 4, 2, [](Proxy& p, Cpu& c) -> uint32_t {  // GetRootContainer(IDxDiagContainer**)
        const uint32_t out = c.arg(1);
        if (!out) return e_invalidarg;
        c.mem.w32(out, 0);
        if (!static_cast<Provider*>(p.host)->initialized) return co_not_initialized;
        c.mem.w32(out, new_container(*p.space, c, Kind::Root));
        return 0;
    });

    space.interface_("IDxDiagContainer", 9);
    space.method("IDxDiagContainer", 0, 3, [](Proxy& p, Cpu& c) { return query_interface(p, c, iid_container, "IDxDiagContainer"); });
    space.method("IDxDiagContainer", 3, 2, [](Proxy& p, Cpu& c) -> uint32_t {  // GetNumberOfChildContainers(DWORD*)
        if (!c.arg(1)) return e_invalidarg;
        c.mem.w32(c.arg(1), child_count(kind_of(p)));
        return 0;
    });
    space.method("IDxDiagContainer", 4, 4, [](Proxy& p, Cpu& c) -> uint32_t {  // EnumChildContainerNames(DWORD, WCHAR*, DWORD)
        const uint32_t index = c.arg(1), out = c.arg(2), cch = c.arg(3);
        if (!out || !cch || index >= child_count(kind_of(p))) return e_invalidarg;
        return write_wide(c, out, cch, system_info_name);
    });
    space.method("IDxDiagContainer", 5, 3, [](Proxy& p, Cpu& c) -> uint32_t {  // GetChildContainer(WCHAR*, IDxDiagContainer**)
        const uint32_t name = c.arg(1), out = c.arg(2);
        if (!out) return e_invalidarg;
        c.mem.w32(out, 0);
        if (kind_of(p) != Kind::Root || !wide_is(c, name, system_info_name)) return e_invalidarg;
        c.mem.w32(out, new_container(*p.space, c, Kind::SystemInfo));
        return 0;
    });
    space.method("IDxDiagContainer", 6, 2, [](Proxy& p, Cpu& c) -> uint32_t {  // GetNumberOfProps(DWORD*)
        if (!c.arg(1)) return e_invalidarg;
        c.mem.w32(c.arg(1), prop_count(kind_of(p)));
        return 0;
    });
    space.method("IDxDiagContainer", 7, 4, [](Proxy& p, Cpu& c) -> uint32_t {  // EnumPropNames(DWORD, WCHAR*, DWORD)
        const uint32_t index = c.arg(1), out = c.arg(2), cch = c.arg(3);
        if (!out || !cch || index >= prop_count(kind_of(p))) return e_invalidarg;
        return write_wide(c, out, cch, prop_names[index]);
    });
    space.method("IDxDiagContainer", 8, 3, [alloc](Proxy& p, Cpu& c) -> uint32_t {  // GetProp(WCHAR*, VARIANT*)
        const uint32_t name = c.arg(1), var = c.arg(2);
        if (!var) return e_invalidarg;
        for (uint32_t i = 0; i < 16; i += 4) c.mem.w32(var + i, 0);
        if (kind_of(p) != Kind::SystemInfo) return e_invalidarg;
        if (wide_is(c, name, prop_names[0])) { c.mem.w(var, vt_ui4, 2); c.mem.w32(var + 8, 9); return 0; }
        if (wide_is(c, name, prop_names[1])) { c.mem.w(var, vt_ui4, 2); c.mem.w32(var + 8, 0); return 0; }
        if (!wide_is(c, name, prop_names[2])) return e_invalidarg;
        // SysAllocString layout: a byte-length prefix, then the UTF-16 text and its NUL.
        const uint32_t base = alloc(8);
        if (!base) return e_outofmemory;
        c.mem.w32(base, 2);
        c.mem.w(base + 4, u'c', 2);
        c.mem.w(base + 6, 0, 2);
        c.mem.w(var, vt_bstr, 2);
        c.mem.w32(var + 8, base + 4);
        return 0;
    });
}

// CoCreateInstance(rclsid, pUnkOuter, dwClsContext, riid, ppv). Returns class_not_registered for any other class
// so the caller keeps routing.
inline uint32_t cocreate(ComSpace& space, Cpu& cpu) {
    uint8_t clsid[16], iid[16];
    if (!guid_at(cpu, cpu.arg(0), clsid) || !guid_is(clsid, clsid_provider)) return class_not_registered;
    cpu.mem.w32(cpu.arg(4), 0);
    if (cpu.arg(1)) return no_aggregation;
    if (!guid_at(cpu, cpu.arg(3), iid)) return e_pointer;
    if (!guid_is(iid, iid_unknown) && !guid_is(iid, iid_provider)) return e_nointerface;
    const uint32_t guest = new_provider(space, cpu);
    cpu.mem.w32(cpu.arg(4), guest);
    return 0;
}
}  // namespace dxdiag
}  // namespace x86
