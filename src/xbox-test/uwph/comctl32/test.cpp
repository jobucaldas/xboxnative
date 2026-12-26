// SPDX-License-Identifier: GPL-3.0-or-later
#include "route.h"
#include <commctrl.h>
#include <atomic>
#include <cstdio>
#include <string>
#include <thread>

// The route's local type declarations against the SDK's.
static_assert(comctl32_core::wm_ncdestroy == WM_NCDESTROY, "WM_NCDESTROY");
static_assert(comctl32_core::gwlp_wndproc == GWLP_WNDPROC, "GWLP_WNDPROC");
static_assert(sizeof(comctl32_core::InitCommonControlsExArgs) == sizeof(INITCOMMONCONTROLSEX), "INITCOMMONCONTROLSEX size");
static_assert(offsetof(comctl32_core::InitCommonControlsExArgs, dwICC) == offsetof(INITCOMMONCONTROLSEX, dwICC), "dwICC offset");
static_assert(comctl32_core::task_dialog_config_size == sizeof(TASKDIALOGCONFIG), "TASKDIALOGCONFIG size");
static_assert(sizeof(void*) == 8, "x64 route");
static int checks, failures;
#define CHECK(x) do { ++checks; if (!(x)) { ++failures; std::printf("FAIL line %d: %s\n", __LINE__, #x); } } while (0)

using namespace comctl32_core;
// Assigning proves the two function pointer types are the same (an is_same on them trips -Wignored-attributes).
static SUBCLASSPROC sdk_type_check(SubclassProc p) { return p; }

using SetFn = BOOL (WINAPI*)(HWND, SubclassProc, UINT_PTR, DWORD_PTR);
using GetFn = BOOL (WINAPI*)(HWND, SubclassProc, UINT_PTR, DWORD_PTR*);
using RemoveFn = BOOL (WINAPI*)(HWND, SubclassProc, UINT_PTR);
using DefFn = LRESULT (WINAPI*)(HWND, UINT, WPARAM, LPARAM);
struct Api { SetFn set; GetFn get; RemoveFn remove; DefFn def; };
template <class T> static T fn(uintptr_t address) { return reinterpret_cast<T>(address); }
static Api ours() {
    return {fn<SetFn>(resolve("comctl32.dll", "SetWindowSubclass", 0)), fn<GetFn>(resolve("comctl32.dll", "GetWindowSubclass", 0)),
            fn<RemoveFn>(resolve("comctl32.dll", "RemoveWindowSubclass", 0)), fn<DefFn>(resolve("comctl32.dll", "DefSubclassProc", 0))};
}

// ---- A fake window system standing in for the record backend. Its lock is held
// across window procedures like the record backend's, so a route that held its
// own lock across a callback would deadlock here.
struct FakeWindow { Wndproc proc = nullptr; bool alive = false; bool refuse = false; };
static std::recursive_mutex fake_lock;
static std::map<HWND, FakeWindow> fake;
static BOOL WINAPI f_is_window(HWND h) { std::lock_guard<std::recursive_mutex> l(fake_lock); auto it = fake.find(h); return it != fake.end() && it->second.alive; }
static LONG_PTR WINAPI f_get(HWND h, int index) {
    std::lock_guard<std::recursive_mutex> l(fake_lock);
    auto it = fake.find(h);
    if (index != GWLP_WNDPROC || it == fake.end() || !it->second.alive) { SetLastError(ERROR_INVALID_INDEX); return 0; }
    return reinterpret_cast<LONG_PTR>(it->second.proc);
}
static LONG_PTR WINAPI f_set(HWND h, int index, LONG_PTR value) {
    std::lock_guard<std::recursive_mutex> l(fake_lock);
    auto it = fake.find(h);
    if (index != GWLP_WNDPROC || it == fake.end() || !it->second.alive || it->second.refuse) { SetLastError(ERROR_INVALID_INDEX); return 0; }
    const LONG_PTR old = reinterpret_cast<LONG_PTR>(it->second.proc);
    it->second.proc = reinterpret_cast<Wndproc>(value);
    return old;
}
static LRESULT WINAPI f_call(Wndproc proc, HWND h, UINT m, WPARAM w, LPARAM l) { return proc ? proc(h, m, w, l) : 0; }
static Wndproc proc_of(HWND h) { std::lock_guard<std::recursive_mutex> l(fake_lock); return fake[h].proc; }
// Sends like the record backend: the lock is held while the procedure runs.
static LRESULT send(HWND h, UINT m, WPARAM w = 0, LPARAM l = 0) {
    std::lock_guard<std::recursive_mutex> lock(fake_lock);
    return fake[h].proc(h, m, w, l);
}
static HWND make_window(uintptr_t id, Wndproc proc) {
    HWND h = reinterpret_cast<HWND>(id);
    std::lock_guard<std::recursive_mutex> l(fake_lock);
    fake[h] = FakeWindow{proc, true, false};
    return h;
}
static void destroy_window(HWND h) {
    send(h, WM_NCDESTROY);
    std::lock_guard<std::recursive_mutex> l(fake_lock);
    fake[h].alive = false;
}

// ---- Procedures. Each records "name(ref)" for WM_USER (and WM_USER+1 as "name1(ref)").
static std::string trace;
static DefFn def;
static RemoveFn remove_fn;
static SetFn set_fn;
static LRESULT note(const char* name, HWND h, UINT m, WPARAM w, LPARAM l, DWORD_PTR ref) {
    if (m == WM_USER || m == WM_USER + 1) { trace += name; if (m != WM_USER) trace += '1'; trace += "(" + std::to_string(ref) + ") "; }
    if (m == WM_NCDESTROY) trace += std::string(name) + "-destroy ";
    return def(h, m, w, l);
}
static LRESULT CALLBACK original(HWND, UINT m, WPARAM, LPARAM) {
    if (m == WM_USER) { trace += "orig "; return 100; }
    if (m == WM_USER + 1) { trace += "orig1 "; return 101; }
    if (m == WM_NCDESTROY) trace += "orig-destroy ";
    return 0;
}
static LRESULT CALLBACK subA(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR ref) { return note("A", h, m, w, l, ref); }
static LRESULT CALLBACK subB(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR ref) { return note("B", h, m, w, l, ref); }
static LRESULT CALLBACK subC(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR ref) { return note("C", h, m, w, l, ref); }
static LRESULT CALLBACK swallow(HWND, UINT m, WPARAM, LPARAM, UINT_PTR, DWORD_PTR) {
    if (m == WM_USER) { trace += "S "; return 7; }
    return 0;
}
// Removes itself, then continues.
static LRESULT CALLBACK selfRemove(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR ref) {
    if (m == WM_USER) { remove_fn(h, selfRemove, id); trace += "R "; (void)ref; }
    return def(h, m, w, l);
}
// Removes the entry below it (subA, id 1), then continues.
static LRESULT CALLBACK killLower(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR) {
    if (m == WM_USER) { remove_fn(h, subA, 1); trace += "K "; }
    return def(h, m, w, l);
}
// Removes itself, the last entry; the procedure must stay installed until the message ends.
static bool restored_early;
static LRESULT CALLBACK lastRemove(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR) {
    if (m == WM_USER) {
        remove_fn(h, lastRemove, id);
        restored_early = proc_of(h) == original;
        trace += "L ";
    }
    return def(h, m, w, l);
}
// Sends a nested message to the same window mid-dispatch.
static LRESULT CALLBACK nester(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR ref) {
    if (m == WM_USER) { trace += "N( "; send(h, WM_USER + 1); trace += ") "; }
    return note("n", h, m, w, l, ref);
}
// Adds an entry while a message runs.
static LRESULT CALLBACK adder(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR) {
    if (m == WM_USER) { set_fn(h, subC, 3, 3); trace += "ADD "; }
    return def(h, m, w, l);
}
static Wndproc raw_prev = nullptr;
static LRESULT CALLBACK raw_wrap(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_USER) trace += "raw ";
    if (m == WM_NCDESTROY) trace += "raw-destroy ";
    return f_call(raw_prev, h, m, w, l);
}
static std::string run(HWND h, UINT m = WM_USER, LRESULT* result = nullptr) {
    trace.clear();
    LRESULT r = send(h, m);
    if (result) *result = r;
    return trace;
}

// ---- Wine / Windows differential: the same script against comctl32's own exports on real windows.
static std::string script_trace;
static LRESULT CALLBACK real_original(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_USER) { script_trace += "orig "; return 100; }
    if (m == WM_NCDESTROY) script_trace += "orig-destroy ";
    return DefWindowProcA(h, m, w, l);
}
static Api script_api;
static LRESULT script_note(const char* name, HWND h, UINT m, WPARAM w, LPARAM l, DWORD_PTR ref) {
    if (m == WM_USER) script_trace += std::string(name) + "(" + std::to_string(ref) + ") ";
    if (m == WM_NCDESTROY) script_trace += std::string(name) + "-destroy ";
    return script_api.def(h, m, w, l);
}
static LRESULT CALLBACK sA(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR r) { return script_note("A", h, m, w, l, r); }
static LRESULT CALLBACK sB(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR r) { return script_note("B", h, m, w, l, r); }
static LRESULT CALLBACK sSelf(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR r) {
    if (m == WM_USER) script_api.remove(h, sSelf, id);
    return script_note("S", h, m, w, l, r);
}
static std::string script(const Api& api, HWND h) {
    script_api = api;
    std::string out;
    auto step = [&](const char* label, std::string value) { out += std::string(label) + "=" + value + ";"; };
    step("setA", std::to_string(api.set(h, sA, 1, 10)));
    step("setB", std::to_string(api.set(h, sB, 2, 20)));
    step("setS", std::to_string(api.set(h, sSelf, 3, 30)));
    step("setA2", std::to_string(api.set(h, sA, 1, 11)));   // in-place refdata update
    DWORD_PTR ref = 0;
    step("getA", std::to_string(api.get(h, sA, 1, &ref)) + "/" + std::to_string(ref));
    step("getMissing", std::to_string(api.get(h, sA, 99, &ref)));
    script_trace.clear();
    LRESULT r = SendMessageA(h, WM_USER, 0, 0);
    step("send1", std::to_string(r) + "/" + script_trace);
    script_trace.clear();
    r = SendMessageA(h, WM_USER, 0, 0);
    step("send2", std::to_string(r) + "/" + script_trace);
    step("removeB", std::to_string(api.remove(h, sB, 2)));
    step("removeBAgain", std::to_string(api.remove(h, sB, 2)));
    script_trace.clear();
    r = SendMessageA(h, WM_USER, 0, 0);
    step("send3", std::to_string(r) + "/" + script_trace);
    script_trace.clear();
    DestroyWindow(h);
    step("destroy", script_trace);
    return out;
}

// ---- Threads: independent windows, with chains installed, run, and removed concurrently.
static std::atomic<int> stress_orig_calls{0};
static LRESULT CALLBACK stress_original(HWND, UINT m, WPARAM, LPARAM) { if (m == WM_USER) ++stress_orig_calls; return 0; }
static LRESULT CALLBACK stress_sub(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR) { return def(h, m, w, l); }

int main() {
    // ---- Resolution by name and ordinal. Nothing is injected yet.
    CHECK(!resolve(nullptr, "SetWindowSubclass", 0));
    CHECK(!resolve("user32.dll", "SetWindowSubclass", 0));
    CHECK(!resolve("comctl32.dll", nullptr, 0));
    CHECK(!resolve("comctl32.dll", "setwindowsubclass", 0));
    CHECK(!resolve("comctl32.dll", "CreateStatusWindowW", 0));
    CHECK(!resolve("comctl32.dll", nullptr, 414));
    const struct { const char* name; WORD ordinal; } exports[] = {{"InitCommonControls", 17}, {"SetWindowSubclass", 410},
        {"GetWindowSubclass", 411}, {"RemoveWindowSubclass", 412}, {"DefSubclassProc", 413}};
    for (const auto& e : exports) {
        const uintptr_t byName = resolve("COMCTL32.DLL", e.name, 0);
        CHECK(byName && byName == resolve("comctl32.dll", nullptr, e.ordinal));
        CHECK(byName == resolve("comctl32.dll", e.name, 999));   // a name wins over a stray ordinal
    }
    CHECK(resolve("comctl32.dll", "InitCommonControlsEx", 0));
    {   // TaskDialogIndirect (#345): argument checks as Wine 10, then a refusal with outputs untouched
        const uintptr_t byName = resolve("comctl32.dll", "TaskDialogIndirect", 0);
        CHECK(byName && byName == resolve("comctl32.dll", nullptr, 345) && !resolve("user32.dll", nullptr, 345));
        auto task = fn<HRESULT (WINAPI*)(const TASKDIALOGCONFIG*, int*, int*, BOOL*)>(byName);
        TASKDIALOGCONFIG config = {};
        int button = 77, radio = 78;
        BOOL checked = 79;
        CHECK(task(nullptr, &button, &radio, &checked) == E_INVALIDARG);
        config.cbSize = sizeof(config) - 1;
        CHECK(task(&config, &button, &radio, &checked) == E_INVALIDARG);
        config.cbSize = sizeof(config);
        CHECK(task(&config, &button, &radio, &checked) == E_NOTIMPL && button == 77 && radio == 78 && checked == 79);
        CHECK(task(&config, nullptr, nullptr, nullptr) == E_NOTIMPL);
    }
    Api api = ours();
    CHECK(api.set && api.get && api.remove && api.def);
    if (!api.set || !api.get || !api.remove || !api.def) { std::printf("COMCTL32 TEST FAIL checks=%d failures=%d\n", checks, failures); return 1; }
    def = api.def; remove_fn = api.remove; set_fn = api.set;
    (void)sdk_type_check;
    // Without the record callbacks nothing can be validated: refused, not guessed.
    {
        HWND h = reinterpret_cast<HWND>(static_cast<uintptr_t>(0x100));
        SetLastError(0); CHECK(api.set(h, subA, 1, 1) == FALSE && GetLastError() == ERROR_NOT_SUPPORTED);
        SetLastError(0); CHECK(api.get(h, subA, 1, nullptr) == FALSE && GetLastError() == ERROR_NOT_SUPPORTED);
        SetLastError(0); CHECK(api.remove(h, subA, 1) == FALSE && GetLastError() == ERROR_NOT_SUPPORTED);
    }
    // Inject, as the resolver does. Null arguments keep what was injected.
    resolve("comctl32.dll", "DefSubclassProc", 0, f_is_window, f_get, f_set, f_call);
    resolve("comctl32.dll", "DefSubclassProc", 0);
    CHECK(is_window.load() == f_is_window);

    // ---- Invalid windows and arguments.
    {
        HWND h = make_window(0x200, original);
        HWND bogus = reinterpret_cast<HWND>(static_cast<uintptr_t>(0xDEAD));
        for (HWND bad : {HWND(nullptr), bogus}) {
            SetLastError(0); CHECK(api.set(bad, subA, 1, 1) == FALSE && GetLastError() == ERROR_INVALID_WINDOW_HANDLE);
            DWORD_PTR ref = 55;
            SetLastError(0); CHECK(api.get(bad, subA, 1, &ref) == FALSE && ref == 55 && GetLastError() == ERROR_INVALID_WINDOW_HANDLE);
            SetLastError(0); CHECK(api.remove(bad, subA, 1) == FALSE && GetLastError() == ERROR_INVALID_WINDOW_HANDLE);
        }
        SetLastError(0); CHECK(api.set(h, nullptr, 1, 1) == FALSE && GetLastError() == ERROR_INVALID_PARAMETER);
        CHECK(api.get(h, nullptr, 1, nullptr) == FALSE && api.remove(h, nullptr, 1) == FALSE);
        CHECK(proc_of(h) == original);   // nothing was installed
        // A window with no readable procedure cannot be subclassed.
        HWND bare = make_window(0x201, nullptr);
        CHECK(api.set(bare, subA, 1, 1) == FALSE);
        // A refused install leaves no chain behind.
        fake[h].refuse = true;
        CHECK(api.set(h, subA, 1, 1) == FALSE && proc_of(h) == original);
        fake[h].refuse = false;
        CHECK(api.set(h, subB, 2, 2) == TRUE);
        CHECK(run(h) == "B(2) orig ");
        CHECK(api.remove(h, subB, 2) == TRUE && proc_of(h) == original);
    }

    // ---- LIFO dispatch, refdata, removal.
    HWND h = make_window(0x300, original);
    CHECK(api.set(h, subA, 1, 1) && api.set(h, subB, 2, 2) && api.set(h, subC, 3, 3));
    CHECK(proc_of(h) != original);
    LRESULT result = 0;
    CHECK(run(h, WM_USER, &result) == "C(3) B(2) A(1) orig " && result == 100);
    // Same procedure and id: refdata updated in place, order unchanged, no duplicate.
    CHECK(api.set(h, subB, 2, 22) == TRUE);
    CHECK(run(h) == "C(3) B(22) A(1) orig ");
    DWORD_PTR ref = 0;
    CHECK(api.get(h, subB, 2, &ref) == TRUE && ref == 22);
    CHECK(api.get(h, subB, 2, nullptr) == TRUE);
    ref = 77;
    CHECK(api.get(h, subB, 9, &ref) == FALSE && ref == 77);   // other id
    CHECK(api.get(h, swallow, 2, &ref) == FALSE && ref == 77);   // other procedure
    // Same procedure, other id: a separate, newest entry.
    CHECK(api.set(h, subA, 9, 7) == TRUE);
    CHECK(run(h) == "A(7) C(3) B(22) A(1) orig ");
    CHECK(api.get(h, subA, 9, &ref) && ref == 7 && api.get(h, subA, 1, &ref) && ref == 1);
    // Removal, from the middle and the top; a second removal fails.
    CHECK(api.remove(h, subB, 2) == TRUE && api.remove(h, subB, 2) == FALSE);
    CHECK(run(h) == "A(7) C(3) A(1) orig ");
    CHECK(api.remove(h, subA, 9) == TRUE);
    CHECK(run(h) == "C(3) A(1) orig ");
    // The last removal puts the original procedure back.
    CHECK(api.remove(h, subC, 3) && api.remove(h, subA, 1));
    CHECK(proc_of(h) == original && run(h, WM_USER, &result) == "orig " && result == 100);
    // A procedure that does not continue ends the chain.
    CHECK(api.set(h, subA, 1, 1) && api.set(h, swallow, 4, 0));
    CHECK(run(h, WM_USER, &result) == "S " && result == 7);
    CHECK(api.remove(h, swallow, 4) && api.remove(h, subA, 1));
    // DefSubclassProc outside a dispatched message has no place in the chain.
    CHECK(api.def(h, WM_USER, 0, 0) == 0);
    CHECK(api.def(reinterpret_cast<HWND>(static_cast<uintptr_t>(0xDEAD)), WM_USER, 0, 0) == 0);

    // ---- Removal while the chain runs.
    CHECK(api.set(h, subA, 1, 1) && api.set(h, selfRemove, 5, 5) && api.set(h, subC, 3, 3));
    CHECK(run(h) == "C(3) R A(1) orig ");   // the removing entry still continues this message
    CHECK(run(h) == "C(3) A(1) orig ");
    CHECK(api.get(h, selfRemove, 5, nullptr) == FALSE);
    CHECK(api.set(h, killLower, 6, 6));
    CHECK(run(h) == "K C(3) orig ");   // A was removed under the running message, so it is skipped
    CHECK(run(h) == "K C(3) orig ");
    CHECK(api.get(h, subA, 1, nullptr) == FALSE);
    CHECK(api.remove(h, killLower, 6) && api.remove(h, subC, 3));
    CHECK(proc_of(h) == original);
    // Removing the last entry mid-message keeps the dispatcher until the message ends.
    restored_early = true;
    CHECK(api.set(h, lastRemove, 8, 8));
    CHECK(run(h) == "L orig " && !restored_early);
    CHECK(proc_of(h) == original);
    CHECK(api.set(h, subA, 1, 1) == TRUE && run(h) == "A(1) orig ");   // the window can be subclassed again
    CHECK(api.remove(h, subA, 1));

    // ---- Re-entrancy and adding mid-message.
    CHECK(api.set(h, subA, 1, 1) && api.set(h, nester, 4, 4) && api.set(h, subC, 3, 3));
    CHECK(run(h, WM_USER, &result) == "C(3) N( C1(3) n1(4) A1(1) orig1 ) n(4) A(1) orig " && result == 100);
    CHECK(api.remove(h, nester, 4) && api.remove(h, subC, 3));
    CHECK(api.set(h, adder, 9, 0));
    CHECK(run(h) == "ADD A(1) orig ");   // the entry added now does not see this message
    CHECK(run(h) == "C(3) ADD A(1) orig ");
    CHECK(api.remove(h, adder, 9) && api.remove(h, subC, 3) && api.remove(h, subA, 1));

    // ---- WM_NCDESTROY runs through the chain, then the chain is gone.
    CHECK(api.set(h, subA, 1, 1) && api.set(h, subB, 2, 2));
    trace.clear();
    destroy_window(h);
    CHECK(trace == "B-destroy A-destroy orig-destroy ");
    CHECK(api.get(h, subA, 1, nullptr) == FALSE);   // the window is gone
    // The same handle value comes back as a new window: no entry survives from the old one.
    HWND reused = make_window(0x300, original);
    CHECK(api.get(reused, subA, 1, nullptr) == FALSE && api.get(reused, subB, 2, nullptr) == FALSE);
    CHECK(api.set(reused, subC, 3, 3) == TRUE);
    CHECK(run(reused) == "C(3) orig ");
    CHECK(api.remove(reused, subC, 3) && proc_of(reused) == original);
    // Destroyed from inside a dispatched message.
    CHECK(api.set(reused, subA, 1, 1));
    trace.clear();
    destroy_window(reused);
    CHECK(trace == "A-destroy orig-destroy ");
    HWND again = make_window(0x300, original);
    CHECK(api.set(again, subB, 2, 2) == TRUE && run(again) == "B(2) orig ");
    CHECK(api.remove(again, subB, 2));

    // ---- Raw SetWindowLongPtrW wrapper stacked above SetWindowSubclass.
    {
        HWND wrapped = make_window(0x400, original);
        CHECK(api.set(wrapped, subA, 1, 1) == TRUE);
        raw_prev = reinterpret_cast<Wndproc>(f_set(wrapped, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&raw_wrap)));
        CHECK(raw_prev != original);
        CHECK(run(wrapped, WM_USER, &result) == "raw A(1) orig " && result == 100);
        // Removing the last subclass entry keeps the wrapper and forwards through to original.
        CHECK(api.remove(wrapped, subA, 1) == TRUE);
        CHECK(proc_of(wrapped) == raw_wrap && api.get(wrapped, subA, 1, nullptr) == FALSE);
        CHECK(run(wrapped, WM_USER, &result) == "raw orig " && result == 100);
        // Adding a subclass entry while the wrapper is still on top reactivates the chain.
        CHECK(api.set(wrapped, subB, 2, 20) == TRUE);
        CHECK(run(wrapped, WM_USER, &result) == "raw B(20) orig " && result == 100);
        CHECK(api.remove(wrapped, subB, 2) == TRUE);
        CHECK(run(wrapped, WM_USER, &result) == "raw orig " && result == 100);
        // Once unwrapped, the next idle dispatch restores original cleanly.
        f_set(wrapped, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(raw_prev));
        CHECK(run(wrapped, WM_USER, &result) == "orig " && result == 100);
        CHECK(proc_of(wrapped) == original);
        // Destroying a wrapped window with a pass-through chain forwards WM_NCDESTROY and clears state.
        CHECK(api.set(wrapped, subA, 1, 1) == TRUE);
        raw_prev = reinterpret_cast<Wndproc>(f_set(wrapped, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&raw_wrap)));
        CHECK(api.remove(wrapped, subA, 1) == TRUE);
        trace.clear();
        destroy_window(wrapped);
        CHECK(trace == "raw-destroy orig-destroy ");
        HWND wrappedReuse = make_window(0x400, original);
        CHECK(api.set(wrappedReuse, subC, 3, 3) == TRUE && run(wrappedReuse) == "C(3) orig ");
        CHECK(api.remove(wrappedReuse, subC, 3) == TRUE && proc_of(wrappedReuse) == original);
    }

    // ---- InitCommonControls / InitCommonControlsEx.
    {
        auto init = fn<void(WINAPI*)()>(resolve("comctl32.dll", "InitCommonControls", 0));
        auto initEx = fn<BOOL(WINAPI*)(const INITCOMMONCONTROLSEX*)>(resolve("comctl32.dll", "InitCommonControlsEx", 0));
        CHECK(init && initEx);
        if (init && initEx) {
            init();
            INITCOMMONCONTROLSEX good{sizeof good, ICC_STANDARD_CLASSES | ICC_BAR_CLASSES};
            INITCOMMONCONTROLSEX bad = good;
            SetLastError(0); CHECK(initEx(&good) == TRUE);
            SetLastError(0); CHECK(initEx(nullptr) == FALSE && GetLastError() == ERROR_INVALID_PARAMETER);
            for (DWORD size : {DWORD(0), DWORD(sizeof good - 1), DWORD(sizeof good + 1), DWORD(0xFFFFFFFF)}) {
                bad.dwSize = size;
                SetLastError(0); CHECK(initEx(&bad) == FALSE && GetLastError() == ERROR_INVALID_PARAMETER);
            }
        }
    }

    // ---- Several threads, each with its own windows, under the shared fake lock.
    {
        std::atomic<int> threadFailures{0};
        std::vector<std::thread> threads;
        for (int t = 0; t < 4; ++t) threads.emplace_back([t, &threadFailures] {
            for (int i = 0; i < 500; ++i) {
                HWND w = make_window(0x1000 + t * 0x100 + (i % 8), stress_original);
                const bool ok = set_fn(w, stress_sub, 1, 1) && set_fn(w, stress_sub, 2, 2) && set_fn(w, stress_sub, 1, 3);
                send(w, WM_USER);
                DWORD_PTR r = 0;
                if (!ok || !fn<GetFn>(resolve("comctl32.dll", "GetWindowSubclass", 0))(w, stress_sub, 1, &r) || r != 3) ++threadFailures;
                if (i % 2) { remove_fn(w, stress_sub, 1); remove_fn(w, stress_sub, 2); send(w, WM_USER); }
                else send(w, WM_NCDESTROY);
                { std::lock_guard<std::recursive_mutex> l(fake_lock); fake[w].alive = false; }
            }
        });
        for (auto& th : threads) th.join();
        CHECK(threadFailures == 0);
        CHECK(stress_orig_calls == 4 * 500 + 4 * 250);
    }
    // One window, several threads dispatching while another changes the chain.
    {
        HWND shared = make_window(0x9000, stress_original);
        CHECK(set_fn(shared, stress_sub, 1, 1));
        stress_orig_calls = 0;
        std::atomic<int> ready{0};
        std::atomic<bool> stop{false};
        std::vector<std::thread> threads;
        for (int t = 0; t < 3; ++t) threads.emplace_back([shared, &ready, &stop] {
            ++ready;
            do { send(shared, WM_USER); } while (!stop.load());
        });
        while (ready.load() < 3) std::this_thread::yield();
        for (int i = 0; i < 2000; ++i) { set_fn(shared, stress_sub, 2, i); remove_fn(shared, stress_sub, 2); }
        stop = true;
        for (auto& th : threads) th.join();
        CHECK(stress_orig_calls > 0 && api.get(shared, stress_sub, 1, nullptr) == TRUE);
        CHECK(remove_fn(shared, stress_sub, 1) && proc_of(shared) == stress_original);
    }

    // ---- Differential against comctl32 on real windows (Wine here).
    {
        HMODULE real = LoadLibraryA("comctl32.dll");
        CHECK(real);
        if (real) {
            // These exports are ordinal-only in some comctl32 builds (Wine has no name for 411), so the
            // reference side resolves by the ordinals the route claims.
            auto realOrdinal = [&](WORD ordinal) { return reinterpret_cast<uintptr_t>(GetProcAddress(real, reinterpret_cast<LPCSTR>(static_cast<uintptr_t>(ordinal)))); };
            auto realProc = [&](const char* name) { return reinterpret_cast<uintptr_t>(GetProcAddress(real, name)); };
            for (const auto& e : exports) CHECK(realOrdinal(e.ordinal));
            Api reference{fn<SetFn>(realOrdinal(410)), fn<GetFn>(realOrdinal(411)), fn<RemoveFn>(realOrdinal(412)), fn<DefFn>(realOrdinal(413))};
            CHECK(reference.set && reference.get && reference.remove && reference.def);
            // Our route driven by the real user32 here, as the record callbacks drive it on the console.
            resolve("comctl32.dll", "DefSubclassProc", 0,
                    fn<IsWindowFn>(reinterpret_cast<uintptr_t>(&::IsWindow)),
                    fn<GetWindowLongFn>(reinterpret_cast<uintptr_t>(&::GetWindowLongPtrW)),
                    fn<SetWindowLongFn>(reinterpret_cast<uintptr_t>(&::SetWindowLongPtrW)),
                    fn<CallWindowProcFn>(reinterpret_cast<uintptr_t>(&::CallWindowProcW)));
            WNDCLASSA cls{};
            cls.lpfnWndProc = reinterpret_cast<WNDPROC>(reinterpret_cast<uintptr_t>(&real_original));
            cls.hInstance = GetModuleHandleA(nullptr);
            cls.lpszClassName = "Comctl32RouteTest";
            CHECK(RegisterClassA(&cls));
            HWND a = CreateWindowExA(0, "Comctl32RouteTest", "a", WS_OVERLAPPED, 0, 0, 10, 10, HWND_MESSAGE, nullptr, cls.hInstance, nullptr);
            HWND b = CreateWindowExA(0, "Comctl32RouteTest", "b", WS_OVERLAPPED, 0, 0, 10, 10, HWND_MESSAGE, nullptr, cls.hInstance, nullptr);
            CHECK(a && b);   // message-only windows: no display needed
            if (a && b && reference.set) {
                const std::string expected = script(reference, a);
                const std::string actual = script(ours(), b);
                CHECK(expected == actual);
                if (expected != actual) std::printf("reference: %s\nours:      %s\n", expected.c_str(), actual.c_str());
                CHECK(expected.find("send1=100/S(30) B(20) A(11) orig") != std::string::npos);
                // Windows rejects invalid windows for the other two as well.
                HWND dead = a;
                // Destroyed handle: our route rejects Set while Get/Remove match the reference.
                CHECK(ours().set(dead, sA, 1, 1) == FALSE);
                CHECK(reference.get(dead, sA, 1, nullptr) == FALSE && ours().get(dead, sA, 1, nullptr) == FALSE);
                CHECK(reference.remove(dead, sA, 1) == FALSE && ours().remove(dead, sA, 1) == FALSE);
                auto refInitEx = fn<BOOL(WINAPI*)(const INITCOMMONCONTROLSEX*)>(realProc("InitCommonControlsEx"));
                auto ourInitEx = fn<BOOL(WINAPI*)(const INITCOMMONCONTROLSEX*)>(resolve("comctl32.dll", "InitCommonControlsEx", 0));
                INITCOMMONCONTROLSEX good{sizeof good, ICC_STANDARD_CLASSES}, wrong{sizeof good + 4, ICC_STANDARD_CLASSES};
                CHECK(refInitEx && refInitEx(&good) == ourInitEx(&good));
                CHECK(refInitEx && refInitEx(&wrong) == ourInitEx(&wrong));
                CHECK(refInitEx && refInitEx(nullptr) == ourInitEx(nullptr));
            }
        }
    }
    if (failures) { std::printf("COMCTL32 TEST FAIL checks=%d failures=%d\n", checks, failures); return 1; }
    std::printf("COMCTL32 TEST PASS checks=%d\n", checks);
    return 0;
}
