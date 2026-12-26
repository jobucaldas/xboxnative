#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Offline check of three PE32 loader contracts under ASan and UBSan: LoadLibraryEx data-file/image-resource views
# (no imports, no entry point, masked handles, EXE never gets DllMain), the executable at TLS slot 0, and import
# rebinding when OriginalFirstThunk is 0. Needs no donor DLLs or i686 toolchain.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
tmp=$(mktemp -d "${TMPDIR:-/tmp}/x86-loader-tls.XXXXXX"); trap 'rm -rf "$tmp"' EXIT
"${CXX:-c++}" -std=c++17 -O1 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=undefined \
  "$here/x86-loader-tls.cpp" -o "$tmp/x86-loader-tls"
"$tmp/x86-loader-tls"
