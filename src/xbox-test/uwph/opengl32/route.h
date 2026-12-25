#pragma once
#include <windows.h>
#include <cstring>
#include <cstdint>
#include "gl11.h"

namespace opengl32_core {
// No guest OpenGL context can be created or bound by this backend. Wine 10
// opengl32/wgl.c returns NULL for both queries when glCurrentRC is NULL.
// Never inspect the host TEB: a host graphics context is not a guest context.
// Replace these queries with guest thread state when context support is added.
inline HGLRC WINAPI get_current_context() { return nullptr; }
inline HDC WINAPI get_current_dc() { return nullptr; }
// Wine 10 wgl.c/unix_wgl.c: null names and lookup without an active
// context return NULL without changing last error. No driver is available
// for guest extension dispatch, so do not expose host OpenGL entry points.
inline PROC WINAPI get_proc_address(LPCSTR) { return nullptr; }
// No OpenGL-capable guest DC is registered. Opaque user32 DC tokens have no
// GDI surface and must never be forwarded to host OpenGL. Wine 10
// unix_private.h get_dc_funcs rejects an unrecognized DC with this error.
inline HGLRC WINAPI create_context(HDC) {
    SetLastError(ERROR_INVALID_HANDLE);
    return nullptr;
}
// Wine 10 unix_wgl.c: no context handles exist in this backend.
inline BOOL WINAPI delete_context(HGLRC) {
    SetLastError(ERROR_INVALID_HANDLE);
    return FALSE;
}
// No context handles exist, so there is nothing to share between.
inline BOOL WINAPI share_lists(HGLRC, HGLRC) {
    SetLastError(ERROR_INVALID_HANDLE);
    return FALSE;
}
inline BOOL WINAPI make_current(HDC dc, HGLRC context) {
    // With no previous context, Wine accepts a non-null DC and null context
    // without inspecting the DC. This does not create or bind a context.
    if (!context && dc) return TRUE;
    SetLastError(ERROR_INVALID_HANDLE);
    return FALSE;
}
// Classic GL 1.1 calls (gl11.h) with no current context, which is the only state
// here. Wine 10 null_opengl_funcs (unix_thunks.c) makes each one do nothing and
// return 0 (glGetString is NULL, and glGetIntegerv or glGenTextures leave their
// outputs untouched), except glGetError, which reports GL_INVALID_OPERATION. One
// body serves every other name: x64 has a single calling convention in which the
// caller pops its arguments, so none of the declared parameters (floating point
// ones included) has to be read.
static_assert(sizeof(void*) == 8, "one no-context body for every gl* signature relies on the x64 calling convention");
inline uintptr_t WINAPI no_context_call() { return 0; }
inline uint32_t WINAPI no_context_error() { return 0x0502; }   // GL_INVALID_OPERATION
inline uintptr_t resolve(const char* dll, const char* name) {
    if (!dll || !name || _stricmp(dll, "opengl32.dll")) return 0;
    if (!strcmp(name, "glGetError")) return reinterpret_cast<uintptr_t>(&no_context_error);
    for (const char* gl : classic_gl_names)
        if (!strcmp(name, gl)) return reinterpret_cast<uintptr_t>(&no_context_call);
    if (!strcmp(name, "wglGetCurrentContext")) return reinterpret_cast<uintptr_t>(&get_current_context);
    if (!strcmp(name, "wglGetCurrentDC")) return reinterpret_cast<uintptr_t>(&get_current_dc);
    if (!strcmp(name, "wglGetProcAddress")) return reinterpret_cast<uintptr_t>(&get_proc_address);
    if (!strcmp(name, "wglCreateContext")) return reinterpret_cast<uintptr_t>(&create_context);
    if (!strcmp(name, "wglDeleteContext")) return reinterpret_cast<uintptr_t>(&delete_context);
    if (!strcmp(name, "wglMakeCurrent")) return reinterpret_cast<uintptr_t>(&make_current);
    if (!strcmp(name, "wglShareLists")) return reinterpret_cast<uintptr_t>(&share_lists);
    return 0;
}
}
