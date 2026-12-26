#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Offline check of the wave 13b runtime fixes: FormatMessage and lstrlenA, the SEH walker bounds and DF clear,
# the entry point frame, the guest PATH and SetDllDirectory DLL search, delay-load IAT write-back, scoped
# WinVerifyTrust, the Wine donor names and the all-zero executable page count; needs no donor DLLs or i686 toolchain.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
tmp=$(mktemp -d "${TMPDIR:-/tmp}/x86-wave13b-runtime.XXXXXX"); trap 'rm -rf "$tmp"' EXIT
"${CXX:-c++}" -std=c++17 -O1 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=undefined \
  "$here/x86-wave13b-runtime.cpp" -o "$tmp/x86-wave13b-runtime"
"$tmp/x86-wave13b-runtime"
