/* SPDX-License-Identifier: GPL-3.0-or-later */
/* x86 stage 3 fixture: PEB.Ldr and per-thread TEB32 from the guest's side.
 * A freestanding i686 PE32 exe that walks PEB.Ldr's three module lists the way
 * games and protectors do (fs:[0x30] -> PEB+0x0C), through preloaded DLLs
 * (dll-a -> dll-b, dll-self), a run-time LoadLibrary/FreeLibrary, a refcounted
 * second LoadLibrary and an OS-served module (kernel32), and checks per-thread
 * TEB32 fields (fs:[0x18] self pointer, fs:[0x30] PEB, fs:[0xE10] TLS slots)
 * from a worker thread. Exit 42 on success; a failing check returns
 * 0x40000000 | line << 16 | id, so the driver can name the first failure. */
typedef unsigned int u32;
typedef unsigned short u16;
typedef unsigned char u8;

u32 __stdcall LoadLibraryA(const char *name);
u32 __stdcall FreeLibrary(u32 module);
u32 __stdcall GetModuleHandleA(const char *name);
u32 __stdcall GetProcAddress(u32 module, const char *name);
u32 __stdcall TlsAlloc(void);
u32 __stdcall TlsSetValue(u32 index, u32 value);
u32 __stdcall TlsGetValue(u32 index);
u32 __stdcall CreateThread(void *attr, u32 stack, u32 start, void *param, u32 flags, u32 *id);
u32 __stdcall WaitForSingleObject(u32 handle, u32 ms);
u32 __stdcall GetExitCodeThread(u32 handle, u32 *code);
/* dll-a.dll -> dll-b.dll and dll-self.dll, bound by the loader at start */
u32 __stdcall dll_a_sum(u32 n);
u32 __stdcall self_seen(void);

static u32 first_failed_id = 0, first_failed_line = 0;
static void record_check(u32 id, u32 line, u32 cond) {
#ifdef X86_LDR_FORCE_FAILURE_ID
    if (id == X86_LDR_FORCE_FAILURE_ID) cond = 0;
#endif
    if (!cond && !first_failed_id) { first_failed_id = id; first_failed_line = line; }
}
#define ok(cond) record_check(__COUNTER__ + 1u, __LINE__, (cond))

static u32 fs_dword(u32 off) {
    u32 value;
    __asm__ volatile("movl %%fs:(%1), %0" : "=r"(value) : "r"(off));
    return value;
}
static u32 rd32(u32 a) { return *(u32 *)a; }
static u32 rd16(u32 a) { return *(u16 *)a; }

#define MAX_NODES 16
/* LDR_DATA_TABLE_ENTRY32 field offsets (see host/x86/x86_ldr.h). */
enum { E_BASE = 0x18, E_ENTRY = 0x1C, E_SIZE = 0x20, E_FULL = 0x24, E_NAME = 0x2C, E_FLAGS = 0x34, E_LOADCOUNT = 0x38 };

/* Walks one circular list from `head` forward and back; stores the entry
 * addresses (node - link_offset) in `out`. Returns the node count, or 0xFFFF
 * when the ring is broken: a Flink/Blink pair that disagrees, or a ring that
 * does not close within MAX_NODES. */
static u32 walk(u32 head, u32 link_offset, u32 *out) {
    u32 n = 0, prev = head, node = rd32(head);
    while (node != head) {
        if (n == MAX_NODES || rd32(node + 4) != prev) return 0xFFFF;
        out[n++] = node - link_offset;
        prev = node; node = rd32(node);
    }
    if (rd32(head + 4) != prev) return 0xFFFF;  /* Blink of the head is the last node */
    return n;
}
static u32 lower(u32 c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }
/* BaseDllName == the ASCII string `want`, case-insensitively. */
static u32 name_is(u32 entry, const char *want) {
    u32 len = rd16(entry + E_NAME), buffer = rd32(entry + E_NAME + 4), i = 0;
    for (; want[i]; ++i)
        if (i * 2 >= len || lower(rd16(buffer + i * 2)) != lower((u8)want[i])) return 0;
    return len == i * 2 && rd16(buffer + len) == 0;
}
static u32 index_of_base(const u32 *list, u32 n, u32 base) {
    for (u32 i = 0; i < n; ++i) if (rd32(list[i] + E_BASE) == base) return i;
    return 0xFFFF;
}
static u32 index_of_name(const u32 *list, u32 n, const char *name) {
    for (u32 i = 0; i < n; ++i) if (name_is(list[i], name)) return i;
    return 0xFFFF;
}
/* All three lists, loaded into the arrays. memory order must equal load order. */
static u32 load_lists(u32 ldr, u32 *load, u32 *memo, u32 *init, u32 *n_init) {
    u32 n_load = walk(ldr + 0x0C, 0x00, load), n_memo = walk(ldr + 0x14, 0x08, memo);
    *n_init = walk(ldr + 0x1C, 0x10, init);
    if (n_load == 0xFFFF || n_memo != n_load || *n_init == 0xFFFF) return 0xFFFF;
    for (u32 i = 0; i < n_load; ++i) if (load[i] != memo[i]) return 0xFFFF;
    return n_load;
}

static u32 g_main_teb, g_peb, g_ldr, g_tls_index;
static u32 g_worker_ok;

/* The worker's TEB32 is its own: self pointer, PEB and Ldr shared, TLS slots private. */
static u32 __stdcall worker(void *param) {
    (void)param;
    u32 teb = fs_dword(0x18);
    u32 good = teb != 0 && teb != g_main_teb && rd32(teb + 0x18) == teb;  /* fs:[0x18] points at itself */
    good = good && fs_dword(0x30) == g_peb && rd32(teb + 0x30) == g_peb;
    good = good && rd32(g_peb + 0x0C) == g_ldr;
    good = good && TlsGetValue(g_tls_index) == 0;               /* main's TlsSetValue is not visible here */
    good = good && fs_dword(0xE10 + 4 * g_tls_index) == 0;
    TlsSetValue(g_tls_index, 0x2222);
    good = good && TlsGetValue(g_tls_index) == 0x2222 && fs_dword(0xE10 + 4 * g_tls_index) == 0x2222;
    good = good && fs_dword(0x24) != 0;                         /* the worker has its own thread id */
    g_worker_ok = good;
    return 7;
}

int fixture_main(void) {
    /* TEB32 / PEB32 of the main thread. */
    g_main_teb = fs_dword(0x18);
    g_peb = fs_dword(0x30);
    ok(g_main_teb != 0 && rd32(g_main_teb + 0x18) == g_main_teb);
    ok(g_peb != 0 && rd32(g_main_teb + 0x30) == g_peb);
    g_ldr = rd32(g_peb + 0x0C);
    ok(g_ldr != 0 && rd32(g_ldr) == 0x30 && (rd32(g_ldr + 4) & 0xFF) == 1);  /* PEB_LDR_DATA.Length, Initialized */

    /* Preloaded modules: exe first, importer before its imports in load order,
     * dependencies before importers in initialization order. */
    u32 load[MAX_NODES], memo[MAX_NODES], init[MAX_NODES], n_init;
    u32 n = load_lists(g_ldr, load, memo, init, &n_init);
    ok(n == 6);                                            /* exe, ntdll, kernel32, dll-a, dll-b, dll-self */
    ok(n_init == 5);                                       /* the exe is not initialized by the loader */
    ok(name_is(load[1], "ntdll.dll") && name_is(load[2], "kernel32.dll"));  /* preseeded before any DLL maps */
    ok(rd32(load[0] + E_BASE) == rd32(g_peb + 0x08));      /* PEB.ImageBaseAddress */
    ok(name_is(load[0], "fixture-ldr.exe"));
    u32 a = index_of_name(load, n, "dll-a.dll"), b = index_of_name(load, n, "dll-b.dll"), s = index_of_name(load, n, "dll-self.dll");
    ok(a != 0xFFFF && b != 0xFFFF && s != 0xFFFF && a > 2 && b > 2 && s > 2);
    ok(a < b);                                             /* dll-a is mapped first and pulls dll-b in */
    ok(index_of_base(init, n_init, rd32(load[0] + E_BASE)) == 0xFFFF);
    u32 ia = index_of_name(init, n_init, "dll-a.dll"), ib = index_of_name(init, n_init, "dll-b.dll");
    ok(ia != 0xFFFF && ib != 0xFFFF && ib < ia);          /* dll-b's DllMain runs before dll-a's */
    ok(GetModuleHandleA("dll-a.dll") == rd32(load[a] + E_BASE));
    ok(GetModuleHandleA("dll-b.dll") == rd32(load[b] + E_BASE));
    ok(dll_a_sum(2) != 0);                                 /* the DLLs the lists name are the live, bound ones */
    /* The entry's image size is the PE's SizeOfImage; its EntryPoint is nonzero for a DLL with DllMain. */
    u32 base_a = rd32(load[a] + E_BASE), nt_a = base_a + rd32(base_a + 0x3C);
    ok(rd32(load[a] + E_SIZE) == rd32(nt_a + 0x50));
    ok(rd32(load[a] + E_ENTRY) == base_a + rd32(nt_a + 0x28));
    ok((rd32(load[a] + E_FLAGS) & 0x80000) != 0 && (rd32(load[a] + E_FLAGS) & 0x4) != 0);  /* IMAGE_DLL, attach called */
    ok(rd16(load[a] + E_FULL) >= rd16(load[a] + E_NAME) && rd32(load[a] + E_FULL + 4) != 0);
    ok(self_seen() == 1);                                  /* the preloaded DllMain found itself in the list */

    /* Runtime LoadLibrary: listed before DllMain, last in load and init order, refcounted. */
    u32 h = LoadLibraryA("dll-self2.dll");
    ok(h != 0);
    n = load_lists(g_ldr, load, memo, init, &n_init);
    ok(n == 7 && n_init == 6);
    ok(index_of_base(load, n, h) == 6 && index_of_base(init, n_init, h) == 5);
    ok(name_is(load[6], "dll-self2.dll") && rd16(load[6] + E_LOADCOUNT) == 1);
    ok((rd32(load[6] + E_FLAGS) & 0x80000) != 0);
    u32 seen2 = GetProcAddress(h, "self_seen");
    ok(seen2 != 0 && ((u32(__stdcall *)(void))seen2)() == 1);  /* DllMain found itself during LoadLibrary */
    ok(LoadLibraryA("dll-self2.dll") == h);
    n = load_lists(g_ldr, load, memo, init, &n_init);
    ok(n == 7 && rd16(load[6] + E_LOADCOUNT) == 2);        /* LoadCount follows the reference count */
    u32 entry_before = load[6];
    ok(FreeLibrary(h) && FreeLibrary(h));
    n = load_lists(g_ldr, load, memo, init, &n_init);
    ok(n == 6 && n_init == 5 && index_of_base(load, n, h) == 0xFFFF && index_of_base(init, n_init, h) == 0xFFFF);
    ok(index_of_name(load, n, "dll-self2.dll") == 0xFFFF);
    /* A second load/free cycle reuses the freed slot: no growth, no stale links. */
    h = LoadLibraryA("dll-self2.dll");
    n = load_lists(g_ldr, load, memo, init, &n_init);
    ok(h != 0 && n == 7 && load[6] == entry_before);
    ok(FreeLibrary(h));
    n = load_lists(g_ldr, load, memo, init, &n_init);
    ok(n == 6);

    /* OS-served modules are listed from the start: ntdll then kernel32, right after the exe. */
    u32 k32 = GetModuleHandleA("kernel32.dll");
    ok(k32 != 0);
    n = load_lists(g_ldr, load, memo, init, &n_init);
    ok(n == 6 && n_init == 5);
    ok(index_of_name(load, n, "kernel32.dll") == 2 && rd32(load[2] + E_BASE) == k32);
    ok(index_of_name(load, n, "ntdll.dll") == 1 && GetModuleHandleA("ntdll.dll") == rd32(load[1] + E_BASE));
    ok(index_of_name(init, n_init, "kernel32.dll") == 1);  /* initialized before the guest DLLs */
    ok(index_of_name(load, n, "dll-a.dll") != 0xFFFF);     /* and the guest DLLs are still listed */

    /* Per-thread TEB32 and TLS slots. */
    g_tls_index = TlsAlloc();
    ok(g_tls_index != 0xFFFFFFFFu && g_tls_index < 64);
    ok(TlsSetValue(g_tls_index, 0x1111) && fs_dword(0xE10 + 4 * g_tls_index) == 0x1111);
    u32 tid = 0, code = 0;
    u32 thread = CreateThread(0, 0, (u32)worker, 0, 0, &tid);
    ok(thread != 0 && tid != 0);
    ok(WaitForSingleObject(thread, 0xFFFFFFFFu) == 0);
    ok(GetExitCodeThread(thread, &code) && code == 7);
    ok(g_worker_ok == 1);
    ok(fs_dword(0x18) == g_main_teb && TlsGetValue(g_tls_index) == 0x1111);  /* the worker's TlsSetValue did not leak back */

    if (first_failed_id) return (int)(0x40000000u | (first_failed_line << 16) | first_failed_id);
    return 42;
}
