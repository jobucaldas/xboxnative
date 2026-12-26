// Link the real launcher path into the off-device runner without copying its
// PE32 routing or adapter callbacks. wWinMain stays uncalled; WinMain belongs to
// play-runner.cpp and drives this bridge with an owned fixture or game.
#include <windows.h>
#include <string>
static bool play_runner_stage_x86_provider(bool steamstub,std::wstring& providerDir);
static BOOL WINAPI hostProtect(void* p,SIZE_T n,DWORD flags,DWORD* old) {
    using Fn=BOOL(WINAPI*)(void*,SIZE_T,DWORD,DWORD*);
    auto f=(Fn)GetProcAddress(GetModuleHandleW(L"kernel32.dll"),"VirtualProtect");return f(p,n,flags,old);
}
static HMODULE WINAPI hostPackaged(LPCWSTR name,DWORD) {
    using Fn=HMODULE(WINAPI*)(LPCWSTR);
    auto f=(Fn)GetProcAddress(GetModuleHandleW(L"kernel32.dll"),"LoadLibraryW");return f(name);
}
#define VirtualProtectFromApp hostProtect
#define LoadPackagedLibrary hostPackaged
#define PLAY_SLOT0_PROVIDER
#define PLAY_RUNNER_OFFDEVICE_X86_STEAM
#include "../main.cpp"

static bool play_runner_stage_x86_provider(bool steamstub,std::wstring& providerDir) {
    wchar_t offDir[1024];DWORD offLen=GetEnvironmentVariableW(L"PRUN_STEAM_PROVIDER_DIR",offDir,1024);
    if(!offLen||offLen>=1024)return false;
    std::wstring candidate(offDir,offLen);
    const std::wstring target=candidate+(steamstub?L"\\steamclient.dll":L"\\steam_api.dll");
    if(GetFileAttributesW(target.c_str())==INVALID_FILE_ATTRIBUTES)return false;
    providerDir=candidate;
    // The game's own steam_api.dll names the interface versions it wants (issue #532).
    wchar_t gameRoot[32768];DWORD gameLen=GetEnvironmentVariableW(L"PRUN_GAME_ROOT",gameRoot,32768);
    if(gameLen&&gameLen<32768)steam_interfaces_txt::write_from_dll_if_missing(std::filesystem::path(std::wstring(gameRoot,gameLen))/L"steam_api.dll",std::filesystem::path(candidate)/L"steam_settings");
    if(steamstub)x86::set_steam_client_registry(22202u,play_runtime::narrow(target));
    x86::set_staged_module_path(steamstub?"steamclient.dll":"steam_api.dll",play_runtime::narrow(target));
    lp_sink("PRUN PE32 off-device Steam provider staged (fixture account)");
    return true;
}

extern "C" int play_runner_pe32(const wchar_t* stateRoot,const wchar_t* gameRoot,const wchar_t* exe,unsigned long* exitCode) {
    if(!stateRoot||!gameRoot||!exe||!*exe||!exitCode)return 2;
    *exitCode=0;
    g_dir=stateRoot;
    g_lpf=_wfopen((g_dir+L"\\launcher-game-events.log").c_str(),L"wb");
    if(!g_lpf)return 2;
    regb::init(g_dir,lp_sink);
    LpCtx context;
    context.root=gameRoot;context.installRoot=gameRoot;context.cwd=gameRoot;
    wchar_t cwd[1024];DWORD cwdLength=GetEnvironmentVariableW(L"PRUN_GAME_CWD",cwd,1024);
    if(cwdLength&&cwdLength<1024)context.cwd.assign(cwd,cwdLength);
    wchar_t appid[32];DWORD appidLength=GetEnvironmentVariableW(L"PRUN_GAME_APPID",appid,32);
    if(appidLength&&appidLength<32)context.appid=uint32_t(_wtoi(appid));
    context.names.push_back(exe);context.gen=1;
    std::wstring path=std::wstring(gameRoot)+L"\\"+exe;
    lp_run_pe32(context,path,exe);
    const bool finished=g_launch.pe32Finished.load();
    if(finished)*exitCode=(unsigned long)g_launch.pe32ExitCode.load();
    fclose(g_lpf);g_lpf=nullptr;
    return finished?0:1;
}
