#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Builds and runs the PEB.Ldr preseed test (ntdll.dll and kernel32.dll at
# InLoadOrder indices 1 and 2, kernel32 export directory) under ASan and UBSan.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
tmp=$(mktemp -d /tmp/x86-ldr-preseed.XXXXXX); trap 'rm -rf "$tmp"' EXIT
"${CXX:-c++}" -std=c++17 -O2 -Wall -Wextra -Werror \
    -fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=undefined \
    "$here/x86-ldr-preseed.cpp" -o "$tmp/x86-ldr-preseed"
"$tmp/x86-ldr-preseed"
