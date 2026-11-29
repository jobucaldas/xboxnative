#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Runs a real i686 program built against the mingw CRT (PE32) through the
# interpreter and the guest OS surface (host/x86/x86_guest.h): CRT startup,
# printf's own FP formatter, malloc/qsort, TLS, the heap, VirtualAlloc, the
# kernel32 calls a game's startup makes and a strftime with the real CRT
# argument order (dest first, format third). With --wine the same binary runs
# under real Windows semantics and stdout and the exit code must be identical.
# Deterministic and console-free.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
cc32="${I686_CC:-$(command -v i686-w64-mingw32-gcc || true)}"
if [[ -z $cc32 ]]; then
  # NixOS: the i686 mingw gcc wrapper lives in the store but is not on PATH.
  cc32=$(ls -d /nix/store/*-i686-w64-mingw32-gcc-wrapper-*/bin/i686-w64-mingw32-gcc 2>/dev/null | head -n1 || true)
fi
[[ -n $cc32 ]] || { echo "x86-guest: no i686-w64-mingw32-gcc (set I686_CC)" >&2; exit 1; }
# NixOS's wrapper links its mcfgthread runtime from a separate store path.
extra=()
for d in /nix/store/*-mcfgthread-i686-w64-mingw32-*/lib; do [[ -d $d ]] && extra+=("-L$d"); done
tmp=$(mktemp -d "${TMPDIR:-/tmp}/x86-guest.XXXXXX"); trap 'rm -rf "$tmp"' EXIT
# The fixture carries an application manifest declaring Windows 10 support, so
# GetVersionEx reports 10.0 under real Windows/Wine as it does on the console.
rc32="$(dirname "$cc32")/i686-w64-mingw32-windres"
[[ -x $rc32 ]] || { echo "x86-guest: no i686-w64-mingw32-windres" >&2; exit 1; }
# The .rc is preprocessed, and the wrapper's preprocessor is the cross gcc.
PATH="$(dirname "$cc32"):$PATH" "$rc32" -O coff -I "$here/x86-guest" -i "$here/x86-guest/fixture-crt.rc" -o "$tmp/fixture-crt.res"
"$cc32" -O1 -Wall -Wextra -Werror "${extra[@]}" -Wl,--stack,0x300000 -o "$tmp/fixture-crt.exe" "$here/x86-guest/fixture-crt.c" "$tmp/fixture-crt.res" -luser32 -lwinmm -lshlwapi
"${CXX:-c++}" -std=c++17 -O2 -mno-red-zone -Wall -Wextra -Werror "$here/x86-guest.cpp" -o "$tmp/x86-guest"
set +e
out=$("$tmp/x86-guest" "$tmp/fixture-crt.exe"); rc=$?
set -e
grep -q '^guest: base=0x00400000 ' <<<"$out" || { echo "X86-GUEST FAIL: no PE32 image loaded"; echo "$out"; exit 1; }
grep -q '^X86-GUARD PASS: in-game delete allowed; LocalState sibling, traversal and outside paths refused$' <<<"$out" || { echo "X86-GUEST FAIL: destructive file guard"; echo "$out"; exit 1; }
echo "X86-GUARD PASS: in-game delete allowed; LocalState sibling, traversal and outside paths refused"
body=$(sed '/^guest: /d;/^X86-GUARD /d' <<<"$out")
[[ $rc -eq 42 ]] || { echo "X86-GUEST FAIL: exit $rc (want 42)"; echo "$out"; exit 1; }
want='x86-crt: start
x86-crt: stdio ok
x86-crt: resources ok
x86-crt: printf -42|42|beef|BEEF|10|Z|str| 3.14|-1234567|78187493530
x86-crt: sprintf 7/hi/1.5 abcde
x86-crt: heap ok
x86-crt: strings ok
x86-crt: locale name ok
x86-crt: user32/winmm/shlwapi ok
x86-crt: stack probe ok
x86-crt: varargs 60 4.00
x86-crt: kernel32 ok
x86-crt: sync ok
x86-crt: threads ok
x86-crt: strftime 2026-11-09 13:26:40 Mon
x86-crt: time ok
x86-crt: iob ok
x86-crt: checks 122 failed 0'
[[ $body == "$want" ]] || { echo "X86-GUEST FAIL: stdout differs"; diff <(echo "$want") <(echo "$body") || true; exit 1; }
echo "X86-GUEST PASS: mingw CRT program (printf with doubles, heap, qsort, TLS, VirtualAlloc, strftime) ran in the interpreter to exit 42"
set +e
xdbtout=$(X86_DBT=1 "$tmp/x86-guest" "$tmp/fixture-crt.exe"); xdbtrc=$?
set -e
[[ $xdbtrc -eq 42 ]] || { echo "X86-GUEST FAIL: DBT fixture exit $xdbtrc (want 42)"; echo "$xdbtout"; exit 1; }
xdbtbody=$(sed '/^guest: /d;/^X86-GUARD /d' <<<"$xdbtout")
[[ $xdbtbody == "$want" ]] || { echo "X86-GUEST FAIL: DBT stdout differs"; diff <(echo "$want") <(echo "$xdbtbody") || true; exit 1; }
echo "X86-GUEST PASS: X86_DBT=1 CRT run preserved interpreter-oracle stdout/exit; translator coverage is in x86-core's integer-kernel counter test"
# The launcher's own PE32 entry point (host/x86/x86_play.h): the structured
# result launch.h logs and launch_result.json is built from, plus the live
# output tee and the pre-entry progress callback.
"${CXX:-c++}" -std=c++17 -O2 -mno-red-zone -Wall -Wextra -Werror "$here/x86-play.cpp" -o "$tmp/x86-play"
set +e
pout=$("$tmp/x86-play" "$tmp/fixture-crt.exe"); prc=$?
set -e
[[ $prc -eq 0 ]] || { echo "X86-GUEST FAIL: x86_play exit $prc"; echo "$pout"; exit 1; }
grep -q '^play: loaded=1 finished=1 exit=42 ' <<<"$pout" || { echo "X86-GUEST FAIL: x86_play result"; echo "$pout"; exit 1; }
grep -q '^play: peb-being-debugged=0 peb-nt-global-flag=0x00000000$' <<<"$pout" || {
  echo "X86-GUEST FAIL: PEB debug-state probe"; echo "$pout"; exit 1; }
# Every import the fixture declares must be bound. The exact count follows the
# fixture and the mingw CRT (it grew from 65 to 67 with #114's sprintf/strchr
# checks), so require all of them bound and no fewer than the original 65.
read -r pimports pbound < <(sed -n 's/^play: .* imports=\([0-9]\+\) bound=\([0-9]\+\).*/\1 \2/p' <<<"$pout")
[[ -n ${pimports:-} && $pimports -ge 65 && $pimports -eq $pbound ]] || {
  echo "X86-GUEST FAIL: x86_play imports=$pimports bound=$pbound (want all bound, at least 65)"; echo "$pout"; exit 1; }
grep -q '^play: on_loaded calls=1 before-entry=1 ' <<<"$pout" || { echo "X86-GUEST FAIL: x86_play progress callback"; echo "$pout"; exit 1; }
# The launcher runs a game with a cap no real session reaches; the interpreter's
# default 500 million would stop a running 32-bit game after a few seconds.
grep -q '^play: limit-default=500000000 limit-game=1000000000000$' <<<"$pout" || {
  echo "X86-GUEST FAIL: x86_play instruction limit"; echo "$pout"; exit 1; }
tline=$(grep '^play: traced ' <<<"$pout" || true)
[[ $tline == "play: traced kind=InstructionLimit "*"recent x86: "*"fixture-crt.exe+0x"* && $tline != *__top__* ]] || {
  echo "X86-GUEST FAIL: x86_play fault context labels"; echo "$tline"; exit 1; }
! grep -q '^play: unresolved\|^play: fault' <<<"$pout" || { echo "X86-GUEST FAIL: x86_play reported a fault or unresolved import"; echo "$pout"; exit 1; }
pbody=$(sed '/^play: /d' <<<"$pout")
[[ $pbody == "$want" ]] || { echo "X86-GUEST FAIL: x86_play tee differs"; diff <(echo "$want") <(echo "$pbody") || true; exit 1; }
echo "X86-GUEST PASS: the launcher's PE32 entry point reports the same run (loaded, imports bound, exit 42) and streams its output"
# This second PE32 fixture installs an FS:[0] chain and checks that RtlUnwind
# invokes every handler with unwind flags before its non-returning target transfer.
"$cc32" -O1 -Wall -Wextra -Werror "${extra[@]}" -Wl,--stack,0x300000 -o "$tmp/fixture-seh.exe" "$here/x86-guest/fixture-seh.c" -lntdll
set +e
sout=$("$tmp/x86-guest" "$tmp/fixture-seh.exe"); src=$?
set -e
[[ $src -eq 42 ]] || { echo "X86-GUEST FAIL: SEH fixture exit $src (want 42)"; echo "$sout"; exit 1; }
grep -Eq '^guest: .*imports=[1-9][0-9]* bound=[1-9][0-9]* ' <<<"$sout" || { echo "X86-GUEST FAIL: SEH imports were not bound"; echo "$sout"; exit 1; }
grep -q '^seh: handlers=2 order=1,2 flags=2,2 transfer=87654321 fallback=0 api=1$' <<<"$sout" || {
  echo "X86-GUEST FAIL: RtlUnwind or kernel32 route family did not meet its guest contract"; echo "$sout"; exit 1; }
echo "X86-GUEST PASS: RtlUnwind called each guest SEH handler before the target with unwind flags, left the target's handler uncalled, resumed at target, and kernel32 routes worked"
# An SEH handler may unwind to its own frame and return into itself (_global_unwind2, target_ip 0), 70 times;
# a handler may also unwind locally to frames it registered and keep returning a disposition.
grep -q '^seh-unwind: global=70/70/70 outer=0 local=cafe000b probe=1 target=0 eax=11223344$' <<<"$sout" || {
  echo "X86-GUEST FAIL: handler-side RtlUnwind (global target_ip 0 / local frames) did not meet its guest contract"; echo "$sout"; exit 1; }
echo "X86-GUEST PASS: RtlUnwind inside a handler resumed in the handler for global and local targets"
# RaiseException/RtlRaiseException walk the same chain with real Win32 dispositions (0 = continue,
# 1 = search); an MSVC-style throw unwinds into its catch 70 times in one function; the top-level
# filter is stored, returned, invoked directly and reached by an unhandled RaiseException.
grep -q '^seh-raise: continue=cafe0001 redirect=cafe0002 rtl=cafe0003 search=3 catch=70 cleanup=70 rounds=70 filter=ffffffff/00000001 unhandled=beef0001 fallback=0$' <<<"$sout" || {
  echo "X86-GUEST FAIL: RaiseException/RtlUnwind recovery/top-level filter did not meet their guest contract"; echo "$sout"; exit 1; }
echo "X86-GUEST PASS: RaiseException and RtlRaiseException dispatched through the FS:[0] chain, RtlUnwind recovered 70 throws, top-level filter continued an unhandled raise"
"$cc32" -O1 -Wall -Wextra -Werror -Wno-unused-function -DX86_UNHANDLED_FIXTURE "${extra[@]}" -Wl,--stack,0x300000 -o "$tmp/fixture-unhandled.exe" "$here/x86-guest/fixture-seh.c" -lntdll
set +e
uout=$("$tmp/x86-guest" "$tmp/fixture-unhandled.exe"); urc=$?
set -e
[[ $urc -ne 42 && "$uout" == *"unhandled guest exception 0xE0000042"* ]] || {
  echo "X86-GUEST FAIL: unhandled RaiseException did not fail naming the exception"; echo "$uout"; exit 1; }
echo "X86-GUEST PASS: an unhandled RaiseException whose filter answers EXECUTE_HANDLER fails naming 0xE0000042"
"$cc32" -O1 -Wall -Wextra -Werror -Wno-unused-function -DX86_DEBUGBREAK_FIXTURE "${extra[@]}" -Wl,--stack,0x300000 -o "$tmp/fixture-debugbreak.exe" "$here/x86-guest/fixture-seh.c" -lntdll
set +e
dbout=$("$tmp/x86-guest" "$tmp/fixture-debugbreak.exe"); dbrc=$?
set -e
[[ $dbrc -ne 42 && "$dbout" == *"DebugBreak: guest debugger/breakpoint delivery is unavailable"* ]] || {
  echo "X86-GUEST FAIL: DebugBreak did not fail truthfully"; echo "$dbout"; exit 1; }
echo "X86-GUEST PASS: DebugBreak reports unavailable guest debugger delivery"
"$cc32" -O1 -Wall -Wextra -Werror "${extra[@]}" -Wl,--stack,0x300000 -o "$tmp/fixture-registry.exe" "$here/x86-guest/fixture-registry.c" -ladvapi32
set +e
rout=$("$tmp/x86-guest" "$tmp/fixture-registry.exe"); rrc=$?
set -e
[[ $rrc -eq 42 ]] && grep -q '^x86-crt: advapi32 registry/user/crypto ok$' <<<"$rout" || {
  echo "X86-GUEST FAIL: advapi32 registry/user/crypto fixture exit $rrc"; echo "$rout"; exit 1; }
echo "X86-GUEST PASS: advapi32 A/W registry, username, and cryptographic context routes"
if [[ ${1:-} == --wine ]]; then
  wine="${WINE:-wine}"
  command -v "$wine" >/dev/null || [[ -x $wine ]] || { echo "X86-GUEST SKIP: wine not found (set WINE)"; exit 0; }
  set +e; wout=$(WINEDEBUG=-all "$wine" "$tmp/fixture-crt.exe" | tr -d '\r'); wrc=$?; set -e
  [[ $wrc -eq 42 ]] || { echo "X86-GUEST FAIL: wine exit $wrc (want 42)"; exit 1; }
  [[ $wout == "$want" ]] || { echo "X86-GUEST FAIL: wine stdout differs"; echo "$wout"; exit 1; }
  echo "X86-GUEST PASS: same binary, stdout and exit code identical under Wine (real kernel32/msvcrt)"
fi
