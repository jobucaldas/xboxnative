#pragma once
// Historical research tail, retained as an explicit allowlist, not a claim that
// the regex classification proves portability. Resolve real OS exports only.
#include <map>
#include <mutex>
namespace pe_tail {
struct Symbol {const char* dll;const char* name;};
static const Symbol symbols[]={
    {"kernel32.dll","Thread32First"},
    {"kernel32.dll","Thread32Next"},
    {"kernel32.dll","SetThreadAffinityMask"},
    {"kernel32.dll","CreateWaitableTimerA"},
    {"kernel32.dll","VerifyVersionInfoW"},
    {"kernel32.dll","GetComputerNameW"},
    {"kernel32.dll","CreateToolhelp32Snapshot"},
    {"kernel32.dll","GetSystemPowerStatus"},
    {"kernel32.dll","GetStartupInfoA"},
    {"kernel32.dll","SetDllDirectoryW"},
    {"user32.dll","UnregisterDeviceNotification"},
    {"user32.dll","PtInRect"},
    {"user32.dll","GetWindowLongA"},
    {"user32.dll","RegisterDeviceNotificationW"},
    {"user32.dll","ScreenToClient"},
    {"user32.dll","GetSystemMetrics"},
    {"user32.dll","OffsetRect"},
    {"user32.dll","CopyRect"},
    {"user32.dll","AllowSetForegroundWindow"},
    {"user32.dll","GetDesktopWindow"},
    {"user32.dll","GetParent"},
    {"user32.dll","IsIconic"},
    {"user32.dll","MonitorFromRect"},
    {"user32.dll","IsWindowVisible"},
    {"user32.dll","GetMonitorInfoA"},
    {"user32.dll","DefWindowProcW"},
    {"user32.dll","GetWindowLongPtrW"},
    {"user32.dll","ClientToScreen"},
    {"user32.dll","MonitorFromWindow"},
    {"user32.dll","GetMonitorInfoW"},
    {"shlwapi.dll","SHDeleteKeyW"},
    {"shlwapi.dll","PathCanonicalizeW"},
    // Path queries take no window handles (Unity's UnityPlayer imports PathFileExistsW).
    {"shlwapi.dll","PathFileExistsW"},
    {"shlwapi.dll","PathFileExistsA"},
    // Pure string path manipulation (Control, Death Stranding DC)
    {"shlwapi.dll","PathAppendW"},
    {"shlwapi.dll","PathFindExtensionW"},
    {"shlwapi.dll","PathFindFileNameW"},
    {"shlwapi.dll","PathGetCharTypeW"},
    {"shlwapi.dll","PathRemoveExtensionW"},
    {"shlwapi.dll","PathRenameExtensionW"},
    {"shlwapi.dll","PathRemoveFileSpecW"},
    // ANSI sibling: pure string trimming, no handles (x64 owned-game import).
    {"shlwapi.dll","PathRemoveFileSpecA"},
    // String comparisons/searches (no window handles). Haven's InControl native
    // input plugin imports StrCmpW; without it the plugin and pad input fail.
    {"shlwapi.dll","StrCmpW"},
    {"shlwapi.dll","StrCmpIW"},
    {"shlwapi.dll","StrCmpNW"},
    {"shlwapi.dll","StrCmpNIW"},
    {"shlwapi.dll","StrStrW"},
    {"shlwapi.dll","StrStrIW"},
    {"shlwapi.dll","StrChrW"},
    {"setupapi.dll","SetupDiEnumDeviceInterfaces"},
    {"setupapi.dll","SetupDiGetClassDevsA"},
    {"setupapi.dll","SetupDiGetDeviceInterfaceDetailW"},
    {"setupapi.dll","SetupDiEnumDeviceInfo"},
    {"setupapi.dll","SetupDiDestroyDeviceInfoList"},
    {"gdi32.dll","ChoosePixelFormat"},
    {"gdi32.dll","SetPixelFormat"},
    {"gdi32.dll","SwapBuffers"},
    {"shell32.dll","SHGetKnownFolderPath"},
    {"shell32.dll","ShellExecuteW"},
    {"shell32.dll","SHGetFolderPathW"},
    {"shell32.dll","CommandLineToArgvW"},
    // Unity imports it; the console shell32 serves its siblings above.
    {"shell32.dll","SHFileOperationW"},
    {"shell32.dll","ShellExecuteExW"},
    // ANSI siblings of the entries above (Puyo Puyo Tetris 2 imports SHFileOperationA).
    // ShellExecute* never reaches native shell32 in Play (play_runtime shellLaunch).
    {"shell32.dll","SHFileOperationA"},
    {"shell32.dll","SHGetFolderPathA"},
    {"shell32.dll","ExtractIconExW"},
    {"opengl32.dll","wglGetProcAddress"},
    {"opengl32.dll","wglDeleteContext"},
    {"opengl32.dll","wglMakeCurrent"},
    {"opengl32.dll","wglGetCurrentDC"},
    {"opengl32.dll","wglCreateContext"},
    {"opengl32.dll","wglGetCurrentContext"},
    {"winmm.dll","waveInGetDevCapsW"},
    {"winmm.dll","waveInGetNumDevs"},
    {"winmm.dll","waveOutGetPosition"},
    {"winmm.dll","waveOutUnprepareHeader"},
    {"winmm.dll","waveOutPrepareHeader"},
    {"winmm.dll","timeBeginPeriod"},
    {"winmm.dll","timeEndPeriod"},
    {"winmm.dll","waveInPrepareHeader"},
    {"winmm.dll","waveInStart"},
    {"winmm.dll","waveInUnprepareHeader"},
    {"winmm.dll","waveInAddBuffer"},
    {"winmm.dll","waveInGetDevCapsA"},
    {"winmm.dll","waveOutGetDevCapsW"},
    {"winmm.dll","waveOutGetDevCapsA"},
    {"winmm.dll","waveOutGetNumDevs"},
    {"winmm.dll","timeGetTime"},
    {"imm32.dll","ImmReleaseContext"},
    {"imm32.dll","ImmGetContext"},
    {"hid.dll","HidP_GetData"},
    {"hid.dll","HidP_MaxDataListLength"},
    {"hid.dll","HidD_GetSerialNumberString"},
    {"hid.dll","HidD_GetManufacturerString"},
    {"hid.dll","HidD_GetProductString"},
    {"hid.dll","HidD_FreePreparsedData"},
    {"hid.dll","HidD_GetPreparsedData"},
    {"hid.dll","HidD_GetHidGuid"},
    {"hid.dll","HidP_SetUsages"},
    {"hid.dll","HidP_SetUsageValue"},
    {"hid.dll","HidP_GetButtonCaps"},
    {"hid.dll","HidP_GetValueCaps"},
    {"hid.dll","HidD_GetAttributes"},
    {"hid.dll","HidP_GetCaps"},
};
inline uintptr_t resolve(const char* dll,const char* name) {
    // These historical PE_PURE labels are false portability claims. Native
    // HWND/IME/GL operations cannot consume our CoreWindow record handles.
    if(!strcmp(dll,"user32.dll")&&strcmp(name,"PtInRect")&&strcmp(name,"CopyRect")&&strcmp(name,"OffsetRect"))return 0;
    if(!strcmp(dll,"gdi32.dll")||!strcmp(dll,"imm32.dll")||!strcmp(dll,"opengl32.dll"))return 0;
    for(auto& s:symbols)if(!strcmp(dll,s.dll)&&!strcmp(name,s.name)) {
        static std::map<std::string,HMODULE> modules;static std::mutex mutex;std::lock_guard<std::mutex> lock(mutex);
        auto it=modules.find(dll);
        if(it==modules.end()) {std::string key=dll;std::wstring wide(key.begin(),key.end());it=modules.emplace(key,LoadLibraryExW(wide.c_str(),nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32)).first;}
        return it->second?(uintptr_t)GetProcAddress(it->second,name):0;
    }
    return 0;
}
inline void discover(void (*log)(const char*)) {
    for(auto& s:symbols) {char line[256];auto p=resolve(s.dll,s.name);snprintf(line,sizeof line,"K32T TAIL %s!%s system-route=%u",s.dll,s.name,unsigned(!!p));log(line);}
}
}
