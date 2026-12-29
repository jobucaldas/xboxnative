#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Builds and runs the atl100 registrar contract test under ASan and UBSan, then checks that x86_atl_registrar.h adds no
# -Wconversion -Wsign-conversion -Wshadow diagnostics on gcc and clang (older x86 headers are not clean, so only
# diagnostics located in that header count).
# Usage: x86-wic-registrar.sh [--with-donors <dir>]
#   default: needs no donor DLLs and no i686 toolchain.
#   --with-donors <dir>: also loads the real d3dx9_43.dll and windowscodecs.dll from <dir> (a runtime/x86 folder), checks
#   that DllRegisterServer runs once inside one registry batch, and decodes tiny PNG, BMP and JPEG images.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
host="$here/../host/x86"
args=()
case "${1:-}" in
  --with-donors) [[ -n ${2:-} && -d $2 ]] || { echo "x86-wic-registrar: --with-donors needs a directory" >&2; exit 2; }
                 args=(--with-donors "$2") ;;
  "") ;;
  *) echo "usage: x86-wic-registrar.sh [--with-donors <dir>]" >&2; exit 2 ;;
esac
tmp=$(mktemp -d "${TMPDIR:-/tmp}/x86-wic-registrar.XXXXXX"); trap 'rm -rf "$tmp"' EXIT
"${CXX:-c++}" -std=c++17 -O1 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer \
  "$here/x86-wic-registrar.cpp" -o "$tmp/x86-wic-registrar"
"$tmp/x86-wic-registrar" "${args[@]}"
printf '#include "x86_atl_registrar.h"\nint main() {}\n' > "$tmp/conv.cpp"
for compiler in g++ clang++; do
  command -v "$compiler" > /dev/null || continue
  "$compiler" -std=c++17 -O2 -Wall -Wextra -Wconversion -Wsign-conversion -Wshadow -fsyntax-only -I"$host" "$tmp/conv.cpp" > "$tmp/conv.log" 2>&1 \
    || { cat "$tmp/conv.log"; echo "x86-wic-registrar: $compiler failed to compile the header" >&2; exit 1; }
  if grep -E 'x86_atl_registrar\.h:[0-9]+:[0-9]+: (warning|error)' "$tmp/conv.log"; then echo "x86-wic-registrar: $compiler diagnostics in x86_atl_registrar.h" >&2; exit 1; fi
done
echo "x86-wic-registrar: header clean under g++ and clang++ (-Wconversion -Wsign-conversion -Wshadow)"
