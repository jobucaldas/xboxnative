// SPDX-License-Identifier: GPL-3.0-or-later
// desktop_policy shell32 routes (off-device, Wine). DragQueryFileA reports no dropped
// files, as DragQueryFileW does; SHOpenFolderAndSelectItems has no shell window to use.
// Also the imm32, comdlg32, winmm and GDI+ answers and the shell32 ordinal imports.
#include "../kernel32/desktop_policy.h"
#include <commdlg.h>
#include <mmsystem.h>
#include <cstdio>
#include <cwchar>
#include <string>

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

    // imm32: no message is an IME UI message to forward.
    using ImmIsUIMessageA = BOOL (WINAPI*)(HWND, UINT, WPARAM, LPARAM);
    auto imm = reinterpret_cast<ImmIsUIMessageA>(desktop_policy::resolve("IMM32.dll", "ImmIsUIMessageA"));
    CHECK(imm && !desktop_policy::resolve("imm32.dll", "ImmIsUIMessageW") && !desktop_policy::resolve("user32.dll", "ImmIsUIMessageA"));
    CHECK(imm(nullptr, WM_IME_COMPOSITION, 0, 0) == FALSE && imm(nullptr, WM_NULL, 1, 2) == FALSE);

    // comdlg32: every file dialog ends as a cancelled one, with no extended error and no side effects.
    using FileName = BOOL (WINAPI*)(void*);
    using ExtendedError = DWORD (WINAPI*)();
    auto open_name = reinterpret_cast<FileName>(desktop_policy::resolve("comdlg32.dll", "GetOpenFileNameW"));
    auto save_name = reinterpret_cast<FileName>(desktop_policy::resolve("comdlg32.dll", "GetSaveFileNameW"));
    auto dialog_error = reinterpret_cast<ExtendedError>(desktop_policy::resolve("comdlg32.dll", "CommDlgExtendedError"));
    CHECK(open_name && save_name && dialog_error && !desktop_policy::resolve("comdlg32.dll", "GetOpenFileNameA"));
    OPENFILENAMEW request = {};
    request.lStructSize = sizeof request;
    wchar_t chosen[8] = L"keep";
    request.lpstrFile = chosen;
    request.nMaxFile = 8;
    SetLastError(0xdead);
    CHECK(open_name(&request) == FALSE && save_name(&request) == FALSE && dialog_error() == 0);
    CHECK(GetLastError() == 0xdead && !wcscmp(chosen, L"keep") && request.lpstrFile == chosen);

    // winmm MCI: the header's MCIERR_UNSUPPORTED_FUNCTION, with the return string emptied.
    using SendString = DWORD (WINAPI*)(LPCSTR, LPSTR, UINT, HWND);
    auto mci = reinterpret_cast<SendString>(desktop_policy::resolve("winmm.dll", "mciSendStringA"));
    CHECK(mci && !desktop_policy::resolve("winmm.dll", "mciSendStringW"));
    char reply[8] = "keep";
    CHECK(mci("open x type mpegvideo alias y", reply, sizeof reply, nullptr) == MCIERR_UNSUPPORTED_FUNCTION && reply[0] == '\0');
    reply[0] = 'k';
    CHECK(mci("close all", reply, 0, nullptr) == MCIERR_UNSUPPORTED_FUNCTION && reply[0] == 'k');
    CHECK(mci("close all", nullptr, 0, nullptr) == MCIERR_UNSUPPORTED_FUNCTION);

    // GDI+: statuses and hooks follow Wine's gdiplus (compared with it below); tokens are non-zero and distinct.
    using Startup = int (WINAPI*)(ULONG_PTR*, const desktop_policy::GdiplusStartupInput*, desktop_policy::GdiplusStartupOutput*);
    using Shutdown = ULONG (WINAPI*)(ULONG_PTR);
    auto startup = reinterpret_cast<Startup>(desktop_policy::resolve("gdiplus.dll", "GdiplusStartup"));
    auto shutdown = reinterpret_cast<Shutdown>(desktop_policy::resolve("GDIPLUS.DLL", "GdiplusShutdown"));
    CHECK(startup && shutdown && !desktop_policy::resolve("gdiplus.dll", "GdipCreateBitmapFromFile"));
    HMODULE reference = LoadLibraryW(L"gdiplus.dll");
    auto reference_startup = reinterpret_cast<Startup>(reference ? GetProcAddress(reference, "GdiplusStartup") : nullptr);
    auto reference_shutdown = reinterpret_cast<Shutdown>(reference ? GetProcAddress(reference, "GdiplusShutdown") : nullptr);
    CHECK(reference_startup && reference_shutdown);
    for (auto call : {startup, reference_startup}) {
        ULONG_PTR token = 0;
        desktop_policy::GdiplusStartupOutput hooks = {};
        desktop_policy::GdiplusStartupInput input = {1, nullptr, FALSE, FALSE};
        CHECK(call(nullptr, &input, &hooks) == 2 && call(&token, nullptr, &hooks) == 2 && token == 0);
        for (UINT32 version : {0u, 3u, 4u}) {
            input.version = version;
            CHECK(call(&token, &input, nullptr) == 17 && token == 0);
        }
        input.version = 2;
        CHECK(call(&token, &input, nullptr) == 0 && token != 0);
        input.version = 1;
        input.suppressBackgroundThread = TRUE;
        ULONG_PTR second = 0;
        CHECK(call(&second, &input, nullptr) == 2 && second == 0);
        CHECK(call(&second, &input, &hooks) == 0 && second != 0 && (call != startup || second != token));   // Wine's token is one constant
        using Hook = int (WINAPI*)(ULONG_PTR*);
        using Unhook = void (WINAPI*)(ULONG_PTR);
        auto hook = reinterpret_cast<Hook>(hooks.notificationHook);
        auto unhook = reinterpret_cast<Unhook>(hooks.notificationUnhook);
        CHECK(hook && unhook && hook(nullptr) == 2 && hook(&second) == 0);
        unhook(second);
        CHECK((call == startup ? shutdown : reference_shutdown)(token) == 0);
        CHECK((call == startup ? shutdown : reference_shutdown)(second) == 0);
    }

    // shell32 by ordinal (Wine 10 shell32.spec): #155 ILFree, #189 ILCreateFromPathA.
    using ILFree = void (WINAPI*)(void*);
    using ILCreateFromPathA = void* (WINAPI*)(const char*);
    using GetPathFromIDListW = BOOL (WINAPI*)(const void*, LPWSTR);
    auto il_free = reinterpret_cast<ILFree>(desktop_policy::resolve("SHELL32.dll", nullptr, 155));
    auto il_create = reinterpret_cast<ILCreateFromPathA>(desktop_policy::resolve("shell32.dll", nullptr, 189));
    auto path_from_list = reinterpret_cast<GetPathFromIDListW>(desktop_policy::resolve("shell32.dll", "SHGetPathFromIDListW"));
    CHECK(il_free && il_create && path_from_list &&
          desktop_policy::resolve("shell32.dll", nullptr, 155) != desktop_policy::resolve("shell32.dll", nullptr, 189));
    CHECK(!desktop_policy::resolve("shell32.dll", nullptr, 0) && !desktop_policy::resolve("shell32.dll", nullptr, 156) &&
          !desktop_policy::resolve("shell32.dll", nullptr, 190) && !desktop_policy::resolve("user32.dll", nullptr, 155) &&
          !desktop_policy::resolve(nullptr, nullptr, 155));
    void* list = il_create("C:\\guest\\data");
    wchar_t listed[MAX_PATH] = L"";
    CHECK(list && path_from_list(list, listed) && !wcscmp(listed, L"C:\\guest\\data"));
    il_free(list);
    il_free(nullptr);
    std::string too_long(MAX_PATH, 'a');
    CHECK(!il_create(nullptr) && !il_create("") && !il_create(too_long.c_str()));
    CHECK(path_from_list(nullptr, listed) == FALSE && listed[0] == L'\0');

    // uxtheme by ordinal (Wine 10 uxtheme.spec, -noname): #104 RefreshImmersiveColorPolicyState,
    // #132 ShouldAppsUseDarkMode, #133 AllowDarkModeForWindow, #135 SetPreferredAppMode. A null name
    // must dispatch by ordinal only, for uxtheme.dll alone.
    using RefreshPolicy = void (WINAPI*)();
    using AppsDark = BOOLEAN (WINAPI*)();
    using AllowDark = BOOLEAN (WINAPI*)(HWND, BOOLEAN);
    using PreferredMode = int (WINAPI*)(int);
    auto refresh = reinterpret_cast<RefreshPolicy>(desktop_policy::resolve("UXTHEME.dll", nullptr, 104));
    auto apps_dark = reinterpret_cast<AppsDark>(desktop_policy::resolve("uxtheme.dll", nullptr, 132));
    auto allow_dark = reinterpret_cast<AllowDark>(desktop_policy::resolve("uxtheme.dll", nullptr, 133));
    auto preferred = reinterpret_cast<PreferredMode>(desktop_policy::resolve("uxtheme.dll", nullptr, 135));
    CHECK(refresh && apps_dark && allow_dark && preferred);
    CHECK(!desktop_policy::resolve("uxtheme.dll", nullptr, 0) && !desktop_policy::resolve("uxtheme.dll", nullptr, 103) &&
          !desktop_policy::resolve("uxtheme.dll", nullptr, 134) && !desktop_policy::resolve("uxtheme.dll", nullptr, 136) &&
          !desktop_policy::resolve("comctl32.dll", nullptr, 132) && !desktop_policy::resolve(nullptr, nullptr, 132) &&
          !desktop_policy::resolve("uxtheme.dll", "ShouldAppsUseDarkMode"));
    refresh();
    CHECK(apps_dark() == FALSE && allow_dark(nullptr, TRUE) == FALSE && allow_dark(reinterpret_cast<HWND>(0x1234), FALSE) == FALSE);
    CHECK(preferred(2) == 0 && preferred(1) == 2 && preferred(0) == 1);

    if (failures) { std::printf("SHELL32 DESKTOP POLICY TEST FAIL failures=%d\n", failures); return 1; }
    std::puts("SHELL32 DESKTOP POLICY TEST PASS DragQueryFileA no files, SHOpenFolderAndSelectItems E_NOTIMPL, imm32/comdlg32/winmm/gdiplus answers, shell32 ILFree/ILCreateFromPathA ordinals, uxtheme dark mode ordinals");
    return 0;
}
