// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Item ID lists for guests. The guest has no shell namespace, so the only list
// this backend issues is one folder path wrapped in a single "XNPD" item, which
// SHGetPathFromIDList turns back into that path. A list from anywhere else
// (null, the real shell, garbage) has no path here and is refused with an empty
// buffer. Memory comes from CoTaskMemAlloc, as ILFree and the shell allocator
// expect, and SHGetMalloc hands out an IMalloc over the same functions.
// IMalloc is implemented here instead of calling CoGetMalloc, which the UWP
// partition does not declare.
// Layout: USHORT cb (covers itself, like SHITEMID.cb) | "XNPD" | WCHAR path[] with
// its NUL | USHORT 0 (the list terminator).
#include <windows.h>
#include <objbase.h>
#include <cstddef>
#include <cstring>
namespace shell_pidl {
inline constexpr unsigned char magic[4] = {'X', 'N', 'P', 'D'};
inline constexpr size_t header = sizeof(USHORT) + sizeof magic;   // cb and the tag
inline constexpr GUID iid_iunknown = {0x00000000, 0x0000, 0x0000, {0xC0, 0, 0, 0, 0, 0, 0, 0x46}};
inline constexpr GUID iid_imalloc = {0x00000002, 0x0000, 0x0000, {0xC0, 0, 0, 0, 0, 0, 0, 0x46}};
// A list holding `path` (1 to MAX_PATH-1 characters), or null for a bad path or no memory.
inline void* allocate(const WCHAR* path) {
    if (!path) return nullptr;
    size_t length = 0;
    while (length < MAX_PATH && path[length]) ++length;
    if (!length || length >= MAX_PATH) return nullptr;
    const size_t item = header + (length + 1) * sizeof(WCHAR);
    auto* bytes = static_cast<unsigned char*>(CoTaskMemAlloc(item + sizeof(USHORT)));
    if (!bytes) return nullptr;
    const USHORT size = static_cast<USHORT>(item), end = 0;
    std::memcpy(bytes, &size, sizeof size);
    std::memcpy(bytes + sizeof size, magic, sizeof magic);
    std::memcpy(bytes + header, path, (length + 1) * sizeof(WCHAR));
    std::memcpy(bytes + item, &end, sizeof end);
    return bytes;
}
// The path of a list this backend issued, into a MAX_PATH buffer; false for any other list.
inline bool decode(const void* list, WCHAR* path) {
    if (!list) return false;
    const auto* bytes = static_cast<const unsigned char*>(list);
    USHORT stored = 0;
    std::memcpy(&stored, bytes, sizeof stored);
    const size_t size = stored;
    // At least one character and its NUL; at most MAX_PATH characters with the NUL.
    if (size < header + 2 * sizeof(WCHAR) || size > header + MAX_PATH * sizeof(WCHAR) ||
        (size - header) % sizeof(WCHAR) || std::memcmp(bytes + sizeof stored, magic, sizeof magic)) return false;
    USHORT end = 1;
    std::memcpy(&end, bytes + size, sizeof end);
    const size_t units = (size - header) / sizeof(WCHAR);
    std::memcpy(path, bytes + header, units * sizeof(WCHAR));
    if (end || path[units - 1]) return false;
    for (size_t i = 0; i + 1 < units; ++i) if (!path[i]) return false;   // an embedded NUL is not ours
    return true;
}
inline BOOL WINAPI path_from_id_list_w(const void* list, LPWSTR path) {
    if (!path) return FALSE;
    if (!decode(list, path)) { path[0] = 0; return FALSE; }
    return TRUE;
}
inline BOOL WINAPI path_from_id_list_a(const void* list, LPSTR path) {
    if (!path) return FALSE;
    path[0] = 0;
    WCHAR found[MAX_PATH] = {};
    if (!decode(list, found)) return FALSE;
    if (!WideCharToMultiByte(CP_ACP, 0, found, -1, path, MAX_PATH, nullptr, nullptr)) { path[0] = 0; return FALSE; }
    return TRUE;
}
// ILFree (shell32 #155, Wine 10 shell32.spec): releases a list and does nothing for null.
inline void WINAPI il_free(void* list) {
    if (list) CoTaskMemFree(list);
}
// ILCreateFromPathA (shell32 #189): a list holding the path, as SHGetSpecialFolderLocation issues.
// There is no shell namespace to consult, so the path is not checked for existence; null,
// empty and over-long paths (no list fits them) return null.
inline void* WINAPI il_create_from_path_a(const char* path) {
    if (!path || !*path) return nullptr;
    WCHAR wide[MAX_PATH];
    if (!MultiByteToWideChar(CP_ACP, 0, path, -1, wide, MAX_PATH)) return nullptr;
    return allocate(wide);
}
// The shell allocator: one process-wide object over the COM task allocator.
// CoTaskMem blocks cannot be sized or recognized, so GetSize answers -1 (the
// documented reply for a block the allocator does not know) and DidAlloc -1
// (unable to determine).
// IMalloc is desktop-only in the Windows SDK (<objidlbase.h> hides it from WINAPI_FAMILY_APP).
// Declare the exact COM vtable layout over IUnknown so UWP compiles cleanly and desktop guests
// calling through IMalloc* dispatch to the same slots.
struct MallocInterface : IUnknown {
    virtual void* STDMETHODCALLTYPE Alloc(SIZE_T cb) = 0;
    virtual void* STDMETHODCALLTYPE Realloc(void* pv, SIZE_T cb) = 0;
    virtual void STDMETHODCALLTYPE Free(void* pv) = 0;
    virtual SIZE_T STDMETHODCALLTYPE GetSize(void* pv) = 0;
    virtual int STDMETHODCALLTYPE DidAlloc(void* pv) = 0;
    virtual void STDMETHODCALLTYPE HeapMinimize() = 0;
};
struct Malloc final : MallocInterface {
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** object) override {
        if (!object) return E_POINTER;
        *object = nullptr;
        if (!IsEqualGUID(riid, iid_iunknown) && !IsEqualGUID(riid, iid_imalloc)) return E_NOINTERFACE;
        *object = static_cast<MallocInterface*>(this);
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return 1; }    // lives for the process
    ULONG STDMETHODCALLTYPE Release() override { return 1; }
    void* STDMETHODCALLTYPE Alloc(SIZE_T size) override { return CoTaskMemAlloc(size); }
    void* STDMETHODCALLTYPE Realloc(void* block, SIZE_T size) override { return CoTaskMemRealloc(block, size); }
    void STDMETHODCALLTYPE Free(void* block) override { CoTaskMemFree(block); }
    SIZE_T STDMETHODCALLTYPE GetSize(void*) override { return static_cast<SIZE_T>(-1); }
    int STDMETHODCALLTYPE DidAlloc(void*) override { return -1; }
    void STDMETHODCALLTYPE HeapMinimize() override {}
};
inline MallocInterface* shell_malloc() { static Malloc instance; return &instance; }
inline HRESULT WINAPI get_malloc(void** malloc) {
    if (!malloc) return E_INVALIDARG;
    *malloc = shell_malloc();
    return S_OK;
}
}
