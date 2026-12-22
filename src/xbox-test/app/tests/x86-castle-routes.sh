#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Builds and runs the Castle Crashers, GTA IV, and Qt5 x86 route contract test under ASan and UBSan
set -euo pipefail

here="$(cd "$(dirname "$0")" && pwd)"
tmp=$(mktemp -d /tmp/x86-castle-routes.XXXXXX)
trap 'rm -rf "$tmp"' EXIT

"${CXX:-c++}" \
  -std=c++17 \
  -O2 \
  -Wall \
  -Wextra \
  -Werror \
  -fsanitize=address,undefined \
  -fno-sanitize-recover=undefined \
  "$here/x86-castle-routes.cpp" \
  -o "$tmp/x86-castle-routes"

"$tmp/x86-castle-routes"
