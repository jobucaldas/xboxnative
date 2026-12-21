// Off-device operation proof for the two imported SHLWAPI native-tail routes.
#include <windows.h>
#include <shlwapi.h>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <string>
#include <type_traits>
#include "../../shared/pe_tail.h"

static_assert(std::is_same<decltype(static_cast<BOOL (WINAPI*)(LPWSTR, LPCWSTR)>(&::PathAppendW)), BOOL (WINAPI*)(LPWSTR, LPCWSTR)>::value, "PathAppendW");
static_assert(std::is_same<decltype(static_cast<LPWSTR (WINAPI*)(LPCWSTR)>(&::PathFindExtensionW)), LPWSTR (WINAPI*)(LPCWSTR)>::value, "PathFindExtensionW");
static_assert(std::is_same<decltype(static_cast<LPWSTR (WINAPI*)(LPCWSTR)>(&::PathFindFileNameW)), LPWSTR (WINAPI*)(LPCWSTR)>::value, "PathFindFileNameW");
static_assert(std::is_same<decltype(&::PathGetCharTypeW), UINT (WINAPI*)(WCHAR)>::value, "PathGetCharTypeW");
static_assert(std::is_same<decltype(&::PathRemoveExtensionW), void (WINAPI*)(LPWSTR)>::value, "PathRemoveExtensionW");
static_assert(std::is_same<decltype(&::PathRenameExtensionW), BOOL (WINAPI*)(LPWSTR, LPCWSTR)>::value, "PathRenameExtensionW");
static_assert(std::is_same<decltype(&::PathRemoveFileSpecW), BOOL (WINAPI*)(LPWSTR)>::value, "PathRemoveFileSpecW");
static_assert(std::is_same<decltype(&::PathRemoveFileSpecA), BOOL (WINAPI*)(LPSTR)>::value, "PathRemoveFileSpecA");

#define CHECK(x) do { if (!(x)) { std::printf("FAIL %d: %s error=%lu\n", __LINE__, #x, static_cast<unsigned long>(GetLastError())); return 1; } } while (0)
int main() {
    auto canonicalize = reinterpret_cast<decltype(&PathCanonicalizeW)>(
        pe_tail::resolve("shlwapi.dll", "PathCanonicalizeW"));
    auto remove = reinterpret_cast<decltype(&SHDeleteKeyW)>(
        pe_tail::resolve("shlwapi.dll", "SHDeleteKeyW"));
    CHECK(canonicalize && remove);
    HMODULE module = GetModuleHandleW(L"shlwapi.dll");
    CHECK(reinterpret_cast<uintptr_t>(canonicalize) == reinterpret_cast<uintptr_t>(GetProcAddress(module, "PathCanonicalizeW")));
    CHECK(reinterpret_cast<uintptr_t>(remove) == reinterpret_cast<uintptr_t>(GetProcAddress(module, "SHDeleteKeyW")));
    CHECK(!pe_tail::resolve("shlwapi.dll", "PathCanonicalizeA"));
    struct { const wchar_t* input; const wchar_t* expected; } cases[] = {
        {L"C:\\game\\data\\..\\.\\assets", L"C:\\game\\assets"},
        {L"C:\\..\\..\\game", L"C:\\game"},
        {L"\\\\server\\share\\data\\..\\assets", L"\\\\server\\share\\assets"},
        {L"assets\\.\\textures\\..\\mesh", L"assets\\mesh"},
    };
    for (const auto& item : cases) {
        wchar_t output[MAX_PATH]{};
        CHECK(canonicalize(output, item.input));
        CHECK(!wcscmp(output, item.expected));
    }
    wchar_t output[MAX_PATH] = L"sentinel";
    SetLastError(0xdead);
    CHECK(!canonicalize(output, nullptr));
    CHECK(GetLastError() == ERROR_INVALID_PARAMETER);
    CHECK(!output[0]);
    CHECK(canonicalize(output, L""));
    CHECK(!wcscmp(output, L"\\"));
    SetLastError(0xdead);
    CHECK(!canonicalize(nullptr, L"C:\\game"));
    CHECK(GetLastError() == ERROR_INVALID_PARAMETER);

    // Pure string path manipulation exports (Control, Death Stranding DC)
    using PathAppendWFn = BOOL (WINAPI*)(LPWSTR, LPCWSTR);
    using PathFindExtensionWFn = LPWSTR (WINAPI*)(LPCWSTR);
    using PathFindFileNameWFn = LPWSTR (WINAPI*)(LPCWSTR);
    using PathGetCharTypeWFn = UINT (WINAPI*)(WCHAR);
    using PathRemoveExtensionWFn = void (WINAPI*)(LPWSTR);
    using PathRenameExtensionWFn = BOOL (WINAPI*)(LPWSTR, LPCWSTR);
    using PathRemoveFileSpecWFn = BOOL (WINAPI*)(LPWSTR);
    auto append = reinterpret_cast<PathAppendWFn>(pe_tail::resolve("shlwapi.dll", "PathAppendW"));
    auto find_ext = reinterpret_cast<PathFindExtensionWFn>(pe_tail::resolve("shlwapi.dll", "PathFindExtensionW"));
    auto find_name = reinterpret_cast<PathFindFileNameWFn>(pe_tail::resolve("shlwapi.dll", "PathFindFileNameW"));
    auto char_type = reinterpret_cast<PathGetCharTypeWFn>(pe_tail::resolve("shlwapi.dll", "PathGetCharTypeW"));
    auto remove_ext = reinterpret_cast<PathRemoveExtensionWFn>(pe_tail::resolve("shlwapi.dll", "PathRemoveExtensionW"));
    auto rename_ext = reinterpret_cast<PathRenameExtensionWFn>(pe_tail::resolve("shlwapi.dll", "PathRenameExtensionW"));
    auto remove_spec = reinterpret_cast<PathRemoveFileSpecWFn>(pe_tail::resolve("shlwapi.dll", "PathRemoveFileSpecW"));
    CHECK(append && find_ext && find_name && char_type && remove_ext && rename_ext && remove_spec);
    CHECK(reinterpret_cast<uintptr_t>(append) == reinterpret_cast<uintptr_t>(GetProcAddress(module, "PathAppendW")));
    CHECK(reinterpret_cast<uintptr_t>(find_ext) == reinterpret_cast<uintptr_t>(GetProcAddress(module, "PathFindExtensionW")));
    CHECK(reinterpret_cast<uintptr_t>(find_name) == reinterpret_cast<uintptr_t>(GetProcAddress(module, "PathFindFileNameW")));
    CHECK(reinterpret_cast<uintptr_t>(char_type) == reinterpret_cast<uintptr_t>(GetProcAddress(module, "PathGetCharTypeW")));
    CHECK(reinterpret_cast<uintptr_t>(remove_ext) == reinterpret_cast<uintptr_t>(GetProcAddress(module, "PathRemoveExtensionW")));
    CHECK(reinterpret_cast<uintptr_t>(rename_ext) == reinterpret_cast<uintptr_t>(GetProcAddress(module, "PathRenameExtensionW")));
    CHECK(reinterpret_cast<uintptr_t>(remove_spec) == reinterpret_cast<uintptr_t>(GetProcAddress(module, "PathRemoveFileSpecW")));
    CHECK(!pe_tail::resolve("shlwapi.dll", "PathAppendA"));

    wchar_t buf[MAX_PATH] = L"C:\\game";
    CHECK(append(buf, L"assets\\data.bin") && !wcscmp(buf, L"C:\\game\\assets\\data.bin"));
    CHECK(!wcscmp(find_name(buf), L"data.bin"));
    CHECK(!wcscmp(find_ext(buf), L".bin"));
    CHECK(rename_ext(buf, L".pak") && !wcscmp(buf, L"C:\\game\\assets\\data.pak"));
    remove_ext(buf);
    CHECK(!wcscmp(buf, L"C:\\game\\assets\\data"));
    CHECK(!wcscmp(find_ext(buf), L""));
    CHECK(remove_spec(buf) && !wcscmp(buf, L"C:\\game\\assets"));
    wchar_t root_only[MAX_PATH] = L"C:\\";
    CHECK(!remove_spec(root_only) && !wcscmp(root_only, L"C:\\"));
    CHECK(!wcscmp(find_name(L"C:\\"), L"C:\\"));
    CHECK(!wcscmp(find_name(L"C:\\game\\assets\\"), L"assets\\"));
    wchar_t trail_dir[MAX_PATH] = L"C:\\game\\assets\\";
    CHECK(remove_spec(trail_dir) && !wcscmp(trail_dir, L"C:\\game\\assets"));
    CHECK(remove_spec(trail_dir) && !wcscmp(trail_dir, L"C:\\game"));
    CHECK(!wcscmp(find_ext(L"C:\\foo.bar\\baz"), L""));
    // PathRemoveFileSpecA: the exact System32 export, same results as the wide form.
    auto remove_spec_a = reinterpret_cast<BOOL (WINAPI*)(LPSTR)>(pe_tail::resolve("shlwapi.dll", "PathRemoveFileSpecA"));
    CHECK(remove_spec_a && reinterpret_cast<uintptr_t>(remove_spec_a) == reinterpret_cast<uintptr_t>(GetProcAddress(module, "PathRemoveFileSpecA")));
    struct { const char* input; BOOL result; const char* expected; } spec_cases[] = {
        {"C:\\game\\assets\\data.bin", TRUE, "C:\\game\\assets"},
        {"C:\\game\\assets\\", TRUE, "C:\\game\\assets"},
        {"C:\\game", TRUE, "C:\\"},
        {"C:\\", FALSE, "C:\\"},
        {"\\foo", TRUE, "\\"},
        {"data.bin", TRUE, ""},
        {"", FALSE, ""},
    };
    for (const auto& item : spec_cases) {
        char spec[MAX_PATH]{};
        std::strcpy(spec, item.input);
        CHECK(remove_spec_a(spec) == item.result && !std::strcmp(spec, item.expected));
    }
    wchar_t over_buf[MAX_PATH]{};
    over_buf[0] = L'C'; over_buf[1] = L':'; over_buf[2] = L'\\';
    for (size_t i = 3; i < MAX_PATH - 7; ++i) over_buf[i] = L'a';
    CHECK(!append(over_buf, L"sub\\overflow"));
    wchar_t re_buf[MAX_PATH]{};
    re_buf[0] = L'C'; re_buf[1] = L':'; re_buf[2] = L'\\';
    for (size_t i = 3; i < MAX_PATH - 4; ++i) re_buf[i] = L'x';
    re_buf[MAX_PATH - 4] = L'.'; re_buf[MAX_PATH - 3] = L'a';
    CHECK(!rename_ext(re_buf, L".toolong"));
    CHECK((char_type(L'a') & (GCT_LFNCHAR | GCT_SHORTCHAR)) != 0);
    CHECK(char_type(L'*') == GCT_WILD);
    CHECK(char_type(L'\\') == GCT_SEPARATOR);
    CHECK(char_type(L'<') == GCT_INVALID);
    std::puts("PASS SHLWAPI path: absolute, UNC, relative, root clamp, empty path, null arguments, append/find/rename/remove/chartype");

    // All mutation stays beneath a unique volatile per-process HKCU key.
    wchar_t path[128];
    std::swprintf(path, 128, L"Software\\sysx-path-regression-%lu", static_cast<unsigned long>(GetCurrentProcessId()));
    HKEY root = nullptr, child = nullptr;
    DWORD disposition = 0;
    CHECK(RegCreateKeyExW(HKEY_CURRENT_USER, path, 0, nullptr, REG_OPTION_VOLATILE,
        KEY_ALL_ACCESS, nullptr, &root, &disposition) == ERROR_SUCCESS);
    CHECK(disposition == REG_CREATED_NEW_KEY);
    CHECK(RegCreateKeyExW(root, L"target\\nested", 0, nullptr, REG_OPTION_VOLATILE,
        KEY_ALL_ACCESS, nullptr, &child, nullptr) == ERROR_SUCCESS);
    const DWORD value = 42;
    CHECK(RegSetValueExW(child, L"value", 0, REG_DWORD,
        reinterpret_cast<const BYTE*>(&value), sizeof(value)) == ERROR_SUCCESS);
    CHECK(RegCloseKey(child) == ERROR_SUCCESS);
    CHECK(RegCreateKeyExW(root, L"sibling", 0, nullptr, REG_OPTION_VOLATILE,
        KEY_ALL_ACCESS, nullptr, &child, nullptr) == ERROR_SUCCESS);
    CHECK(RegCloseKey(child) == ERROR_SUCCESS);
    CHECK(remove(root, L"target") == ERROR_SUCCESS);
    CHECK(RegOpenKeyExW(root, L"target", 0, KEY_READ, &child) == ERROR_FILE_NOT_FOUND);
    CHECK(remove(root, L"target") == ERROR_FILE_NOT_FOUND);
    CHECK(RegOpenKeyExW(root, L"sibling", 0, KEY_READ, &child) == ERROR_SUCCESS);
    CHECK(RegCloseKey(child) == ERROR_SUCCESS);
    CHECK(RegCloseKey(root) == ERROR_SUCCESS);
    CHECK(remove(HKEY_CURRENT_USER, path) == ERROR_SUCCESS);
    CHECK(RegOpenKeyExW(HKEY_CURRENT_USER, path, 0, KEY_READ, &root) == ERROR_FILE_NOT_FOUND);
    std::puts("PASS SHLWAPI registry: recursive deletion, missing key error, sibling isolation, cleanup");
    return 0;
}
