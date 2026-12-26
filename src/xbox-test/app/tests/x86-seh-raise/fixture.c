/* SPDX-License-Identifier: GPL-3.0-or-later
 * Freestanding i686 (PE32) fixture: RaiseException(0x406D1388, ...) (the 4-parameter
 * thread-naming exception) under one dispatch situation per MODE. Success prints the
 * observed record and exits 42; an unhandled raise must never reach "after". */
typedef unsigned int u32;
#define WINAPI __attribute__((stdcall))
#define IMP __declspec(dllimport)
IMP void* WINAPI GetStdHandle(u32);
IMP int WINAPI WriteFile(void*, const void*, u32, u32*, void*);
IMP void WINAPI ExitProcess(u32);
IMP void WINAPI RaiseException(u32, u32, u32, const u32*);
IMP void* WINAPI SetUnhandledExceptionFilter(long (WINAPI*)(void*));

/* 1 handler continues; 2 handler searches, filter continues; 3 filter continues, empty chain;
 * 4 handler continues with ESP just above the committed stack limit; 5 nothing installed;
 * 6 filter answers EXECUTE_HANDLER; 7 handler and filter both search. */
#ifndef MODE
#define MODE 1
#endif
struct frame { struct frame* next; void* handler; };
static u32 g_hits, g_code, g_flags, g_count, g_p0, g_near;

static void out(const char* s) { u32 n = 0, l = 0; while (s[l]) ++l; WriteFile(GetStdHandle((u32)-11), s, l, &n, 0); }
static void hex(u32 v) { char b[9]; for (int i = 0; i != 8; ++i) b[i] = "0123456789ABCDEF"[(v >> (28 - 4 * i)) & 15]; b[8] = 0; out(b); }
static void note(u32* rec) { ++g_hits; g_code = rec[0]; g_flags = rec[1]; g_count = rec[4]; g_p0 = rec[5]; }
static int __attribute__((cdecl)) h_continue(u32* rec, void* f, void* c, void* d) { (void)f; (void)c; (void)d; note(rec); return 0; }
static int __attribute__((cdecl)) h_search(u32* rec, void* f, void* c, void* d) { (void)f; (void)c; (void)d; note(rec); return 1; }
static long WINAPI filter_continue(void* p) { u32* rec = *(u32**)p; note(rec); return -1; }
static long WINAPI filter_execute(void* p) { u32* rec = *(u32**)p; note(rec); return 1; }
static long WINAPI filter_search(void* p) { u32* rec = *(u32**)p; note(rec); return 0; }

static __attribute__((noinline)) void raise_it(void) {
    static const u32 info[4] = {0x1000, 0, (u32)-1, 0};
    RaiseException(0x406D1388u, 0, 4, info);
}
/* Walk down until ESP is within 1800 bytes of the committed limit (TEB StackLimit), after the
 * stack has already grown once, then raise there: the dispatch area below ESP is not committed yet. */
static __attribute__((noinline)) void descend(u32 depth) {
    volatile char pad[96]; u32 esp, limit;
    pad[0] = (char)depth;
    __asm__ __volatile__("movl %%esp, %0\n\tmovl %%fs:8, %1" : "=r"(esp), "=r"(limit));
    if (depth >= 64 && (esp - limit < 1800 || depth > 4000)) { g_near = esp - limit < 1800; raise_it(); return; }
    descend(depth + 1);
    pad[1] = pad[0];
}

void __attribute__((stdcall)) fixture_start(void) {
    struct frame fr; struct frame* head;
    __asm__ __volatile__("movl %%fs:0, %0" : "=r"(head));
    fr.next = head; fr.handler = 0;
    if (MODE == 1 || MODE == 4) fr.handler = (void*)h_continue;
    if (MODE == 2 || MODE == 7) fr.handler = (void*)h_search;
    if (fr.handler) __asm__ __volatile__("movl %0, %%fs:0" : : "r"(&fr) : "memory");
    if (MODE == 2 || MODE == 3) SetUnhandledExceptionFilter(filter_continue);
    if (MODE == 6) SetUnhandledExceptionFilter(filter_execute);
    if (MODE == 7) SetUnhandledExceptionFilter(filter_search);
    if (MODE == 4) descend(0); else raise_it();
    out("seh-raise: code="); hex(g_code); out(" flags="); hex(g_flags); out(" count="); hex(g_count);
    out(" p0="); hex(g_p0); out(" hits="); hex(g_hits); out(MODE == 4 ? (g_near ? " near=1\n" : " near=0\n") : "\n");
    ExitProcess(42);
}
