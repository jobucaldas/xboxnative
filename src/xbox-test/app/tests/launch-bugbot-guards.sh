#!/usr/bin/env bash
# Source guards for the launcher and PE32 host adapter
# Usage: launch-bugbot-guards.sh [path/to/launch.h] [path/to/x86_host.cpp]
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
src=${1:-$here/../launch.h}
x86_src=${2:-$here/../x86_host.cpp}
fail=0
has() { grep -Fq -- "$2" "${3:-$src}" || { echo "launch-bugbot-guards: missing: $1" >&2; fail=1; }; }
lacks() { grep -Fq -- "$2" "$src" "${@:3}" && { echo "launch-bugbot-guards: still present: $1" >&2; fail=1; } || true; }
count() { local n; n=$(grep -Fc -- "$2" "${4:-$src}" || true); [[ $n -eq $3 ]] || { echo "launch-bugbot-guards: $1: found $n, want $3" >&2; fail=1; }; }

lacks "exe name narrowed by low byte" 'std::string(exe.begin(),exe.end())'
has "exe name narrowed with narrow()" 'imports.report(play_runtime::narrow(exe),"x86")'
lacks "cwd failure uses dummy guest path" '__x86_guard_cwd_unavailable__'
has "cwd failure denies" 'if(!n||n>=32768)return false;'
lacks "window class proc returns 0" '[](HWND,UINT,WPARAM,LPARAM)->LRESULT{return 0;}' "$x86_src"
has "window class proc defers to uwph DefWindowProcW" 'GetProcAddress(records,"DefWindowProcW")' "$x86_src"
lacks "unmap calls host glUnmapBuffer" 'unmap=pointer("glUnmapBuffer")' "$x86_src"
has "unmap returns GL_TRUE after copy-back" 'q.result=1;return; // GL_TRUE' "$x86_src"
has "cached client requires completed stamp" 'return read_bytes(stamp).size()==64&&'
count "stamp cleared before partial store" 'DeleteFileW(stamp.c_str()); // rewritten only' 2
has "failed genuine probe clears SteamPath" 'if(!ok)SetEnvironmentVariableW(L"SteamPath",nullptr);'
count "PE32 route initialises registry" 'regb::init(g_dir,lp_sink); // guest registry (PlayerPrefs) for the PE32 route too' 1
count "native, managed and x86 GL routes probe Wine donor" 'if(!donor_pe::probe(lp_sink))' 3
count "native, managed and x86 GL routes wire donor resolver" 'mlp::donor_resolve=donor_pe::exported;' 3
count "managed route pins FNA3D to D3D11 via RAII" 'fna_driver::Scope fnaDriver;' 1
count "SEH wrapper releases the FNA3D pin after __except" 'fna_driver::release_all();' 1
has "managed route logs the effective FNA3D driver" 'fna3d=%s'
has "launch.h includes the FNA driver helper" '#include "host/fna_driver.h"'
lacks "PE32 Mesa loaded by the system loader (binds system user32/gdi32, not the record DCs)" 'LoadPackagedLibrary(L"runtime\\opengl32.dll"' "$x86_src"
lacks "PE32 Mesa loaded through the packaged loader callback" 'load_packaged(L"runtime\\opengl32.dll"' "$x86_src"
lacks "PE32 GL proc lookup through a system-loaded Mesa handle" 'GetProcAddress(mesa,' "$x86_src"
has "PE32 Mesa mapped through Play's loader" 'play_runtime::map_opengl_runtime(package,lp_sink)'
has "launcher passes its Mesa mapper and GL resolver" 'x86_mesa_map, play_runtime::openglExport'
has "PE32 GL lookup uses the passed Mesa mapper" 'map=bindings.map_mesa,gl_export=bindings.gl_export' "$x86_src"
count "PE32 GL proc lookup maps Mesa before resolving" '            map();' 1 "$x86_src"
has "PE32 wglGetProcAddress fallback resolves through Play's loader" 'gl_export("wglGetProcAddress")' "$x86_src"
grep -Fq 'static HMODULE map_opengl_runtime(' "$here/../host/play_runtime.h" || { echo "launch-bugbot-guards: missing: play_runtime maps opengl32 for the PE32 route" >&2; fail=1; }
has "staged x86 Steam DLL reports its staged module path" 'x86::set_staged_module_path(wrapped?"steamclient.dll":"steam_api.dll",play_runtime::narrow(target));'
count "staged module paths cleared before and after the PE32 run" 'x86::clear_staged_module_paths();' 2
has "lobby tap needs a signed-in CM session" 'if(!session||!session->up||session->anon||!session->steamid) {'
count "lobby tap started once, inside the ownership-gated block" 'try{matchmaking_start(c.appid);}catch(...){lp_sink("STEAM lobbies: tap did not start");}' 1
count "lobby tap cleared in the final sync" 'try{matchmaking_end();}catch(...){}' 1
has "lobby pushes are routed to the tap by the shared CM push handler" 'play_runtime::matchmaking_push(m.emsg,m.body);'
has "lobby chat and game-server sets are sent without waiting for an answer" 'emsg==steam_lobbies::SendLobbyChatMsg||emsg==steam_lobbies::SetLobbyGameServer'
grep -Fq 'matchmakingHub.reset();' "$here/../host/play_runtime.h" || { echo "launch-bugbot-guards: missing: reset_launch_config clears matchmakingHub per launch" >&2; fail=1; }
grep -Fq 'steam_interfaces::reset();' "$here/../host/play_runtime.h" || { echo "launch-bugbot-guards: missing: reset_launch_config clears the interface inventory per launch" >&2; fail=1; }
grep -Fq 'key=="avrt.dll"' "$here/../host/play_runtime.h" || { echo "launch-bugbot-guards: missing: audioBackendLoaded watches avrt.dll" >&2; fail=1; }

if [[ $fail -ne 0 ]]; then exit 1; fi
echo "launch-bugbot-guards: PASS ($src)"
