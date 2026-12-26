#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Offline check of 32-bit Windows OptIn DEP (lazy PROT_X promotion when the image lacks NX_COMPAT),
# the DllCharacteristics field load_pe32 parses, and nested importer-directory DLL dependency
# resolution; needs no donor DLLs or i686 toolchain.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
tmp=$(mktemp -d "${TMPDIR:-/tmp}/x86-wave12b-loader-dep.XXXXXX"); trap 'rm -rf "$tmp"' EXIT
"${CXX:-c++}" -std=c++17 -O1 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=undefined \
  "$here/x86-wave12b-loader-dep.cpp" -o "$tmp/x86-wave12b-loader-dep"
"$tmp/x86-wave12b-loader-dep"
