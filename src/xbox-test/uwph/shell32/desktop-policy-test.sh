#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Off-device desktop_policy shell32 routes regression (Wine); never contacts the console.
set -euo pipefail
cd "$(dirname "$0")"
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
x86_64-w64-mingw32-g++ -std=c++17 -O2 -Wall -Wextra -Werror -static desktop-policy-test.cpp -o "$work/desktop-policy-test.exe" -lshell32 -lole32 -luuid
WINEDEBUG=-all "${WINE_BIN:-wine}" "$work/desktop-policy-test.exe"
