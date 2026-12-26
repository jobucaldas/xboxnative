#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Offline check that PE32 thunk stubs render as dll!name in the fault text, the recent-EIP
# ring and the stack dump. Runs an in-memory i686 image, so it needs no cross compiler.
# Built with ASan and UBSan. Scratch files go under TMPDIR.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
tmp=$(mktemp -d "${TMPDIR:-/tmp}/x86-thunk-labels.XXXXXX"); trap 'rm -rf "$tmp"' EXIT
"${CXX:-c++}" -std=c++17 -O1 -g -mno-red-zone -Wall -Wextra -Werror \
  -fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer \
  "$here/x86-thunk-labels.cpp" -o "$tmp/x86-thunk-labels"
"$tmp/x86-thunk-labels"
