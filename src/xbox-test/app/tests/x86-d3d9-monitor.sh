#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Builds and runs the D3D9 monitor handle contract test under ASan and UBSan, then checks that x86_d3d9.h compiles
# clean with -Wconversion, -Wsign-conversion and -Wshadow outside the Windows-only COM block (diagnostics located in
# x86_d3d9.h only, since the older x86 headers are not -Wconversion clean).
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
host="$here/../host/x86"
tmp=$(mktemp -d "${TMPDIR:-/tmp}/x86-d3d9-monitor.XXXXXX"); trap 'rm -rf "$tmp"' EXIT
"${CXX:-c++}" -std=c++17 -O2 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer \
  "$here/x86-d3d9-monitor.cpp" -o "$tmp/x86-d3d9-monitor"
"$tmp/x86-d3d9-monitor"
printf '#include "x86_guest.h"\n#include "x86_d3d9.h"\nint main() {}\n' > "$tmp/conv.cpp"
for compiler in g++ clang++; do
  command -v "$compiler" > /dev/null || continue
  "$compiler" -std=c++17 -O2 -Wall -Wextra -Wconversion -Wsign-conversion -Wshadow -fsyntax-only -I"$host" "$tmp/conv.cpp" > "$tmp/conv.log" 2>&1 \
    || { cat "$tmp/conv.log"; echo "x86-d3d9-monitor: $compiler failed to compile the header" >&2; exit 1; }
  if grep -E 'x86_d3d9\.h:[0-9]+:[0-9]+: (warning|error)' "$tmp/conv.log"; then echo "x86-d3d9-monitor: $compiler diagnostics in x86_d3d9.h" >&2; exit 1; fi
done
