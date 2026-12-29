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
// A managed (Mono x64) game may P/Invoke a 32-bit DLL shipped beside it. The bridge serves those lookups from
// an x86 library session that starts on the first such lookup, so a managed app with no 32-bit DLL never
// spawns an x86 worker thread. Every other library is left to Mono's own loader.
struct ManagedBridgeConfig {
    std::wstring exe_path, exe_dir, package_dir, provider_dir;
    bool steam_provider = false, steamstub = false, trace = false, dbt = false;
    Bindings bindings{};
    void (*log)(const char*) = nullptr;
    Output tee;
    FileGuard file_guard;
};

class ManagedPInvokeBridge {
    struct Impl;
    std::unique_ptr<Impl> impl_;
public:
    explicit ManagedPInvokeBridge(const ManagedBridgeConfig& config);
    ~ManagedPInvokeBridge();
    ManagedPInvokeBridge(const ManagedPInvokeBridge&) = delete;
    ManagedPInvokeBridge& operator=(const ManagedPInvokeBridge&) = delete;
    ManagedPInvokeBridge(ManagedPInvokeBridge&&) = delete;
    ManagedPInvokeBridge& operator=(ManagedPInvokeBridge&&) = delete;

    // Reads the P/Invoke declarations of the entry assembly and of every assembly Mono has loaded.
    void on_assembly_loaded(void* assembly, const std::function<void*(const char*)>& symbol);
    // A null symbol asks whether the bridge serves the library; otherwise the result is a thunk Mono can call.
    // Null means Mono's normal loader should handle the request.
    void* resolve(const char* library, const char* symbol);
    // Stops the thunks first, then the x86 session. Idempotent.
    void shutdown() noexcept;
};

// True when exe_dir directly holds a native 32-bit DLL the bridge could load: a regular file, no reparse point, PE32 for
// i386, no CLR header. Managed assemblies do not count. False for an empty or unreadable directory.
bool has_app_local_pe32_dll(const std::wstring& exe_dir);
// The Steam client registry entry and staged module paths the x86 guest reads.
void clear_steam_staging();
// Registers the provider DLLs found in provider_dir as staged modules, with account as the signed-in Steam
// account for a staged steamclient.dll. False when the main provider DLL is absent.
bool stage_provider_modules(const std::wstring& provider_dir, bool steamstub, uint32_t account, uint32_t appid);

x86::PlayResult run_fixture(const std::wstring& path, const std::string& cmdline, const Output& tee);
bool dbt_selftest();
} // namespace x86_host
#endif
