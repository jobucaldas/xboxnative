#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Builds and runs the D3D8 bridge contract test under ASan and UBSan. The test includes only x86_d3d8.h, so
# -Wconversion, -Wsign-conversion and -Wshadow apply to the whole build, on gcc and clang. A missing compiler fails
# the script.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
tmp=$(mktemp -d "${TMPDIR:-/tmp}/x86-d3d8.XXXXXX"); trap 'rm -rf "$tmp"' EXIT
for compiler in g++ clang++; do
  if ! command -v "$compiler" > /dev/null; then
    echo "x86-d3d8: $compiler is required" >&2
    exit 1
  fi
  "$compiler" -std=c++17 -O1 -Wall -Wextra -Werror -Wconversion -Wsign-conversion -Wshadow -fsanitize=address,undefined \
    -fno-sanitize-recover=undefined -fno-omit-frame-pointer "$here/x86-d3d8.cpp" -o "$tmp/x86-d3d8-$compiler"
  "$tmp/x86-d3d8-$compiler"
done
