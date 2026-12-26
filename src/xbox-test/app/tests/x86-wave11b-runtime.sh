#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Offline check for the wave 11b runtime fixes: disk WriteFile, "=C:" environment names, non-blocking
# worker waits, the process snapshot and the DBT data-page generation. Runs in-memory i686 code, so it
# needs no cross compiler. Built with ASan and UBSan unless X86_WAVE11B_SANITIZE=0. Scratch files go
# under TMPDIR.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
tmp=$(mktemp -d "${TMPDIR:-/tmp}/x86-wave11b-runtime.XXXXXX"); trap 'rm -rf "$tmp"' EXIT
san=(-fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer)
[[ ${X86_WAVE11B_SANITIZE:-1} == 1 ]] || san=()
"${CXX:-c++}" -std=c++17 -O1 -g -pthread -mno-red-zone -Wall -Wextra -Werror ${san[@]+"${san[@]}"} \
  "$here/x86-wave11b-runtime.cpp" -o "$tmp/x86-wave11b-runtime"
"$tmp/x86-wave11b-runtime"
