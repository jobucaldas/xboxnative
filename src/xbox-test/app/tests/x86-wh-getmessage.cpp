// SPDX-License-Identifier: GPL-3.0-or-later
// Focused guest route test for thread-local WH_GETMESSAGE hooks (SetWindowsHookExW/A, UnhookWindowsHookEx, CallNextHookEx):
// install and unhook, dispatch from GetMessage/PeekMessage with real guest hook procedures, the CallNextHookEx chain,
// unhooking from inside a hook, the recursion guard, the hook cap, and the requests that must keep failing closed.
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <set>
#include <vector>
#include "../host/x86/x86_guest.h"
using namespace x86;

static int checks, failures;
#define CHECK(value) do { ++checks; if (!(value)) { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #value); } } while (0)

constexpr uint32_t kTid = 0x1234, kCode = 0x10000, kData = 0x18000, kMsg = kData + 0x300, kNestedMsg = kData + 0x200;
constexpr uint32_t kCount = kData, kLog = kData + 4;
constexpr uint32_t record(uint32_t id) { return kData + 0x100 + id * 16; }  // code, wParam, lParam, CallNextHookEx result
constexpr uint32_t proc_at(uint32_t id) { return kCode + id * 0x100; }

struct Emit {
    std::vector<uint8_t> b;
    void bytes(std::initializer_list<uint8_t> v) { b.insert(b.end(), v); }
    void u32(uint32_t v) { for (int i = 0; i < 4; ++i) b.push_back(uint8_t(v >> (8 * i))); }
    void store_eax(uint32_t address) { bytes({0xA3}); u32(address); }
    void call_thunk(uint32_t thunk) { bytes({0xB8}); u32(thunk); bytes({0xFF, 0xD0}); }
};

enum class Act { Return, Next, UnhookThenNext, NestedPeek };

int main() {
    set_steam_client_registry(1, "steamclient.dll");  // read by Guest at construction
    Memory mem; mem.map(0x1000, 0x30000, PROT_R | PROT_W | PROT_X); mem.map(TEB_ADDR, 0x1000, PROT_R | PROT_W);
    ThunkTable table; Host host; Registry reg; Guest guest(mem, host, reg); guest.cur_teb = 0x1000; guest.register_all();
    Cpu cpu(mem, table); cpu.reg[ESP] = 0x2f000; cpu.fs_base = 0x1000; cpu.dbt_enabled = false;  // hook code is rewritten between cases
    mem.w32(cpu.fs_base + 0x24, kTid);
    auto route = [&](const char* name) -> const Thunk* {
        auto it = reg.map.find({"user32.dll", Registry::key_sym(name)}); CHECK(it != reg.map.end());
        return it == reg.map.end() ? nullptr : &it->second;
    };
    auto call = [&](const char* name, std::initializer_list<uint32_t> args) -> uint32_t {
        const auto* entry = route(name); if (!entry) return 0xdeadbeefu;
        CHECK(entry->argc == args.size());
        unsigned index = 0; for (uint32_t value : args) mem.w32(cpu.reg[ESP] + 4 + 4 * index++, value);
        mem.w32(cpu.fs_base + 0x34, 0);
        return entry->fn(cpu);
    };
    auto error = [&]() { return mem.r32(cpu.fs_base + 0x34); };
    auto thunk_for = [&](const char* name) { const auto* entry = route(name); CHECK(entry); return entry ? table.add(*entry) : 0u; };  // a guest-callable address for the route
    const uint32_t next_thunk = thunk_for("CallNextHookEx"), unhook_thunk = thunk_for("UnhookWindowsHookEx"), peek_thunk = thunk_for("PeekMessageW");

    // A stdcall HOOKPROC(code, wParam, lParam) that logs its id and arguments, then acts. `ret` is its own return value
    // unless it calls CallNextHookEx, whose result it keeps in the record and returns. `victim` is the HHOOK UnhookThenNext removes.
    auto write_hook = [&](uint32_t id, Act act, uint32_t ret, uint32_t victim = 0) {
        Emit e; const uint32_t rec = record(id);
        e.bytes({0x8B, 0x44, 0x24, 0x04}); e.store_eax(rec);
        e.bytes({0x8B, 0x44, 0x24, 0x08}); e.store_eax(rec + 4);
        e.bytes({0x8B, 0x44, 0x24, 0x0C}); e.store_eax(rec + 8);
        e.bytes({0x8B, 0x0D}); e.u32(kCount);                     // mov ecx,[count]
        e.bytes({0xC7, 0x04, 0x8D}); e.u32(kLog); e.u32(id);      // mov [log+ecx*4],id
        e.bytes({0x41, 0x89, 0x0D}); e.u32(kCount);               // inc ecx; mov [count],ecx
        if (act == Act::UnhookThenNext) { e.bytes({0x68}); e.u32(victim); e.call_thunk(unhook_thunk); }
        if (act == Act::NestedPeek) {  // PeekMessageW(nested, 0, 0, 0, PM_REMOVE)
            e.bytes({0x6A, 0x01, 0x6A, 0x00, 0x6A, 0x00, 0x6A, 0x00, 0x68}); e.u32(kNestedMsg); e.call_thunk(peek_thunk);
        }
        if (act == Act::Next || act == Act::UnhookThenNext) {
            for (int i = 0; i < 3; ++i) e.bytes({0x8B, 0x44, 0x24, 0x0C, 0x50});  // push lParam, wParam, nCode again
            e.bytes({0x6A, 0x00}); e.call_thunk(next_thunk); e.store_eax(rec + 12);
        } else { e.bytes({0xB8}); e.u32(ret); }
        e.bytes({0xC2, 0x0C, 0x00});
        mem.write_bytes(proc_at(id), e.b.data(), uint32_t(e.b.size()));
    };
    auto reset = [&]() {
        mem.w32(kCount, 0);
        for (uint32_t id = 0; id < 8; ++id) for (uint32_t i = 0; i < 4; ++i) mem.w32(record(id) + 4 * i, 0xffffffffu);
    };
    auto log = [&]() { std::vector<uint32_t> ids; for (uint32_t i = 0; i < mem.r32(kCount); ++i) ids.push_back(mem.r32(kLog + 4 * i)); return ids; };
    auto post = [&](uint32_t message, uint32_t wp, uint32_t lp) { guest.host.thread_messages[kTid].push_back({kTid, message, wp, lp, 7}); };
    auto clear_hooks = [&]() {
        std::vector<uint32_t> handles; for (const auto& hook : guest.host.msg_hooks) handles.push_back(hook.handle);
        for (uint32_t handle : handles) CHECK(call("UnhookWindowsHookEx", {handle}) == 1);
        CHECK(guest.host.msg_hooks.empty()); guest.host.thread_messages.clear(); reset();
    };
    const auto ids = [](std::initializer_list<uint32_t> v) { return std::vector<uint32_t>(v); };
    reset();

    // Install and unhook: unique non-zero handles; hMod is ignored for a hook on the calling thread.
    {
        const uint32_t a = call("SetWindowsHookExW", {3, proc_at(1), 0, kTid}), b = call("SetWindowsHookExW", {3, proc_at(2), 0x400000, kTid});
        const uint32_t c = call("SetWindowsHookExA", {3, proc_at(3), 0, kTid});
        CHECK(a && b && c && a != b && a != c && b != c && guest.host.msg_hooks.size() == 3);
        CHECK(call("UnhookWindowsHookEx", {b}) == 1 && guest.host.msg_hooks.size() == 2);
        CHECK(call("UnhookWindowsHookEx", {b}) == 0 && error() == 1404);  // already gone
        CHECK(call("UnhookWindowsHookEx", {0}) == 0 && error() == 1404);
        clear_hooks();
    }

    // Dispatch: GetMessage hands out a message, the newest hook runs first and CallNextHookEx reaches the older one
    // with the same arguments; the hook receives PM_REMOVE and a pointer to the MSG the guest also gets.
    {
        write_hook(1, Act::Return, 0x55); write_hook(2, Act::Next, 0);
        const uint32_t older = call("SetWindowsHookExW", {3, proc_at(1), 0, kTid}), newer = call("SetWindowsHookExA", {3, proc_at(2), 0, kTid});
        CHECK(older && newer);
        post(0x401, 7, 9);
        CHECK(call("GetMessageW", {kMsg, 0, 0, 0}) == 1);
        CHECK(log() == ids({2, 1}));
        for (uint32_t id : {1u, 2u}) CHECK(mem.r32(record(id)) == 0 && mem.r32(record(id) + 4) == 1 && mem.r32(record(id) + 8) == kMsg);
        CHECK(mem.r32(record(2) + 12) == 0x55);  // CallNextHookEx returns the older hook's result
        CHECK(mem.r32(kMsg + 4) == 0x401 && mem.r32(kMsg + 8) == 7 && mem.r32(kMsg + 12) == 9);
        // PeekMessage(PM_NOREMOVE) reports PM_NOREMOVE and leaves the message queued; PM_REMOVE takes it.
        reset(); post(0x402, 1, 2);
        CHECK(call("PeekMessageA", {kMsg, 0, 0, 0, 0}) == 1 && log() == ids({2, 1}) && mem.r32(record(2) + 4) == 0 && guest.host.thread_messages[kTid].size() == 1);
        reset();
        CHECK(call("PeekMessageW", {kMsg, 0, 0, 0, 1}) == 1 && log() == ids({2, 1}) && mem.r32(record(2) + 4) == 1 && guest.host.thread_messages[kTid].empty());
        // No message, no hook call.
        reset();
        CHECK(call("PeekMessageW", {kMsg, 0, 0, 0, 1}) == 0 && call("GetMessageA", {kMsg, 0, 0, 0}) == 0 && log().empty());
        // A hook that does not call CallNextHookEx ends the chain.
        write_hook(2, Act::Return, 0); post(0x403, 0, 0);
        CHECK(call("GetMessageW", {kMsg, 0, 0, 0}) == 1 && log() == ids({2}));
        // Outside a hook, CallNextHookEx has nothing to call.
        CHECK(call("CallNextHookEx", {older, 0, 0, 0}) == 0);
        // Another thread's messages do not run this thread's hooks.
        reset(); mem.w32(cpu.fs_base + 0x24, 0x5678); guest.host.thread_messages[0x5678].push_back({0x5678, 0x404, 0, 0, 7});
        CHECK(call("GetMessageW", {kMsg, 0, 0, 0}) == 1 && log().empty());
        mem.w32(cpu.fs_base + 0x24, kTid);
        clear_hooks();
        post(0x405, 0, 0); CHECK(call("GetMessageW", {kMsg, 0, 0, 0}) == 1 && log().empty());  // unhooked: nothing runs
    }

    // Unhooking inside a callback: the hook removes an older one before calling next, which is skipped; the chain
    // ends cleanly and the next message sees only the hooks that remain.
    {
        write_hook(1, Act::Return, 0x11); write_hook(2, Act::Return, 0x22);
        const uint32_t h1 = call("SetWindowsHookExW", {3, proc_at(1), 0, kTid}), h2 = call("SetWindowsHookExW", {3, proc_at(2), 0, kTid});
        const uint32_t h3 = call("SetWindowsHookExW", {3, proc_at(3), 0, kTid});
        write_hook(3, Act::UnhookThenNext, 0, h2);  // newest removes the middle hook
        post(0x401, 0, 0);
        CHECK(call("GetMessageW", {kMsg, 0, 0, 0}) == 1 && log() == ids({3, 1}) && mem.r32(record(3) + 12) == 0x11);
        CHECK(guest.host.msg_hooks.size() == 2 && call("UnhookWindowsHookEx", {h2}) == 0 && error() == 1404);
        // A hook may remove itself and still call next.
        reset(); write_hook(3, Act::UnhookThenNext, 0, h3); post(0x402, 0, 0);
        CHECK(call("GetMessageW", {kMsg, 0, 0, 0}) == 1 && log() == ids({3, 1}) && guest.host.msg_hooks.size() == 1);
        reset(); post(0x403, 0, 0);
        CHECK(call("GetMessageW", {kMsg, 0, 0, 0}) == 1 && log() == ids({1}));
        (void)h1; clear_hooks();
    }

    // Recursion guard: a message fetched from inside a hook is not hooked again, and the hook still runs afterwards.
    {
        write_hook(1, Act::NestedPeek, 0);
        CHECK(call("SetWindowsHookExW", {3, proc_at(1), 0, kTid}) != 0);
        post(0x401, 0, 0); post(0x402, 0, 0);
        CHECK(call("GetMessageW", {kMsg, 0, 0, 0}) == 1 && log() == ids({1}) && guest.host.thread_messages[kTid].empty() && mem.r32(kNestedMsg + 4) == 0x402);
        reset(); post(0x403, 0, 0);
        CHECK(call("PeekMessageW", {kMsg, 0, 0, 0, 1}) == 1 && log() == ids({1}));  // the guard was released
        clear_hooks();
    }

    // The cap: 64 live hooks with unique handles; the next install fails with ERROR_NOT_ENOUGH_MEMORY until one is removed.
    {
        std::set<uint32_t> handles;
        for (int i = 0; i < 64; ++i) handles.insert(call(i & 1 ? "SetWindowsHookExA" : "SetWindowsHookExW", {3, proc_at(1), 0, kTid}));
        CHECK(handles.size() == 64 && !handles.count(0));
        CHECK(call("SetWindowsHookExW", {3, proc_at(1), 0, kTid}) == 0 && error() == 8);
        CHECK(call("SetWindowsHookExA", {3, proc_at(1), 0, kTid}) == 0 && error() == 8);
        CHECK(call("UnhookWindowsHookEx", {*handles.begin()}) == 1);
        const uint32_t again = call("SetWindowsHookExW", {3, proc_at(1), 0, kTid});
        CHECK(again != 0 && guest.host.msg_hooks.size() == 64);
        clear_hooks();
    }

    // Everything else keeps failing closed and installs nothing.
    {
        const uint32_t ok = proc_at(1);
        CHECK(call("SetWindowsHookExW", {3, ok, 0, 0}) == 0 && error() == 50);          // global hook
        CHECK(call("SetWindowsHookExA", {3, ok, 0x400000, 0}) == 0 && error() == 120);
        CHECK(call("SetWindowsHookExW", {3, ok, 0, 0x9999}) == 0 && error() == 50);     // another thread
        CHECK(call("SetWindowsHookExA", {3, ok, 0, 0x9999}) == 0 && error() == 120);
        for (uint32_t kind : {uint32_t(-1), 0u, 1u, 2u, 4u, 5u, 6u, 7u, 8u, 9u, 10u, 11u, 12u, 13u, 14u}) {
            CHECK(call("SetWindowsHookExW", {kind, ok, 0, kTid}) == 0 && error() == 50);
            CHECK(call("SetWindowsHookExA", {kind, ok, 0, kTid}) == 0 && error() == 120);
        }
        CHECK(call("SetWindowsHookExW", {99, ok, 0, kTid}) == 0 && error() == 1426);
        CHECK(call("SetWindowsHookExW", {3, 0, 0, kTid}) == 0 && error() == 1427);       // no procedure
        CHECK(call("SetWindowsHookExA", {3, 0, 0, kTid}) == 0 && error() == 1427);
        CHECK(call("SetWindowsHookExW", {3, 0x50, 0, kTid}) == 0 && error() == 1427);    // not mapped
        CHECK(call("SetWindowsHookExW", {3, TEB_ADDR, 0, kTid}) == 0 && error() == 1427);  // mapped but not executable
        CHECK(guest.host.msg_hooks.empty());
    }

    std::printf("x86-wh-getmessage: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
