/* SPDX-License-Identifier: GPL-3.0-or-later
 * Freestanding PE32 executable with no TLS of its own. It loads tls-dll.dll
 * (an implicit-TLS DLL) with LoadLibraryA after start, as SteamStub loads the
 * staged steamclient.dll, and checks the DLL's slot on this thread and a new one. */
typedef unsigned int u32;
#define WINAPI __attribute__((stdcall))
#define IMP __declspec(dllimport)

IMP void* WINAPI LoadLibraryA(const char*);
IMP void* WINAPI GetProcAddress(void*, const char*);
IMP void* WINAPI GetStdHandle(u32);
IMP int WINAPI WriteFile(void*, const void*, u32, u32*, void*);
IMP u32 __cdecl strlen(const char*);
IMP void WINAPI ExitProcess(u32);
IMP void* WINAPI CreateThread(void*, u32, void*, void*, u32, u32*);
IMP u32 WINAPI WaitForSingleObject(void*, u32);
IMP int WINAPI GetExitCodeThread(void*, u32*);

typedef u32 (__cdecl *DllFn)(void);
static DllFn dll_tls_get, dll_tls_touch;

static void out(const char* text) {
    u32 written = 0;
    WriteFile(GetStdHandle((u32)-11), text, strlen(text), &written, 0);
}
static u32 WINAPI worker(void* unused) {
    (void)unused;
    return dll_tls_touch();
}

void WINAPI fixture_runtime_tls_start(void) {
    u32 failures = 0, code = 0;
    void* dll = LoadLibraryA("tls-dll.dll");
    dll_tls_get = dll ? (DllFn)GetProcAddress(dll, "dll_tls_get") : 0;
    dll_tls_touch = dll ? (DllFn)GetProcAddress(dll, "dll_tls_touch") : 0;
    if (!dll_tls_get || !dll_tls_touch) { out("x86-tls: runtime DLL not loaded\n"); ExitProcess(100); }
    failures += dll_tls_get() != 7;
    failures += dll_tls_touch() != 8;
    void* handle = CreateThread(0, 0, (void*)worker, 0, 0, 0);
    failures += !handle || WaitForSingleObject(handle, 0xFFFFFFFFu) != 0;
    failures += !handle || !GetExitCodeThread(handle, &code) || code != 21;
    failures += dll_tls_get() != 8;
    if (!failures) out("x86-tls: runtime DLL TLS ok\n");
    ExitProcess(failures ? 100 + failures : 42);
}
