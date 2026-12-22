#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Builds and runs the offline Qt5/misc PE32 route contract test under ASan and UBSan.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
tmp=$(mktemp -d "${TMPDIR:-/tmp}/x86-qt-misc-routes.XXXXXX"); trap 'rm -rf "$tmp"' EXIT
"${CXX:-c++}" -std=c++17 -O2 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=undefined \
  -fno-omit-frame-pointer "$here/x86-qt-misc-routes.cpp" "$here/../x86_host.cpp" -o "$tmp/x86-qt-misc-routes"
"$tmp/x86-qt-misc-routes"
