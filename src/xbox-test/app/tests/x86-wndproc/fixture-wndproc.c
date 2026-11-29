// SPDX-License-Identifier: GPL-3.0-or-later
// x86 stage 4 fixture: user32 window creation and the guest WndProc callback path,
// from a 32-bit program. It registers a window class, creates windows, and receives
// WM_NCCREATE/WM_CREATE (with a CREATESTRUCT) inside CreateWindowExW, custom WM_USER
// messages through SendMessageW and PostMessageW/GetMessageW/DispatchMessageW, a
// DefWindowProcW round trip, a SetWindowLong/CallWindowProc subclass chain, both creation
// vetoes and WM_DESTROY/WM_NCDESTROY from DestroyWindow. Every LRESULT is checked exactly.
// A deliberately ABI-breaking WndProc proves EBX/ESI/EDI/EBP and ESP survive the
// guest -> host -> guest -> host return. A failing check exits 0x40000000 | line << 16 | id.
#include <windows.h>

typedef unsigned int u32;
static u32 first_failed_id, first_failed_line;
static void record_check(u32 id, u32 line, u32 cond) {
#ifdef X86_WNDPROC_FORCE_FAILURE_ID
    if (id == X86_WNDPROC_FORCE_FAILURE_ID) cond = 0;
#endif
    if (!cond && !first_failed_id) { first_failed_id = id; first_failed_line = line; }
}
#define ok(cond) record_check(__COUNTER__ + 1u, __LINE__, (cond))

#define WM_SUM (WM_USER + 1)        /* wp * 3 + lp + 7 */
#define WM_MIX (WM_USER + 2)        /* wp ^ lp ^ 0x5A5A5A5A */
#define WM_POSTED (WM_USER + 4)     /* wp * 1000 + lp */
#define WM_DEFAULT (WM_USER + 5)    /* forwarded to DefWindowProcW */
#define VETO_NCCREATE 0xFEED0001u
#define VETO_CREATE 0xFEED0002u

/* What the main WndProc saw. */
static u32 seen_order[32], seen_count, seen_hwnd[32];
static u32 cs_params, cs_instance, cs_style, cs_exstyle, cs_x, cs_y, cs_cx, cs_cy, cs_parent, cs_menu;
static int cs_title_ok, cs_class_ok, cs_ncl_same_struct;
static u32 nc_cs_ptr, create_cs_ptr, nc_hwnd, create_hwnd;
static u32 posted_hwnd, posted_msg, posted_wp, posted_lp;
static const WCHAR class_name[] = L"X86WndProcFixture", clobber_name[] = L"X86ClobberWnd", title[] = L"Fixture Title";

static int weq(const WCHAR *a, const WCHAR *b) {
    while (*a && *a == *b) { ++a; ++b; }
    return *a == *b;
}
static void note(HWND h, UINT m) {
    if (seen_count < 32) { seen_order[seen_count] = m; seen_hwnd[seen_count] = (u32)h; ++seen_count; }
}
static LRESULT CALLBACK wndproc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    note(h, m);
    switch (m) {
    case WM_NCCREATE: {
        const CREATESTRUCTW *cs = (const CREATESTRUCTW *)lp;
        nc_cs_ptr = (u32)cs; nc_hwnd = (u32)h;
        cs_params = (u32)cs->lpCreateParams; cs_instance = (u32)cs->hInstance; cs_style = cs->style; cs_exstyle = cs->dwExStyle;
        cs_x = (u32)cs->x; cs_y = (u32)cs->y; cs_cx = (u32)cs->cx; cs_cy = (u32)cs->cy;
        cs_parent = (u32)cs->hwndParent; cs_menu = (u32)cs->hMenu;
        cs_title_ok = cs->lpszName && weq(cs->lpszName, title);
        cs_class_ok = cs->lpszClass && weq(cs->lpszClass, class_name);
        if (cs->lpCreateParams == (void *)VETO_NCCREATE) return FALSE;
        return DefWindowProcW(h, m, wp, lp);  /* the default for WM_NCCREATE is TRUE */
    }
    case WM_CREATE: {
        const CREATESTRUCTW *cs = (const CREATESTRUCTW *)lp;
        create_cs_ptr = (u32)cs; create_hwnd = (u32)h;
        cs_ncl_same_struct = cs->lpCreateParams == (void *)cs_params && cs->x == (int)cs_x;
        return cs->lpCreateParams == (void *)VETO_CREATE ? -1 : 0;
    }
    case WM_SUM: return wp * 3 + lp + 7;
    case WM_MIX: return wp ^ lp ^ 0x5A5A5A5Au;
    case WM_POSTED: posted_hwnd = (u32)h; posted_msg = m; posted_wp = wp; posted_lp = lp; return wp * 1000 + lp;
    case WM_DEFAULT: return DefWindowProcW(h, m, wp, lp);
    default: return DefWindowProcW(h, m, wp, lp);
    }
}
/* Subclass: adds 1000 to what the class WndProc answers for WM_SUM. */
static WNDPROC original_proc;
static LRESULT CALLBACK subclass_proc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    if (m == WM_SUM) return CallWindowProcW(original_proc, h, m, wp, lp) + 1000;
    return CallWindowProcW(original_proc, h, m, wp, lp);
}
/* A WndProc that breaks the ABI on purpose: it trashes EBX/ESI/EDI and returns a fixed
 * LRESULT through `ret 16`. The callback trampoline must give the caller its registers back. */
extern LRESULT CALLBACK clobber_wndproc(HWND, UINT, WPARAM, LPARAM);
__asm__(".text\n.globl _clobber_wndproc@16\n_clobber_wndproc@16:\n"
        "movl $0xDEAD0001,%ebx\n movl $0xDEAD0002,%esi\n movl $0xDEAD0003,%edi\n"
        "movl $0x0BADCAFE,%eax\n ret $16\n");

/* The message call as a guest compiler emits it, with sentinels in the callee-saved
 * registers and the stack pointer recorded around it. */
static u32 g_h, g_m, g_w, g_l, g_fn, g_ret, g_ebx, g_esi, g_edi, g_ebp, g_esp_before, g_esp_after;
static void send_with_sentinels(HWND h, UINT m, WPARAM w, LPARAM l) {
    g_h = (u32)h; g_m = m; g_w = w; g_l = l; g_fn = (u32)&SendMessageW;
    __asm__ volatile(
        "pushl %%ebx\n\tpushl %%esi\n\tpushl %%edi\n\tpushl %%ebp\n\t"
        "movl %%esp, %[esp_before]\n\t"
        "movl $0x1BAD0001, %%ebx\n\tmovl $0x1BAD0002, %%esi\n\tmovl $0x1BAD0003, %%edi\n\tmovl $0x1BAD0004, %%ebp\n\t"
        "pushl %[l]\n\tpushl %[w]\n\tpushl %[m]\n\tpushl %[h]\n\t"
        "call *%[fn]\n\t"
        "movl %%esp, %[esp_after]\n\tmovl %%eax, %[ret]\n\t"
        "movl %%ebx, %[ebx]\n\tmovl %%esi, %[esi]\n\tmovl %%edi, %[edi]\n\tmovl %%ebp, %[ebp]\n\t"
        "popl %%ebp\n\tpopl %%edi\n\tpopl %%esi\n\tpopl %%ebx"
        : [esp_before] "=m"(g_esp_before), [esp_after] "=m"(g_esp_after), [ret] "=m"(g_ret),
          [ebx] "=m"(g_ebx), [esi] "=m"(g_esi), [edi] "=m"(g_edi), [ebp] "=m"(g_ebp)
        : [h] "m"(g_h), [m] "m"(g_m), [w] "m"(g_w), [l] "m"(g_l), [fn] "m"(g_fn)
        : "eax", "ecx", "edx", "memory", "cc");
}

static u32 run(void) {
    HINSTANCE instance = (HINSTANCE)0x00400000;
    WNDCLASSEXW cls = {0};
    cls.cbSize = sizeof cls; cls.lpfnWndProc = wndproc; cls.hInstance = instance; cls.lpszClassName = class_name;
    ATOM atom = RegisterClassExW(&cls);
    ok(atom != 0);
    WNDCLASSEXW cls2 = {0};
    cls2.cbSize = sizeof cls2; cls2.lpfnWndProc = clobber_wndproc; cls2.hInstance = instance; cls2.lpszClassName = clobber_name;
    ok(RegisterClassExW(&cls2) != 0);

    /* CreateWindowExW: WM_NCCREATE then WM_CREATE reach the guest WndProc before it returns. */
    HWND w = CreateWindowExW(WS_EX_APPWINDOW, class_name, title, WS_OVERLAPPEDWINDOW, 10, 20, 300, 200, NULL, NULL, instance, (void *)0xC0FFEE00);
    ok(w != NULL);
    ok(seen_count == 2 && seen_order[0] == WM_NCCREATE && seen_order[1] == WM_CREATE);
    ok(nc_hwnd == (u32)w && create_hwnd == (u32)w && seen_hwnd[0] == (u32)w);
    ok(cs_params == 0xC0FFEE00u && cs_instance == 0x00400000u && cs_menu == 0 && cs_parent == 0);
    ok(cs_style == WS_OVERLAPPEDWINDOW && cs_exstyle == WS_EX_APPWINDOW);
    ok(cs_x == 10 && cs_y == 20 && cs_cx == 300 && cs_cy == 200);
    ok(cs_title_ok && cs_class_ok);
    ok(nc_cs_ptr != 0 && nc_cs_ptr == create_cs_ptr && cs_ncl_same_struct);  /* both messages carry the one CREATESTRUCT */

    /* SendMessageW into the guest WndProc and back: the exact LRESULT. */
    ok(SendMessageW(w, WM_SUM, 5, 100) == 122);
    ok(SendMessageW(w, WM_MIX, 0xFFFFFFFFu, 0x80000000u) == (LRESULT)0x25A5A5A5u);
    ok(SendMessageW(w, WM_SUM, 0, (LPARAM)-7) == 0);

    /* PostMessageW -> GetMessageW -> DispatchMessageW: the message, then the WndProc's LRESULT. */
    ok(PostMessageW(w, WM_POSTED, 7, 9));
    MSG msg = {0};
    ok(GetMessageW(&msg, NULL, 0, 0) > 0);
    ok(msg.hwnd == w && msg.message == WM_POSTED && msg.wParam == 7 && msg.lParam == 9);
    ok(DispatchMessageW(&msg) == 7009);
    ok(posted_hwnd == (u32)w && posted_msg == WM_POSTED && posted_wp == 7 && posted_lp == 9);

    /* DefWindowProcW: the guest WndProc forwards to the host and returns what it answers. */
    ok(SendMessageW(w, WM_DEFAULT, 0xAAAA, 0x5555) == (LRESULT)(0xAAAAu ^ 0x5555u));

    /* A subclass chain: SetWindowLongW swaps the guest WndProc, CallWindowProcW reaches the old one. */
    original_proc = (WNDPROC)SetWindowLongW(w, GWL_WNDPROC, (LONG)subclass_proc);
    ok(original_proc == wndproc && (WNDPROC)GetWindowLongW(w, GWL_WNDPROC) == subclass_proc);
    ok(SendMessageW(w, WM_SUM, 1, 1) == 1011);
    ok(SendMessageW(w, WM_MIX, 1, 2) == (LRESULT)(1u ^ 2u ^ 0x5A5A5A5Au));
    ok(SetWindowLongW(w, GWL_WNDPROC, (LONG)original_proc) == (LONG)subclass_proc);
    ok(SendMessageW(w, WM_SUM, 1, 1) == 11);

    /* Callee-saved registers and the stack across a WndProc that trashes them. */
    HWND w2 = CreateWindowExW(0, clobber_name, NULL, 0, 0, 0, 1, 1, NULL, NULL, instance, NULL);
    ok(w2 != NULL);
    send_with_sentinels(w2, WM_USER + 9, 1, 2);
    ok(g_ret == 0x0BADCAFEu);
    ok(g_ebx == 0x1BAD0001u && g_esi == 0x1BAD0002u && g_edi == 0x1BAD0003u && g_ebp == 0x1BAD0004u);
    ok(g_esp_after == g_esp_before);  /* the four arguments were popped exactly once */
    send_with_sentinels(w, WM_SUM, 2, 3);
    ok(g_ret == 16 && g_ebx == 0x1BAD0001u && g_esp_after == g_esp_before);

    /* A creation veto: WM_NCCREATE FALSE -> only WM_NCDESTROY follows; WM_CREATE -1 -> WM_DESTROY + WM_NCDESTROY. */
    u32 before = seen_count;
    ok(CreateWindowExW(0, class_name, title, 0, 0, 0, 1, 1, NULL, NULL, instance, (void *)VETO_NCCREATE) == NULL);
    ok(seen_count == before + 2 && seen_order[before] == WM_NCCREATE && seen_order[before + 1] == WM_NCDESTROY);
    before = seen_count;
    ok(CreateWindowExW(0, class_name, title, 0, 0, 0, 1, 1, NULL, NULL, instance, (void *)VETO_CREATE) == NULL);
    ok(seen_count == before + 4 && seen_order[before] == WM_NCCREATE && seen_order[before + 1] == WM_CREATE &&
       seen_order[before + 2] == WM_DESTROY && seen_order[before + 3] == WM_NCDESTROY);

    /* DestroyWindow: WM_DESTROY, then WM_NCDESTROY, then the window is gone. */
    before = seen_count;
    ok(DestroyWindow(w));
    ok(seen_count == before + 2 && seen_order[before] == WM_DESTROY && seen_order[before + 1] == WM_NCDESTROY);
    ok(seen_hwnd[before] == (u32)w && seen_hwnd[before + 1] == (u32)w);
    ok(SendMessageW(w, WM_SUM, 1, 1) == 0);
    ok(!DestroyWindow(w));
    ok(DestroyWindow(w2));

    if (first_failed_id) return 0x40000000u | (first_failed_line << 16) | first_failed_id;
    return 42;
}
void WINAPI entry(void) { ExitProcess(run()); }
