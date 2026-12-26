// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cctype>
#include <cstdint>
#include <map>
#include <string>

namespace x86 {
struct SteamClientRegistry { uint32_t account=0; std::string client; uint32_t appid=0; };
inline SteamClientRegistry& steam_client_registry_config() { static SteamClientRegistry config; return config; }
inline void set_steam_client_registry(uint32_t account,const std::string& client,uint32_t appid=0) {
    steam_client_registry_config()={account,client,appid};
}
// A staged steamclient.dll publishes HKCU\Software\Valve\Steam\ActiveProcess (pid,
// SteamClientDll, ActiveUser), whether or not the exe carries a .bind section.
inline bool is_steam_client_path(const std::string& path) {
    static const std::string leaf="steamclient.dll";
    if(path.size()<leaf.size())return false;
    const size_t at=path.size()-leaf.size();
    if(at&&path[at-1]!='\\'&&path[at-1]!='/')return false;
    for(size_t i=0;i<leaf.size();++i)if(char(std::tolower((unsigned char)path[at+i]))!=leaf[i])return false;
    return true;
}
// Full host paths of the Steam DLLs the launcher staged after its ownership
// check (lowercase module name -> path). GetModuleFileName answers them for
// that module so the emulator finds steam_settings beside its own file.
inline std::map<std::string,std::string>& staged_module_paths() { static std::map<std::string,std::string> paths; return paths; }
inline void set_staged_module_path(std::string module,const std::string& path) {
    for(char& ch:module)ch=char(std::tolower((unsigned char)ch));
    if(path.empty())staged_module_paths().erase(module);else staged_module_paths()[module]=path;
}
inline void clear_staged_module_paths() { staged_module_paths().clear(); }

template<class OwnershipCheck, class Stage>
inline bool stage_owned(bool signed_in, OwnershipCheck ownership_check, Stage stage) {
    return signed_in && ownership_check() && stage();
}
} // namespace x86
