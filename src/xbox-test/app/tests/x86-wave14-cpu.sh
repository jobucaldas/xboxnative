#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Offline check for the wave 14 interpreter items: 16-bit ModR/M addressing under the 0x67 prefix, and the x87 environment and state
# instructions FNSTENV, FLDENV, FNSAVE and FRSTOR (layouts, special values, masking, re-initialisation, fault atomicity). Runs
# in-memory i686 code, so it needs no cross compiler. Built with ASan and UBSan and -Wall -Wextra -Werror. Scratch files go under TMPDIR.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
tmp=$(mktemp -d "${TMPDIR:-/tmp}/x86-wave14-cpu.XXXXXX"); trap 'rm -rf "$tmp"' EXIT
"${CXX:-c++}" -std=c++17 -O1 -g -pthread -mno-red-zone -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=undefined \
  -fno-omit-frame-pointer "$here/x86-wave14-cpu.cpp" -o "$tmp/x86-wave14-cpu"
"$tmp/x86-wave14-cpu"
