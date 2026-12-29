#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Offline checks for VirtualQuery image metadata, the direction flag guard at host calls, worker eflags
# isolation, IsProcessorFeaturePresent ids and load_dll companion lookup. Needs no cross compiler.
# Built with ASan and UBSan unless X86_RUNTIME_IMAGE_DF_SANITIZE=0. Scratch files go under TMPDIR.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
tmp=$(mktemp -d "${TMPDIR:-/tmp}/x86-runtime-image-df.XXXXXX"); trap 'rm -rf "$tmp"' EXIT
san=(-fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer)
[[ ${X86_RUNTIME_IMAGE_DF_SANITIZE:-1} == 1 ]] || san=()
"${CXX:-c++}" -std=c++17 -O1 -g -mno-red-zone -Wall -Wextra -Werror ${san[@]+"${san[@]}"} \
  "$here/x86-runtime-image-df.cpp" -o "$tmp/x86-runtime-image-df"
"$tmp/x86-runtime-image-df"
