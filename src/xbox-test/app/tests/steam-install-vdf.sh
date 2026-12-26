#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Install script registry seeding under ASan and UBSan (issue #553).
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
work="$(mktemp -d "${TMPDIR:-/tmp}/steam-install-vdf.XXXXXX")"
trap 'rm -rf "$work"' EXIT
bin="$work/steam-install-vdf"
scratch="$work/scratch"
mkdir -p "$scratch"
"${CXX:-c++}" -std=c++17 -O1 -g -Wall -Wextra -Wconversion -Wsign-conversion -Wshadow -Werror \
  -fsanitize=address,undefined -fno-sanitize-recover=all \
  "$here/steam-install-vdf.cpp" -o "$bin"
"$bin" "$scratch"
