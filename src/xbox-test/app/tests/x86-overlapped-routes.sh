#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Builds and runs the OVERLAPPED, PathFindNextComponent, _filelength and CreateHalftonePalette contract test under ASan and
# UBSan. Scratch files go under TMPDIR.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
tmp=$(mktemp -d "${TMPDIR:-/tmp}/x86-overlapped-routes.XXXXXX"); trap 'rm -rf "$tmp"' EXIT
"${CXX:-c++}" -std=c++17 -O2 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=undefined \
  -fno-omit-frame-pointer "$here/x86-overlapped-routes.cpp" -o "$tmp/x86-overlapped-routes"
"$tmp/x86-overlapped-routes"
