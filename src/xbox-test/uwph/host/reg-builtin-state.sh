#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Source guard for the registry's shared state (issue #558): every state variable in reg_builtin.h is C++17 inline,
# so all translation units share one connection and one cache, closes use sqlite3_close_v2, and the game32 route
# does not re-init the registry before play_runner_pe32 does. Needs no Windows toolchain.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
hdr="$here/reg_builtin.h"
play="$here/../../app/tests/play-runner.cpp"
fail=0
inline_count=$(grep -c '^inline ' "$hdr" || true)
[[ $inline_count -eq 10 ]] || { echo "reg-builtin-state: want 10 inline state variables, found $inline_count" >&2; fail=1; }
grep -Eq '^static [^(]*(lock|file|dbfile|db|db_ok|keys|handles|next_handle|loaded|logger)[ =;]' "$hdr" && { echo "reg-builtin-state: a state variable is still static" >&2; fail=1; } || true
close_count=$(grep -c 'sqlite3_close(' "$hdr" || true)
[[ $close_count -eq 0 ]] || { echo "reg-builtin-state: $close_count sqlite3_close( call(s) left, want sqlite3_close_v2" >&2; fail=1; }
grep -Fq 'if(std::string(args)!="game32") regb::init(root,logline);' "$play" || { echo "reg-builtin-state: game32 route still calls regb::init in play-runner" >&2; fail=1; }
if [[ $fail -ne 0 ]]; then exit 1; fi
echo "reg-builtin-state: PASS ($hdr)"
