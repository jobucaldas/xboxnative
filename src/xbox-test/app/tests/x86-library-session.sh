#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Host-invoked PE32 libraries: builds two freestanding i686 DLLs (lib-b is a leaf, lib-a imports it) and runs
# x86-library-session.cpp, which drives x86::LibrarySession against them: load order and reverse detach order,
# cdecl/stdcall/many-argument calls, a 64-bit EDX:EAX return, scratch memory, symbol lookup that leaves scratch
# alone, calls from a second thread, and a guest fault that breaks the session. No program is run, so the
# only host tools needed are the i686 mingw compiler and a C++ compiler. The driver is built with ASan and
# UBSan unless X86_LIBRARY_SESSION_SANITIZE=0. Scratch files go under TMPDIR.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
cc32="${I686_CC:-$(command -v i686-w64-mingw32-gcc || true)}"
if [[ -z $cc32 ]]; then
  # NixOS: the i686 mingw gcc wrapper lives in the store but is not on PATH.
  cc32=$(ls -d /nix/store/*-i686-w64-mingw32-gcc-wrapper-*/bin/i686-w64-mingw32-gcc 2>/dev/null | head -n1 || true)
fi
[[ -n $cc32 ]] || { echo "x86-library-session: no i686-w64-mingw32-gcc (set I686_CC)" >&2; exit 1; }
tmp=$(mktemp -d "${TMPDIR:-/tmp}/x86-library-session.XXXXXX"); trap 'rm -rf "$tmp"' EXIT
flags="-O1 -Wall -Wextra -Werror -ffreestanding -fno-builtin -fno-stack-protector -fno-asynchronous-unwind-tables -nostdlib"

cat > "$tmp/prelude.h" <<'EOF'
typedef unsigned int u32;
typedef unsigned long long u64;
#define EXPORT __declspec(dllexport)
__declspec(dllimport) void* __stdcall GetStdHandle(u32);
__declspec(dllimport) int __stdcall WriteFile(void*, const void*, u32, u32*, void*);
__declspec(dllimport) void* __stdcall GetModuleHandleA(const char*);
__declspec(dllimport) u32 __stdcall GetModuleFileNameA(void*, char*, u32);
__declspec(dllimport) void __stdcall ExitProcess(u32);
__attribute__((unused)) static void say(const char* text) {
    u32 n = 0, written = 0;
    while (text[n]) ++n;
    WriteFile(GetStdHandle((u32)-11), text, n, &written, 0);
}
EOF

# lib-b: the leaf. DllMain reports attach and detach.
cat > "$tmp/lib-b.c" <<'EOF'
#include "prelude.h"
EXPORT u32 lib_b_value(void) { return 0xB0B; }
int __stdcall DllMain(void* instance, u32 reason, void* reserved) {
    (void)instance; (void)reserved;
    if (reason == 1) say("attach lib-b\n");
    if (reason == 0) say("detach lib-b\n");
    return 1;
}
EOF

# lib-a: imports lib-b and carries the exports the driver calls.
cat > "$tmp/lib-a.c" <<'EOF'
#include "prelude.h"
__declspec(dllimport) u32 lib_b_value(void);
EXPORT int add(int a, int b) { return a + b; }
EXPORT int __stdcall sum3(int a, int b, int c) { return a + b + c; }
EXPORT u32 cstr_len(const char* text) { u32 n = 0; while (text[n]) ++n; return n; }
EXPORT u64 make_u64(u32 lo, u32 hi) { return ((u64)hi << 32) | lo; }
EXPORT u32 sum7(u32 a, u32 b, u32 c, u32 d, u32 e, u32 f, u32 g) { return a + 2 * b + 3 * c + 4 * d + 5 * e + 6 * f + 7 * g; }
EXPORT u32 get_main_base(void) { return (u32)GetModuleHandleA(0); }
EXPORT u32 get_main_path(char* out, u32 capacity) { return GetModuleFileNameA(0, out, capacity); }
EXPORT u32 call_lib_b(void) { return lib_b_value(); }
EXPORT void ping(void) { say("ping\n"); }
EXPORT void trigger_fault(void) { *(volatile u32*)0 = 1; }
EXPORT void exit_now(void) { ExitProcess(9); }
int __stdcall DllMain(void* instance, u32 reason, void* reserved) {
    (void)instance; (void)reserved;
    if (reason == 1) say("attach lib-a\n");
    if (reason == 0) say("detach lib-a\n");
    return 1;
}
EOF

# lib-exit ends the process from DllMain. lib-d1 and lib-d2 are independent: d2 faults when it detaches.
cat > "$tmp/lib-exit.c" <<'EOF2'
#include "prelude.h"
int __stdcall DllMain(void* instance, u32 reason, void* reserved) {
    (void)instance; (void)reserved;
    if (reason == 1) ExitProcess(7);
    return 1;
}
EOF2
cat > "$tmp/lib-d1.c" <<'EOF2'
#include "prelude.h"
int __stdcall DllMain(void* instance, u32 reason, void* reserved) {
    (void)instance; (void)reserved;
    if (reason == 1) say("attach lib-d1\n");
    if (reason == 0) say("detach lib-d1\n");
    return 1;
}
EOF2
cat > "$tmp/lib-d2.c" <<'EOF2'
#include "prelude.h"
int __stdcall DllMain(void* instance, u32 reason, void* reserved) {
    (void)instance; (void)reserved;
    if (reason == 1) say("attach lib-d2\n");
    if (reason == 0) *(volatile u32*)0 = 1;
    return 1;
}
EOF2

# --kill-at: undecorated export names, as a .def-file build would give. Fixed bases keep the images apart.
"$cc32" $flags -shared -I"$tmp" -Wl,--entry,_DllMain@12 -Wl,--kill-at -Wl,--image-base,0x20000000 -o "$tmp/lib-b.dll" "$tmp/lib-b.c" -lkernel32
"$cc32" $flags -shared -I"$tmp" -Wl,--entry,_DllMain@12 -Wl,--kill-at -Wl,--image-base,0x21000000 -o "$tmp/lib-a.dll" "$tmp/lib-a.c" -L"$tmp" -llib-b -lkernel32
for extra in "lib-exit 0x24000000" "lib-d1 0x22000000" "lib-d2 0x23000000"; do
  set -- $extra
  "$cc32" $flags -shared -I"$tmp" -Wl,--entry,_DllMain@12 -Wl,--kill-at -Wl,--image-base,"$2" -o "$tmp/$1.dll" "$tmp/$1.c" -lkernel32
done

san=(-fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer)
[[ ${X86_LIBRARY_SESSION_SANITIZE:-1} == 1 ]] || san=()
"${CXX:-c++}" -std=c++17 -O1 -pthread -mno-red-zone -Wall -Wextra -Werror ${san[@]+"${san[@]}"} \
  "$here/x86-library-session.cpp" -o "$tmp/x86-library-session"
set +e
out=$("$tmp/x86-library-session" "$tmp"); rc=$?
set -e
echo "$out"
[[ $rc -eq 0 ]] || { echo "X86-LIBRARY-SESSION FAIL: driver exit $rc"; exit 1; }
grep -q '^X86-LIBRARY-SESSION PASS' <<<"$out" || { echo "X86-LIBRARY-SESSION FAIL: no pass line"; exit 1; }
