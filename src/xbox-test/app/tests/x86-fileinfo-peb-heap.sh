#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Offline checks for GetFileInformationByHandle, GetVolumeInformationW/A, PEB.ProcessParameters (+0x10, set before DllMain)
# and the non-contiguous guest heap arena. Needs no cross compiler or donor files. Built with ASan and UBSan.
# Scratch files go under TMPDIR.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
tmp=$(mktemp -d "${TMPDIR:-/tmp}/x86-fileinfo-peb-heap.XXXXXX"); trap 'rm -rf "$tmp"' EXIT
"${CXX:-c++}" -std=c++17 -O1 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=undefined \
  -fno-omit-frame-pointer "$here/x86-fileinfo-peb-heap.cpp" -o "$tmp/x86-fileinfo-peb-heap"
"$tmp/x86-fileinfo-peb-heap"
