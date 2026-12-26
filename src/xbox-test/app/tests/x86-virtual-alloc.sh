#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Offline checks for the PE32 VirtualAlloc lifecycle (64 KiB granularity,
# MEM_RELEASE, sub-range MEM_DECOMMIT, re-reserve, 4 GiB edges). Needs no cross
# compiler. Built with ASan and UBSan unless X86_VIRTUAL_ALLOC_SANITIZE=0.
# Scratch files go under TMPDIR.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
tmp=$(mktemp -d "${TMPDIR:-/tmp}/x86-virtual-alloc.XXXXXX"); trap 'rm -rf "$tmp"' EXIT
san=(-fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer)
[[ ${X86_VIRTUAL_ALLOC_SANITIZE:-1} == 1 ]] || san=()
"${CXX:-c++}" -std=c++17 -O1 -g -mno-red-zone -Wall -Wextra -Werror ${san[@]+"${san[@]}"} \
  "$here/x86-virtual-alloc.cpp" -o "$tmp/x86-virtual-alloc"
"$tmp/x86-virtual-alloc"
