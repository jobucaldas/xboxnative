#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Offline contract checks for the PE32 process stack in VirtualQuery, null-State host safety, EFLAGS.ID
# through pushfd/popfd in the interpreter and translator, worker Sleep parking and its instruction budget,
# and the in-place import list (OriginalFirstThunk == FirstThunk) rebind. Runs in-memory i686 code, so it
# needs no cross compiler. Built with ASan and UBSan unless X86_STACK_EFLAGS_LOADER_SANITIZE=0.
# Scratch files go under TMPDIR.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
tmp=$(mktemp -d "${TMPDIR:-/tmp}/x86-stack-eflags-loader.XXXXXX"); trap 'rm -rf "$tmp"' EXIT
san=(-fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer)
[[ ${X86_STACK_EFLAGS_LOADER_SANITIZE:-1} == 1 ]] || san=()
"${CXX:-c++}" -std=c++17 -O1 -g -pthread -mno-red-zone -Wall -Wextra -Werror ${san[@]+"${san[@]}"} \
  "$here/x86-stack-eflags-loader.cpp" -o "$tmp/x86-stack-eflags-loader"
"$tmp/x86-stack-eflags-loader"
