/* SPDX-License-Identifier: GPL-3.0-or-later
 * Freestanding i686 (PE32) fixture: MSVC-style SEH unwinds (a handler that calls RtlUnwind to its own
 * registration frame, as the CRT's __except_handler3 and __global_unwind2 do) under one situation per MODE.
 * guarded() registers an FS:[0] frame, runs a body and reports whether the handler's unwind recovered it. */
typedef unsigned int u32;
#define WINAPI __attribute__((stdcall))
#define IMP __declspec(dllimport)
IMP void* WINAPI GetStdHandle(u32);
IMP int WINAPI WriteFile(void*, const void*, u32, u32*, void*);
IMP void WINAPI ExitProcess(u32);
IMP void WINAPI RaiseException(u32, u32, u32, const u32*);
IMP void WINAPI RtlUnwind(void*, void*, void*, u32);
IMP int WINAPI InitOnceExecuteOnce(void*, int (WINAPI*)(void*, void*, void**), void*, void**);

/* 1 handler unwinds to its frame; 2 inner frame unwound on the way (UNWINDING call); 3 a handler raises
 * again and the outer frame's handler unwinds past both dispatches; 4 a frame registered inside a handler
 * unwinds locally; 5 an exception inside a host callback unwound by a frame outside it (must be refused). */
#ifndef MODE
#define MODE 1
#endif
u32 g_frame;  /* read by guarded_recover below */
static u32 g_hits, g_unwinding, g_inner_ran, g_after_inner, g_local;

static void out(const char* s) { u32 n = 0, l = 0; while (s[l]) ++l; WriteFile(GetStdHandle((u32)-11), s, l, &n, 0); }
static void num(u32 v) { char b[11]; int i = 10; b[i] = 0; do { b[--i] = (char)('0' + v % 10); v /= 10; } while (v); out(b + i); }

extern int __attribute__((cdecl)) guarded(void (*)(void), void*);
extern void guarded_recover(void);
/* guarded(body, handler): push an FS:[0] record {prev, handler}, call body, pop it. Returns 0 when body
 * returned and 1 when RtlUnwind resumed guarded_recover, which rebuilds ESP/EBP from g_frame the way a
 * __except block does from its frame. */
__asm__(
    ".text\n.globl _guarded\n_guarded:\n"
    "  push %ebp\n  mov %esp,%ebp\n  push %ebx\n  push %esi\n  push %edi\n"
    "  push 12(%ebp)\n  push %fs:0\n  mov %esp,%fs:0\n"
    "  call *8(%ebp)\n"
    "  pop %fs:0\n  add $4,%esp\n  xor %eax,%eax\n  jmp 1f\n"
    ".globl _guarded_recover\n_guarded_recover:\n"
    "  mov _g_frame,%esp\n  lea 20(%esp),%ebp\n  pop %fs:0\n  add $4,%esp\n  mov $1,%eax\n"
    "1:\n  pop %edi\n  pop %esi\n  pop %ebx\n  pop %ebp\n  ret\n");

static __attribute__((noinline)) void raise_code(u32 code) { RaiseException(code, 0, 0, 0); }
static void body_raise_a(void) { raise_code(0xE0000001u); g_after_inner = 1; }
static void body_raise_b(void) { raise_code(0xE0000002u); }

static int __attribute__((cdecl)) h_unwind(u32* rec, void* frame, void* ctx, void* disp) {
    (void)ctx; (void)disp;
    if (rec[1] & 6) return 1;  /* unwinding pass: nothing to clean up */
    ++g_hits; g_frame = (u32)frame;
    RtlUnwind(frame, (void*)guarded_recover, rec, 0);
    return 1;
}
/* An inner frame that declines, noting when it is called for its own unwind. */
static int __attribute__((cdecl)) h_decline(u32* rec, void* frame, void* ctx, void* disp) {
    (void)frame; (void)ctx; (void)disp;
    if (rec[1] & 6) ++g_unwinding; else g_inner_ran = 1;
    return 1;
}
/* Exception A raises B from inside its handler; B is left to the frames outside. */
static int __attribute__((cdecl)) h_reraise(u32* rec, void* frame, void* ctx, void* disp) {
    (void)frame; (void)ctx; (void)disp;
    if (rec[1] & 6) { ++g_unwinding; return 1; }
    if (rec[0] == 0xE0000001u) raise_code(0xE0000002u);
    return 1;
}
/* Runs on the dispatch's stack: registers its own frame, which B's handler unwinds to, then continues A. */
static int __attribute__((cdecl)) h_local(u32* rec, void* frame, void* ctx, void* disp) {
    (void)frame; (void)ctx; (void)disp;
    if (rec[1] & 6) return 1;
    g_local = guarded(body_raise_b, (void*)h_unwind) == 1;
    return 0;  /* ExceptionContinueExecution: A resumes after its RaiseException */
}
static int WINAPI once_raise(void* once, void* param, void** ctx) { (void)once; (void)param; (void)ctx; raise_code(0xE0000001u); return 1; }
static void body_callback(void) { static u32 once; InitOnceExecuteOnce(&once, once_raise, 0, 0); g_after_inner = 1; }
static void body_nested_inner(void) { g_after_inner = guarded(body_raise_a, (void*)h_reraise); }
static void body_inner_decline(void) { guarded(body_raise_a, (void*)h_decline); g_after_inner = 1; }
void __attribute__((stdcall)) fixture_start(void) {
    u32 r = 0;
    if (MODE == 1) r = (u32)guarded(body_raise_a, (void*)h_unwind);
    if (MODE == 2) r = (u32)guarded(body_inner_decline, (void*)h_unwind);
    if (MODE == 3) r = (u32)guarded(body_nested_inner, (void*)h_unwind);
    if (MODE == 4) { r = (u32)guarded(body_raise_a, (void*)h_local); r = r == 0 && g_local; }
    if (MODE == 5) r = (u32)guarded(body_callback, (void*)h_unwind);
    out("seh-unwind: mode="); num(MODE); out(" recovered="); num(r); out(" hits="); num(g_hits);
    out(" inner_ran="); num(g_inner_ran); out(" unwinding="); num(g_unwinding); out(" after="); num(g_after_inner);
    out(" local="); num(g_local); out("\n");
    ExitProcess(42);
}
