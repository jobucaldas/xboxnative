#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
root="$(cd "$here/../../.." && pwd)"
app="$root/src/xbox-test/app"
out="${1:-$root/out/steamdl-cli}"
mkdir -p "$out"
cc="${CC:-cc}"
cxx="${CXX:-c++}"
read -ra pkg_cflags <<< "$(pkg-config --cflags libcurl openssl zlib libzstd)"
read -ra pkg_libs <<< "$(pkg-config --libs libcurl openssl zlib libzstd)"
"$cc" -O2 -Wall -c "$app/vendor/lzma/LzmaDec.c" -o "$out/LzmaDec.o"
"$cxx" -std=c++17 -O2 -Wall -Wextra -c "$app/qrcodegen.cpp" -o "$out/qrcodegen.o"
"$cxx" -std=c++17 -O2 -Wall -Wextra -pthread -I"$app" "${pkg_cflags[@]}" \
  "$here/main.cpp" "$out/LzmaDec.o" "$out/qrcodegen.o" "${pkg_libs[@]}" -pthread -o "$out/steamdl-cli"
echo "BUILT $out/steamdl-cli"
