#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# 66-prefixed PUSHAW/POPAW with fault-atomic frames, the display-only CreateDCW route, bounded read-only
# MSVC ThrowInfo decoding in the first-chance trace, and wall_ms= on PE32 heartbeat lines. ASan and UBSan.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
tmp=$(mktemp -d "${TMPDIR:-/tmp}/x86-pushaw-createdcw-diag.XXXXXX"); trap 'rm -rf "$tmp"' EXIT
"${CXX:-c++}" -std=c++17 -O1 -g -mno-red-zone -fsanitize=address,undefined -fno-sanitize-recover=undefined \
  -Wall -Wextra -Werror "$here/x86-pushaw-createdcw-diag.cpp" -o "$tmp/x86-pushaw-createdcw-diag"
out=$("$tmp/x86-pushaw-createdcw-diag") || { echo "X86-PUSHAW-CREATEDCW-DIAG FAIL"; echo "$out"; exit 1; }
echo "$out"
echo "X86-PUSHAW-CREATEDCW-DIAG PASS: 66 60/61 frames and faults; CreateDCW display contract; ThrowInfo trace; wall_ms="
