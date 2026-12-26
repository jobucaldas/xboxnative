#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Offline checks for PE32 performance guards (page protection, DBT cache
# invalidation, Wine debug channels, watchdog). Needs no cross compiler. Built
# with ASan and UBSan unless X86_PERF_GUARDS_SANITIZE=0. Scratch files go under TMPDIR.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
tmp=$(mktemp -d "${TMPDIR:-/tmp}/x86-perf-guards.XXXXXX"); trap 'rm -rf "$tmp"' EXIT
san=(-fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer)
[[ ${X86_PERF_GUARDS_SANITIZE:-1} == 1 ]] || san=()
"${CXX:-c++}" -std=c++17 -O1 -g -mno-red-zone -Wall -Wextra -Werror ${san[@]+"${san[@]}"} \
  "$here/x86-perf-guards.cpp" -o "$tmp/x86-perf-guards"
"$tmp/x86-perf-guards"
