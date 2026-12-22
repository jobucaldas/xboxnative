#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Off-device shell32 item ID list routes (SHGetMalloc, SHGetSpecialFolderLocation, SHGetPathFromIDList) against
# the shell's own on Wine; never contacts the console.
set -euo pipefail
cd "$(dirname "$0")"
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
x86_64-w64-mingw32-g++ -std=c++17 -O2 -Wall -Wextra -Werror -static pidl-test.cpp -o "$work/pidl-test.exe" -lshell32 -lole32 -luuid
WINEDEBUG=-all timeout -k 5s 30s "${WINE_BIN:-wine}" "$work/pidl-test.exe" 2>&1 | tee "$work/out.log"
! grep -Eq 'wine: Unhandled (page fault|exception)' "$work/out.log"
grep -q '^SHELL32 PIDL TEST PASS' "$work/out.log"
