#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Offline check for the wave 12 runtime fixes: repeated finite worker waits, the legacy MMX instructions, the wide
# process enumeration and the D3D9 mode/device-type trace sinks. Runs in-memory i686 code, so it needs no cross
# compiler. Built with ASan and UBSan unless X86_WAVE12_SANITIZE=0. Scratch files go under TMPDIR.
# The D3D9 COM methods are compiled only for Windows. When a MinGW clang++ is on PATH (X86_WAVE12_MINGW_CXX or
# x86_64-w64-mingw32-clang++), the Windows-only code in x86_d3d9.h is also syntax-checked here; the trace helper they
# call is exercised at run time on every host.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
tmp=$(mktemp -d "${TMPDIR:-/tmp}/x86-wave12-runtime-mmx.XXXXXX"); trap 'rm -rf "$tmp"' EXIT
san=(-fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer)
[[ ${X86_WAVE12_SANITIZE:-1} == 1 ]] || san=()
"${CXX:-c++}" -std=c++17 -O1 -g -pthread -mno-red-zone -Wall -Wextra -Werror ${san[@]+"${san[@]}"} \
  "$here/x86-wave12-runtime-mmx.cpp" -o "$tmp/x86-wave12-runtime-mmx"
"$tmp/x86-wave12-runtime-mmx"
win_cxx="${X86_WAVE12_MINGW_CXX:-$(command -v x86_64-w64-mingw32-clang++ || true)}"
if [[ -n $win_cxx ]]; then
  # The desktop MinGW target cannot build the UWP-only route headers x86_play.h pulls in, so only diagnostics that
  # point into x86_d3d9.h decide this check.
  printf '#include "%s/../host/x86/x86_play.h"\nint main() { return 0; }\n' "$here" > "$tmp/d3d9-windows.cpp"
  "$win_cxx" -std=c++17 -fsyntax-only -Wall -Wextra "$tmp/d3d9-windows.cpp" > "$tmp/d3d9-windows.log" 2>&1 || true
  # A fatal error (such as a missing header) stops the parse before x86_d3d9.h, so it must not pass vacuously.
  if grep -E 'fatal error:' "$tmp/d3d9-windows.log"; then
    echo "x86-wave12-runtime-mmx: the Windows syntax check stopped on a fatal error" >&2; exit 1
  fi
  if grep -E 'x86_d3d9\.h:[0-9]+:[0-9]+: (error|warning)' "$tmp/d3d9-windows.log"; then
    echo "x86-wave12-runtime-mmx: x86_d3d9.h does not compile cleanly for Windows" >&2; exit 1
  fi
  echo "x86-wave12-runtime-mmx: x86_d3d9.h syntax-checked for Windows with $win_cxx"
else
  echo "x86-wave12-runtime-mmx: no MinGW clang++ on PATH, skipped the Windows syntax check of x86_d3d9.h"
fi
