// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Process policies and services a desktop guest observes, answered as for a
// classic desktop process (the guest is a desktop game; the host package's
// own UWP answers would e.g. make the MSVC CRT RoInitialize every thread).
//  - kernel.appcore / api-ms-win-appmodel-runtime: AppPolicy* queries.
//  - ktmw32: Transactional NTFS/registry is not available here: a transaction
//    cannot be created (as on a volume without TxF), so none can be committed.
//  - shell32 shell UI: nothing can be dropped onto a guest window, and there is
//    no folder picker or notification area, so these report "none" (Wine's
//    answers for an invalid drop handle / cancelled dialog / no tray).
//  - shell32 item ID lists: the only list issued is a special folder's path
//    (SHGetSpecialFolderLocation); SHGetPathFromIDList reads it back and refuses
//    every other list. SHGetMalloc is the allocator those lists are freed with.
//    ILFree (#155) and ILCreateFromPathA (#189) are imported by ordinal.
//  - imm32, comdlg32, winmm, gdiplus: no IME, file dialog, MCI device or GDI+ drawing exists.
//    ImmIsUIMessageA and the file dialogs answer FALSE (cancelled), mciSendStringA an MCI
//    error, and GdiplusStartup/Shutdown hand out a token and take it back.
//  - uxtheme: the dark mode policy exports imported by ordinal (#104, #132, #133, #135).
#include <windows.h>
#include <appmodel.h>
#include <atomic>
#include <cstring>
#include "../shell32/special_folder.h"
namespace desktop_policy {
inline LONG WINAPI thread_initialization(HANDLE,AppPolicyThreadInitializationType* out) {
    if(!out)return ERROR_INVALID_PARAMETER;
    *out=AppPolicyThreadInitializationType_None;return ERROR_SUCCESS;
}
inline LONG WINAPI process_termination(HANDLE,AppPolicyProcessTerminationMethod* out) {
    if(!out)return ERROR_INVALID_PARAMETER;
    *out=AppPolicyProcessTerminationMethod_ExitProcess;return ERROR_SUCCESS;
}
inline LONG WINAPI windowing_model(HANDLE,AppPolicyWindowingModel* out) {
    if(!out)return ERROR_INVALID_PARAMETER;
    *out=AppPolicyWindowingModel_ClassicDesktop;return ERROR_SUCCESS;
}
inline LONG WINAPI show_developer_diagnostic(HANDLE,AppPolicyShowDeveloperDiagnostic* out) {
    if(!out)return ERROR_INVALID_PARAMETER;
    *out=AppPolicyShowDeveloperDiagnostic_ShowUI;return ERROR_SUCCESS;
}
inline HANDLE WINAPI create_transaction(LPSECURITY_ATTRIBUTES,LPGUID,DWORD,DWORD,DWORD,DWORD,LPWSTR) {
    SetLastError(ERROR_NOT_SUPPORTED);return INVALID_HANDLE_VALUE;
}
inline BOOL WINAPI end_transaction(HANDLE) {   // Commit/Rollback: no transaction was ever issued
    SetLastError(ERROR_INVALID_HANDLE);return FALSE;
}
inline void WINAPI drag_accept_files(HWND,BOOL) {}
inline void WINAPI drag_finish(HANDLE) {}
inline UINT WINAPI drag_query_file_w(HANDLE,UINT,LPWSTR out,UINT size) {
    if(out&&size)out[0]=0;
    SetLastError(ERROR_INVALID_HANDLE);return 0;   // no HDROP is ever issued
}
inline UINT WINAPI drag_query_file_a(HANDLE,UINT,LPSTR out,UINT size) {
    if(out&&size)out[0]=0;
    SetLastError(ERROR_INVALID_HANDLE);return 0;   // no HDROP is ever issued
}
inline void* WINAPI browse_for_folder_w(void*) {return nullptr;}   // as if cancelled
inline HRESULT WINAPI open_folder_and_select_items(const void*,UINT,const void*,DWORD) {return E_NOTIMPL;}   // no shell window to show the selection in
inline BOOL WINAPI notify_icon_w(DWORD,void*) {SetLastError(ERROR_NOT_SUPPORTED);return FALSE;}
// imm32: no IME exists and none of its messages is ever issued, so none is a UI message to forward.
inline BOOL WINAPI imm_is_ui_message_a(HWND,UINT,WPARAM,LPARAM) {return FALSE;}
// comdlg32: no file dialog can be shown, so every request ends as a cancelled one: FALSE, and
// CommDlgExtendedError reports 0 (no dialog error). The OPENFILENAME is not touched.
inline BOOL WINAPI file_name_dialog_w(void*) {return FALSE;}
inline DWORD WINAPI comdlg_extended_error() {return 0;}
// winmm MCI: no MCI device or driver exists. The error is MCIERR_UNSUPPORTED_FUNCTION
// (MCIERR_BASE 256 + 18, mciapi.h; this header builds without mmsystem.h), and the return
// string is emptied as winmm does before it runs a command.
inline DWORD WINAPI mci_send_string_a(LPCSTR,LPSTR out,UINT size,HWND) {
    if(out&&size)out[0]=0;
    return 274;
}
// GDI+ start and stop (Wine 10 gdiplus.c): a version 1 or 2 request succeeds with a token. The
// background thread hooks only exist when asked for, and take effect on nothing. Nothing is
// tracked, so Shutdown accepts any token.
struct GdiplusStartupInput {UINT32 version;void* debugCallback;BOOL suppressBackgroundThread,suppressExternalCodecs;};
struct GdiplusStartupOutput {void* notificationHook,*notificationUnhook;};
static_assert(sizeof(GdiplusStartupInput)==24&&sizeof(GdiplusStartupOutput)==16,"GDI+ startup structures, x64 layout");
inline int WINAPI gdiplus_notification_hook(ULONG_PTR* token) {return token?0:2;}   // Ok, InvalidParameter
inline void WINAPI gdiplus_notification_unhook(ULONG_PTR) {}
inline int WINAPI gdiplus_startup(ULONG_PTR* token,const GdiplusStartupInput* input,GdiplusStartupOutput* output) {
    if(!token||!input)return 2;                           // InvalidParameter
    if(input->version<1||input->version>2)return 17;      // UnsupportedGdiplusVersion
    if(input->suppressBackgroundThread) {
        if(!output)return 2;
        output->notificationHook=reinterpret_cast<void*>(&gdiplus_notification_hook);
        output->notificationUnhook=reinterpret_cast<void*>(&gdiplus_notification_unhook);
    }
    static std::atomic<ULONG_PTR> issued{0};
    *token=++issued;
    return 0;                                             // Ok
}
inline ULONG WINAPI gdiplus_shutdown(ULONG_PTR) {return 0;}   // Wine returns 0, which native also leaves in the register
// shell32 imports by ordinal (Wine 10 shell32.spec): #155 ILFree, #189 ILCreateFromPathA.
inline uintptr_t resolve_shell_ordinal(WORD ordinal) {
    if(ordinal==155)return (uintptr_t)&shell_pidl::il_free;
    if(ordinal==189)return (uintptr_t)&shell_pidl::il_create_from_path_a;
    return 0;
}
// uxtheme imports by ordinal (Wine 10 uxtheme.spec, all -noname): the dark mode policy surface.
// There is no immersive colour policy and no dark mode here: apps are always light (FALSE),
// no window can be allowed dark (FALSE), and the policy refresh has nothing to refresh. The
// preferred app mode is only remembered: SetPreferredAppMode returns the previous value.
//  #104 void RefreshImmersiveColorPolicyState(void)    #132 BOOLEAN ShouldAppsUseDarkMode(void)
//  #133 BOOLEAN AllowDarkModeForWindow(HWND, BOOLEAN)  #135 int SetPreferredAppMode(int)
inline void WINAPI refresh_immersive_color_policy_state() {}
inline BOOLEAN WINAPI should_apps_use_dark_mode() {return FALSE;}
inline BOOLEAN WINAPI allow_dark_mode_for_window(HWND,BOOLEAN) {return FALSE;}
inline int WINAPI set_preferred_app_mode(int mode) {
    static std::atomic<int> preferred{0};   // PreferredAppMode::Default
    return preferred.exchange(mode);
}
inline uintptr_t resolve_uxtheme_ordinal(WORD ordinal) {
    if(ordinal==104)return (uintptr_t)&refresh_immersive_color_policy_state;
    if(ordinal==132)return (uintptr_t)&should_apps_use_dark_mode;
    if(ordinal==133)return (uintptr_t)&allow_dark_mode_for_window;
    if(ordinal==135)return (uintptr_t)&set_preferred_app_mode;
    return 0;
}
inline uintptr_t resolve(const char* dll,const char* name,WORD ordinal=0) {
    if(dll&&!name) {
        if(!_stricmp(dll,"shell32.dll"))return resolve_shell_ordinal(ordinal);
        if(!_stricmp(dll,"uxtheme.dll"))return resolve_uxtheme_ordinal(ordinal);
        return 0;
    }
    if(!dll||!name)return 0;
    const bool appcore=!_stricmp(dll,"kernel.appcore.dll")||!_strnicmp(dll,"api-ms-win-appmodel-runtime-",28);
    if(appcore) {
        if(!strcmp(name,"AppPolicyGetThreadInitializationType"))return (uintptr_t)&thread_initialization;
        if(!strcmp(name,"AppPolicyGetProcessTerminationMethod"))return (uintptr_t)&process_termination;
        if(!strcmp(name,"AppPolicyGetWindowingModel"))return (uintptr_t)&windowing_model;
        if(!strcmp(name,"AppPolicyGetShowDeveloperDiagnostic"))return (uintptr_t)&show_developer_diagnostic;
        return 0;
    }
    if(!_stricmp(dll,"shell32.dll")) {
        if(!strcmp(name,"DragAcceptFiles"))return (uintptr_t)&drag_accept_files;
        if(!strcmp(name,"DragFinish"))return (uintptr_t)&drag_finish;
        if(!strcmp(name,"DragQueryFileW"))return (uintptr_t)&drag_query_file_w;
        if(!strcmp(name,"DragQueryFileA"))return (uintptr_t)&drag_query_file_a;
        if(!strcmp(name,"SHBrowseForFolderW"))return (uintptr_t)&browse_for_folder_w;
        if(!strcmp(name,"SHOpenFolderAndSelectItems"))return (uintptr_t)&open_folder_and_select_items;
        if(!strcmp(name,"Shell_NotifyIconW"))return (uintptr_t)&notify_icon_w;
        return shell_folder::resolvePidl(name);
    }
    if(!_stricmp(dll,"imm32.dll")) {
        if(!strcmp(name,"ImmIsUIMessageA"))return (uintptr_t)&imm_is_ui_message_a;
    }
    if(!_stricmp(dll,"comdlg32.dll")) {
        if(!strcmp(name,"GetOpenFileNameW")||!strcmp(name,"GetSaveFileNameW"))return (uintptr_t)&file_name_dialog_w;
        if(!strcmp(name,"CommDlgExtendedError"))return (uintptr_t)&comdlg_extended_error;
    }
    if(!_stricmp(dll,"winmm.dll")) {
        if(!strcmp(name,"mciSendStringA"))return (uintptr_t)&mci_send_string_a;
    }
    if(!_stricmp(dll,"gdiplus.dll")) {
        if(!strcmp(name,"GdiplusStartup"))return (uintptr_t)&gdiplus_startup;
        if(!strcmp(name,"GdiplusShutdown"))return (uintptr_t)&gdiplus_shutdown;
    }
    if(!_stricmp(dll,"ktmw32.dll")) {
        if(!strcmp(name,"CreateTransaction"))return (uintptr_t)&create_transaction;
        if(!strcmp(name,"CommitTransaction")||!strcmp(name,"RollbackTransaction"))return (uintptr_t)&end_transaction;
    }
    return 0;
}
}
