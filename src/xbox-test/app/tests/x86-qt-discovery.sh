#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Offline check of the module paths and file-route exports a Qt5 plugin search depends on; needs no donor DLLs or i686 toolchain.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
tmp=$(mktemp -d "${TMPDIR:-/tmp}/x86-qt-discovery.XXXXXX"); trap 'rm -rf "$tmp"' EXIT
"${CXX:-c++}" -std=c++17 -O1 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=undefined \
  "$here/x86-qt-discovery.cpp" -o "$tmp/x86-qt-discovery"
"$tmp/x86-qt-discovery" "$here/../host/x86/x86_play.h" "$here/../../uwph/kernel32/file_route.h"
