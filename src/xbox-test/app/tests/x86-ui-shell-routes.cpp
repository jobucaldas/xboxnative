// SPDX-License-Identifier: GPL-3.0-or-later
// Offline contract test for x86_ui_shell_routes.h. Verifies the 39 stdcall names and 2 ordinal aliases bind with the
// import-library argument counts, that register_all() and repeat calls keep one binding each, that pre-bound names
// and ordinals are preserved, and that each route validates guest pointers, zeroes only writable outputs at the
// header-verified argument positions, forwards GetClassNameW and returns its error codes, under ASan and UBSan.
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include "../host/x86/x86_ui_shell_routes.h"
using namespace x86;

static int checks, failures;
#define CHECK(value) do { ++checks; if (!(value)) { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #value); } } while (0)

struct Expected { const char* dll; const char* name; unsigned argc; };
// Stdcall names with argument counts from the i686-w64-mingw32 import libraries (stdcall byte count / 4).
static const Expected expected[] = {
    {"shell32.dll", "SHGetStockIconInfo", 3},
    {"shell32.dll", "SHGetKnownFolderIDList", 4},
    {"shell32.dll", "Shell_NotifyIconGetRect", 2},
    {"shell32.dll", "SHGetImageList", 3},
    {"dwmapi.dll", "DwmSetWindowAttribute", 4},
    {"dwmapi.dll", "DwmGetWindowAttribute", 4},
    {"dwmapi.dll", "DwmEnableBlurBehindWindow", 2},
    {"uxtheme.dll", "IsAppThemed", 0},
    {"uxtheme.dll", "CloseThemeData", 1},
    {"uxtheme.dll", "SetWindowTheme", 3},
    {"uxtheme.dll", "IsThemeBackgroundPartiallyTransparent", 3},
    {"uxtheme.dll", "DrawThemeBackgroundEx", 6},
    {"uxtheme.dll", "GetCurrentThemeName", 6},
    {"uxtheme.dll", "GetThemeBackgroundRegion", 6},
    {"uxtheme.dll", "GetThemeTransitionDuration", 6},
    {"uxtheme.dll", "GetThemePropertyOrigin", 5},
    {"uxtheme.dll", "GetThemeMargins", 7},
    {"uxtheme.dll", "GetThemeEnumValue", 5},
    {"uxtheme.dll", "GetThemeInt", 5},
    {"uxtheme.dll", "GetThemePartSize", 7},
    {"uxtheme.dll", "GetThemeBool", 5},
    {"wtsapi32.dll", "WTSQuerySessionInformationW", 5},
    {"wtsapi32.dll", "WTSFreeMemory", 1},
    {"kernel32.dll", "WTSGetActiveConsoleSessionId", 0},
    {"ole32.dll", "CoGetMalloc", 2},
    {"oleaut32.dll", "SafeArrayCreateVector", 3},
    {"oleaut32.dll", "SafeArrayPutElement", 3},
    {"user32.dll", "RegisterTouchWindow", 2},
    {"user32.dll", "UnregisterTouchWindow", 1},
    {"user32.dll", "IsTouchWindow", 2},
    {"user32.dll", "GetTouchInputInfo", 4},
    {"user32.dll", "CloseTouchInputHandle", 1},
    {"user32.dll", "UnregisterPowerSettingNotification", 1},
    {"user32.dll", "RealGetWindowClassW", 3},
    {"user32.dll", "ChangeWindowMessageFilterEx", 4},
    {"user32.dll", "IsHungAppWindow", 1},
    {"user32.dll", "UpdateLayeredWindowIndirect", 2},
    {"gdi32.dll", "GetCharABCWidthsFloatW", 4},
    {"gdi32.dll", "RemoveFontResourceExW", 3},
};
static_assert(sizeof expected / sizeof expected[0] == 39, "39 stdcall names expected");

struct Ordinal { const char* dll; uint16_t ordinal; const char* name; };
static const Ordinal ordinals[] = {
    {"shell32.dll", 727, "SHGetImageList"},
    {"uxtheme.dll", 47, "DrawThemeBackgroundEx"},
};

constexpr uint32_t kStack = 0x2f000u;
constexpr uint32_t kSentinel = 0xdeadbeefu;
constexpr uint32_t kUnmapped = 0x40000000u;
constexpr uint32_t kWrap = 0xFFFFFFF0u;
constexpr uint32_t kReadOnly = 0x50000u;
constexpr uint32_t kTail = 0x30FF0u;  // last 16 mapped bytes: any 536-byte or 16-byte range from here crosses the end
constexpr uint32_t kTail8 = 0x30FF8u;  // last 8 mapped bytes
constexpr uint32_t kWindowKnown = 0x2222u, kWindowMissing = 0x9999u;
constexpr uint32_t kHrOk = 0u, kHrNotImpl = 0x80004001u, kHrNoInterface = 0x80004002u, kHrFail = 0x80004005u;
constexpr uint32_t kHrHandle = 0x80070006u, kHrInvalidArg = 0x80070057u, kHrPropIdUnsupported = 0x80070490u;
constexpr uint32_t kErrInvalidHandle = 6u, kErrInvalidParameter = 87u, kErrCallNotImplemented = 120u;
constexpr uint32_t kErrInvalidWindow = 1400u;
constexpr uint32_t kAbcBBits = 0x41000000u;  // IEEE-754 bits of 8.0f

struct Rig {
    Memory mem;
    ThunkTable table;
    Host host;
    Registry reg;
    Guest guest;
    Cpu cpu;
    Rig() : guest(mem, host, reg), cpu(mem, table) {
        mem.map(0x1000, 0x30000, PROT_R | PROT_W | PROT_X);
        mem.map(TEB_ADDR, 0x1000, PROT_R | PROT_W);
        guest.cur_teb = 0x1000;
        cpu.reg[ESP] = kStack;
        cpu.fs_base = 0x1000;
    }
};

struct Outcome { uint32_t ret; uint32_t err; };

static Outcome invoke(Rig& r, const char* dll, const char* name, const std::vector<uint32_t>& args) {
    auto it = r.reg.map.find({std::string(dll), Registry::key_sym(name)});
    CHECK(it != r.reg.map.end());
    if (it == r.reg.map.end()) return Outcome{0u, 0u};
    CHECK(args.size() == it->second.argc);
    const uint32_t esp = r.cpu.reg[ESP];
    for (uint32_t i = 0; i < args.size(); ++i) r.mem.w32(esp + 4u + 4u * i, args[i]);
    r.mem.w32(esp + 4u + 4u * static_cast<uint32_t>(args.size()), kSentinel);
    r.mem.w32(r.cpu.fs_base + 0x34u, 0u);
    const uint32_t ret = it->second.fn(r.cpu);
    CHECK(r.mem.r32(esp + 4u + 4u * static_cast<uint32_t>(args.size())) == kSentinel);
    CHECK(r.cpu.reg[ESP] == esp);
    return Outcome{ret, r.mem.r32(r.cpu.fs_base + 0x34u)};
}

// Invokes an ordinal alias through the same name-keyed thunk that a guest import resolves to.
static Outcome invoke_ordinal(Rig& r, const char* dll, uint16_t ordinal, const std::vector<uint32_t>& args) {
    auto it = r.reg.ordinals.find({std::string(dll), ordinal});
    CHECK(it != r.reg.ordinals.end());
    if (it == r.reg.ordinals.end()) return Outcome{0u, 0u};
    return invoke(r, dll, it->second.c_str(), args);
}

static void fill(Rig& r, uint32_t p, uint32_t n, uint8_t byte) {
    const std::vector<uint8_t> data(n, byte);
    r.mem.write_bytes(p, data.data(), n);
}

static uint32_t buf(Rig& r, uint32_t bytes) {
    const uint32_t p = r.guest.heap.alloc(bytes);
    fill(r, p, bytes, 0xAAu);
    return p;
}

static bool all_bytes(Rig& r, uint32_t p, uint32_t n, uint8_t byte) {
    for (uint32_t i = 0; i < n; ++i) {
        if (r.mem.r8(p + i) != byte) return false;
    }
    return true;
}

static void map_read_only(Rig& r) {
    if (!r.mem.range_accessible(kReadOnly, 0x1000u, PROT_R)) {
        r.mem.map(kReadOnly, 0x1000u, PROT_R | PROT_W);
        fill(r, kReadOnly, 0x1000u, 0xAAu);
        r.mem.protect(kReadOnly, 0x1000u, PROT_R);
    }
}

static std::vector<uint32_t> zeros(size_t n) { return std::vector<uint32_t>(n, 0u); }

static void check_table(Registry& reg, const char* label) {
    for (const Expected& e : expected) {
        auto it = reg.map.find({std::string(e.dll), Registry::key_sym(e.name)});
        if (it == reg.map.end()) {
            ++failures;
            std::printf("FAIL %s: %s!%s is not bound\n", label, e.dll, e.name);
            continue;
        }
        ++checks;
        if (it->second.argc != e.argc || it->second.conv != Conv::Stdcall) {
            ++failures;
            std::printf("FAIL %s: %s!%s argc %u (want %u stdcall)\n", label, e.dll, e.name, it->second.argc, e.argc);
        }
    }
    for (const Ordinal& o : ordinals) {
        auto it = reg.ordinals.find({std::string(o.dll), o.ordinal});
        ++checks;
        if (it == reg.ordinals.end() || it->second != Registry::key_sym(o.name)) {
            ++failures;
            std::printf("FAIL %s: %s!#%u is not an alias of %s\n", label, o.dll, o.ordinal, o.name);
        }
    }
}

int main() {
    // ---- blank registry: 39 names and 2 ordinal aliases; repeat registration changes nothing ----
    {
        Rig r;
        register_ui_shell_routes(r.guest);
        CHECK(r.reg.map.size() == 39u);
        CHECK(r.reg.ordinals.size() == 2u);
        check_table(r.reg, "blank");
        register_ui_shell_routes(r.guest);
        CHECK(r.reg.map.size() == 39u);
        CHECK(r.reg.ordinals.size() == 2u);
    }

    // ---- register_all() binds the same names with no collision, and a repeat call is a no-op ----
    {
        Rig r;
        r.guest.register_all();
        const size_t before = r.reg.map.size();
        const size_t ordinals_before = r.reg.ordinals.size();
        check_table(r.reg, "register_all");
        register_ui_shell_routes(r.guest);
        CHECK(r.reg.map.size() == before);
        CHECK(r.reg.ordinals.size() == ordinals_before);
    }

    // ---- pre-bound names and ordinals are preserved; unbound ordinal aliases are still added ----
    {
        Rig r;
        r.reg.add("shell32.dll", "SHGetImageList", Conv::Stdcall, 3u, [](Cpu&) -> uint32_t { return 0x1234u; });
        r.reg.add_ordinal("uxtheme.dll", 47, "IsAppThemed");
        register_ui_shell_routes(r.guest);
        CHECK(r.reg.map.size() == 39u);
        CHECK(invoke(r, "shell32.dll", "SHGetImageList", zeros(3)).ret == 0x1234u);
        CHECK(invoke_ordinal(r, "shell32.dll", 727, zeros(3)).ret == 0x1234u);
        CHECK(r.reg.ordinals.at({"uxtheme.dll", 47}) == "isappthemed");
        CHECK(r.reg.ordinals.at({"shell32.dll", 727}) == "shgetimagelist");
    }

    // ---- shell32.dll ----
    {
        Rig r;
        register_ui_shell_routes(r.guest);
        map_read_only(r);

        // SHGetStockIconInfo: cbSize must be 536 and the buffer writable for 536 bytes.
        const uint32_t psii = buf(r, 536u);
        r.mem.w32(psii, 536u);
        r.mem.w32(psii + 4u, 0x1111u);
        r.mem.w32(psii + 8u, 7u);
        r.mem.w32(psii + 12u, 9u);
        r.mem.w(psii + 16u, 'A', 2u);
        Outcome o = invoke(r, "shell32.dll", "SHGetStockIconInfo", {5u, 0u, psii});
        CHECK(o.ret == kHrFail);
        CHECK(r.mem.r32(psii + 4u) == 0u && r.mem.r32(psii + 8u) == 0xFFFFFFFFu && r.mem.r32(psii + 12u) == 0u);
        CHECK(r.mem.r(psii + 16u, 2u) == 0u && r.mem.r32(psii) == 536u);

        const uint32_t wrong = buf(r, 536u);
        r.mem.w32(wrong, 535u);
        o = invoke(r, "shell32.dll", "SHGetStockIconInfo", {5u, 0u, wrong});
        CHECK(o.ret == kHrInvalidArg && r.mem.r32(wrong + 4u) == 0xAAAAAAAAu);
        CHECK(invoke(r, "shell32.dll", "SHGetStockIconInfo", {5u, 0u, 0u}).ret == kHrInvalidArg);
        CHECK(invoke(r, "shell32.dll", "SHGetStockIconInfo", {5u, 0u, kUnmapped}).ret == kHrInvalidArg);
        CHECK(invoke(r, "shell32.dll", "SHGetStockIconInfo", {5u, 0u, kTail}).ret == kHrInvalidArg);
        CHECK(invoke(r, "shell32.dll", "SHGetStockIconInfo", {5u, 0u, kReadOnly}).ret == kHrInvalidArg);
        CHECK(r.mem.r32(kReadOnly) == 0xAAAAAAAAu);

        // SHGetKnownFolderIDList writes its PIDL to arg 3 only.
        const uint32_t htoken_buf = buf(r, 4u), ppidl = buf(r, 4u);
        CHECK(invoke(r, "shell32.dll", "SHGetKnownFolderIDList", {0u, 0u, htoken_buf, ppidl}).ret == kHrNotImpl);
        CHECK(r.mem.r32(ppidl) == 0u && r.mem.r32(htoken_buf) == 0xAAAAAAAAu);
        CHECK(invoke(r, "shell32.dll", "SHGetKnownFolderIDList", {0u, 0u, 0u, kReadOnly}).ret == kHrNotImpl);
        CHECK(r.mem.r32(kReadOnly) == 0xAAAAAAAAu);

        // Shell_NotifyIconGetRect zeroes the RECT at arg 1 and leaves the identifier at arg 0 alone.
        const uint32_t identifier = buf(r, 16u), rect = buf(r, 16u);
        CHECK(invoke(r, "shell32.dll", "Shell_NotifyIconGetRect", {identifier, rect}).ret == kHrFail);
        CHECK(all_bytes(r, rect, 16u, 0u) && all_bytes(r, identifier, 16u, 0xAAu));
        CHECK(invoke(r, "shell32.dll", "Shell_NotifyIconGetRect", {identifier, kUnmapped}).ret == kHrFail);

        // SHGetImageList writes its interface pointer to arg 2 (ppvObj) only, and so does ordinal 727.
        const uint32_t riid = buf(r, 16u), ppv = buf(r, 4u);
        o = invoke(r, "shell32.dll", "SHGetImageList", {2u, riid, ppv});
        CHECK(o.ret == kHrNoInterface && r.mem.r32(ppv) == 0u && all_bytes(r, riid, 16u, 0xAAu));
        fill(r, ppv, 4u, 0xAAu);
        o = invoke_ordinal(r, "shell32.dll", 727, {2u, riid, ppv});
        CHECK(o.ret == kHrNoInterface && r.mem.r32(ppv) == 0u);
        CHECK(invoke(r, "shell32.dll", "SHGetImageList", {2u, riid, kReadOnly}).ret == kHrNoInterface);
        CHECK(r.mem.r32(kReadOnly) == 0xAAAAAAAAu);
    }

    // ---- dwmapi.dll ----
    {
        Rig r;
        register_ui_shell_routes(r.guest);
        map_read_only(r);
        const uint32_t pv = buf(r, 16u);

        CHECK(invoke(r, "dwmapi.dll", "DwmSetWindowAttribute", {0u, 1u, pv, 4u}).ret == kHrHandle);
        CHECK(invoke(r, "dwmapi.dll", "DwmSetWindowAttribute", {kWindowKnown, 1u, 0u, 4u}).ret == kHrInvalidArg);
        CHECK(invoke(r, "dwmapi.dll", "DwmSetWindowAttribute", {kWindowKnown, 1u, pv, 0u}).ret == kHrInvalidArg);
        CHECK(invoke(r, "dwmapi.dll", "DwmSetWindowAttribute", {kWindowKnown, 1u, kUnmapped, 4u}).ret == kHrInvalidArg);
        CHECK(invoke(r, "dwmapi.dll", "DwmSetWindowAttribute", {kWindowKnown, 1u, pv, kWrap}).ret == kHrInvalidArg);
        CHECK(invoke(r, "dwmapi.dll", "DwmSetWindowAttribute", {kWindowKnown, 1u, pv, 4u}).ret == kHrNotImpl);

        CHECK(invoke(r, "dwmapi.dll", "DwmGetWindowAttribute", {0u, 1u, pv, 8u}).ret == kHrHandle);
        CHECK(invoke(r, "dwmapi.dll", "DwmGetWindowAttribute", {kWindowKnown, 1u, 0u, 8u}).ret == kHrInvalidArg);
        CHECK(invoke(r, "dwmapi.dll", "DwmGetWindowAttribute", {kWindowKnown, 1u, pv, 0u}).ret == kHrInvalidArg);
        CHECK(invoke(r, "dwmapi.dll", "DwmGetWindowAttribute", {kWindowKnown, 1u, kReadOnly, 4u}).ret == kHrInvalidArg);
        CHECK(invoke(r, "dwmapi.dll", "DwmGetWindowAttribute", {kWindowKnown, 1u, pv, kWrap}).ret == kHrInvalidArg);
        CHECK(all_bytes(r, pv, 16u, 0xAAu));
        CHECK(invoke(r, "dwmapi.dll", "DwmGetWindowAttribute", {kWindowKnown, 1u, pv, 8u}).ret == kHrNotImpl);
        CHECK(all_bytes(r, pv, 8u, 0u) && all_bytes(r, pv + 8u, 8u, 0xAAu));

        // Lengths above 4096 bytes are rejected before any guest byte is read or written, in both directions.
        const uint32_t big = buf(r, 8192u);
        CHECK(invoke(r, "dwmapi.dll", "DwmSetWindowAttribute", {kWindowKnown, 1u, big, 8192u}).ret == kHrInvalidArg);
        CHECK(invoke(r, "dwmapi.dll", "DwmGetWindowAttribute", {kWindowKnown, 1u, big, 8192u}).ret == kHrInvalidArg);
        CHECK(all_bytes(r, big, 8192u, 0xAAu));
        CHECK(invoke(r, "dwmapi.dll", "DwmSetWindowAttribute", {kWindowKnown, 1u, big, 4096u}).ret == kHrNotImpl);
        CHECK(invoke(r, "dwmapi.dll", "DwmGetWindowAttribute", {kWindowKnown, 1u, big, 4096u}).ret == kHrNotImpl);
        CHECK(all_bytes(r, big, 4096u, 0u) && all_bytes(r, big + 4096u, 4096u, 0xAAu));

        CHECK(invoke(r, "dwmapi.dll", "DwmEnableBlurBehindWindow", {0u, pv}).ret == kHrHandle);
        CHECK(invoke(r, "dwmapi.dll", "DwmEnableBlurBehindWindow", {kWindowKnown, 0u}).ret == kHrInvalidArg);
        CHECK(invoke(r, "dwmapi.dll", "DwmEnableBlurBehindWindow", {kWindowKnown, kTail8}).ret == kHrInvalidArg);
        CHECK(invoke(r, "dwmapi.dll", "DwmEnableBlurBehindWindow", {kWindowKnown, pv}).ret == kHrNotImpl);
    }

    // ---- uxtheme.dll ----
    {
        Rig r;
        register_ui_shell_routes(r.guest);
        map_read_only(r);

        CHECK(invoke(r, "uxtheme.dll", "IsAppThemed", {}).ret == 0u);
        CHECK(invoke(r, "uxtheme.dll", "CloseThemeData", {0x1234u}).ret == kHrOk);
        CHECK(invoke(r, "uxtheme.dll", "SetWindowTheme", {0u, 0u, 0u}).ret == kHrHandle);
        CHECK(invoke(r, "uxtheme.dll", "SetWindowTheme", {kWindowKnown, 0u, 0u}).ret == kHrNotImpl);
        CHECK(invoke(r, "uxtheme.dll", "IsThemeBackgroundPartiallyTransparent", {1u, 2u, 3u}).ret == 0u);
        CHECK(invoke(r, "uxtheme.dll", "DrawThemeBackgroundEx", zeros(6)).ret == kHrHandle);
        CHECK(invoke_ordinal(r, "uxtheme.dll", 47, zeros(6)).ret == kHrHandle);
        CHECK(invoke_ordinal(r, "uxtheme.dll", 47, {0x1234u, 1u, 2u, 3u, 0u, 0u}).ret == kHrHandle);

        // GetCurrentThemeName zeroes each (buffer, count) pair with a non-zero count; count 0 leaves the buffer alone.
        const uint32_t names = buf(r, 16u);
        CHECK(invoke(r, "uxtheme.dll", "GetCurrentThemeName",
                     {names, 1u, names + 4u, 3u, names + 8u, 0u}).ret == kHrPropIdUnsupported);
        CHECK(r.mem.r(names, 2u) == 0u && r.mem.r(names + 4u, 2u) == 0u && r.mem.r(names + 8u, 2u) == 0xAAAAu);
        CHECK(invoke(r, "uxtheme.dll", "GetCurrentThemeName", {kReadOnly, 1u, 0u, 3u, kUnmapped, 5u}).ret ==
              kHrPropIdUnsupported);
        CHECK(r.mem.r32(kReadOnly) == 0xAAAAAAAAu);

        // A negative cchMax is not a count: the buffer it names is left alone.
        const uint32_t neg = buf(r, 4u);
        CHECK(invoke(r, "uxtheme.dll", "GetCurrentThemeName", {neg, 0xFFFFFFFFu, 0u, 0u, 0u, 0u}).ret ==
              kHrPropIdUnsupported);
        CHECK(all_bytes(r, neg, 4u, 0xAAu));

        // Output pointers at arg 5 (regions, durations) and arg 4 (origin, enum, int, bool) are zeroed when writable.
        const uint32_t out = buf(r, 4u);
        CHECK(invoke(r, "uxtheme.dll", "GetThemeBackgroundRegion", {0u, 0u, 0u, 0u, 0u, out}).ret == kHrHandle);
        CHECK(r.mem.r32(out) == 0u);
        fill(r, out, 4u, 0xAAu);
        CHECK(invoke(r, "uxtheme.dll", "GetThemeTransitionDuration", {0u, 1u, 2u, 3u, 4u, out}).ret == kHrHandle);
        CHECK(r.mem.r32(out) == 0u);
        fill(r, out, 4u, 0xAAu);
        CHECK(invoke(r, "uxtheme.dll", "GetThemePropertyOrigin", {0u, 1u, 2u, 3u, out}).ret == kHrHandle);
        CHECK(r.mem.r32(out) == 4u);
        CHECK(invoke(r, "uxtheme.dll", "GetThemePropertyOrigin", {0u, 1u, 2u, 3u, kReadOnly}).ret == kHrHandle);
        CHECK(r.mem.r32(kReadOnly) == 0xAAAAAAAAu);
        fill(r, out, 4u, 0xAAu);
        CHECK(invoke(r, "uxtheme.dll", "GetThemeEnumValue", {0u, 1u, 2u, 3u, out}).ret == kHrHandle);
        CHECK(r.mem.r32(out) == 0u);
        fill(r, out, 4u, 0xAAu);
        CHECK(invoke(r, "uxtheme.dll", "GetThemeInt", {0u, 1u, 2u, 3u, out}).ret == kHrHandle);
        CHECK(r.mem.r32(out) == 0u);
        fill(r, out, 4u, 0xAAu);
        CHECK(invoke(r, "uxtheme.dll", "GetThemeBool", {0u, 1u, 2u, 3u, out}).ret == kHrHandle);
        CHECK(r.mem.r32(out) == 0u);

        // GetThemeMargins: pMargins is arg 6, so the RECT at arg 5 stays untouched.
        const uint32_t prc = buf(r, 16u), margins = buf(r, 16u);
        fill(r, prc, 16u, 0x55u);
        CHECK(invoke(r, "uxtheme.dll", "GetThemeMargins", {0u, 0u, 1u, 2u, 3u, prc, margins}).ret == kHrHandle);
        CHECK(all_bytes(r, margins, 16u, 0u) && all_bytes(r, prc, 16u, 0x55u));
        CHECK(invoke(r, "uxtheme.dll", "GetThemeMargins", {0u, 0u, 1u, 2u, 3u, prc, kUnmapped}).ret == kHrHandle);

        // GetThemePartSize: THEMESIZE is arg 5 (a value, not a pointer) and SIZE is arg 6 (8 bytes).
        const uint32_t esize_ptr = buf(r, 8u), psz = buf(r, 16u);
        CHECK(invoke(r, "uxtheme.dll", "GetThemePartSize", {0u, 0u, 1u, 2u, prc, esize_ptr, psz}).ret == kHrHandle);
        CHECK(all_bytes(r, psz, 8u, 0u) && all_bytes(r, psz + 8u, 8u, 0xAAu) && all_bytes(r, esize_ptr, 8u, 0xAAu));
        CHECK(invoke(r, "uxtheme.dll", "GetThemePartSize", {0u, 0u, 1u, 2u, prc, 1u, kReadOnly}).ret == kHrHandle);
        CHECK(r.mem.r32(kReadOnly) == 0xAAAAAAAAu);

        // Remaining zero-out routes with a writable and a null pointer.
        CHECK(invoke(r, "uxtheme.dll", "GetThemeBackgroundRegion", zeros(6)).ret == kHrHandle);
        CHECK(invoke(r, "uxtheme.dll", "GetThemeMargins", zeros(7)).ret == kHrHandle);
        CHECK(invoke(r, "uxtheme.dll", "GetThemePartSize", zeros(7)).ret == kHrHandle);
    }

    // ---- wtsapi32.dll and kernel32.dll ----
    {
        Rig r;
        register_ui_shell_routes(r.guest);
        const uint32_t pbuf = buf(r, 4u), pbytes = buf(r, 4u);
        Outcome o = invoke(r, "wtsapi32.dll", "WTSQuerySessionInformationW", {0u, 1u, 5u, pbuf, pbytes});
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented);
        CHECK(r.mem.r32(pbuf) == 0u && r.mem.r32(pbytes) == 0u);
        CHECK(invoke(r, "wtsapi32.dll", "WTSQuerySessionInformationW", {0u, 1u, 5u, kUnmapped, kWrap}).err ==
              kErrCallNotImplemented);
        o = invoke(r, "wtsapi32.dll", "WTSFreeMemory", {kUnmapped});
        CHECK(o.ret == 0u && o.err == 0u);
        o = invoke(r, "kernel32.dll", "WTSGetActiveConsoleSessionId", {});
        CHECK(o.ret == 1u && o.err == 0u);
    }

    // ---- ole32.dll and oleaut32.dll ----
    {
        Rig r;
        register_ui_shell_routes(r.guest);
        map_read_only(r);
        const uint32_t out = buf(r, 4u);
        CHECK(invoke(r, "ole32.dll", "CoGetMalloc", {1u, out}).ret == kHrNotImpl);
        CHECK(r.mem.r32(out) == 0u);
        fill(r, out, 4u, 0xAAu);
        CHECK(invoke(r, "ole32.dll", "CoGetMalloc", {4u, out}).ret == kHrInvalidArg);
        CHECK(r.mem.r32(out) == 0u);
        CHECK(invoke(r, "ole32.dll", "CoGetMalloc", {1u, 0u}).ret == kHrInvalidArg);
        CHECK(invoke(r, "ole32.dll", "CoGetMalloc", {1u, kUnmapped}).ret == kHrInvalidArg);
        CHECK(invoke(r, "ole32.dll", "CoGetMalloc", {1u, kReadOnly}).ret == kHrInvalidArg);
        CHECK(r.mem.r32(kReadOnly) == 0xAAAAAAAAu);

        Outcome o = invoke(r, "oleaut32.dll", "SafeArrayCreateVector", {0u, 0u, 0u});
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented);
        CHECK(invoke(r, "oleaut32.dll", "SafeArrayPutElement", {0u, 0u, 0u}).ret == kHrInvalidArg);
        CHECK(invoke(r, "oleaut32.dll", "SafeArrayPutElement", {1u, 0u, 0u}).ret == kHrNotImpl);
    }

    // ---- user32.dll touch, power, hung-window and layered-window routes ----
    {
        Rig r;
        register_ui_shell_routes(r.guest);
        map_read_only(r);
        Outcome o = invoke(r, "user32.dll", "RegisterTouchWindow", {1u, 0u});
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented);
        o = invoke(r, "user32.dll", "UnregisterTouchWindow", {1u});
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented);

        const uint32_t flags = buf(r, 4u);
        CHECK(invoke(r, "user32.dll", "IsTouchWindow", {kWindowKnown, flags}).ret == 0u);
        CHECK(r.mem.r32(flags) == 0u);
        fill(r, flags, 4u, 0xAAu);
        CHECK(invoke(r, "user32.dll", "IsTouchWindow", {kWindowKnown, kReadOnly}).ret == 0u);
        CHECK(r.mem.r32(kReadOnly) == 0xAAAAAAAAu);

        o = invoke(r, "user32.dll", "GetTouchInputInfo", zeros(4));
        CHECK(o.ret == 0u && o.err == kErrInvalidHandle);
        o = invoke(r, "user32.dll", "CloseTouchInputHandle", {0u});
        CHECK(o.ret == 0u && o.err == kErrInvalidHandle);
        o = invoke(r, "user32.dll", "UnregisterPowerSettingNotification", {0u});
        CHECK(o.ret == 0u && o.err == kErrInvalidHandle);
        o = invoke(r, "user32.dll", "IsHungAppWindow", {kWindowKnown});
        CHECK(o.ret == 0u);
        o = invoke(r, "user32.dll", "UpdateLayeredWindowIndirect", {kWindowKnown, kUnmapped});
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented);
    }

    // ---- RealGetWindowClassW forwards to GetClassNameW; without it bound the route reports not implemented ----
    {
        Rig r;
        register_ui_shell_routes(r.guest);
        Outcome o = invoke(r, "user32.dll", "RealGetWindowClassW", {kWindowKnown, 0x4444u, 16u});
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented);

        static uint32_t seen[3];
        r.reg.add("user32.dll", "GetClassNameW", Conv::Stdcall, 3u, [](Cpu& c) -> uint32_t {
            seen[0] = c.arg(0u);
            seen[1] = c.arg(1u);
            seen[2] = c.arg(2u);
            return 7u;
        });
        seen[0] = seen[1] = seen[2] = 0u;
        o = invoke(r, "user32.dll", "RealGetWindowClassW", {kWindowKnown, 0x4444u, 16u});
        CHECK(o.ret == 7u && seen[0] == kWindowKnown && seen[1] == 0x4444u && seen[2] == 16u);
    }

    // ---- RealGetWindowClassW propagates a failing GetClassNameW's return value and last error exactly ----
    {
        Rig r;
        register_ui_shell_routes(r.guest);
        r.reg.add("user32.dll", "GetClassNameW", Conv::Stdcall, 3u, [&r](Cpu&) -> uint32_t {
            r.guest.set_last_error(kErrInvalidWindow);
            return 0u;
        });
        const Outcome o = invoke(r, "user32.dll", "RealGetWindowClassW", {kWindowKnown, 0x4444u, 16u});
        CHECK(o.ret == 0u && o.err == kErrInvalidWindow);
    }

    // ---- ChangeWindowMessageFilterEx: live hwnd check, optional struct with cbSize >= 8 ----
    {
        Rig r;
        register_ui_shell_routes(r.guest);
        map_read_only(r);
        r.host.window_handles[kWindowKnown] = 0x1234u;

        CHECK(invoke(r, "user32.dll", "ChangeWindowMessageFilterEx", {kWindowMissing, 0x4Au, 1u, 0u}).ret == 0u);
        CHECK(invoke(r, "user32.dll", "ChangeWindowMessageFilterEx", {kWindowMissing, 0x4Au, 1u, 0u}).err ==
              kErrInvalidWindow);
        CHECK(invoke(r, "user32.dll", "ChangeWindowMessageFilterEx", {0u, 0x4Au, 1u, 0u}).err == kErrInvalidWindow);

        Outcome o = invoke(r, "user32.dll", "ChangeWindowMessageFilterEx", {kWindowKnown, 0x4Au, 1u, 0u});
        CHECK(o.ret == 1u && o.err == 0u);

        const uint32_t cfs = buf(r, 8u);
        r.mem.w32(cfs, 8u);
        r.mem.w32(cfs + 4u, 0xAAAAAAAAu);
        o = invoke(r, "user32.dll", "ChangeWindowMessageFilterEx", {kWindowKnown, 0x4Au, 1u, cfs});
        CHECK(o.ret == 1u && o.err == 0u && r.mem.r32(cfs + 4u) == 0u && r.mem.r32(cfs) == 8u);

        r.mem.w32(cfs, 4u);
        r.mem.w32(cfs + 4u, 0x55u);
        o = invoke(r, "user32.dll", "ChangeWindowMessageFilterEx", {kWindowKnown, 0x4Au, 1u, cfs});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter && r.mem.r32(cfs + 4u) == 0x55u);
        o = invoke(r, "user32.dll", "ChangeWindowMessageFilterEx", {kWindowKnown, 0x4Au, 1u, kReadOnly});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter && r.mem.r32(kReadOnly) == 0xAAAAAAAAu);
        o = invoke(r, "user32.dll", "ChangeWindowMessageFilterEx", {kWindowKnown, 0x4Au, 1u, kUnmapped});
        CHECK(o.ret == 0u && o.err == kErrInvalidParameter);
    }

    // ---- gdi32.dll GetCharABCWidthsFloatW: 12-byte ABCFLOAT entries {0.0f, 8.0f, 0.0f} ----
    {
        Rig r;
        register_ui_shell_routes(r.guest);
        map_read_only(r);
        float eight = 8.0f;
        uint32_t eight_bits = 0u;
        std::memcpy(&eight_bits, &eight, sizeof eight_bits);
        CHECK(eight_bits == kAbcBBits);

        const uint32_t abc = buf(r, 36u);
        Outcome o = invoke(r, "gdi32.dll", "GetCharABCWidthsFloatW", {0x1u, 65u, 67u, abc});
        CHECK(o.ret == 1u && o.err == 0u);
        for (uint32_t i = 0; i < 3u; ++i) {
            CHECK(r.mem.r32(abc + 12u * i) == 0u && r.mem.r32(abc + 12u * i + 4u) == kAbcBBits &&
                  r.mem.r32(abc + 12u * i + 8u) == 0u);
        }
        o = invoke(r, "gdi32.dll", "GetCharABCWidthsFloatW", {0x1u, 65u, 65u, abc});
        CHECK(o.ret == 1u && r.mem.r32(abc + 4u) == kAbcBBits);

        // Rejections set ERROR_INVALID_PARAMETER and write nothing.
        fill(r, abc, 36u, 0xAAu);
        CHECK(invoke(r, "gdi32.dll", "GetCharABCWidthsFloatW", {0u, 65u, 67u, abc}).err == kErrInvalidParameter);
        CHECK(invoke(r, "gdi32.dll", "GetCharABCWidthsFloatW", {0x1u, 67u, 65u, abc}).err == kErrInvalidParameter);
        CHECK(invoke(r, "gdi32.dll", "GetCharABCWidthsFloatW", {0x1u, 0u, 65536u, abc}).err == kErrInvalidParameter);
        CHECK(invoke(r, "gdi32.dll", "GetCharABCWidthsFloatW", {0x1u, 0u, 0xFFFFFFFFu, abc}).err ==
              kErrInvalidParameter);
        CHECK(invoke(r, "gdi32.dll", "GetCharABCWidthsFloatW", {0x1u, 0u, 65535u, 0u}).err == kErrInvalidParameter);
        CHECK(invoke(r, "gdi32.dll", "GetCharABCWidthsFloatW", {0x1u, 0u, 65535u, kReadOnly}).err ==
              kErrInvalidParameter);
        CHECK(invoke(r, "gdi32.dll", "GetCharABCWidthsFloatW", {0x1u, 65u, 67u, kUnmapped}).err == kErrInvalidParameter);
        CHECK(all_bytes(r, abc, 36u, 0xAAu) && r.mem.r32(kReadOnly) == 0xAAAAAAAAu);

        o = invoke(r, "gdi32.dll", "RemoveFontResourceExW", {0u, 0u, 0u});
        CHECK(o.ret == 0u && o.err == kErrCallNotImplemented);
    }

    std::printf("x86-ui-shell-routes: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
