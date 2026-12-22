// SPDX-License-Identifier: GPL-3.0-or-later
// Focused contract test for the Wave 5C user32 tail routes (84 exports): registration against Guest::register_all(),
// then every export through the registry with its Win32 result and last error. The host is a recording fake: native
// windows are plain numbers and the window record layer answers from small tables.
#include <array>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <map>
#include <set>
#include <string>
#include <vector>
#include "../host/x86/x86_u32_tail.h"
using namespace x86;

static int checks, failures;
#define CHECK(value) do { ++checks; if (!(value)) { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #value); } } while (0)

struct Expected { const char* name; unsigned argc; };
// Independent copy of the export list and stdcall slot counts (i386 user32 prototypes), checked against the header table.
static const Expected expected[] = {
    {"ActivateKeyboardLayout", 2}, {"AppendMenuW", 4}, {"ChangeDisplaySettingsExW", 5}, {"ChangeDisplaySettingsW", 2}, {"CharToOemA", 2},
    {"CharToOemBuffW", 3}, {"CloseClipboard", 0}, {"CreateCursor", 7}, {"CreateDialogIndirectParamW", 5}, {"CreateDialogParamW", 5},
    {"CreateIcon", 7}, {"CreatePopupMenu", 0}, {"DeleteMenu", 3}, {"DestroyCursor", 1}, {"DrawMenuBar", 1}, {"DrawTextExW", 6}, {"DrawTextW", 5},
    {"EmptyClipboard", 0}, {"EnumDisplayDevicesA", 4}, {"FindWindowW", 2}, {"GetAncestor", 2}, {"GetCapture", 0}, {"GetClassLongA", 2},
    {"GetClassNameW", 3}, {"GetClipboardData", 1}, {"GetDlgItemTextW", 4}, {"GetGUIThreadInfo", 2}, {"GetIconInfo", 2}, {"GetKeyboardLayout", 1},
    {"GetKeyboardLayoutNameA", 1}, {"GetLastInputInfo", 1}, {"GetMenuCheckMarkDimensions", 0}, {"GetMenuItemCount", 1}, {"GetMenuItemID", 2},
    {"GetMessageExtraInfo", 0}, {"GetMessagePos", 0}, {"GetMessageTime", 0}, {"GetNextDlgTabItem", 3}, {"GetSysColorBrush", 1}, {"GetWindowDC", 1},
    {"GetWindowPlacement", 2}, {"GrayStringW", 9}, {"InflateRect", 3}, {"InsertMenuW", 5}, {"InternalGetWindowText", 3}, {"IntersectRect", 3},
    {"IsChild", 2}, {"IsDialogMessageW", 2}, {"IsRectEmpty", 1}, {"IsWindowUnicode", 1}, {"IsZoomed", 1}, {"LoadBitmapW", 2}, {"LoadImageW", 6},
    {"LoadKeyboardLayoutA", 2}, {"LoadMenuW", 2}, {"MapVirtualKeyExA", 3}, {"MessageBeep", 1}, {"ModifyMenuW", 5}, {"OemToCharA", 2},
    {"OemToCharBuffA", 3}, {"OpenClipboard", 1}, {"RealChildWindowFromPoint", 3}, {"RedrawWindow", 4}, {"RemoveMenu", 3}, {"SendDlgItemMessageW", 5},
    {"SendMessageTimeoutW", 7}, {"SetClassLongW", 3}, {"SetClipboardData", 2}, {"SetDlgItemTextW", 3}, {"SetMenuItemBitmaps", 5},
    {"SetProcessDPIAware", 0}, {"SetWindowsHookExA", 4}, {"ShowScrollBar", 3}, {"SystemParametersInfoA", 4}, {"TabbedTextOutW", 8}, {"ToAscii", 5},
    {"ToAsciiEx", 6}, {"ToUnicodeEx", 7}, {"TrackPopupMenu", 7}, {"UnionRect", 3}, {"UnloadKeyboardLayout", 1}, {"ValidateRect", 2},
    {"WinHelpW", 4}, {"WindowFromDC", 1}};

struct Seen { std::string name; std::array<uintptr_t, 8> args; std::vector<uint8_t> input; };

int main() {
    Memory mem; mem.map(0x1000, 0x30000, PROT_R | PROT_W | PROT_X); mem.map(TEB_ADDR, 0x1000, PROT_R | PROT_W);
    ThunkTable table; Host host; Registry reg; Guest guest(mem, host, reg); guest.cur_teb = 0x1000;
    host.tick_count = [] { return uint64_t(123456); };
    host.system_metrics = [](int index, int& value) { switch (index) { case 0: value = 1280; return true; case 1: value = 720; return true; case 71: value = 13; return true; case 72: value = 14; return true; default: return false; } };
    host.get_dc = [](uintptr_t) -> uintptr_t { return 0x5678u; };
    host.release_dc = [](uintptr_t, uintptr_t dc) { return dc == 0x5678u; };
    // Native window tables behind the recording window_call.
    std::map<uintptr_t, uintptr_t> parent; std::map<uintptr_t, uint32_t> style; std::map<uintptr_t, int32_t> ctl_id; std::map<uintptr_t, std::u16string> text;
    std::vector<Seen> seen; bool message_info = true;
    host.window_call = [&](Host::WindowCall& q) {
        Seen s{q.name, {}, q.input}; for (size_t i = 0; i < 8; ++i) s.args[i] = q.args[i]; seen.push_back(s);
        q.supported = true; q.result = 0; const uintptr_t n = q.args[0];
        if (q.name == "GetParent") q.result = parent[n];
        else if (q.name == "GetDesktopWindow") q.result = 0x2001;
        else if (q.name == "GetWindowLongW") { const int32_t index = int32_t(q.args[1]); q.result = index == -16 ? style[n] : index == -12 ? uintptr_t(uint32_t(ctl_id[n])) : 0; }
        else if (q.name == "GetWindowRect") { const int32_t r[4] = {10, 20, 110, 220}; q.output.resize(16); std::memcpy(q.output.data(), r, 16); q.result = 1; }
        else if (q.name == "GetCapture") q.result = 0x2003;
        else if (q.name == "GetActiveWindow") q.result = 0x2002;
        else if (q.name == "GetFocus") q.result = 0x2004;
        else if (q.name == "RedrawWindow" || q.name == "ValidateRect" || q.name == "ShowScrollBar" || q.name == "SetFocus" || q.name == "PostMessageW" || q.name == "MessageBeep") q.result = 1;
        else if (q.name == "RealChildWindowFromPoint") q.result = 0x2004;
        else if (q.name == "GetMessagePos") { if (message_info) q.result = 0x00640032u; else q.supported = false; }
        else if (q.name == "GetMessageTime") { if (message_info) q.result = 777; else q.supported = false; }
        else if (q.name == "GetMessageExtraInfo") { if (message_info) q.result = 55; else q.supported = false; }
        else if (q.name == "GetCursorPos") { const int32_t xy[2] = {10, 20}; q.output.resize(8); std::memcpy(q.output.data(), xy, 8); q.result = 1; }
        else if (q.name == "SetWindowTextW") { std::u16string t; for (size_t i = 0; i + 1 < q.input.size(); i += 2) { const char16_t ch = char16_t(q.input[i] | (q.input[i + 1] << 8)); if (!ch) break; t.push_back(ch); } text[n] = t; q.result = 1; }
        else if (q.name == "GetWindowTextW") {
            const std::u16string& t = text[n]; q.result = t.size(); std::memcpy(q.output.data(), t.data(), std::min(q.output.size(), t.size() * 2));
        } else q.supported = false;
    };
    // Guest code: WndProc(hwnd, msg, wp, lp) = wp + lp; GrayProc(hdc, lparam, count) = lparam.
    const uint8_t wndproc[] = {0x8B, 0x44, 0x24, 0x0C, 0x03, 0x44, 0x24, 0x10, 0xC2, 0x10, 0x00}, grayproc[] = {0x8B, 0x44, 0x24, 0x08, 0xC2, 0x0C, 0x00};
    mem.write_bytes(0x20000, wndproc, sizeof wndproc); mem.write_bytes(0x20100, grayproc, sizeof grayproc);
    mem.w32(0x1024, 1234);  // the guest thread id (TEB +0x24)

    guest.register_all();
    std::set<std::pair<std::string, std::string>> before; for (const auto& kv : reg.map) before.insert(kv.first);
    register_u32_tail(guest);

    Cpu cpu(mem, table); cpu.reg[ESP] = 0x2f000; cpu.fs_base = 0x1000;
    std::set<std::string> called;
    auto call = [&](const char* name, std::initializer_list<uint32_t> args) -> uint32_t {
        auto it = reg.map.find({"user32.dll", Registry::key_sym(name)}); CHECK(it != reg.map.end());
        if (it == reg.map.end()) return 0xdeadbeefu;
        CHECK(it->second.argc == args.size()); called.insert(name);
        unsigned index = 0; for (uint32_t v : args) mem.w32(cpu.reg[ESP] + 4 + 4 * index++, v);
        mem.w32(cpu.fs_base + 0x34, 0); return it->second.fn(cpu);
    };
    auto gcall = [&](const char* dll, const char* name, std::initializer_list<uint32_t> args) -> uint32_t {
        auto it = reg.map.find({dll, Registry::key_sym(name)}); CHECK(it != reg.map.end());
        if (it == reg.map.end()) return 0xdeadbeefu;
        unsigned index = 0; for (uint32_t v : args) mem.w32(cpu.reg[ESP] + 4 + 4 * index++, v);
        return it->second.fn(cpu);
    };
    auto error = [&]() { return mem.r32(cpu.fs_base + 0x34); };
    auto W = [&](const char16_t* s) { return guest.put_wstr(s); };
    auto A = [&](const char* s) { return guest.put_str(s); };
    auto wide_at = [&](uint32_t p) { return guest.wstr(p); };
    const uint32_t B1 = 0x10000, B2 = 0x10400, B3 = 0x10800;  // scratch guest buffers

    // ---- registration: 84 new, stdcall, none shadowing what register_all serves ----
    {
        const auto& table_routes = u32_tail::routes();
        CHECK(table_routes.size() == 84 && sizeof(expected) / sizeof(expected[0]) == 84);
        std::set<std::string> names;
        for (const Expected& e : expected) {
            names.insert(e.name);
            auto key = std::make_pair(std::string("user32.dll"), Registry::key_sym(e.name));
            CHECK(!before.count(key));  // not registered by register_all, so nothing is shadowed
            auto it = reg.map.find(key); CHECK(it != reg.map.end());
            if (it != reg.map.end()) CHECK(it->second.conv == Conv::Stdcall && it->second.argc == e.argc && it->second.dll == "user32.dll" && it->second.name == e.name);
        }
        CHECK(names.size() == 84 && reg.map.size() == before.size() + 84);
        for (const auto& key : before) CHECK(reg.map.count(key));  // every earlier route is still there
        std::set<std::string> from_header; for (const auto& r : table_routes) from_header.insert(r.name);
        CHECK(from_header == names);
        for (const auto& r : table_routes) for (const Expected& e : expected) if (!std::strcmp(e.name, r.name)) CHECK(e.argc == r.argc);
    }

    // ---- window fixture ----
    const uint32_t DESK = 0xD0000001u, MAIN = 0xD0000002u, DLG = 0xD0000003u, EDIT = 0xD0000004u, BTN = 0xD0000005u, STAT = 0xD0000006u,
        GRAND = 0xD0000007u, ZOOM = 0xD0000008u, ICON = 0xD0000009u, POPUP = 0xD000000Au;
    auto add_window = [&](uint32_t token, uintptr_t native, const char16_t* cls, const char16_t* title, bool child, uint32_t owner, uintptr_t parent_native, uint32_t wstyle, int32_t id) {
        host.window_handles[token] = native; host.window_meta[token] = {cls, title, child, owner, 0}; parent[native] = parent_native; style[native] = wstyle; ctl_id[native] = id;
    };
    const uint32_t kVisible = 0x10000000u, kTab = 0x10000u, kChild = 0x40000000u;
    add_window(DESK, 0x2001, u"#32769", u"", false, 0, 0, kVisible, 0);
    add_window(MAIN, 0x2002, u"MainWnd", u"Main Window", false, 0, 0, kVisible, 0);
    add_window(DLG, 0x2003, u"DlgClass", u"Dialog", false, 0, 0, kVisible, 0);
    add_window(EDIT, 0x2004, u"Edit", u"edit text", true, 0, 0x2003, kChild | kVisible | kTab, 100);
    add_window(BTN, 0x2005, u"Button", u"OK", true, 0, 0x2003, kChild | kVisible | kTab, 1);
    add_window(STAT, 0x2006, u"Static", u"label", true, 0, 0x2003, kChild | kVisible, 200);
    add_window(GRAND, 0x2007, u"Static", u"nested", true, 0, 0x2004, kChild | kVisible, 300);
    add_window(ZOOM, 0x2008, u"MainWnd", u"Zoomed", false, 0, 0, kVisible | 0x01000000u, 0);
    add_window(ICON, 0x2009, u"MainWnd", u"Iconic", false, 0, 0, kVisible | 0x20000000u, 0);
    add_window(POPUP, 0x200A, u"PopupWnd", u"Popup", false, MAIN, 0, kVisible, 0);
    host.window_class_atoms[0xC001] = u"MainWnd"; host.window_class_procs[u"MainWnd"] = 0x20000; host.window_procs[MAIN] = 0x20000; host.window_procs[DLG] = 0x20000; host.window_procs[EDIT] = 0x20000;

    // ---- rect geometry ----
    {
        const uint32_t a = B1, b = B1 + 16, d = B1 + 32;
        auto set = [&](uint32_t p, int32_t l, int32_t t, int32_t r, int32_t bt) { mem.w32(p, uint32_t(l)); mem.w32(p + 4, uint32_t(t)); mem.w32(p + 8, uint32_t(r)); mem.w32(p + 12, uint32_t(bt)); };
        auto get = [&](uint32_t p, int i) { return int32_t(mem.r32(p + uint32_t(i) * 4)); };
        set(a, 10, 20, 50, 60);
        CHECK(call("InflateRect", {a, 5, 3}) == 1 && get(a, 0) == 5 && get(a, 1) == 17 && get(a, 2) == 55 && get(a, 3) == 63);
        CHECK(call("InflateRect", {a, uint32_t(-5), uint32_t(-3)}) == 1 && get(a, 0) == 10 && get(a, 2) == 50);
        CHECK(call("InflateRect", {0, 1, 1}) == 0 && error() == 87);
        CHECK(call("IsRectEmpty", {a}) == 0);
        set(d, 5, 5, 5, 9); CHECK(call("IsRectEmpty", {d}) == 1); set(d, 5, 5, 9, 5); CHECK(call("IsRectEmpty", {d}) == 1); set(d, 9, 5, 5, 9); CHECK(call("IsRectEmpty", {d}) == 1);
        CHECK(call("IsRectEmpty", {0}) == 0 && error() == 87);
        set(b, 30, 40, 90, 100);
        CHECK(call("IntersectRect", {d, a, b}) == 1 && get(d, 0) == 30 && get(d, 1) == 40 && get(d, 2) == 50 && get(d, 3) == 60);
        set(b, 60, 60, 90, 90); set(d, 1, 2, 3, 4);
        CHECK(call("IntersectRect", {d, a, b}) == 0 && get(d, 0) == 0 && get(d, 1) == 0 && get(d, 2) == 0 && get(d, 3) == 0);
        set(b, 50, 20, 80, 60); set(d, 1, 2, 3, 4); CHECK(call("IntersectRect", {d, a, b}) == 0);  // touching edges do not overlap
        set(b, 30, 40, 90, 100); set(d, 7, 7, 7, 7);
        CHECK(call("UnionRect", {d, a, b}) == 1 && get(d, 0) == 10 && get(d, 1) == 20 && get(d, 2) == 90 && get(d, 3) == 100);
        set(b, 0, 0, 0, 0); CHECK(call("UnionRect", {d, a, b}) == 1 && get(d, 0) == 10 && get(d, 3) == 60);
        CHECK(call("UnionRect", {d, b, a}) == 1 && get(d, 0) == 10 && get(d, 3) == 60);
        CHECK(call("UnionRect", {d, b, b}) == 0 && get(d, 0) == 0 && get(d, 2) == 0);
        CHECK(call("UnionRect", {0, a, b}) == 0 && error() == 87 && call("IntersectRect", {d, 0, b}) == 0 && error() == 87);
    }

    // ---- clipboard ----
    {
        CHECK(call("CloseClipboard", {}) == 0 && error() == 1418);
        CHECK(call("GetClipboardData", {13}) == 0 && error() == 1418);
        CHECK(call("SetClipboardData", {13, 0x5555}) == 0 && error() == 1418);
        CHECK(call("EmptyClipboard", {}) == 0 && error() == 1418);
        CHECK(call("OpenClipboard", {0xD0009999u}) == 0 && error() == 1400);
        CHECK(call("OpenClipboard", {MAIN}) == 1);
        CHECK(call("OpenClipboard", {DLG}) == 0 && error() == 5);
        CHECK(call("OpenClipboard", {MAIN}) == 1);
        CHECK(call("SetClipboardData", {13, 0x5555}) == 0 && error() == 1418);  // not emptied yet
        CHECK(call("EmptyClipboard", {}) == 1);
        CHECK(call("SetClipboardData", {13, 0x5555}) == 0x5555 && call("SetClipboardData", {1, 0x6666}) == 0x6666);
        CHECK(call("SetClipboardData", {0, 0x1}) == 0 && error() == 87);
        CHECK(call("GetClipboardData", {13}) == 0x5555 && call("GetClipboardData", {1}) == 0x6666);
        CHECK(call("GetClipboardData", {2}) == 0 && error() == 0);
        CHECK(call("CloseClipboard", {}) == 1 && call("CloseClipboard", {}) == 0 && error() == 1418);
        CHECK(call("OpenClipboard", {0}) == 1 && call("GetClipboardData", {13}) == 0x5555);  // data outlives the session
        CHECK(call("EmptyClipboard", {}) == 1 && call("GetClipboardData", {13}) == 0);
        CHECK(call("CloseClipboard", {}) == 1);
        // The clipboard frees the live guest heap blocks it holds when the data is replaced or emptied; sentinels are left alone.
        auto live = [&](uint32_t p) { for (const auto& b : guest.heap.blocks) if (b.addr == p && !b.free) return true; return false; };
        const uint32_t h1 = guest.heap.alloc(16), h2 = guest.heap.alloc(16);
        CHECK(call("OpenClipboard", {MAIN}) == 1 && call("EmptyClipboard", {}) == 1);
        CHECK(call("SetClipboardData", {13, h1}) == h1 && live(h1) && call("SetClipboardData", {13, h2}) == h2 && !live(h1) && live(h2));
        CHECK(call("SetClipboardData", {13, h2}) == h2 && live(h2) && call("SetClipboardData", {1, 0x7777}) == 0x7777);  // same handle again: kept
        CHECK(call("EmptyClipboard", {}) == 1 && !live(h2) && call("CloseClipboard", {}) == 1);
    }

    // ---- menus ----
    {
        const uint32_t menu = call("CreatePopupMenu", {}); CHECK(menu >= 0x75000001u && guest.menus.count(menu) == 1);
        CHECK(call("GetMenuItemCount", {menu}) == 0);
        CHECK(call("AppendMenuW", {menu, 0, 101, W(u"Open")}) == 1);
        CHECK(call("AppendMenuW", {menu, 0x800, 0, 0}) == 1);
        CHECK(call("AppendMenuW", {menu, 0x8 | 0x1, 102, W(u"Save")}) == 1);
        const uint32_t sub = call("CreatePopupMenu", {}); CHECK(sub != menu);
        CHECK(call("AppendMenuW", {sub, 0, 201, W(u"Sub item")}) == 1);
        CHECK(call("AppendMenuW", {menu, 0x10, sub, W(u"More")}) == 1);
        CHECK(call("GetMenuItemCount", {menu}) == 4 && call("GetMenuItemCount", {sub}) == 1);
        CHECK(call("GetMenuItemID", {menu, 0}) == 101 && call("GetMenuItemID", {menu, 1}) == 0 && call("GetMenuItemID", {menu, 2}) == 102);
        CHECK(call("GetMenuItemID", {menu, 3}) == 0xffffffffu && call("GetMenuItemID", {menu, 4}) == 0xffffffffu && call("GetMenuItemID", {menu, uint32_t(-1)}) == 0xffffffffu);
        CHECK(guest.menus[menu].items[0].text == "Open" && guest.menus[menu].items[2].state == 9 && guest.menus[menu].items[3].submenu == sub && guest.menus[sub].parent == menu);
        CHECK(gcall("user32.dll", "GetMenuState", {menu, 102, 0}) == 9);  // the existing route reads the same table
        CHECK(call("InsertMenuW", {menu, 1, 0x400, 150, W(u"Inserted")}) == 1 && call("GetMenuItemID", {menu, 1}) == 150 && call("GetMenuItemCount", {menu}) == 5);
        CHECK(call("InsertMenuW", {menu, 102, 0, 151, W(u"Before save")}) == 1 && call("GetMenuItemID", {menu, 3}) == 151 && call("GetMenuItemID", {menu, 4}) == 102);
        CHECK(call("InsertMenuW", {menu, 0xffffffffu, 0x400, 152, W(u"Last")}) == 1 && call("GetMenuItemID", {menu, 6}) == 152);
        CHECK(call("InsertMenuW", {menu, 0, 0x400, 153, W(u"Zero")}) == 1 && call("GetMenuItemID", {menu, 0}) == 153);
        CHECK(call("InsertMenuW", {menu, 0, 0x400 | 0x10, 0xdead, W(u"x")}) == 0 && error() == 1401);
        CHECK(call("ModifyMenuW", {menu, 101, 0, 101, W(u"Open...")}) == 1 && guest.menus[menu].items[1].text == "Open...");
        CHECK(call("ModifyMenuW", {menu, 999, 0, 1, W(u"x")}) == 0 && error() == 1456);
        CHECK(call("ModifyMenuW", {0xdead, 1, 0, 1, W(u"x")}) == 0 && error() == 1401);
        CHECK(call("DeleteMenu", {menu, 102, 0}) == 1 && call("GetMenuItemCount", {menu}) == 7);
        CHECK(call("DeleteMenu", {menu, 102, 0}) == 0 && error() == 1456);
        CHECK(call("DeleteMenu", {menu, sub, 0}) == 1 && !guest.menus.count(sub));  // a deleted popup is destroyed with its items
        const uint32_t kept = call("CreatePopupMenu", {}); CHECK(call("AppendMenuW", {menu, 0x10, kept, W(u"Kept")}) == 1);
        const uint32_t last = call("GetMenuItemCount", {menu}) - 1;
        CHECK(call("RemoveMenu", {menu, last, 0x400}) == 1 && guest.menus.count(kept) == 1 && guest.menus[kept].parent == 0);
        CHECK(call("RemoveMenu", {menu, 999, 0x400}) == 0 && error() == 1456 && call("RemoveMenu", {0xdead, 0, 0}) == 0 && error() == 1401);
        const uint32_t loop_a = call("CreatePopupMenu", {}), loop_b = call("CreatePopupMenu", {});
        CHECK(call("AppendMenuW", {loop_a, 0x10, loop_b, W(u"b")}) == 1 && call("AppendMenuW", {loop_b, 0x10, loop_a, W(u"a")}) == 0 && error() == 87);
        // A shared submenu must not let a later item close a cycle: A->B, D->B, then B->A is refused, so deleting from A is safe.
        const uint32_t cyc_a = call("CreatePopupMenu", {}), cyc_b = call("CreatePopupMenu", {}), cyc_d = call("CreatePopupMenu", {});
        CHECK(call("AppendMenuW", {cyc_a, 0x10, cyc_b, W(u"b")}) == 1 && call("AppendMenuW", {cyc_d, 0x10, cyc_b, W(u"b")}) == 1);
        CHECK(call("AppendMenuW", {cyc_b, 0x10, cyc_a, W(u"a")}) == 0 && error() == 87 && call("GetMenuItemCount", {cyc_b}) == 0);
        CHECK(call("DeleteMenu", {cyc_a, 999, 0}) == 0 && error() == 1456 && guest.menus.count(cyc_a) == 1 && guest.menus.count(cyc_b) == 1);
        CHECK(call("AppendMenuW", {cyc_b, 0, 5, W(u"x")}) == 1);
        CHECK(call("InsertMenuW", {cyc_b, 0, 0x400 | 0x10, cyc_a, W(u"a")}) == 0 && error() == 87);
        CHECK(call("InsertMenuW", {cyc_a, 5, 0x10, cyc_d, W(u"d")}) == 0 && error() == 87);  // lands inside B through the id lookup, and D reaches B
        CHECK(call("ModifyMenuW", {cyc_b, 0, 0x400 | 0x10, cyc_a, W(u"a")}) == 0 && error() == 87 && guest.menus[cyc_b].items[0].id == 5);
        CHECK(call("DeleteMenu", {cyc_a, cyc_b, 0}) == 1 && !guest.menus.count(cyc_b) && call("DeleteMenu", {cyc_d, 0, 0x400}) == 1 && !guest.menus.count(cyc_b));  // a destroyed handle is not recreated
        CHECK(call("AppendMenuW", {0xdead, 0, 1, W(u"x")}) == 0 && error() == 1401 && call("GetMenuItemCount", {0xdead}) == 0xffffffffu && error() == 1401);
        CHECK(call("GetMenuItemID", {0xdead, 0}) == 0xffffffffu && error() == 1401);
        const uint32_t bmp = gcall("gdi32.dll", "CreateBitmap", {8, 8, 1, 1, 0}); CHECK(bmp != 0);
        CHECK(call("SetMenuItemBitmaps", {menu, 0, 0x400, bmp, bmp}) == 1 && call("SetMenuItemBitmaps", {menu, 0, 0x400, 0, 0}) == 1);
        CHECK(call("SetMenuItemBitmaps", {menu, 0, 0x400, 0xbad, 0}) == 0 && error() == 6);
        CHECK(call("SetMenuItemBitmaps", {menu, 999, 0x400, 0, 0}) == 0 && error() == 1456 && call("SetMenuItemBitmaps", {0xdead, 0, 0x400, 0, 0}) == 0 && error() == 1401);
        CHECK(call("DrawMenuBar", {MAIN}) == 1 && call("DrawMenuBar", {0xD0009999u}) == 0 && error() == 1400);
        CHECK(call("GetMenuCheckMarkDimensions", {}) == 0x000E000Du);
        auto metrics = host.system_metrics; host.system_metrics = nullptr; CHECK(call("GetMenuCheckMarkDimensions", {}) == 0x000F000Fu); host.system_metrics = metrics;
        CHECK(call("TrackPopupMenu", {menu, 0, 1, 2, 0, MAIN, 0}) == 1 && call("TrackPopupMenu", {menu, 0x100, 1, 2, 0, MAIN, 0}) == 0);
        CHECK(call("TrackPopupMenu", {0xdead, 0, 0, 0, 0, MAIN, 0}) == 0 && error() == 1401 && call("TrackPopupMenu", {menu, 0, 0, 0, 0, 0xD0009999u, 0}) == 0 && error() == 1400);
        // LoadMenuW defers to LoadMenuA: the same arguments fail the same way (no resource image is loaded here).
        const uint32_t ra = gcall("user32.dll", "LoadMenuA", {0xdead0000u, 100}), ea = error();
        CHECK(call("LoadMenuW", {0xdead0000u, 100}) == ra && error() == ea && ra == 0);
        gcall("user32.dll", "LoadMenuA", {0xdead0000u, A("MENU")}); const uint32_t en = error();
        CHECK(call("LoadMenuW", {0xdead0000u, W(u"MENU")}) == 0 && error() == en);
    }

    // ---- window, class, DC and capture queries ----
    {
        CHECK(call("FindWindowW", {W(u"MainWnd"), W(u"Main Window")}) == MAIN && call("FindWindowW", {W(u"mainwnd"), 0}) == MAIN);
        CHECK(call("FindWindowW", {0xC001, 0}) == MAIN && call("FindWindowW", {0, W(u"Dialog")}) == DLG);
        CHECK(call("FindWindowW", {0, W(u"edit text")}) == 0 && error() == 0);  // child windows are not top level
        CHECK(call("FindWindowW", {W(u"NoSuchClass"), 0}) == 0 && error() == 0 && call("FindWindowW", {0xC999, 0}) == 0 && error() == 1407);
        CHECK(call("GetAncestor", {EDIT, 1}) == DLG && call("GetAncestor", {GRAND, 1}) == EDIT && call("GetAncestor", {GRAND, 2}) == DLG && call("GetAncestor", {GRAND, 3}) == DLG);
        CHECK(call("GetAncestor", {POPUP, 3}) == MAIN && call("GetAncestor", {POPUP, 2}) == POPUP && call("GetAncestor", {DLG, 1}) == DESK && call("GetAncestor", {DESK, 1}) == 0);
        CHECK(call("GetAncestor", {EDIT, 0}) == 0 && call("GetAncestor", {EDIT, 4}) == 0 && call("GetAncestor", {0xD0009999u, 1}) == 0 && error() == 1400);
        CHECK(call("IsChild", {DLG, EDIT}) == 1 && call("IsChild", {DLG, GRAND}) == 1 && call("IsChild", {EDIT, DLG}) == 0 && call("IsChild", {MAIN, EDIT}) == 0 && call("IsChild", {DLG, DLG}) == 0);
        CHECK(call("IsChild", {0xD0009999u, EDIT}) == 0 && error() == 1400 && call("IsChild", {DLG, 0xD0009999u}) == 0 && error() == 1400);
        CHECK(call("GetClassNameW", {MAIN, B1, 32}) == 7 && wide_at(B1) == u"MainWnd");
        CHECK(call("GetClassNameW", {MAIN, B1, 4}) == 3 && wide_at(B1) == u"Mai" && call("GetClassNameW", {MAIN, B1, 0}) == 0 && call("GetClassNameW", {0xD0009999u, B1, 8}) == 0 && error() == 1400);
        CHECK(call("IsWindowUnicode", {MAIN}) == 1 && call("IsWindowUnicode", {0}) == 0 && error() == 1400);
        CHECK(call("IsZoomed", {ZOOM}) == 1 && call("IsZoomed", {MAIN}) == 0 && call("IsZoomed", {0xD0009999u}) == 0 && error() == 1400);
        CHECK(call("GetClassLongA", {MAIN, uint32_t(-24)}) == 0x20000 && call("GetClassLongA", {MAIN, uint32_t(-32)}) == 0xC001 && call("GetClassLongA", {MAIN, uint32_t(-26)}) == 0);
        CHECK(call("GetClassLongA", {MAIN, uint32_t(-99)}) == 0 && error() == 1413 && call("GetClassLongA", {MAIN, 4}) == 0 && error() == 1413 && call("GetClassLongA", {0xD0009999u, uint32_t(-24)}) == 0 && error() == 1400);
        CHECK(call("SetClassLongW", {MAIN, uint32_t(-26), 3}) == 0 && call("GetClassLongA", {MAIN, uint32_t(-26)}) == 3 && call("SetClassLongW", {MAIN, uint32_t(-26), 5}) == 3);
        CHECK(call("SetClassLongW", {MAIN, uint32_t(-24), 0x20100}) == 0x20000 && host.window_class_procs[u"MainWnd"] == 0x20100 && host.window_procs[MAIN] == 0x20000 && host.window_longs[MAIN].count(-4) == 0);  // live windows keep their procedure
        CHECK(call("SetClassLongW", {MAIN, uint32_t(-32), 1}) == 0 && error() == 1413 && call("SetClassLongW", {MAIN, 8, 1}) == 0 && error() == 1413);
        host.window_class_procs[u"MainWnd"] = 0x20000;
        // GetWindowPlacement: WINDOWPLACEMENT is 44 bytes; the normal rectangle is the host's window rectangle.
        mem.w32(B1, 44); CHECK(call("GetWindowPlacement", {ZOOM, B1}) == 1 && mem.r32(B1 + 8) == 3 && int32_t(mem.r32(B1 + 12)) == -1 && mem.r32(B1 + 28) == 10 && mem.r32(B1 + 36) == 110 && mem.r32(B1 + 40) == 220);
        CHECK(call("GetWindowPlacement", {ICON, B1}) == 1 && mem.r32(B1 + 8) == 2 && call("GetWindowPlacement", {MAIN, B1}) == 1 && mem.r32(B1 + 8) == 1);
        mem.w32(B1, 40); CHECK(call("GetWindowPlacement", {MAIN, B1}) == 0 && error() == 87 && call("GetWindowPlacement", {0xD0009999u, B1}) == 0 && error() == 1400);
        const uint32_t dc = call("GetWindowDC", {MAIN}); CHECK(dc != 0 && call("WindowFromDC", {dc}) == MAIN);
        CHECK(gcall("user32.dll", "ReleaseDC", {MAIN, dc}) == 1 && call("WindowFromDC", {dc}) == 0);
        const uint32_t memdc = gcall("gdi32.dll", "CreateCompatibleDC", {0}); CHECK(call("WindowFromDC", {memdc}) == 0 && call("WindowFromDC", {0x1234}) == 0);
        const uint32_t white = call("GetSysColorBrush", {5}), face = call("GetSysColorBrush", {13});
        CHECK(white == 0x73002005u && guest.gdi_objects[white].kind == 2 && guest.gdi_objects[white].color == 0x00ffffffu && guest.gdi_objects[white].stock);
        CHECK(guest.gdi_objects[face].color == 0x00D77800u && call("GetSysColorBrush", {5}) == white && call("GetSysColorBrush", {31}) == 0 && error() == 87 && call("GetSysColorBrush", {uint32_t(-1)}) == 0);
        const uint32_t cap = call("GetSysColorBrush", {19}); CHECK(cap != 0 && guest.gdi_objects[cap].color == 0);  // same palette as GetSysColor
        CHECK(call("GetSysColorBrush", {25}) == 0 && error() == 87 && !guest.gdi_objects.count(0x73002000u + 25));
        CHECK(gcall("gdi32.dll", "DeleteObject", {white}) == 1 && guest.gdi_objects.count(white) == 1);  // a system brush cannot be deleted
        seen.clear(); mem.w32(B2, 1); mem.w32(B2 + 4, 2); mem.w32(B2 + 8, 3); mem.w32(B2 + 12, 4);
        CHECK(call("RedrawWindow", {MAIN, B2, 0, 0x85}) == 1 && seen.size() == 1 && seen[0].name == "RedrawWindow" && seen[0].args[0] == 0x2002 && seen[0].args[1] == 1 && seen[0].args[2] == 0x85 && seen[0].input.size() == 16);
        seen.clear(); CHECK(call("RedrawWindow", {MAIN, 0, 0, 0x1}) == 1 && seen[0].args[1] == 0 && seen[0].input.empty());
        CHECK(call("RedrawWindow", {MAIN, 0, 0x4321, 1}) == 0 && error() == 120 && call("RedrawWindow", {0xD0009999u, 0, 0, 1}) == 0 && error() == 1400 && call("RedrawWindow", {0, 0, 0, 1}) == 1);
        seen.clear(); CHECK(call("ValidateRect", {MAIN, B2}) == 1 && seen[0].name == "ValidateRect" && seen[0].args[1] == 1 && seen[0].input.size() == 16);
        CHECK(call("ValidateRect", {MAIN, 0}) == 1 && call("ValidateRect", {0xD0009999u, 0}) == 0 && error() == 1400);
        seen.clear(); CHECK(call("ShowScrollBar", {MAIN, 1, 1}) == 1 && seen[0].name == "ShowScrollBar" && seen[0].args[1] == 1 && seen[0].args[2] == 1);
        CHECK(call("ShowScrollBar", {MAIN, 5, 1}) == 0 && error() == 87 && call("ShowScrollBar", {0xD0009999u, 1, 1}) == 0 && error() == 1400);
        // The POINT is passed by value: (hwnd, x, y) are three consecutive stack slots.
        seen.clear(); CHECK(call("RealChildWindowFromPoint", {MAIN, 5, uint32_t(-7)}) == EDIT && seen[0].name == "RealChildWindowFromPoint" && seen[0].args[1] == 5 && int32_t(seen[0].args[2]) == -7);
        CHECK(call("RealChildWindowFromPoint", {0xD0009999u, 1, 1}) == 0 && error() == 1400);
        CHECK(call("GetCapture", {}) == DLG);
        auto saved = host.window_call; host.window_call = nullptr; CHECK(call("GetCapture", {}) == 0); host.window_call = saved;
        text[0x2004] = u"edit text";
        CHECK(call("InternalGetWindowText", {EDIT, B1, 32}) == 9 && wide_at(B1) == u"edit text" && call("InternalGetWindowText", {0xD0009999u, B1, 32}) == 0 && error() == 1400);
    }

    // ---- keyboard, input state, OEM conversion ----
    {
        CHECK(call("GetKeyboardLayout", {0}) == 0x04090409u && call("GetKeyboardLayout", {1234}) == 0x04090409u && call("GetKeyboardLayout", {999}) == 0 && error() == 87);
        CHECK(call("GetKeyboardLayoutNameA", {B1}) == 1 && guest.str(B1) == "00000409" && call("GetKeyboardLayoutNameA", {0}) == 0 && error() == 87);
        CHECK(call("LoadKeyboardLayoutA", {A("xyz"), 0}) == 0 && error() == 87 && call("LoadKeyboardLayoutA", {0, 0}) == 0 && error() == 87);
        const uint32_t de = call("LoadKeyboardLayoutA", {A("00000407"), 0}); CHECK(de == 0x04070407u && call("LoadKeyboardLayoutA", {A("00000407"), 0}) == de);
        CHECK(call("GetKeyboardLayout", {0}) == 0x04090409u);  // loaded, not activated
        CHECK(call("ActivateKeyboardLayout", {de, 0}) == 0x04090409u && call("GetKeyboardLayout", {0}) == de && call("GetKeyboardLayoutNameA", {B1}) == 1 && guest.str(B1) == "00000407");
        CHECK(call("ActivateKeyboardLayout", {1, 0}) == de && call("GetKeyboardLayout", {0}) == 0x04090409u);  // HKL_NEXT wraps
        CHECK(call("ActivateKeyboardLayout", {0, 0}) == 0x04090409u && call("GetKeyboardLayout", {0}) == de);  // HKL_PREV
        CHECK(call("ActivateKeyboardLayout", {0xBEEF, 0}) == 0 && error() == 1398);
        CHECK(call("LoadKeyboardLayoutA", {A("00010409"), 1}) == 0xF0010409u && call("GetKeyboardLayout", {0}) == 0xF0010409u);
        CHECK(call("UnloadKeyboardLayout", {0xF0010409u}) == 1 && call("GetKeyboardLayout", {0}) == 0x04090409u);
        CHECK(call("UnloadKeyboardLayout", {0xBEEF}) == 0 && error() == 1398 && call("UnloadKeyboardLayout", {de}) == 1);
        CHECK(call("UnloadKeyboardLayout", {0x04090409u}) == 0 && error() == 87);  // the last layout stays
        CHECK(call("MapVirtualKeyExA", {'A', 0, 0}) == 0x1e && call("MapVirtualKeyExA", {'A', 0, 0x04090409u}) == 0x1e && call("MapVirtualKeyExA", {'A', 0, 0xBEEF}) == 0 && error() == 1398);
        const uint32_t ks = B2; mem.write_bytes(ks, std::vector<uint8_t>(256, 0).data(), 256);
        CHECK(call("ToAscii", {'A', 0x1e, ks, B1, 0}) == 1 && mem.r(B1, 2) == 'a');
        mem.w8(ks + 0x10, 0x80); CHECK(call("ToAscii", {'A', 0x1e, ks, B1, 0}) == 1 && mem.r(B1, 2) == 'A' && call("ToAscii", {'1', 2, ks, B1, 0}) == 1 && mem.r(B1, 2) == '!');
        mem.w8(ks + 0x14, 1); CHECK(call("ToAscii", {'A', 0x1e, ks, B1, 0}) == 1 && mem.r(B1, 2) == 'a');  // shift and caps lock cancel
        mem.w8(ks + 0x10, 0); CHECK(call("ToAscii", {'A', 0x1e, ks, B1, 0}) == 1 && mem.r(B1, 2) == 'A');
        mem.w8(ks + 0x14, 0); mem.w8(ks + 0x11, 0x80); CHECK(call("ToAscii", {'A', 0x1e, ks, B1, 0}) == 1 && mem.r(B1, 2) == 1);
        mem.w8(ks + 0x11, 0);
        CHECK(call("ToAscii", {0x70, 0x3b, ks, B1, 0}) == 0 && call("ToAscii", {'A', 0x801e, ks, B1, 0}) == 0 && call("ToAscii", {0xBA, 0x27, ks, B1, 0}) == 1 && mem.r(B1, 2) == ';');
        CHECK(call("ToAscii", {0x0D, 0x1c, ks, B1, 0}) == 1 && mem.r(B1, 2) == 13 && call("ToAscii", {0x61, 0x4f, ks, B1, 0}) == 1 && mem.r(B1, 2) == '1' && call("ToAscii", {'A', 0x1e, 0, B1, 0}) == 0 && error() == 87);
        CHECK(call("ToAsciiEx", {'B', 0x30, ks, B1, 0, 0}) == 1 && mem.r(B1, 2) == 'b' && call("ToAsciiEx", {'B', 0x30, ks, B1, 0, 0x04090409u}) == 1);
        CHECK(call("ToAsciiEx", {'B', 0x30, ks, B1, 0, 0xBEEF}) == 0 && error() == 1398);
        mem.w32(B3, 0xffffffffu); CHECK(call("ToUnicodeEx", {'C', 0x2e, ks, B3, 2, 0, 0}) == 1 && mem.r(B3, 2) == 'c' && mem.r(B3 + 2, 2) == 0);
        mem.w32(B3, 0xffffffffu); CHECK(call("ToUnicodeEx", {'C', 0x2e, ks, B3, 1, 0, 0x04090409u}) == 1 && mem.r(B3, 2) == 'c' && mem.r(B3 + 2, 2) == 0xffff);
        CHECK(call("ToUnicodeEx", {'C', 0x2e, ks, B3, 0, 0, 0}) == 0 && error() == 87 && call("ToUnicodeEx", {0x70, 0x3b, ks, B3, 2, 0, 0}) == 0 && call("ToUnicodeEx", {'C', 0x2e, ks, B3, 2, 0, 0xBEEF}) == 0 && error() == 1398);
        // GetLastInputInfo: LASTINPUTINFO is {cbSize = 8, dwTime}; the time is the tick count the surface started at.
        mem.w32(B1, 8); CHECK(call("GetLastInputInfo", {B1}) == 1 && mem.r32(B1 + 4) == 123456);
        mem.w32(B1, 4); CHECK(call("GetLastInputInfo", {B1}) == 0 && error() == 87 && call("GetLastInputInfo", {0}) == 0 && error() == 87);
        CHECK(call("GetMessagePos", {}) == 0x00640032u && call("GetMessageTime", {}) == 777 && call("GetMessageExtraInfo", {}) == 55);
        message_info = false;  // no host message record: the cursor, the tick clock and zero stand in
        CHECK(call("GetMessagePos", {}) == ((20u << 16) | 10u) && call("GetMessageTime", {}) == 123456 && call("GetMessageExtraInfo", {}) == 0);
        message_info = true;
        // GUITHREADINFO is 48 bytes; unknown threads fail with ERROR_INVALID_THREAD_ID.
        mem.write_bytes(B1, std::vector<uint8_t>(48, 0xcc).data(), 48); mem.w32(B1, 48);
        CHECK(call("GetGUIThreadInfo", {0, B1}) == 1 && mem.r32(B1 + 4) == 0 && mem.r32(B1 + 8) == MAIN && mem.r32(B1 + 12) == EDIT && mem.r32(B1 + 16) == DLG && mem.r32(B1 + 20) == 0 && mem.r32(B1 + 44) == 0);
        CHECK(call("GetGUIThreadInfo", {1234, B1}) == 1 && call("GetGUIThreadInfo", {4242, B1}) == 0 && error() == 1444);
        mem.w32(B1, 44); CHECK(call("GetGUIThreadInfo", {0, B1}) == 0 && error() == 87);
        // OEM <-> ANSI: CP437 and CP1252, with a best-fit letter or '?' where CP437 has no character.
        const uint8_t ansi[] = {'C', 'a', 'f', 0xE9, ' ', 0xC0, ' ', 0x80, ' ', 0xB1, 0xFF, 0};
        mem.write_bytes(B1, ansi, sizeof ansi);
        CHECK(call("CharToOemA", {B1, B2}) == 1 && mem.r8(B2 + 3) == 0x82 && mem.r8(B2 + 5) == 'A' && mem.r8(B2 + 7) == 'E' && mem.r8(B2 + 9) == 0xF1 && mem.r8(B2 + 10) == 0x98 && mem.r8(B2 + 11) == 0);
        CHECK(call("CharToOemA", {B1, B1}) == 1 && mem.r8(B1 + 3) == 0x82);  // in place
        const uint8_t oem[] = {0x82, 0xC4, 0xB3, 0xDA, 0xDB, 0xE1, 0xE0, 'z', 0};
        mem.write_bytes(B1, oem, sizeof oem);
        CHECK(call("OemToCharA", {B1, B2}) == 1 && mem.r8(B2) == 0xE9 && mem.r8(B2 + 1) == '-' && mem.r8(B2 + 2) == '|' && mem.r8(B2 + 3) == '+' && mem.r8(B2 + 4) == '#' && mem.r8(B2 + 5) == 0xDF && mem.r8(B2 + 6) == 'a' && mem.r8(B2 + 7) == 'z' && mem.r8(B2 + 8) == 0);
        const uint8_t buff[] = {0xB3, 0xDB, 0xE1, 'q'};
        mem.write_bytes(B1, buff, sizeof buff); mem.write_bytes(B2, std::vector<uint8_t>(8, 0x77).data(), 8);
        CHECK(call("OemToCharBuffA", {B1, B2, 4}) == 1 && mem.r8(B2) == '|' && mem.r8(B2 + 1) == '#' && mem.r8(B2 + 2) == 0xDF && mem.r8(B2 + 3) == 'q' && mem.r8(B2 + 4) == 0x77);
        CHECK(call("OemToCharBuffA", {B1, B2, 0}) == 1 && call("OemToCharBuffA", {0, B2, 4}) == 0 && error() == 87);
        const uint32_t wide = W(u"\u00e9\u00b1\u20ac\u0100z"); mem.write_bytes(B2, std::vector<uint8_t>(8, 0x77).data(), 8);
        CHECK(call("CharToOemBuffW", {wide, B2, 5}) == 1 && mem.r8(B2) == 0x82 && mem.r8(B2 + 1) == 0xF1 && mem.r8(B2 + 2) == 'E' && mem.r8(B2 + 3) == '?' && mem.r8(B2 + 4) == 'z' && mem.r8(B2 + 5) == 0x77);
        CHECK(call("CharToOemBuffW", {wide, B2, 0}) == 1 && call("CharToOemBuffW", {wide, 0, 3}) == 0 && error() == 87 && call("CharToOemA", {0, B2}) == 0 && error() == 87 && call("OemToCharA", {B1, 0}) == 0 && error() == 87);
    }

    // ---- display and system ----
    {
        // DEVMODEW: dmSize @68, dmFields @72, dmBitsPerPel @168, dmPelsWidth @172, dmPelsHeight @176, dmDisplayFrequency @184.
        const uint32_t dm = B1; mem.write_bytes(dm, std::vector<uint8_t>(220, 0).data(), 220);
        mem.w(dm + 68, 220, 2); mem.w32(dm + 72, 0x40000u | 0x80000u | 0x100000u | 0x400000u); mem.w32(dm + 168, 32); mem.w32(dm + 172, 1280); mem.w32(dm + 176, 720); mem.w32(dm + 184, 60);
        CHECK(call("ChangeDisplaySettingsW", {0, 0}) == 0 && call("ChangeDisplaySettingsW", {dm, 0}) == 0 && call("ChangeDisplaySettingsW", {dm, 2}) == 0);
        CHECK(call("ChangeDisplaySettingsW", {dm, 0x80000000u}) == uint32_t(-4));
        mem.w32(dm + 172, 800); CHECK(call("ChangeDisplaySettingsW", {dm, 0}) == uint32_t(-2)); mem.w32(dm + 172, 1280);
        mem.w32(dm + 168, 16); CHECK(call("ChangeDisplaySettingsW", {dm, 0}) == uint32_t(-2)); mem.w32(dm + 168, 32);
        mem.w32(dm + 184, 144); CHECK(call("ChangeDisplaySettingsW", {dm, 0}) == uint32_t(-2)); mem.w32(dm + 184, 60);
        mem.w(dm + 68, 100, 2); CHECK(call("ChangeDisplaySettingsW", {dm, 0}) == uint32_t(-5)); mem.w(dm + 68, 220, 2);
        CHECK(call("ChangeDisplaySettingsExW", {0, dm, 0, 0, 0}) == 0 && call("ChangeDisplaySettingsExW", {0, 0, 0, 0, 0}) == 0 && call("ChangeDisplaySettingsExW", {W(u"\\\\.\\DISPLAY1"), dm, 0, 2, 0}) == 0);
        CHECK(call("ChangeDisplaySettingsExW", {W(u"\\\\.\\DISPLAY9"), dm, 0, 0, 0}) == uint32_t(-5) && call("ChangeDisplaySettingsExW", {0, dm, MAIN, 0, 0}) == uint32_t(-5) && call("ChangeDisplaySettingsExW", {0, dm, 0, 0, 0x99}) == uint32_t(-5));
        CHECK(call("ChangeDisplaySettingsExW", {0, dm, 0, 0x7, 0}) == 0 && call("ChangeDisplaySettingsExW", {0, dm, 0, 0x01000000u, 0}) == uint32_t(-4));
        // DISPLAY_DEVICEA: 424 bytes; one primary display and no second device.
        const uint32_t dd = B2; mem.write_bytes(dd, std::vector<uint8_t>(424, 0xcc).data(), 424); mem.w32(dd, 424);
        CHECK(call("EnumDisplayDevicesA", {0, 0, dd, 0}) == 1 && guest.str(dd + 4) == "\\\\.\\DISPLAY1" && guest.str(dd + 36) == "xboxnative virtual display" && mem.r32(dd + 164) == 5 && mem.r8(dd + 423) == 0);
        CHECK(call("EnumDisplayDevicesA", {A("\\\\.\\DISPLAY1"), 0, dd, 0}) == 1 && call("EnumDisplayDevicesA", {0, 1, dd, 0}) == 0 && call("EnumDisplayDevicesA", {A("\\\\.\\DISPLAY2"), 0, dd, 0}) == 0);
        mem.w32(dd, 840); CHECK(call("EnumDisplayDevicesA", {0, 0, dd, 0}) == 0 && error() == 87 && call("EnumDisplayDevicesA", {0, 0, 0, 0}) == 0);
        CHECK(call("SystemParametersInfoA", {0x30, 0, B3, 0}) == 1 && mem.r32(B3 + 8) == 1280 && mem.r32(B3 + 12) == 720 && call("SystemParametersInfoA", {0x30, 0, 0, 0}) == 0 && error() == 87);
        CHECK(call("SystemParametersInfoA", {0x10, 0, B3, 0}) == 1 && mem.r32(B3) == 0 && call("SystemParametersInfoA", {0x68, 0, B3, 0}) == 1 && mem.r32(B3) == 3 && call("SystemParametersInfoA", {0x11, 0, 0, 0}) == 1);
        mem.w32(B3, 8); CHECK(call("SystemParametersInfoA", {0x3A, 8, B3, 0}) == 1 && mem.r32(B3 + 4) == 0);
        mem.w32(B3, 7); CHECK(call("SystemParametersInfoA", {0x3A, 8, B3, 0}) == 0 && error() == 87);
        CHECK(call("SystemParametersInfoA", {0xFFFF, 0, B3, 0}) == 0 && error() == 120);
        CHECK(call("SetProcessDPIAware", {}) == 1 && call("SetProcessDPIAware", {}) == 1);
        seen.clear(); CHECK(call("MessageBeep", {0x40}) == 1 && call("MessageBeep", {0xffffffffu}) == 1 && seen.size() == 2 && seen[0].name == "MessageBeep" && seen[0].args[0] == 0x40);
    }

    // ---- text ----
    {
        auto fresh = [&](uint32_t w, uint32_t h) {  // a memory DC with a zeroed 32bpp bitmap and a red text color
            const uint32_t d = gcall("gdi32.dll", "CreateCompatibleDC", {0}), bm = gcall("gdi32.dll", "CreateCompatibleBitmap", {d, w, h});
            gcall("gdi32.dll", "SelectObject", {d, bm}); gcall("gdi32.dll", "SetTextColor", {d, 0x000000ffu}); return d;
        };
        auto pixel = [&](uint32_t d, uint32_t x, uint32_t y) { const auto& o = guest.gdi_objects[guest.gdi_dcs[d].bitmap]; return mem.r32(o.bits + (y * o.width + x) * 4); };
        auto red_box = [&](uint32_t d, int& x0, int& y0, int& x1, int& y1) {  // bounding box of the red (0x00ff0000) pixels
            const auto& o = guest.gdi_objects[guest.gdi_dcs[d].bitmap]; x0 = y0 = 1 << 20; x1 = y1 = -1;
            for (uint32_t y = 0; y < o.height; ++y) for (uint32_t x = 0; x < o.width; ++x) if (pixel(d, x, y) == 0x00ff0000u) { x0 = std::min(x0, int(x)); y0 = std::min(y0, int(y)); x1 = std::max(x1, int(x)); y1 = std::max(y1, int(y)); }
            return x1 >= 0;
        };
        const uint32_t dc = fresh(64, 32), rect = B1;
        auto set_rect = [&](int32_t l, int32_t t, int32_t r, int32_t b) { mem.w32(rect, uint32_t(l)); mem.w32(rect + 4, uint32_t(t)); mem.w32(rect + 8, uint32_t(r)); mem.w32(rect + 12, uint32_t(b)); };
        auto edge = [&](int i) { return int32_t(mem.r32(rect + uint32_t(i) * 4)); };
        // The default font cell is 8 x 16.
        set_rect(0, 0, 100, 100); CHECK(call("DrawTextW", {dc, W(u"Hello"), 0xffffffffu, rect, 0x400}) == 16 && edge(2) == 40 && edge(3) == 16 && edge(0) == 0);
        set_rect(0, 0, 100, 100); CHECK(call("DrawTextW", {dc, W(u"ab\ncde"), 6, rect, 0x400}) == 32 && edge(2) == 24 && edge(3) == 32);
        set_rect(0, 0, 100, 100); CHECK(call("DrawTextW", {dc, W(u"ab\r\ncde"), 0xffffffffu, rect, 0x400}) == 32 && edge(2) == 24);
        set_rect(0, 0, 100, 100); CHECK(call("DrawTextW", {dc, W(u"ab\ncd"), 0xffffffffu, rect, 0x400 | 0x20}) == 16 && edge(2) == 32);
        set_rect(0, 0, 40, 100); CHECK(call("DrawTextW", {dc, W(u"aa bb cc"), 0xffffffffu, rect, 0x400 | 0x10}) == 32 && edge(2) == 40 && edge(3) == 32);
        set_rect(0, 0, 8, 100); CHECK(call("DrawTextW", {dc, W(u"abcd ef"), 0xffffffffu, rect, 0x400 | 0x10}) == 32 && edge(2) == 32);  // a word wider than the rectangle widens it
        set_rect(0, 0, 100, 100); CHECK(call("DrawTextW", {dc, W(u"&File && &Edit"), 0xffffffffu, rect, 0x400}) == 16 && edge(2) == 8 * 11);
        set_rect(0, 0, 100, 100); CHECK(call("DrawTextW", {dc, W(u"&File"), 0xffffffffu, rect, 0x400 | 0x800}) == 16 && edge(2) == 40);
        set_rect(0, 0, 100, 100); CHECK(call("DrawTextW", {dc, W(u"a\tb"), 0xffffffffu, rect, 0x400 | 0x40}) == 16 && edge(2) == 72);
        set_rect(0, 0, 100, 100); CHECK(call("DrawTextW", {dc, W(u"a\tb"), 3, rect, 0x400 | 0x40 | 0x80 | (4 << 8)}) == 16 && edge(2) == 8 * 5);
        set_rect(3, 5, 100, 100); CHECK(call("DrawTextW", {dc, W(u""), 0xffffffffu, rect, 0x400}) == 0 && edge(2) == 3 && edge(3) == 5);
        const uint32_t params = B2; mem.w32(params, 20); mem.w32(params + 4, 0); mem.w32(params + 8, 4); mem.w32(params + 12, 6); mem.w32(params + 16, 0xffff);
        set_rect(0, 0, 100, 100); CHECK(call("DrawTextExW", {dc, W(u"Hello"), 0xffffffffu, rect, 0x400, params}) == 16 && edge(2) == 50 && mem.r32(params + 16) == 5);
        mem.w32(params + 4, 2); set_rect(0, 0, 100, 100); CHECK(call("DrawTextExW", {dc, W(u"a\tb"), 3, rect, 0x400 | 0x40 | 0x80, params}) == 16 && edge(2) == 4 + 6 + 8 * 3);  // "a" pads to the 2-cell stop, then "b"
        mem.w32(params, 16); CHECK(call("DrawTextExW", {dc, W(u"x"), 1, rect, 0, params}) == 0 && error() == 87); mem.w32(params, 20);
        CHECK(call("DrawTextExW", {dc, W(u"x"), 1, rect, 0x400, 0}) == 16);
        // A hostile iTabLength is clamped to 256 cells and the expanded text is capped at 32768 characters (no std::bad_alloc).
        mem.w32(params + 4, 0xfffffff0u); mem.w32(params + 8, 0); mem.w32(params + 12, 0);
        set_rect(0, 0, 100, 100); CHECK(call("DrawTextExW", {dc, W(u"a\tb"), 3, rect, 0x400 | 0x40 | 0x80, params}) == 16 && edge(2) == 8 * 257);
        set_rect(0, 0, 100, 100); CHECK(call("DrawTextExW", {dc, guest.put_wstr(std::u16string(200, u'\t')), 200, rect, 0x400 | 0x40 | 0x80, params}) == 16 && edge(2) == 8 * 32768);
        mem.w32(params + 4, 2); mem.w32(params + 8, 4); mem.w32(params + 12, 6);
        // Drawing: right alignment and vertical centering land where the rectangle says.
        int x0, y0, x1, y1; set_rect(0, 0, 64, 32);
        CHECK(call("DrawTextW", {dc, W(u"AB"), 0xffffffffu, rect, 0x2 | 0x20}) == 16 && red_box(dc, x0, y0, x1, y1) && x0 >= 48 && x1 < 64 && y1 < 16);
        const uint32_t dc2 = fresh(64, 32); set_rect(0, 0, 64, 32);
        CHECK(call("DrawTextW", {dc2, W(u"A"), 1, rect, 0x1 | 0x4 | 0x20}) == 24 && red_box(dc2, x0, y0, x1, y1) && x0 >= 28 && x1 < 36 && y0 >= 8 && y1 < 24);
        const uint32_t dc3 = fresh(64, 32); set_rect(0, 0, 64, 32);
        CHECK(call("DrawTextW", {dc3, W(u"A"), 1, rect, 0x8 | 0x20}) == 32 && red_box(dc3, x0, y0, x1, y1) && y0 >= 16 && y1 < 32 && x0 < 8);
        const uint32_t dc4 = fresh(128, 32); set_rect(0, 0, 40, 32);
        CHECK(call("DrawTextW", {dc4, W(u"abcdefghijkl"), 0xffffffffu, rect, 0x8000 | 0x20}) == 16 && red_box(dc4, x0, y0, x1, y1) && x1 < 40);  // end ellipsis keeps the text inside
        const uint32_t dc5 = fresh(64, 32); set_rect(0, 0, 64, 16);
        CHECK(call("DrawTextW", {dc5, W(u"ab\ncd\nef"), 0xffffffffu, rect, 0}) == 48 && red_box(dc5, x0, y0, x1, y1) && y1 < 16);  // lines below the rectangle are clipped away
        const uint32_t screen = gcall("user32.dll", "GetDC", {0}); set_rect(0, 0, 100, 100);
        CHECK(call("DrawTextW", {screen, W(u"A"), 1, rect, 0}) == 0 && error() == 120 && call("DrawTextW", {screen, W(u"A"), 1, rect, 0x400}) == 16);
        CHECK(call("DrawTextW", {0x1234, W(u"A"), 1, rect, 0}) == 0 && error() == 6 && call("DrawTextW", {dc, W(u"A"), 1, 0, 0}) == 0 && error() == 87);
        CHECK(call("DrawTextW", {dc, 0, 1, rect, 0}) == 0 && error() == 87 && call("DrawTextW", {dc, W(u"A"), uint32_t(-2), rect, 0}) == 0 && error() == 87);
        // TabbedTextOutW returns the width in the low word and the height in the high word.
        const uint32_t tb = fresh(128, 32), tabs = B3;
        CHECK(call("TabbedTextOutW", {tb, 0, 0, W(u"a\tb"), 3, 0, 0, 0}) == ((16u << 16) | 72u) && red_box(tb, x0, y0, x1, y1) && x1 >= 64 && x1 < 72);
        const uint32_t tb2 = fresh(128, 32); mem.w32(tabs, 40);
        CHECK(call("TabbedTextOutW", {tb2, 0, 0, W(u"a\tb"), 3, 1, tabs, 0}) == ((16u << 16) | 48u) && red_box(tb2, x0, y0, x1, y1) && x1 >= 40 && x1 < 48);
        const uint32_t tb3 = fresh(128, 32); mem.w32(tabs, 20); mem.w32(tabs + 4, 50);
        CHECK(call("TabbedTextOutW", {tb3, 0, 0, W(u"a\tb\tc"), 5, 2, tabs, 0}) == ((16u << 16) | 58u));  // stops 20 and 50, then the 8-cell default after the last one
        mem.w32(tabs, uint32_t(-30)); CHECK(call("TabbedTextOutW", {fresh(128, 32), 0, 0, W(u"a\tb"), 3, 1, tabs, 0}) == ((16u << 16) | 38u));
        mem.w32(tabs, 40); CHECK(call("TabbedTextOutW", {fresh(128, 32), 2, 0, W(u"a\tb"), 3, 1, tabs, 10}) == ((16u << 16) | 56u));  // the stop is 40 right of the origin at 10, so "b" ends at 58
        mem.w32(tabs, 0x80000000u); CHECK(call("TabbedTextOutW", {fresh(128, 32), 0, 0, W(u"a\tb"), 3, 1, tabs, 0}) == ((16u << 16) | 8u));  // |INT_MIN| must not overflow
        CHECK(call("TabbedTextOutW", {0x1234, 0, 0, W(u"a"), 1, 0, 0, 0}) == 0 && error() == 6 && call("TabbedTextOutW", {tb, 0, 0, W(u"a"), uint32_t(-1), 0, 0, 0}) == 0 && error() == 87);
        CHECK(call("TabbedTextOutW", {tb, 0, 0, W(u"a"), 1, 2, 0, 0}) == 0 && error() == 87 && call("TabbedTextOutW", {screen, 0, 0, W(u"a"), 1, 0, 0, 0}) == 0 && error() == 120);
        // GrayStringW: gray text without a callback, the callback's answer with one.
        const uint32_t gs = fresh(64, 32); const uint32_t gray_text = W(u"Hi");
        CHECK(call("GrayStringW", {gs, 0, 0, gray_text, 0, 4, 2, 0, 0}) == 1 && pixel(gs, 4, 2) != 0 && guest.gdi_dcs[gs].text_color == 0x000000ffu);
        bool found = false; for (uint32_t y = 0; y < 32; ++y) for (uint32_t x = 0; x < 64; ++x) found = found || pixel(gs, x, y) == 0x006D6D6Du; CHECK(found);
        const uint32_t brush = gcall("gdi32.dll", "CreateSolidBrush", {0x00112233u}), gs2 = fresh(64, 32);
        CHECK(call("GrayStringW", {gs2, brush, 0, gray_text, 2, 0, 0, 0, 0}) == 1);
        found = false; for (uint32_t y = 0; y < 32; ++y) for (uint32_t x = 0; x < 64; ++x) found = found || pixel(gs2, x, y) == 0x00332211u; CHECK(found);
        CHECK(call("GrayStringW", {gs, 0, 0x20100, 0x77, 3, 0, 0, 0, 0}) == 1 && call("GrayStringW", {gs, 0, 0x20100, 0, 3, 0, 0, 0, 0}) == 0);
        CHECK(call("GrayStringW", {0x1234, 0, 0, gray_text, 0, 0, 0, 0, 0}) == 0 && error() == 6 && call("GrayStringW", {gs, 0, 0, 0, 0, 0, 0, 0, 0}) == 0 && error() == 87);
        CHECK(call("GrayStringW", {screen, 0, 0, gray_text, 0, 0, 0, 0, 0}) == 0 && error() == 120);
    }

    // ---- icons and cursors ----
    {
        const uint32_t and_bits = 0x12000, xor_bits = 0x12100;
        for (uint32_t i = 0; i < 32; ++i) { mem.w8(and_bits + i, uint8_t(0xA0 + i)); mem.w8(xor_bits + i, uint8_t(i)); }
        const uint32_t cursor = call("CreateCursor", {0x400000, 3, 4, 16, 16, and_bits, xor_bits}); CHECK(cursor >= 0x77000001u);
        CHECK(call("GetIconInfo", {cursor, B1}) == 1 && mem.r32(B1) == 0 && mem.r32(B1 + 4) == 3 && mem.r32(B1 + 8) == 4 && mem.r32(B1 + 16) == 0);
        const uint32_t mask = mem.r32(B1 + 12); const auto mo = guest.gdi_objects[mask];
        CHECK(mask != 0 && mo.kind == 1 && mo.width == 16 && mo.height == 32 && mo.bpp == 1 && mem.r8(mo.bits) == 0xA0 && mem.r8(mo.bits + 31) == 0xBF && mem.r8(mo.bits + 32) == 0 && mem.r8(mo.bits + 63) == 31);
        CHECK(gcall("gdi32.dll", "DeleteObject", {mask}) == 1);
        CHECK(call("CreateCursor", {0, 0, 0, 0, 16, and_bits, xor_bits}) == 0 && error() == 87 && call("CreateCursor", {0, 0, 0, 16, 16, 0, xor_bits}) == 0 && error() == 87 && call("CreateCursor", {0, 0, 0, 2000, 16, and_bits, xor_bits}) == 0);
        const uint32_t icon_and = 0x12200, icon_xor = 0x12300;
        for (uint32_t i = 0; i < 16; ++i) mem.w8(icon_and + i, uint8_t(0x11 * (i % 15)));
        for (uint32_t i = 0; i < 256; ++i) mem.w8(icon_xor + i, uint8_t(i));
        const uint32_t icon = call("CreateIcon", {0x400000, 8, 8, 1, 32, icon_and, icon_xor}); CHECK(icon != 0 && icon != cursor);
        CHECK(call("GetIconInfo", {icon, B1}) == 1 && mem.r32(B1) == 1 && mem.r32(B1 + 4) == 4 && mem.r32(B1 + 8) == 4);
        const auto im = guest.gdi_objects[mem.r32(B1 + 12)], ic = guest.gdi_objects[mem.r32(B1 + 16)];
        CHECK(im.width == 8 && im.height == 8 && im.bpp == 1 && ic.kind == 1 && ic.width == 8 && ic.height == 8 && ic.bpp == 32 && mem.r8(ic.bits + 255) == 255 && mem.r8(ic.bits + 1) == 1 && mem.r8(im.bits + 2) == 0x22);
        gcall("gdi32.dll", "DeleteObject", {mem.r32(B1 + 12)}); gcall("gdi32.dll", "DeleteObject", {mem.r32(B1 + 16)});
        // cPlanes and cBitsPixel are BYTEs: only the low byte counts, whatever the upper 24 bits of the stack slot hold.
        const uint32_t masked = call("CreateIcon", {0, 8, 8, 0xffffff01u, 0xabcd0020u, icon_and, icon_xor}); CHECK(masked != 0);
        CHECK(call("GetIconInfo", {masked, B1}) == 1 && guest.gdi_objects[mem.r32(B1 + 16)].bpp == 32);
        gcall("gdi32.dll", "DeleteObject", {mem.r32(B1 + 12)}); gcall("gdi32.dll", "DeleteObject", {mem.r32(B1 + 16)});
        CHECK(call("DestroyCursor", {masked}) == 1);
        CHECK(call("CreateIcon", {0, 8, 8, 0x102, 32, icon_and, icon_xor}) == 0 && error() == 87 && call("CreateIcon", {0, 8, 8, 1, 0x1007, icon_and, icon_xor}) == 0 && error() == 87);
        CHECK(call("CreateIcon", {0, 8, 8, 2, 32, icon_and, icon_xor}) == 0 && error() == 87 && call("CreateIcon", {0, 8, 8, 1, 7, icon_and, icon_xor}) == 0 && error() == 87 && call("CreateIcon", {0, 0, 8, 1, 32, icon_and, icon_xor}) == 0);
        CHECK(call("GetIconInfo", {0x77999999u, B1}) == 0 && error() == 1402 && call("GetIconInfo", {icon, 0}) == 0 && error() == 87);
        CHECK(call("DestroyCursor", {cursor}) == 1 && call("DestroyCursor", {cursor}) == 0 && error() == 1402 && call("GetIconInfo", {cursor, B1}) == 0 && error() == 1402);
        CHECK(gcall("user32.dll", "DestroyIcon", {icon}) == 1 && call("GetIconInfo", {icon, B1}) == 0 && error() == 1402);  // DestroyIcon frees them too
        CHECK(gcall("user32.dll", "DestroyIcon", {0x74000001u}) == 1 && gcall("user32.dll", "DestroyIcon", {0}) == 0);  // stock handles still take the old route
        CHECK(call("DestroyCursor", {0}) == 0 && error() == 1402 && call("DestroyCursor", {0x74000001u}) == 1);  // a shared handle has nothing to free
        // A guest cannot hold more than 256 live icons and cursors; destroying one frees a slot.
        std::vector<uint32_t> held;
        for (int i = 0; i < 256; ++i) { const uint32_t h = call("CreateCursor", {0, 0, 0, 16, 16, and_bits, xor_bits}); if (!h) break; held.push_back(h); }
        CHECK(held.size() == 256 && call("CreateCursor", {0, 0, 0, 16, 16, and_bits, xor_bits}) == 0 && error() == 8 && call("CreateIcon", {0, 8, 8, 1, 32, icon_and, icon_xor}) == 0 && error() == 8);
        CHECK(!held.empty() && call("DestroyCursor", {held.back()}) == 1); if (!held.empty()) held.pop_back();
        const uint32_t again = call("CreateCursor", {0, 0, 0, 16, 16, and_bits, xor_bits}); CHECK(again != 0); held.push_back(again);
        for (uint32_t h : held) call("DestroyCursor", {h});
        // LoadImageW and LoadBitmapW report what LoadImageA reports for the same request.
        const uint32_t a1 = gcall("user32.dll", "LoadImageA", {0, 100, 0, 0, 0, 0}), e1 = error();
        CHECK(call("LoadImageW", {0, 100, 0, 0, 0, 0}) == a1 && error() == e1 && a1 == 0);
        const uint32_t a2 = gcall("user32.dll", "LoadImageA", {0, 100, 9, 0, 0, 0}), e2 = error();
        CHECK(call("LoadImageW", {0, 100, 9, 0, 0, 0}) == a2 && error() == e2 && e2 == 87);
        const uint32_t a3 = gcall("user32.dll", "LoadImageA", {0, 32512, 1, 0, 0, 0}); CHECK(call("LoadImageW", {0, 32512, 1, 0, 0, 0}) == a3);
        gcall("user32.dll", "LoadImageA", {0, A("nofile.bmp"), 0, 0, 0, 0x10}); const uint32_t e4 = error();
        CHECK(call("LoadImageW", {0, W(u"nofile.bmp"), 0, 0, 0, 0x10}) == 0 && error() == e4);
        CHECK(call("LoadImageW", {0, 100, 2, 0, 0, 0x10}) == 0 && error() == 87);
        CHECK(call("LoadBitmapW", {0, 100}) == 0 && error() == 1813 && call("LoadBitmapW", {0x400000, W(u"SPLASH")}) == 0 && error() == 1813);
    }

    // ---- dialogs, messages, hooks ----
    {
        text[0x2004] = u"";
        CHECK(call("SetDlgItemTextW", {DLG, 100, W(u"hello")}) == 1 && text[0x2004] == u"hello");
        CHECK(call("GetDlgItemTextW", {DLG, 100, B1, 32}) == 5 && wide_at(B1) == u"hello" && call("GetDlgItemTextW", {DLG, 100, B1, 3}) == 2 && wide_at(B1) == u"he");
        mem.w(B1, 'x', 2); CHECK(call("GetDlgItemTextW", {DLG, 999, B1, 32}) == 0 && error() == 1421 && mem.r(B1, 2) == 0);
        CHECK(call("SetDlgItemTextW", {DLG, 999, W(u"x")}) == 0 && error() == 1421 && call("SetDlgItemTextW", {0xD0009999u, 100, W(u"x")}) == 0 && error() == 1400);
        CHECK(call("GetDlgItemTextW", {0xD0009999u, 100, B1, 32}) == 0 && error() == 1400);
        // The edit control's WndProc answers wParam + lParam.
        CHECK(call("SendDlgItemMessageW", {DLG, 100, 0x0400, 30, 12}) == 42 && call("SendDlgItemMessageW", {DLG, 999, 0x0400, 1, 1}) == 0 && error() == 1421);
        CHECK(call("SendDlgItemMessageW", {0xD0009999u, 100, 0x0400, 1, 1}) == 0 && error() == 1400);
        mem.w32(B3, 0xffffffffu); CHECK(call("SendMessageTimeoutW", {DLG, 0x0400, 5, 6, 2, 1000, B3}) == 1 && mem.r32(B3) == 11);
        CHECK(call("SendMessageTimeoutW", {DLG, 0x0400, 5, 6, 0, 0, 0}) == 1);
        mem.w32(B3, 0xffffffffu); CHECK(call("SendMessageTimeoutW", {0xD0009999u, 0x0400, 5, 6, 0, 0, B3}) == 0 && error() == 1400 && mem.r32(B3) == 0xffffffffu);
        CHECK(call("SendMessageTimeoutW", {DLG, 0x0400, 5, 6, 0, 0, 0xFFFFFFF0u}) == 0 && error() == 87);
        // Tab order: visible, enabled WS_TABSTOP controls in creation order, wrapping.
        CHECK(call("GetNextDlgTabItem", {DLG, EDIT, 0}) == BTN && call("GetNextDlgTabItem", {DLG, BTN, 0}) == EDIT && call("GetNextDlgTabItem", {DLG, EDIT, 1}) == BTN && call("GetNextDlgTabItem", {DLG, BTN, 1}) == EDIT);
        CHECK(call("GetNextDlgTabItem", {DLG, 0, 0}) == EDIT && call("GetNextDlgTabItem", {DLG, 0, 1}) == BTN && call("GetNextDlgTabItem", {DLG, STAT, 0}) == EDIT);
        style[0x2005] |= 0x08000000u; CHECK(call("GetNextDlgTabItem", {DLG, EDIT, 0}) == EDIT); style[0x2005] &= ~0x08000000u;  // a disabled control is skipped
        CHECK(call("GetNextDlgTabItem", {0xD0009999u, 0, 0}) == 0 && error() == 1400 && call("GetNextDlgTabItem", {DLG, 0xD0009999u, 0}) == 0 && error() == 1400);
        // IsDialogMessage: Tab moves focus, Enter and Escape post IDOK and IDCANCEL, other keys are not the dialog's.
        const uint32_t msg = B3 + 0x100; mem.write_bytes(msg, std::vector<uint8_t>(28, 0).data(), 28);
        mem.w32(msg, EDIT); mem.w32(msg + 4, 0x0100); mem.w32(msg + 8, 9);
        seen.clear(); CHECK(call("IsDialogMessageW", {DLG, msg}) == 1 && seen.back().name == "SetFocus" && seen.back().args[0] == 0x2005);
        mem.w32(msg, DLG); mem.w32(msg + 8, 0x0D); seen.clear(); CHECK(call("IsDialogMessageW", {DLG, msg}) == 1 && seen.back().name == "PostMessageW" && seen.back().args[0] == 0x2003 && seen.back().args[1] == 0x0111 && seen.back().args[2] == 1);
        mem.w32(msg + 8, 0x1B); seen.clear(); CHECK(call("IsDialogMessageW", {DLG, msg}) == 1 && seen.back().args[2] == 2);
        mem.w32(msg, GRAND); mem.w32(msg + 8, 0x1B); CHECK(call("IsDialogMessageW", {DLG, msg}) == 1);  // a nested control belongs to the dialog
        mem.w32(msg + 8, 'A'); CHECK(call("IsDialogMessageW", {DLG, msg}) == 0);
        mem.w32(msg + 4, 0x0102); mem.w32(msg + 8, 9); CHECK(call("IsDialogMessageW", {DLG, msg}) == 0);
        mem.w32(msg, MAIN); mem.w32(msg + 4, 0x0100); mem.w32(msg + 8, 0x0D); CHECK(call("IsDialogMessageW", {DLG, msg}) == 0);
        CHECK(call("IsDialogMessageW", {0xD0009999u, msg}) == 0 && error() == 1400 && call("IsDialogMessageW", {DLG, 0}) == 0 && error() == 87);
        // No dialog template is instantiated: the creation fails closed and is logged once.
        host.err.clear();
        CHECK(call("CreateDialogParamW", {0x400000, 101, MAIN, 0x20000, 0}) == 0 && error() == 120 && host.err.find("CreateDialogParamW template=#101") != std::string::npos);
        CHECK(call("CreateDialogParamW", {0x400000, W(u"DLG"), MAIN, 0x20000, 0}) == 0 && error() == 120);
        CHECK(call("CreateDialogIndirectParamW", {0x400000, B1, MAIN, 0x20000, 0}) == 0 && error() == 120 && host.err.find("CreateDialogIndirectParamW template=<memory>") != std::string::npos);
        // Hooks cannot be dispatched, so none is installed: every request fails closed with ERROR_CALL_NOT_IMPLEMENTED.
        CHECK(call("SetWindowsHookExA", {2, 0x20000, 0x400000, 0}) == 0 && error() == 120 && call("SetWindowsHookExA", {13, 0x20000, 0, 0}) == 0 && error() == 120);
        CHECK(call("SetWindowsHookExA", {5, 0x20000, 0, 1234}) == 0 && error() == 120 && call("SetWindowsHookExA", {99, 0x20000, 0, 0}) == 0 && error() == 120 && call("SetWindowsHookExA", {2, 0, 0x400000, 0}) == 0 && error() == 120);
        CHECK(call("WinHelpW", {MAIN, W(u"x.hlp"), 1, 0}) == 0 && error() == 120 && call("WinHelpW", {MAIN, 0, 2, 0}) == 1 && call("WinHelpW", {0, 0, 2, 0}) == 1 && call("WinHelpW", {0xD0009999u, 0, 2, 0}) == 0 && error() == 1400);
    }

    CHECK(called.size() == 84);
    for (const Expected& e : expected) { CHECK(called.count(e.name)); if (!called.count(e.name)) std::printf("not exercised: %s\n", e.name); }
    std::printf("x86-u32-tail: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
