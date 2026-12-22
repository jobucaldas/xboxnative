#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Builds and runs the Wave 4D gdi32, advapi32, and ws2_32 route test under ASan and UBSan
set -euo pipefail

here="$(cd "$(dirname "$0")" && pwd)"
tmp=$(mktemp -d /tmp/x86-gdi-advapi-ws2.XXXXXX)
trap 'rm -rf "$tmp"' EXIT

"${CXX:-c++}" \
    -std=c++17 \
    -O2 \
    -Wall \
    -Wextra \
    -Werror \
    -fsanitize=address,undefined \
    -fno-sanitize-recover=undefined \
    "$here/x86-gdi-advapi-ws2.cpp" \
    -o "$tmp/x86-gdi-advapi-ws2"

"$tmp/x86-gdi-advapi-ws2"
