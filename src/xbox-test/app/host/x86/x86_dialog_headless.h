// SPDX-License-Identifier: GPL-3.0-or-later
// Headless modal dialogs for the PE32 x86 guest. DialogBoxParamA/W loads the RT_DIALOG template (DLGTEMPLATE or
// DLGTEMPLATEEX), builds a small in-memory control model (no native window is created), runs the guest dialog
// procedure (WM_INITDIALOG, then the default button as WM_COMMAND, then IDCANCEL, then WM_DESTROY) and returns what the
// procedure passed to EndDialog. The dialog and control handles are tokens from 0xDB000000, never a native window.
//
// The companion user32 routes (EndDialog, GetDlgItem, CheckDlgButton, SendDlgItemMessage, GetWindowText, ...) look the
// token up in Host::headless_dlgs and Host::headless_ctls first and otherwise run the route that was registered before,
// so native windows keep their behaviour. register_dialog_headless() must run after register_u32_tail().
//
// Limits: every template read is bounds-checked in 64-bit arithmetic and fails closed with -1; a template holds at most
// 512 controls, a dialog at most 4096 list and combo items of at most 1024 characters, and a text at most 32768.
// CreateDialogParam and DialogBoxIndirectParam are not served here.
#pragma once
#include <algorithm>
#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>
#include "x86_guest.h"
namespace x86 {
namespace dialog_headless {

constexpr uint32_t kErrNoAccess = 998, kErrInvalidParameter = 87, kErrNoMemory = 8, kErrInvalidWindow = 1400,
    kErrControlNotFound = 1421, kErrResourceTypeNotFound = 1813, kErrResourceNameNotFound = 1814;
constexpr uint32_t kTokenBase = 0xDB000000u, kTokenLimit = 0xDC000000u, kRtDialog = 5u;
constexpr uint32_t kMaxControls = 512, kMaxItems = 4096, kMaxItemChars = 1024, kMaxTextChars = 32768,
    kMaxTemplateBytes = 1u << 20;
constexpr uint32_t kCbErr = 0xFFFFFFFFu, kCbErrSpace = 0xFFFFFFFEu;

constexpr uint32_t kWmDestroy = 0x0002, kWmSetText = 0x000C, kWmGetText = 0x000D, kWmGetTextLength = 0x000E,
    kWmInitDialog = 0x0110, kWmCommand = 0x0111, kBmGetCheck = 0x00F0, kBmSetCheck = 0x00F1, kBmClick = 0x00F5,
    kTbmGetPos = 0x0400, kTbmSetPos = 0x0405;
// ComboBox and ListBox share one list model; each message maps to the same Op.
enum class Op { None, Add, Insert, Delete, Reset, Count, GetCurSel, SetCurSel, GetText, GetTextLen, Find, Select, GetData, SetData, FindExact };
inline Op combo_op(uint32_t msg) {
    switch (msg) {
        case 0x0143: return Op::Add;      case 0x0144: return Op::Delete;   case 0x0146: return Op::Count;
        case 0x0147: return Op::GetCurSel; case 0x0148: return Op::GetText;  case 0x0149: return Op::GetTextLen;
        case 0x014A: return Op::Insert;   case 0x014B: return Op::Reset;    case 0x014C: return Op::Find;
        case 0x014D: return Op::Select;   case 0x014E: return Op::SetCurSel; case 0x0150: return Op::GetData;
        case 0x0151: return Op::SetData;  case 0x0158: return Op::FindExact; default: return Op::None;
    }
}
inline Op list_op(uint32_t msg) {
    switch (msg) {
        case 0x0180: return Op::Add;      case 0x0181: return Op::Insert;   case 0x0182: return Op::Delete;
        case 0x0184: return Op::Reset;    case 0x0186: return Op::SetCurSel; case 0x0188: return Op::GetCurSel;
        case 0x0189: return Op::GetText;  case 0x018A: return Op::GetTextLen; case 0x018B: return Op::Count;
        case 0x018C: return Op::Select;   case 0x018F: return Op::Find;     case 0x0199: return Op::GetData;
        case 0x019A: return Op::SetData;  case 0x01A2: return Op::FindExact; default: return Op::None;
    }
}

using HeadlessCtl = Host::HeadlessCtl;
using HeadlessDlg = Host::HeadlessDlg;
using Items = decltype(HeadlessCtl::items);

enum class Kind { Other, Button, Edit, Static, ListBox, ComboBox, Trackbar };
inline char16_t fold(char16_t ch) { return (ch >= u'A' && ch <= u'Z') ? char16_t(ch + 32) : ch; }
// ASCII case-insensitive equality, as window class names and list strings compare.
inline bool ieq16(const std::u16string& a, const std::u16string& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) if (fold(a[i]) != fold(b[i])) return false;
    return true;
}
inline bool ieq(const std::u16string& a, const char* b) { return ieq16(a, std::u16string(b, b + std::char_traits<char>::length(b))); }
inline Kind kind_of(const std::u16string& cls) {
    if (ieq(cls, "button")) return Kind::Button;
    if (ieq(cls, "edit")) return Kind::Edit;
    if (ieq(cls, "static")) return Kind::Static;
    if (ieq(cls, "listbox")) return Kind::ListBox;
    if (ieq(cls, "combobox")) return Kind::ComboBox;
    if (ieq(cls, "msctls_trackbar32")) return Kind::Trackbar;
    return Kind::Other;
}
inline std::u16string atom_class(uint32_t atom) {
    switch (atom) {
        case 0x80: return u"Button";    case 0x81: return u"Edit";     case 0x82: return u"Static";
        case 0x83: return u"ListBox";   case 0x84: return u"ScrollBar"; case 0x85: return u"ComboBox";
        default: return std::u16string();
    }
}

// ---- template parsing ----
struct Item { int32_t id = 0; uint32_t style = 0; std::u16string cls, text; };
struct Template { std::u16string title; std::vector<Item> items; };

struct SzOrOrd { bool ordinal = false; uint32_t id = 0; std::u16string text; };
// Cursor over the template bytes. Offsets are 64-bit; the first read past the end sets `bad` and every later read
// returns 0, so a truncated template never reads outside the buffer.
struct Reader {
    const std::vector<uint8_t>& bytes;
    uint64_t off = 0;
    bool bad = false;
    explicit Reader(const std::vector<uint8_t>& b) : bytes(b) {}
    bool need(uint64_t n) {
        if (bad || off + n > bytes.size()) { bad = true; return false; }
        return true;
    }
    uint32_t u16() {
        if (!need(2)) return 0;
        const size_t at = static_cast<size_t>(off);
        off += 2;
        return uint32_t(bytes[at]) | uint32_t(bytes[at + 1]) << 8;
    }
    uint32_t u32() { const uint32_t lo = u16(); return lo | u16() << 16; }
    void skip(uint64_t n) { if (need(n)) off += n; }
    void align4() {
        const uint64_t aligned = (off + 3u) & ~uint64_t(3);
        if (bad || aligned > bytes.size()) bad = true; else off = aligned;
    }
    std::u16string wstr() {
        std::u16string s;
        for (;;) {
            if (!need(2)) return s;
            const uint32_t ch = u16();
            if (!ch) return s;
            if (s.size() >= kMaxTextChars) { bad = true; return s; }
            s.push_back(char16_t(ch));
        }
    }
    SzOrOrd sz_or_ord() {
        SzOrOrd r;
        if (!need(2)) return r;
        const uint32_t first = u16();
        if (first == 0) return r;
        if (first == 0xFFFFu) { r.ordinal = true; r.id = u16(); return r; }
        off -= 2;
        r.text = wstr();
        return r;
    }
};

// DLGTEMPLATEEX when dlgVer == 1 and signature == 0xFFFF, DLGTEMPLATE otherwise. False for a truncated template or
// one with more than kMaxControls items.
inline bool parse_template(const std::vector<uint8_t>& bytes, Template& out) {
    Reader r(bytes);
    const uint32_t first = r.u16(), second = r.u16();
    const bool ex = first == 1u && second == 0xFFFFu;
    uint32_t style = 0;
    if (ex) { r.skip(4); r.skip(4); style = r.u32(); }  // helpID, exStyle, style
    else { style = first | second << 16; r.skip(4); }   // the style words just read, then exStyle
    const uint32_t count = r.u16();
    r.skip(8);                                          // x, y, cx, cy
    if (r.bad || count > kMaxControls) return false;
    static_cast<void>(r.sz_or_ord());                   // menu
    static_cast<void>(r.sz_or_ord());                   // window class
    out.title = r.wstr();
    if (style & 0x40u) { r.skip(ex ? 6 : 2); static_cast<void>(r.wstr()); }  // DS_SETFONT and DS_SHELLFONT: size, (weight, italic, charset,) face
    for (uint32_t i = 0; i < count && !r.bad; ++i) {
        r.align4();
        Item item;
        if (ex) { r.skip(8); item.style = r.u32(); r.skip(8); item.id = static_cast<int32_t>(r.u32()); }  // helpID, exStyle, style, rect, id
        else { item.style = r.u32(); r.skip(4); r.skip(8); item.id = static_cast<int32_t>(static_cast<int16_t>(r.u16())); }
        const SzOrOrd cls = r.sz_or_ord();
        item.cls = cls.ordinal ? atom_class(cls.id) : cls.text;
        const SzOrOrd title = r.sz_or_ord();
        if (!title.ordinal) item.text = title.text;
        r.skip(r.u16());                                // creation data
        if (r.bad) return false;
        out.items.push_back(std::move(item));
    }
    return !r.bad;
}

// ---- guest memory text ----
// A bounded read of a NUL-terminated string: an unreadable address fails, a string without a NUL inside `limit`
// characters is cut there. ANSI strings are Latin-1.
inline bool read_text(Cpu& c, uint32_t addr, bool wide, uint32_t limit, std::u16string& out) {
    out.clear();
    if (!addr) return false;
    const uint32_t unit = wide ? 2u : 1u;
    for (uint32_t i = 0; i < limit; ++i) {
        const uint64_t at = uint64_t(addr) + uint64_t(i) * unit;
        if (at + unit > 0x100000000ull || !c.mem.range_accessible(uint32_t(at), unit, PROT_R)) return false;
        const uint32_t ch = c.mem.r(uint32_t(at), unit);
        if (!ch) return true;
        out.push_back(char16_t(ch));
    }
    return true;
}
// Writes at most capacity - 1 characters of `text` and a NUL terminator; `copied` is the character count written.
inline bool write_text(Cpu& c, uint32_t addr, bool wide, const std::u16string& text, uint32_t capacity, uint32_t& copied) {
    copied = 0;
    if (!addr || !capacity) return true;
    const uint32_t unit = wide ? 2u : 1u;
    const uint32_t n = uint32_t(std::min<size_t>(text.size(), capacity - 1u));
    if (uint64_t(addr) + (uint64_t(n) + 1u) * unit > 0x100000000ull || !c.mem.range_accessible(addr, (n + 1u) * unit, PROT_W)) return false;
    std::vector<uint8_t> raw((size_t(n) + 1u) * unit, 0);
    for (uint32_t i = 0; i < n; ++i) {
        const char16_t ch = text[i];
        if (wide) { raw[size_t(i) * 2u] = uint8_t(ch & 0xFFu); raw[size_t(i) * 2u + 1u] = uint8_t(ch >> 8); }
        else raw[i] = ch > 0xFFu ? uint8_t('?') : uint8_t(ch);
    }
    c.mem.write_bytes(addr, raw.data(), uint32_t(raw.size()));
    copied = n;
    return true;
}

// ---- model lookups ----
inline bool is_headless(const Host& h, uint32_t token) { return h.headless_dlgs.count(token) != 0 || h.headless_ctls.count(token) != 0; }
inline uint32_t find_ctl(const Host& h, uint32_t dlg, int32_t id) {
    const auto d = h.headless_dlgs.find(dlg);
    if (d == h.headless_dlgs.end()) return 0;
    for (uint32_t token : d->second.ctls) {
        const auto k = h.headless_ctls.find(token);
        if (k != h.headless_ctls.end() && k->second.id == id) return token;
    }
    return 0;
}
// The text a window token owns: a control's text, a dialog's caption.
inline std::u16string* text_of(Host& h, uint32_t token) {
    const auto k = h.headless_ctls.find(token);
    if (k != h.headless_ctls.end()) return &k->second.text;
    const auto d = h.headless_dlgs.find(token);
    return d != h.headless_dlgs.end() ? &d->second.title : nullptr;
}
inline size_t dialog_items(const Host& h, uint32_t dlg) {
    size_t total = 0;
    const auto d = h.headless_dlgs.find(dlg);
    if (d == h.headless_dlgs.end()) return 0;
    for (uint32_t token : d->second.ctls) {
        const auto k = h.headless_ctls.find(token);
        if (k != h.headless_ctls.end()) total += k->second.items.size();
    }
    return total;
}

// The next token of 0xDB000000..0xDBFFFFFF. The counter only moves forward and wraps inside the range, skipping tokens
// that are still live, so the handle of a closed dialog does not alias the next one. 0 when the range is exhausted.
inline uint32_t alloc_token(Host& h) {
    for (uint32_t tries = 0; tries < kTokenLimit - kTokenBase; ++tries) {
        const uint32_t token = h.next_headless_token;
        h.next_headless_token = token + 1u >= kTokenLimit || token + 1u < kTokenBase ? kTokenBase : token + 1u;
        if (token >= kTokenBase && token < kTokenLimit && !is_headless(h, token)) return token;
    }
    return 0;
}

// Removes the dialog and its controls on every exit, a guest Fault or a process exit included.
struct Scope {
    Host& h;
    uint32_t dlg;
    ~Scope() {
        const auto d = h.headless_dlgs.find(dlg);
        if (d != h.headless_dlgs.end()) {
            for (uint32_t token : d->second.ctls) h.headless_ctls.erase(token);
            h.headless_dlgs.erase(d);
        }
    }
};

// ---- control messages ----
// The first item after `start` (-1 begins at 0) that matches, wrapping once; -1 when none does.
inline int32_t find_item(const Items& items, const std::u16string& needle, int32_t start, bool exact) {
    const int32_t n = int32_t(items.size());
    if (n == 0) return -1;
    if (start < -1 || start >= n) start = -1;
    for (int32_t step = 1; step <= n; ++step) {
        const int32_t i = (start + step + n) % n;
        const std::u16string& text = items[size_t(i)].first;
        if (exact ? ieq16(text, needle) : (text.size() >= needle.size() && ieq16(text.substr(0, needle.size()), needle))) return i;
    }
    return -1;
}

inline uint32_t list_message(Cpu& c, HeadlessCtl& ctl, bool combo, Op op, uint32_t wp, uint32_t lp, bool wide, Host& h) {
    Items& items = ctl.items;
    const int32_t slot = static_cast<int32_t>(wp);
    auto in_range = [&items](int32_t i) { return i >= 0 && size_t(i) < items.size(); };
    auto choose = [&ctl, combo, &items](int32_t i) { ctl.cursel = i; if (combo && i >= 0) ctl.text = items[size_t(i)].first; };
    std::u16string text;
    switch (op) {
        case Op::Add: case Op::Insert: {
            if (items.size() >= kMaxItems || dialog_items(h, ctl.dlg) >= kMaxItems) return kCbErrSpace;
            if (!read_text(c, lp, wide, kMaxItemChars, text)) return kCbErr;
            size_t at = items.size();
            if (op == Op::Insert && slot != -1) {
                if (slot < 0 || size_t(slot) > items.size()) return kCbErr;
                at = size_t(slot);
            }
            items.insert(items.begin() + std::ptrdiff_t(at), std::make_pair(text, 0u));
            if (ctl.cursel >= 0 && size_t(ctl.cursel) >= at) ++ctl.cursel;
            return uint32_t(at);
        }
        case Op::Delete:
            if (!in_range(slot)) return kCbErr;
            items.erase(items.begin() + std::ptrdiff_t(slot));
            if (ctl.cursel == slot) ctl.cursel = -1; else if (ctl.cursel > slot) --ctl.cursel;
            return uint32_t(items.size());
        case Op::Reset: items.clear(); ctl.cursel = -1; return 0;
        case Op::Count: return uint32_t(items.size());
        case Op::GetCurSel: return uint32_t(ctl.cursel);
        case Op::SetCurSel:
            if (!in_range(slot)) { ctl.cursel = -1; return kCbErr; }
            choose(slot);
            return uint32_t(slot);
        case Op::GetText: case Op::GetTextLen: {
            if (!in_range(slot)) return kCbErr;
            const std::u16string& item = items[size_t(slot)].first;
            if (op == Op::GetTextLen) return uint32_t(item.size());
            uint32_t copied = 0;
            if (!lp || !write_text(c, lp, wide, item, uint32_t(item.size()) + 1u, copied)) return kCbErr;
            return copied;
        }
        case Op::Find: case Op::FindExact: case Op::Select: {
            if (!read_text(c, lp, wide, kMaxItemChars, text)) return kCbErr;
            const int32_t found = find_item(items, text, slot, op == Op::FindExact);
            if (op == Op::Select && found >= 0) choose(found);
            return uint32_t(found);
        }
        case Op::GetData: return in_range(slot) ? items[size_t(slot)].second : kCbErr;
        case Op::SetData:
            if (!in_range(slot)) return kCbErr;
            items[size_t(slot)].second = lp;
            return 0;
        case Op::None: break;
    }
    return 0;
}

// One message to a control token. `wide` selects UTF-16 or Latin-1 for every string the message carries.
inline uint32_t control_message(Guest& g, Cpu& c, uint32_t token, uint32_t msg, uint32_t wp, uint32_t lp, bool wide) {
    Host& h = g.host;
    std::u16string* title = text_of(h, token);  // a control's text, or a dialog's caption
    if (!title) return 0;
    if (msg == kWmSetText) {
        std::u16string text;
        if (lp && !read_text(c, lp, wide, kMaxTextChars, text)) { g.set_last_error(kErrNoAccess); return 0; }
        *title = std::move(text);
        return 1;
    }
    if (msg == kWmGetTextLength) return uint32_t(title->size());
    if (msg == kWmGetText) {
        uint32_t copied = 0;
        if (!write_text(c, lp, wide, *title, wp, copied)) { g.set_last_error(kErrNoAccess); return 0; }
        return copied;
    }
    const auto it = h.headless_ctls.find(token);
    if (it == h.headless_ctls.end()) return 0;  // a dialog token answers only the text messages
    HeadlessCtl& ctl = it->second;
    const Kind kind = kind_of(ctl.cls);
    if (kind == Kind::Button) {
        if (msg == kBmGetCheck) return ctl.check;
        if (msg == kBmSetCheck) { if (wp <= 2) ctl.check = wp; return 0; }
        if (msg == kBmClick) {
            const uint32_t type = ctl.style & 0xFu;
            const auto d = h.headless_dlgs.find(ctl.dlg);
            if (type == 3u) ctl.check = ctl.check ? 0u : 1u;  // BS_AUTOCHECKBOX
            else if (type == 9u) {                            // BS_AUTORADIOBUTTON: the other radios of its WS_GROUP run clear
                const std::vector<uint32_t> none;
                const std::vector<uint32_t>& order = d != h.headless_dlgs.end() ? d->second.ctls : none;
                auto grouped = [&h, &order](size_t i) { return (h.headless_ctls.at(order[i]).style & 0x20000u) != 0; };
                size_t at = 0;
                while (at < order.size() && order[at] != token) ++at;
                size_t first = at, last = at + 1;
                while (first > 0 && first < order.size() && !grouped(first)) --first;
                while (last < order.size() && !grouped(last)) ++last;
                for (size_t i = first; i < last && i < order.size(); ++i) {
                    HeadlessCtl& sibling = h.headless_ctls.at(order[i]);
                    const uint32_t sibling_type = sibling.style & 0xFu;
                    if (sibling_type == 4u || sibling_type == 9u) sibling.check = 0;
                }
                ctl.check = 1u;
            }
            if (d != h.headless_dlgs.end() && d->second.proc && !c.exited) c.call(d->second.proc, {ctl.dlg, kWmCommand, uint32_t(ctl.id), token});  // BN_CLICKED is 0
            return 0;
        }
    } else if (kind == Kind::ComboBox || kind == Kind::ListBox) {
        const bool combo = kind == Kind::ComboBox;
        const Op op = combo ? combo_op(msg) : list_op(msg);
        if (op != Op::None) return list_message(c, ctl, combo, op, wp, lp, wide, h);
    } else if (kind == Kind::Trackbar) {
        if (msg == kTbmGetPos) return uint32_t(ctl.pos);
        if (msg == kTbmSetPos) { ctl.pos = static_cast<int32_t>(lp); return 0; }
    }
    return 0;
}

// ---- DialogBoxParamA/W ----
// The first language of a dialog resource: neutral, else English (US), else the first one listed.
inline bool find_dialog(Memory& mem, uint32_t base, bool by_name, uint32_t id, const std::string& wanted, uint32_t& data, uint32_t& size, uint32_t& error) {
    PeResources pe(mem, base);
    if (!pe.ok) { error = kErrResourceTypeNotFound; return false; }
    uint64_t type_entry = pe.find(0, false, kRtDialog, std::string()), names = 0;
    if (!type_entry || !pe.subdir(type_entry, names)) { error = kErrResourceTypeNotFound; return false; }
    uint64_t name_entry = pe.find(names, by_name, id, wanted), langs = 0;
    uint32_t named = 0, ids = 0;
    if (!name_entry || !pe.subdir(name_entry, langs) || !pe.table(langs, named, ids)) { error = kErrResourceNameNotFound; return false; }
    uint64_t chosen = 0, neutral = 0, english = 0, first = 0;
    for (uint32_t i = 0; i < named + ids; ++i) {
        const uint64_t entry = langs + 16u + uint64_t(i) * 8u;
        uint32_t key = 0;
        if (!pe.get32(entry, key) || (key & 0x80000000u)) continue;
        if (!first) first = entry;
        if ((key & 0xFFFFu) == 0u) neutral = entry;
        if ((key & 0xFFFFu) == 0x0409u) english = entry;
    }
    chosen = neutral ? neutral : (english ? english : first);
    if (!chosen || !pe.leaf(chosen, data, size)) { error = kErrResourceNameNotFound; return false; }
    return true;
}

inline uint32_t run_dialog(Guest& g, Cpu& c, bool wide) {
    Host& h = g.host;
    const char* name = wide ? "DialogBoxParamW" : "DialogBoxParamA";
    ++h.calls[name];
    constexpr uint32_t failed = 0xFFFFFFFFu;
    const uint32_t hinst = c.arg(0), tmpl = c.arg(1), proc = c.arg(3), param = c.arg(4);
    const uint32_t base = g.resource_module(hinst);
    if (!g.resource_module_known(base)) { g.set_last_error(kErrResourceTypeNotFound); return failed; }
    if (!tmpl) { g.set_last_error(kErrResourceNameNotFound); return failed; }
    bool by_name = false;
    uint32_t id = tmpl;
    std::string wanted, label = "#" + std::to_string(tmpl);
    if (tmpl > 0xFFFFu) {
        std::u16string text;
        if (!read_text(c, tmpl, wide, 256, text)) { g.set_last_error(kErrInvalidParameter); return failed; }
        for (char16_t ch : text) wanted.push_back(ch < 0x80u ? char(ch) : '?');
        label = wanted;
        by_name = true;
        if (wanted.size() > 1 && wanted[0] == '#' && wanted.find_first_not_of("0123456789", 1) == std::string::npos && wanted.size() <= 6) {
            const unsigned long parsed = std::stoul(wanted.substr(1));
            if (parsed < 0x10000ul) { by_name = false; id = uint32_t(parsed); }
        }
    }
    uint32_t data = 0, size = 0, error = 0;
    if (!find_dialog(c.mem, base, by_name, id, wanted, data, size, error)) { g.set_last_error(error); return failed; }
    if (!proc) { g.set_last_error(kErrInvalidParameter); return failed; }
    Template parsed;
    if (size > kMaxTemplateBytes || !parse_template(c.mem.read_bytes(data, size), parsed)) { g.set_last_error(kErrInvalidParameter); return failed; }

    const uint32_t dlg = alloc_token(h);
    if (!dlg) { g.set_last_error(kErrNoMemory); return failed; }
    Scope scope{h, dlg};
    HeadlessDlg& d = h.headless_dlgs[dlg];
    d.proc = proc;
    d.param = param;
    d.title = parsed.title;
    for (const Item& item : parsed.items) {
        const uint32_t token = alloc_token(h);
        if (!token) { g.set_last_error(kErrNoMemory); return failed; }
        HeadlessCtl& ctl = h.headless_ctls[token];
        ctl.dlg = dlg;
        ctl.id = item.id;
        ctl.cls = item.cls;
        ctl.text = item.text;
        ctl.style = item.style;
        d.ctls.push_back(token);
    }

    const uint32_t first_ctl = d.ctls.empty() ? 0u : d.ctls.front();
    c.call(proc, {dlg, kWmInitDialog, first_ctl, param});
    uint32_t pressed = 0;
    if (!d.ended && !c.exited) {
        int32_t press_id = 1;
        uint32_t press_ctl = 0;
        bool found = false;
        for (uint32_t token : d.ctls) {  // the default push button, else IDOK, else IDCANCEL
            const HeadlessCtl& ctl = h.headless_ctls[token];
            if (kind_of(ctl.cls) == Kind::Button && (ctl.style & 0xFu) == 1u) { press_id = ctl.id; press_ctl = token; found = true; break; }
        }
        for (int32_t want : {1, 2}) {
            if (found) break;
            const uint32_t token = find_ctl(h, dlg, want);
            if (token) { press_id = want; press_ctl = token; found = true; }
        }
        pressed = uint32_t(press_id);
        c.call(proc, {dlg, kWmCommand, pressed, press_ctl});
    }
    if (!d.ended && !c.exited) {
        pressed = 2;
        c.call(proc, {dlg, kWmCommand, 2u, find_ctl(h, dlg, 2)});
    }
    const bool ended = d.ended;
    const int32_t result = d.result;
    if (c.exited) return failed;
    c.call(proc, {dlg, kWmDestroy, 0u, 0u});

    if (h.calls[std::string("dialog-headless:") + name + ":" + label]++ == 0) {
        const std::string line = std::string("x86 user32 dialog headless: ") + name + " template=" + label + " pressed=" + std::to_string(pressed) +
                                 (ended ? " result=" + std::to_string(result) : std::string(" dialog not ended")) + "\n";
        h.err += line;
        if (h.tee) h.tee(line);
    }
    return ended ? uint32_t(result) : failed;
}

// Runs `pre` first; a route that does not handle the call runs the one registered before.
using Pre = std::function<bool(Guest&, Cpu&, uint32_t&)>;
inline void wrap(Guest& g, const char* name, Pre pre) {
    const auto it = g.reg.map.find({"user32.dll", Registry::key_sym(name)});
    if (it == g.reg.map.end()) return;
    it->second.fn = [gp = &g, inner = it->second.fn, pre = std::move(pre)](Cpu& c) -> uint32_t {
        uint32_t out = 0;
        return pre(*gp, c, out) ? out : inner(c);
    };
}

}  // namespace dialog_headless

inline void register_dialog_headless(Guest& g) {
    using namespace dialog_headless;
    g.reg.add("user32.dll", "DialogBoxParamA", Conv::Stdcall, 5, [gp = &g](Cpu& c) -> uint32_t { return run_dialog(*gp, c, false); });
    g.reg.add("user32.dll", "DialogBoxParamW", Conv::Stdcall, 5, [gp = &g](Cpu& c) -> uint32_t { return run_dialog(*gp, c, true); });

    wrap(g, "EndDialog", [](Guest& gg, Cpu& c, uint32_t& out) {
        const auto d = gg.host.headless_dlgs.find(c.arg(0));
        if (d == gg.host.headless_dlgs.end()) return false;
        d->second.ended = true;
        d->second.result = static_cast<int32_t>(c.arg(1));
        out = 1;
        return true;
    });
    wrap(g, "GetDlgItem", [](Guest& gg, Cpu& c, uint32_t& out) {
        if (!gg.host.headless_dlgs.count(c.arg(0))) return false;
        out = find_ctl(gg.host, c.arg(0), static_cast<int32_t>(c.arg(1)));
        if (!out) gg.set_last_error(kErrControlNotFound);
        return true;
    });
    wrap(g, "GetDlgCtrlID", [](Guest& gg, Cpu& c, uint32_t& out) {
        const auto k = gg.host.headless_ctls.find(c.arg(0));
        if (k == gg.host.headless_ctls.end()) {
            out = 0;  // a dialog has no control id; any other handle is not ours
            return gg.host.headless_dlgs.count(c.arg(0)) != 0;
        }
        out = uint32_t(k->second.id);
        return true;
    });
    wrap(g, "CheckDlgButton", [](Guest& gg, Cpu& c, uint32_t& out) {
        if (!gg.host.headless_dlgs.count(c.arg(0))) return false;
        const uint32_t token = find_ctl(gg.host, c.arg(0), static_cast<int32_t>(c.arg(1)));
        out = 0;
        if (!token) { gg.set_last_error(kErrControlNotFound); return true; }
        if (c.arg(2) > 2) { gg.set_last_error(kErrInvalidParameter); return true; }
        gg.host.headless_ctls[token].check = c.arg(2);
        out = 1;
        return true;
    });
    wrap(g, "CheckRadioButton", [](Guest& gg, Cpu& c, uint32_t& out) {
        Host& h = gg.host;
        if (!h.headless_dlgs.count(c.arg(0))) return false;
        const int32_t first = static_cast<int32_t>(c.arg(1)), last = static_cast<int32_t>(c.arg(2)), check = static_cast<int32_t>(c.arg(3));
        out = 0;
        if (first > last || check < first || check > last || !find_ctl(h, c.arg(0), check)) { gg.set_last_error(kErrControlNotFound); return true; }
        for (uint32_t token : h.headless_dlgs[c.arg(0)].ctls) {
            HeadlessCtl& ctl = h.headless_ctls[token];
            if (ctl.id >= first && ctl.id <= last) ctl.check = ctl.id == check ? 1u : 0u;
        }
        out = 1;
        return true;
    });
    wrap(g, "IsDlgButtonChecked", [](Guest& gg, Cpu& c, uint32_t& out) {
        if (!gg.host.headless_dlgs.count(c.arg(0))) return false;
        const uint32_t token = find_ctl(gg.host, c.arg(0), static_cast<int32_t>(c.arg(1)));
        if (!token) { gg.set_last_error(kErrControlNotFound); out = 0; return true; }
        out = gg.host.headless_ctls[token].check;
        return true;
    });
    for (bool wide : {false, true}) {
        const char* suffix = wide ? "W" : "A";
        wrap(g, (std::string("GetDlgItemText") + suffix).c_str(), [wide](Guest& gg, Cpu& c, uint32_t& out) {
            if (!gg.host.headless_dlgs.count(c.arg(0))) return false;
            const uint32_t token = find_ctl(gg.host, c.arg(0), static_cast<int32_t>(c.arg(1))), buffer = c.arg(2);
            const int32_t max = static_cast<int32_t>(c.arg(3));
            const std::u16string text = token ? gg.host.headless_ctls[token].text : std::u16string();
            uint32_t copied = 0;
            out = 0;
            if (!write_text(c, buffer, wide, text, max > 0 ? uint32_t(max) : 0u, copied)) { gg.set_last_error(kErrNoAccess); return true; }
            if (!token) gg.set_last_error(kErrControlNotFound);
            out = copied;
            return true;
        });
        wrap(g, (std::string("SetDlgItemText") + suffix).c_str(), [wide](Guest& gg, Cpu& c, uint32_t& out) {
            if (!gg.host.headless_dlgs.count(c.arg(0))) return false;
            const uint32_t token = find_ctl(gg.host, c.arg(0), static_cast<int32_t>(c.arg(1)));
            out = 0;
            if (!token) { gg.set_last_error(kErrControlNotFound); return true; }
            out = control_message(gg, c, token, kWmSetText, 0, c.arg(2), wide);
            return true;
        });
        wrap(g, (std::string("SendDlgItemMessage") + suffix).c_str(), [wide](Guest& gg, Cpu& c, uint32_t& out) {
            if (!gg.host.headless_dlgs.count(c.arg(0))) return false;
            const uint32_t token = find_ctl(gg.host, c.arg(0), static_cast<int32_t>(c.arg(1)));
            if (!token) { gg.set_last_error(kErrControlNotFound); out = 0; return true; }
            out = control_message(gg, c, token, c.arg(2), c.arg(3), c.arg(4), wide);
            return true;
        });
        wrap(g, (std::string("SendMessage") + suffix).c_str(), [wide](Guest& gg, Cpu& c, uint32_t& out) {
            if (!is_headless(gg.host, c.arg(0))) return false;
            out = control_message(gg, c, c.arg(0), c.arg(1), c.arg(2), c.arg(3), wide);
            return true;
        });
        wrap(g, (std::string("GetWindowText") + suffix).c_str(), [wide](Guest& gg, Cpu& c, uint32_t& out) {
            const std::u16string* text = text_of(gg.host, c.arg(0));
            if (!text) return false;
            const int32_t max = static_cast<int32_t>(c.arg(2));
            uint32_t copied = 0;
            out = 0;
            if (max <= 0 || !c.arg(1)) return true;
            if (!write_text(c, c.arg(1), wide, *text, uint32_t(max), copied)) { gg.set_last_error(kErrNoAccess); return true; }
            out = copied;
            return true;
        });
        wrap(g, (std::string("GetWindowTextLength") + suffix).c_str(), [](Guest& gg, Cpu& c, uint32_t& out) {
            const std::u16string* text = text_of(gg.host, c.arg(0));
            if (!text) return false;
            out = uint32_t(text->size());
            return true;
        });
        wrap(g, (std::string("SetWindowText") + suffix).c_str(), [wide](Guest& gg, Cpu& c, uint32_t& out) {
            std::u16string* text = text_of(gg.host, c.arg(0));
            if (!text) return false;
            std::u16string value;
            out = 0;
            if (c.arg(1) && !read_text(c, c.arg(1), wide, kMaxTextChars, value)) { gg.set_last_error(kErrNoAccess); return true; }
            *text = std::move(value);
            out = 1;
            return true;
        });
    }
    // Window operations on a headless token succeed and change nothing: there is no native window behind it.
    for (const char* name : {"IsWindow", "ShowWindow", "EnableWindow", "SetWindowPos", "MoveWindow", "UpdateWindow", "InvalidateRect"})
        wrap(g, name, [](Guest& gg, Cpu& c, uint32_t& out) {
            if (!is_headless(gg.host, c.arg(0))) return false;
            out = 1;
            return true;
        });
    wrap(g, "SetFocus", [](Guest& gg, Cpu& c, uint32_t& out) {  // the previous focus window: the dialog that owns the token
        const auto k = gg.host.headless_ctls.find(c.arg(0));
        if (k != gg.host.headless_ctls.end()) { out = k->second.dlg; return true; }
        if (!gg.host.headless_dlgs.count(c.arg(0))) return false;
        out = c.arg(0);
        return true;
    });
}

}  // namespace x86
