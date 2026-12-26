#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# 66-prefixed PUSH/POP/PUSHFW/POPFW/imm16 stack deltas, and SEH delivery of privileged-instruction and
# breakpoint exceptions (caught and uncaught), built with ASan and UBSan. Deterministic, console-free.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
tmp=$(mktemp -d "${TMPDIR:-/tmp}/x86-push16-seh.XXXXXX"); trap 'rm -rf "$tmp"' EXIT
"${CXX:-c++}" -std=c++17 -O1 -g -mno-red-zone -fsanitize=address,undefined -fno-sanitize-recover=undefined \
  -Wall -Wextra -Werror "$here/x86-push16-seh.cpp" -o "$tmp/x86-push16-seh"
out=$("$tmp/x86-push16-seh") || { echo "X86-PUSH16-SEH FAIL"; echo "$out"; exit 1; }
echo "$out"
echo "X86-PUSH16-SEH PASS: 66 push/pop/pushf/popf/imm16 ESP and EIP deltas; privileged and breakpoint SEH delivery"
