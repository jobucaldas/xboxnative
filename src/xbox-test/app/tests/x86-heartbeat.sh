#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Offline check for PE32 lifecycle diagnostics: the dllmains and entry milestones,
# the periodic heartbeat and the heartbeat before blocking waits. Runs an in-memory
# i686 image, so it needs no cross compiler. Built with ASan and UBSan unless
# X86_HEARTBEAT_SANITIZE=0. Scratch files go under TMPDIR.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
tmp=$(mktemp -d "${TMPDIR:-/tmp}/x86-heartbeat.XXXXXX"); trap 'rm -rf "$tmp"' EXIT
san=(-fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer)
[[ ${X86_HEARTBEAT_SANITIZE:-1} == 1 ]] || san=()
"${CXX:-c++}" -std=c++17 -O1 -g -mno-red-zone -Wall -Wextra -Werror ${san[@]+"${san[@]}"} \
  "$here/x86-heartbeat.cpp" -o "$tmp/x86-heartbeat"
"$tmp/x86-heartbeat"
