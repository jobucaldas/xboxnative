#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Build and launch the native PC UI runner (SDL3 with SDL2 fallback, or --headless)
set -euo pipefail

print_usage() {
  cat <<'EOF'
usage: ui-pc [options]

options:
  --headless            Render frames without opening a window
  --script <actions>    Comma/space-separated actions (e.g. "down,right,a,g,b")
  --steam-local         Load local Steam library read-only (no account data)
  --steam-root <path>   Explicit Steam root path to load read-only
  --out-dir <dir>       Output directory for headless PNG frames
  --width <w>           Initial window width (default 1280)
  --height <h>          Initial window height (default 720)
  --assets-dir <dir>    Directory with stb_truetype.h and selawk*.ttf
  -h, --help            Show this help message

controls:
  Arrows / WASD         D-pad navigation
  Enter / Z             A (Select / Confirm)
  Esc / X               B (Back / Cancel)
  C / V                 X / Y
  Q / E                 LB / RB
  Tab / M               Menu (Manage)
  Backspace / G / F1    Toggle in-game Guide overlay (Backspace edits Search)
  F12                   Save a PNG screenshot to --out-dir
EOF
}

for arg in "$@"; do
  case "$arg" in
    -h|--help)
      print_usage
      exit 0
      ;;
  esac
done

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
app="$(cd "$here/.." && pwd)"
root="$(cd "$app/../../.." && pwd)"
assets="$root/out/ui-assets"

[[ -f $assets/stb_truetype.h && -f $assets/selawk.ttf && -f $assets/selawksb.ttf && -f $assets/selawkb.ttf ]] ||
  bash "$root/src/tools/fetch-ui-assets.sh" "$assets"

sdl_flags=()
sdl_libs=()
if pkg-config --exists sdl3 2>/dev/null; then
  sdl_flags=(-DUI_PC_USE_SDL3 $(pkg-config --cflags sdl3))
  sdl_libs=($(pkg-config --libs sdl3))
elif pkg-config --exists sdl2 2>/dev/null; then
  sdl_flags=(-DUI_PC_USE_SDL2 $(pkg-config --cflags sdl2))
  sdl_libs=($(pkg-config --libs sdl2))
else
  echo "ui-pc: SDL3 or SDL2 development files not found (install libsdl3-dev or libsdl2-dev)" >&2
  exit 2
fi

build_dir="$root/out/ui-pc"
mkdir -p "$build_dir"
bin="$build_dir/ui-pc"

needs_build=0
if [[ ! -x $bin ]]; then
  needs_build=1
elif [[ $here/ui-pc.cpp -nt $bin || $here/ui-pc.sh -nt $bin ]] ||
     [[ -n "$(find "$app" -name '*.h' -newer "$bin" -print -quit)" ]]; then
  needs_build=1
fi

if [[ $needs_build -eq 1 ]]; then
  "${CXX:-c++}" -std=c++17 -O2 -Wall -Wextra -Werror \
    "${sdl_flags[@]}" -I"$assets" -I"$app" \
    "$here/ui-pc.cpp" "${sdl_libs[@]}" -o "$bin"
fi

export UI_PC_ASSETS="$assets"
exec "$bin" "$@"
