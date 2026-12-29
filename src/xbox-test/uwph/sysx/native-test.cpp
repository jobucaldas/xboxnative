#include "native.h"
#include <wininet.h>
#include <dbghelp.h>
#include <cstdio>
#include <vector>
#include <string>
#define CHECK(x) do { if (!(x)) { std::printf("FAIL %d: %s error=%lu\n", __LINE__, #x, GetLastError()); return 1; } } while (0)
template<class T> T api(const char* dll, const char* symbol) {
    return reinterpret_cast<T>(sysx_native::resolve(dll, symbol));
}
extern "C" __declspec(dllexport) int sysx_exported_symbol() { return 42; }
static unsigned discovered = 0, unavailable = 0;
static void discovery_log(const char* message) {
    ++discovered;
    if (strstr(message, "available=0")) ++unavailable;
}
#ifdef SYSX_NATIVE_TEST
static FARPROC hide_one_export(HMODULE module, LPCSTR name) {
    if (!strcmp(name, "SymLoadModuleEx")) return nullptr;
    return GetProcAddress(module, name);
}
#endif
PVOID CALLBACK no_function_entry(HANDLE, DWORD64, ULONG64) { return nullptr; }
static BOOL CALLBACK count_module(PCSTR, DWORD64, ULONG, PVOID context) { ++*static_cast<unsigned*>(context); return TRUE; }
int main(int argc, char** argv) {
    sysx_native::discover(discovery_log);
    CHECK(discovered == std::size(sysx_native::allowed) && unavailable == 0);
    CHECK(!sysx_native::resolve(nullptr, "SymInitialize"));
    CHECK(!sysx_native::resolve("dbghelp.dll", nullptr));
    CHECK(!sysx_native::resolve("untrusted.dll", "SymInitialize"));
    // ntdll's C runtime subset is native; its system calls stay listed.
    CHECK(sysx_native::resolve("ntdll.dll", "_vsnprintf") == reinterpret_cast<uintptr_t>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "_vsnprintf")));
    CHECK(sysx_native::resolve("NTDLL.DLL", "strlen") && sysx_native::resolve("ntdll.dll", "_ui64toa"));
    CHECK(!sysx_native::resolve("ntdll.dll", "NtClose") && !sysx_native::resolve("ntdll.dll", "RtlAllocateHeap"));
    CHECK(!sysx_native::resolve("ntdll.dll", "__C_specific_handler") && !sysx_native::resolve("ntdll.dll", "LdrLoadDll"));
    CHECK(!sysx_native::resolve("kernel32.dll", "_vsnprintf"));
    CHECK(!sysx_native::resolve("dbghelp.dll", "syminitialize"));
    CHECK(!sysx_native::resolve("dbghelp.dll", "SymEnumSymbols"));
    {   // ntdll natives a guest dbghelp/wldap32 imports: the real exports, same results as ntdll.
        struct Once { static ULONG NTAPI init(PVOID, PVOID parameter, PVOID*) { ++*static_cast<int*>(parameter); return TRUE; } };
        auto run_once = api<LONG (NTAPI*)(PVOID, ULONG (NTAPI*)(PVOID, PVOID, PVOID*), PVOID, PVOID*)>("ntdll.dll", "RtlRunOnceExecuteOnce");
        auto utf8 = api<LONG (NTAPI*)(PWSTR, ULONG, PULONG, const char*, ULONG)>("ntdll.dll", "RtlUTF8ToUnicodeN");
        auto ipv4 = api<PWSTR (NTAPI*)(const void*, PWSTR)>("ntdll.dll", "RtlIpv4AddressToStringW");
        CHECK(run_once && utf8 && ipv4);
        PVOID once = nullptr; int runs = 0;
        CHECK(run_once(&once, Once::init, &runs, nullptr) == 0 && run_once(&once, Once::init, &runs, nullptr) == 0 && runs == 1);
        WCHAR text[8] = {}; ULONG bytes = 0;
        CHECK(utf8(text, sizeof text, &bytes, "h\xC3\xA9", 3) == 0 && bytes == 4 && !wcscmp(text, L"h\u00E9"));
        const unsigned char address[4] = {192, 168, 1, 2}; WCHAR dotted[16] = {};
        CHECK(ipv4(address, dotted) == dotted + 11 && !wcscmp(dotted, L"192.168.1.2"));
        CHECK(sysx_native::resolve("ntdll.dll", "EtwEventWrite") && sysx_native::resolve("ntdll.dll", "RtlIpv6AddressToStringW"));
    }
    {   // A guest-shipped dbgcore.dll's ntdll natives: queries are the real exports; raw file creation and device control are refused.
        HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
        for (const char* name : {"NtQuerySystemInformation", "NtQueryVirtualMemory", "NtGetNextThread"})
            CHECK(sysx_native::resolve("ntdll.dll", name) == reinterpret_cast<uintptr_t>(GetProcAddress(ntdll, name)));
        auto query_memory = api<LONG (NTAPI*)(HANDLE, PVOID, int, PVOID, SIZE_T, SIZE_T*)>("ntdll.dll", "NtQueryVirtualMemory");
        auto query_system = api<LONG (NTAPI*)(int, PVOID, ULONG, PULONG)>("ntdll.dll", "NtQuerySystemInformation");
        auto next_thread = api<LONG (NTAPI*)(HANDLE, HANDLE, ULONG, ULONG, ULONG, HANDLE*)>("ntdll.dll", "NtGetNextThread");
        MEMORY_BASIC_INFORMATION region{}; SIZE_T region_size = 0;
        CHECK(query_memory(GetCurrentProcess(), reinterpret_cast<PVOID>(&region), 0 /* MemoryBasicInformation */, &region, sizeof region, &region_size) == 0);
        CHECK(region_size == sizeof region && region.State == MEM_COMMIT);
        BYTE basic[0x40]{}; ULONG basic_size = 0;   // SYSTEM_BASIC_INFORMATION is checked for its exact size
        CHECK(query_system(0 /* SystemBasicInformation */, basic, sizeof basic, &basic_size) == 0 && basic_size > 0);
        HANDLE thread = nullptr;
        CHECK(next_thread(GetCurrentProcess(), nullptr, THREAD_QUERY_LIMITED_INFORMATION, 0, 0, &thread) == 0 && thread);
        CloseHandle(thread);
        auto create_file = api<LONG (NTAPI*)(HANDLE*, ULONG, void*, sysx_native::IoStatus*, void*, ULONG, ULONG, ULONG, ULONG, void*, ULONG)>("ntdll.dll", "NtCreateFile");
        auto device_control = api<LONG (NTAPI*)(HANDLE, HANDLE, void*, void*, sysx_native::IoStatus*, ULONG, void*, ULONG, void*, ULONG)>("ntdll.dll", "NtDeviceIoControlFile");
        CHECK(create_file && device_control);
        CHECK(reinterpret_cast<uintptr_t>(create_file) != reinterpret_cast<uintptr_t>(GetProcAddress(ntdll, "NtCreateFile")));
        CHECK(reinterpret_cast<uintptr_t>(device_control) != reinterpret_cast<uintptr_t>(GetProcAddress(ntdll, "NtDeviceIoControlFile")));
        HANDLE file = reinterpret_cast<HANDLE>(1);
        sysx_native::IoStatus io{}; io.information = 99;
        CHECK(create_file(&file, GENERIC_WRITE, nullptr, &io, nullptr, 0, 0, 5, 0, nullptr, 0) == static_cast<LONG>(0xC0000022));
        CHECK(io.status == static_cast<LONG>(0xC0000022) && io.information == 0 && file == reinterpret_cast<HANDLE>(1));
        io.information = 99;
        CHECK(device_control(nullptr, nullptr, nullptr, nullptr, &io, 0, nullptr, 0, nullptr, 0) == static_cast<LONG>(0xC00000BB));
        CHECK(io.status == static_cast<LONG>(0xC00000BB) && io.information == 0);
        CHECK(create_file(nullptr, 0, nullptr, nullptr, nullptr, 0, 0, 0, 0, nullptr, 0) == static_cast<LONG>(0xC0000022));
        // No token is adjusted: nothing is held to enable, no state comes back, and Release ignores what it is given.
        auto acquire = api<LONG (NTAPI*)(PULONG, ULONG, ULONG, PVOID*)>("ntdll.dll", "RtlAcquirePrivilege");
        auto release = api<LONG (NTAPI*)(PVOID)>("ntdll.dll", "RtlReleasePrivilege");
        CHECK(acquire && release);
        ULONG privilege = 20 /* SE_DEBUG_PRIVILEGE */; PVOID state = reinterpret_cast<PVOID>(1);
        CHECK(acquire(&privilege, 1, 0, &state) == static_cast<LONG>(0xC0000061) && state == nullptr);
        CHECK(acquire(&privilege, 1, 0, nullptr) == static_cast<LONG>(0xC0000061));
        CHECK(release(nullptr) == 0 && release(reinterpret_cast<PVOID>(0x1000)) == 0);
        CHECK(!sysx_native::resolve("kernel32.dll", "NtCreateFile") && !sysx_native::resolve("ntdll.dll", "NtDeleteFile"));
    }
    {   // NtQueryDirectoryFile: the real export lists a temporary directory holding a marker file.
        HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
        CHECK(sysx_native::resolve("ntdll.dll", "NtQueryDirectoryFile") == reinterpret_cast<uintptr_t>(GetProcAddress(ntdll, "NtQueryDirectoryFile")));
        CHECK(!sysx_native::resolve("ntdll.dll", "ntquerydirectoryfile") && !sysx_native::resolve("kernel32.dll", "NtQueryDirectoryFile"));
        auto query_directory = api<LONG (NTAPI*)(HANDLE, HANDLE, PVOID, PVOID, sysx_native::IoStatus*, PVOID, ULONG, ULONG, BOOLEAN, PVOID, BOOLEAN)>("ntdll.dll", "NtQueryDirectoryFile");
        CHECK(query_directory);
        wchar_t temp[MAX_PATH];
        CHECK(GetTempPathW(MAX_PATH, temp) && wcslen(temp) < MAX_PATH - 64);
        const std::wstring dir = std::wstring(temp) + L"sysx-dir-" + std::to_wstring(GetCurrentProcessId());
        const std::wstring marker = dir + L"\\probe.txt";
        CHECK(CreateDirectoryW(dir.c_str(), nullptr));
        HANDLE probe = CreateFileW(marker.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        CHECK(probe != INVALID_HANDLE_VALUE);
        CloseHandle(probe);
        HANDLE directory = CreateFileW(dir.c_str(), FILE_LIST_DIRECTORY | SYNCHRONIZE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
        CHECK(directory != INVALID_HANDLE_VALUE);
        struct NamesEntry { ULONG next, index, name_length; WCHAR name[1]; };   // FILE_NAMES_INFORMATION
        alignas(8) unsigned char entries[1024];
        bool seen = false;
        for (BOOLEAN restart = TRUE;; restart = FALSE) {
            sysx_native::IoStatus io{};
            const LONG status = query_directory(directory, nullptr, nullptr, nullptr, &io, entries, sizeof entries, 12 /* FileNamesInformation */, FALSE, nullptr, restart);
            if (status == static_cast<LONG>(0x80000006)) break;   // STATUS_NO_MORE_FILES
            CHECK(status == 0);
            const auto* entry = reinterpret_cast<const NamesEntry*>(entries);
            for (;;) {
                seen = seen || std::wstring(entry->name, entry->name_length / sizeof(WCHAR)) == L"probe.txt";
                if (!entry->next) break;
                entry = reinterpret_cast<const NamesEntry*>(reinterpret_cast<const unsigned char*>(entry) + entry->next);
            }
        }
        CHECK(seen);
        CloseHandle(directory);
        CHECK(DeleteFileW(marker.c_str()) && RemoveDirectoryW(dir.c_str()));
    }
#ifdef SYSX_NATIVE_TEST
    sysx_native::proc_resolver = hide_one_export;
    CHECK(!sysx_native::resolve("dbghelp.dll", "SymLoadModuleEx"));
    CHECK(!sysx_native::resolve("dbghelp.dll", "SymLoadModuleEx"));
    discovered = unavailable = 0;
    sysx_native::discover(discovery_log);
    CHECK(discovered == std::size(sysx_native::allowed) && unavailable == 1);
    sysx_native::proc_resolver = nullptr;
    std::puts("SYSX NATIVE FAIL-CLOSED PASS: simulated missing export returned zero; one unavailable log; no placeholder");
#endif
    auto init = api<decltype(&SymInitialize)>("DBGHELP.DLL", "SymInitialize");
    auto load = api<decltype(&SymLoadModuleEx)>("dbghelp.dll", "SymLoadModuleEx");
    auto from = api<decltype(&SymFromAddr)>("dbghelp.dll", "SymFromAddr");
    auto callback = api<decltype(&SymRegisterFunctionEntryCallback64)>("dbghelp.dll", "SymRegisterFunctionEntryCallback64");
    CHECK(init && load && from && callback);
    HMODULE dbg = GetModuleHandleW(L"dbghelp.dll");
    CHECK(reinterpret_cast<FARPROC>(init) == GetProcAddress(dbg, "SymInitialize"));
    HANDLE process = GetCurrentProcess();
    CHECK(init(process, nullptr, FALSE));
    auto raw_callback = reinterpret_cast<decltype(&SymRegisterFunctionEntryCallback64)>(
        GetProcAddress(dbg, "SymRegisterFunctionEntryCallback64"));
    SetLastError(0xdead);
    BOOL callback_result = callback(process, no_function_entry, 0);
    DWORD callback_error = GetLastError();
    SetLastError(0xdead);
    CHECK(raw_callback(process, no_function_entry, 0) == callback_result);
    CHECK(GetLastError() == callback_error);
    // Wine 10 returns ERROR_CALL_NOT_IMPLEMENTED for this export. Preserve
    // that failure rather than claiming callback registration support.
    if (!callback_result) CHECK(callback_error == ERROR_CALL_NOT_IMPLEMENTED);
    char filename[MAX_PATH];
    CHECK(GetModuleFileNameA(nullptr, filename, MAX_PATH));
    DWORD64 base = reinterpret_cast<DWORD64>(GetModuleHandleW(nullptr));
    CHECK(load(process, nullptr, filename, nullptr, base, 0, nullptr, 0) == base);
    alignas(SYMBOL_INFO) unsigned char storage[sizeof(SYMBOL_INFO) + MAX_SYM_NAME]{};
    auto symbol = reinterpret_cast<SYMBOL_INFO*>(storage);
    symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
    symbol->MaxNameLen = MAX_SYM_NAME;
    DWORD64 displacement = 0;
    CHECK(from(process, reinterpret_cast<DWORD64>(&sysx_exported_symbol), &displacement, symbol));
    CHECK(strstr(symbol->Name, "sysx_exported_symbol"));
    CHECK(displacement == 0);
    CHECK(!from(process, 1, &displacement, symbol));
    // gbe_fork's exports are the exact OS functions and behave on a live session.
    for (const char* name : {"SymSetOptions", "SymCleanup", "SymGetSymFromAddr64", "SymGetModuleBase64",
                             "SymFunctionTableAccess64", "StackWalk64"})
        CHECK(reinterpret_cast<FARPROC>(sysx_native::resolve("dbghelp.dll", name)) == GetProcAddress(dbg, name));
    auto options = api<decltype(&SymSetOptions)>("dbghelp.dll", "SymSetOptions");
    auto module_base = api<decltype(&SymGetModuleBase64)>("dbghelp.dll", "SymGetModuleBase64");
    CHECK(options && module_base);
    DWORD previous = options(SYMOPT_UNDNAME);
    CHECK(options(previous) == SYMOPT_UNDNAME);
    CHECK(module_base(process, reinterpret_cast<DWORD64>(&sysx_exported_symbol)) == base);
    // Crash-reporter exports: the exact OS functions, on the live session above.
    using EnumModules = BOOL (WINAPI*)(HANDLE, PENUMLOADED_MODULES_CALLBACK64, PVOID);
    using GetModuleInfoW = BOOL (WINAPI*)(HANDLE, DWORD64, PIMAGEHLP_MODULEW64);
    using GetOptions = DWORD (WINAPI*)();
    using MiniDump = BOOL (WINAPI*)(HANDLE, DWORD, HANDLE, int, void*, void*, void*);
    using InitW = BOOL (WINAPI*)(HANDLE, PCWSTR, BOOL);
    for (const char* name : {"EnumerateLoadedModules64", "MiniDumpWriteDump", "SymGetLineFromAddr64", "SymRefreshModuleList",
                             "SymGetModuleInfo64", "SymGetModuleInfoW64", "SymGetOptions", "SymInitializeW"})
        CHECK(reinterpret_cast<FARPROC>(sysx_native::resolve("dbghelp.dll", name)) == GetProcAddress(dbg, name));
    auto get_options = api<GetOptions>("dbghelp.dll", "SymGetOptions");
    auto module_info = api<decltype(&SymGetModuleInfo64)>("dbghelp.dll", "SymGetModuleInfo64");
    auto module_info_w = api<GetModuleInfoW>("dbghelp.dll", "SymGetModuleInfoW64");
    auto line_from = api<decltype(&SymGetLineFromAddr64)>("dbghelp.dll", "SymGetLineFromAddr64");
    auto refresh = api<BOOL (WINAPI*)(HANDLE)>("dbghelp.dll", "SymRefreshModuleList");
    auto enumerate = api<EnumModules>("dbghelp.dll", "EnumerateLoadedModules64");
    auto mini_dump = api<MiniDump>("dbghelp.dll", "MiniDumpWriteDump");
    auto init_w = api<InitW>("dbghelp.dll", "SymInitializeW");
    CHECK(get_options && module_info && module_info_w && line_from && refresh && enumerate && mini_dump && init_w);
    options(SYMOPT_UNDNAME);
    CHECK(get_options() == SYMOPT_UNDNAME);
    IMAGEHLP_MODULE64 info{};
    info.SizeOfStruct = sizeof(info);
    CHECK(module_info(process, base, &info) && info.BaseOfImage == base);
    IMAGEHLP_MODULEW64 info_w{};
    info_w.SizeOfStruct = sizeof(info_w);
    CHECK(module_info_w(process, base, &info_w) && info_w.BaseOfImage == base);
    // The test image carries no line table, so no line is claimed.
    IMAGEHLP_LINE64 line{};
    line.SizeOfStruct = sizeof(line);
    DWORD line_displacement = 0;
    CHECK(!line_from(process, reinterpret_cast<DWORD64>(&sysx_exported_symbol), &line_displacement, &line));
    CHECK(refresh(process));
    unsigned listed = 0;   // the loader's own list; how many modules it holds depends on the host
    CHECK(enumerate(process, count_module, &listed));
    // A real dump of this process: success must leave a non-empty file.
    char dump_path[MAX_PATH];
    CHECK(GetTempPathA(MAX_PATH, dump_path) && strlen(dump_path) < MAX_PATH - 32);
    strcat(dump_path, "sysx-native-test.dmp");
    HANDLE dump_file = CreateFileA(dump_path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    CHECK(dump_file != INVALID_HANDLE_VALUE);
    BOOL dumped = mini_dump(process, GetCurrentProcessId(), dump_file, 0, nullptr, nullptr, nullptr);
    DWORD dump_size = GetFileSize(dump_file, nullptr);
    CloseHandle(dump_file);
    DeleteFileA(dump_path);
    CHECK(dumped && dump_size > 0 && dump_size != INVALID_FILE_SIZE);
    auto cleanup = api<decltype(&SymCleanup)>("dbghelp.dll", "SymCleanup");
    CHECK(cleanup && cleanup(process));
    // The wide initializer starts a session the same way SymInitialize does.
    CHECK(init_w(process, nullptr, FALSE) && cleanup(process));

    // Handle-free system queries.
    CHECK(reinterpret_cast<FARPROC>(sysx_native::resolve("wininet.dll", "InternetGetConnectedState")) ==
          GetProcAddress(GetModuleHandleW(L"wininet.dll"), "InternetGetConnectedState"));
    auto connected = api<BOOL (WINAPI*)(LPDWORD, DWORD)>("wininet.dll", "InternetGetConnectedState");
    CHECK(connected);
    DWORD connection_flags = 0;
    (void)connected(&connection_flags, 0);   // the state depends on the host; the call must be callable
    struct ProcessorPower { ULONG number, max_mhz, current_mhz, mhz_limit, max_idle_state, current_idle_state; };
    HMODULE power = GetModuleHandleW(L"powrprof.dll");
    CHECK(power && reinterpret_cast<FARPROC>(sysx_native::resolve("powrprof.dll", "CallNtPowerInformation")) ==
          GetProcAddress(power, "CallNtPowerInformation"));
    auto power_info = api<LONG (WINAPI*)(int, PVOID, ULONG, PVOID, ULONG)>("powrprof.dll", "CallNtPowerInformation");
    CHECK(power_info);
    SYSTEM_INFO system{};
    GetSystemInfo(&system);
    CHECK(system.dwNumberOfProcessors > 0 && system.dwNumberOfProcessors <= 256);
    std::vector<ProcessorPower> processors(system.dwNumberOfProcessors);
    const int processor_information = 11;
    CHECK(power_info(processor_information, nullptr, 0, processors.data(),
                     static_cast<ULONG>(processors.size() * sizeof(ProcessorPower))) == 0);
    CHECK(processors[0].number == 0);
    CHECK(power_info(processor_information, nullptr, 0, processors.data(), 1) == static_cast<LONG>(0xC0000023));  // STATUS_BUFFER_TOO_SMALL
    HMODULE normaliz = GetModuleHandleW(L"normaliz.dll");
    CHECK(normaliz && reinterpret_cast<FARPROC>(sysx_native::resolve("normaliz.dll", "IdnToAscii")) ==
          GetProcAddress(normaliz, "IdnToAscii"));
    auto idn = api<int (WINAPI*)(DWORD, LPCWSTR, int, LPWSTR, int)>("normaliz.dll", "IdnToAscii");
    CHECK(idn);
    const WCHAR unicode_host[] = {L'b', 0x00fc, L'c', L'h', L'e', L'r', L'.', L'e', L'x', L'a', L'm', L'p', L'l', L'e', 0};
    const char ascii_host[] = "xn--bcher-kva.example";
    WCHAR converted[64]{};
    CHECK(idn(0, unicode_host, -1, converted, 64) == int(sizeof(ascii_host)));
    for (size_t i = 0; i < sizeof(ascii_host); ++i) CHECK(converted[i] == static_cast<WCHAR>(ascii_host[i]));

    auto crack = api<decltype(&InternetCrackUrlA)>("wininet.dll", "InternetCrackUrlA");
    auto open = api<decltype(&InternetOpenA)>("wininet.dll", "InternetOpenA");
    auto connect = api<decltype(&InternetConnectA)>("wininet.dll", "InternetConnectA");
    auto request = api<decltype(&HttpOpenRequestA)>("wininet.dll", "HttpOpenRequestA");
    auto send = api<decltype(&HttpSendRequestA)>("wininet.dll", "HttpSendRequestA");
    auto query = api<decltype(&HttpQueryInfoA)>("wininet.dll", "HttpQueryInfoA");
    auto close = api<decltype(&InternetCloseHandle)>("wininet.dll", "InternetCloseHandle");
    CHECK(crack && open && connect && request && send && query && close);
    URL_COMPONENTSA parts{};
    parts.dwStructSize = sizeof(parts);
    char host[128]{}, path[128]{};
    parts.lpszHostName = host; parts.dwHostNameLength = sizeof(host);
    parts.lpszUrlPath = path; parts.dwUrlPathLength = sizeof(path);
    CHECK(crack("https://example.invalid:8443/a/b", 0, 0, &parts));
    CHECK(parts.nScheme == INTERNET_SCHEME_HTTPS && parts.nPort == 8443);
    CHECK(!strcmp(host, "example.invalid") && !strcmp(path, "/a/b"));
    CHECK(!crack("not a URL", 0, 0, &parts));
    CHECK(argc == 2);
    HINTERNET session = open("sysx-regression", INTERNET_OPEN_TYPE_DIRECT, nullptr, nullptr, 0);
    CHECK(session);
    HINTERNET connection = connect(session, "127.0.0.1", static_cast<INTERNET_PORT>(atoi(argv[1])),
        nullptr, nullptr, INTERNET_SERVICE_HTTP, 0, 0);
    CHECK(connection);
    HINTERNET http = request(connection, "GET", "/sysx", nullptr, nullptr, nullptr,
        INTERNET_FLAG_RELOAD | INTERNET_FLAG_NO_CACHE_WRITE, 0);
    CHECK(http && send(http, nullptr, 0, nullptr, 0));
    DWORD status = 0, size = sizeof(status);
    CHECK(query(http, HTTP_QUERY_STATUS_CODE | HTTP_QUERY_FLAG_NUMBER, &status, &size, nullptr));
    CHECK(status == 200 && size == sizeof(status));
    char tiny[1]{}; size = sizeof(tiny);
    CHECK(!query(http, HTTP_QUERY_CONTENT_LENGTH, tiny, &size, nullptr));
    CHECK(GetLastError() == ERROR_INSUFFICIENT_BUFFER && size > sizeof(tiny));
    char header[32]{}; size = sizeof(header);
    CHECK(query(http, HTTP_QUERY_CONTENT_LENGTH, header, &size, nullptr));
    CHECK(!strcmp(header, "4"));
    CHECK(close(http) && close(connection) && close(session));
    CHECK(!close(nullptr));
    std::puts("SYSX NATIVE OFFDEVICE PASS: allowlist, real symbols, mapped export lookup, URL parsing, loopback HTTP status/headers, handle lifecycle");
}
