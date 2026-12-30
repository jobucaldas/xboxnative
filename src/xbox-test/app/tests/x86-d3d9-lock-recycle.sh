#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Builds and runs the guest lock recycling test under ASan and UBSan, then checks that x86_d3d9.h compiles clean on its
# own with g++ and clang++.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
host="$here/../host/x86"
tmp=$(mktemp -d "${TMPDIR:-/tmp}/x86-d3d9-lock-recycle.XXXXXX"); trap 'rm -rf "$tmp"' EXIT
# x86_win32.h has unused lambda captures that only clang reports (g++ ignores the flag).
flags=(-std=c++17 -O2 -Wall -Wextra -Werror -Wno-unused-lambda-capture)
"${CXX:-c++}" "${flags[@]}" -fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer \
  "$here/x86-d3d9-lock-recycle.cpp" -o "$tmp/x86-d3d9-lock-recycle"
"$tmp/x86-d3d9-lock-recycle"
printf '#include "x86_d3d9.h"\nint main() {}\n' > "$tmp/header.cpp"
for compiler in g++ clang++; do
  command -v "$compiler" > /dev/null || continue
  "$compiler" "${flags[@]}" -fsyntax-only -I"$host" "$tmp/header.cpp"
  echo "x86-d3d9-lock-recycle: header check passed with $compiler"
done
