#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Offline check for cooperative PE32 worker threads and the PE32 watchdog: a worker that
# signals then blocks is parked (not spun inside its creator's wait), MsgWaitForMultipleObjects
# forwards its real timeout to the heartbeat, and the watchdog reports a stalled host call and
# joins on every exit. Runs in-memory i686 code, so it needs no cross compiler. Built with ASan
# and UBSan unless X86_COOP_WAIT_SANITIZE=0. Scratch files go under TMPDIR.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
tmp=$(mktemp -d "${TMPDIR:-/tmp}/x86-coop-wait.XXXXXX"); trap 'rm -rf "$tmp"' EXIT
san=(-fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer)
[[ ${X86_COOP_WAIT_SANITIZE:-1} == 1 ]] || san=()
"${CXX:-c++}" -std=c++17 -O1 -g -pthread -mno-red-zone -Wall -Wextra -Werror ${san[@]+"${san[@]}"} \
  "$here/x86-coop-wait.cpp" -o "$tmp/x86-coop-wait"
"$tmp/x86-coop-wait"
