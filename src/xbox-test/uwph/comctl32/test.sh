#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Off-device comctl32 subclassing test with a differential against Wine's comctl32 on real windows. Never contacts the console.
set -euo pipefail
cd "$(dirname "$0")"
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
x86_64-w64-mingw32-g++ -std=c++17 -O2 -Wall -Wextra -Werror -static test.cpp -o "$work/comctl32-test.exe"
WINEDEBUG=-all timeout -k 5s 120s "${WINE_BIN:-wine}" "$work/comctl32-test.exe" 2>&1 | tee "$work/out.log"
! grep -Eq 'wine: Unhandled (page fault|exception)' "$work/out.log"
grep -q '^COMCTL32 TEST PASS' "$work/out.log"
