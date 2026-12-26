#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# steam_interfaces.txt scanner under ASan and UBSan (issue #532).
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
work="$(mktemp -d "${TMPDIR:-/tmp}/steam-interfaces-txt.XXXXXX")"
trap 'rm -rf "$work"' EXIT
bin="$work/steam-interfaces-txt"
scratch="$work/scratch"
mkdir -p "$scratch"
"${CXX:-c++}" -std=c++17 -O1 -g -Wall -Wextra -Wconversion -Wsign-conversion -Wshadow -Werror \
  -fsanitize=address,undefined -fno-sanitize-recover=all \
  "$here/steam-interfaces-txt.cpp" -o "$bin"
"$bin" "$scratch"
