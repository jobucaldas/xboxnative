#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Builds and runs the XACT 3.7 engine activation test (CoCreateInstance, IXACT3Engine vtable) under ASan and UBSan
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
tmp=$(mktemp -d "${TMPDIR:-/tmp}/x86-xact.XXXXXX"); trap 'rm -rf "$tmp"' EXIT
"${CXX:-c++}" -std=c++17 -O1 -mno-red-zone -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=undefined "$here/x86-xact.cpp" -o "$tmp/x86-xact"
"$tmp/x86-xact"
