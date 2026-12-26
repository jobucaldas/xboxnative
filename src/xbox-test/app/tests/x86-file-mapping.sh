#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Offline checks for file-backed CreateFileMapping/MapViewOfFile (offset and partial views, FILE_MAP_COPY
# isolation, write-back on FlushViewOfFile and UnmapViewOfFile, 0-byte and invalid-handle errors). Needs no cross
# compiler. Built with ASan and UBSan unless X86_FILE_MAPPING_SANITIZE=0. Scratch files go under TMPDIR.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
tmp=$(mktemp -d "${TMPDIR:-/tmp}/x86-file-mapping.XXXXXX"); trap 'rm -rf "$tmp"' EXIT
san=(-fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer)
[[ ${X86_FILE_MAPPING_SANITIZE:-1} == 1 ]] || san=()
"${CXX:-c++}" -std=c++17 -O1 -g -mno-red-zone -Wall -Wextra -Werror ${san[@]+"${san[@]}"} \
  "$here/x86-file-mapping.cpp" -o "$tmp/x86-file-mapping"
"$tmp/x86-file-mapping"
