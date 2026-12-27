#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Builds and runs the XAudio2 2.0-2.7 COM stand-in test (host/x86/x86_xaudio2.h) under ASan and UBSan, then checks that
# x86_xaudio2.h compiles clean with -Wconversion, -Wsign-conversion and -Wshadow (diagnostics located in the header only,
# since the older x86 headers are not -Wconversion clean).
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
host="$here/../host/x86"
tmp=$(mktemp -d "${TMPDIR:-/tmp}/x86-xaudio2.XXXXXX"); trap 'rm -rf "$tmp"' EXIT
"${CXX:-c++}" -std=c++17 -O1 -mno-red-zone -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer \
  "$here/x86-xaudio2.cpp" -o "$tmp/x86-xaudio2"
"$tmp/x86-xaudio2"
printf '#include "x86_xaudio2.h"\nint main() {}\n' > "$tmp/conv.cpp"
for compiler in g++ clang++; do
  command -v "$compiler" > /dev/null || continue
  "$compiler" -std=c++17 -O2 -Wall -Wextra -Wconversion -Wsign-conversion -Wshadow -fsyntax-only -I"$host" "$tmp/conv.cpp" > "$tmp/conv.log" 2>&1 \
    || { cat "$tmp/conv.log"; echo "x86-xaudio2: $compiler failed to compile the header" >&2; exit 1; }
  if grep -E 'x86_xaudio2\.h:[0-9]+:[0-9]+: (warning|error)' "$tmp/conv.log"; then echo "x86-xaudio2: $compiler diagnostics in x86_xaudio2.h" >&2; exit 1; fi
done
