// SPDX-License-Identifier: GPL-3.0-or-later
// pidl.h and the PIDL routes in special_folder.h (off-device, Wine). Parity: the shell's own
// SHGetMalloc / SHGetSpecialFolderLocation / SHGetPathFromIDList on the same machine.
// The string helpers are local so nothing here depends on the CRT's wide functions.
#include <windows.h>
#include <shlobj.h>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include "special_folder.h"
static_assert(sizeof(void*) == 8, "x64 route");
static_assert(shell_folder::csidl_desktop == CSIDL_DESKTOP, "CSIDL_DESKTOP");
static int checks, failures;
#define CHECK(x) do { ++checks; if (!(x)) { ++failures; std::printf("FAIL line %d: %s\n", __LINE__, #x); } } while (0)

static size_t wlen(const WCHAR* s) { size_t n = 0; while (s[n]) ++n; return n; }
static bool wequal(const WCHAR* a, const WCHAR* b) { size_t i = 0; for (; a[i] && a[i] == b[i]; ++i) {} return a[i] == b[i]; }
static WCHAR wlower(WCHAR c) { return c >= 'A' && c <= 'Z' ? static_cast<WCHAR>(c + 32) : c; }
static bool wequal_ci(const WCHAR* a, const WCHAR* b) {
    size_t i = 0;
    for (; a[i] && wlower(a[i]) == wlower(b[i]); ++i) {}
    return wlower(a[i]) == wlower(b[i]);
}
static void wfill(WCHAR* out, WCHAR c, size_t n) { for (size_t i = 0; i < n; ++i) out[i] = c; out[n] = 0; }

using PathFromW = BOOL (WINAPI*)(const void*, LPWSTR);
using PathFromA = BOOL (WINAPI*)(const void*, LPSTR);
using GetMalloc = HRESULT (WINAPI*)(IMalloc**);
using Location = HRESULT (WINAPI*)(HWND, int, void**);
template <class T> static T fn(uintptr_t address) { return reinterpret_cast<T>(address); }

// A path source for SHGetSpecialFolderLocation that needs neither the system nor the wide CRT.
static int asked;
static BOOL fakePath(LPWSTR path, int csidl, BOOL) {
    ++asked;
    if ((csidl & 0xff) == CSIDL_APPDATA) { const WCHAR v[] = {'C', ':', '\\', 'R', 'o', 'a', 'm', 0}; std::memcpy(path, v, sizeof v); return TRUE; }
    if ((csidl & 0xff) == CSIDL_PERSONAL) { path[0] = 0; return FALSE; }   // a mapped folder with no answer
    return FALSE;
}

int main() {
    // ---- Routing by name; nothing else of shell32 is claimed here.
    CHECK(!shell_folder::resolvePidl(nullptr));
    CHECK(!shell_folder::resolvePidl("SHGetPathFromIDList"));
    CHECK(!shell_folder::resolvePidl("SHGetSpecialFolderPathW"));
    CHECK(!shell_folder::resolvePidl("shgetmalloc"));
    auto toMalloc = fn<GetMalloc>(shell_folder::resolvePidl("SHGetMalloc"));
    auto toPathW = fn<PathFromW>(shell_folder::resolvePidl("SHGetPathFromIDListW"));
    auto toPathA = fn<PathFromA>(shell_folder::resolvePidl("SHGetPathFromIDListA"));
    auto toLocation = fn<Location>(shell_folder::resolvePidl("SHGetSpecialFolderLocation"));
    CHECK(toMalloc && toPathW && toPathA && toLocation);
    if (!toMalloc || !toPathW || !toPathA || !toLocation) { std::printf("SHELL32 PIDL TEST FAIL checks=%d failures=%d\n", checks, failures); return 1; }
    CHECK(shell_folder::resolvePidl("SHGetMalloc") == reinterpret_cast<uintptr_t>(&shell_pidl::get_malloc));

    // ---- SHGetMalloc and IMalloc.
    CHECK(IsEqualGUID(shell_pidl::iid_imalloc, IID_IMalloc) && IsEqualGUID(shell_pidl::iid_iunknown, IID_IUnknown));
    IMalloc* heap = reinterpret_cast<IMalloc*>(static_cast<uintptr_t>(1));
    CHECK(toMalloc(nullptr) == E_INVALIDARG);
    CHECK(toMalloc(&heap) == S_OK && heap && heap != reinterpret_cast<IMalloc*>(static_cast<uintptr_t>(1)));
    IMalloc* second = nullptr;
    CHECK(toMalloc(&second) == S_OK && second == heap);   // one process-wide object
    IMalloc* sdkHeap = nullptr;
    CHECK(SHGetMalloc(&sdkHeap) == S_OK && sdkHeap);
    if (heap && sdkHeap) {
        void* out = heap;
        CHECK(heap->QueryInterface(IID_IMalloc, &out) == S_OK && out == static_cast<void*>(heap));
        out = nullptr;
        CHECK(heap->QueryInterface(IID_IUnknown, &out) == S_OK && out == static_cast<void*>(heap));
        const GUID other = {0x12345678, 0x1234, 0x1234, {1, 2, 3, 4, 5, 6, 7, 8}};
        out = heap;
        CHECK(heap->QueryInterface(other, &out) == E_NOINTERFACE && out == nullptr);
        CHECK(heap->QueryInterface(IID_IMalloc, nullptr) == E_POINTER);
        CHECK(heap->AddRef() == 1 && heap->Release() == 1);
        unsigned char* block = static_cast<unsigned char*>(heap->Alloc(64));
        CHECK(block);
        if (block) {
            std::memset(block, 0x5A, 64);
            block = static_cast<unsigned char*>(heap->Realloc(block, 4096));
            CHECK(block);
            bool kept = block != nullptr;
            for (int i = 0; block && i < 64; ++i) kept = kept && block[i] == 0x5A;
            CHECK(kept);
            CHECK(heap->GetSize(block) == static_cast<SIZE_T>(-1) && heap->DidAlloc(block) == -1);
            heap->HeapMinimize();
            heap->Free(block);
        }
        // Blocks move freely between our allocator and the shell's: both are the task allocator.
        void* mine = heap->Alloc(32);
        void* theirs = sdkHeap->Alloc(32);
        CHECK(mine && theirs);
        if (mine) sdkHeap->Free(mine);
        if (theirs) heap->Free(theirs);
        heap->Free(nullptr);
    }
    if (sdkHeap) sdkHeap->Release();

    // ---- Item ID lists: layout and round trip.
    const WCHAR folder[] = {'C', ':', '\\', 'G', 'a', 'm', 'e', 's', '\\', 'S', 'a', 'v', 'e', 0};
    const size_t folderLength = wlen(folder);
    void* list = shell_pidl::allocate(folder);
    CHECK(list);
    if (list) {
        const auto* bytes = static_cast<const unsigned char*>(list);
        USHORT size = 0, end = 7;
        std::memcpy(&size, bytes, sizeof size);
        CHECK(size == 2 + 4 + (folderLength + 1) * sizeof(WCHAR));   // cb covers itself, the tag and the text
        CHECK(std::memcmp(bytes + 2, "XNPD", 4) == 0);
        std::memcpy(&end, bytes + size, sizeof end);
        CHECK(end == 0);   // list terminator
        WCHAR path[MAX_PATH];
        wfill(path, 'x', MAX_PATH - 1);
        CHECK(toPathW(list, path) == TRUE && wequal(path, folder));
        char narrow[MAX_PATH];
        std::memset(narrow, 'x', sizeof narrow);
        CHECK(toPathA(list, narrow) == TRUE && std::strcmp(narrow, "C:\\Games\\Save") == 0);
        // The shell's own freeing routines work on it.
        CoTaskMemFree(list);
    }
    // Longest path that fits; one more character, an empty path and a null path are refused.
    {
        WCHAR longest[MAX_PATH], tooLong[MAX_PATH + 1], empty[MAX_PATH] = {0}, back[MAX_PATH];
        wfill(longest, 'p', MAX_PATH - 1);
        wfill(tooLong, 'p', MAX_PATH);
        void* fits = shell_pidl::allocate(longest);
        CHECK(fits && toPathW(fits, back) && wequal(back, longest));
        CoTaskMemFree(fits);
        CHECK(!shell_pidl::allocate(tooLong) && !shell_pidl::allocate(empty) && !shell_pidl::allocate(nullptr));
    }
    // ---- Null and foreign lists: FALSE and an empty buffer.
    {
        WCHAR path[MAX_PATH];
        char narrow[MAX_PATH];
        wfill(path, 'x', MAX_PATH - 1);
        std::memset(narrow, 'x', sizeof narrow);
        CHECK(toPathW(nullptr, path) == FALSE && path[0] == 0);
        CHECK(toPathA(nullptr, narrow) == FALSE && narrow[0] == 0);
        CHECK(toPathW(nullptr, nullptr) == FALSE && toPathA(nullptr, nullptr) == FALSE);
        // The desktop's own list (just the terminator) and a list of the real shell.
        const unsigned char terminator[8] = {0, 0, 0, 0, 0, 0, 0, 0};
        wfill(path, 'x', MAX_PATH - 1);
        CHECK(toPathW(terminator, path) == FALSE && path[0] == 0);
        LPITEMIDLIST sdkList = nullptr;
        if (SUCCEEDED(SHGetSpecialFolderLocation(nullptr, CSIDL_PERSONAL, &sdkList)) && sdkList) {
            wfill(path, 'x', MAX_PATH - 1);
            std::memset(narrow, 'x', sizeof narrow);
            CHECK(toPathW(sdkList, path) == FALSE && path[0] == 0);
            CHECK(toPathA(sdkList, narrow) == FALSE && narrow[0] == 0);
            CoTaskMemFree(sdkList);
        } else CHECK(false);
        // Ours with the tag, size, terminator or text damaged.
        void* good = shell_pidl::allocate(folder);
        CHECK(good);
        if (good) {
            unsigned char copy[64] = {};
            const USHORT size = 2 + 4 + static_cast<USHORT>((folderLength + 1) * sizeof(WCHAR));
            CHECK(size + sizeof(USHORT) <= sizeof copy);
            std::memcpy(copy, good, size + sizeof(USHORT));
            CHECK(toPathW(copy, path) == TRUE);
            auto refused = [&](const unsigned char* bytes) { wfill(path, 'x', MAX_PATH - 1); return toPathW(bytes, path) == FALSE && path[0] == 0; };
            unsigned char bad[64];
            std::memcpy(bad, copy, sizeof bad); bad[2] = 'Y'; CHECK(refused(bad));                       // tag
            std::memcpy(bad, copy, sizeof bad); bad[size] = 1; CHECK(refused(bad));                      // terminator
            std::memcpy(bad, copy, sizeof bad); bad[size - 2] = 'z'; bad[size - 1] = 0; CHECK(refused(bad));   // no NUL at the end
            std::memcpy(bad, copy, sizeof bad); bad[6] = 0; bad[7] = 0; CHECK(refused(bad));               // NUL inside
            std::memcpy(bad, copy, sizeof bad); bad[0] = 1; bad[1] = 0; CHECK(refused(bad));               // size too small
            std::memcpy(bad, copy, sizeof bad); bad[0] = 11; bad[1] = 0; CHECK(refused(bad));              // odd text size
            std::memcpy(bad, copy, sizeof bad); bad[0] = 0xFF; bad[1] = 0xFF; CHECK(refused(bad));         // size too large
            CoTaskMemFree(good);
        }
    }

    // ---- SHGetSpecialFolderLocation with an injected path source.
    {
        void* made = reinterpret_cast<void*>(static_cast<uintptr_t>(1));
        CHECK(shell_folder::getSpecialFolderLocationWith(&fakePath, CSIDL_APPDATA, nullptr) == E_INVALIDARG);
        CHECK(shell_folder::getSpecialFolderLocationWith(&fakePath, 0x007f, &made) == E_INVALIDARG && made == nullptr);   // no mapping
        made = reinterpret_cast<void*>(static_cast<uintptr_t>(1));
        CHECK(shell_folder::getSpecialFolderLocationWith(&fakePath, CSIDL_PROFILE, &made) == E_INVALIDARG && made == nullptr);
        asked = 0;
        made = reinterpret_cast<void*>(static_cast<uintptr_t>(1));
        CHECK(shell_folder::getSpecialFolderLocationWith(&fakePath, CSIDL_DESKTOP, &made) == E_FAIL && made == nullptr && asked == 1);   // no file path
        made = reinterpret_cast<void*>(static_cast<uintptr_t>(1));
        CHECK(shell_folder::getSpecialFolderLocationWith(&fakePath, CSIDL_PERSONAL, &made) == E_FAIL && made == nullptr);
        made = reinterpret_cast<void*>(static_cast<uintptr_t>(1));
        CHECK(shell_folder::getSpecialFolderLocationWith(nullptr, CSIDL_APPDATA, &made) == E_FAIL && made == nullptr);
        const WCHAR roaming[] = {'C', ':', '\\', 'R', 'o', 'a', 'm', 0};
        for (int flags : {0, CSIDL_FLAG_CREATE}) {
            made = nullptr;
            CHECK(shell_folder::getSpecialFolderLocationWith(&fakePath, CSIDL_APPDATA | flags, &made) == S_OK && made);
            WCHAR path[MAX_PATH];
            CHECK(made && toPathW(made, path) && wequal(path, roaming));
            CoTaskMemFree(made);
        }
    }
    // ---- The real chain against the shell's own SHGetSpecialFolderLocation/SHGetPathFromIDListW.
    {
        const int folders[] = {CSIDL_PERSONAL, CSIDL_APPDATA, CSIDL_LOCAL_APPDATA, CSIDL_DESKTOPDIRECTORY, CSIDL_COMMON_APPDATA};
        int wineMatched = 0;
        for (int csidl : folders) {
            void* made = nullptr;
            LPITEMIDLIST sdkList = nullptr;
            WCHAR ours[MAX_PATH], theirs[MAX_PATH], direct[MAX_PATH], sdkPath[MAX_PATH];
            CHECK(toLocation(nullptr, csidl, &made) == S_OK && made);
            CHECK(made && toPathW(made, ours) == TRUE);
            CHECK(shell_folder::getSpecialFolderPathW(nullptr, direct, csidl, FALSE) == TRUE && wequal(ours, direct));
            const bool haveSdkPath = SHGetSpecialFolderPathW(nullptr, sdkPath, csidl, FALSE) == TRUE;
            CHECK(haveSdkPath && wequal(ours, sdkPath));
            if (SUCCEEDED(SHGetSpecialFolderLocation(nullptr, csidl, &sdkList)) && sdkList) {
                if (SHGetPathFromIDListW(sdkList, theirs) == TRUE && haveSdkPath && wequal_ci(theirs, sdkPath)) {
                    CHECK(wequal_ci(ours, theirs));
                    ++wineMatched;
                }
            }
            // Their list and ours are freed by the same routines.
            if (made) CoTaskMemFree(made);
            if (sdkList) CoTaskMemFree(sdkList);
        }
        CHECK(wineMatched >= 4);
        void* none = reinterpret_cast<void*>(static_cast<uintptr_t>(1));
        LPITEMIDLIST theirsNone = nullptr;
        CHECK(toLocation(nullptr, 0x007f, &none) == E_INVALIDARG && none == nullptr);
        CHECK(FAILED(SHGetSpecialFolderLocation(nullptr, 0x007f, &theirsNone)) && theirsNone == nullptr);
        CHECK(toLocation(nullptr, CSIDL_APPDATA, nullptr) == E_INVALIDARG);
    }
    if (failures) { std::printf("SHELL32 PIDL TEST FAIL checks=%d failures=%d\n", checks, failures); return 1; }
    std::printf("SHELL32 PIDL TEST PASS checks=%d\n", checks);
    return 0;
}
