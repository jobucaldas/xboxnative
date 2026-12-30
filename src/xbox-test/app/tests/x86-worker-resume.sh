#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# PE32 resumable cooperative worker test (#634): verifies workers blocked in INFINITE
# WaitForSingleObject(Ex) and WaitForMultipleObjects(Ex) on events, semaphores, mutexes,
# and thread handles keep their stack/TEB/registers/TLS/x87/SSE intact while parked,
# resume when signaled, support multi-worker chains, TerminateThread, unwakeable shutdown
# joins, and native-event probes.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
cc32="${I686_CC:-$(command -v i686-w64-mingw32-gcc || true)}"
if [[ -z $cc32 ]]; then
  cc32=$(ls -d /nix/store/*-i686-w64-mingw32-gcc-wrapper-*/bin/i686-w64-mingw32-gcc 2>/dev/null | head -n1 || true)
fi
cc=("$cc32")
if [[ -z $cc32 ]]; then
  command -v clang >/dev/null && [[ -d /usr/lib/wine/i386-windows ]] || { echo "x86-worker-resume: no i686 PE toolchain (set I686_CC)" >&2; exit 1; }
  cc=(clang --target=i686-w64-windows-gnu -fuse-ld=lld -L/usr/lib/wine/i386-windows)
fi
tmp=$(mktemp -d "${TMPDIR:-/tmp}/x86-worker-resume.XXXXXX"); trap 'rm -rf "$tmp"' EXIT
cat > "$tmp/fixture.c" <<'C'
/* SPDX-License-Identifier: GPL-3.0-or-later
 * Freestanding i686 (PE32) fixture exercising resumable cooperative workers. */
typedef unsigned int u32;
typedef unsigned char u8;
#define WINAPI __attribute__((stdcall))
#define IMP __declspec(dllimport)
#define INFINITE 0xFFFFFFFFu
#define WAIT_OBJECT_0 0u
#define WAIT_TIMEOUT 258u
#define STILL_ACTIVE 259u
typedef u32(WINAPI* thread_fn)(void*);
typedef struct { u32 base, alloc_base, alloc_protect, size, state, protect, type; } MBI;

IMP void* WINAPI GetStdHandle(u32);
IMP int WINAPI WriteFile(void*, const void*, u32, u32*, void*);
IMP void WINAPI ExitProcess(u32);
IMP void* WINAPI CreateThread(void*, u32, thread_fn, void*, u32, u32*);
IMP void* WINAPI CreateEventW(void*, int, int, const void*);
IMP int WINAPI SetEvent(void*);
IMP int WINAPI ResetEvent(void*);
IMP void* WINAPI CreateSemaphoreA(void*, int, int, const char*);
IMP int WINAPI ReleaseSemaphore(void*, int, int*);
IMP void* WINAPI CreateMutexA(void*, int, const char*);
IMP int WINAPI ReleaseMutex(void*);
IMP u32 WINAPI WaitForSingleObject(void*, u32);
IMP u32 WINAPI WaitForMultipleObjects(u32, void* const*, int, u32);
IMP int WINAPI GetExitCodeThread(void*, u32*);
IMP int WINAPI TerminateThread(void*, u32);
IMP int WINAPI CloseHandle(void*);
IMP void WINAPI Sleep(u32);
IMP int WINAPI SwitchToThread(void);
IMP u32 WINAPI VirtualQuery(const void*, MBI*, u32);
IMP u32 WINAPI TlsAlloc(void);
IMP int WINAPI TlsSetValue(u32, void*);
IMP void* WINAPI TlsGetValue(u32);
IMP u32 WINAPI GetCurrentThreadId(void);

static inline u32 get_esp(void) { u32 v; __asm__ volatile("movl %%esp, %0" : "=r"(v)); return v; }
static inline void say(const char* s) { u32 n = 0, l = 0; while (s[l]) ++l; WriteFile(GetStdHandle((u32)-11), s, l, &n, 0); }

static volatile u32 g_fail;
static void expect(int cond, const char* what) {
    say("worker-resume: "); say(what); say(cond ? " ok\n" : " FAILED\n");
    if (!cond) ++g_fail;
}

/* --- 1. Multi-round event handshake + register/stack/TLS/x87/SSE preservation --- */
static void* volatile g_work_ev;
static void* volatile g_done_ev;
static volatile u32 g_payload, g_result, g_quit, g_worker_esp, g_tls_slot;
static volatile u32 g_state_ok, g_worker_tid;

static u32 WINAPI handshake_worker(void* arg) {
    volatile u32 stack_canary = 0xA5A55A5Au ^ (u32)arg;
    u32 accum = 0x100u;
    u32 round = 0;
    u32 xmm_in[4] = {0x11223344u, 0x55667788u, 0x99AABBCCu, 0xDDEEFF00u};
    u32 xmm_out[4] = {0, 0, 0, 0};
    double fpu_val = 42.5;
    double fpu_out = 0.0;

    g_worker_esp = get_esp();
    g_worker_tid = GetCurrentThreadId();
    TlsSetValue(g_tls_slot, (void*)0xCAFE1234u);

    for (;;) {
        /* Load x87 and XMM3 before blocking; verify both survive park/resume intact. */
        __asm__ volatile(
            "fldl %0\n\t"
            "movdqu %1, %%xmm3\n\t"
            : : "m"(fpu_val), "m"(xmm_in) : "xmm3"
        );
        u32 r = WaitForSingleObject(g_work_ev, INFINITE);
        __asm__ volatile(
            "fstpl %0\n\t"
            "movdqu %%xmm3, %1\n\t"
            : "=m"(fpu_out), "=m"(xmm_out) : : "xmm3"
        );
        if (r != WAIT_OBJECT_0) return 0xBAD1u;
        if (stack_canary != (0xA5A55A5Au ^ (u32)arg)) return 0xBAD2u;
        if ((u32)TlsGetValue(g_tls_slot) != 0xCAFE1234u) return 0xBAD3u;
        if (GetCurrentThreadId() != g_worker_tid) return 0xBAD4u;
        if (xmm_out[0] != xmm_in[0] || xmm_out[1] != xmm_in[1] ||
            xmm_out[2] != xmm_in[2] || xmm_out[3] != xmm_in[3]) return 0xBAD5u;
        if (fpu_out != 42.5) return 0xBAD6u;

        if (g_quit) break;
        ++round;
        accum += g_payload * round;
        g_result = accum;
        SetEvent(g_done_ev);
    }
    g_state_ok = 1;
    return 0x1234u;
}

/* --- 2. WaitForMultipleObjects any & all --- */
static void* volatile g_evA;
static void* volatile g_evB;
static volatile u32 g_wfmo_any_r, g_wfmo_all_done;

static u32 WINAPI wfmo_worker(void* arg) {
    void* hs[2];
    (void)arg;
    hs[0] = g_evA; hs[1] = g_evB;
    g_wfmo_any_r = WaitForMultipleObjects(2, hs, 0, INFINITE);
    if (WaitForMultipleObjects(2, hs, 1, INFINITE) == WAIT_OBJECT_0) g_wfmo_all_done = 1;
    return 77u;
}

/* --- 3. Semaphore and mutex wakes --- */
static void* volatile g_sem;
static void* volatile g_mtx;
static volatile u32 g_sem_woke, g_mtx_woke;

static u32 WINAPI sync_worker(void* arg) {
    (void)arg;
    if (WaitForSingleObject(g_sem, INFINITE) == WAIT_OBJECT_0) g_sem_woke = 1;
    if (WaitForSingleObject(g_mtx, INFINITE) == WAIT_OBJECT_0) {
        g_mtx_woke = 1;
        ReleaseMutex(g_mtx);
    }
    return 88u;
}

/* --- 4. Two-worker chain (A waits ev1 -> sets ev2; B waits ev2 -> sets ev3) --- */
static void* volatile g_c1;
static void* volatile g_c2;
static void* volatile g_c3;
static volatile u32 g_chain_order;

static u32 WINAPI chain_a(void* arg) {
    (void)arg;
    if (WaitForSingleObject(g_c1, INFINITE) == WAIT_OBJECT_0) {
        g_chain_order = g_chain_order * 10u + 1u;
        SetEvent(g_c2);
    }
    return 1u;
}
static u32 WINAPI chain_b(void* arg) {
    (void)arg;
    if (WaitForSingleObject(g_c2, INFINITE) == WAIT_OBJECT_0) {
        g_chain_order = g_chain_order * 10u + 2u;
        SetEvent(g_c3);
    }
    return 2u;
}

/* --- 5. Worker waiting on another live worker's thread handle --- */
static void* volatile g_evD;
static void* volatile g_hD;
static volatile u32 g_c_joined_d;

static u32 WINAPI worker_d(void* arg) {
    (void)arg;
    WaitForSingleObject(g_evD, INFINITE);
    return 0xDDu;
}
static u32 WINAPI worker_c(void* arg) {
    u32 ec = 0;
    (void)arg;
    if (WaitForSingleObject(g_hD, INFINITE) == WAIT_OBJECT_0) {
        GetExitCodeThread(g_hD, &ec);
        if (ec == 0xDDu) g_c_joined_d = 1;
    }
    return 0xCCu;
}

/* --- 6 & 7. Parked worker terminated / abandoned on shutdown join --- */
static void* volatile g_never;
static volatile u32 g_term_esp, g_aband_esp;

static u32 WINAPI never_worker(void* arg) {
    if ((u32)arg == 1u) g_term_esp = get_esp();
    else g_aband_esp = get_esp();
    WaitForSingleObject(g_never, INFINITE);
    return 99u;
}

void WINAPI fixture_start(void) {
    MBI m;
    u32 ec = 0, r;
    void *h, *ha, *hb, *hc, *ht, *hu;

    g_fail = 0;
    g_tls_slot = TlsAlloc();
    TlsSetValue(g_tls_slot, (void*)0x0000BEEFu);

    /* Test 1: multi-round event handshake + full state preservation */
    g_work_ev = CreateEventW(0, 0, 0, 0);
    g_done_ev = CreateEventW(0, 0, 0, 0);
    g_quit = 0; g_state_ok = 0;
    h = CreateThread(0, 0, handshake_worker, (void*)0x1357u, 0, 0);
    Sleep(0); /* worker starts and parks on g_work_ev */
    GetExitCodeThread(h, &ec);
    r = WaitForSingleObject(h, 0);
    VirtualQuery((const void*)g_worker_esp, &m, sizeof m);
    expect(ec == STILL_ACTIVE && r == WAIT_TIMEOUT && m.state == 0x1000u,
           "parked worker stays STILL_ACTIVE, unsignaled, with committed stack");
    expect((u32)TlsGetValue(g_tls_slot) == 0x0000BEEFu,
           "creator TLS untouched while worker parked");

    g_payload = 10u; SetEvent(g_work_ev);
    expect(WaitForSingleObject(g_done_ev, INFINITE) == WAIT_OBJECT_0 && g_result == 0x100u + 10u,
           "handshake round 1 resumed worker and signaled done");
    g_payload = 25u; SetEvent(g_work_ev);
    expect(WaitForSingleObject(g_done_ev, INFINITE) == WAIT_OBJECT_0 && g_result == 0x100u + 10u + 50u,
           "handshake round 2 preserved worker locals/regs/x87/SSE/TLS");
    g_payload = 7u; SetEvent(g_work_ev);
    expect(WaitForSingleObject(g_done_ev, INFINITE) == WAIT_OBJECT_0 && g_result == 0x100u + 10u + 50u + 21u,
           "handshake round 3 completed");

    g_quit = 1; SetEvent(g_work_ev);
    r = WaitForSingleObject(h, INFINITE);
    GetExitCodeThread(h, &ec);
    VirtualQuery((const void*)g_worker_esp, &m, sizeof m);
    expect(r == WAIT_OBJECT_0 && ec == 0x1234u && g_state_ok == 1 && m.state == 0x10000u,
           "handshake worker exited cleanly with exit code 0x1234 and freed stack");
    CloseHandle(h); CloseHandle(g_work_ev); CloseHandle(g_done_ev);

    /* Test 2: WaitForMultipleObjects any & all */
    g_evA = CreateEventW(0, 0, 0, 0);
    g_evB = CreateEventW(0, 0, 0, 0);
    g_wfmo_any_r = 99u; g_wfmo_all_done = 0;
    h = CreateThread(0, 0, wfmo_worker, 0, 0, 0);
    Sleep(0);
    SetEvent(g_evB);
    expect(SwitchToThread() != 0 && g_wfmo_any_r == WAIT_OBJECT_0 + 1u && g_wfmo_all_done == 0,
           "WaitForMultipleObjects(any) woke on index 1 and re-parked on wait_all");
    SetEvent(g_evA);
    Sleep(0);
    expect(g_wfmo_all_done == 0, "WaitForMultipleObjects(all) stayed parked with only evA set");
    SetEvent(g_evB);
    r = WaitForSingleObject(h, INFINITE);
    GetExitCodeThread(h, &ec);
    expect(r == WAIT_OBJECT_0 && ec == 77u && g_wfmo_all_done == 1,
           "WaitForMultipleObjects(all) woke once both evA and evB were set");
    CloseHandle(h); CloseHandle(g_evA); CloseHandle(g_evB);

    /* Test 3: Semaphore & Mutex */
    g_sem = CreateSemaphoreA(0, 0, 4, 0);
    g_mtx = CreateMutexA(0, 1, 0); /* main owns mutex */
    g_sem_woke = 0; g_mtx_woke = 0;
    h = CreateThread(0, 0, sync_worker, 0, 0, 0);
    Sleep(0);
    expect(g_sem_woke == 0 && g_mtx_woke == 0, "semaphore/mutex worker parked on empty semaphore");
    ReleaseSemaphore(g_sem, 1, 0);
    Sleep(0);
    expect(g_sem_woke == 1 && g_mtx_woke == 0, "ReleaseSemaphore resumed worker, then parked on owned mutex");
    ReleaseMutex(g_mtx);
    r = WaitForSingleObject(h, INFINITE);
    GetExitCodeThread(h, &ec);
    expect(r == WAIT_OBJECT_0 && ec == 88u && g_mtx_woke == 1,
           "ReleaseMutex resumed worker and allowed it to finish");
    CloseHandle(h); CloseHandle(g_sem); CloseHandle(g_mtx);

    /* Test 4: Two-worker chain */
    g_c1 = CreateEventW(0, 0, 0, 0);
    g_c2 = CreateEventW(0, 0, 0, 0);
    g_c3 = CreateEventW(0, 0, 0, 0);
    g_chain_order = 0;
    ha = CreateThread(0, 0, chain_a, 0, 0, 0);
    hb = CreateThread(0, 0, chain_b, 0, 0, 0);
    Sleep(0);
    SetEvent(g_c1);
    r = WaitForSingleObject(g_c3, INFINITE);
    expect(r == WAIT_OBJECT_0 && g_chain_order == 12u,
           "two parked workers chained handoff A -> B -> main");
    WaitForSingleObject(ha, INFINITE); WaitForSingleObject(hb, INFINITE);
    CloseHandle(ha); CloseHandle(hb); CloseHandle(g_c1); CloseHandle(g_c2); CloseHandle(g_c3);

    /* Test 5: Worker waiting on another live worker's thread handle */
    g_evD = CreateEventW(0, 0, 0, 0);
    g_c_joined_d = 0;
    g_hD = CreateThread(0, 0, worker_d, 0, 0, 0);
    hc = CreateThread(0, 0, worker_c, 0, 0, 0);
    Sleep(0);
    expect(g_c_joined_d == 0, "worker C parked waiting on live worker D");
    SetEvent(g_evD);
    r = WaitForSingleObject(hc, INFINITE);
    GetExitCodeThread(hc, &ec);
    expect(r == WAIT_OBJECT_0 && ec == 0xCCu && g_c_joined_d == 1,
           "worker C resumed with D's exit code once D finished");
    CloseHandle(hc); CloseHandle(g_hD); CloseHandle(g_evD);

    /* Test 6: TerminateThread on a parked worker */
    g_never = CreateEventW(0, 1, 0, 0);
    ht = CreateThread(0, 0, never_worker, (void*)1u, 0, 0);
    Sleep(0);
    VirtualQuery((const void*)g_term_esp, &m, sizeof m);
    expect(m.state == 0x1000u, "parked worker stack committed before TerminateThread");
    TerminateThread(ht, 0x77u);
    r = WaitForSingleObject(ht, 0);
    GetExitCodeThread(ht, &ec);
    VirtualQuery((const void*)g_term_esp, &m, sizeof m);
    expect(r == WAIT_OBJECT_0 && ec == 0x77u && m.state == 0x10000u,
           "TerminateThread ended parked worker with code 0x77 and freed stack");
    CloseHandle(ht);

    /* Test 7: Unwakeable shutdown join abandons parked worker cleanly */
    hu = CreateThread(0, 0, never_worker, (void*)2u, 0, 0);
    r = WaitForSingleObject(hu, INFINITE);
    GetExitCodeThread(hu, &ec);
    VirtualQuery((const void*)g_aband_esp, &m, sizeof m);
    expect(r == WAIT_OBJECT_0 && ec == STILL_ACTIVE && m.state == 0x10000u,
           "unwakeable INFINITE join abandoned parked worker and freed stack");
    CloseHandle(hu); CloseHandle(g_never);

    if (g_fail == 0) say("worker-resume: all checks passed\n");
    ExitProcess(g_fail == 0 ? 42u : 1u);
}
C
"${cc[@]}" -O1 -Wall -Wextra -Werror -Wno-attributes -ffreestanding -fno-builtin -fno-stack-protector \
  -fno-asynchronous-unwind-tables -msse2 -nostdlib \
  -Wl,--entry,_fixture_start@0 -Wl,--subsystem,console -Wl,--stack,1048576 \
  -o "$tmp/image" "$tmp/fixture.c" -lkernel32
[[ -e "$tmp/image" ]] || mv "$tmp/image".* "$tmp/image"
"${CXX:-c++}" -std=c++17 -O1 -g -mno-red-zone -fsanitize=address,undefined -fno-sanitize-recover=undefined \
  -Wall -Wextra -Werror "$here/x86-worker-resume.cpp" -o "$tmp/x86-worker-resume"
set +e
raw=$("$tmp/x86-worker-resume" "$tmp/image" 2>&1)
rc=$?
set -e
printf '%s\n' "$raw"
[[ "$rc" -eq 0 ]] || { echo "X86-WORKER-RESUME FAIL: driver exit $rc"; exit 1; }
grep -q 'worker-resume: all checks passed' <<<"$raw"
grep -q 'native-event worker probe wake ok' <<<"$raw"
echo "X86-WORKER-RESUME PASS: resumable cooperative workers preserve stack/TEB/registers/x87/SSE/TLS across INFINITE waits, handle WaitForMultipleObjects any/all, semaphores, mutexes, thread joins, multi-worker chains, TerminateThread, shutdown abandonment, and native-event probes"
