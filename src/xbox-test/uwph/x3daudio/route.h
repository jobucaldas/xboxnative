#pragma once
#include <windows.h>
#include "core.h"

// x64 exports of x3daudio1_7.dll over core.h
namespace x3daudio_core {
// X3DAudio 1.7 callers may ignore the result, newer headers read an HRESULT
inline HRESULT __cdecl initialize_export(UINT32 mask, float speed_of_sound, BYTE* handle) {
    return HRESULT(initialize(mask, speed_of_sound, handle));
}
inline void __cdecl calculate_export(const BYTE* handle, const Listener* listener, const Emitter* emitter,
                                     UINT32 flags, Settings* settings) {
    calculate(handle, listener, emitter, flags, settings);
}
inline uintptr_t resolve(const char* dll, const char* name) {
    if (!dll || !name || _stricmp(dll, "x3daudio1_7.dll")) return 0;
    if (!strcmp(name, "X3DAudioInitialize")) return reinterpret_cast<uintptr_t>(&initialize_export);
    if (!strcmp(name, "X3DAudioCalculate")) return reinterpret_cast<uintptr_t>(&calculate_export);
    return 0;
}
}
