#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# PE32 resumable cooperative worker test (#634, #637): verifies workers blocked in INFINITE
# WaitForSingleObject(Ex) and WaitForMultipleObjects(Ex) on events, semaphores, mutexes,
# and thread handles keep their stack/TEB/registers/TLS/x87/SSE intact while parked,
# resume when signaled, support multi-worker chains, TerminateThread, unwakeable shutdown
# joins, and native-event probes; and that workers parked in SleepConditionVariableSRW
# (exclusive/shared) and SleepConditionVariableCS, in finite waits and Sleep polls past
# their deadline, in GetQueuedCompletionStatus, and in a self-SuspendThread resume
# correctly, with condition variable waiter counts cleaned up on TerminateThread/abandon.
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
#define ERROR_TIMEOUT 1460u
#define ERROR_ABANDONED_WAIT_0 735u
#define CONDITION_VARIABLE_LOCKMODE_SHARED 1u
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
IMP void* WINAPI GetCurrentThread(void);
IMP u32 WINAPI GetLastError(void);
IMP void WINAPI AcquireSRWLockExclusive(void*);
IMP void WINAPI AcquireSRWLockShared(void*);
IMP void WINAPI ReleaseSRWLockExclusive(void*);
IMP void WINAPI ReleaseSRWLockShared(void*);
IMP int WINAPI SleepConditionVariableSRW(void*, void*, u32, u32);
IMP int WINAPI SleepConditionVariableCS(void*, void*, u32);
IMP void WINAPI WakeConditionVariable(void*);
IMP void WINAPI WakeAllConditionVariable(void*);
IMP void WINAPI InitializeCriticalSection(void*);
IMP void WINAPI EnterCriticalSection(void*);
IMP void WINAPI LeaveCriticalSection(void*);
IMP void WINAPI DeleteCriticalSection(void*);
IMP void* WINAPI CreateIoCompletionPort(void*, void*, u32, u32);
IMP int WINAPI PostQueuedCompletionStatus(void*, u32, u32, void*);
IMP int WINAPI GetQueuedCompletionStatus(void*, u32*, u32*, void**, u32);
IMP u32 WINAPI SuspendThread(void*);
IMP u32 WINAPI ResumeThread(void*);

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

/* --- 8. SleepConditionVariableSRW (exclusive): request/ack handshake over two condition variables --- */
static u32 g_xlock, g_xreq_cv, g_xack_cv;
static volatile u32 g_xreq, g_xack, g_xsum, g_xquit;

static u32 WINAPI srw_excl_worker(void* arg) {
    volatile u32 canary = 0x5E5Eu ^ (u32)arg;
    u32 seen = 0;
    AcquireSRWLockExclusive(&g_xlock);
    for (;;) {
        while (g_xreq == seen) {
            if (SleepConditionVariableSRW(&g_xreq_cv, &g_xlock, INFINITE, 0) != 1) return 0xBAD1u;
            if (*(volatile u32*)&g_xlock == 0) return 0xBAD2u; /* the lock is held again on return */
        }
        if (canary != (0x5E5Eu ^ (u32)arg)) return 0xBAD3u;
        seen = g_xreq;
        if (g_xquit) break;
        g_xsum += seen * 3u;
        g_xack = seen;
        WakeConditionVariable(&g_xack_cv);
    }
    ReleaseSRWLockExclusive(&g_xlock);
    return 0x5Eu;
}

/* --- 9. SleepConditionVariableSRW (shared) + WakeAllConditionVariable to two readers --- */
static u32 g_slock, g_scv;
static volatile u32 g_sgen, g_squit, g_shits;
static void* volatile g_ssem;

static u32 WINAPI srw_shared_worker(void* arg) {
    u32 seen = 0;
    (void)arg;
    AcquireSRWLockShared(&g_slock);
    for (;;) {
        while (g_sgen == seen) {
            if (SleepConditionVariableSRW(&g_scv, &g_slock, INFINITE, CONDITION_VARIABLE_LOCKMODE_SHARED) != 1) return 0xBAD4u;
            if (*(volatile u32*)&g_slock == 0) return 0xBAD5u;
        }
        seen = g_sgen;
        if (g_squit) break;
        ++g_shits;
        ReleaseSemaphore(g_ssem, 1, 0);
    }
    ReleaseSRWLockShared(&g_slock);
    return 0x5Au;
}

/* --- 10. SleepConditionVariableCS --- */
static u32 g_cs[8], g_cs_cv;
static volatile u32 g_cs_flag, g_cs_seen;

static u32 WINAPI cs_worker(void* arg) {
    u32 r = 1;
    (void)arg;
    EnterCriticalSection(g_cs);
    while (!g_cs_flag && r == 1) r = (u32)SleepConditionVariableCS(&g_cs_cv, g_cs, INFINITE);
    g_cs_seen = g_cs_flag;
    LeaveCriticalSection(g_cs);
    return r == 1 ? 0x66u : 0xBAD6u;
}

/* --- 11. Finite waits and Sleep polls past their idle threshold resume after their deadline --- */
static void* volatile g_tev;
static u32 g_tlock, g_tcv;
static volatile u32 g_sleep_ticks;

static u32 WINAPI timed_worker(void* arg) {
    volatile u32 canary = 0x7157u ^ (u32)arg;
    u32 timeouts = 0, r;
    for (;;) {
        r = WaitForSingleObject(g_tev, (u32)arg);
        if (r == WAIT_OBJECT_0) break;
        if (r != WAIT_TIMEOUT) return 0xBAD7u;
        if (++timeouts >= 8u) break;
    }
    if (canary != (0x7157u ^ (u32)arg)) return 0xBAD8u;
    return r == WAIT_OBJECT_0 ? 0x1000u + timeouts : timeouts;
}
static u32 WINAPI sleep_worker(void* arg) {
    volatile u32 canary = 0x5EE9u;
    u32 i;
    (void)arg;
    for (i = 0; i < 72u; ++i) { Sleep(15); ++g_sleep_ticks; }
    return canary == 0x5EE9u ? 0x51u : 0xBAD9u;
}
static u32 WINAPI cv_timed_worker(void* arg) {
    u32 n = 0;
    (void)arg;
    AcquireSRWLockExclusive(&g_tlock);
    for (;;) {
        if (SleepConditionVariableSRW(&g_tcv, &g_tlock, 20, 0)) { n = 0xBADAu; break; }
        if (GetLastError() != ERROR_TIMEOUT || *(volatile u32*)&g_tlock == 0) { n = 0xBADBu; break; }
        if (++n >= 7u) break;
    }
    ReleaseSRWLockExclusive(&g_tlock);
    return n;
}

/* --- 12. GetQueuedCompletionStatus on an empty port --- */
static void* volatile g_port;
static volatile u32 g_iocp_sum, g_iocp_err, g_iocp_ov;

static u32 WINAPI iocp_worker(void* arg) {
    u32 bytes, key;
    void* ov;
    (void)arg;
    for (;;) {
        ov = (void*)1;
        if (!GetQueuedCompletionStatus(g_port, &bytes, &key, &ov, INFINITE)) {
            g_iocp_err = GetLastError();
            g_iocp_ov = (u32)ov;
            return 0x10Cu;
        }
        if ((u32)ov != 0x1234u) return 0xBADCu;
        g_iocp_sum += bytes * key;
    }
}

/* --- 13. Self-SuspendThread --- */
static volatile u32 g_susp_ret, g_susp_after;

static u32 WINAPI suspend_worker(void* arg) {
    volatile u32 canary = 0x5059u;
    (void)arg;
    g_susp_ret = SuspendThread(GetCurrentThread());
    g_susp_after = 1;
    return canary == 0x5059u ? 0x5Eu : 0xBADDu;
}

/* --- 14 & 15. Condition variable waiters terminated / abandoned leave no waiter count behind --- */
static u32 g_klock, g_kcv;

static u32 WINAPI cv_never_worker(void* arg) {
    (void)arg;
    AcquireSRWLockExclusive(&g_klock);
    SleepConditionVariableSRW(&g_kcv, &g_klock, INFINITE, 0);
    ReleaseSRWLockExclusive(&g_klock);
    return 0x99u;
}
/* A wake with no waiter is lost, so a zero-timeout wait then times out. A leaked waiter count would record the wake. */
static int cv_has_no_stale_waiter(void* cv, u32* lock) {
    u32 r, err;
    WakeConditionVariable(cv);
    AcquireSRWLockExclusive(lock);
    r = (u32)SleepConditionVariableSRW(cv, lock, 0, 0);
    err = GetLastError();
    ReleaseSRWLockExclusive(lock);
    return r == 0 && err == ERROR_TIMEOUT;
}

void WINAPI fixture_start(void) {
    MBI m;
    u32 ec = 0, r, i, ok;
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

    /* Test 8: SleepConditionVariableSRW (exclusive) multi-round handshake with WakeConditionVariable */
    g_xreq = 0; g_xack = 0; g_xsum = 0; g_xquit = 0;
    h = CreateThread(0, 0, srw_excl_worker, (void*)0x24u, 0, 0);
    ok = 1;
    for (i = 1; i <= 4u; ++i) {
        AcquireSRWLockExclusive(&g_xlock);
        g_xreq = i;
        WakeConditionVariable(&g_xreq_cv);
        while (g_xack != i) {
            if (SleepConditionVariableSRW(&g_xack_cv, &g_xlock, INFINITE, 0) != 1) { ok = 0; break; }
        }
        ReleaseSRWLockExclusive(&g_xlock);
        if (!ok) break;
        if (i == 1u) {
            GetExitCodeThread(h, &ec);
            ok = ec == STILL_ACTIVE;
        }
    }
    expect(ok && g_xsum == 3u * (1u + 2u + 3u + 4u), "SleepConditionVariableSRW(exclusive) worker handshake resumed across 4 rounds");
    AcquireSRWLockExclusive(&g_xlock);
    g_xquit = 1; g_xreq = 99u;
    WakeAllConditionVariable(&g_xreq_cv);
    ReleaseSRWLockExclusive(&g_xlock);
    r = WaitForSingleObject(h, INFINITE);
    GetExitCodeThread(h, &ec);
    expect(r == WAIT_OBJECT_0 && ec == 0x5Eu && g_xlock == 0,
           "SleepConditionVariableSRW(exclusive) worker re-took its lock on each resume and exited cleanly");
    CloseHandle(h);
    expect(cv_has_no_stale_waiter(&g_xreq_cv, &g_xlock), "resumed condition variable waiter left no stale waiter count");

    /* Test 9: SleepConditionVariableSRW (shared) + WakeAllConditionVariable to two parked readers */
    g_ssem = CreateSemaphoreA(0, 0, 8, 0);
    g_sgen = 1; g_squit = 0; g_shits = 0;
    ha = CreateThread(0, 0, srw_shared_worker, 0, 0, 0);
    hb = CreateThread(0, 0, srw_shared_worker, 0, 0, 0);
    ok = WaitForSingleObject(g_ssem, INFINITE) == WAIT_OBJECT_0 && WaitForSingleObject(g_ssem, INFINITE) == WAIT_OBJECT_0;
    for (i = 2; ok && i <= 3u; ++i) {
        AcquireSRWLockExclusive(&g_slock);
        g_sgen = i;
        WakeAllConditionVariable(&g_scv);
        ReleaseSRWLockExclusive(&g_slock);
        ok = WaitForSingleObject(g_ssem, INFINITE) == WAIT_OBJECT_0 && WaitForSingleObject(g_ssem, INFINITE) == WAIT_OBJECT_0;
    }
    expect(ok && g_shits == 6u, "WakeAllConditionVariable resumed both shared-mode SRW waiters each round");
    AcquireSRWLockExclusive(&g_slock);
    g_squit = 1; g_sgen = 99u;
    WakeAllConditionVariable(&g_scv);
    ReleaseSRWLockExclusive(&g_slock);
    r = WaitForSingleObject(ha, INFINITE);
    GetExitCodeThread(ha, &ec);
    ok = r == WAIT_OBJECT_0 && ec == 0x5Au;
    r = WaitForSingleObject(hb, INFINITE);
    GetExitCodeThread(hb, &ec);
    expect(ok && r == WAIT_OBJECT_0 && ec == 0x5Au && g_slock == 0, "shared-mode SRW waiters exited cleanly and released the lock");
    CloseHandle(ha); CloseHandle(hb); CloseHandle(g_ssem);

    /* Test 10: SleepConditionVariableCS worker wake */
    InitializeCriticalSection(g_cs);
    g_cs_flag = 0; g_cs_seen = 0;
    h = CreateThread(0, 0, cs_worker, 0, 0, 0);
    Sleep(0);
    GetExitCodeThread(h, &ec);
    expect(ec == STILL_ACTIVE && g_cs_seen == 0, "SleepConditionVariableCS worker parked on an unsignaled variable");
    EnterCriticalSection(g_cs);
    g_cs_flag = 0x77u;
    WakeConditionVariable(&g_cs_cv);
    LeaveCriticalSection(g_cs);
    r = WaitForSingleObject(h, INFINITE);
    GetExitCodeThread(h, &ec);
    expect(r == WAIT_OBJECT_0 && ec == 0x66u && g_cs_seen == 0x77u, "WakeConditionVariable resumed the SleepConditionVariableCS worker");
    CloseHandle(h); DeleteCriticalSection(g_cs);

    /* Test 11: finite waits and Sleep polls park at their idle threshold and resume after their deadline */
    g_tev = CreateEventW(0, 0, 0, 0);
    h = CreateThread(0, 0, timed_worker, (void*)30u, 0, 0);
    Sleep(0);
    GetExitCodeThread(h, &ec);
    expect(ec == STILL_ACTIVE, "worker polling a finite WaitForSingleObject parked at its idle threshold");
    r = WaitForSingleObject(h, INFINITE);
    GetExitCodeThread(h, &ec);
    expect(r == WAIT_OBJECT_0 && ec == 8u, "parked finite WaitForSingleObject resumed with WAIT_TIMEOUT after each deadline, not abandoned");
    CloseHandle(h);
    h = CreateThread(0, 0, timed_worker, (void*)60000u, 0, 0);
    Sleep(0);
    SetEvent(g_tev);
    r = WaitForSingleObject(h, INFINITE);
    GetExitCodeThread(h, &ec);
    expect(r == WAIT_OBJECT_0 && ec == 0x1003u, "parked finite WaitForSingleObject resumed early when its event was set");
    CloseHandle(h); CloseHandle(g_tev);
    g_sleep_ticks = 0;
    h = CreateThread(0, 0, sleep_worker, 0, 0, 0);
    Sleep(0);
    GetExitCodeThread(h, &ec);
    expect(ec == STILL_ACTIVE && g_sleep_ticks < 72u, "Sleep poller parked at its poll threshold");
    r = WaitForSingleObject(h, INFINITE);
    GetExitCodeThread(h, &ec);
    expect(r == WAIT_OBJECT_0 && ec == 0x51u && g_sleep_ticks == 72u, "parked Sleep poller resumed after each sleep and kept its state");
    CloseHandle(h);
    h = CreateThread(0, 0, cv_timed_worker, 0, 0, 0);
    r = WaitForSingleObject(h, INFINITE);
    GetExitCodeThread(h, &ec);
    expect(r == WAIT_OBJECT_0 && ec == 7u && g_tlock == 0,
           "parked finite SleepConditionVariableSRW timed out with ERROR_TIMEOUT and its lock held");
    CloseHandle(h);
    expect(cv_has_no_stale_waiter(&g_tcv, &g_tlock), "timed-out condition variable waiter left no stale waiter count");

    /* Test 12: GetQueuedCompletionStatus worker wakes on PostQueuedCompletionStatus and on port close */
    g_port = CreateIoCompletionPort((void*)0xFFFFFFFFu, 0, 0, 1);
    g_iocp_sum = 0; g_iocp_err = 0; g_iocp_ov = 1;
    h = CreateThread(0, 0, iocp_worker, 0, 0, 0);
    Sleep(0);
    GetExitCodeThread(h, &ec);
    expect(g_port != 0 && ec == STILL_ACTIVE && g_iocp_sum == 0, "GetQueuedCompletionStatus worker parked on an empty port");
    PostQueuedCompletionStatus(g_port, 3u, 5u, (void*)0x1234u);
    Sleep(0);
    ok = g_iocp_sum == 15u;
    PostQueuedCompletionStatus(g_port, 4u, 7u, (void*)0x1234u);
    Sleep(0);
    GetExitCodeThread(h, &ec);
    expect(ok && g_iocp_sum == 15u + 28u && ec == STILL_ACTIVE, "PostQueuedCompletionStatus resumed the worker for each packet");
    CloseHandle(g_port);
    r = WaitForSingleObject(h, INFINITE);
    GetExitCodeThread(h, &ec);
    expect(r == WAIT_OBJECT_0 && ec == 0x10Cu && g_iocp_err == ERROR_ABANDONED_WAIT_0 && g_iocp_ov == 0,
           "closing the port resumed the worker with ERROR_ABANDONED_WAIT_0");
    CloseHandle(h);

    /* Test 13: self-SuspendThread parks until ResumeThread; SuspendThread then returns the prior count 0 */
    g_susp_ret = 0xFFFFu; g_susp_after = 0;
    h = CreateThread(0, 0, suspend_worker, 0, 0, 0);
    Sleep(0);
    GetExitCodeThread(h, &ec);
    expect(ec == STILL_ACTIVE && g_susp_after == 0, "self-suspended worker parked");
    r = ResumeThread(h);
    expect(r == 1u && ResumeThread(h) == 0u, "ResumeThread of a self-suspended worker returned 1, then 0");
    r = WaitForSingleObject(h, INFINITE);
    GetExitCodeThread(h, &ec);
    expect(r == WAIT_OBJECT_0 && ec == 0x5Eu && g_susp_ret == 0 && g_susp_after == 1,
           "resumed worker continued after SuspendThread, which returned 0");
    CloseHandle(h);

    /* Test 14: TerminateThread on a condition-variable-parked worker */
    h = CreateThread(0, 0, cv_never_worker, 0, 0, 0);
    Sleep(0);
    GetExitCodeThread(h, &ec);
    ok = ec == STILL_ACTIVE && g_klock == 0;
    TerminateThread(h, 0x78u);
    r = WaitForSingleObject(h, 0);
    GetExitCodeThread(h, &ec);
    expect(ok && r == WAIT_OBJECT_0 && ec == 0x78u && cv_has_no_stale_waiter(&g_kcv, &g_klock),
           "TerminateThread on a condition variable waiter removed its waiter count");
    CloseHandle(h);

    /* Test 15: unwakeable INFINITE join abandons a condition-variable-parked worker */
    h = CreateThread(0, 0, cv_never_worker, 0, 0, 0);
    r = WaitForSingleObject(h, INFINITE);
    GetExitCodeThread(h, &ec);
    expect(r == WAIT_OBJECT_0 && ec == STILL_ACTIVE && cv_has_no_stale_waiter(&g_kcv, &g_klock),
           "abandoned condition variable waiter removed its waiter count");
    CloseHandle(h);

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
grep -q 'condition variable waiter counts cleaned on terminate/abandon ok' <<<"$raw"
echo "X86-WORKER-RESUME PASS: resumable cooperative workers preserve stack/TEB/registers/x87/SSE/TLS across INFINITE waits, handle WaitForMultipleObjects any/all, semaphores, mutexes, thread joins, multi-worker chains, TerminateThread, shutdown abandonment, and native-event probes; condition variable (SRW exclusive/shared, CS), timed wait and Sleep deadline, completion port and self-SuspendThread parks resume, and condition variable waiter counts never leak"
