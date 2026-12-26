#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Offline check for the wave 13 CPU and CRT items: segment register moves (0x8C, 0x8E), splitting of DBT blocks whose
# translation outgrows one page, and the msvcrt.dll mbstowcs and _stricoll routes. Runs in-memory i686 code, so it
# needs no cross compiler. Built with ASan and UBSan unless X86_WAVE13_SANITIZE=0. Scratch files go under TMPDIR.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
tmp=$(mktemp -d "${TMPDIR:-/tmp}/x86-wave13-cpu-crt.XXXXXX"); trap 'rm -rf "$tmp"' EXIT
san=(-fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer)
[[ ${X86_WAVE13_SANITIZE:-1} == 1 ]] || san=()
"${CXX:-c++}" -std=c++17 -O1 -g -pthread -mno-red-zone -Wall -Wextra -Werror ${san[@]+"${san[@]}"} \
  "$here/x86-wave13-cpu-crt.cpp" -o "$tmp/x86-wave13-cpu-crt"
"$tmp/x86-wave13-cpu-crt"
