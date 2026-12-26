// SPDX-License-Identifier: GPL-3.0-or-later
// desktop_policy shell32 routes (off-device, Wine). DragQueryFileA reports no dropped
// files, as DragQueryFileW does; SHOpenFolderAndSelectItems has no shell window to use.
#include "../kernel32/desktop_policy.h"
#include <cstdio>

static int failures;
#define CHECK(x) do { if (!(x)) { std::printf("FAIL line %d: %s\n", __LINE__, #x); ++failures; } } while (0)

int main() {
    using DragQueryFileA = UINT (WINAPI*)(HANDLE, UINT, LPSTR, UINT);
    using OpenFolderAndSelect = HRESULT (WINAPI*)(const void*, UINT, const void*, DWORD);
    auto drag = reinterpret_cast<DragQueryFileA>(desktop_policy::resolve("shell32.dll", "DragQueryFileA"));
    auto open = reinterpret_cast<OpenFolderAndSelect>(desktop_policy::resolve("shell32.dll", "SHOpenFolderAndSelectItems"));
    CHECK(drag && open);
    CHECK(!desktop_policy::resolve("user32.dll", "DragQueryFileA") && !desktop_policy::resolve("shell32.dll", "dragqueryfilea"));

    char buffer[8] = "keep";
    SetLastError(0);
    CHECK(drag(nullptr, 0xffffffffu, buffer, sizeof buffer) == 0 && GetLastError() == ERROR_INVALID_HANDLE);
    CHECK(buffer[0] == '\0');
    CHECK(open(nullptr, 0, nullptr, 0) == E_NOTIMPL);

    if (failures) { std::printf("SHELL32 DESKTOP POLICY TEST FAIL failures=%d\n", failures); return 1; }
    std::puts("SHELL32 DESKTOP POLICY TEST PASS DragQueryFileA no files, SHOpenFolderAndSelectItems E_NOTIMPL");
    return 0;
}
