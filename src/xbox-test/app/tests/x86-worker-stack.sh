#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# PE32 worker-stack test: every cooperative worker runs on its own stack inside its TEB window,
# VirtualQuery reports that stack as committed MEM_PRIVATE memory, dwStackSize == 0 uses the PE
# stack reserve (1 MiB) and requests clamp to [256 KiB, 2 MiB], nested workers get disjoint stacks
# that are unmapped when they end (return, ExitThread, park), sparse-mode unmap releases host blocks,
# and an overflow below StackLimit faults on the unmapped guard page.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
cc32="${I686_CC:-$(command -v i686-w64-mingw32-gcc || true)}"
if [[ -z $cc32 ]]; then
  cc32=$(ls -d /nix/store/*-i686-w64-mingw32-gcc-wrapper-*/bin/i686-w64-mingw32-gcc 2>/dev/null | head -n1 || true)
fi
cc=("$cc32")
if [[ -z $cc32 ]]; then
  # No mingw: clang can still link this freestanding fixture against Wine's import libraries.
  command -v clang >/dev/null && [[ -d /usr/lib/wine/i386-windows ]] || { echo "x86-worker-stack: no i686 PE toolchain (set I686_CC)" >&2; exit 1; }
  cc=(clang --target=i686-w64-windows-gnu -fuse-ld=lld -L/usr/lib/wine/i386-windows)
fi
tmp=$(mktemp -d "${TMPDIR:-/tmp}/x86-worker-stack.XXXXXX"); trap 'rm -rf "$tmp"' EXIT
cat > "$tmp/fixture.c" <<'C'
/* SPDX-License-Identifier: GPL-3.0-or-later
 * Freestanding i686 (PE32) fixture for the worker stack. MODE 1 runs the checks from the creator's
 * side and from inside the workers, then exits 42 when every check passes. MODE 2 has a worker write
 * below its StackLimit: the write lands in the unmapped guard page and must end as an unhandled
 * access violation. */
typedef unsigned int u32;
typedef unsigned char u8;
#define WINAPI __attribute__((stdcall))
#define IMP __declspec(dllimport)
typedef u32(WINAPI* thread_fn)(void*);
typedef struct { u32 base, alloc_base, alloc_protect, size, state, protect, type; } MBI;
IMP void* WINAPI GetStdHandle(u32);
IMP int WINAPI WriteFile(void*, const void*, u32, u32*, void*);
IMP void WINAPI ExitProcess(u32);
IMP void WINAPI ExitThread(u32);
IMP void* WINAPI CreateThread(void*, u32, thread_fn, void*, u32, u32*);
IMP void* WINAPI CreateEventW(void*, int, int, const void*);
IMP u32 WINAPI WaitForSingleObject(void*, u32);
IMP int WINAPI GetExitCodeThread(void*, u32*);
IMP int WINAPI CloseHandle(void*);
IMP u32 WINAPI VirtualQuery(const void*, MBI*, u32);
IMP void* WINAPI LoadLibraryA(const char*);
IMP void* WINAPI GetProcAddress(void*, const char*);
typedef void* (*beginthreadex_fn)(void*, u32, thread_fn, void*, u32, u32*);

/* The calling thread's own TEB: StackBase (fs:[4]) is the stack top, StackLimit (fs:[8]) the bottom. */
static inline __attribute__((unused)) u32 teb_base(void) { u32 v; __asm__ volatile("movl %%fs:4, %0" : "=r"(v)); return v; }
static inline __attribute__((unused)) u32 teb_limit(void) { u32 v; __asm__ volatile("movl %%fs:8, %0" : "=r"(v)); return v; }
static inline __attribute__((unused)) u32 get_esp(void) { u32 v; __asm__ volatile("movl %%esp, %0" : "=r"(v)); return v; }
static inline __attribute__((unused)) void say(const char* s) { u32 n = 0, l = 0; while (s[l]) ++l; WriteFile(GetStdHandle((u32)-11), s, l, &n, 0); }
static inline __attribute__((unused)) void hexout(u32 v) {
    char b[9]; int i;
    for (i = 0; i != 8; ++i) b[i] = "0123456789abcdef"[(v >> (28 - 4 * i)) & 15];
    b[8] = 0; say(b);
}

static u32 run_worker(thread_fn fn, void* arg, u32 stack_size, u32* exit_code) {
    void* h = CreateThread(0, stack_size, fn, arg, 0, 0);
    u32 r = WaitForSingleObject(h, 0xFFFFFFFFu);
    if (exit_code) GetExitCodeThread(h, exit_code);
    CloseHandle(h);
    return r;
}

#if MODE == 1
static volatile u32 g_esp, g_base, g_limit;
static volatile u32 g_vq_alloc, g_vq_state, g_vq_type;
static volatile u32 g_size[8];
static volatile u32 g_outer_esp, g_outer_base, g_outer_limit;
static volatile u32 g_inner_esp, g_inner_base, g_inner_limit, g_inner_state;
static volatile u32 g_exit_esp, g_park_esp, g_fail;
static void* volatile g_never;

static void expect(int cond, const char* what) {
    say("worker-stack: "); say(what); say(cond ? " ok\n" : " FAILED\n");
    if (!cond) ++g_fail;
}

static u32 WINAPI worker_probe(void* arg) {
    volatile u8 scratch[3584];  /* under a page, so no stack-probe helper is linked in */
    MBI m;
    u32 i, esp = get_esp();
    (void)arg;
    /* On the creator's stack this frame would overwrite the creator's bytes below its ESP. */
    for (i = 0; i != sizeof scratch; ++i) scratch[i] = 0xEE;
    g_esp = esp; g_base = teb_base(); g_limit = teb_limit();
    VirtualQuery((const void*)esp, &m, sizeof m);
    g_vq_alloc = m.alloc_base; g_vq_state = m.state; g_vq_type = m.type;
    return 0;
}

static u32 WINAPI worker_size(void* arg) {
    g_size[(u32)arg] = teb_base() - teb_limit();
    return 0;
}

static u32 WINAPI worker_exit(void* arg) {
    (void)arg;
    g_exit_esp = get_esp();
    ExitThread(7);
    return 0;
}

static u32 WINAPI worker_park(void* arg) {
    (void)arg;
    g_park_esp = get_esp();
    WaitForSingleObject(g_never, 0xFFFFFFFFu);  /* an INFINITE wait nothing can satisfy: the body parks */
    return 0;
}

static u32 WINAPI worker_inner(void* arg) {
    (void)arg;
    g_inner_esp = get_esp(); g_inner_base = teb_base(); g_inner_limit = teb_limit();
    return 0;
}

static u32 WINAPI worker_outer(void* arg) {
    void* h;
    MBI m;
    (void)arg;
    g_outer_esp = get_esp(); g_outer_base = teb_base(); g_outer_limit = teb_limit();
    h = CreateThread(0, 0, worker_inner, 0, 0, 0);
    WaitForSingleObject(h, 0xFFFFFFFFu);
    CloseHandle(h);
    VirtualQuery((const void*)g_inner_esp, &m, sizeof m);
    g_inner_state = m.state;
    return 0;
}

void WINAPI fixture_start(void) {
    static const struct { u32 request, want; } sizes[6] = {
        {0, 0x100000}, {1000, 0x40000}, {0x80000, 0x80000},
        {0x180000, 0x180000}, {0x400000, 0x200000}, {0xFFFFFFFFu, 0x200000}};
    volatile u8* below;
    void* h;
    beginthreadex_fn begin;
    MBI m;
    u32 i, esp, main_base, main_limit, fill_ok = 1, exit_code = 0, r;

    g_fail = 0;
    esp = get_esp(); main_base = teb_base(); main_limit = teb_limit();
    /* Bytes the creator's stack holds below its ESP while the worker runs; the worker's 4 KiB frame covers them. */
    below = (volatile u8*)(esp - 1024u);
    for (i = 0; i != 512; ++i) below[i] = 0x5A;
    run_worker(worker_probe, 0, 0, 0);
    for (i = 0; i != 512; ++i) if (below[i] != 0x5A) fill_ok = 0;

    expect(fill_ok, "creator stack below ESP untouched by a worker with a 4 KiB frame");
    expect(teb_base() == main_base && teb_limit() == main_limit, "creator TEB StackBase/StackLimit restored after worker");
    expect(g_esp >= g_limit && g_esp < g_base, "worker ESP inside TEB StackLimit..StackBase");
    expect(g_esp < main_limit || g_esp >= main_base, "worker stack distinct from the main stack");
    expect(g_vq_alloc == g_limit && g_vq_state == 0x1000u && g_vq_type == 0x20000u,
           "VirtualQuery on a worker stack: AllocationBase is StackLimit, MEM_COMMIT, MEM_PRIVATE");

    for (i = 0; i != 6; ++i) {
        run_worker(worker_size, (void*)i, sizes[i].request, 0);
        expect(g_size[i] == sizes[i].want, "CreateThread dwStackSize defaults to PE reserve and clamps to 256 KiB..2 MiB");
    }
    /* msvcrt's own entry point, resolved by name: its import has no direct route in this fixture's link. */
    begin = (beginthreadex_fn)GetProcAddress(LoadLibraryA("msvcrt.dll"), "_beginthreadex");
    h = begin(0, 0x80000u, worker_size, (void*)6, 0, 0);
    WaitForSingleObject(h, 0xFFFFFFFFu);
    CloseHandle(h);
    expect(g_size[6] == 0x80000u, "_beginthreadex dwStackSize 512 KiB honoured");

    run_worker(worker_outer, 0, 0, 0);
    expect(g_inner_base <= g_outer_limit || g_inner_limit >= g_outer_base, "nested worker stack does not overlap its creator's");
    expect(g_inner_esp >= g_inner_limit && g_inner_esp < g_inner_base, "nested worker ESP inside its own stack");
    expect(g_inner_state == 0x10000u, "nested worker stack unmapped once it returned (MEM_FREE)");
    VirtualQuery((const void*)g_outer_esp, &m, sizeof m);
    expect(m.state == 0x10000u, "returned worker stack unmapped (MEM_FREE)");

    r = run_worker(worker_exit, 0, 0, &exit_code);
    expect(exit_code == 7, "ExitThread(7): the worker's exit code is recorded");
    VirtualQuery((const void*)g_exit_esp, &m, sizeof m);
    expect(m.state == 0x10000u, "ExitThread: worker stack unmapped (MEM_FREE)");

    g_never = CreateEventW(0, 1, 0, 0);
    h = CreateThread(0, 0, worker_park, 0, 0, 0);
    r = WaitForSingleObject(h, 0xFFFFFFFFu);
    GetExitCodeThread(h, &exit_code);
    CloseHandle(h);
    expect(r == 0 && exit_code == 259, "parked worker: handle signals and it reports STILL_ACTIVE");
    VirtualQuery((const void*)g_park_esp, &m, sizeof m);
    expect(m.state == 0x10000u, "ThreadPark: worker stack unmapped (MEM_FREE)");
    CloseHandle(g_never);

    if (g_fail == 0) say("worker-stack: all checks passed\n");
    ExitProcess(g_fail == 0 ? 42u : 1u);
}
#else
static u32 WINAPI worker_overflow(void* arg) {
    (void)arg;
    say("worker-stack: guard limit=0x"); hexout(teb_limit()); say("\n");
    *(volatile u32*)(teb_limit() - 8u) = 1u;  /* the dword below StackLimit: inside the unmapped guard page */
    return 0;
}

void WINAPI fixture_start(void) {
    run_worker(worker_overflow, 0, 0, 0);
    ExitProcess(0);
}
#endif
C
for mode in 1 2; do
  "${cc[@]}" -O1 -Wall -Wextra -Werror -Wno-attributes -ffreestanding -fno-builtin -fno-stack-protector \
    -fno-asynchronous-unwind-tables -mno-sse -mno-mmx -mno-80387 -nostdlib -DMODE="$mode" \
    -Wl,--entry,_fixture_start@0 -Wl,--subsystem,console -Wl,--stack,1048576 \
    -o "$tmp/image-$mode" "$tmp/fixture.c" -lkernel32
  # Some PE toolchains append an extension to -o; the driver takes the image path as given.
  [[ -e "$tmp/image-$mode" ]] || mv "$tmp/image-$mode".* "$tmp/image-$mode"
done
"${CXX:-c++}" -std=c++17 -O1 -g -mno-red-zone -fsanitize=address,undefined -fno-sanitize-recover=undefined \
  -Wall -Wextra -Werror "$here/x86-worker-stack.cpp" -o "$tmp/x86-worker-stack"
set +e
raw=$("$tmp/x86-worker-stack" "$tmp/image-1" "$tmp/image-2" 2>&1)
rc=$?
set -e
printf '%s\n' "$raw"
[[ "$rc" -eq 0 ]] || { echo "X86-WORKER-STACK FAIL: driver exit $rc"; exit 1; }
grep -q 'worker-stack: all checks passed' <<<"$raw"
grep -q 'overflow faulted at guard page' <<<"$raw"
echo "X86-WORKER-STACK PASS: workers run on their own stacks and TEB windows, VirtualQuery reports them as MEM_PRIVATE, dwStackSize is clamped, nested and exited or parked workers unmap their stacks, and an overflow faults on the guard page"
