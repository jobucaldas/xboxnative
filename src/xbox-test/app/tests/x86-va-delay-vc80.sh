#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Offline check of VA-form PE32 delay imports, out-of-image VA rejection and the VC++ 2005 donor policy (msvcr80, msvcp80); needs no donor DLLs.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../../../.." && pwd)
tmp=$(mktemp -d "${TMPDIR:-/tmp}/x86-va-delay-vc80.XXXXXX"); trap 'rm -rf "$tmp"' EXIT
bash -n "$root/src/tools/build-wine-donors.sh"
dry=$(bash "$root/src/tools/build-wine-donors.sh" --dry-run "$tmp/out")
grep -Eq 'runtime-x86=[^ ]* ?[^=]*\bmsvcr80 msvcp80 ' <<<"$dry" || { echo "x86-va-delay-vc80: dry-run does not list msvcr80 msvcp80 in runtime-x86" >&2; exit 1; }
"${CXX:-c++}" -std=c++17 -O2 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=undefined \
  "$here/x86-va-delay-vc80.cpp" -o "$tmp/x86-va-delay-vc80"
"$tmp/x86-va-delay-vc80"
