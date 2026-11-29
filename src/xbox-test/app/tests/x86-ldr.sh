#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# x86 stage 3: PEB.Ldr (InLoadOrder/InMemoryOrder/InInitializationOrder module
# lists) and per-thread TEB32, seen from the guest. Builds freestanding i686
# PE32 images (exe -> dll-a -> dll-b, dll-self, plus dll-self2 loaded at run
# time) and runs the exe through the interpreter: it walks fs:[0x30] -> PEB ->
# Ldr, checks ring integrity, order, names, bases, sizes, LoadCount and the
# attach flag across LoadLibrary/FreeLibrary/GetModuleHandle, DllMain finding
# its own module before it runs, and a worker thread's own TEB (fs:[0x18]),
# shared PEB (fs:[0x30]) and private TLS slots (fs:[0xE10]). The host half
# checks the list builder directly (empty rings, slot stability, name
# truncation, capacity). A forced failure verifies the first-failure report.
# Deterministic and console-free; the emulator-specific module counts mean it
# has no Wine cross-check.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
cc32="${I686_CC:-$(command -v i686-w64-mingw32-gcc || true)}"
if [[ -z $cc32 ]]; then
  # NixOS: the i686 mingw gcc wrapper lives in the store but is not on PATH.
  cc32=$(ls -d /nix/store/*-i686-w64-mingw32-gcc-wrapper-*/bin/i686-w64-mingw32-gcc 2>/dev/null | head -n1 || true)
fi
[[ -n $cc32 ]] || { echo "x86-ldr: no i686-w64-mingw32-gcc (set I686_CC)" >&2; exit 1; }
tmp=$(mktemp -d "${TMPDIR:-/tmp}/x86-ldr.XXXXXX"); trap 'rm -rf "$tmp"' EXIT
flags="-O1 -Wall -Wextra -Werror -ffreestanding -fno-builtin -fno-stack-protector -fno-asynchronous-unwind-tables -nostdlib"
dll=(-shared -Wl,--entry,_DllMain@12 -Wl,--kill-at)
"$cc32" $flags "${dll[@]}" -Wl,--image-base,0x20000000 -o "$tmp/dll-b.dll" "$here/x86-dll/dll-b.c"
"$cc32" $flags "${dll[@]}" -Wl,--image-base,0x21000000 -o "$tmp/dll-a.dll" "$here/x86-dll/dll-a.c" -L"$tmp" -ldll-b
"$cc32" $flags "${dll[@]}" -Wl,--image-base,0x22000000 -o "$tmp/dll-self.dll" "$here/x86-ldr/dll-self.c"
"$cc32" $flags "${dll[@]}" -Wl,--image-base,0x23000000 -o "$tmp/dll-self2.dll" "$here/x86-ldr/dll-self.c"
exe() {  # exe <output> [extra compiler flags]
  local out="$1"; shift
  "$cc32" $flags "$@" -Wl,--entry,_fixture_main -Wl,--subsystem,console -o "$out" \
    "$here/x86-ldr/fixture-ldr.c" -L"$tmp" -ldll-a -ldll-self -lkernel32
}
exe "$tmp/fixture-ldr.exe"
"${CXX:-c++}" -std=c++17 -O2 -mno-red-zone -Wall -Wextra -Werror "$here/x86-ldr.cpp" -o "$tmp/x86-ldr"
set +e
out=$("$tmp/x86-ldr" "$tmp/fixture-ldr.exe" "$tmp"); rc=$?
set -e
printf '%s\n' "$out"
[[ $rc -eq 0 ]] || { echo "X86-LDR FAIL: driver exit $rc"; exit 1; }
grep -Eq '^x86-ldr: host Ldr checks=[1-9][0-9]* failed=0$' <<<"$out" || { echo "X86-LDR FAIL: host Ldr checks"; exit 1; }
grep -q '^play: ldr fixture ran to exit 42$' <<<"$out" || { echo "X86-LDR FAIL: no clean fixture run"; exit 1; }
! grep -q '^play: unresolved\|^play: fault' <<<"$out" || { echo "X86-LDR FAIL: unresolved import or fault"; exit 1; }
echo "X86-LDR PASS: PEB.Ldr load/memory/initialization lists, LoadLibrary/FreeLibrary/refcount, OS module, DllMain self-lookup, per-thread TEB32 and TLS slots"

# A forced failure verifies that the guest's exit code names the first failing check.
first_ok_line=$(awk '/^    ok\(/ { print NR; exit }' "$here/x86-ldr/fixture-ldr.c")
exe "$tmp/fixture-ldr-fail.exe" -DX86_LDR_FORCE_FAILURE_ID=1
set +e
negative_out=$("$tmp/x86-ldr" "$tmp/fixture-ldr-fail.exe" "$tmp"); negative_rc=$?
set -e
if [[ $negative_rc -ne 1 ]] || ! grep -q "^x86-ldr: FIRST FAIL id=1 line=$first_ok_line\$" <<<"$negative_out"; then
  echo "X86-LDR FAIL: forced assertion diagnostic did not report id 1"; echo "$negative_out"; exit 1
fi
echo "X86-LDR DIAGNOSTIC PASS: forced check id=1 line=$first_ok_line reported"
