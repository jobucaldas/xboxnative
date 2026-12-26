#include "route.h"
#include <cstdio>
#define CHECK(x) do { if (!(x)) { std::printf("FAIL line %d: %s\n", __LINE__, #x); return 1; } } while (0)
static DWORD WINAPI check_thread(void*) {
    using Context = HGLRC (WINAPI*)();
    using DC = HDC (WINAPI*)();
    auto context = reinterpret_cast<Context>(opengl32_core::resolve("OPENGL32.DLL", "wglGetCurrentContext"));
    auto dc = reinterpret_cast<DC>(opengl32_core::resolve("opengl32.dll", "wglGetCurrentDC"));
    HMODULE module = LoadLibraryW(L"opengl32.dll");
    CHECK(context && dc && module);
    auto reference_context = reinterpret_cast<Context>(GetProcAddress(module, "wglGetCurrentContext"));
    auto reference_dc = reinterpret_cast<DC>(GetProcAddress(module, "wglGetCurrentDC"));
    CHECK(reference_context && reference_dc);
    using Lookup = PROC (WINAPI*)(LPCSTR);
    auto lookup = reinterpret_cast<Lookup>(opengl32_core::resolve("opengl32.dll", "wglGetProcAddress"));
    auto reference_lookup = reinterpret_cast<Lookup>(GetProcAddress(module, "wglGetProcAddress"));
    CHECK(lookup && reference_lookup);
    const char* names[] = {nullptr, "", "glGetString", "glCreateShader",
        "wglCreateContextAttribsARB", "wglSwapIntervalEXT", "unknown_extension"};
    for (auto name : names) {
        SetLastError(0xdead);
        CHECK(reference_lookup(name) == nullptr && GetLastError() == 0xdead);
        SetLastError(0xdead);
        CHECK(lookup(name) == nullptr && GetLastError() == 0xdead);
    }
    // Fresh threads have no host context either: compare only this state.
    for (unsigned i = 0; i < 32; ++i) {
        SetLastError(0xdead);
        CHECK(reference_context() == nullptr && GetLastError() == 0xdead);
        CHECK(reference_dc() == nullptr && GetLastError() == 0xdead);
        CHECK(context() == nullptr && GetLastError() == 0xdead);
        CHECK(dc() == nullptr && GetLastError() == 0xdead);
    }
    using Create = HGLRC (WINAPI*)(HDC);
    auto create = reinterpret_cast<Create>(opengl32_core::resolve("opengl32.dll", "wglCreateContext"));
    auto reference_create = reinterpret_cast<Create>(GetProcAddress(module, "wglCreateContext"));
    CHECK(create && reference_create);
    using Delete = BOOL (WINAPI*)(HGLRC);
    using Make = BOOL (WINAPI*)(HDC, HGLRC);
    auto remove = reinterpret_cast<Delete>(opengl32_core::resolve("opengl32.dll", "wglDeleteContext"));
    auto make = reinterpret_cast<Make>(opengl32_core::resolve("opengl32.dll", "wglMakeCurrent"));
    auto reference_remove = reinterpret_cast<Delete>(GetProcAddress(module, "wglDeleteContext"));
    auto reference_make = reinterpret_cast<Make>(GetProcAddress(module, "wglMakeCurrent"));
    CHECK(remove && make && reference_remove && reference_make);
    using Share = BOOL (WINAPI*)(HGLRC, HGLRC);
    auto share = reinterpret_cast<Share>(opengl32_core::resolve("opengl32.dll", "wglShareLists"));
    auto reference_share = reinterpret_cast<Share>(GetProcAddress(module, "wglShareLists"));
    CHECK(share && reference_share);
    const uintptr_t handles[] = {0, 1, 0x12345678, UINTPTR_MAX};
    for (auto handle : handles) {
        auto invalid_dc = reinterpret_cast<HDC>(handle);
        SetLastError(0xdead);
        CHECK(reference_create(invalid_dc) == nullptr && GetLastError() == ERROR_INVALID_HANDLE);
        SetLastError(0xdead);
        CHECK(create(invalid_dc) == nullptr && GetLastError() == ERROR_INVALID_HANDLE);
        CHECK(!context() && !dc());
        auto rc = reinterpret_cast<HGLRC>(handle);
        SetLastError(0xdead);
        BOOL expected = reference_remove(rc);
        DWORD error = GetLastError();
        CHECK(!expected && error == ERROR_INVALID_HANDLE);
        SetLastError(0xdead);
        CHECK(remove(rc) == expected && GetLastError() == error);
        for (auto value : handles) {
            auto hdc = reinterpret_cast<HDC>(value);
            SetLastError(0xdead);
            expected = reference_make(hdc, rc);
            error = GetLastError();
            CHECK(expected == (!rc && hdc ? TRUE : FALSE));
            CHECK(error == (expected ? 0xdead : ERROR_INVALID_HANDLE));
            SetLastError(0xdead);
            CHECK(make(hdc, rc) == expected && GetLastError() == error);
            CHECK(!context() && !dc());
        }
        // No context handles exist, so sharing between any pair fails like Wine's.
        for (auto value : handles) {
            auto other = reinterpret_cast<HGLRC>(value);
            SetLastError(0xdead);
            expected = reference_share(rc, other);
            error = GetLastError();
            CHECK(!expected);
            SetLastError(0xdead);
            CHECK(share(rc, other) == expected && GetLastError() == error);
            CHECK(!context() && !dc());
        }
    }
    // Classic GL 1.1 exports with no current context: every name Wine exports resolves here
    // too, and the calls do nothing and return 0 on both sides (glGetError: GL_INVALID_OPERATION).
    for (const char* gl : opengl32_core::classic_gl_names)
        CHECK(GetProcAddress(module, gl) && opengl32_core::resolve("opengl32.dll", gl));
    auto exercise = [&](auto find) {
        using GetString = const unsigned char* (WINAPI*)(unsigned);
        using GetError = unsigned (WINAPI*)();
        using IsEnabled = unsigned char (WINAPI*)(unsigned);
        using GetInts = void (WINAPI*)(unsigned, int*);
        using GenTextures = void (WINAPI*)(int, unsigned*);
        using ClearColor = void (WINAPI*)(float, float, float, float);
        using ClearDepth = void (WINAPI*)(double);
        using Viewport = void (WINAPI*)(int, int, int, int);
        using Flush = void (WINAPI*)();
        auto get_string = reinterpret_cast<GetString>(find("glGetString"));
        auto get_error = reinterpret_cast<GetError>(find("glGetError"));
        auto is_enabled = reinterpret_cast<IsEnabled>(find("glIsEnabled"));
        auto get_ints = reinterpret_cast<GetInts>(find("glGetIntegerv"));
        auto gen_textures = reinterpret_cast<GenTextures>(find("glGenTextures"));
        auto clear_color = reinterpret_cast<ClearColor>(find("glClearColor"));
        auto clear_depth = reinterpret_cast<ClearDepth>(find("glClearDepth"));
        auto viewport = reinterpret_cast<Viewport>(find("glViewport"));
        auto flush = reinterpret_cast<Flush>(find("glFlush"));
        if (!get_string || !get_error || !is_enabled || !get_ints || !gen_textures || !clear_color ||
            !clear_depth || !viewport || !flush) return false;
        int ints[4] = {7, 8, 9, 10};
        unsigned texture = 0x55;
        clear_color(1.f, 2.f, 3.f, 4.f);
        clear_depth(0.5);
        viewport(0, 0, 640, 480);
        flush();
        gen_textures(1, &texture);
        get_ints(0x0BA2 /* GL_VIEWPORT */, ints);
        return !get_string(0x1F02 /* GL_VERSION */) && get_error() == 0x0502 /* GL_INVALID_OPERATION */ && !is_enabled(0x0BE2 /* GL_BLEND */) &&
               texture == 0x55 && ints[0] == 7 && ints[1] == 8 && ints[2] == 9 && ints[3] == 10;
    };
    CHECK(exercise([&](const char* name) { return reinterpret_cast<uintptr_t>(GetProcAddress(module, name)); }));
    CHECK(exercise([](const char* name) { return opengl32_core::resolve("OPENGL32.DLL", name); }));
    FreeLibrary(module);
    return 0;
}
int main() {
    CHECK(check_thread(nullptr) == 0);
    HANDLE thread = CreateThread(nullptr, 0, check_thread, nullptr, 0, nullptr);
    CHECK(thread && WaitForSingleObject(thread, 30000) == WAIT_OBJECT_0);
    DWORD result = 1;
    CHECK(GetExitCodeThread(thread, &result) && result == 0);
    CloseHandle(thread);
    CHECK(!opengl32_core::resolve(nullptr, "wglGetCurrentDC"));
    CHECK(!opengl32_core::resolve("opengl32.dll", nullptr));
    CHECK(!opengl32_core::resolve("gdi32.dll", "wglGetCurrentDC"));
    CHECK(!opengl32_core::resolve("opengl32.dll", "wglgetcurrentdc"));
    CHECK(!opengl32_core::resolve("opengl32.dll", "#1"));
    CHECK(!opengl32_core::resolve("opengl32.dll", "wglCreateContextAttribsARB"));
    // Post-1.1 functions are not exports: only wglGetProcAddress could serve them.
    CHECK(!opengl32_core::resolve("opengl32.dll", "glGenBuffers") && !opengl32_core::resolve("opengl32.dll", "glCreateShader"));
    CHECK(!opengl32_core::resolve("opengl32.dll", "glgetstring") && !opengl32_core::resolve("gdi32.dll", "glGetString"));
    // The unresolved imports one guest reported: all classic GL 1.1.
    const char* reported[] = {"glBindTexture", "glBlendFunc", "glClear", "glClearColor", "glClearDepth", "glColorMask",
        "glCopyTexSubImage2D", "glDeleteTextures", "glDepthFunc", "glDepthMask", "glDepthRange", "glDisable",
        "glDrawElements", "glEnable", "glFlush", "glGenTextures", "glGetIntegerv", "glGetString", "glGetTexImage",
        "glPixelStorei", "glPolygonMode", "glScissor", "glTexImage2D", "glTexParameteri", "glTexSubImage2D", "glViewport"};
    for (auto name : reported) CHECK(opengl32_core::resolve("OPENGL32.dll", name));

    std::puts("OPENGL32 OFFDEVICE PASS no-context queries/extension lookup/creation/binding/deletion, two threads, Wine differential, last error, resolver isolation");
}
