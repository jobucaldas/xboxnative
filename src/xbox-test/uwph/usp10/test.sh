#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Off-device Uniscribe route test with a Wine differential on the argument contract. Never contacts the console.
set -euo pipefail
cd "$(dirname "$0")"
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
x86_64-w64-mingw32-g++ -std=c++17 -O2 -Wall -Wextra -Werror -static test.cpp -o "$work/usp10-test.exe"
WINEDEBUG=-all timeout -k 5s 30s "${WINE_BIN:-wine}" "$work/usp10-test.exe" 2>&1 | tee "$work/out.log"
! grep -Eq 'wine: Unhandled (page fault|exception)' "$work/out.log"
grep -q '^USP10 TEST PASS' "$work/out.log"
