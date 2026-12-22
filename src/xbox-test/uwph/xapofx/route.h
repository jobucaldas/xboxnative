#pragma once
#include <windows.h>
#include <cstdint>
#include <cstring>

// xapofx1_5.dll. There is no XAPO effect here, so CreateFX refuses instead of
// handing out an object that wouldn't process audio
namespace xapofx_core {
inline HRESULT __cdecl create_fx(const GUID* clsid, void** effect) {
    if (!effect) return E_INVALIDARG;
    *effect = nullptr;
    return clsid ? CLASS_E_CLASSNOTAVAILABLE : E_INVALIDARG;
}
inline uintptr_t resolve(const char* dll, const char* name) {
    if (!dll || !name || _stricmp(dll, "xapofx1_5.dll")) return 0;
    if (!strcmp(name, "CreateFX")) return reinterpret_cast<uintptr_t>(&create_fx);
    return 0;
}
}
