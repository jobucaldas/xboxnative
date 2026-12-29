// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <memory>
#include <string>

namespace x86_host {
class ImportRoutes {
    struct Impl;
    std::unique_ptr<Impl> routes;
public:
    ImportRoutes();
    ~ImportRoutes();
    bool binds(const std::string& dll, const std::string& symbol) const;
    static bool is_donor(const std::string& dll);
};
} // namespace x86_host

#if defined(_WIN32)
#include "host/x86/x86_play_result.h"
#include <d3d11.h>
#include <functional>

namespace x86_host {
// These operations use launcher-owned state, not a second copy in the x86 TU
struct Bindings {
    template<class Char> struct Registry {
        LONG (WINAPI *open)(HKEY, const Char*, DWORD, REGSAM, PHKEY);
        LONG (WINAPI *create)(HKEY, const Char*, DWORD, Char*, DWORD, REGSAM, const SECURITY_ATTRIBUTES*, PHKEY, LPDWORD);
        LONG (WINAPI *query)(HKEY, const Char*, LPDWORD, LPDWORD, LPBYTE, LPDWORD);
        LONG (WINAPI *set)(HKEY, const Char*, DWORD, DWORD, const BYTE*, DWORD);
        LONG (WINAPI *delete_value)(HKEY, const Char*);
        LONG (WINAPI *delete_key)(HKEY, const Char*);
        LONG (WINAPI *enum_key)(HKEY, DWORD, Char*, LPDWORD, LPDWORD, Char*, LPDWORD, PFILETIME);
        LONG (WINAPI *enum_value)(HKEY, DWORD, Char*, LPDWORD, LPDWORD, LPDWORD, LPBYTE, LPDWORD);
    };
    Registry<char> ansi;
    Registry<wchar_t> wide;
    LONG (WINAPI *close_key)(HKEY);
    decltype(&D3D11CreateDevice) create_device;
    HRESULT (WINAPI *create_device_and_swapchain)(IDXGIAdapter*, D3D_DRIVER_TYPE, HMODULE, UINT,
                                                   const D3D_FEATURE_LEVEL*, UINT, UINT, const DXGI_SWAP_CHAIN_DESC*,
                                                   IDXGISwapChain**, ID3D11Device**, D3D_FEATURE_LEVEL*, ID3D11DeviceContext**);
    HRESULT (WINAPI *dxgi_factory)(REFIID, void**);
    HMODULE (WINAPI *load_packaged)(LPCWSTR, DWORD);
    bool (*map_mesa)();
    uintptr_t (*gl_export)(const char*);
    bool (*begin_registry_batch)();
    bool (*end_registry_batch)(bool commit);
    bool (*is_exiting)() = nullptr;
};

using Output = std::function<void(const std::string&)>;
using Observer = std::function<void(const x86::PlayResult&)>;
using FileGuard = std::function<bool(const char*, const std::u16string&)>;

x86::PlayResult run_game(const std::wstring& path, const std::wstring& cwd, const std::string& cmdline,
                         const std::wstring& exe_dir, const std::wstring& package_dir, const std::wstring& provider_dir,
                         bool steam_provider, bool steamstub, bool trace, bool dbt,
                         const Bindings& bindings, void (*log)(const char*), const Output& tee,
                         const Observer& loaded, const Observer& imports, const FileGuard& file_guard);
x86::PlayResult run_fixture(const std::wstring& path, const std::string& cmdline, const Output& tee);
bool dbt_selftest();
} // namespace x86_host
#endif
