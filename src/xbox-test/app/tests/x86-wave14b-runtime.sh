#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Offline check for the PE32 runtime fixes of issue #579: aliased MapViewOfFile views with refcounted unmap, HeapReAlloc
# flags with HeapSize and HeapValidate, ReadFileEx/WriteFileEx with QueueUserAPC and alertable waits, msvcrt _EH_prolog and
# worker SuspendThread. Runs in-memory i686 code, so it needs no cross compiler. Built with ASan and UBSan unless
# X86_WAVE14B_SANITIZE=0. Scratch files go under TMPDIR.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
tmp=$(mktemp -d "${TMPDIR:-/tmp}/x86-wave14b-runtime.XXXXXX"); trap 'rm -rf "$tmp"' EXIT
san=(-fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer)
[[ ${X86_WAVE14B_SANITIZE:-1} == 1 ]] || san=()
"${CXX:-c++}" -std=c++17 -O1 -g -pthread -mno-red-zone -Wall -Wextra -Werror ${san[@]+"${san[@]}"} \
  "$here/x86-wave14b-runtime.cpp" -o "$tmp/x86-wave14b-runtime"
"$tmp/x86-wave14b-runtime"
