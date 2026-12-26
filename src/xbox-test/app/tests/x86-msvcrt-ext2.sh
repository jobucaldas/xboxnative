#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Builds and runs the second msvcrt.dll extension route contract test under ASan and UBSan, then checks that the new
# header adds no -Wconversion, -Wsign-conversion or -Wshadow diagnostics on gcc and clang. The older x86 headers are not
# clean under those flags, so only diagnostics located in x86_msvcrt_ext2.h count. Scratch files go under TMPDIR.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
host="$here/../host/x86"
tmp=$(mktemp -d "${TMPDIR:-/tmp}/x86-msvcrt-ext2.XXXXXX"); trap 'rm -rf "$tmp"' EXIT
"${CXX:-c++}" -std=c++17 -O2 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer \
  "$here/x86-msvcrt-ext2.cpp" -o "$tmp/x86-msvcrt-ext2"
"$tmp/x86-msvcrt-ext2"
printf '#include "x86_msvcrt_ext2.h"\nint main() {}\n' > "$tmp/conv.cpp"
ran=0
for compiler in g++ clang++; do
  command -v "$compiler" > /dev/null || continue
  ran=$((ran + 1))
  # The exit status gates the check: a compile error fails the script. Warnings from the older headers are expected.
  if ! "$compiler" -std=c++17 -O2 -Wall -Wextra -Wconversion -Wsign-conversion -Wshadow -fsyntax-only -I"$host" "$tmp/conv.cpp" > "$tmp/conv.log" 2>&1; then
    echo "x86-msvcrt-ext2: $compiler failed to compile the header" >&2
    tail -n 40 "$tmp/conv.log" >&2
    exit 1
  fi
  if grep -E 'x86_msvcrt_ext2\.h:[0-9]+:[0-9]+: (warning|error)' "$tmp/conv.log"; then
    echo "x86-msvcrt-ext2: $compiler diagnostics in x86_msvcrt_ext2.h" >&2
    exit 1
  fi
done
if [ "$ran" -eq 0 ]; then
  echo "x86-msvcrt-ext2: neither g++ nor clang++ is available for the warning check" >&2
  exit 1
fi
echo "x86-msvcrt-ext2: header is clean under -Wconversion -Wsign-conversion -Wshadow ($ran compiler(s))"
