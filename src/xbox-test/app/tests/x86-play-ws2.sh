#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Builds the i686 Winsock guest and Win64 host test runner and executes under Wine.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
cc32="${I686_CC:-$(command -v i686-w64-mingw32-gcc || true)}"
if [[ -z $cc32 ]]; then
  cc32=$(ls -d /nix/store/*-i686-w64-mingw32-gcc-wrapper-*/bin/i686-w64-mingw32-gcc 2>/dev/null | head -n1 || true)
fi
[[ -n $cc32 ]] || { echo "x86-play-ws2 FAIL: need i686-w64-mingw32-gcc" >&2; exit 1; }
cc64="${X86_64_CXX:-$(command -v x86_64-w64-mingw32-g++ || true)}"
if [[ -z $cc64 ]]; then
  cc64=$(ls -d /nix/store/*-x86_64-w64-mingw32-gcc-wrapper-*/bin/x86_64-w64-mingw32-g++ 2>/dev/null | head -n1 || true)
fi
[[ -n $cc64 ]] || { echo "x86-play-ws2 FAIL: need x86_64-w64-mingw32-g++" >&2; exit 1; }
wine="${WINE:-$(command -v wine || true)}"
[[ -n $wine ]] || { echo "x86-play-ws2 FAIL: Wine not found" >&2; exit 1; }

tmp=$(mktemp -d "${TMPDIR:-/tmp}/x86-play-ws2.XXXXXX")
cleanup() {
  if [[ -d "$tmp/wine-prefix" ]] && command -v "${WINESERVER:-wineserver}" >/dev/null 2>&1; then
    WINEPREFIX="$tmp/wine-prefix" "${WINESERVER:-wineserver}" -k >/dev/null 2>&1 || true
  fi
  rm -rf "$tmp" || true
}
trap cleanup EXIT
extra64=()
for d in /nix/store/*-mcfgthread-x86_64-w64-mingw32-*-dev/include; do [[ -d $d ]] && extra64+=("-I$d"); done
for d in /nix/store/*-mcfgthread-x86_64-w64-mingw32-*/lib; do [[ -d $d ]] && extra64+=("-L$d"); done

"$cc32" -O1 -Wall -Wextra -Werror -Wno-cast-function-type -nostdlib -Wl,--entry,entry@0 -Wl,--subsystem,console \
  -o "$tmp/x86-play-ws2-guest.exe" "$here/x86-play-ws2-guest.c" -lkernel32 -lws2_32
"$cc64" -std=c++17 -O1 -mno-red-zone -Wa,-mbig-obj -Wall -Wextra -Werror \
  -Wno-error=cast-function-type -Wno-error=misleading-indentation -Wno-error=unused-parameter -Wno-error=sign-compare \
  "${extra64[@]}" -static -static-libgcc -static-libstdc++ \
  "$here/x86-play-ws2.cpp" -o "$tmp/x86-play-ws2.exe" -lws2_32

if [[ -z ${WINEPREFIX:-} ]]; then
  export WINEPREFIX="$tmp/wine-prefix"
  mkdir -p "$WINEPREFIX"
fi
WINEDEBUG=-all "$wine" "$tmp/x86-play-ws2.exe" "Z:${tmp//\//\\}\\x86-play-ws2-guest.exe" | tr -d '\r'
exit "${PIPESTATUS[0]}"
