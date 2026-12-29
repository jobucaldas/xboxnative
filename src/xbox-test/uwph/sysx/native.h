#pragma once
#include <windows.h>
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <mutex>

// Only real System32 exports (and, for two raw file system calls and the privilege
// adjusters, a refusal; see refuse_create_file). No guest handle adaptation, DLL
// search through game directories, fallback success, or replacement network/crypto protocol.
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
        // A guest-shipped dbgcore.dll (the minidump writer) imports these. The first two read
        // state and change nothing. NtGetNextThread is OpenThread over an enumeration: the
        // same access rights and the same OS check as the OpenThread kernel32 routes natively.
        {"ntdll.dll", "NtQuerySystemInformation"},
        {"ntdll.dll", "NtQueryVirtualMemory"},
        {"ntdll.dll", "NtGetNextThread"},
        // Read-only directory listing on an existing handle. It adds no path reach past
        // NtOpenFile and the kernel32 file routes; the OS checks access on the handle.
        {"ntdll.dll", "NtQueryDirectoryFile"},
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
// NtCreateFile and NtDeviceIoControlFile are refused, never forwarded. Either would reach
// files and devices of the process without the path and write guards of the kernel32 file
// route, and a guest-shipped dbgcore.dll imports both. Refusing lets that DLL map while
// its dump writer fails cleanly. They can be served for real only through that route
// (NT path to Win32 path, then the same guards), never as raw system calls.
struct IoStatus { union { LONG status; void* pointer; }; ULONG_PTR information; };   // IO_STATUS_BLOCK, x64
static_assert(sizeof(IoStatus) == 16, "IO_STATUS_BLOCK layout");
inline LONG finish_refused(IoStatus* io, LONG status) {
    if (io) { io->status = status; io->information = 0; }
    return status;
}
inline LONG NTAPI refuse_create_file(HANDLE*, ULONG, void*, IoStatus* io, void*, ULONG, ULONG, ULONG, ULONG, void*, ULONG) {
    return finish_refused(io, static_cast<LONG>(0xC0000022));   // STATUS_ACCESS_DENIED
}
inline LONG NTAPI refuse_device_io_control(HANDLE, HANDLE, void*, void*, IoStatus* io, ULONG, void*, ULONG, void*, ULONG) {
    return finish_refused(io, static_cast<LONG>(0xC00000BB));   // STATUS_NOT_SUPPORTED
}
// RtlAcquirePrivilege/RtlReleasePrivilege: the process token is never adjusted. A guest
// never holds a privilege to enable (an AppContainer token has none beyond the always-on
// SeChangeNotify), so Acquire reports it not held and hands out no state; Release has
// nothing to restore and never reads the state it is given.
inline LONG NTAPI refuse_acquire_privilege(PULONG, ULONG, ULONG, PVOID* state) {
    if (state) *state = nullptr;
    return static_cast<LONG>(0xC0000061);   // STATUS_PRIVILEGE_NOT_HELD
}
inline LONG NTAPI release_privilege(PVOID) { return 0; }
inline uintptr_t resolve(const char* dll, const char* name) {
    if (!dll || !name) return 0;
    if (!_stricmp(dll, "ntdll.dll")) {
        if (!strcmp(name, "NtCreateFile")) return reinterpret_cast<uintptr_t>(&refuse_create_file);
        if (!strcmp(name, "NtDeviceIoControlFile")) return reinterpret_cast<uintptr_t>(&refuse_device_io_control);
        if (!strcmp(name, "RtlAcquirePrivilege")) return reinterpret_cast<uintptr_t>(&refuse_acquire_privilege);
        if (!strcmp(name, "RtlReleasePrivilege")) return reinterpret_cast<uintptr_t>(&release_privilege);
    }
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
