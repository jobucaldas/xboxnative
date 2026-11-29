/* SPDX-License-Identifier: GPL-3.0-or-later
 * A real PE32 fixture that installs an x86 FS:[0] registration chain and asks
 * RtlUnwind to visit the two intermediate handlers. Like the real x86 routine it stops at
 * the target frame without calling the target's handler. */
#include <windows.h>
#include <winternl.h>
#include <stdio.h>
#include <stdint.h>

struct guest_seh_frame { struct guest_seh_frame* next; EXCEPTION_ROUTINE* handler; };
static struct guest_seh_frame *g_target, *g_middle, *g_inner, *g_old_head;
static volatile DWORD g_order[3], g_flags[3], g_count, g_valid = 1, g_fallback = 0, g_result;
DWORD seh_saved_esp;
void *seh_resume_ip;

__attribute__((naked, noinline)) static void seh_resume_stub(void) {
    __asm__ __volatile__("movl _seh_saved_esp, %esp\n\tjmp *_seh_resume_ip");
}

static EXCEPTION_DISPOSITION NTAPI guest_seh_handler(PEXCEPTION_RECORD record, PVOID frame,
                                                       PCONTEXT context, PVOID dispatcher) {
    DWORD slot = g_count++;
    if (slot >= 2 || !record || !context || !dispatcher || record->ExceptionCode != 0x12345678u)
        g_valid = 0;
    if (slot < 3) {
        g_order[slot] = frame == g_inner ? 1u : frame == g_middle ? 2u : frame == g_target ? 3u : 0u;
        g_flags[slot] = record ? record->ExceptionFlags : 0;
    }
    return ExceptionContinueSearch;
}

static __attribute__((noinline)) int test_unwind(void) {
    struct guest_seh_frame target, middle, inner;
    EXCEPTION_RECORD record;
    memset(&record, 0, sizeof record);
    record.ExceptionCode = 0x12345678u;
    target.handler = guest_seh_handler; middle.handler = guest_seh_handler; inner.handler = guest_seh_handler;
    g_target = &target; g_middle = &middle; g_inner = &inner;
    __asm__ __volatile__("movl %%fs:0, %0" : "=r"(g_old_head));
    target.next = g_old_head; middle.next = &target; inner.next = &middle;
    __asm__ __volatile__("movl %0, %%fs:0" : : "r"(&inner) : "memory");
    __asm__ __volatile__("movl %%esp, %0" : "=m"(seh_saved_esp));
    seh_resume_ip = &&resumed;
    RtlUnwind(&target, (PVOID)(uintptr_t)seh_resume_stub, &record, (PVOID)(uintptr_t)0x87654321u);
    g_fallback = 1;
resumed:
    __asm__ __volatile__("movl %%eax, %0" : "=m"(g_result));
    {
        struct guest_seh_frame* head;
        __asm__ __volatile__("movl %%fs:0, %0" : "=r"(head));
        if (head != &target) g_valid = 0;
        __asm__ __volatile__("movl %0, %%fs:0" : : "r"(g_old_head) : "memory");
    }
    return g_valid && !g_fallback && g_count == 2 && g_order[0] == 1 && g_order[1] == 2 && g_order[2] == 0 &&
           g_flags[0] == EXCEPTION_UNWINDING && g_flags[1] == EXCEPTION_UNWINDING && g_result == 0x87654321u;
}

/* ---- RaiseException / RtlRaiseException / top-level filter ------------------------------------
 * Real Win32 dispositions: ExceptionContinueExecution = 0, ExceptionContinueSearch = 1. A handler
 * that recovers does so like MSVC's: RtlUnwind to a recovery IP, never returning to the dispatcher. */
DWORD seh_saved_ebp, seh_saved_ebx, seh_saved_esi, seh_saved_edi;
#define SEH_SAVE_ALL() __asm__ __volatile__("movl %%esp, _seh_saved_esp\n\tmovl %%ebp, _seh_saved_ebp\n\t" \
    "movl %%ebx, _seh_saved_ebx\n\tmovl %%esi, _seh_saved_esi\n\tmovl %%edi, _seh_saved_edi" ::: "memory")

__attribute__((naked, noinline)) static void seh_resume_all_stub(void) {
    __asm__ __volatile__("movl _seh_saved_esp, %esp\n\tmovl _seh_saved_ebp, %ebp\n\tmovl _seh_saved_ebx, %ebx\n\t"
                         "movl _seh_saved_esi, %esi\n\tmovl _seh_saved_edi, %edi\n\tjmp *_seh_resume_ip");
}
/* Tail-jumps to the imports so the stdcall result is whatever EAX the resumed CONTEXT holds. */
__asm__(".text\n\t.globl _raise_wrap\n_raise_wrap:\n\tjmp *__imp__RaiseException@16\n"
        ".globl _rtl_raise_wrap\n_rtl_raise_wrap:\n\tjmp *__imp__RtlRaiseException@4\n");
DWORD NTAPI raise_wrap(DWORD code, DWORD flags, DWORD count, const ULONG_PTR* args) __asm__("_raise_wrap");
DWORD NTAPI rtl_raise_wrap(PEXCEPTION_RECORD record) __asm__("_rtl_raise_wrap");

static volatile DWORD g_expect_code, g_expect_n, g_expect_info0, g_expect_info1, g_expect_eax, g_redirect;
static volatile DWORD g_search_calls, g_cont_calls, g_cont_valid = 1, g_raise_fallback;

static EXCEPTION_DISPOSITION NTAPI search_handler(PEXCEPTION_RECORD record, PVOID frame, PCONTEXT context, PVOID dispatcher) {
    (void)record; (void)frame; (void)context; (void)dispatcher;
    g_search_calls++;
    return ExceptionContinueSearch;
}

static EXCEPTION_DISPOSITION NTAPI continue_handler(PEXCEPTION_RECORD record, PVOID frame, PCONTEXT context, PVOID dispatcher) {
    (void)frame;
    g_cont_calls++;
    if (!record || !context || !dispatcher || record->ExceptionCode != g_expect_code || record->ExceptionFlags != 0 ||
        record->NumberParameters != g_expect_n || record->ExceptionInformation[0] != g_expect_info0 ||
        (g_expect_n > 1 && record->ExceptionInformation[1] != g_expect_info1) || !context->Eip || !context->Esp) {
        g_cont_valid = 0;
    } else {
        context->Eax = g_expect_eax;
        if (g_redirect) context->Eip = (DWORD)(uintptr_t)seh_resume_all_stub;
    }
    return ExceptionContinueExecution;
}

static __attribute__((noinline)) DWORD raise_redirected(const ULONG_PTR* args) {
    DWORD result;
    seh_resume_ip = &&landed;
    SEH_SAVE_ALL();
    raise_wrap(0xE0001234u, 0, 2, args);
    g_raise_fallback = 1;  /* the handler moved EIP, so execution must not come back here */
landed:
    __asm__ __volatile__("movl %%eax, %0" : "=m"(result));
    return result;
}

static __attribute__((noinline)) int test_raise_continue(DWORD* plain_out, DWORD* redirected_out, DWORD* rtl_out) {
    struct guest_seh_frame outer, inner, *head;
    ULONG_PTR args[2] = {0x1111u, 0x2222u};
    EXCEPTION_RECORD rec;
    __asm__ __volatile__("movl %%fs:0, %0" : "=r"(head));
    outer.next = head; outer.handler = continue_handler; inner.next = &outer; inner.handler = search_handler;
    __asm__ __volatile__("movl %0, %%fs:0" : : "r"(&inner) : "memory");
    g_expect_code = 0xE0001234u; g_expect_n = 2; g_expect_info0 = 0x1111u; g_expect_info1 = 0x2222u;
    g_expect_eax = 0xCAFE0001u; g_redirect = 0;
    *plain_out = raise_wrap(0xE0001234u, 0, 2, args);
    g_expect_eax = 0xCAFE0002u; g_redirect = 1;
    *redirected_out = raise_redirected(args);
    memset(&rec, 0, sizeof rec);
    rec.ExceptionCode = 0xE0005678u; rec.NumberParameters = 1; rec.ExceptionInformation[0] = 0x99u;
    g_expect_code = 0xE0005678u; g_expect_n = 1; g_expect_info0 = 0x99u; g_expect_eax = 0xCAFE0003u; g_redirect = 0;
    *rtl_out = rtl_raise_wrap(&rec);
    __asm__ __volatile__("movl %0, %%fs:0" : : "r"(head) : "memory");
    return *plain_out == 0xCAFE0001u && *redirected_out == 0xCAFE0002u && *rtl_out == 0xCAFE0003u &&
           g_search_calls == 3 && g_cont_calls == 3 && g_cont_valid && !g_raise_fallback;
}

#define THROW_ROUNDS 70u
static volatile DWORD g_catch_calls, g_catch_unwind, g_cleanup, g_inner_search, g_throw_bad, g_throw_fallback, g_rounds;

/* The MSVC __CxxFrameHandler shape: on the dispatch pass the catching frame unwinds to its recovery IP. */
static EXCEPTION_DISPOSITION NTAPI catch_handler(PEXCEPTION_RECORD record, PVOID frame, PCONTEXT context, PVOID dispatcher) {
    (void)context; (void)dispatcher;
    if (record->ExceptionFlags & EXCEPTION_UNWINDING) {
        g_catch_unwind++;  /* real x86 RtlUnwind never calls the catching frame's own handler */
        return ExceptionContinueSearch;
    }
    g_catch_calls++;
    if (record->ExceptionCode != 0xE06D7363u || !(record->ExceptionFlags & EXCEPTION_NONCONTINUABLE) ||
        record->NumberParameters != 3 || record->ExceptionInformation[0] != 0x19930520u) g_throw_bad = 1;
    RtlUnwind(frame, (PVOID)(uintptr_t)seh_resume_all_stub, record, (PVOID)(uintptr_t)0x5150u);
    g_throw_bad = 1;  /* RtlUnwind transferred control; returning here means it did not */
    return ExceptionContinueSearch;
}

static EXCEPTION_DISPOSITION NTAPI cleanup_handler(PEXCEPTION_RECORD record, PVOID frame, PCONTEXT context, PVOID dispatcher) {
    (void)frame; (void)context; (void)dispatcher;
    if (record->ExceptionFlags & EXCEPTION_UNWINDING) g_cleanup++; else g_inner_search++;
    return ExceptionContinueSearch;
}

static __attribute__((noinline)) DWORD throw_and_catch(const ULONG_PTR* args) {
    DWORD result;
    seh_resume_ip = &&caught;
    SEH_SAVE_ALL();
    raise_wrap(0xE06D7363u, EXCEPTION_NONCONTINUABLE, 3, args);
    g_throw_fallback = 1;
caught:
    __asm__ __volatile__("movl %%eax, %0" : "=m"(result));
    return result;
}

/* Many throw+unwind+catch rounds in one function: no stale dispatch state, depth or stack leak. */
static __attribute__((noinline)) int test_throw_catch(void) {
    struct guest_seh_frame outer, inner, *head;
    ULONG_PTR args[3] = {0x19930520u, 0x1000u, 0x2000u};
    int ok = 1;
    __asm__ __volatile__("movl %%fs:0, %0" : "=r"(head));
    outer.next = head; outer.handler = catch_handler; inner.next = &outer; inner.handler = cleanup_handler;
    for (DWORD round = 0; round < THROW_ROUNDS; ++round) {
        struct guest_seh_frame* now;
        __asm__ __volatile__("movl %0, %%fs:0" : : "r"(&inner) : "memory");
        DWORD result = throw_and_catch(args);
        __asm__ __volatile__("movl %%fs:0, %0" : "=r"(now));
        if (result != 0x5150u || now != &outer) ok = 0;
        g_rounds++;
    }
    __asm__ __volatile__("movl %0, %%fs:0" : : "r"(head) : "memory");
    return ok && !g_throw_bad && !g_throw_fallback && g_rounds == THROW_ROUNDS && g_catch_calls == THROW_ROUNDS &&
           g_catch_unwind == 0 && g_cleanup == THROW_ROUNDS && g_inner_search == THROW_ROUNDS;
}

/* Case A, the MSVC _global_unwind2 shape: the frame's own handler calls RtlUnwind(its frame, 0, ...),
 * which returns INTO the handler after unwinding only the frames before it, then jumps to the
 * __except recovery code. Repeated past the host call depth/dispatch limits to catch leaks. */
static volatile DWORD g_ga_dispatch, g_ga_inner_unwind, g_ga_inner_search, g_ga_inner_flags, g_ga_outer_unwind, g_ga_landed, g_ga_bad, g_ga_fallback;

static EXCEPTION_DISPOSITION NTAPI ga_probe_handler(PEXCEPTION_RECORD record, PVOID frame, PCONTEXT context, PVOID dispatcher) {
    (void)frame; (void)context; (void)dispatcher;
    if (record->ExceptionFlags & EXCEPTION_UNWINDING) { g_ga_inner_unwind++; g_ga_inner_flags = record->ExceptionFlags; }
    else g_ga_inner_search++;
    return ExceptionContinueSearch;
}

static EXCEPTION_DISPOSITION NTAPI ga_except_handler(PEXCEPTION_RECORD record, PVOID frame, PCONTEXT context, PVOID dispatcher) {
    struct guest_seh_frame* head;
    (void)context; (void)dispatcher;
    if (record->ExceptionFlags & EXCEPTION_UNWINDING) { g_ga_outer_unwind++; return ExceptionContinueSearch; }
    g_ga_dispatch++;
    RtlUnwind(frame, NULL, record, NULL);  /* target_ip == 0: returns here, in the handler */
    __asm__ __volatile__("movl %%fs:0, %0" : "=r"(head));
    if (head != frame || g_ga_inner_unwind != g_ga_dispatch || g_ga_outer_unwind != 0) g_ga_bad = 1;
    __asm__ __volatile__("movl %0, %%fs:0" : : "r"(((struct guest_seh_frame*)frame)->next) : "memory");
    seh_resume_all_stub();  /* jump from inside the handler to the __except recovery code */
    g_ga_bad = 1;
    return ExceptionContinueSearch;
}

static __attribute__((noinline)) void ga_round(void) {
    seh_resume_ip = &&recovered;
    SEH_SAVE_ALL();
    raise_wrap(0xE0000A00u, 0, 0, NULL);
    g_ga_fallback = 1;
recovered:
    g_ga_landed++;
}

static __attribute__((noinline)) int test_global_unwind(void) {
    struct guest_seh_frame outer, inner, *head, *now;
    int ok = 1;
    __asm__ __volatile__("movl %%fs:0, %0" : "=r"(head));
    outer.next = head; outer.handler = ga_except_handler; inner.next = &outer; inner.handler = ga_probe_handler;
    for (DWORD round = 0; round < THROW_ROUNDS; ++round) {
        __asm__ __volatile__("movl %0, %%fs:0" : : "r"(&inner) : "memory");
        ga_round();
        __asm__ __volatile__("movl %%fs:0, %0" : "=r"(now));
        if (now != head) ok = 0;
    }
    __asm__ __volatile__("movl %0, %%fs:0" : : "r"(head) : "memory");
    return ok && !g_ga_bad && !g_ga_fallback && g_ga_landed == THROW_ROUNDS && g_ga_dispatch == THROW_ROUNDS &&
           g_ga_inner_search == THROW_ROUNDS && g_ga_inner_unwind == THROW_ROUNDS && g_ga_outer_unwind == 0 &&
           g_ga_inner_flags == (EXCEPTION_UNWINDING);
}

/* Case B: a handler registers its own frames and unwinds to one of them locally. That resumes inside
 * the handler (the host dispatch frame stays live); the handler then continues the faulted code. */
static volatile DWORD g_lu_probe, g_lu_probe_flags, g_lu_target, g_lu_eax, g_lu_resumed, g_lu_bad, g_lu_fallback;

static EXCEPTION_DISPOSITION NTAPI lu_probe_handler(PEXCEPTION_RECORD record, PVOID frame, PCONTEXT context, PVOID dispatcher) {
    (void)frame; (void)context; (void)dispatcher;
    g_lu_probe++; g_lu_probe_flags = record->ExceptionFlags;
    return ExceptionContinueSearch;
}

static EXCEPTION_DISPOSITION NTAPI lu_target_handler(PEXCEPTION_RECORD record, PVOID frame, PCONTEXT context, PVOID dispatcher) {
    (void)record; (void)frame; (void)context; (void)dispatcher;
    g_lu_target++;
    return ExceptionContinueSearch;
}

static EXCEPTION_DISPOSITION NTAPI lu_handler(PEXCEPTION_RECORD record, PVOID frame, PCONTEXT context, PVOID dispatcher) {
    struct guest_seh_frame target, inner, *saved, *head;
    EXCEPTION_RECORD local;
    DWORD eax;
    (void)frame; (void)dispatcher;
    if (record->ExceptionFlags & EXCEPTION_UNWINDING) { g_lu_bad = 1; return ExceptionContinueSearch; }
    memset(&local, 0, sizeof local);
    local.ExceptionCode = 0xE0000B01u;
    __asm__ __volatile__("movl %%fs:0, %0" : "=r"(saved));
    target.next = saved; target.handler = lu_target_handler; inner.next = &target; inner.handler = lu_probe_handler;
    __asm__ __volatile__("movl %0, %%fs:0" : : "r"(&inner) : "memory");
    seh_resume_ip = &&local_resume;
    SEH_SAVE_ALL();
    RtlUnwind(&target, (PVOID)(uintptr_t)seh_resume_all_stub, &local, (PVOID)(uintptr_t)0x11223344u);
    g_lu_fallback = 1;
local_resume:
    __asm__ __volatile__("movl %%eax, %0" : "=m"(eax));
    g_lu_eax = eax;
    __asm__ __volatile__("movl %%fs:0, %0" : "=r"(head));
    if (head != &target) g_lu_bad = 1;
    __asm__ __volatile__("movl %0, %%fs:0" : : "r"(saved) : "memory");
    g_lu_resumed++;
    context->Eax = 0xCAFE000Bu;
    return ExceptionContinueExecution;
}

static __attribute__((noinline)) int test_local_unwind(DWORD* result_out) {
    struct guest_seh_frame frame, *head, *now;
    __asm__ __volatile__("movl %%fs:0, %0" : "=r"(head));
    frame.next = head; frame.handler = lu_handler;
    __asm__ __volatile__("movl %0, %%fs:0" : : "r"(&frame) : "memory");
    *result_out = raise_wrap(0xE0000B00u, 0, 0, NULL);
    __asm__ __volatile__("movl %%fs:0, %0" : "=r"(now));
    __asm__ __volatile__("movl %0, %%fs:0" : : "r"(head) : "memory");
    return now == &frame && !g_lu_bad && !g_lu_fallback && g_lu_resumed == 1 && g_lu_probe == 1 && g_lu_target == 0 &&
           g_lu_probe_flags == EXCEPTION_UNWINDING && g_lu_eax == 0x11223344u && *result_out == 0xCAFE000Bu;
}

static volatile DWORD g_filter_calls, g_filter_verdict, g_filter_expect, g_filter_valid = 1;
static LONG WINAPI top_filter(PEXCEPTION_POINTERS info) {
    g_filter_calls++;
    if (!info || !info->ExceptionRecord || !info->ContextRecord || info->ExceptionRecord->ExceptionCode != g_filter_expect) g_filter_valid = 0;
    else info->ContextRecord->Eax = 0xBEEF0001u;
    return (LONG)g_filter_verdict;
}

static __attribute__((noinline)) int test_filters(LONG* continue_out, LONG* execute_out, DWORD* resumed_out) {
    EXCEPTION_RECORD rec; CONTEXT ctx; EXCEPTION_POINTERS ptrs; struct guest_seh_frame* head;
    LPTOP_LEVEL_EXCEPTION_FILTER first = SetUnhandledExceptionFilter(top_filter);
    LPTOP_LEVEL_EXCEPTION_FILTER second = SetUnhandledExceptionFilter(top_filter);
    memset(&rec, 0, sizeof rec); memset(&ctx, 0, sizeof ctx);
    rec.ExceptionCode = 0xE0004321u; ptrs.ExceptionRecord = &rec; ptrs.ContextRecord = &ctx;
    g_filter_expect = 0xE0004321u;
    g_filter_verdict = (DWORD)EXCEPTION_CONTINUE_EXECUTION; *continue_out = UnhandledExceptionFilter(&ptrs);
    g_filter_verdict = (DWORD)EXCEPTION_EXECUTE_HANDLER; *execute_out = UnhandledExceptionFilter(&ptrs);
    /* No FS:[0] handler: RaiseException falls to the filter, which continues with a modified CONTEXT. */
    __asm__ __volatile__("movl %%fs:0, %0" : "=r"(head));
    __asm__ __volatile__("movl $-1, %%fs:0" ::: "memory");
    g_filter_expect = 0xE0000042u; g_filter_verdict = (DWORD)EXCEPTION_CONTINUE_EXECUTION;
    *resumed_out = raise_wrap(0xE0000042u, 0, 0, NULL);
    __asm__ __volatile__("movl %0, %%fs:0" : : "r"(head) : "memory");
    SetUnhandledExceptionFilter(first);
    return second == top_filter && *continue_out == EXCEPTION_CONTINUE_EXECUTION && *execute_out == EXCEPTION_EXECUTE_HANDLER &&
           *resumed_out == 0xBEEF0001u && g_filter_calls == 3 && g_filter_valid;
}

static DWORD WINAPI exit_after_free_thread(LPVOID module) {
    FreeLibraryAndExitThread((HMODULE)module, 0x7654u);
    return 0;
}

static int test_kernel32(void) {
    int ok = 1;
    HANDLE stdout_handle = GetStdHandle(STD_OUTPUT_HANDLE);
    OSVERSIONINFOW version = {0}; version.dwOSVersionInfoSize = sizeof(version);
    ok &= GetVersionExW(&version) && version.dwMajorVersion == 10 && version.dwBuildNumber == 19045;
    HMODULE module = NULL;
    ok &= GetModuleHandleExA(0, "kernel32.dll", &module) && module != NULL;
    ok &= DisableThreadLibraryCalls(GetModuleHandleW(NULL)) != 0;
    HANDLE exit_thread = CreateThread(NULL, 0, exit_after_free_thread, GetModuleHandleW(NULL), 0, NULL);
    ok &= exit_thread != NULL;
    if (exit_thread) {
        DWORD exit_code = 0;
        ok &= WaitForSingleObject(exit_thread, 5000) == WAIT_OBJECT_0;
        ok &= GetExitCodeThread(exit_thread, &exit_code) != 0 && exit_code == 0x7654u;
        CloseHandle(exit_thread);
    }
    MEMORYSTATUSEX memory = {0}; memory.dwLength = sizeof(memory);
    SetLastError(0); ok &= !GlobalMemoryStatusEx(&memory) && GetLastError() == ERROR_CALL_NOT_IMPLEMENTED;
    ok &= SetStdHandle(STD_OUTPUT_HANDLE, (HANDLE)(uintptr_t)0x1234u) != 0;
    ok &= GetStdHandle(STD_OUTPUT_HANDLE) == (HANDLE)(uintptr_t)0x1234u;
    ok &= SetStdHandle(STD_OUTPUT_HANDLE, stdout_handle) != 0;
    ok &= GetStdHandle(STD_OUTPUT_HANDLE) == stdout_handle;
    SetLastError(0); ok &= GetConsoleCP() == 0 && GetLastError() == ERROR_INVALID_HANDLE;
    SetLastError(0); ok &= GetConsoleOutputCP() == 0 && GetLastError() == ERROR_INVALID_HANDLE;
    DWORD mode = 0;
    SetLastError(0); ok &= !GetConsoleMode(stdout_handle, &mode) && GetLastError() == ERROR_INVALID_HANDLE;
    SetLastError(0); ok &= !SetConsoleMode(stdout_handle, 7) && GetLastError() == ERROR_INVALID_HANDLE;
    SetLastError(0); ok &= GetUserDefaultLCID() == 0 && GetLastError() == ERROR_CALL_NOT_IMPLEMENTED;
    SetLastError(0); ok &= GetSystemDefaultLCID() == 0 && GetLastError() == ERROR_CALL_NOT_IMPLEMENTED;
    SetLastError(0); ok &= GetThreadLocale() == 0 && GetLastError() == ERROR_CALL_NOT_IMPLEMENTED;
    HANDLE wide = CreateEventW(NULL, TRUE, FALSE, L"seh-wide-event");
    HANDLE wide_open = OpenEventW(EVENT_ALL_ACCESS, FALSE, L"seh-wide-event");
    HANDLE other = CreateEventA(NULL, TRUE, FALSE, "seh-other-event");
    HANDLE events[2] = {wide, other};
    ok &= wide != NULL && wide_open != NULL && other != NULL;
    ok &= WaitForMultipleObjects(2, events, FALSE, 0) == WAIT_TIMEOUT;
    ok &= SetEvent(wide) != 0 && WaitForMultipleObjects(2, events, FALSE, 0) == WAIT_OBJECT_0;
    ok &= WaitForMultipleObjects(2, events, TRUE, 0) == WAIT_TIMEOUT;
    ok &= SetEvent(other) != 0 && WaitForMultipleObjects(2, events, TRUE, 0) == WAIT_OBJECT_0;
    ok &= ResetEvent(wide) != 0 && ResetEvent(other) != 0;
    CloseHandle(wide_open); CloseHandle(wide); CloseHandle(other);
    return ok;
}

#ifdef X86_DEBUGBREAK_FIXTURE
int main(void) { DebugBreak(); return 42; }
#elif defined(X86_UNHANDLED_FIXTURE)
/* No handler and a filter answering EXCEPTION_EXECUTE_HANDLER: the run must fail naming the exception. */
int main(void) {
    SetUnhandledExceptionFilter(top_filter);
    g_filter_expect = 0xE0000042u; g_filter_verdict = (DWORD)EXCEPTION_EXECUTE_HANDLER;
    __asm__ __volatile__("movl $-1, %%fs:0" ::: "memory");
    raise_wrap(0xE0000042u, 0, 0, NULL);
    return 42;
}
#else
int main(void) {
    int api_ok = test_kernel32();
    int ok = test_unwind() && api_ok;
    DWORD plain = 0, redirected = 0, rtl = 0, resumed = 0; LONG filter_continue = 0, filter_execute = 0;
    int raise_ok = test_raise_continue(&plain, &redirected, &rtl);
    int throw_ok = test_throw_catch();
    int filter_ok = test_filters(&filter_continue, &filter_execute, &resumed);
    printf("seh-raise: continue=%08lx redirect=%08lx rtl=%08lx search=%lu catch=%lu cleanup=%lu rounds=%lu filter=%08lx/%08lx unhandled=%08lx fallback=%lu\n",
           (unsigned long)plain, (unsigned long)redirected, (unsigned long)rtl, (unsigned long)g_search_calls,
           (unsigned long)g_catch_calls, (unsigned long)g_cleanup, (unsigned long)g_rounds,
           (unsigned long)filter_continue, (unsigned long)filter_execute, (unsigned long)resumed,
           (unsigned long)(g_raise_fallback + g_throw_fallback));
    DWORD local_result = 0;
    int global_ok = test_global_unwind();
    int local_ok = test_local_unwind(&local_result);
    printf("seh-unwind: global=%lu/%lu/%lu outer=%lu local=%08lx probe=%lu target=%lu eax=%08lx\n",
           (unsigned long)g_ga_landed, (unsigned long)g_ga_inner_unwind, (unsigned long)g_ga_dispatch, (unsigned long)g_ga_outer_unwind,
           (unsigned long)local_result, (unsigned long)g_lu_probe, (unsigned long)g_lu_target, (unsigned long)g_lu_eax);
    ok = ok && raise_ok && throw_ok && filter_ok && global_ok && local_ok;
    printf("seh: handlers=%lu order=%lu,%lu flags=%lu,%lu transfer=%08lx fallback=%lu api=%lu\n",
           (unsigned long)g_count, (unsigned long)g_order[0], (unsigned long)g_order[1],
           (unsigned long)g_flags[0], (unsigned long)g_flags[1],
           (unsigned long)g_result, (unsigned long)g_fallback, (unsigned long)api_ok);
    return ok ? 42 : 43;
}
#endif
