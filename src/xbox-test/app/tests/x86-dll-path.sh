#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Offline check of app-root-relative DLL paths (nested plugin directories): path policy plus
# LoadLibrary/GetModuleHandle/FreeLibrary key agreement; needs no donor DLLs or i686 toolchain.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
tmp=$(mktemp -d "${TMPDIR:-/tmp}/x86-dll-path.XXXXXX"); trap 'rm -rf "$tmp"' EXIT
"${CXX:-c++}" -std=c++17 -O1 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=undefined \
  "$here/x86-dll-path.cpp" -o "$tmp/x86-dll-path"
"$tmp/x86-dll-path"
