#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# x86 stage 4: a 32-bit program registers a window class, creates windows and runs
# its WndProc inside the interpreter. Checks WM_NCCREATE/WM_CREATE with a CREATESTRUCT
# during CreateWindowExW, exact LRESULTs through SendMessageW, PostMessageW ->
# GetMessageW -> DispatchMessageW, a DefWindowProcW round trip, a SetWindowLong +
# CallWindowProc subclass chain, both creation vetoes, WM_DESTROY/WM_NCDESTROY, and that
# EBX/ESI/EDI/EBP/ESP survive a WndProc that trashes them. A forced failure verifies
# the first-failure report. Deterministic and console-free. No Wine cross-check: the
# DefWindowProcW leg asserts the recording host's answer, which real Windows does not give.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
cc32="${I686_CC:-$(command -v i686-w64-mingw32-gcc || true)}"
if [[ -z $cc32 ]]; then
  # NixOS: the i686 mingw gcc wrapper lives in the store but is not on PATH.
  cc32=$(ls -d /nix/store/*-i686-w64-mingw32-gcc-wrapper-*/bin/i686-w64-mingw32-gcc 2>/dev/null | head -n1 || true)
fi
[[ -n $cc32 ]] || { echo "x86-wndproc: no i686-w64-mingw32-gcc (set I686_CC)" >&2; exit 1; }
tmp=$(mktemp -d "${TMPDIR:-/tmp}/x86-wndproc.XXXXXX"); trap 'rm -rf "$tmp"' EXIT
exe() {  # exe <output> [extra compiler flags]
  local out="$1"; shift
  "$cc32" -O1 -Wall -Wextra -Werror -Wno-cast-function-type -nostdlib "$@" -Wl,--entry,_entry@0 -Wl,--subsystem,console \
    -o "$out" "$here/x86-wndproc/fixture-wndproc.c" -lkernel32 -luser32
}
exe "$tmp/fixture-wndproc.exe"
"${CXX:-c++}" -std=c++17 -O2 -mno-red-zone -Wall -Wextra -Werror "$here/x86-wndproc.cpp" -o "$tmp/x86-wndproc"
set +e
out=$("$tmp/x86-wndproc" "$tmp/fixture-wndproc.exe"); rc=$?
set -e
printf '%s\n' "$out"
[[ $rc -eq 0 ]] || { echo "X86-WNDPROC FAIL: driver exit $rc"; exit 1; }
grep -q '^play: wndproc fixture ran to exit 42$' <<<"$out" || { echo "X86-WNDPROC FAIL: no clean fixture run"; exit 1; }
grep -Eq '^x86-wndproc: host checks=[1-9][0-9]* failed=0$' <<<"$out" || { echo "X86-WNDPROC FAIL: host checks"; exit 1; }
! grep -q '^play: unresolved\|^play: fault' <<<"$out" || { echo "X86-WNDPROC FAIL: unresolved import or fault"; exit 1; }
echo "X86-WNDPROC PASS: CreateWindowExW WM_NCCREATE/WM_CREATE, SendMessageW/DispatchMessageW LRESULTs, DefWindowProcW, CallWindowProcW, vetoes, DestroyWindow, callee-saved registers and stack"

# A forced failure verifies that the guest's exit code names the first failing check.
first_ok_line=$(awk '/^    ok\(/ { print NR; exit }' "$here/x86-wndproc/fixture-wndproc.c")
exe "$tmp/fixture-wndproc-fail.exe" -DX86_WNDPROC_FORCE_FAILURE_ID=1
set +e
negative_out=$("$tmp/x86-wndproc" "$tmp/fixture-wndproc-fail.exe"); negative_rc=$?
set -e
if [[ $negative_rc -ne 1 ]] || ! grep -q "^x86-wndproc: FIRST FAIL id=1 line=$first_ok_line\$" <<<"$negative_out"; then
  echo "X86-WNDPROC FAIL: forced assertion diagnostic did not report id 1"; echo "$negative_out"; exit 1
fi
echo "X86-WNDPROC DIAGNOSTIC PASS: forced check id=1 line=$first_ok_line reported"
