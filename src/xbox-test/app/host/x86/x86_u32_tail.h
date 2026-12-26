// SPDX-License-Identifier: GPL-3.0-or-later
// Wave 5C: the remaining 84 user32.dll stdcall routes of the PE32 x86 guest surface. register_u32_tail() must run
// after Guest::register_all(), which clears the registry, and only adds names register_all() does not serve.
//
// State reuse: menus use Guest::menus (the HMENU table LoadMenuA fills), windows use Host::window_handles and
// window_meta, classes use window_class_atoms and window_class_procs, DCs and bitmaps use Guest::gdi_dcs and
// gdi_objects. Calls that need the native window system go through Host::window_call exactly like the routes in
// x86_win32.h: without a host record they fail with ERROR_CALL_NOT_IMPLEMENTED instead of faking a result.
// Routes that an existing route already implements forward to it, so the behaviour stays in one place.
//
// Honest limits, all documented at the route: only thread-local WH_GETMESSAGE hooks are installed (every other SetWindowsHookExA fails closed), TrackPopupMenu
// shows nothing and reports a dismissed menu, dialog templates are not instantiated, the keyboard layout is a
// US-English model, text is measured and drawn with the fixed-cell rasterizer, and IsWindowUnicode is always true
// because every host window is a native Unicode window.
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>
#include "x86_guest.h"
namespace x86 {
namespace u32_tail {

constexpr uint32_t kErrAccessDenied = 5, kErrInvalidHandle = 6, kErrNoMemory = 8, kErrInvalidParameter = 87,
    kErrNotImplemented = 120, kErrInsufficientBuffer = 122, kErrInvalidWindow = 1400, kErrInvalidMenu = 1401,
    kErrInvalidCursor = 1402, kErrClassNotFound = 1407, kErrInvalidIndex = 1413, kErrClipboardNotOpen = 1418,
    kErrControlNotFound = 1421, kErrInvalidKeyboard = 1398, kErrInvalidThread = 1444, kErrMenuItemNotFound = 1456;

constexpr uint32_t kMenuBase = 0x75000000u, kMenuMax = 0x00ffffffu, kIconBase = 0x77000000u,
    kSysBrushBase = 0x73002000u, kDefaultLayout = 0x04090409u;
constexpr size_t kMaxIcons = 256;  // live icons and cursors a guest may hold at once
constexpr uint32_t kMfGrayed = 0x1, kMfDisabled = 0x2, kMfBitmap = 0x4, kMfChecked = 0x8, kMfPopup = 0x10,
    kMfBarBreak = 0x20, kMfBreak = 0x40, kMfOwnerDraw = 0x100, kMfByPosition = 0x400, kMfSeparator = 0x800;
constexpr uint32_t kDtCenter = 0x1, kDtRight = 0x2, kDtVCenter = 0x4, kDtBottom = 0x8, kDtWordBreak = 0x10, kDtSingleLine = 0x20,
    kDtExpandTabs = 0x40, kDtTabStop = 0x80, kDtNoClip = 0x100, kDtCalcRect = 0x400, kDtNoPrefix = 0x800, kDtEndEllipsis = 0x8000;
constexpr uint32_t kMaxText = 32768;

// CP437 (the OEM code page this surface reports) for bytes 0x80..0xFF, as Unicode code points.
constexpr uint16_t kOem437[128] = {
    0x00C7, 0x00FC, 0x00E9, 0x00E2, 0x00E4, 0x00E0, 0x00E5, 0x00E7, 0x00EA, 0x00EB, 0x00E8, 0x00EF, 0x00EE, 0x00EC, 0x00C4, 0x00C5,
    0x00C9, 0x00E6, 0x00C6, 0x00F4, 0x00F6, 0x00F2, 0x00FB, 0x00F9, 0x00FF, 0x00D6, 0x00DC, 0x00A2, 0x00A3, 0x00A5, 0x20A7, 0x0192,
    0x00E1, 0x00ED, 0x00F3, 0x00FA, 0x00F1, 0x00D1, 0x00AA, 0x00BA, 0x00BF, 0x2310, 0x00AC, 0x00BD, 0x00BC, 0x00A1, 0x00AB, 0x00BB,
    0x2591, 0x2592, 0x2593, 0x2502, 0x2524, 0x2561, 0x2562, 0x2556, 0x2555, 0x2563, 0x2551, 0x2557, 0x255D, 0x255C, 0x255B, 0x2510,
    0x2514, 0x2534, 0x252C, 0x251C, 0x2500, 0x253C, 0x255E, 0x255F, 0x255A, 0x2554, 0x2569, 0x2566, 0x2560, 0x2550, 0x256C, 0x2567,
    0x2568, 0x2564, 0x2565, 0x2559, 0x2558, 0x2552, 0x2553, 0x256B, 0x256A, 0x2518, 0x250C, 0x2588, 0x2584, 0x258C, 0x2590, 0x2580,
    0x03B1, 0x00DF, 0x0393, 0x03C0, 0x03A3, 0x03C3, 0x00B5, 0x03C4, 0x03A6, 0x0398, 0x03A9, 0x03B4, 0x221E, 0x03C6, 0x03B5, 0x2229,
    0x2261, 0x00B1, 0x2265, 0x2264, 0x2320, 0x2321, 0x00F7, 0x2248, 0x00B0, 0x2219, 0x00B7, 0x221A, 0x207F, 0x00B2, 0x25A0, 0x00A0};
// CP1252 bytes 0x80..0x9F as Unicode (0xA0..0xFF equal Latin-1).
constexpr uint16_t kAnsi1252[32] = {
    0x20AC, 0x0081, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0x008D, 0x017D, 0x008F,
    0x0090, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0x009D, 0x017E, 0x0178};
// Best-fit ASCII for Latin-1 letters 0xC0..0xFF that CP437 lacks (Windows uses the same base letter).
constexpr char kLatinFit[65] = "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYTsaaaaaaaceeeeiiiidnooooo/ouuuuyty";
// Windows 10 default colors, 0xRRGGBB, indexed by COLOR_*.
constexpr uint32_t kSysColors[31] = {
    0xC8C8C8, 0x000000, 0x99B4D1, 0xBFCDDB, 0xF0F0F0, 0xFFFFFF, 0x646464, 0x000000, 0x000000, 0x000000, 0xB4B4B4,
    0xF4F7FC, 0xABABAB, 0x0078D7, 0xFFFFFF, 0xF0F0F0, 0xA0A0A0, 0x6D6D6D, 0x000000, 0x000000, 0xFFFFFF, 0x696969,
    0xE3E3E3, 0x000000, 0xFFFFE1, 0xB9D1EA, 0x0066CC, 0xB9D1EA, 0xD7E4F2, 0x3399FF, 0xF0F0F0};

struct IconRec { bool cursor = false; uint32_t width = 0, height = 0, planes = 1, bpp = 1, xhot = 0, yhot = 0; std::vector<uint8_t> and_bits, xor_bits; };
struct State {
    bool clip_open = false, clip_emptied = false; uint32_t clip_window = 0, clip_owner = 0;
    std::map<uint32_t, uint32_t> clip_data;                      // format -> guest handle
    std::vector<uint32_t> layouts{kDefaultLayout}; std::map<uint32_t, std::string> klids{{kDefaultLayout, "00000409"}};
    uint32_t active_layout = kDefaultLayout, last_input_tick = 0;
    bool dpi_aware = false;
    std::map<std::u16string, std::map<int32_t, uint32_t>> class_longs;
    std::map<uint32_t, IconRec> icons; uint32_t icon_serial = 0;
};

// OEM <-> ANSI conversion.
inline uint32_t ansi_to_unicode(uint8_t b) { return b >= 0x80 && b < 0xA0 ? kAnsi1252[b - 0x80] : b; }
inline uint8_t unicode_to_oem(uint32_t u) {
    if (u < 0x80) return uint8_t(u);
    for (uint32_t i = 0; i < 128; ++i) if (kOem437[i] == u) return uint8_t(0x80 + i);
    if (u >= 0xC0 && u <= 0xFF) return uint8_t(kLatinFit[u - 0xC0]);
    switch (u) {
        case 0x20AC: return 'E'; case 0x201A: return ','; case 0x201E: case 0x201C: case 0x201D: return '"';
        case 0x2026: return '.'; case 0x2020: return '+'; case 0x2018: case 0x2019: return '\''; case 0x2013: case 0x2014: return '-';
        case 0x0160: return 'S'; case 0x0161: return 's'; case 0x0152: return 'O'; case 0x0153: return 'o'; case 0x017D: return 'Z';
        case 0x017E: return 'z'; case 0x0178: return 'Y'; case 0x02C6: return '^'; case 0x02DC: return '~'; case 0x2122: return 'T';
        case 0x2039: return '<'; case 0x203A: return '>'; case 0x2022: return '.'; case 0x2030: return '%';
        default: return '?';
    }
}
inline uint8_t oem_to_ansi(uint8_t b) {
    if (b < 0x80) return b;
    const uint32_t u = kOem437[b - 0x80];
    if (u >= 0xA0 && u <= 0xFF) return uint8_t(u);
    switch (u) {
        case 0x0192: return 0x83; case 0x20A7: return 'P'; case 0x2310: return 0xAC; case 0x0393: return 'G'; case 0x03A3: return 'S';
        case 0x03A6: return 'F'; case 0x0398: return 'T'; case 0x03A9: return 'O'; case 0x03B1: return 'a'; case 0x03B4: return 'd';
        case 0x03B5: return 'e'; case 0x03C0: return 'p'; case 0x03C3: return 's'; case 0x03C4: return 't'; case 0x03C6: return 'f';
        case 0x221E: return '8'; case 0x2229: return 'n'; case 0x2261: case 0x2265: case 0x2264: return '='; case 0x2320: return '(';
        case 0x2321: return ')'; case 0x2248: return '~'; case 0x2219: return 0xB7; case 0x221A: return 'v'; case 0x207F: return 'n';
        case 0x25A0: return 0xA6; case 0x2502: case 0x2551: return '|'; case 0x2500: case 0x2550: return '-';
        default: return (u >= 0x2580 && u <= 0x2593) ? '#' : '+';  // block elements and box-drawing corners/junctions
    }
}
// US-English ToAscii: 0 means the key makes no character. ks is the 256-byte keyboard state.
inline uint32_t translate_key(uint32_t vk, uint32_t scan, const uint8_t* ks) {
    if (scan & 0x8000u) return 0;  // key release
    const bool shift = (ks[0x10] | ks[0xA0] | ks[0xA1]) & 0x80, ctrl = (ks[0x11] | ks[0xA2] | ks[0xA3]) & 0x80, caps = ks[0x14] & 1;
    if (vk >= 'A' && vk <= 'Z') return ctrl ? vk - 'A' + 1 : (shift != caps ? vk : vk + 32);
    if (vk >= '0' && vk <= '9') { if (ctrl) return 0; return shift ? uint32_t(")!@#$%^&*("[vk - '0']) : vk; }
    if (vk >= 0x60 && vk <= 0x69) return '0' + (vk - 0x60);
    switch (vk) {
        case 0x20: return ' '; case 0x08: return 8; case 0x09: return 9; case 0x1B: return 0x1B; case 0x0D: return ctrl ? 0x0A : 0x0D;
        case 0x6A: return '*'; case 0x6B: return '+'; case 0x6D: return '-'; case 0x6E: return '.'; case 0x6F: return '/';
        case 0xBA: return shift ? ':' : ';'; case 0xBB: return shift ? '+' : '='; case 0xBC: return shift ? '<' : ',';
        case 0xBD: return shift ? '_' : '-'; case 0xBE: return shift ? '>' : '.'; case 0xBF: return shift ? '?' : '/';
        case 0xC0: return shift ? '~' : '`'; case 0xDB: return ctrl ? 0x1B : shift ? '{' : '[';
        case 0xDC: return ctrl ? 0x1C : shift ? '|' : '\\'; case 0xDD: return ctrl ? 0x1D : shift ? '}' : ']';
        case 0xDE: return shift ? '"' : '\'';
        default: return 0;
    }
}

struct Ctx {
    Guest& g; State st;
    explicit Ctx(Guest& guest) : g(guest) { st.last_input_tick = uint32_t(g.tick_now()); }

    uint32_t fail(uint32_t error, uint32_t result = 0) { g.set_last_error(error); return result; }
    static uint32_t thread_of(Cpu& c) { return c.fs_base ? c.mem.r32(c.fs_base + 0x24) : 0u; }
    static bool readable(Cpu& c, uint32_t p, uint32_t n) { return p && uint64_t(p) + n <= 0x100000000ull && c.mem.range_accessible(p, n, PROT_R); }
    static bool writable(Cpu& c, uint32_t p, uint32_t n) { return p && uint64_t(p) + n <= 0x100000000ull && c.mem.range_accessible(p, n, PROT_W); }
    static std::u16string read_w(Cpu& c, uint32_t p) {
        std::u16string s;
        for (uint32_t i = 0; i < kMaxText; ++i) { const uint16_t ch = uint16_t(c.mem.r(p + i * 2, 2)); if (!ch) return s; s.push_back(char16_t(ch)); }
        throw Fault(FaultKind::AccessViolation, c.eip, p, "unterminated guest UTF-16 string");
    }
    static std::string narrow(const std::u16string& s) { std::string o; for (char16_t ch : s) o.push_back(ch <= 0xff ? char(ch) : '?'); return o; }
    static bool ieq(const std::u16string& a, const std::u16string& b) {
        if (a.size() != b.size()) return false;
        for (size_t i = 0; i < a.size(); ++i) {
            char16_t x = a[i], y = b[i];
            if (x >= u'A' && x <= u'Z') x = char16_t(x + 32);
            if (y >= u'A' && y <= u'Z') y = char16_t(y + 32);
            if (x != y) return false;
        }
        return true;
    }
    static void put_rect(Cpu& c, uint32_t p, int32_t l, int32_t t, int32_t r, int32_t b) {
        c.mem.w32(p, uint32_t(l)); c.mem.w32(p + 4, uint32_t(t)); c.mem.w32(p + 8, uint32_t(r)); c.mem.w32(p + 12, uint32_t(b));
    }
    static int32_t sget(Cpu& c, uint32_t p) { return int32_t(c.mem.r32(p)); }

    // ---- host and route plumbing ----
    uintptr_t native(uint32_t token) const { auto it = g.host.window_handles.find(token); return it == g.host.window_handles.end() ? 0 : it->second; }
    uint32_t token_of(uintptr_t n) const {
        if (!n) return 0;
        for (const auto& kv : g.host.window_handles) if (kv.second == n) return kv.first;
        return 0;
    }
    bool need_window(uint32_t token) { if (native(token)) return true; g.set_last_error(kErrInvalidWindow); return false; }
    Host::WindowCall query(const char* name, std::initializer_list<uintptr_t> args, const std::vector<uint8_t>& input = {}, size_t out = 0) {
        Host::WindowCall q{}; q.name = name; size_t i = 0; for (uintptr_t a : args) q.args[i++] = a;
        q.input = input; q.output.resize(out); if (g.host.window_call) g.host.window_call(q);
        return q;
    }
    Host::WindowCall call(const char* name, std::initializer_list<uintptr_t> args, const std::vector<uint8_t>& input = {}, size_t out = 0) {
        Host::WindowCall q = query(name, args, input, out);
        if (!q.supported) {
            g.set_last_error(kErrNotImplemented);
            auto& logged = g.host.calls[std::string("unsupported:") + name];
            if (!logged++) { const std::string line = std::string("x86 user32 unsupported: ") + name + "\n"; g.host.err += line; if (g.host.tee) g.host.tee(line); }
        }
        return q;
    }
    // Runs an already registered route with its own arguments in a fresh frame below ESP, so no caller slot is touched.
    uint32_t forward(Cpu& c, const char* dll, const char* name, std::initializer_list<uint32_t> args) {
        auto it = g.reg.map.find({dll, Registry::key_sym(name)});
        if (it == g.reg.map.end()) return fail(kErrNotImplemented);
        struct Frame { Cpu& cpu; uint32_t esp; ~Frame() { cpu.reg[ESP] = esp; } } frame{c, c.reg[ESP]};
        c.reg[ESP] -= uint32_t(4 * (args.size() + 2));
        uint32_t slot = c.reg[ESP] + 4; for (uint32_t a : args) { c.mem.w32(slot, a); slot += 4; }
        return it->second.fn(c);
    }
    // A short-lived guest copy of a string for a route that reads its text from guest memory.
    struct Temp { Guest& g; uint32_t p; ~Temp() { if (p) g.heap.release(p); } };
    uint32_t parent_of(uint32_t token) { auto q = query("GetParent", {native(token)}); return q.supported ? token_of(q.result) : 0; }
    bool is_child(uint32_t token) const { auto m = g.host.window_meta.find(token); return m != g.host.window_meta.end() && m->second.child; }
    bool known_thread(Cpu& c, uint32_t tid) const {
        if (!tid || tid == thread_of(c) || g.host.known_thread_ids.count(tid) || (g.host.thread_exists && g.host.thread_exists(tid))) return true;
        for (const auto& kv : g.host.window_threads) if (kv.second == tid) return true;
        return false;
    }
    int64_t window_long(uint32_t token, int32_t index, bool& ok) {
        auto q = query("GetWindowLongW", {native(token), uintptr_t(index)});
        if (q.supported) { ok = true; return int64_t(int32_t(q.result)); }
        if (g.host.get_window_long) { ok = true; return int64_t(int32_t(g.host.get_window_long(native(token), index, false))); }
        ok = false; return 0;
    }
    std::u16string class_of(uint32_t token) const { auto m = g.host.window_meta.find(token); return m == g.host.window_meta.end() ? std::u16string() : m->second.class_name; }

    // ---- rect geometry ----
    static bool rect_empty(Cpu& c, uint32_t r) { return sget(c, r + 8) <= sget(c, r) || sget(c, r + 12) <= sget(c, r + 4); }
    uint32_t InflateRect(Cpu& c) {
        const uint32_t r = c.arg(0); if (!writable(c, r, 16)) return fail(kErrInvalidParameter);
        const uint32_t dx = c.arg(1), dy = c.arg(2);
        c.mem.w32(r, c.mem.r32(r) - dx); c.mem.w32(r + 4, c.mem.r32(r + 4) - dy); c.mem.w32(r + 8, c.mem.r32(r + 8) + dx); c.mem.w32(r + 12, c.mem.r32(r + 12) + dy);
        return 1;
    }
    uint32_t IsRectEmpty(Cpu& c) { return readable(c, c.arg(0), 16) ? uint32_t(rect_empty(c, c.arg(0))) : fail(kErrInvalidParameter); }
    uint32_t IntersectRect(Cpu& c) {
        const uint32_t d = c.arg(0), a = c.arg(1), b = c.arg(2);
        if (!writable(c, d, 16) || !readable(c, a, 16) || !readable(c, b, 16)) return fail(kErrInvalidParameter);
        const int32_t l = std::max(sget(c, a), sget(c, b)), t = std::max(sget(c, a + 4), sget(c, b + 4));
        const int32_t r = std::min(sget(c, a + 8), sget(c, b + 8)), bt = std::min(sget(c, a + 12), sget(c, b + 12));
        if (rect_empty(c, a) || rect_empty(c, b) || l >= r || t >= bt) { put_rect(c, d, 0, 0, 0, 0); return 0; }
        put_rect(c, d, l, t, r, bt); return 1;
    }
    uint32_t UnionRect(Cpu& c) {
        const uint32_t d = c.arg(0), a = c.arg(1), b = c.arg(2);
        if (!writable(c, d, 16) || !readable(c, a, 16) || !readable(c, b, 16)) return fail(kErrInvalidParameter);
        const bool ea = rect_empty(c, a), eb = rect_empty(c, b);
        if (ea && eb) { put_rect(c, d, 0, 0, 0, 0); return 0; }
        if (ea) { put_rect(c, d, sget(c, b), sget(c, b + 4), sget(c, b + 8), sget(c, b + 12)); return 1; }
        if (eb) { put_rect(c, d, sget(c, a), sget(c, a + 4), sget(c, a + 8), sget(c, a + 12)); return 1; }
        put_rect(c, d, std::min(sget(c, a), sget(c, b)), std::min(sget(c, a + 4), sget(c, b + 4)), std::max(sget(c, a + 8), sget(c, b + 8)), std::max(sget(c, a + 12), sget(c, b + 12)));
        return 1;
    }

    // ---- clipboard: one open session at a time, handles are the guest's own ----
    uint32_t OpenClipboard(Cpu& c) {
        const uint32_t w = c.arg(0);
        if (w && !native(w)) return fail(kErrInvalidWindow);
        if (st.clip_open && st.clip_window != w) return fail(kErrAccessDenied);
        st.clip_open = true; st.clip_window = w; return 1;
    }
    uint32_t CloseClipboard(Cpu&) { if (!st.clip_open) return fail(kErrClipboardNotOpen); st.clip_open = false; st.clip_emptied = false; st.clip_window = 0; return 1; }
    // The clipboard owns the handles it holds: a live guest heap block is freed when its data goes away. Any other value
    // (a sentinel, a handle this heap did not hand out, a block already freed) is left alone.
    void free_clip_handle(uint32_t handle) {
        for (const auto& b : g.heap.blocks) if (b.addr == handle && !b.free) { g.heap.release(handle); return; }
    }
    uint32_t EmptyClipboard(Cpu&) {
        if (!st.clip_open) return fail(kErrClipboardNotOpen);
        for (const auto& kv : st.clip_data) free_clip_handle(kv.second);
        st.clip_data.clear(); st.clip_owner = st.clip_window; st.clip_emptied = true; return 1;
    }
    uint32_t SetClipboardData(Cpu& c) {
        if (!st.clip_open || !st.clip_emptied) return fail(kErrClipboardNotOpen);
        if (!c.arg(0)) return fail(kErrInvalidParameter);
        auto it = st.clip_data.find(c.arg(0));
        if (it != st.clip_data.end() && it->second != c.arg(1)) free_clip_handle(it->second);
        st.clip_data[c.arg(0)] = c.arg(1); return c.arg(1);
    }
    uint32_t GetClipboardData(Cpu& c) {
        if (!st.clip_open) return fail(kErrClipboardNotOpen);
        auto it = st.clip_data.find(c.arg(0)); g.set_last_error(0); return it == st.clip_data.end() ? 0u : it->second;
    }

    // ---- menus: items live in Guest::menus next to the ones LoadMenuA parses ----
    void drop_menu(uint32_t handle) {
        auto it = g.menus.find(handle); if (it == g.menus.end()) return;
        std::vector<uint32_t> kids; for (const auto& item : it->second.items) if (item.submenu) kids.push_back(item.submenu);
        g.menus.erase(it); for (uint32_t k : kids) drop_menu(k);
    }
    uint32_t CreatePopupMenu(Cpu&) {
        if (g.menu_serial >= kMenuMax) return fail(kErrNoMemory);
        const uint32_t h = kMenuBase + (++g.menu_serial); g.menus[h]; return h;
    }
    // True when `target` is `from` or hangs below it. Attaching `from` under `target` would then close a cycle.
    bool reaches(uint32_t from, uint32_t target) {
        std::set<uint32_t> seen; std::vector<uint32_t> todo{from};
        while (!todo.empty()) {
            const uint32_t m = todo.back(); todo.pop_back();
            if (m == target) return true;
            if (!seen.insert(m).second) continue;
            auto it = g.menus.find(m); if (it == g.menus.end()) continue;
            for (const auto& item : it->second.items) if (item.submenu) todo.push_back(item.submenu);
        }
        return false;
    }
    // After an item that held `sub` is gone: the parent is whichever menu still lists it, or none.
    void relink_parent(uint32_t sub) {
        auto it = g.menus.find(sub); if (it == g.menus.end()) return;
        uint32_t parent = 0;
        for (const auto& kv : g.menus) { for (const auto& item : kv.second.items) if (item.submenu == sub) { parent = kv.first; break; } if (parent) break; }
        it->second.parent = parent;
    }
    // Builds an item from MF_* flags, the id (or submenu handle with MF_POPUP) and the text argument.
    bool make_item(Cpu& c, uint32_t menu, uint32_t flags, uint32_t id, uint32_t text, Guest::MenuItem& item) {
        item.state = flags & (kMfGrayed | kMfDisabled | kMfChecked);
        item.type = flags & (kMfBitmap | kMfOwnerDraw | kMfSeparator | kMfBarBreak | kMfBreak | kMfPopup);
        if (flags & kMfPopup) {
            if (!g.menus.count(id)) { g.set_last_error(kErrInvalidMenu); return false; }
            if (reaches(id, menu)) { g.set_last_error(kErrInvalidParameter); return false; }
            item.submenu = id; return true;
        }
        item.id = id;
        if (flags & kMfSeparator) item.state |= kMfGrayed | kMfDisabled;
        else if (!(flags & (kMfBitmap | kMfOwnerDraw)) && text) item.text = narrow(read_w(c, text));
        return true;
    }
    // Position (this menu) or command id (this menu, then submenus depth first); a popup is matched by its handle.
    bool find_item(uint32_t menu, uint32_t id, uint32_t flags, uint32_t& owner, size_t& index) {
        auto it = g.menus.find(menu); if (it == g.menus.end()) return false;
        if (flags & kMfByPosition) { if (id >= it->second.items.size()) return false; owner = menu; index = id; return true; }
        for (size_t i = 0; i < it->second.items.size(); ++i) {
            const Guest::MenuItem& item = it->second.items[i];
            if (item.type & kMfPopup) { if (item.submenu == id) { owner = menu; index = i; return true; } if (item.submenu && find_item(item.submenu, id, flags, owner, index)) return true; }
            else if (item.id == id && (!(item.type & kMfSeparator) || id)) { owner = menu; index = i; return true; }
        }
        return false;
    }
    uint32_t insert_at(Cpu& c, uint32_t menu, uint32_t position, uint32_t flags, uint32_t id, uint32_t text, bool append) {
        if (!g.menus.count(menu)) return fail(kErrInvalidMenu);
        Guest::MenuItem item; if (!make_item(c, menu, flags, id, text, item)) return 0;
        uint32_t owner = menu; size_t at = g.menus[menu].items.size();
        if (!append && position != 0xffffffffu) { uint32_t o = 0; size_t i = 0; if (find_item(menu, position, flags, o, i)) { owner = o; at = i; } }
        if (item.submenu && owner != menu && reaches(item.submenu, owner)) return fail(kErrInvalidParameter);
        if (item.submenu) g.menus[item.submenu].parent = owner;
        auto& items = g.menus[owner].items; items.insert(items.begin() + long(at), std::move(item)); return 1;
    }
    uint32_t AppendMenuW(Cpu& c) { return insert_at(c, c.arg(0), 0, c.arg(1), c.arg(2), c.arg(3), true); }
    uint32_t InsertMenuW(Cpu& c) { return insert_at(c, c.arg(0), c.arg(1), c.arg(2), c.arg(3), c.arg(4), false); }
    uint32_t ModifyMenuW(Cpu& c) {
        if (!g.menus.count(c.arg(0))) return fail(kErrInvalidMenu);
        uint32_t owner = 0; size_t index = 0; if (!find_item(c.arg(0), c.arg(1), c.arg(2), owner, index)) return fail(kErrMenuItemNotFound);
        Guest::MenuItem item; if (!make_item(c, owner, c.arg(2), c.arg(3), c.arg(4), item)) return 0;
        Guest::MenuItem& old = g.menus[owner].items[index]; const uint32_t old_sub = old.submenu;
        if (item.submenu) g.menus[item.submenu].parent = owner;
        old = std::move(item);
        if (old_sub && old_sub != old.submenu) relink_parent(old_sub);  // ModifyMenu leaves the old popup alive
        return 1;
    }
    uint32_t remove_item(Cpu& c, bool destroy) {
        if (!g.menus.count(c.arg(0))) return fail(kErrInvalidMenu);
        uint32_t owner = 0; size_t index = 0; if (!find_item(c.arg(0), c.arg(1), c.arg(2), owner, index)) return fail(kErrMenuItemNotFound);
        auto& items = g.menus[owner].items; const uint32_t sub = items[index].submenu; items.erase(items.begin() + long(index));
        if (sub) { if (destroy) drop_menu(sub); else relink_parent(sub); }
        return 1;
    }
    uint32_t DeleteMenu(Cpu& c) { return remove_item(c, true); }
    uint32_t RemoveMenu(Cpu& c) { return remove_item(c, false); }
    uint32_t GetMenuItemCount(Cpu& c) { auto it = g.menus.find(c.arg(0)); return it == g.menus.end() ? fail(kErrInvalidMenu, 0xffffffffu) : uint32_t(it->second.items.size()); }
    uint32_t GetMenuItemID(Cpu& c) {
        auto it = g.menus.find(c.arg(0)); if (it == g.menus.end()) return fail(kErrInvalidMenu, 0xffffffffu);
        const int32_t pos = int32_t(c.arg(1)); if (pos < 0 || size_t(pos) >= it->second.items.size()) return 0xffffffffu;
        const Guest::MenuItem& item = it->second.items[size_t(pos)]; return (item.type & kMfPopup) ? 0xffffffffu : item.id;
    }
    // The check-mark bitmaps are not drawn; the handles are validated and then dropped.
    uint32_t SetMenuItemBitmaps(Cpu& c) {
        if (!g.menus.count(c.arg(0))) return fail(kErrInvalidMenu);
        uint32_t owner = 0; size_t index = 0; if (!find_item(c.arg(0), c.arg(1), c.arg(2), owner, index)) return fail(kErrMenuItemNotFound);
        for (uint32_t bmp : {c.arg(3), c.arg(4)}) if (bmp) { auto o = g.gdi_objects.find(bmp); if (o == g.gdi_objects.end() || o->second.kind != 1) return fail(kErrInvalidHandle); }
        return 1;
    }
    uint32_t DrawMenuBar(Cpu& c) { return need_window(c.arg(0)) ? 1u : 0u; }
    uint32_t GetMenuCheckMarkDimensions(Cpu&) {
        int w = 15, h = 15;
        if (g.host.system_metrics) { g.host.system_metrics(71, w); g.host.system_metrics(72, h); }  // SM_CXMENUCHECK, SM_CYMENUCHECK
        return (uint32_t(h) << 16) | (uint32_t(w) & 0xffffu);
    }
    // No menu is shown, so the user never picks anything: TPM_RETURNCMD reports 0 (dismissed) and the call itself succeeds.
    uint32_t TrackPopupMenu(Cpu& c) {
        if (!g.menus.count(c.arg(0))) return fail(kErrInvalidMenu);
        if (!need_window(c.arg(5))) return 0;
        return (c.arg(1) & 0x100u) ? 0u : 1u;
    }
    uint32_t LoadMenuW(Cpu& c) {
        const uint32_t name = c.arg(1);
        if (name <= 0xffffu) return forward(c, "user32.dll", "LoadMenuA", {c.arg(0), name});
        const std::string text = narrow(read_w(c, name)); Temp t{g, g.put_str(text)};
        return forward(c, "user32.dll", "LoadMenuA", {c.arg(0), t.p});
    }

    // ---- window, class, DC and capture queries ----
    uint32_t FindWindowW(Cpu& c) {
        const uint32_t class_arg = c.arg(0), title_arg = c.arg(1); std::u16string cls, title;
        if (class_arg) {
            if (class_arg <= 0xffffu) { auto it = g.host.window_class_atoms.find(class_arg); if (it == g.host.window_class_atoms.end()) return fail(kErrClassNotFound); cls = it->second; }
            else cls = read_w(c, class_arg);
        }
        if (title_arg) title = read_w(c, title_arg);
        g.set_last_error(0);
        for (const auto& kv : g.host.window_handles) {
            if (!kv.second) continue;
            auto m = g.host.window_meta.find(kv.first);
            if (m != g.host.window_meta.end() && m->second.child) continue;  // top-level windows only
            if (class_arg && !ieq(m == g.host.window_meta.end() ? std::u16string() : m->second.class_name, cls)) continue;
            if (title_arg && !ieq(m == g.host.window_meta.end() ? std::u16string() : m->second.title, title)) continue;
            return kv.first;
        }
        return 0;
    }
    uint32_t GetAncestor(Cpu& c) {
        const uint32_t token = c.arg(0), flags = c.arg(1);
        if (!need_window(token)) return 0;
        if (flags < 1 || flags > 3) return 0;
        uint32_t cur = token;
        if (flags == 1) {
            if (is_child(cur)) return parent_of(cur);
            auto q = query("GetDesktopWindow", {}); const uint32_t desk = q.supported ? token_of(q.result) : 0; return desk == cur ? 0 : desk;
        }
        for (int guard = 0; guard < 64; ++guard) {
            uint32_t next = 0;
            if (is_child(cur)) next = parent_of(cur);
            else if (flags == 3) { auto m = g.host.window_meta.find(cur); if (m != g.host.window_meta.end() && m->second.owner && native(m->second.owner)) next = m->second.owner; }
            if (!next) break;
            cur = next;
        }
        return cur;
    }
    uint32_t GetCapture(Cpu&) { auto q = query("GetCapture", {}); return q.supported ? token_of(q.result) : 0u; }
    // Class words kept by this surface: the WndProc and the atom come from the registration tables, the rest from SetClassLong.
    uint32_t class_long(Cpu& c, uint32_t token, int32_t index) {
        if (!need_window(token)) return 0;
        const std::u16string cls = class_of(token);
        if (cls.empty()) return fail(kErrClassNotFound);
        if (index == -32) { for (const auto& kv : g.host.window_class_atoms) if (kv.second == cls) return kv.first; return 0; }
        if (index == -24) { auto it = g.host.window_class_procs.find(cls); return it == g.host.window_class_procs.end() ? 0u : it->second; }
        static const int32_t known[] = {-8, -10, -12, -14, -16, -18, -20, -26, -34};
        if (std::find(std::begin(known), std::end(known), index) == std::end(known)) return fail(kErrInvalidIndex);
        (void)c; auto& words = st.class_longs[cls]; auto it = words.find(index); return it == words.end() ? 0u : it->second;
    }
    uint32_t GetClassLongA(Cpu& c) { return class_long(c, c.arg(0), int32_t(c.arg(1))); }
    uint32_t SetClassLongW(Cpu& c) {
        const uint32_t token = c.arg(0); const int32_t index = int32_t(c.arg(1)), value = int32_t(c.arg(2));
        if (!need_window(token)) return 0;
        const std::u16string cls = class_of(token);
        if (cls.empty()) return fail(kErrClassNotFound);
        if (index == -32) return fail(kErrInvalidIndex);
        g.set_last_error(0);
        const uint32_t old = class_long(c, token, index); if (g.last_error() == kErrInvalidIndex) return 0;
        if (index == -24) g.host.window_class_procs[cls] = uint32_t(value);  // only windows created from now on use it
        else st.class_longs[cls][index] = uint32_t(value);
        return old;
    }
    uint32_t GetClassNameW(Cpu& c) {
        const uint32_t token = c.arg(0), out = c.arg(1); const int32_t max = int32_t(c.arg(2));
        if (!need_window(token)) return 0;
        if (!out || max <= 0) return 0;
        const std::u16string cls = class_of(token); if (cls.empty()) return fail(kErrClassNotFound);
        const uint32_t n = std::min<uint32_t>(uint32_t(cls.size()), uint32_t(max) - 1);
        if (!writable(c, out, (n + 1) * 2)) return fail(kErrInvalidParameter);
        for (uint32_t i = 0; i < n; ++i) c.mem.w(out + i * 2, cls[i], 2);
        c.mem.w(out + n * 2, 0, 2); return n;
    }
    uint32_t InternalGetWindowText(Cpu& c) { return forward(c, "user32.dll", "GetWindowTextW", {c.arg(0), c.arg(1), c.arg(2)}); }
    uint32_t IsChild(Cpu& c) {
        const uint32_t parent = c.arg(0), child = c.arg(1);
        if (!need_window(parent) || !need_window(child)) return 0;
        uint32_t cur = child;
        for (int guard = 0; guard < 64 && is_child(cur); ++guard) { cur = parent_of(cur); if (!cur) return 0; if (cur == parent) return 1; }
        return 0;
    }
    uint32_t IsWindowUnicode(Cpu& c) { return need_window(c.arg(0)) ? 1u : 0u; }
    uint32_t IsZoomed(Cpu& c) {
        if (!need_window(c.arg(0))) return 0;
        bool ok = false; const int64_t style = window_long(c.arg(0), -16, ok);
        return ok ? uint32_t((uint32_t(style) & 0x01000000u) != 0) : fail(kErrNotImplemented);
    }
    // WINDOWPLACEMENT: length 44, flags, showCmd, ptMinPosition, ptMaxPosition, rcNormalPosition.
    uint32_t GetWindowPlacement(Cpu& c) {
        const uint32_t token = c.arg(0), wp = c.arg(1);
        if (!need_window(token)) return 0;
        if (!writable(c, wp, 44) || c.mem.r32(wp) != 44) return fail(kErrInvalidParameter);
        auto rect = call("GetWindowRect", {native(token), 0}, {}, 16);
        if (!rect.supported || !rect.result || rect.output.size() < 16) return 0;
        bool ok = false; const uint32_t style = uint32_t(window_long(token, -16, ok));
        if (!ok) return fail(kErrNotImplemented);
        const uint32_t show = (style & 0x01000000u) ? 3u : (style & 0x20000000u) ? 2u : 1u;  // WS_MAXIMIZE, WS_MINIMIZE
        c.mem.w32(wp + 4, 0); c.mem.w32(wp + 8, show);
        put_rect(c, wp + 12, -1, -1, -1, -1);
        c.mem.write_bytes(wp + 28, rect.output.data(), 16); return 1;
    }
    uint32_t GetWindowDC(Cpu& c) { return forward(c, "user32.dll", "GetDC", {c.arg(0)}); }
    uint32_t WindowFromDC(Cpu& c) { auto d = g.gdi_dcs.find(c.arg(0)); return d != g.gdi_dcs.end() && d->second.window ? d->second.hwnd : 0u; }
    uint32_t GetSysColorBrush(Cpu& c) {
        const uint32_t index = c.arg(0); if (index > 30 || index == 25) return fail(kErrInvalidParameter);  // 25 is no COLOR_* index
        const uint32_t h = kSysBrushBase + index, rgb = kSysColors[index];
        if (!g.gdi_objects.count(h)) g.gdi_objects[h] = Guest::GdiObject{2, 0, 0, 0, 0, ((rgb & 0xffu) << 16) | (rgb & 0xff00u) | (rgb >> 16), true, true};
        return h;
    }
    // The host's update-region records do the work; regions are not modelled, so a region argument fails closed.
    uint32_t RedrawWindow(Cpu& c) {
        const uint32_t token = c.arg(0), rect = c.arg(1), region = c.arg(2), flags = c.arg(3);
        if (token && !need_window(token)) return 0;
        if (region) return fail(kErrNotImplemented);
        std::vector<uint8_t> input; if (rect) { if (!readable(c, rect, 16)) return fail(kErrInvalidParameter); input = c.mem.read_bytes(rect, 16); }
        auto q = call("RedrawWindow", {native(token), rect ? 1u : 0u, flags}, input); return q.supported && q.result ? 1u : 0u;
    }
    uint32_t ValidateRect(Cpu& c) {
        const uint32_t token = c.arg(0), rect = c.arg(1);
        if (token && !need_window(token)) return 0;
        std::vector<uint8_t> input; if (rect) { if (!readable(c, rect, 16)) return fail(kErrInvalidParameter); input = c.mem.read_bytes(rect, 16); }
        auto q = call("ValidateRect", {native(token), rect ? 1u : 0u}, input); return q.supported && q.result ? 1u : 0u;
    }
    uint32_t ShowScrollBar(Cpu& c) {
        if (!need_window(c.arg(0))) return 0;
        if (c.arg(1) > 3) return fail(kErrInvalidParameter);
        auto q = call("ShowScrollBar", {native(c.arg(0)), c.arg(1), c.arg(2) ? 1u : 0u}); return q.supported && q.result ? 1u : 0u;
    }
    // i386 passes the POINT by value: the arguments are (hwnd, x, y), three slots.
    uint32_t RealChildWindowFromPoint(Cpu& c) {
        if (!need_window(c.arg(0))) return 0;
        auto q = call("RealChildWindowFromPoint", {native(c.arg(0)), uintptr_t(c.arg(1)), uintptr_t(c.arg(2))}); return q.supported ? token_of(q.result) : 0u;
    }

    // ---- keyboard, input state and OEM conversion ----
    bool layout_loaded(uint32_t hkl) const { return std::find(st.layouts.begin(), st.layouts.end(), hkl) != st.layouts.end(); }
    uint32_t ActivateKeyboardLayout(Cpu& c) {
        uint32_t hkl = c.arg(0); const uint32_t previous = st.active_layout;
        if (hkl <= 1) {  // HKL_PREV (0) and HKL_NEXT (1) cycle through the loaded layouts
            const size_t n = st.layouts.size(), i = size_t(std::find(st.layouts.begin(), st.layouts.end(), st.active_layout) - st.layouts.begin());
            hkl = st.layouts[hkl ? (i + 1) % n : (i + n - 1) % n];
        } else if (!layout_loaded(hkl)) return fail(kErrInvalidKeyboard);
        st.active_layout = hkl; return previous;
    }
    uint32_t GetKeyboardLayout(Cpu& c) { const uint32_t tid = c.arg(0); return known_thread(c, tid) ? st.active_layout : fail(kErrInvalidParameter); }
    uint32_t GetKeyboardLayoutNameA(Cpu& c) {
        const uint32_t out = c.arg(0); if (!writable(c, out, 9)) return fail(kErrInvalidParameter);
        const std::string& id = st.klids[st.active_layout]; c.mem.write_bytes(out, id.c_str(), uint32_t(id.size() + 1)); return 1;
    }
    uint32_t LoadKeyboardLayoutA(Cpu& c) {
        const std::string klid = c.arg(0) ? c.mem.read_cstr(c.arg(0), 64) : std::string();
        if (klid.size() != 8 || klid.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos) return fail(kErrInvalidParameter);
        const uint32_t value = uint32_t(std::strtoul(klid.c_str(), nullptr, 16)), lang = value & 0xffffu, variant = value >> 16;
        const uint32_t hkl = variant ? ((0xF000u | (variant & 0x0fffu)) << 16) | lang : (lang << 16) | lang;
        if (!layout_loaded(hkl)) {
            if (st.layouts.size() >= 16) return fail(kErrNoMemory);
            char name[16]; std::snprintf(name, sizeof name, "%08X", value); st.layouts.push_back(hkl); st.klids[hkl] = name;
        }
        if (c.arg(1) & 1u) st.active_layout = hkl;  // KLF_ACTIVATE
        return hkl;
    }
    uint32_t UnloadKeyboardLayout(Cpu& c) {
        const uint32_t hkl = c.arg(0);
        if (!layout_loaded(hkl)) return fail(kErrInvalidKeyboard);
        if (st.layouts.size() == 1) return fail(kErrInvalidParameter);
        st.layouts.erase(std::find(st.layouts.begin(), st.layouts.end(), hkl)); st.klids.erase(hkl);
        if (st.active_layout == hkl) st.active_layout = st.layouts.front();
        return 1;
    }
    uint32_t MapVirtualKeyExA(Cpu& c) {
        if (c.arg(2) && !layout_loaded(c.arg(2))) return fail(kErrInvalidKeyboard);
        return forward(c, "user32.dll", "MapVirtualKeyW", {c.arg(0), c.arg(1)});
    }
    uint32_t translate_args(Cpu& c, uint32_t hkl, uint32_t& ch) {
        if (hkl && !layout_loaded(hkl)) return fail(kErrInvalidKeyboard, 0xfffffffeu);
        if (!readable(c, c.arg(2), 256)) return fail(kErrInvalidParameter, 0xfffffffeu);
        const std::vector<uint8_t> ks = c.mem.read_bytes(c.arg(2), 256); ch = translate_key(c.arg(0), c.arg(1), ks.data()); return 0;
    }
    uint32_t to_ascii(Cpu& c, uint32_t hkl) {
        uint32_t ch = 0; if (translate_args(c, hkl, ch) == 0xfffffffeu) return 0;
        if (!ch) return 0;
        if (!writable(c, c.arg(3), 2)) return fail(kErrInvalidParameter);
        c.mem.w(c.arg(3), ch, 2); return 1;
    }
    uint32_t ToAscii(Cpu& c) { return to_ascii(c, 0); }
    uint32_t ToAsciiEx(Cpu& c) { return to_ascii(c, c.arg(5)); }
    uint32_t ToUnicodeEx(Cpu& c) {
        uint32_t ch = 0; if (translate_args(c, c.arg(6), ch) == 0xfffffffeu) return 0;
        const int32_t room = int32_t(c.arg(4)); if (room < 1) return fail(kErrInvalidParameter);
        if (!ch) return 0;
        const uint32_t out = c.arg(3), n = room > 1 ? 2u : 1u; if (!writable(c, out, n * 2)) return fail(kErrInvalidParameter);
        c.mem.w(out, ch, 2); if (room > 1) c.mem.w(out + 2, 0, 2); return 1;
    }
    uint32_t GetLastInputInfo(Cpu& c) {
        const uint32_t p = c.arg(0); if (!writable(c, p, 8) || c.mem.r32(p) != 8) return fail(kErrInvalidParameter);
        c.mem.w32(p + 4, st.last_input_tick); return 1;
    }
    uint32_t GetMessagePos(Cpu&) {
        auto q = query("GetMessagePos", {}); if (q.supported) return uint32_t(q.result);
        auto cursor = query("GetCursorPos", {0}, {}, 8);
        if (!cursor.supported || cursor.output.size() < 8) return 0;
        int32_t xy[2]; std::memcpy(xy, cursor.output.data(), 8); return (uint32_t(xy[1]) << 16) | (uint32_t(xy[0]) & 0xffffu);
    }
    uint32_t GetMessageTime(Cpu&) { auto q = query("GetMessageTime", {}); return q.supported ? uint32_t(q.result) : uint32_t(g.tick_now()); }
    uint32_t GetMessageExtraInfo(Cpu&) { auto q = query("GetMessageExtraInfo", {}); return q.supported ? uint32_t(q.result) : 0u; }
    // GUITHREADINFO (48 bytes): flags, hwndActive, hwndFocus, hwndCapture, hwndMenuOwner, hwndMoveSize, hwndCaret, rcCaret.
    uint32_t GetGUIThreadInfo(Cpu& c) {
        const uint32_t tid = c.arg(0), p = c.arg(1);
        if (!writable(c, p, 48) || c.mem.r32(p) != 48) return fail(kErrInvalidParameter);
        if (!known_thread(c, tid)) return fail(kErrInvalidThread);
        c.mem.write_bytes(p + 4, std::vector<uint8_t>(44, 0).data(), 44);
        const char* names[3] = {"GetActiveWindow", "GetFocus", "GetCapture"};
        for (uint32_t i = 0; i < 3; ++i) { auto q = query(names[i], {}); c.mem.w32(p + 8 + i * 4, q.supported ? token_of(q.result) : 0u); }
        return 1;
    }
    // ANSI (CP1252) and OEM (CP437) conversion; characters CP437 lacks use the best-fit letter or '?'.
    uint32_t convert_cstr(Cpu& c, bool to_oem) {
        const uint32_t src = c.arg(0), dst = c.arg(1); if (!src || !dst) return fail(kErrInvalidParameter);
        std::string s = c.mem.read_cstr(src, 1u << 20);
        for (char& ch : s) ch = char(to_oem ? unicode_to_oem(ansi_to_unicode(uint8_t(ch))) : oem_to_ansi(uint8_t(ch)));
        if (!writable(c, dst, uint32_t(s.size() + 1))) return fail(kErrInvalidParameter);
        c.mem.write_bytes(dst, s.c_str(), uint32_t(s.size() + 1)); return 1;
    }
    uint32_t CharToOemA(Cpu& c) { return convert_cstr(c, true); }
    uint32_t OemToCharA(Cpu& c) { return convert_cstr(c, false); }
    uint32_t OemToCharBuffA(Cpu& c) {
        const uint32_t src = c.arg(0), dst = c.arg(1), n = c.arg(2);
        if (!n) return 1;
        if (n > (1u << 24) || !readable(c, src, n) || !writable(c, dst, n)) return fail(kErrInvalidParameter);
        std::vector<uint8_t> b = c.mem.read_bytes(src, n); for (uint8_t& ch : b) ch = oem_to_ansi(ch);
        c.mem.write_bytes(dst, b.data(), n); return 1;
    }
    uint32_t CharToOemBuffW(Cpu& c) {
        const uint32_t src = c.arg(0), dst = c.arg(1), n = c.arg(2);
        if (!n) return 1;
        if (n > (1u << 23) || !readable(c, src, n * 2) || !writable(c, dst, n)) return fail(kErrInvalidParameter);
        std::vector<uint8_t> b(n); for (uint32_t i = 0; i < n; ++i) b[i] = unicode_to_oem(c.mem.r(src + i * 2, 2));
        c.mem.write_bytes(dst, b.data(), n); return 1;
    }

    // ---- display and system ----
    // Only the mode EnumDisplaySettings reports exists, so a request succeeds when every field it sets matches it.
    // DEVMODEW: dmSize @68, dmFields @72, dmBitsPerPel @168, dmPelsWidth @172, dmPelsHeight @176, dmDisplayFrequency @184.
    uint32_t change_display(Cpu& c, uint32_t mode, uint32_t flags) {
        constexpr uint32_t known = 0x1 | 0x2 | 0x4 | 0x8 | 0x10 | 0x20 | 0x100 | 0x200 | 0x10000000u | 0x40000000u;
        if (flags & ~known) return uint32_t(-4);  // DISP_CHANGE_BADFLAGS
        if (!mode) return 0;
        if (!readable(c, mode, 188) || c.mem.r(mode + 68, 2) < 188) return uint32_t(-5);  // DISP_CHANGE_BADPARAM
        int width = 1280, height = 720; if (g.host.system_metrics) { g.host.system_metrics(0, width); g.host.system_metrics(1, height); }
        const uint32_t fields = c.mem.r32(mode + 72), rate = c.mem.r32(mode + 184);
        const bool current = (!(fields & 0x40000u) || c.mem.r32(mode + 168) == 32) && (!(fields & 0x80000u) || c.mem.r32(mode + 172) == uint32_t(width)) &&
            (!(fields & 0x100000u) || c.mem.r32(mode + 176) == uint32_t(height)) && (!(fields & 0x400000u) || rate == 60 || rate <= 1);
        return current ? 0u : uint32_t(-2);  // DISP_CHANGE_BADMODE
    }
    uint32_t ChangeDisplaySettingsW(Cpu& c) { return change_display(c, c.arg(0), c.arg(1)); }
    uint32_t ChangeDisplaySettingsExW(Cpu& c) {
        if (c.arg(0) && !ieq(read_w(c, c.arg(0)), u"\\\\.\\DISPLAY1")) return uint32_t(-5);
        if (c.arg(2) || (c.arg(4) && !(c.arg(3) & 0x20u))) return uint32_t(-5);  // hwnd is reserved; lParam is only for CDS_VIDEOPARAMETERS
        return change_display(c, c.arg(1), c.arg(3));
    }
    // DISPLAY_DEVICEA (424 bytes): cb, DeviceName[32] @4, DeviceString[128] @36, StateFlags @164. One primary display exists.
    uint32_t EnumDisplayDevicesA(Cpu& c) {
        if (c.arg(0) && c.mem.read_cstr(c.arg(0), 64) != "\\\\.\\DISPLAY1") return 0;
        const uint32_t out = c.arg(2);
        if (c.arg(1) || !writable(c, out, 424) || c.mem.r32(out) != 424) return c.arg(1) ? 0u : fail(kErrInvalidParameter);
        c.mem.write_bytes(out + 4, std::vector<uint8_t>(420, 0).data(), 420);
        const char name[] = "\\\\.\\DISPLAY1", text[] = "xboxnative virtual display";
        c.mem.write_bytes(out + 4, name, uint32_t(sizeof name)); c.mem.write_bytes(out + 36, text, uint32_t(sizeof text));
        c.mem.w32(out + 164, 1u | 4u); return 1;  // DISPLAY_DEVICE_ATTACHED_TO_DESKTOP | DISPLAY_DEVICE_PRIMARY_DEVICE
    }
    // The subset with a fixed answer here; anything else is ERROR_CALL_NOT_IMPLEMENTED, as SystemParametersInfoW does.
    uint32_t SystemParametersInfoA(Cpu& c) {
        const uint32_t action = c.arg(0), param = c.arg(1), pv = c.arg(2);
        auto put_u32 = [&](uint32_t v) -> uint32_t { if (!writable(c, pv, 4)) return fail(kErrInvalidParameter); c.mem.w32(pv, v); return 1; };
        auto keys = [&](uint32_t size) -> uint32_t {  // STICKYKEYS, TOGGLEKEYS, FILTERKEYS: cbSize then flags, all clear
            if (!writable(c, pv, size) || c.mem.r32(pv) != size) return fail(kErrInvalidParameter);
            c.mem.write_bytes(pv + 4, std::vector<uint8_t>(size - 4, 0).data(), size - 4); return 1;
        };
        switch (action) {
            case 0x30: {
                int w = 1280, h = 720; if (g.host.system_metrics) { g.host.system_metrics(0, w); g.host.system_metrics(1, h); }
                if (!writable(c, pv, 16)) return fail(kErrInvalidParameter);
                put_rect(c, pv, 0, 0, w, h); return 1;
            }
            case 0x0A: return put_u32(31);    // SPI_GETKEYBOARDSPEED
            case 0x0E: return put_u32(600);   // SPI_GETSCREENSAVETIMEOUT
            case 0x10: return put_u32(0);     // SPI_GETSCREENSAVEACTIVE
            case 0x11: case 0x3B: case 0x35: case 0x33: return 1;  // SPI_SETSCREENSAVEACTIVE, SETSTICKYKEYS, SETTOGGLEKEYS, SETFILTERKEYS
            case 0x16: return put_u32(1);     // SPI_GETKEYBOARDDELAY
            case 0x26: return put_u32(1);     // SPI_GETDRAGFULLWINDOWS
            case 0x32: return keys(24);       // SPI_GETFILTERKEYS
            case 0x34: return keys(8);        // SPI_GETTOGGLEKEYS
            case 0x3A: return keys(8);        // SPI_GETSTICKYKEYS
            case 0x68: return put_u32(3);     // SPI_GETWHEELSCROLLLINES
            case 0x70: return put_u32(10);    // SPI_GETMOUSESPEED
            default: (void)param; return fail(kErrNotImplemented);
        }
    }
    uint32_t SetProcessDPIAware(Cpu&) { st.dpi_aware = true; return 1; }
    uint32_t MessageBeep(Cpu& c) { query("MessageBeep", {uintptr_t(c.arg(0))}); return 1; }

    // ---- text: measured and drawn with the DC font's fixed cell (width x height) ----
    bool font_cell(uint32_t hdc, uint32_t& width, uint32_t& height) {
        auto d = g.gdi_dcs.find(hdc); if (d == g.gdi_dcs.end()) { g.set_last_error(kErrInvalidHandle); return false; }
        auto o = g.gdi_objects.find(d->second.font);
        height = o != g.gdi_objects.end() && o->second.kind == 3 && o->second.height ? o->second.height : 16u;
        width = o != g.gdi_objects.end() && o->second.kind == 3 && o->second.width ? o->second.width : std::max(1u, height / 2);
        return true;
    }
    uint32_t text_out(Cpu& c, uint32_t hdc, int32_t x, int32_t y, const std::u16string& s) {
        if (s.empty()) return 1;
        Temp t{g, g.put_wstr(s)}; return forward(c, "gdi32.dll", "TextOutW", {hdc, uint32_t(x), uint32_t(y), t.p, uint32_t(s.size())});
    }
    bool read_text(Cpu& c, uint32_t p, int32_t count, std::u16string& out) {
        if (count < -1) { g.set_last_error(kErrInvalidParameter); return false; }
        if (count == 0) return true;
        if (!p) { g.set_last_error(kErrInvalidParameter); return false; }
        if (count < 0) { out = read_w(c, p); return true; }
        if (uint32_t(count) > kMaxText || !readable(c, p, uint32_t(count) * 2)) { g.set_last_error(kErrInvalidParameter); return false; }
        for (int32_t i = 0; i < count; ++i) out.push_back(char16_t(c.mem.r(p + uint32_t(i) * 2, 2)));
        return true;
    }
    uint32_t draw_text(Cpu& c, uint32_t hdc, uint32_t text, int32_t count, uint32_t rect, uint32_t fmt, uint32_t params) {
        uint32_t W = 0, H = 0; if (!font_cell(hdc, W, H)) return 0;
        if (!writable(c, rect, 16)) return fail(kErrInvalidParameter);
        uint32_t tab_chars = (fmt & kDtTabStop) ? (fmt >> 8) & 0xffu : 8u; int32_t left_margin = 0, right_margin = 0;
        if (params) {
            if (!writable(c, params, 20) || c.mem.r32(params) != 20) return fail(kErrInvalidParameter);
            if (fmt & kDtTabStop) tab_chars = std::min<uint32_t>(c.mem.r32(params + 4), 256u);  // a hostile iTabLength must not size an allocation
            left_margin = sget(c, params + 8); right_margin = sget(c, params + 12);
        }
        if (!tab_chars) tab_chars = 8;
        std::u16string raw; if (!read_text(c, text, count, raw)) return 0;
        // Prefix processing, then tab expansion, then line splitting.
        std::u16string clean;
        for (size_t i = 0; i < raw.size(); ++i) {
            if (!(fmt & kDtNoPrefix) && raw[i] == u'&') { if (i + 1 < raw.size() && raw[i + 1] == u'&') { clean.push_back(u'&'); ++i; } continue; }
            clean.push_back(raw[i]);
        }
        const bool single = (fmt & kDtSingleLine) != 0;
        std::vector<std::u16string> paragraphs(1);
        size_t used = 0;  // expanded characters so far, capped at kMaxText
        for (char16_t ch : clean) {
            if (ch == u'\r') continue;
            if (ch == u'\n') { if (!single) paragraphs.emplace_back(); continue; }
            if (used >= kMaxText) break;
            if (ch == u'\t' && (fmt & kDtExpandTabs)) {
                std::u16string& p = paragraphs.back(); const size_t n = std::min<size_t>(tab_chars - p.size() % tab_chars, kMaxText - used);
                p.append(n, u' '); used += n; continue;
            }
            paragraphs.back().push_back(ch); ++used;
        }
        const int32_t rl = sget(c, rect), rt = sget(c, rect + 4), rr = sget(c, rect + 8), rb = sget(c, rect + 12);
        const int64_t limit = int64_t(rr) - rl - left_margin - right_margin;
        std::vector<std::u16string> lines;
        for (const auto& para : paragraphs) {
            if (para.empty() && clean.empty()) continue;
            if (!(fmt & kDtWordBreak) || single || int64_t(para.size()) * W <= limit) { lines.push_back(para); continue; }
            std::u16string cur;  // greedy wrap at spaces; a word wider than the limit stays whole and widens the rectangle
            size_t i = 0;
            while (i < para.size()) {
                size_t j = para.find(u' ', i); const size_t end = j == std::u16string::npos ? para.size() : j;
                const std::u16string word = para.substr(i, end - i);
                if (!cur.empty() && int64_t(cur.size() + 1 + word.size()) * W > limit) { lines.push_back(cur); cur = word; }
                else cur = cur.empty() ? word : cur + u' ' + word;
                i = j == std::u16string::npos ? para.size() : j + 1;
            }
            lines.push_back(cur);
        }
        int64_t widest = 0; for (const auto& l : lines) widest = std::max<int64_t>(widest, int64_t(l.size()) * W);
        const int64_t total = int64_t(lines.size()) * H;
        if (fmt & kDtCalcRect) {
            put_rect(c, rect, rl, rt, int32_t(rl + widest + left_margin + right_margin), int32_t(rt + total));
            if (params) c.mem.w32(params + 16, uint32_t(raw.size()));
            return uint32_t(total);
        }
        int64_t y = rt;
        if (single && (fmt & kDtVCenter)) y = rt + (int64_t(rb) - rt - total) / 2; else if (single && (fmt & kDtBottom)) y = int64_t(rb) - total;
        const int64_t text_bottom = y + total - rt;  // with DT_VCENTER or DT_BOTTOM the result is the offset from the top to the text bottom
        for (auto& line : lines) {
            if (!(fmt & kDtNoClip) && y >= rb) break;
            if ((fmt & kDtEndEllipsis) && int64_t(line.size()) * W > limit && limit > 0) {
                const size_t keep = size_t(std::max<int64_t>(0, limit / W - 3)); line = line.substr(0, keep) + u"...";
            }
            const int64_t width = int64_t(line.size()) * W; int64_t x = int64_t(rl) + left_margin;
            if (fmt & kDtCenter) x = rl + left_margin + (limit - width) / 2; else if (fmt & kDtRight) x = int64_t(rr) - right_margin - width;
            if (!text_out(c, hdc, int32_t(x), int32_t(y), line)) return 0;
            y += H;
        }
        if (params) c.mem.w32(params + 16, uint32_t(raw.size()));
        return uint32_t(single && (fmt & (kDtVCenter | kDtBottom)) ? text_bottom : total);
    }
    uint32_t DrawTextW(Cpu& c) { return draw_text(c, c.arg(0), c.arg(1), int32_t(c.arg(2)), c.arg(3), c.arg(4), 0); }
    uint32_t DrawTextExW(Cpu& c) { return draw_text(c, c.arg(0), c.arg(1), int32_t(c.arg(2)), c.arg(3), c.arg(4), c.arg(5)); }
    // Returns width in the low word and height in the high word, like the Win32 call.
    uint32_t TabbedTextOutW(Cpu& c) {
        const uint32_t hdc = c.arg(0), tabs = c.arg(6); const int32_t x = int32_t(c.arg(1)), y = int32_t(c.arg(2)), count = int32_t(c.arg(4)), ntabs = int32_t(c.arg(5)), origin = int32_t(c.arg(7));
        uint32_t W = 0, H = 0; if (!font_cell(hdc, W, H)) return 0;
        if (count < 0 || ntabs < 0 || ntabs > 1024 || (ntabs && !readable(c, tabs, uint32_t(ntabs) * 4))) return fail(kErrInvalidParameter);
        std::u16string s; if (count && !read_text(c, c.arg(3), count, s)) return 0;
        std::vector<int64_t> stops; for (int32_t i = 0; i < ntabs; ++i) stops.push_back(std::llabs(int64_t(sget(c, tabs + uint32_t(i) * 4))));
        const int64_t default_step = int64_t(8) * W;
        auto next_stop = [&](int64_t at) -> int64_t {  // distance from the tab origin to the next stop after `at`
            if (ntabs == 1 && stops[0] > 0) return (at / stops[0] + 1) * stops[0];
            for (int64_t s_ : stops) if (s_ > at) return s_;
            const int64_t base = stops.empty() ? 0 : stops.back();
            return base + ((at - base) / default_step + 1) * default_step;
        };
        int64_t cursor = x; size_t start = 0;
        for (size_t i = 0; i <= s.size(); ++i) {
            if (i < s.size() && s[i] != u'\t') continue;
            const std::u16string seg = s.substr(start, i - start);
            if (!seg.empty() && !text_out(c, hdc, int32_t(cursor), y, seg)) return 0;
            cursor += int64_t(seg.size()) * W;
            if (i < s.size()) cursor = origin + next_stop(cursor - origin);
            start = i + 1;
        }
        return (uint32_t(H) << 16) | (uint32_t(cursor - x) & 0xffffu);
    }
    // With a callback it draws (the callback gets the DC, lParam and the count); without one lParam is the string.
    uint32_t GrayStringW(Cpu& c) {
        const uint32_t hdc = c.arg(0), brush = c.arg(1), proc = c.arg(2), lparam = c.arg(3); const int32_t count = int32_t(c.arg(4));
        auto d = g.gdi_dcs.find(hdc); if (d == g.gdi_dcs.end()) return fail(kErrInvalidHandle);
        if (proc) return c.call(proc, {hdc, lparam, uint32_t(count)}) ? 1u : 0u;
        std::u16string s; if (!lparam) return fail(kErrInvalidParameter);
        if (!read_text(c, lparam, count > 0 ? count : -1, s)) return 0;
        uint32_t color = kSysColors[17]; color = ((color & 0xffu) << 16) | (color & 0xff00u) | (color >> 16);
        auto b = g.gdi_objects.find(brush); if (b != g.gdi_objects.end() && b->second.kind == 2) color = b->second.color;
        const uint32_t saved = d->second.text_color; d->second.text_color = color;
        const uint32_t ok = text_out(c, hdc, int32_t(c.arg(5)), int32_t(c.arg(6)), s);
        auto after = g.gdi_dcs.find(hdc); if (after != g.gdi_dcs.end()) after->second.text_color = saved;
        return ok ? 1u : 0u;
    }

    // ---- icons and cursors: CreateIcon/CreateCursor keep their bits; GetIconInfo rebuilds GDI bitmaps from them ----
    uint32_t make_icon(Cpu& c, bool cursor) {
        const uint32_t w = c.arg(cursor ? 3 : 1), h = c.arg(cursor ? 4 : 2), planes = cursor ? 1u : (c.arg(3) & 0xffu), bpp = cursor ? 1u : (c.arg(4) & 0xffu);  // cPlanes and cBitsPixel are BYTEs
        const uint32_t and_p = c.arg(5), xor_p = c.arg(6);
        if (!w || !h || w > 1024 || h > 1024 || planes != 1 || !(bpp == 1 || bpp == 4 || bpp == 8 || bpp == 16 || bpp == 24 || bpp == 32) || !and_p || !xor_p) return fail(kErrInvalidParameter);
        if (st.icon_serial >= 0x00ffffffu || st.icons.size() >= kMaxIcons) return fail(kErrNoMemory);
        const uint32_t and_size = ((w + 15) / 16) * 2 * h, xor_size = ((w * bpp + 15) / 16) * 2 * h;
        IconRec rec; rec.cursor = cursor; rec.width = w; rec.height = h; rec.planes = planes; rec.bpp = bpp;
        rec.xhot = cursor ? c.arg(1) : w / 2; rec.yhot = cursor ? c.arg(2) : h / 2;
        rec.and_bits = c.mem.read_bytes(and_p, and_size); rec.xor_bits = c.mem.read_bytes(xor_p, xor_size);
        const uint32_t handle = kIconBase + (++st.icon_serial); st.icons[handle] = std::move(rec); return handle;
    }
    uint32_t CreateCursor(Cpu& c) { return make_icon(c, true); }
    uint32_t CreateIcon(Cpu& c) { return make_icon(c, false); }
    uint32_t destroy_icon(uint32_t handle) {
        if (!handle) return fail(kErrInvalidCursor);
        if ((handle & 0xff000000u) == kIconBase) return st.icons.erase(handle) ? 1u : fail(kErrInvalidCursor);
        return 1;  // a shared stock handle: nothing to free
    }
    uint32_t DestroyCursor(Cpu& c) { return destroy_icon(c.arg(0)); }
    uint32_t bitmap_from(Cpu& c, uint32_t w, uint32_t h, uint32_t bpp, const std::vector<uint8_t>& bits) {
        Temp t{g, g.heap.alloc(uint32_t(bits.size()))}; c.mem.write_bytes(t.p, bits.data(), uint32_t(bits.size()));
        return forward(c, "gdi32.dll", "CreateBitmap", {w, h, 1, bpp, t.p});
    }
    uint32_t GetIconInfo(Cpu& c) {
        auto it = st.icons.find(c.arg(0)); const uint32_t out = c.arg(1);
        if (it == st.icons.end()) return fail(kErrInvalidCursor);
        if (!writable(c, out, 20)) return fail(kErrInvalidParameter);
        const IconRec& r = it->second; uint32_t mask = 0, color = 0;
        if (r.bpp == 1) {  // monochrome: one bitmap of twice the height, AND mask over XOR mask, and no color bitmap
            std::vector<uint8_t> both = r.and_bits; both.insert(both.end(), r.xor_bits.begin(), r.xor_bits.end());
            mask = bitmap_from(c, r.width, r.height * 2, 1, both); if (!mask) return 0;
        } else {
            mask = bitmap_from(c, r.width, r.height, 1, r.and_bits); if (!mask) return 0;
            color = bitmap_from(c, r.width, r.height, r.bpp, r.xor_bits);
            if (!color) { auto o = g.gdi_objects.find(mask); if (o != g.gdi_objects.end()) { g.heap.release(o->second.bits); g.gdi_objects.erase(o); } return 0; }
        }
        c.mem.w32(out, r.cursor ? 0u : 1u); c.mem.w32(out + 4, r.xhot); c.mem.w32(out + 8, r.yhot); c.mem.w32(out + 12, mask); c.mem.w32(out + 16, color);
        return 1;
    }
    // A bitmap resource cannot be loaded (no bitmap-from-resource path in GDI), so these report what LoadImageA reports.
    uint32_t LoadImageW(Cpu& c) {
        const uint32_t name = c.arg(1), load = c.arg(5);
        if (name <= 0xffffu) return forward(c, "user32.dll", "LoadImageA", {c.arg(0), name, c.arg(2), c.arg(3), c.arg(4), load});
        const std::string text = narrow(read_w(c, name)); Temp t{g, g.put_str(text)};
        return forward(c, "user32.dll", "LoadImageA", {c.arg(0), t.p, c.arg(2), c.arg(3), c.arg(4), load});
    }
    uint32_t LoadBitmapW(Cpu& c) {
        const uint32_t name = c.arg(1);
        if (name <= 0xffffu) return forward(c, "user32.dll", "LoadImageA", {c.arg(0), name, 0, 0, 0, 0});
        const std::string text = narrow(read_w(c, name)); Temp t{g, g.put_str(text)};
        return forward(c, "user32.dll", "LoadImageA", {c.arg(0), t.p, 0, 0, 0, 0});
    }

    // ---- dialogs, messages, hooks ----
    // Controls are the child windows of the dialog, matched by GWL_ID through the host's window records.
    std::vector<uint32_t> dialog_children(uint32_t dlg) {
        std::vector<uint32_t> out;
        for (const auto& kv : g.host.window_meta) if (kv.second.child && kv.first != dlg && native(kv.first) && parent_of(kv.first) == dlg) out.push_back(kv.first);
        return out;
    }
    uint32_t dialog_item(uint32_t dlg, int32_t id) {
        for (uint32_t child : dialog_children(dlg)) { bool ok = false; const int64_t v = window_long(child, -12, ok); if (ok && int32_t(v) == id) return child; }
        return 0;
    }
    uint32_t SendMessageTimeoutW(Cpu& c) {
        const uint32_t result = c.arg(6);
        if (result && !writable(c, result, 4)) return fail(kErrInvalidParameter);
        if (!need_window(c.arg(0))) return 0;
        if (result) c.mem.w32(result, 0);
        const uint32_t r = forward(c, "user32.dll", "SendMessageW", {c.arg(0), c.arg(1), c.arg(2), c.arg(3)});
        if (result) c.mem.w32(result, r);
        return 1;
    }
    uint32_t SendDlgItemMessageW(Cpu& c) {
        if (!need_window(c.arg(0))) return 0;
        const uint32_t item = dialog_item(c.arg(0), int32_t(c.arg(1))); if (!item) return fail(kErrControlNotFound);
        return forward(c, "user32.dll", "SendMessageW", {item, c.arg(2), c.arg(3), c.arg(4)});
    }
    uint32_t SetDlgItemTextW(Cpu& c) {
        if (!need_window(c.arg(0))) return 0;
        const uint32_t item = dialog_item(c.arg(0), int32_t(c.arg(1))); if (!item) return fail(kErrControlNotFound);
        return forward(c, "user32.dll", "SetWindowTextW", {item, c.arg(2)});
    }
    uint32_t GetDlgItemTextW(Cpu& c) {
        const uint32_t out = c.arg(2); const int32_t max = int32_t(c.arg(3));
        if (!need_window(c.arg(0))) return 0;
        const uint32_t item = dialog_item(c.arg(0), int32_t(c.arg(1)));
        if (!item) { if (out && max > 0 && writable(c, out, 2)) c.mem.w(out, 0, 2); return fail(kErrControlNotFound); }
        return forward(c, "user32.dll", "GetWindowTextW", {item, out, uint32_t(max)});
    }
    // Next (or previous) visible, enabled WS_TABSTOP control after ctl, in creation order, wrapping around.
    uint32_t next_tab(uint32_t dlg, uint32_t ctl, bool previous) {
        std::vector<uint32_t> items;
        for (uint32_t child : dialog_children(dlg)) {
            bool ok = false; const uint32_t style = uint32_t(window_long(child, -16, ok));
            if (ok && (style & 0x10000u) && (style & 0x10000000u) && !(style & 0x08000000u)) items.push_back(child);
        }
        if (items.empty()) return ctl;
        auto it = std::find(items.begin(), items.end(), ctl);
        if (it == items.end()) return previous ? items.back() : items.front();
        const size_t i = size_t(it - items.begin()); return items[previous ? (i + items.size() - 1) % items.size() : (i + 1) % items.size()];
    }
    uint32_t GetNextDlgTabItem(Cpu& c) {
        if (!need_window(c.arg(0))) return 0;
        if (c.arg(1) && !need_window(c.arg(1))) return 0;
        return next_tab(c.arg(0), c.arg(1), c.arg(2) != 0);
    }
    // MSG: hwnd, message, wParam, lParam, time, pt. Tab moves focus, Enter and Escape post IDOK and IDCANCEL to the dialog.
    uint32_t IsDialogMessageW(Cpu& c) {
        const uint32_t dlg = c.arg(0), msg = c.arg(1);
        if (!need_window(dlg)) return 0;
        if (!readable(c, msg, 28)) return fail(kErrInvalidParameter);
        const uint32_t hwnd = c.mem.r32(msg), message = c.mem.r32(msg + 4), wparam = c.mem.r32(msg + 8);
        bool inside = hwnd == dlg;
        for (uint32_t cur = hwnd, guard = 0; !inside && cur && is_child(cur) && guard < 64; ++guard) { cur = parent_of(cur); inside = cur == dlg; }
        if (!inside || message != 0x0100u) return 0;  // WM_KEYDOWN
        if (wparam == 0x09) {
            const bool shift = forward(c, "user32.dll", "GetKeyState", {0x10}) & 0x8000u;
            const uint32_t target = next_tab(dlg, hwnd == dlg ? 0u : hwnd, shift);
            if (target) call("SetFocus", {native(target)});
            return 1;
        }
        if (wparam == 0x0D || wparam == 0x1B) { query("PostMessageW", {native(dlg), 0x0111u, wparam == 0x0D ? 1u : 2u, 0}); return 1; }  // WM_COMMAND
        return 0;
    }
    // No dialog template is instantiated, so the creation fails closed and is logged once, as CreateDialogParamA does.
    uint32_t create_dialog(Cpu& c, const char* name, bool indirect) {
        g.set_last_error(kErrNotImplemented);
        auto& logged = g.host.calls[std::string("unsupported:") + name];
        if (!logged++) {
            std::string tmpl = "<memory>"; const uint32_t arg = c.arg(1);
            if (!indirect) { if (!arg) tmpl = "<null>"; else if (arg <= 0xffffu) tmpl = "#" + std::to_string(arg); else tmpl = narrow(read_w(c, arg)); }
            const std::string line = std::string("x86 user32 dialog unsupported: ") + name + " template=" + tmpl + "\n"; g.host.err += line; if (g.host.tee) g.host.tee(line);
        }
        return 0;
    }
    uint32_t CreateDialogParamW(Cpu& c) { return create_dialog(c, "CreateDialogParamW", false); }
    uint32_t CreateDialogIndirectParamW(Cpu& c) { return create_dialog(c, "CreateDialogIndirectParamW", true); }
    // Only a WH_GETMESSAGE hook on the calling thread is installed (as SetWindowsHookExW); every other request fails closed.
    uint32_t SetWindowsHookExA(Cpu& c) {
        if (c.arg(0) != 3u) return fail(kErrNotImplemented);
        uint32_t error = 0;
        const uint32_t hook = g.host.set_msg_hook(c, c.arg(1), c.arg(3), kErrNotImplemented, error);
        return hook ? hook : fail(error);
    }
    // WinHelp is gone from current Windows: closing help succeeds, anything else reports that no help engine exists.
    uint32_t WinHelpW(Cpu& c) {
        if (c.arg(0) && !need_window(c.arg(0))) return 0;
        return c.arg(2) == 2u ? 1u : fail(kErrNotImplemented);  // HELP_QUIT
    }
};

struct Route { const char* name; unsigned argc; uint32_t (Ctx::*fn)(Cpu&); };
// The exact 84 exports, in the order they are bound. Every one is Conv::Stdcall; argc counts 32-bit stack slots.
inline const std::vector<Route>& routes() {
    static const std::vector<Route> table = {
        {"ActivateKeyboardLayout", 2, &Ctx::ActivateKeyboardLayout}, {"AppendMenuW", 4, &Ctx::AppendMenuW},
        {"ChangeDisplaySettingsExW", 5, &Ctx::ChangeDisplaySettingsExW}, {"ChangeDisplaySettingsW", 2, &Ctx::ChangeDisplaySettingsW},
        {"CharToOemA", 2, &Ctx::CharToOemA}, {"CharToOemBuffW", 3, &Ctx::CharToOemBuffW}, {"CloseClipboard", 0, &Ctx::CloseClipboard},
        {"CreateCursor", 7, &Ctx::CreateCursor}, {"CreateDialogIndirectParamW", 5, &Ctx::CreateDialogIndirectParamW},
        {"CreateDialogParamW", 5, &Ctx::CreateDialogParamW}, {"CreateIcon", 7, &Ctx::CreateIcon}, {"CreatePopupMenu", 0, &Ctx::CreatePopupMenu},
        {"DeleteMenu", 3, &Ctx::DeleteMenu}, {"DestroyCursor", 1, &Ctx::DestroyCursor}, {"DrawMenuBar", 1, &Ctx::DrawMenuBar},
        {"DrawTextExW", 6, &Ctx::DrawTextExW}, {"DrawTextW", 5, &Ctx::DrawTextW}, {"EmptyClipboard", 0, &Ctx::EmptyClipboard},
        {"EnumDisplayDevicesA", 4, &Ctx::EnumDisplayDevicesA}, {"FindWindowW", 2, &Ctx::FindWindowW}, {"GetAncestor", 2, &Ctx::GetAncestor},
        {"GetCapture", 0, &Ctx::GetCapture}, {"GetClassLongA", 2, &Ctx::GetClassLongA}, {"GetClassNameW", 3, &Ctx::GetClassNameW},
        {"GetClipboardData", 1, &Ctx::GetClipboardData}, {"GetDlgItemTextW", 4, &Ctx::GetDlgItemTextW}, {"GetGUIThreadInfo", 2, &Ctx::GetGUIThreadInfo},
        {"GetIconInfo", 2, &Ctx::GetIconInfo}, {"GetKeyboardLayout", 1, &Ctx::GetKeyboardLayout}, {"GetKeyboardLayoutNameA", 1, &Ctx::GetKeyboardLayoutNameA},
        {"GetLastInputInfo", 1, &Ctx::GetLastInputInfo}, {"GetMenuCheckMarkDimensions", 0, &Ctx::GetMenuCheckMarkDimensions},
        {"GetMenuItemCount", 1, &Ctx::GetMenuItemCount}, {"GetMenuItemID", 2, &Ctx::GetMenuItemID}, {"GetMessageExtraInfo", 0, &Ctx::GetMessageExtraInfo},
        {"GetMessagePos", 0, &Ctx::GetMessagePos}, {"GetMessageTime", 0, &Ctx::GetMessageTime}, {"GetNextDlgTabItem", 3, &Ctx::GetNextDlgTabItem},
        {"GetSysColorBrush", 1, &Ctx::GetSysColorBrush}, {"GetWindowDC", 1, &Ctx::GetWindowDC}, {"GetWindowPlacement", 2, &Ctx::GetWindowPlacement},
        {"GrayStringW", 9, &Ctx::GrayStringW}, {"InflateRect", 3, &Ctx::InflateRect}, {"InsertMenuW", 5, &Ctx::InsertMenuW},
        {"InternalGetWindowText", 3, &Ctx::InternalGetWindowText}, {"IntersectRect", 3, &Ctx::IntersectRect}, {"IsChild", 2, &Ctx::IsChild},
        {"IsDialogMessageW", 2, &Ctx::IsDialogMessageW}, {"IsRectEmpty", 1, &Ctx::IsRectEmpty}, {"IsWindowUnicode", 1, &Ctx::IsWindowUnicode},
        {"IsZoomed", 1, &Ctx::IsZoomed}, {"LoadBitmapW", 2, &Ctx::LoadBitmapW}, {"LoadImageW", 6, &Ctx::LoadImageW},
        {"LoadKeyboardLayoutA", 2, &Ctx::LoadKeyboardLayoutA}, {"LoadMenuW", 2, &Ctx::LoadMenuW}, {"MapVirtualKeyExA", 3, &Ctx::MapVirtualKeyExA},
        {"MessageBeep", 1, &Ctx::MessageBeep}, {"ModifyMenuW", 5, &Ctx::ModifyMenuW}, {"OemToCharA", 2, &Ctx::OemToCharA},
        {"OemToCharBuffA", 3, &Ctx::OemToCharBuffA}, {"OpenClipboard", 1, &Ctx::OpenClipboard},
        {"RealChildWindowFromPoint", 3, &Ctx::RealChildWindowFromPoint}, {"RedrawWindow", 4, &Ctx::RedrawWindow}, {"RemoveMenu", 3, &Ctx::RemoveMenu},
        {"SendDlgItemMessageW", 5, &Ctx::SendDlgItemMessageW}, {"SendMessageTimeoutW", 7, &Ctx::SendMessageTimeoutW},
        {"SetClassLongW", 3, &Ctx::SetClassLongW}, {"SetClipboardData", 2, &Ctx::SetClipboardData}, {"SetDlgItemTextW", 3, &Ctx::SetDlgItemTextW},
        {"SetMenuItemBitmaps", 5, &Ctx::SetMenuItemBitmaps}, {"SetProcessDPIAware", 0, &Ctx::SetProcessDPIAware},
        {"SetWindowsHookExA", 4, &Ctx::SetWindowsHookExA}, {"ShowScrollBar", 3, &Ctx::ShowScrollBar}, {"SystemParametersInfoA", 4, &Ctx::SystemParametersInfoA},
        {"TabbedTextOutW", 8, &Ctx::TabbedTextOutW}, {"ToAscii", 5, &Ctx::ToAscii}, {"ToAsciiEx", 6, &Ctx::ToAsciiEx}, {"ToUnicodeEx", 7, &Ctx::ToUnicodeEx},
        {"TrackPopupMenu", 7, &Ctx::TrackPopupMenu}, {"UnionRect", 3, &Ctx::UnionRect}, {"UnloadKeyboardLayout", 1, &Ctx::UnloadKeyboardLayout},
        {"ValidateRect", 2, &Ctx::ValidateRect}, {"WinHelpW", 4, &Ctx::WinHelpW}, {"WindowFromDC", 1, &Ctx::WindowFromDC}};
    return table;
}

}  // namespace u32_tail

inline void register_u32_tail(Guest& g) {
    auto ctx = std::make_shared<u32_tail::Ctx>(g);
    // DestroyIcon and DestroyCursor free the same handles; the existing DestroyIcon route only knows stock ones, so a
    // handle made by CreateIcon or CreateCursor is released here and every other handle still goes to it.
    auto di = g.reg.map.find({"user32.dll", "destroyicon"});
    if (di != g.reg.map.end()) di->second.fn = [ctx, inner = di->second.fn](Cpu& c) -> uint32_t {
        if ((c.arg(0) & 0xff000000u) == u32_tail::kIconBase) return ctx->destroy_icon(c.arg(0));
        return inner(c);
    };
    for (const u32_tail::Route& route : u32_tail::routes()) {
        const std::string name = route.name; auto fn = route.fn;
        g.reg.add("user32.dll", name, Conv::Stdcall, route.argc, [ctx, name, fn](Cpu& c) -> uint32_t {
            ++ctx->g.host.calls[name]; return ((*ctx).*fn)(c);
        });
    }
}

}  // namespace x86
