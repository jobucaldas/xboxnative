#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Builds and runs the headless modal dialog contract test under ASan and UBSan, then checks that the new header adds no
# -Wconversion, -Wsign-conversion or -Wshadow diagnostics on gcc and clang (the older x86 headers are not clean, so only
# diagnostics located in x86_dialog_headless.h count).
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
host="$here/../host/x86"
tmp=$(mktemp -d /tmp/x86-dialog-headless.XXXXXX); trap 'rm -rf "$tmp"' EXIT
"${CXX:-c++}" -std=c++17 -O1 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer \
  "$here/x86-dialog-headless.cpp" -o "$tmp/x86-dialog-headless"
"$tmp/x86-dialog-headless"
printf '#include "x86_dialog_headless.h"\nint main() {}\n' > "$tmp/conv.cpp"
for compiler in g++ clang++; do
  command -v "$compiler" > /dev/null || continue
  "$compiler" -std=c++17 -O2 -Wall -Wextra -Wconversion -Wsign-conversion -Wshadow -fsyntax-only -I"$host" "$tmp/conv.cpp" > "$tmp/conv.log" 2>&1 \
    || { cat "$tmp/conv.log"; echo "x86-dialog-headless: $compiler failed to compile the header" >&2; exit 1; }
  if grep -E 'x86_dialog_headless\.h:[0-9]+:[0-9]+: (warning|error)' "$tmp/conv.log"; then echo "x86-dialog-headless: $compiler diagnostics in x86_dialog_headless.h" >&2; exit 1; fi
done
