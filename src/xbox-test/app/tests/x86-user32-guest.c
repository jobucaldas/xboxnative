// SPDX-License-Identifier: GPL-3.0-or-later
// i686 fixture for host-backed user32 timers, RawInput ABI, and self-contained routes.
#include <stddef.h>
#include <windows.h>

_Static_assert(sizeof(RAWINPUTDEVICE) == 12, "32-bit RAWINPUTDEVICE size");
_Static_assert(offsetof(RAWINPUTDEVICE, usUsagePage) == 0, "RAWINPUTDEVICE.usUsagePage offset");
_Static_assert(offsetof(RAWINPUTDEVICE, usUsage) == 2, "RAWINPUTDEVICE.usUsage offset");
_Static_assert(offsetof(RAWINPUTDEVICE, dwFlags) == 4, "RAWINPUTDEVICE.dwFlags offset");
_Static_assert(offsetof(RAWINPUTDEVICE, hwndTarget) == 8, "RAWINPUTDEVICE.hwndTarget offset");
_Static_assert(sizeof(RAWINPUTHEADER) == 16, "32-bit RAWINPUTHEADER size");
_Static_assert(offsetof(RAWINPUTHEADER, dwType) == 0, "RAWINPUTHEADER.dwType offset");
_Static_assert(offsetof(RAWINPUTHEADER, dwSize) == 4, "RAWINPUTHEADER.dwSize offset");
_Static_assert(offsetof(RAWINPUTHEADER, hDevice) == 8, "RAWINPUTHEADER.hDevice offset");
_Static_assert(offsetof(RAWINPUTHEADER, wParam) == 12, "RAWINPUTHEADER.wParam offset");
_Static_assert(sizeof(RAWINPUTDEVICELIST) == 8, "32-bit RAWINPUTDEVICELIST size");
_Static_assert(sizeof(RAWMOUSE) == 24, "32-bit RAWMOUSE size");
_Static_assert(sizeof(RAWKEYBOARD) == 16, "32-bit RAWKEYBOARD size");
_Static_assert(sizeof(RAWINPUT) == 40, "32-bit RAWINPUT size");
_Static_assert(sizeof(RID_DEVICE_INFO) == 32, "32-bit RID_DEVICE_INFO size");

static unsigned window_ticks, proc_ticks;
static DWORD window_start;
static void fail(unsigned code) { ExitProcess(code); }
static LRESULT CALLBACK window_proc(HWND h, UINT message, WPARAM wp, LPARAM lp) {
    (void)h; (void)wp; (void)lp;
    if (message == WM_NCCREATE) return TRUE;  /* a WndProc that answers FALSE here fails CreateWindowEx */
    if (message == WM_TIMER) {
        ++window_ticks;
        if (GetTickCount() - window_start >= 200) PostQuitMessage(0);
    }
    return 0;
}
static void CALLBACK timer_proc(HWND h, UINT message, UINT_PTR id, DWORD tick) {
    (void)h; (void)id; (void)tick;
    if (message == WM_TIMER) ++proc_ticks;
}
void WINAPI entry(void) {
    WNDCLASSEXA cls = {0};
    cls.cbSize = sizeof(cls);
    cls.lpfnWndProc = window_proc;
    cls.lpszClassName = "X86TimerWindow";
    if (!RegisterClassExA(&cls)) fail(1);
    HWND window = CreateWindowExA(0, cls.lpszClassName, "timer", 0, 0, 0, 1, 1, 0, 0, 0, 0);
    if (!window) fail(2);

    if (GetKeyboardType(0) != 4 || GetKeyboardType(1) != 0 || GetKeyboardType(2) != 12 || GetKeyboardType(99) != 0) fail(20);
    if (CallNextHookEx(NULL, 0, 0, 0) != 0) fail(21);
    if (GetLastActivePopup(window) != window) fail(22);
    SetLastError(0);
    if (GetLastActivePopup(NULL) != NULL || GetLastError() != ERROR_INVALID_WINDOW_HANDLE) fail(23);
    if (FindWindowA("x86timerwindow", "timer") != window ||
        FindWindowA(NULL, "timer") != window ||
        FindWindowA("X86TimerWindow", NULL) != window ||
        FindWindowA("MissingWindowClass", NULL) != NULL) fail(24);

    RAWINPUTDEVICE rid = {1, 2, RIDEV_INPUTSINK, window};
    if (!RegisterRawInputDevices(&rid, 1, sizeof(rid))) fail(25);
    UINT reg_count = 0;
    if (GetRegisteredRawInputDevices(NULL, &reg_count, sizeof(rid)) != 0 || reg_count != 1) fail(26);
    RAWINPUTDEVICE readback = {0};
    if (GetRegisteredRawInputDevices(&readback, &reg_count, sizeof(rid)) != 1 ||
        readback.usUsagePage != 1 || readback.usUsage != 2 || readback.hwndTarget != window) fail(27);
    RAWINPUTDEVICE unreg = {1, 2, RIDEV_REMOVE, NULL};
    if (!RegisterRawInputDevices(&unreg, 1, sizeof(unreg))) fail(28);

    MSG message = {0};
    if (!PostThreadMessageA(GetCurrentThreadId(), WM_APP + 9, 0x1234, 0x5678)) fail(29);
    if (!PeekMessageA(&message, NULL, WM_APP + 9, WM_APP + 9, PM_REMOVE) ||
        message.hwnd != NULL || message.message != WM_APP + 9 ||
        message.wParam != 0x1234 || message.lParam != 0x5678) fail(30);

    UINT_PTR id = SetTimer(window, 17, 20, 0);
    if (id != 17) fail(3);
    DWORD start = GetTickCount();
    window_start = start;
    while (GetMessageA(&message, window, 0, 0) > 0) {
        DispatchMessageA(&message);
        if (GetTickCount() - start > 500) fail(4);
    }
    if (window_ticks < 4 || window_ticks > 20) fail(5);
    if (!KillTimer(window, id)) fail(6);
    id = SetCoalescableTimer(window, 19, 20, timer_proc, 0);
    if (id != 19) fail(7);
    start = GetTickCount();
    while (proc_ticks < 6) {
        if (GetMessageA(&message, window, 0, 0) <= 0) fail(8);
        DispatchMessageA(&message);
        if (GetTickCount() - start > 500) fail(9);
    }
    if (proc_ticks < 4 || proc_ticks > 20 || !KillTimer(window, id)) fail(10);
    unsigned before = proc_ticks;
    start = GetTickCount();
    while (GetTickCount() - start < 80) {
        while (PeekMessageA(&message, window, 0, 0, PM_REMOVE)) DispatchMessageA(&message);
        Sleep(5);
    }
    if (proc_ticks != before) fail(11);
    if (!DestroyWindow(window)) fail(12);
    if (FindWindowA("X86TimerWindow", NULL) != NULL) fail(31);
    ExitProcess(0);
}
