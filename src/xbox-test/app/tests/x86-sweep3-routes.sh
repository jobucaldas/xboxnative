#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Builds and runs the Sweep #3 route contract test under ASan and UBSan, then checks that the new header adds no
# -Wconversion or -Wsign-conversion diagnostics on gcc and clang. The older x86 headers are not -Wconversion clean,
# so only diagnostics located in x86_sweep3_routes.h count.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
host="$here/../host/x86"
tmp=$(mktemp -d /tmp/x86-sweep3-routes.XXXXXX); trap 'rm -rf "$tmp"' EXIT
"${CXX:-c++}" -std=c++17 -O2 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer \
  "$here/x86-sweep3-routes.cpp" -o "$tmp/x86-sweep3-routes"
"$tmp/x86-sweep3-routes"
printf '#include "x86_sweep3_routes.h"\nint main() {}\n' > "$tmp/conv.cpp"
for compiler in g++ clang++; do
  command -v "$compiler" > /dev/null || continue
  # The exit status gates the check: a compile error fails the script. Warnings from the older headers are expected.
  if ! "$compiler" -std=c++17 -O2 -Wall -Wextra -Wconversion -Wsign-conversion -Wshadow -fsyntax-only -I"$host" "$tmp/conv.cpp" > "$tmp/conv.log" 2>&1; then
    echo "x86-sweep3-routes: $compiler failed to compile the header" >&2
    tail -n 40 "$tmp/conv.log" >&2
    exit 1
  fi
  if grep -E 'x86_sweep3_routes\.h:[0-9]+:[0-9]+: (warning|error)' "$tmp/conv.log"; then
    echo "x86-sweep3-routes: $compiler diagnostics in x86_sweep3_routes.h" >&2
    exit 1
  fi
done
echo "x86-sweep3-routes: header is clean under -Wconversion -Wsign-conversion -Wshadow (gcc and clang where present)"
