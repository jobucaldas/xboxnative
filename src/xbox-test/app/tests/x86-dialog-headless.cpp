// SPDX-License-Identifier: GPL-3.0-or-later
// ASan and UBSan contract test for the headless modal dialog runner (x86_dialog_headless.h): the template parser on
// good, truncated and oversized DLGTEMPLATE and DLGTEMPLATEEX data, then DialogBoxParamA/W through the registry with a
// guest dialog procedure (a host thunk) that drives every control message and companion route.
#include <cstdio>
#include <cstring>
#include <functional>
#include <initializer_list>
#include <string>
#include <vector>
#include "../host/x86/x86_guest.h"
using namespace x86;
using dialog_headless::Template;

static int checks, failures;
#define CHECK(value) do { ++checks; if (!(value)) { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #value); } } while (0)

static constexpr uint32_t NEG1 = 0xFFFFFFFFu, SPACE = 0xFFFFFFFEu;

struct Bytes {
    std::vector<uint8_t> b;
    void u8(uint32_t v) { b.push_back(uint8_t(v)); }
    void u16(uint32_t v) { u8(v & 0xFF); u8(v >> 8); }
    void u32(uint32_t v) { u16(v & 0xFFFF); u16(v >> 16); }
    void wstr(const std::u16string& s) { for (char16_t ch : s) u16(ch); u16(0); }
    void align4() { while (b.size() % 4) u8(0); }
};
struct It { int32_t id; uint32_t style; uint32_t atom; std::u16string cls, text; uint32_t extra = 0; };
// A dialog template. `count` overrides the declared item count (a lying header).
static std::vector<uint8_t> dialog(bool ex, const std::vector<It>& items, bool font, uint32_t count = NEG1) {
    Bytes t; const uint32_t style = 0x80C80000u | (font ? 0x48u : 0u);
    if (count == NEG1) count = uint32_t(items.size());
    if (ex) { t.u16(1); t.u16(0xFFFF); t.u32(0); t.u32(0); t.u32(style); } else { t.u32(style); t.u32(0); }
    t.u16(count); t.u16(0); t.u16(0); t.u16(100); t.u16(80);
    t.u16(0); t.u16(0); t.wstr(u"Settings");
    if (font) { t.u16(9); if (ex) { t.u16(400); t.u8(0); t.u8(1); } t.wstr(u"MS Shell Dlg"); }
    for (const It& it : items) {
        t.align4();
        if (ex) { t.u32(0); t.u32(0); t.u32(it.style); } else { t.u32(it.style); t.u32(0); }
        t.u16(1); t.u16(2); t.u16(30); t.u16(10);
        if (ex) t.u32(uint32_t(it.id)); else t.u16(uint32_t(it.id) & 0xFFFF);
        if (it.atom) { t.u16(0xFFFF); t.u16(it.atom); } else t.wstr(it.cls);
        t.wstr(it.text);
        t.u16(it.extra); for (uint32_t i = 0; i < it.extra; ++i) t.u8(0xEE);
    }
    return t.b;
}

struct Res { uint32_t id; std::string name; std::vector<uint8_t> data; };
// An RT_DIALOG resource directory: type 5 -> name (id or string) -> one neutral language -> data. Offsets are relative
// to the directory start; `rva` is where the directory sits in the image.
static std::vector<uint8_t> rsrc(const std::vector<Res>& list, uint32_t rva) {
    std::vector<const Res*> order;
    for (const Res& r : list) if (!r.name.empty()) order.push_back(&r);
    const uint32_t named = uint32_t(order.size());
    for (const Res& r : list) if (r.name.empty()) order.push_back(&r);
    const uint32_t n = uint32_t(order.size()), names_at = 24 + 16 + 8 * n, langs_at = names_at;
    uint32_t strings_at = langs_at + 40 * n, at = strings_at;
    std::vector<uint32_t> str_off(n, 0);
    for (uint32_t i = 0; i < n; ++i) if (!order[i]->name.empty()) { str_off[i] = at; at += 2 + 2 * uint32_t(order[i]->name.size()); }
    at = (at + 3) & ~3u;
    std::vector<uint32_t> data_off(n, 0);
    for (uint32_t i = 0; i < n; ++i) { data_off[i] = at; at = (at + uint32_t(order[i]->data.size()) + 3) & ~3u; }
    Bytes o;
    o.u32(0); o.u32(0); o.u32(0); o.u16(0); o.u16(1); o.u32(5); o.u32(0x80000000u | 24);
    o.u32(0); o.u32(0); o.u32(0); o.u16(named); o.u16(n - named);
    for (uint32_t i = 0; i < n; ++i) { o.u32(order[i]->name.empty() ? order[i]->id : (0x80000000u | str_off[i])); o.u32(0x80000000u | (langs_at + 40 * i)); }
    for (uint32_t i = 0; i < n; ++i) {
        o.u32(0); o.u32(0); o.u32(0); o.u16(0); o.u16(1); o.u32(0); o.u32(langs_at + 40 * i + 24);
        o.u32(rva + data_off[i]); o.u32(uint32_t(order[i]->data.size())); o.u32(0); o.u32(0);
    }
    for (uint32_t i = 0; i < n; ++i) if (!order[i]->name.empty()) { o.u16(uint32_t(order[i]->name.size())); for (char ch : order[i]->name) o.u16(uint8_t(ch)); }
    for (uint32_t i = 0; i < n; ++i) { while (o.b.size() < data_off[i]) o.u8(0); o.b.insert(o.b.end(), order[i]->data.begin(), order[i]->data.end()); }
    return o.b;
}
static void write_image(Memory& mem, uint32_t base, const std::vector<uint8_t>& dir) {
    const uint32_t size = 0x20000;
    mem.map(base, size, PROT_R | PROT_W);
    std::vector<uint8_t> zero(size, 0);
    mem.write_bytes(base, zero.data(), size);
    mem.w8(base, 'M'); mem.w8(base + 1, 'Z'); mem.w32(base + 0x3c, 0x80);
    const uint32_t nt = base + 0x80, opt = nt + 24;
    mem.w32(nt, 0x00004550u); mem.w32(opt + 56, size); mem.w32(opt + 92, 16);
    mem.w32(opt + 112, 0x1000); mem.w32(opt + 116, uint32_t(dir.size()));
    mem.write_bytes(base + 0x1000, dir.data(), uint32_t(dir.size()));
}
static size_t occurrences(const std::string& text, const std::string& needle) {
    size_t n = 0;
    for (size_t at = text.find(needle); at != std::string::npos; at = text.find(needle, at + 1)) ++n;
    return n;
}

int main() {
    // ---- the parser alone ----
    {
        const std::vector<It> items = {{1, 1, 0x80, u"", u"OK"}, {-1, 0, 0x82, u"", u"Label", 3}, {110, 0, 0x85, u"", u""}, {120, 0, 0, u"msctls_trackbar32", u""}};
        for (bool ex : {false, true}) for (bool font : {false, true}) {
            Template t; const std::vector<uint8_t> bytes = dialog(ex, items, font);
            CHECK(dialog_headless::parse_template(bytes, t) && t.title == u"Settings" && t.items.size() == 4);
            if (t.items.size() == 4) {
                CHECK(t.items[0].id == 1 && t.items[0].style == 1 && t.items[0].cls == u"Button" && t.items[0].text == u"OK");
                CHECK(t.items[1].id == -1 && t.items[1].cls == u"Static" && t.items[1].text == u"Label");
                CHECK(t.items[2].cls == u"ComboBox" && t.items[3].cls == u"msctls_trackbar32");
            }
            for (size_t cut = 0; cut < bytes.size(); ++cut) {  // every strict prefix fails closed
                Template partial; CHECK(!dialog_headless::parse_template(std::vector<uint8_t>(bytes.begin(), bytes.begin() + std::ptrdiff_t(cut)), partial));
            }
            Template lying; CHECK(!dialog_headless::parse_template(dialog(ex, items, font, 9), lying));  // header promises more items than exist
        }
        Template huge; CHECK(!dialog_headless::parse_template(dialog(false, std::vector<It>(513, It{5, 0, 0x82, u"", u"x"}), false), huge));
        Template limit; CHECK(dialog_headless::parse_template(dialog(false, std::vector<It>(512, It{5, 0, 0x82, u"", u"x"}), false), limit) && limit.items.size() == 512);
    }

    // ---- the guest: an image whose resources hold the dialogs ----
    const std::vector<It> main_items = {
        {1, 1, 0x80, u"", u"OK"}, {2, 0, 0x80, u"", u"Cancel"}, {100, 0x50010000u, 0x81, u"", u"initial"}, {110, 3, 0x85, u"", u""},
        {111, 0, 0x83, u"", u""}, {112, 3, 0x80, u"", u"Windowed"}, {113, 9, 0x80, u"", u"A"}, {114, 9, 0x80, u"", u"B"},
        {120, 0, 0, u"msctls_trackbar32", u""}, {-1, 0, 0x82, u"", u"Static"}};
    const std::vector<uint8_t> t101 = dialog(false, main_items, false);
    std::vector<Res> list = {
        {101, "", t101}, {102, "", dialog(true, {{1, 1, 0x80, u"", u"Play"}, {2, 0, 0x80, u"", u"Quit"}, {100, 0, 0x81, u"", u"ex"}}, true)},
        {103, "", std::vector<uint8_t>(t101.begin(), t101.begin() + 61)}, {104, "", dialog(false, std::vector<It>(513, It{5, 0, 0x82, u"", u"x"}), false)},
        {105, "", dialog(false, {{1, 1, 0x80, u"", u"OK"}}, false, 3)},
        {106, "", dialog(false, {{1, 0, 0x80, u"", u"OK"}, {2, 0, 0x80, u"", u"Cancel"}}, false)},
        {107, "", dialog(false, {{2, 0, 0x80, u"", u"Cancel"}, {5, 0, 0x82, u"", u"s"}}, false)},
        {108, "", dialog(false, {{5, 0, 0x82, u"", u"s"}}, false)}, {109, "", dialog(false, {}, false)},
        {110, "", dialog(false, {{201, 0x20009, 0x80, u"", u"A"}, {202, 9, 0x80, u"", u"B"}, {203, 9, 0x80, u"", u"C"}, {207, 4, 0x80, u"", u"R"},
                                  {208, 0, 0x80, u"", u"Push"}, {204, 0x20009, 0x80, u"", u"D"}, {205, 9, 0x80, u"", u"E"}}, false)},
        {0, "DLGNAMED", dialog(false, {{1, 1, 0x80, u"", u"OK"}}, false)}};
    const uint32_t base = 0x00400000u;
    Memory mem; mem.map(0x1000, 0x30000, PROT_R | PROT_W | PROT_X); mem.map(0x200000, 0x20000, PROT_R | PROT_W);
    ThunkTable table; map_thunk_page(mem, table);
    Host host; Registry reg; Guest guest(mem, host, reg); guest.cur_teb = 0x1000;
    write_image(mem, base, rsrc(list, 0x1000));
    guest.image_base = base; guest.image_size = 0x20000;
    guest.register_all();
    Cpu cpu(mem, table); cpu.reg[ESP] = 0x2f000; cpu.fs_base = 0x1000;

    auto route = [&](Cpu& c, const char* name, std::initializer_list<uint32_t> args) -> uint32_t {
        auto it = reg.map.find({"user32.dll", Registry::key_sym(name)});
        CHECK(it != reg.map.end());
        if (it == reg.map.end()) return 0xdeadbeefu;
        CHECK(it->second.conv == Conv::Stdcall && it->second.argc == args.size());
        const uint32_t saved = c.reg[ESP];
        c.reg[ESP] = saved - 0x100;  // a scratch frame: the thunk's own argument slots stay intact
        unsigned index = 0; for (uint32_t v : args) mem.w32(c.reg[ESP] + 4 + 4 * index++, v);
        const uint32_t result = it->second.fn(c);
        c.reg[ESP] = saved;
        return result;
    };
    auto A = [&](const char* s) { return guest.put_str(s); };
    auto W = [&](const char16_t* s) { return guest.put_wstr(s); };
    auto err = [&]() { return guest.last_error(); };
    const uint32_t BUF = 0x6000, BIG = 0x200000;

    using Hook = std::function<uint32_t(Cpu&, uint32_t, uint32_t, uint32_t, uint32_t)>;
    Hook hook;
    const uint32_t proc = table.add(Thunk{"test", "dlgproc", Conv::Stdcall, 4, [&](Cpu& c) -> uint32_t {
        const uint32_t dlg = c.arg(0), msg = c.arg(1), wp = c.arg(2), lp = c.arg(3);
        return hook ? hook(c, dlg, msg, wp, lp) : 0;
    }});
    auto empty = [&]() { return host.headless_dlgs.empty() && host.headless_ctls.empty(); };
    auto dialog_a = [&](uint32_t tmpl, uint32_t param) { return route(cpu, "DialogBoxParamA", {0, tmpl, 0, proc, param}); };

    // The registry: argc of every route this runner serves or wraps.
    struct Argc { const char* name; unsigned argc; } argcs[] = {
        {"DialogBoxParamA", 5}, {"DialogBoxParamW", 5}, {"EndDialog", 2}, {"GetDlgItem", 2}, {"GetDlgCtrlID", 1}, {"CheckDlgButton", 3},
        {"CheckRadioButton", 4}, {"IsDlgButtonChecked", 2}, {"GetDlgItemTextA", 4}, {"GetDlgItemTextW", 4}, {"SetDlgItemTextA", 3},
        {"SetDlgItemTextW", 3}, {"SendDlgItemMessageA", 5}, {"SendDlgItemMessageW", 5}, {"SendMessageA", 4}, {"SendMessageW", 4},
        {"GetWindowTextA", 3}, {"GetWindowTextW", 3}, {"GetWindowTextLengthA", 1}, {"GetWindowTextLengthW", 1}, {"SetWindowTextA", 2},
        {"SetWindowTextW", 2}, {"IsWindow", 1}, {"ShowWindow", 2}, {"EnableWindow", 2}, {"SetWindowPos", 7}, {"MoveWindow", 6},
        {"UpdateWindow", 1}, {"InvalidateRect", 3}, {"SetFocus", 1}, {"CreateDialogParamA", 5}, {"CreateDialogParamW", 5}};
    for (const Argc& a : argcs) {
        auto it = reg.map.find({"user32.dll", Registry::key_sym(a.name)});
        CHECK(it != reg.map.end() && it->second.argc == a.argc && it->second.conv == Conv::Stdcall);
    }

    // ---- failures that never run the procedure ----
    unsigned ran = 0;
    hook = [&](Cpu&, uint32_t, uint32_t, uint32_t, uint32_t) -> uint32_t { ++ran; return 0; };
    guest.set_last_error(0); CHECK(route(cpu, "DialogBoxParamA", {0x12340000u, 101, 0, proc, 0}) == NEG1 && err() == 1813);  // unknown module
    guest.set_last_error(0); CHECK(dialog_a(0, 0) == NEG1 && err() == 1814);                                                  // NULL template
    guest.set_last_error(0); CHECK(dialog_a(999, 0) == NEG1 && err() == 1814);                                                // no such id
    guest.set_last_error(0); CHECK(route(cpu, "DialogBoxParamA", {0, A("NOPE"), 0, proc, 0}) == NEG1 && err() == 1814);
    guest.set_last_error(0); CHECK(route(cpu, "DialogBoxParamA", {0, 101, 0, 0, 0}) == NEG1 && err() == 87);                  // no dialog procedure
    guest.set_last_error(0); CHECK(dialog_a(103, 0) == NEG1 && err() == 87);                                                  // truncated
    guest.set_last_error(0); CHECK(dialog_a(104, 0) == NEG1 && err() == 87);                                                  // 513 items
    guest.set_last_error(0); CHECK(dialog_a(105, 0) == NEG1 && err() == 87);                                                  // header lies
    guest.set_last_error(0); CHECK(route(cpu, "DialogBoxParamA", {0, 0x50000000u, 0, proc, 0}) == NEG1 && err() == 87);        // unreadable name
    CHECK(ran == 0 && empty() && host.calls["unsupported:DialogBoxParamA"] == 0);

    // ---- a full settings dialog: every control message ----
    struct Seen { uint32_t init_dlg = 0, init_ctl = 0, init_param = 0, ok_dlg = 0, ok_ctl = 0, ok_wp = 0; int clicks = 0; uint32_t last_click_wp = 0, last_click_lp = 0; std::u16string edit; uint32_t cursel = 0, data = 0, checked = 0, trackpos = 0; } seen;
    uint32_t ctl_edit = 0, ctl_combo = 0, ctl_list = 0, ctl_check = 0;
    hook = [&](Cpu& c, uint32_t dlg, uint32_t msg, uint32_t wp, uint32_t lp) -> uint32_t {
        if (msg == 0x0110) {  // WM_INITDIALOG
            seen.init_dlg = dlg; seen.init_ctl = wp; seen.init_param = lp; seen.clicks = 0;
            CHECK(dlg >= 0xDB000000u && dlg < 0xDC000000u && wp > dlg && wp < 0xDC000000u);
            ctl_edit = route(c, "GetDlgItem", {dlg, 100}); ctl_combo = route(c, "GetDlgItem", {dlg, 110});
            ctl_list = route(c, "GetDlgItem", {dlg, 111}); ctl_check = route(c, "GetDlgItem", {dlg, 112});
            CHECK(ctl_edit && ctl_combo && ctl_list && ctl_check && ctl_edit != dlg && ctl_edit >= 0xDB000000u);
            CHECK(route(c, "GetDlgItem", {dlg, 1}) == wp);  // the first control
            guest.set_last_error(0); CHECK(route(c, "GetDlgItem", {dlg, 999}) == 0 && err() == 1421);
            CHECK(route(c, "GetDlgItem", {dlg, NEG1}) != 0);
            CHECK(route(c, "GetDlgCtrlID", {ctl_edit}) == 100 && route(c, "GetDlgCtrlID", {route(c, "GetDlgItem", {dlg, NEG1})}) == NEG1);
            // text
            CHECK(route(c, "GetDlgItemTextA", {dlg, 100, BUF, 64}) == 7 && mem.read_cstr(BUF) == "initial");
            CHECK(route(c, "GetDlgItemTextA", {dlg, 100, BUF, 4}) == 3 && mem.read_cstr(BUF) == "ini");
            CHECK(route(c, "GetDlgItemTextW", {dlg, 100, BUF, 64}) == 7 && guest.wstr(BUF) == u"initial");
            CHECK(route(c, "GetDlgItemTextW", {dlg, 100, BUF, 1}) == 0 && guest.wstr(BUF).empty());
            guest.set_last_error(0); CHECK(route(c, "GetDlgItemTextA", {dlg, 999, BUF, 8}) == 0 && err() == 1421 && mem.read_cstr(BUF).empty());
            CHECK(route(c, "SetDlgItemTextA", {dlg, 100, A("caf\xE9")}) == 1 && route(c, "GetDlgItemTextW", {dlg, 100, BUF, 16}) == 4 && guest.wstr(BUF) == u"caf\u00E9");
            CHECK(route(c, "SetDlgItemTextW", {dlg, 100, W(u"wide\u20AC")}) == 1 && route(c, "GetDlgItemTextA", {dlg, 100, BUF, 16}) == 5 && mem.read_cstr(BUF) == "wide?");
            CHECK(route(c, "GetWindowTextW", {ctl_edit, BUF, 16}) == 5 && route(c, "GetWindowTextLengthA", {ctl_edit}) == 5 && route(c, "GetWindowTextLengthW", {ctl_edit}) == 5);
            CHECK(route(c, "SetWindowTextA", {ctl_edit, A("by hwnd")}) == 1 && route(c, "GetWindowTextA", {ctl_edit, BUF, 64}) == 7 && mem.read_cstr(BUF) == "by hwnd");
            CHECK(route(c, "SetWindowTextW", {dlg, W(u"Caption")}) == 1 && route(c, "GetWindowTextW", {dlg, BUF, 64}) == 7 && guest.wstr(BUF) == u"Caption");
            CHECK(route(c, "SendMessageA", {ctl_edit, 0x000C, 0, A("sent")}) == 1 && route(c, "SendMessageA", {ctl_edit, 0x000E, 0, 0}) == 4);
            CHECK(route(c, "SendMessageW", {ctl_edit, 0x000D, 16, BUF}) == 4 && guest.wstr(BUF) == u"sent");
            CHECK(route(c, "SendDlgItemMessageA", {dlg, 100, 0x000D, 3, BUF}) == 2 && mem.read_cstr(BUF) == "se");
            CHECK(route(c, "SetDlgItemTextA", {dlg, 100, A("initial")}) == 1);
            // combo box
            const char* modes[] = {"640x480", "800x600", "1024x768"};
            for (uint32_t i = 0; i < 3; ++i) {
                CHECK(route(c, "SendDlgItemMessageA", {dlg, 110, 0x0143, 0, A(modes[i])}) == i);
                CHECK(route(c, "SendDlgItemMessageA", {dlg, 110, 0x0151, i, 100 + i}) == 0);
            }
            CHECK(route(c, "SendMessageA", {ctl_combo, 0x0146, 0, 0}) == 3 && route(c, "SendMessageA", {ctl_combo, 0x0147, 0, 0}) == NEG1);
            CHECK(route(c, "SendMessageA", {ctl_combo, 0x014C, NEG1, A("80")}) == 1 && route(c, "SendMessageA", {ctl_combo, 0x014C, 1, A("80")}) == 1);  // wraps back to the only match
            CHECK(route(c, "SendMessageA", {ctl_combo, 0x0158, NEG1, A("800X600")}) == 1 && route(c, "SendMessageA", {ctl_combo, 0x0158, NEG1, A("800")}) == NEG1);
            CHECK(route(c, "SendMessageA", {ctl_combo, 0x014D, NEG1, A("1024")}) == 2 && route(c, "SendMessageA", {ctl_combo, 0x0147, 0, 0}) == 2);
            CHECK(route(c, "SendMessageA", {ctl_combo, 0x014E, 1, 0}) == 1 && route(c, "GetWindowTextA", {ctl_combo, BUF, 32}) == 7 && mem.read_cstr(BUF) == "800x600");
            CHECK(route(c, "SendMessageA", {ctl_combo, 0x0149, 2, 0}) == 8 && route(c, "SendMessageA", {ctl_combo, 0x0148, 2, BUF}) == 8 && mem.read_cstr(BUF) == "1024x768");
            CHECK(route(c, "SendMessageW", {ctl_combo, 0x0148, 0, BUF}) == 7 && guest.wstr(BUF) == u"640x480");
            CHECK(route(c, "SendMessageA", {ctl_combo, 0x0150, 1, 0}) == 101 && route(c, "SendMessageA", {ctl_combo, 0x0150, 9, 0}) == NEG1);
            CHECK(route(c, "SendMessageA", {ctl_combo, 0x014A, 0, A("320x200")}) == 0 && route(c, "SendMessageA", {ctl_combo, 0x0147, 0, 0}) == 2);  // the selection follows its item
            CHECK(route(c, "SendMessageA", {ctl_combo, 0x0144, 0, 0}) == 3 && route(c, "SendMessageA", {ctl_combo, 0x0147, 0, 0}) == 1);
            CHECK(route(c, "SendMessageA", {ctl_combo, 0x0144, 7, 0}) == NEG1 && route(c, "SendMessageA", {ctl_combo, 0x014E, 9, 0}) == NEG1 && route(c, "SendMessageA", {ctl_combo, 0x0147, 0, 0}) == NEG1);
            CHECK(route(c, "SendMessageA", {ctl_combo, 0x014A, 9, A("x")}) == NEG1 && route(c, "SendMessageA", {ctl_combo, 0x014A, 3, A("tail")}) == 3);
            CHECK(route(c, "SendMessageA", {ctl_combo, 0x014E, 1, 0}) == 1);
            // list box
            for (uint32_t i = 0; i < 3; ++i) CHECK(route(c, "SendMessageA", {ctl_list, 0x0180, 0, A(i == 0 ? "alpha" : i == 1 ? "beta" : "gamma")}) == i);
            CHECK(route(c, "SendMessageA", {ctl_list, 0x0181, 1, A("between")}) == 1 && route(c, "SendMessageA", {ctl_list, 0x018B, 0, 0}) == 4);
            CHECK(route(c, "SendMessageA", {ctl_list, 0x019A, 2, 77}) == 0 && route(c, "SendMessageA", {ctl_list, 0x0199, 2, 0}) == 77);
            CHECK(route(c, "SendMessageA", {ctl_list, 0x0186, 3, 0}) == 3 && route(c, "SendMessageA", {ctl_list, 0x0188, 0, 0}) == 3);
            CHECK(route(c, "SendMessageA", {ctl_list, 0x018A, 3, 0}) == 5 && route(c, "SendMessageA", {ctl_list, 0x0189, 3, BUF}) == 5 && mem.read_cstr(BUF) == "gamma");
            CHECK(route(c, "SendMessageA", {ctl_list, 0x018F, NEG1, A("BET")}) == 1 && route(c, "SendMessageA", {ctl_list, 0x01A2, NEG1, A("BETA")}) == 2);
            CHECK(route(c, "SendMessageA", {ctl_list, 0x018C, NEG1, A("alp")}) == 0 && route(c, "SendMessageA", {ctl_list, 0x0188, 0, 0}) == 0);
            CHECK(route(c, "SendMessageA", {ctl_list, 0x0182, 0, 0}) == 3 && route(c, "SendMessageA", {ctl_list, 0x0188, 0, 0}) == NEG1);
            CHECK(route(c, "SendMessageA", {ctl_list, 0x0184, 0, 0}) == 0 && route(c, "SendMessageA", {ctl_list, 0x018B, 0, 0}) == 0);
            // buttons
            CHECK(route(c, "SendMessageA", {ctl_check, 0x00F0, 0, 0}) == 0 && route(c, "SendMessageA", {ctl_check, 0x00F1, 1, 0}) == 0 && route(c, "IsDlgButtonChecked", {dlg, 112}) == 1);
            CHECK(route(c, "CheckDlgButton", {dlg, 112, 0}) == 1 && route(c, "SendDlgItemMessageA", {dlg, 112, 0x00F0, 0, 0}) == 0);
            guest.set_last_error(0); CHECK(route(c, "CheckDlgButton", {dlg, 112, 7}) == 0 && err() == 87 && route(c, "CheckDlgButton", {dlg, 999, 1}) == 0 && err() == 1421);
            CHECK(route(c, "CheckRadioButton", {dlg, 113, 114, 113}) == 1 && route(c, "IsDlgButtonChecked", {dlg, 113}) == 1 && route(c, "IsDlgButtonChecked", {dlg, 114}) == 0);
            CHECK(route(c, "CheckRadioButton", {dlg, 113, 114, 114}) == 1 && route(c, "IsDlgButtonChecked", {dlg, 113}) == 0 && route(c, "IsDlgButtonChecked", {dlg, 114}) == 1);
            guest.set_last_error(0); CHECK(route(c, "CheckRadioButton", {dlg, 113, 114, 200}) == 0 && err() == 1421 && route(c, "IsDlgButtonChecked", {dlg, 999}) == 0 && err() == 1421);
            CHECK(route(c, "SendMessageA", {ctl_check, 0x00F5, 0, 0}) == 0 && seen.clicks == 1 && seen.last_click_wp == 112 && seen.last_click_lp == ctl_check && route(c, "IsDlgButtonChecked", {dlg, 112}) == 1);  // BM_CLICK toggles and notifies
            CHECK(route(c, "CheckDlgButton", {dlg, 112, 1}) == 1);
            // trackbar
            CHECK(route(c, "SendDlgItemMessageA", {dlg, 120, 0x0405, 1, 42}) == 0 && route(c, "SendDlgItemMessageA", {dlg, 120, 0x0400, 0, 0}) == 42);
            // window operations on tokens
            CHECK(route(c, "IsWindow", {dlg}) == 1 && route(c, "IsWindow", {ctl_edit}) == 1 && route(c, "IsWindow", {0xDB0FFFFFu}) == 0);
            CHECK(route(c, "ShowWindow", {ctl_edit, 0}) == 1 && route(c, "EnableWindow", {ctl_edit, 0}) == 1 && route(c, "SetWindowPos", {ctl_edit, 0, 1, 2, 3, 4, 0}) == 1);
            CHECK(route(c, "MoveWindow", {ctl_edit, 1, 2, 3, 4, 1}) == 1 && route(c, "UpdateWindow", {dlg}) == 1 && route(c, "InvalidateRect", {ctl_edit, 0, 0}) == 1 && route(c, "SetFocus", {ctl_edit}) == dlg);
            // hostile guests
            guest.set_last_error(0); CHECK(route(c, "SendMessageA", {ctl_edit, 0x000D, 16, 0xFFFF0000u}) == 0 && err() == 998);
            guest.set_last_error(0); CHECK(route(c, "SendMessageA", {ctl_edit, 0x000C, 0, 0xFFFF0000u}) == 0 && err() == 998);
            CHECK(route(c, "SendMessageA", {ctl_combo, 0x0143, 0, 0xFFFF0000u}) == NEG1 && route(c, "SendMessageA", {ctl_combo, 0x0143, 0, 0}) == NEG1 && route(c, "SendMessageA", {ctl_combo, 0x0148, 0, 0xFFFF0000u}) == NEG1);
            std::vector<uint8_t> filler(0x20000, 'A'); mem.write_bytes(BIG, filler.data(), uint32_t(filler.size()));
            CHECK(route(c, "SendMessageA", {ctl_edit, 0x000C, 0, BIG}) == 1 && route(c, "SendMessageA", {ctl_edit, 0x000E, 0, 0}) == 32768);  // unterminated: cut, not unbounded
            CHECK(route(c, "SendMessageW", {ctl_edit, 0x000C, 0, BIG}) == 1 && route(c, "SendMessageA", {ctl_edit, 0x000E, 0, 0}) == 32768);
            guest.set_last_error(0); CHECK(route(c, "SendMessageA", {ctl_edit, 0x000C, 0, BIG + 0x1FFF0}) == 0 && err() == 998);  // runs into the unmapped page
            CHECK(route(c, "SendMessageA", {ctl_edit, 0x000C, 0, A("initial")}) == 1);
            CHECK(route(c, "SendMessageA", {ctl_combo, 0x014B, 0, 0}) == 0 && route(c, "SendMessageA", {ctl_combo, 0x0146, 0, 0}) == 0);
            uint32_t added = 0, last = 0, text = A("item");
            for (uint32_t i = 0; i < 4100; ++i) { last = route(c, "SendMessageA", {ctl_list, 0x0180, 0, text}); if (last < SPACE) ++added; }
            CHECK(added == 4096 && last == SPACE && route(c, "SendMessageA", {ctl_list, 0x018B, 0, 0}) == 4096);  // capped, with LB_ERRSPACE
            CHECK(route(c, "SendMessageA", {ctl_combo, 0x0143, 0, text}) == SPACE);                               // the cap is per dialog
            route(c, "SendMessageA", {ctl_list, 0x0184, 0, 0});
            CHECK(route(c, "SendMessageA", {ctl_combo, 0x0143, 0, A("640x480")}) == 0 && route(c, "SendMessageA", {ctl_combo, 0x0143, 0, A("800x600")}) == 1 && route(c, "SendMessageA", {ctl_combo, 0x0151, 1, 8}) == 0 && route(c, "SendMessageA", {ctl_combo, 0x014E, 1, 0}) == 1);
            return 1;
        }
        if (msg == 0x0111) {  // WM_COMMAND
            if (lp == ctl_check && wp == 112) { ++seen.clicks; seen.last_click_wp = wp; seen.last_click_lp = lp; return 1; }
            CHECK(wp == 1 && dlg == seen.init_dlg);
            seen.ok_dlg = dlg; seen.ok_ctl = lp; seen.ok_wp = wp;
            uint32_t len = route(c, "GetDlgItemTextW", {dlg, 100, BUF, 32});
            seen.edit = guest.wstr(BUF); CHECK(len == seen.edit.size());
            seen.cursel = route(c, "SendDlgItemMessageW", {dlg, 110, 0x0147, 0, 0});
            seen.data = route(c, "SendDlgItemMessageW", {dlg, 110, 0x0150, seen.cursel, 0});
            seen.checked = route(c, "IsDlgButtonChecked", {dlg, 112});
            seen.trackpos = route(c, "SendDlgItemMessageW", {dlg, 120, 0x0400, 0, 0});
            CHECK(route(c, "EndDialog", {dlg, 7}) == 1);
            return 1;
        }
        return 0;
    };
    host.err.clear();
    guest.set_last_error(0);
    CHECK(dialog_a(101, 0xCAFE) == 7);
    CHECK(seen.init_param == 0xCAFE && seen.init_ctl == seen.init_dlg + 1 && seen.ok_dlg == seen.init_dlg && seen.ok_wp == 1 && seen.ok_ctl == seen.init_ctl);  // IDOK is the first control here
    CHECK(seen.edit == u"initial" && seen.cursel == 1 && seen.data == 8 && seen.checked == 1 && seen.trackpos == 42);
    CHECK(empty() && host.next_headless_token > seen.init_ctl);  // the allocator moves on instead of restarting
    CHECK(host.err == "x86 user32 dialog headless: DialogBoxParamA template=#101 pressed=1 result=7\n");
    CHECK(dialog_a(101, 0) == 7 && occurrences(host.err, "template=#101") == 1);  // logged once per template

    // ---- the default button policy and the end of the dialog ----
    std::vector<std::pair<uint32_t, uint32_t>> commands;  // (wParam, lParam) of every WM_COMMAND the procedure saw
    uint32_t init_ctl = 77, destroys = 0;
    auto reset_seen = [&]() { commands.clear(); init_ctl = 77; destroys = 0; };
    auto ending = [&](uint32_t end_on, uint32_t value) -> Hook {  // ends the dialog when it gets WM_COMMAND `end_on`
        return [&, end_on, value](Cpu& c, uint32_t dlg, uint32_t msg, uint32_t wp, uint32_t lp) -> uint32_t {
            if (msg == 0x0110) init_ctl = wp;
            if (msg == 0x0002) ++destroys;
            if (msg == 0x0111) { commands.emplace_back(wp, lp); if (wp == end_on) route(c, "EndDialog", {dlg, value}); }
            return 0;
        };
    };
    host.err.clear(); reset_seen(); hook = ending(2, 0);
    CHECK(dialog_a(106, 0) == 0 && commands.size() == 2 && commands[0].first == 1 && commands[1].first == 2 && commands[1].second != 0 && destroys == 1 && empty());  // no default push button: IDOK, then IDCANCEL
    CHECK(host.err == "x86 user32 dialog headless: DialogBoxParamA template=#106 pressed=2 result=0\n");
    host.err.clear(); reset_seen(); hook = ending(2, 3);
    CHECK(dialog_a(107, 0) == 3 && commands.size() == 1 && commands[0].first == 2 && commands[0].second != 0 && destroys == 1);  // no IDOK: the IDCANCEL control
    host.err.clear(); reset_seen(); hook = ending(99, 0);
    CHECK(dialog_a(108, 0) == NEG1 && commands.size() == 2 && commands[0] == std::make_pair(1u, 0u) && commands[1] == std::make_pair(2u, 0u) && destroys == 1 && empty());  // no buttons at all
    CHECK(host.err == "x86 user32 dialog headless: DialogBoxParamA template=#108 pressed=2 dialog not ended\n");
    reset_seen(); hook = ending(99, 0);
    CHECK(dialog_a(109, 0) == NEG1 && init_ctl == 0 && commands.size() == 2);  // no controls: WM_INITDIALOG gets a NULL control
    reset_seen(); hook = ending(1, uint32_t(-5));
    CHECK(route(cpu, "DialogBoxParamA", {base, 102, 0, proc, 0}) == uint32_t(-5) && commands.size() == 1 && commands[0].first == 1);  // DLGTEMPLATEEX with a shell font; a negative result survives
    CHECK(host.err.find("template=#102 pressed=1 result=-5\n") != std::string::npos);
    reset_seen();
    hook = [&](Cpu& c, uint32_t dlg, uint32_t msg, uint32_t, uint32_t) -> uint32_t { if (msg == 0x0110) route(c, "EndDialog", {dlg, 5}); if (msg == 0x0111) ++destroys; return 0; };
    CHECK(dialog_a(106, 0) == 5 && destroys == 0);  // ended in WM_INITDIALOG: no WM_COMMAND
    hook = [&](Cpu&, uint32_t, uint32_t msg, uint32_t, uint32_t) -> uint32_t { if (msg == 0x0110) throw Fault(FaultKind::AccessViolation, 0, 0, "dialog procedure fault"); return 0; };
    bool faulted = false;
    try { dialog_a(101, 0); } catch (const Fault&) { faulted = true; }
    CHECK(faulted && empty());  // a Fault still frees every token
    reset_seen();
    hook = [&](Cpu& c, uint32_t, uint32_t msg, uint32_t, uint32_t) -> uint32_t { if (msg == 0x0110) c.exited = true; else ++destroys; return 0; };
    CHECK(dialog_a(101, 0) == NEG1 && destroys == 0 && empty());  // the process exited inside the procedure
    cpu.exited = false;

    // ---- nested modal dialogs ----
    {
        uint32_t outer = 0, inner = 0, inner_result = 0, alive = 0; bool outer_ended = true;
        hook = [&](Cpu& c, uint32_t dlg, uint32_t msg, uint32_t wp, uint32_t lp) -> uint32_t {
            if (msg == 0x0110 && lp == 1) {
                outer = dlg;
                host.next_headless_token = dlg;  // point the allocator at live tokens: it must skip them
                inner_result = route(c, "DialogBoxParamA", {0, 107, dlg, proc, 2});
                outer_ended = host.headless_dlgs.at(outer).ended;  // the inner EndDialog did not end this one
            } else if (msg == 0x0110) {
                inner = dlg; alive = uint32_t(host.headless_dlgs.size());
            } else if (msg == 0x0111 && dlg == inner) {
                CHECK(wp == 2);
                route(c, "EndDialog", {dlg, 33});
            } else if (msg == 0x0111 && dlg == outer) {
                route(c, "EndDialog", {dlg, inner_result + 1});
            }
            return 0;
        };
        CHECK(dialog_a(106, 1) == 34 && inner_result == 33 && !outer_ended && alive == 2 && inner == outer + 3 && empty());  // outer and its two controls were skipped
    }

    // ---- dialog tokens answer the text messages ----
    hook = [&](Cpu& c, uint32_t dlg, uint32_t msg, uint32_t, uint32_t) -> uint32_t {
        if (msg != 0x0110) return 0;
        CHECK(route(c, "SendMessageA", {dlg, 0x000E, 0, 0}) == 8 && route(c, "SendMessageW", {dlg, 0x000D, 16, BUF}) == 8 && guest.wstr(BUF) == u"Settings");
        CHECK(route(c, "SendMessageA", {dlg, 0x000C, 0, A("Caption A")}) == 1 && route(c, "SendMessageA", {dlg, 0x000E, 0, 0}) == 9);
        CHECK(route(c, "GetWindowTextA", {dlg, BUF, 32}) == 9 && mem.read_cstr(BUF) == "Caption A" && route(c, "GetWindowTextLengthW", {dlg}) == 9);
        CHECK(route(c, "SendMessageW", {dlg, 0x000C, 0, W(u"Wide\u20AC")}) == 1 && route(c, "SendMessageW", {dlg, 0x000D, 16, BUF}) == 5 && guest.wstr(BUF) == u"Wide\u20AC");
        CHECK(route(c, "SendMessageA", {dlg, 0x000D, 16, BUF}) == 5 && mem.read_cstr(BUF) == "Wide?");
        CHECK(route(c, "SendMessageA", {dlg, 0x000D, 3, BUF}) == 2 && mem.read_cstr(BUF) == "Wi");
        CHECK(route(c, "SetWindowTextA", {dlg, A("Via API")}) == 1 && route(c, "SendMessageA", {dlg, 0x000D, 32, BUF}) == 7 && mem.read_cstr(BUF) == "Via API");
        CHECK(route(c, "SendMessageA", {dlg, 0x00F0, 0, 0}) == 0 && route(c, "SendMessageA", {dlg, 0x0143, 0, A("x")}) == 0);  // other messages: 0
        guest.set_last_error(0); CHECK(route(c, "SendMessageA", {dlg, 0x000D, 16, 0xFFFF0000u}) == 0 && err() == 998);
        guest.set_last_error(0); CHECK(route(c, "SendMessageA", {dlg, 0x000C, 0, 0xFFFF0000u}) == 0 && err() == 998);
        route(c, "EndDialog", {dlg, 1});
        return 1;
    };
    CHECK(dialog_a(106, 0) == 1 && empty());

    // ---- BM_CLICK on an automatic radio button clears the radios of its WS_GROUP run only ----
    hook = [&](Cpu& c, uint32_t dlg, uint32_t msg, uint32_t, uint32_t) -> uint32_t {
        if (msg != 0x0110) return 0;
        auto on = [&](uint32_t id) { return route(c, "IsDlgButtonChecked", {dlg, id}); };
        auto click = [&](uint32_t id) { route(c, "SendDlgItemMessageA", {dlg, id, 0x00F5, 0, 0}); };
        for (uint32_t id : {202u, 207u, 204u, 205u}) route(c, "SendDlgItemMessageA", {dlg, id, 0x00F1, 1, 0});
        click(201);  // first group: A B C and the plain radio R; second group: D E
        CHECK(on(201) == 1 && on(202) == 0 && on(203) == 0 && on(207) == 0 && on(204) == 1 && on(205) == 1);
        click(205);
        CHECK(on(205) == 1 && on(204) == 0 && on(201) == 1);
        click(203);  // the middle of a run
        CHECK(on(203) == 1 && on(201) == 0 && on(202) == 0 && on(205) == 1 && on(204) == 0);
        click(204);
        CHECK(on(204) == 1 && on(205) == 0 && on(203) == 1);
        click(208);  // a push button changes nothing
        CHECK(on(208) == 0 && on(203) == 1 && on(204) == 1);
        route(c, "EndDialog", {dlg, 1});
        return 1;
    };
    CHECK(dialog_a(110, 0) == 1 && empty());

    // ---- handles are not reused straight away ----
    {
        std::vector<uint32_t> tokens;
        hook = [&](Cpu& c, uint32_t dlg, uint32_t msg, uint32_t, uint32_t) -> uint32_t {
            if (msg != 0x0110) return 0;
            tokens.push_back(dlg); tokens.push_back(route(c, "GetDlgItem", {dlg, 1})); tokens.push_back(route(c, "GetDlgItem", {dlg, 2}));
            route(c, "EndDialog", {dlg, 1});
            return 1;
        };
        CHECK(dialog_a(106, 0) == 1 && dialog_a(106, 0) == 1 && tokens.size() == 6);
        if (tokens.size() == 6) {
            for (size_t i = 0; i < 3; ++i) for (size_t j = 3; j < 6; ++j) CHECK(tokens[i] != tokens[j]);  // a closed dialog's handles do not alias the next dialog's
            CHECK(tokens[3] > tokens[0]);
        }
        tokens.clear();
        host.next_headless_token = 0xDBFFFFFEu;  // the range wraps instead of leaving 0xDB000000..0xDBFFFFFF
        CHECK(dialog_a(106, 0) == 1 && tokens.size() == 3 && tokens[0] == 0xDBFFFFFEu && tokens[1] == 0xDBFFFFFFu && tokens[2] == 0xDB000000u && host.next_headless_token == 0xDB000001u && empty());
    }

    // ---- DialogBoxParamW, named and "#N" templates ----
    host.err.clear(); reset_seen(); hook = ending(1, 21);
    CHECK(route(cpu, "DialogBoxParamW", {0, W(u"DLGNAMED"), 0, proc, 0}) == 21 && host.err == "x86 user32 dialog headless: DialogBoxParamW template=DLGNAMED pressed=1 result=21\n");
    CHECK(route(cpu, "DialogBoxParamA", {0, A("DLGNAMED"), 0, proc, 0}) == 21 && occurrences(host.err, "template=DLGNAMED") == 2);  // one line per name and template
    CHECK(route(cpu, "DialogBoxParamA", {0, A("DLGNAMED"), 0, proc, 0}) == 21 && occurrences(host.err, "template=DLGNAMED") == 2);
    CHECK(route(cpu, "DialogBoxParamW", {base, W(u"#102"), 0, proc, 0}) == 21 && host.err.find("DialogBoxParamW template=#102 pressed=1 result=21\n") != std::string::npos);
    guest.set_last_error(0); CHECK(route(cpu, "DialogBoxParamW", {0, W(u"dlgnamed"), 0, proc, 0}) == NEG1 && err() == 1814 && empty());  // resource names are case sensitive here, as in FindResource

    // ---- everything else falls through unchanged ----
    guest.set_last_error(0); CHECK(route(cpu, "EndDialog", {0x1234, 1}) == 0 && err() == 120);  // the route registered before
    CHECK(route(cpu, "GetDlgItem", {0x1234, 1}) == 0);
    guest.set_last_error(0); CHECK(route(cpu, "GetDlgCtrlID", {0x1234}) == 0 && err() == 120);
    CHECK(route(cpu, "IsWindow", {0xDB000001u}) == 0 && route(cpu, "SendMessageA", {0xDB000001u, 0x000E, 0, 0}) == 0 && route(cpu, "GetWindowTextLengthA", {0xDB000001u}) == 0);
    host.window_handles[0x1111] = 0xaaaa;
    host.window_call = [](Host::WindowCall& q) { if (q.name == "IsWindow") { q.result = 1; q.supported = true; } };
    CHECK(route(cpu, "IsWindow", {0x1111}) == 1);  // a native window still reaches the host

    std::printf("x86-dialog-headless: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
