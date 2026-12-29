#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Builds and runs the x86_msvcrt_ext4.h contract test under ASan and UBSan, then checks that x86_msvcrt_ext4.h
# adds no -Wconversion, -Wsign-conversion or -Wshadow diagnostics on g++ and clang++. Only diagnostics located in
# x86_msvcrt_ext4.h count, because older headers are not clean under those flags.
set -euo pipefail

here="$(cd "$(dirname "$0")" && pwd)"
host="$here/../host/x86"
base="${TMPDIR:-/tmp}"
mkdir -p "$base"
tmp=$(mktemp -d "$base/x86-msvcrt-ext4.XXXXXX")
trap 'rm -rf "$tmp"' EXIT

"${CXX:-c++}" \
  -std=c++17 \
  -O2 \
  -Wall \
  -Wextra \
  -Werror \
  -fsanitize=address,undefined \
  -fno-sanitize-recover=undefined \
  -fno-omit-frame-pointer \
  "$here/x86-msvcrt-ext4.cpp" \
  -o "$tmp/x86-msvcrt-ext4"

"$tmp/x86-msvcrt-ext4"

printf '#include "x86_msvcrt_ext4.h"\nint main() {}\n' > "$tmp/conv.cpp"
for compiler in g++ clang++; do
  if ! command -v "$compiler" > /dev/null; then
    echo "x86-msvcrt-ext4: $compiler is required for the header check" >&2
    exit 1
  fi

  if ! "$compiler" \
    -std=c++17 \
    -O2 \
    -Wall \
    -Wextra \
    -Wconversion \
    -Wsign-conversion \
    -Wshadow \
    -fsyntax-only \
    -I"$host" \
    "$tmp/conv.cpp" > "$tmp/conv.log" 2>&1; then
    echo "x86-msvcrt-ext4: $compiler failed to compile the header" >&2
    tail -n 40 "$tmp/conv.log" >&2
    exit 1
  fi

  if grep -E 'x86_msvcrt_ext4\.h:[0-9]+:[0-9]+: (warning|error)' "$tmp/conv.log"; then
    echo "x86-msvcrt-ext4: $compiler diagnostics in x86_msvcrt_ext4.h" >&2
    exit 1
  fi
done

echo "x86-msvcrt-ext4: header is clean under -Wconversion -Wsign-conversion -Wshadow (g++ and clang++)"
