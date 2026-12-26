// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <windows.h>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <vector>

// comctl32 for guests whose windows are user32 records. The window subclassing
// API is real: a per-HWND chain of (procedure, id, reference data) entries behind
// one dispatcher installed as the window's procedure. Window handles never reach
// the host comctl32 or user32; every window operation goes through the record
// backend's exports, injected by the resolver (see dwmapi and imm32).
// No lock is held while calling out: the record backend runs window procedures
// under its own lock, so holding ours across a user32 call or a subclass
// procedure could deadlock against it.
namespace comctl32_core {
using IsWindowFn = BOOL (WINAPI*)(HWND);
using GetWindowLongFn = LONG_PTR (WINAPI*)(HWND, int);
using SetWindowLongFn = LONG_PTR (WINAPI*)(HWND, int, LONG_PTR);
using Wndproc = LRESULT (CALLBACK*)(HWND, UINT, WPARAM, LPARAM);
using CallWindowProcFn = LRESULT (WINAPI*)(Wndproc, HWND, UINT, WPARAM, LPARAM);
// SUBCLASSPROC and INITCOMMONCONTROLSEX are desktop headers' types; test.cpp checks these against them.
using SubclassProc = LRESULT (CALLBACK*)(HWND, UINT, WPARAM, LPARAM, UINT_PTR, DWORD_PTR);
struct InitCommonControlsExArgs { DWORD dwSize; DWORD dwICC; };
inline constexpr int gwlp_wndproc = -4;     // GWLP_WNDPROC
inline constexpr UINT wm_ncdestroy = 0x0082;  // WM_NCDESTROY
inline std::atomic<IsWindowFn> is_window{nullptr};
inline std::atomic<GetWindowLongFn> get_window_long{nullptr};
inline std::atomic<SetWindowLongFn> set_window_long{nullptr};
inline std::atomic<CallWindowProcFn> call_window_proc{nullptr};

struct Entry { SubclassProc proc; UINT_PTR id; DWORD_PTR ref; bool dead; };
struct Chain {
    Wndproc original = nullptr;
    std::vector<Entry> entries;   // oldest first; dispatch runs newest first
    unsigned busy = 0;            // dispatcher frames in flight, on any thread
    bool destroyed = false;       // WM_NCDESTROY seen
    bool restoring = false;       // one thread is restoring the original procedure
};
struct State {
    std::mutex mutex;
    std::map<HWND, std::shared_ptr<Chain>> chains;
};
inline State& state() { static State& s = *new State; return s; }
// What DefSubclassProc continues from: the entry now running for a window, on this thread.
struct Frame { HWND window; std::shared_ptr<Chain> chain; size_t index; };
inline std::vector<Frame>& frames() { thread_local std::vector<Frame> f; return f; }

inline bool valid_window(HWND window) {
    const auto valid = is_window.load();
    if (!valid) { SetLastError(ERROR_NOT_SUPPORTED); return false; }
    if (!window || !valid(window)) { SetLastError(ERROR_INVALID_WINDOW_HANDLE); return false; }
    return true;
}
inline Entry* find_live(Chain& chain, SubclassProc proc, UINT_PTR id) {
    for (auto& e : chain.entries) if (!e.dead && e.proc == proc && e.id == id) return &e;
    return nullptr;
}
// Caller holds the lock. When no frame is running, drops removed entries. A destroyed
// window's chain is erased immediately; an empty live chain stays installed as a
// pass-through chain until restore_if_unwrapped confirms the original procedure is back,
// so any raw SetWindowLongPtr wrapper above the dispatcher still forwards messages.
// Returns true when the caller should run restore_if_unwrapped outside the lock.
inline bool retire_if_idle(State& s, HWND window, const std::shared_ptr<Chain>& chain) {
    if (chain->busy) return false;
    for (size_t i = chain->entries.size(); i-- > 0;)
        if (chain->entries[i].dead) chain->entries.erase(chain->entries.begin() + static_cast<std::ptrdiff_t>(i));
    if (chain->destroyed) {
        auto it = s.chains.find(window);
        if (it != s.chains.end() && it->second == chain) s.chains.erase(it);
        return false;
    }
    if (!chain->entries.empty() || chain->restoring) return false;
    chain->restoring = true;
    return true;
}
inline LRESULT CALLBACK dispatcher(HWND window, UINT message, WPARAM wparam, LPARAM lparam);
inline void restore_if_unwrapped(State& s, HWND window, const std::shared_ptr<Chain>& chain) {
    const Wndproc original = chain->original;
    for (;;) {
        const auto get = get_window_long.load();
        const auto set = set_window_long.load();
        bool restored = false;
        // Only if nothing was subclassed over us since.
        if (get && set && get(window, gwlp_wndproc) == reinterpret_cast<LONG_PTR>(&dispatcher))
            restored = set(window, gwlp_wndproc, reinterpret_cast<LONG_PTR>(original)) != 0;
        {
            std::lock_guard<std::mutex> lock(s.mutex);
            if (!restored) {
                chain->restoring = false;
                return;
            }
            if (chain->destroyed) {
                chain->restoring = false;
                if (!chain->busy) {
                    auto it = s.chains.find(window);
                    if (it != s.chains.end() && it->second == chain) s.chains.erase(it);
                }
                return;
            }
            if (chain->entries.empty() && !chain->busy) {
                chain->restoring = false;
                auto it = s.chains.find(window);
                if (it != s.chains.end() && it->second == chain) s.chains.erase(it);
                return;
            }
        }
        // Another thread added an entry or entered the dispatcher while we restored original.
        if (get && set && get(window, gwlp_wndproc) == reinterpret_cast<LONG_PTR>(original))
            set(window, gwlp_wndproc, reinterpret_cast<LONG_PTR>(&dispatcher));
        std::lock_guard<std::mutex> lock(s.mutex);
        if (!chain->busy) {
            for (size_t i = chain->entries.size(); i-- > 0;)
                if (chain->entries[i].dead) chain->entries.erase(chain->entries.begin() + static_cast<std::ptrdiff_t>(i));
        }
        if (chain->destroyed && !chain->busy) {
            chain->restoring = false;
            auto it = s.chains.find(window);
            if (it != s.chains.end() && it->second == chain) s.chains.erase(it);
            return;
        }
        if (!chain->entries.empty() || chain->busy) {
            chain->restoring = false;
            return;
        }
    }
}
// Runs the next entry below `upper` (newest first, skipping removed ones), or the
// original procedure when none is left.
inline LRESULT call_below(const std::shared_ptr<Chain>& chain, HWND window, size_t upper,
                          UINT message, WPARAM wparam, LPARAM lparam) {
    Entry entry{};
    Wndproc original = nullptr;
    size_t index = upper;
    bool found = false;
    {
        std::lock_guard<std::mutex> lock(state().mutex);
        original = chain->original;
        while (index > 0) {
            --index;
            if (!chain->entries[index].dead) { entry = chain->entries[index]; found = true; break; }
        }
    }
    if (!found) {
        const auto call = call_window_proc.load();
        return call ? call(original, window, message, wparam, lparam) : 0;
    }
    struct Pop { ~Pop() { frames().pop_back(); } };
    frames().push_back({window, chain, index});
    Pop pop;
    return entry.proc(window, message, wparam, lparam, entry.id, entry.ref);
}
inline LRESULT CALLBACK dispatcher(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    State& s = state();
    std::shared_ptr<Chain> chain;
    size_t top = 0;
    {
        std::lock_guard<std::mutex> lock(s.mutex);
        auto it = s.chains.find(window);
        if (it == s.chains.end()) return 0;
        chain = it->second;
        ++chain->busy;
        top = chain->entries.size();   // entries added while this message runs do not see it
    }
    struct Leave {
        State& s; HWND window; UINT message; std::shared_ptr<Chain>& chain;
        ~Leave() {
            bool restore = false;
            {
                std::lock_guard<std::mutex> lock(s.mutex);
                --chain->busy;
                if (message == wm_ncdestroy) chain->destroyed = true;
                // A dying window keeps no procedure to restore.
                restore = retire_if_idle(s, window, chain);
            }
            if (restore) restore_if_unwrapped(s, window, chain);
        }
    } leave{s, window, message, chain};
    return call_below(chain, window, top, message, wparam, lparam);
}

// Names and ordinals are comctl32's exports (comctl32.spec).
inline BOOL WINAPI set_window_subclass(HWND window, SubclassProc proc, UINT_PTR id, DWORD_PTR ref) {
    if (!proc) { SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
    if (!valid_window(window)) return FALSE;
    const auto get = get_window_long.load();
    const auto set = set_window_long.load();
    if (!get || !set) { SetLastError(ERROR_NOT_SUPPORTED); return FALSE; }
    State& s = state();
    // Add to the window's chain, or update the entry with the same procedure and id in place.
    auto add = [&](const std::shared_ptr<Chain>& chain) {
        if (Entry* e = find_live(*chain, proc, id)) e->ref = ref;
        else chain->entries.push_back({proc, id, ref, false});
    };
    for (int attempt = 0; attempt < 2; ++attempt) {
        {
            std::lock_guard<std::mutex> lock(s.mutex);
            auto it = s.chains.find(window);
            if (it != s.chains.end() && it->second->destroyed) { s.chains.erase(it); it = s.chains.end(); }
            if (it != s.chains.end()) { add(it->second); return TRUE; }
        }
        const LONG_PTR current = get(window, gwlp_wndproc);
        if (!current) { if (!GetLastError()) SetLastError(ERROR_INVALID_WINDOW_HANDLE); return FALSE; }
        if (current == reinterpret_cast<LONG_PTR>(&dispatcher)) continue;   // another thread just installed it
        auto chain = std::make_shared<Chain>();
        chain->original = reinterpret_cast<Wndproc>(current);
        {
            std::lock_guard<std::mutex> lock(s.mutex);
            auto it = s.chains.find(window);
            if (it != s.chains.end() && !it->second->destroyed) { add(it->second); return TRUE; }
            add(chain);
            s.chains[window] = chain;
        }
        if (!set(window, gwlp_wndproc, reinterpret_cast<LONG_PTR>(&dispatcher))) {
            std::lock_guard<std::mutex> lock(s.mutex);
            for (size_t i = chain->entries.size(); i-- > 0;) {
                if (chain->entries[i].proc == proc && chain->entries[i].id == id) {
                    chain->entries.erase(chain->entries.begin() + static_cast<std::ptrdiff_t>(i));
                    break;
                }
            }
            auto it = s.chains.find(window);
            if (it != s.chains.end() && it->second == chain && chain->entries.empty() && !chain->busy) s.chains.erase(it);
            return FALSE;
        }
        return TRUE;
    }
    SetLastError(ERROR_INVALID_STATE);
    return FALSE;
}
inline BOOL WINAPI get_window_subclass(HWND window, SubclassProc proc, UINT_PTR id, DWORD_PTR* ref) {
    if (!valid_window(window)) return FALSE;
    std::lock_guard<std::mutex> lock(state().mutex);
    auto it = state().chains.find(window);
    Entry* e = it == state().chains.end() || !proc ? nullptr : find_live(*it->second, proc, id);
    if (!e) return FALSE;
    if (ref) *ref = e->ref;
    return TRUE;
}
inline BOOL WINAPI remove_window_subclass(HWND window, SubclassProc proc, UINT_PTR id) {
    if (!valid_window(window)) return FALSE;
    State& s = state();
    bool restore = false;
    std::shared_ptr<Chain> chain;
    {
        std::lock_guard<std::mutex> lock(s.mutex);
        auto it = s.chains.find(window);
        Entry* e = it == s.chains.end() || !proc ? nullptr : find_live(*it->second, proc, id);
        if (!e) return FALSE;
        // A running dispatch may still need the entry's slot, so it is only marked;
        // the last frame to leave sweeps it (and restores the procedure) instead.
        e->dead = true;
        chain = it->second;
        restore = retire_if_idle(s, window, chain);
    }
    if (restore) restore_if_unwrapped(s, window, chain);
    return TRUE;
}
// Continues the message from the entry now running for this window on this thread. Outside a
// dispatched message there is no position in the chain to continue from.
inline LRESULT WINAPI def_subclass_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    std::shared_ptr<Chain> chain;
    size_t index = 0;
    auto& stack = frames();
    for (size_t i = stack.size(); i-- > 0;)
        if (stack[i].window == window) { chain = stack[i].chain; index = stack[i].index; break; }
    if (!chain) return 0;
    return call_below(chain, window, index, message, wparam, lparam);
}
inline void WINAPI init_common_controls() {}
inline BOOL WINAPI init_common_controls_ex(const InitCommonControlsExArgs* init) {
    if (!init || init->dwSize != sizeof(InitCommonControlsExArgs)) { SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
    return TRUE;
}
// TaskDialogIndirect(const TASKDIALOGCONFIG*, int* button, int* radio, BOOL* verification)
// returns an HRESULT. A null config or a cbSize other than sizeof(TASKDIALOGCONFIG) (the
// packed x64 layout, which test.cpp asserts) is E_INVALIDARG, as in Wine 10. No dialog
// window can be shown for record windows, so a valid request refuses with E_NOTIMPL,
// callers' usual cue to fall back to a message box, and no output is written (Wine shows
// a real dialog).
inline constexpr UINT task_dialog_config_size = 160;
inline HRESULT WINAPI task_dialog_indirect(const void* config, int*, int*, BOOL*) {
    if (!config || *static_cast<const UINT*>(config) != task_dialog_config_size) return E_INVALIDARG;
    return E_NOTIMPL;
}
inline uintptr_t resolve(const char* dll, const char* name, WORD ordinal, IsWindowFn valid = nullptr,
                         GetWindowLongFn get = nullptr, SetWindowLongFn set = nullptr, CallWindowProcFn call = nullptr) {
    if (!dll || _stricmp(dll, "comctl32.dll")) return 0;
    if (valid) is_window = valid;
    if (get) get_window_long = get;
    if (set) set_window_long = set;
    if (call) call_window_proc = call;
    struct Export { const char* name; WORD ordinal; uintptr_t address; };
    const Export exports[] = {
        {"InitCommonControls", 17, reinterpret_cast<uintptr_t>(&init_common_controls)},
        {"InitCommonControlsEx", 0, reinterpret_cast<uintptr_t>(&init_common_controls_ex)},
        {"TaskDialogIndirect", 345, reinterpret_cast<uintptr_t>(&task_dialog_indirect)},
        {"SetWindowSubclass", 410, reinterpret_cast<uintptr_t>(&set_window_subclass)},
        {"GetWindowSubclass", 411, reinterpret_cast<uintptr_t>(&get_window_subclass)},
        {"RemoveWindowSubclass", 412, reinterpret_cast<uintptr_t>(&remove_window_subclass)},
        {"DefSubclassProc", 413, reinterpret_cast<uintptr_t>(&def_subclass_proc)},
    };
    for (const auto& e : exports) {
        if (name ? !strcmp(name, e.name) : (ordinal && ordinal == e.ordinal)) return e.address;
    }
    return 0;
}
}
