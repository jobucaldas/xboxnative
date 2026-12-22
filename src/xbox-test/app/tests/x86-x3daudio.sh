#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Builds and runs the PE32 x3daudio1_7, mfplat and physxloader route tests under ASan and UBSan
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
tmp=$(mktemp -d /tmp/x86-x3daudio.XXXXXX); trap 'rm -rf "$tmp"' EXIT
"${CXX:-c++}" -std=c++17 -O2 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=undefined "$here/x86-x3daudio.cpp" -o "$tmp/x86-x3daudio"
"$tmp/x86-x3daudio"
