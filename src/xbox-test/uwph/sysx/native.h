#pragma once
#include <windows.h>
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <mutex>

// Only real System32 exports. No guest handle adaptation, DLL search through
// game directories, fallback success, or replacement network/crypto protocol.
namespace sysx_native {
struct Library {
    const char* name;
    const wchar_t* wide;
    HMODULE module;
};
inline constexpr struct { const char* dll; const char* symbol; } allowed[] = {
        {"dbghelp.dll", "SymInitialize"},
        {"dbghelp.dll", "SymFromAddr"},
        {"dbghelp.dll", "SymLoadModuleEx"},
        {"dbghelp.dll", "SymRegisterFunctionEntryCallback64"},
        // gbe_fork's crash printer (Steam API provider for owned games).
        {"dbghelp.dll", "SymSetOptions"},
        {"dbghelp.dll", "SymCleanup"},
        {"dbghelp.dll", "SymGetSymFromAddr64"},
        {"dbghelp.dll", "SymGetModuleBase64"},
        {"dbghelp.dll", "SymFunctionTableAccess64"},
        {"dbghelp.dll", "StackWalk64"},
        // Crash reporters and symbolizers in owned x64 games: the real export,
        // so the OS answers for the symbols it can actually read (no PDB, no
        // line) and for the loader's own module list.
        {"dbghelp.dll", "EnumerateLoadedModules64"},
        {"dbghelp.dll", "MiniDumpWriteDump"},
        {"dbghelp.dll", "SymGetLineFromAddr64"},
        {"dbghelp.dll", "SymRefreshModuleList"},
        {"dbghelp.dll", "SymGetModuleInfo64"},
        {"dbghelp.dll", "SymGetModuleInfoW64"},
        {"dbghelp.dll", "SymGetOptions"},
        {"dbghelp.dll", "SymInitializeW"},
        // Version queries (Unity, Rewired): the real OS version.
        {"ntdll.dll", "RtlGetVersion"},
        {"ntdll.dll", "RtlVerifyVersionInfo"},
        {"ntdll.dll", "VerSetConditionMask"},   // pure: builds RtlVerifyVersionInfo's mask
        // Imports of guest-shipped dbghelp/wldap32-style DLLs: the real ntdll's own
        // once-init, string conversion, ETW and product-type exports. RtlRunOnceExecuteOnce
        // and EtwEventRegister take callbacks, and the others dereference caller pointers.
        // All run in-process (the same address space as x64 guest code), so the guest
        // supplies those pointers and no boundary validates them.
        {"ntdll.dll", "RtlRunOnceExecuteOnce"},
        {"ntdll.dll", "RtlUTF8ToUnicodeN"},
        {"ntdll.dll", "RtlInitUnicodeString"},
        {"ntdll.dll", "RtlIpv4AddressToStringW"},
        {"ntdll.dll", "RtlIpv6AddressToStringW"},
        {"ntdll.dll", "RtlGetNtProductType"},
        {"ntdll.dll", "EtwEventRegister"},
        {"ntdll.dll", "EtwEventWrite"},
        {"ntdll.dll", "EtwEventUnregister"},
        // Rust std (Fields of Mistria): file/pipe I/O through the native layer.
        {"ntdll.dll", "NtCreateNamedPipeFile"},
        {"ntdll.dll", "NtOpenFile"},
        {"ntdll.dll", "NtReadFile"},
        {"ntdll.dll", "NtWriteFile"},
        {"ntdll.dll", "RtlNtStatusToDosError"},
        // Wine's concrt140 (C++ runtime for games without their own copy):
        // the wait-on-address primitives under kernelbase WaitOnAddress.
        {"ntdll.dll", "RtlWaitOnAddress"},
        {"ntdll.dll", "RtlWakeAddressSingle"},
        {"ntdll.dll", "RtlWakeAddressAll"},
        // Thread information on the guest's own (native) threads: SteamStub and
        // game anti-debug code hide their threads from debuggers this way.
        {"ntdll.dll", "NtSetInformationThread"},
        {"ntdll.dll", "NtQueryInformationThread"},
        {"ntdll.dll", "NtQueryInformationProcess"},
        {"wininet.dll", "InternetOpenA"},
        {"wininet.dll", "InternetConnectA"},
        {"wininet.dll", "InternetCrackUrlA"},
        {"wininet.dll", "InternetCloseHandle"},
        {"wininet.dll", "HttpOpenRequestA"},
        {"wininet.dll", "HttpSendRequestA"},
        {"wininet.dll", "HttpQueryInfoA"},
        // Reports the real connection state; it takes no handle and opens none.
        {"wininet.dll", "InternetGetConnectedState"},
        // Handle-free: power information (the OS enforces its own access rules) and punycode.
        {"powrprof.dll", "CallNtPowerInformation"},
        {"normaliz.dll", "IdnToAscii"},
    };
// ntdll's C runtime subset (string, memory, number formatting and sorting:
// _vsnprintf, strlen, _ui64toa, qsort, ...). These names are lowercase, or one
// underscore and a lowercase letter or digit. They take no handles or guest
// state, so any of them is served natively. System calls and loader/runtime
// functions (Nt*, Zw*, Rtl*, Ldr*, __*) stay on the explicit list above.
inline bool ntdll_crt(const char* name) {
    if (name[0] >= 'a' && name[0] <= 'z') return true;
    return name[0] == '_' && ((name[1] >= 'a' && name[1] <= 'z') || (name[1] >= '0' && name[1] <= '9'));
}
#ifdef SYSX_NATIVE_TEST
using ProcResolver = FARPROC (*)(HMODULE, LPCSTR);
inline ProcResolver proc_resolver = nullptr;
#endif
inline uintptr_t resolve(const char* dll, const char* name) {
    if (!dll || !name) return 0;
    bool matched = !_stricmp(dll, "ntdll.dll") && ntdll_crt(name);
    for (const auto& entry : allowed)
        if (!matched && !_stricmp(dll, entry.dll) && !strcmp(name, entry.symbol)) {
            matched = true;
            break;
        }
    if (!matched) return 0;
    // DbgHelp is single threaded. Guest users still must serialize its API
    // calls; this lock protects only module acquisition, not guest operations.
    static Library libraries[] = {
        {"dbghelp.dll", L"dbghelp.dll", nullptr},
        {"wininet.dll", L"wininet.dll", nullptr},
        {"powrprof.dll", L"powrprof.dll", nullptr},
        {"normaliz.dll", L"normaliz.dll", nullptr},
        {"ntdll.dll", L"ntdll.dll", nullptr},
    };
    static std::mutex mutex;
    std::lock_guard<std::mutex> lock(mutex);
    for (auto& library : libraries) if (!_stricmp(dll, library.name)) {
        if (!library.module)
            library.module = LoadLibraryExW(library.wide, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
#ifdef SYSX_NATIVE_TEST
        auto lookup = proc_resolver ? proc_resolver : GetProcAddress;
#else
        auto lookup = GetProcAddress;
#endif
        return library.module ? reinterpret_cast<uintptr_t>(lookup(library.module, name)) : 0;
    }
    return 0;
}
inline void discover(void (*log)(const char*)) {
    for (const auto& entry : allowed) {
        const auto address = resolve(entry.dll, entry.symbol);
        char message[256];
        snprintf(message, sizeof(message), "SYSX NATIVE %s!%s available=%u",
            entry.dll, entry.symbol, unsigned(address != 0));
        log(message);
    }
}
}
