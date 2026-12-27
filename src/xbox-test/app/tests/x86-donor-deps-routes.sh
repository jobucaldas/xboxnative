#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Builds and runs the donor dependency route contract test under ASan and UBSan, then checks that the new header adds no
# -Wconversion, -Wsign-conversion or -Wshadow diagnostics on gcc and clang. Only diagnostics located in
# x86_donor_deps_routes.h count, because the older x86 headers are not -Wconversion clean. A missing compiler fails the script.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
host="$here/../host/x86"
base="${TMPDIR:-/tmp}"
mkdir -p "$base"
tmp=$(mktemp -d "$base/x86-donor-deps-routes.XXXXXX"); trap 'rm -rf "$tmp"' EXIT
"${CXX:-c++}" -std=c++17 -O2 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=undefined \
  -fno-omit-frame-pointer "$here/x86-donor-deps-routes.cpp" -o "$tmp/x86-donor-deps-routes"
"$tmp/x86-donor-deps-routes"
printf '#include "x86_donor_deps_routes.h"\nint main() {}\n' > "$tmp/conv.cpp"
for compiler in g++ clang++; do
  if ! command -v "$compiler" > /dev/null; then
    echo "x86-donor-deps-routes: $compiler is required for the header check" >&2
    exit 1
  fi
  # The exit status gates the check: a compile error fails the script. Warnings from the older headers are expected.
  if ! "$compiler" -std=c++17 -O2 -Wall -Wextra -Wconversion -Wsign-conversion -Wshadow -fsyntax-only -I"$host" "$tmp/conv.cpp" > "$tmp/conv.log" 2>&1; then
    echo "x86-donor-deps-routes: $compiler failed to compile the header" >&2
    tail -n 40 "$tmp/conv.log" >&2
    exit 1
  fi
  if grep -E 'x86_donor_deps_routes\.h:[0-9]+:[0-9]+: (warning|error)' "$tmp/conv.log"; then
    echo "x86-donor-deps-routes: $compiler diagnostics in x86_donor_deps_routes.h" >&2
    exit 1
  fi
done
echo "x86-donor-deps-routes: header is clean under -Wconversion -Wsign-conversion -Wshadow (gcc and clang)"
