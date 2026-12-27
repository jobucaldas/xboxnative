#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Builds and runs the DirectInput8 COM tests (host/x86/x86_dinput8.h) under ASan and UBSan. Then checks that x86_dinput8.h
# is clean with -Wconversion, -Wsign-conversion and -Wshadow under g++ and clang++, and that x86_dinput8.h and x86_d3d9.h
# compile for Windows with a MinGW clang++ when one is on PATH. The D3D9 Ex bridge needs the real D3D9 shim at run time,
# so it is covered by the Windows x86-d3d9 test. Here it is covered by the syntax check and the slot audit in that test.
# Scratch files go under TMPDIR.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
host="$here/../host/x86"
tmp=$(mktemp -d "${TMPDIR:-/tmp}/x86-wave14b-com.XXXXXX"); trap 'rm -rf "$tmp"' EXIT
san=(-fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer)
"${CXX:-c++}" -std=c++17 -O1 -g -mno-red-zone -Wall -Wextra -Werror "${san[@]}" \
  "$here/x86-wave14b-com.cpp" -o "$tmp/x86-wave14b-com"
"$tmp/x86-wave14b-com"
printf '#include "x86_win32.h"\n#include "x86_pe.h"\n#include "x86_dinput8.h"\nint main() { return 0; }\n' > "$tmp/conv.cpp"
for compiler in g++ clang++; do
  command -v "$compiler" > /dev/null || continue
  "$compiler" -std=c++17 -O2 -Wall -Wextra -Wconversion -Wsign-conversion -Wshadow -fsyntax-only -I"$host" "$tmp/conv.cpp" > "$tmp/conv.log" 2>&1 \
    || { cat "$tmp/conv.log"; echo "x86-wave14b-com: $compiler failed to compile the header" >&2; exit 1; }
  if grep -E 'x86_dinput8\.h:[0-9]+:[0-9]+: (warning|error)' "$tmp/conv.log"; then echo "x86-wave14b-com: $compiler diagnostics in x86_dinput8.h" >&2; exit 1; fi
  echo "x86-wave14b-com: $compiler header gate clean for x86_dinput8.h"
done
win_cxx="${X86_WAVE14B_MINGW_CXX:-$(command -v x86_64-w64-mingw32-clang++ || true)}"
if [[ -n $win_cxx ]]; then
  printf '#include "x86_win32.h"\n#include "x86_pe.h"\n#include "x86_dinput8.h"\n#include "x86_d3d9.h"\nint main() { return 0; }\n' > "$tmp/win.cpp"
  "$win_cxx" -std=c++17 -fsyntax-only -Wall -Wextra -I"$host" "$tmp/win.cpp" > "$tmp/win.log" 2>&1 || true
  # A fatal error stops the parse before the headers, so it must not pass vacuously.
  if grep -E 'fatal error:' "$tmp/win.log"; then
    echo "x86-wave14b-com: the Windows syntax check stopped on a fatal error" >&2; exit 1
  fi
  if grep -E 'x86_(dinput8|d3d9)\.h:[0-9]+:[0-9]+: (error|warning)' "$tmp/win.log"; then
    echo "x86-wave14b-com: x86_dinput8.h or x86_d3d9.h does not compile cleanly for Windows" >&2; exit 1
  fi
  echo "x86-wave14b-com: x86_dinput8.h and x86_d3d9.h syntax-checked for Windows with $win_cxx"
else
  echo "x86-wave14b-com: no MinGW clang++ on PATH, skipped the Windows syntax check"
fi
