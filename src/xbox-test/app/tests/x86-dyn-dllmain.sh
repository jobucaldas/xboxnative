#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Offline check that a dynamic LoadLibrary attaches dependencies first (once each) and that msvcrt's legacy
# locale variables are writable data cells, under ASan and UBSan. Needs no donor DLLs or i686 toolchain.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
tmp=$(mktemp -d "${TMPDIR:-/tmp}/x86-dyn-dllmain.XXXXXX"); trap 'rm -rf "$tmp"' EXIT
"${CXX:-c++}" -std=c++17 -O1 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=undefined \
  "$here/x86-dyn-dllmain.cpp" -o "$tmp/x86-dyn-dllmain"
"$tmp/x86-dyn-dllmain"
