// SPDX-License-Identifier: GPL-3.0-or-later
// Off-device checks for uwph-u32c.dll: nonclient geometry and object/system
// queries against host Wine user32; keyboard translation against fixed US
// layout values. Host theme metrics may differ from the backend's classic
// 96 DPI values, so geometry is compared by delta or against fixed values.
#include <windows.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <initializer_list>
#define CHECK(x) do { if (!(x)) { printf("FAIL line %d: %s\n", __LINE__, #x); exit(1); } } while (0)

static HMODULE module;
template<class F> static F api(const char* name) {
 auto f = reinterpret_cast<F>(GetProcAddress(module, name)); CHECK(f); return f;
}

static unsigned metrics() {
 auto metric = api<decltype(&GetSystemMetrics)>("GetSystemMetrics");
 auto adjust = api<decltype(&AdjustWindowRectEx)>("AdjustWindowRectEx");
 unsigned n = 0;
 for (int index : {SM_CXBORDER, SM_CYBORDER, SM_CXDLGFRAME, SM_CYDLGFRAME, SM_CXEDGE, SM_CYEDGE}) {
  SetLastError(0xdead); CHECK(metric(index) == GetSystemMetrics(index)); CHECK(GetLastError() == 0xdead); ++n;
 }
 for (int index : {-1, 0x7fffffff}) { SetLastError(0xdead); CHECK(metric(index) == 0); CHECK(GetLastError() == 0xdead); ++n; }
 struct M { int index, value; };
 for (M m : {M{SM_CXFRAME, 4}, M{SM_CYFRAME, 4}, M{SM_CYCAPTION, 19}, M{SM_CYSMCAPTION, 17}, M{SM_CYMENU, 20}}) {
  CHECK(metric(m.index) == m.value); ++n;
 }
 // Each implementation's AdjustWindowRectEx must agree with its own metrics.
 for (int backend = 0; backend < 2; ++backend) {
  auto m = backend ? metric : &GetSystemMetrics;
  auto a = backend ? adjust : &AdjustWindowRectEx;
  for (DWORD style : {DWORD(WS_BORDER), DWORD(WS_DLGFRAME), DWORD(WS_CAPTION), DWORD(WS_CAPTION | WS_THICKFRAME)})
  for (DWORD ex : {DWORD(0), DWORD(WS_EX_TOOLWINDOW), DWORD(WS_EX_CLIENTEDGE)})
  for (BOOL menu : {FALSE, TRUE}) {
   RECT r{0, 0, 100, 100}; CHECK(a(&r, style, menu, ex));
   int frame = (style & WS_THICKFRAME) ? m(SM_CXFRAME) : ((style & WS_DLGFRAME) ? m(SM_CXDLGFRAME) : m(SM_CXBORDER));
   if (ex & WS_EX_CLIENTEDGE) frame += m(SM_CXEDGE);
   int caption = ((style & WS_CAPTION) == WS_CAPTION) ? m((ex & WS_EX_TOOLWINDOW) ? SM_CYSMCAPTION : SM_CYCAPTION) : 0;
   CHECK(r.left == -frame && r.right == 100 + frame && r.bottom == 100 + frame);
   CHECK(r.top == -frame - caption - (menu ? m(SM_CYMENU) : 0)); ++n;
  }
 }
 // WS_BORDER or WS_DLGFRAME alone stays symmetric: only WS_CAPTION adds a caption.
 for (DWORD border : {DWORD(0), DWORD(WS_BORDER), DWORD(WS_DLGFRAME), DWORD(WS_CAPTION)}) {
  RECT r{10, 20, 110, 120}; CHECK(adjust(&r, border, FALSE, 0));
  CHECK((20 - r.top) - (10 - r.left) == (border == WS_CAPTION ? 19 : 0)); ++n;
 }
 // WS_MINIMIZE and WS_EX_STATICEDGE change geometry exactly as in Wine.
 for (DWORD style : {DWORD(0), DWORD(WS_BORDER), DWORD(WS_DLGFRAME), DWORD(WS_CAPTION), DWORD(WS_THICKFRAME), DWORD(WS_CAPTION | WS_THICKFRAME)})
 for (DWORD ex : {DWORD(0), DWORD(WS_EX_DLGMODALFRAME), DWORD(WS_EX_CLIENTEDGE)})
 for (BOOL menu : {FALSE, TRUE})
 for (int variant = 0; variant < 2; ++variant) {
  DWORD s2 = variant ? style : style | WS_MINIMIZE, e2 = variant ? ex | WS_EX_STATICEDGE : ex;
  RECT base{10, 20, 110, 120}, changed = base, ref = base, ref_changed = base;
  CHECK(adjust(&base, style, menu, ex)); CHECK(adjust(&changed, s2, menu, e2));
  CHECK(AdjustWindowRectEx(&ref, style, menu, ex)); CHECK(AdjustWindowRectEx(&ref_changed, s2, menu, e2));
  CHECK(changed.left - base.left == ref_changed.left - ref.left);
  CHECK(changed.top - base.top == ref_changed.top - ref.top);
  CHECK(changed.right - base.right == ref_changed.right - ref.right);
  CHECK(changed.bottom - base.bottom == ref_changed.bottom - ref.bottom); ++n;
 }
 return n;
}

static unsigned objects() {
 auto query = api<decltype(&GetUserObjectInformationA)>("GetUserObjectInformationA");
 auto desktop = api<decltype(&GetThreadDesktop)>("GetThreadDesktop");
 HANDLE guest = desktop(GetCurrentThreadId()), host = GetThreadDesktop(GetCurrentThreadId());
 unsigned n = 0;
 for (DWORD len = 0; len <= 32; ++len) {
  unsigned char actual[40], expected[40]; memset(actual, 0xa5, 40); memset(expected, 0xa5, 40);
  DWORD need = 0, ref = 0; SetLastError(0xdead);
  BOOL want = GetUserObjectInformationA(host, UOI_FLAGS, expected, len, &ref);
  DWORD error = GetLastError(); SetLastError(0xdead);
  CHECK(query(guest, UOI_FLAGS, actual, len, &need) == want);
  CHECK(need == ref && need == sizeof(USEROBJECTFLAGS));
  CHECK(GetLastError() == error); CHECK(!memcmp(actual, expected, 40)); ++n;
 }
 for (int index : {UOI_NAME, UOI_TYPE}) for (DWORD len = 0; len <= 24; ++len) for (bool null_out : {false, true}) {
  unsigned char actual[40], expected[40]; memset(actual, 0xa5, 40); memset(expected, 0xa5, 40);
  DWORD need = 0, ref = 0; SetLastError(0xdead);
  BOOL want = GetUserObjectInformationA(host, index, null_out ? nullptr : expected, len, &ref);
  DWORD error = GetLastError(); SetLastError(0xdead);
  CHECK(query(guest, index, null_out ? nullptr : actual, len, &need) == want);
  CHECK(need == ref && GetLastError() == error && !memcmp(actual, expected, 40)); ++n;
 }
 DWORD needed = 0; SetLastError(0xdead);
 CHECK(!query(guest, UOI_FLAGS, nullptr, 12, &needed) && GetLastError() == ERROR_NOACCESS && needed == 12);
 SetLastError(0xdead); CHECK(!query(reinterpret_cast<HANDLE>(1), UOI_FLAGS, nullptr, 0, &needed));
 CHECK(GetLastError() == ERROR_INVALID_HANDLE);
 return n;
}

static unsigned parameters() {
 auto query = api<decltype(&SystemParametersInfoW)>("SystemParametersInfoW");
 const struct { UINT action, value; } cases[] = {
  {SPI_GETKEYBOARDDELAY, 1}, {SPI_GETKEYBOARDSPEED, 31}, {SPI_GETMOUSEHOVERWIDTH, 4}, {SPI_GETMOUSEHOVERHEIGHT, 4},
  {SPI_GETMOUSEHOVERTIME, 400}, {SPI_GETMOUSESPEED, 10}, {SPI_GETWHEELSCROLLLINES, 3}, {SPI_GETWHEELSCROLLCHARS, 3}};
 unsigned n = 0;
 for (auto c : cases) {
  struct { UINT before, value, after; } out = {0x11223344, 0, 0x55667788};
  SetLastError(0xdead); CHECK(SystemParametersInfoW(c.action, 0, &out.value, 0)); CHECK(GetLastError() == 0xdead);
  SetLastError(0xdead); CHECK(query(c.action, 123, &out.value, 0));
  CHECK(out.value == c.value && GetLastError() == 0xdead && out.before == 0x11223344 && out.after == 0x55667788);
  SetLastError(0xdead); CHECK(!SystemParametersInfoW(c.action, 0, nullptr, 0)); CHECK(GetLastError() == 0xdead);
  SetLastError(0xdead); CHECK(!query(c.action, 0, nullptr, 0)); CHECK(GetLastError() == 0xdead); ++n;
 }
 UINT value = 0;
 SetLastError(0xdead); CHECK(!query(SPI_SETMOUSESPEED, 0, reinterpret_cast<void*>(15), 0)); CHECK(GetLastError() == ERROR_NOT_SUPPORTED);
 CHECK(query(SPI_GETMOUSESPEED, 0, &value, 0) && value == 10);
 return n;
}

// Fixed US layout expectations (Windows kbdus, CAPLOK letters). Host Wine is
// not a usable oracle here: with a display it follows the host X keymap, and
// its built-in table ignores Shift under Caps Lock.
static void expect(UINT vk, BYTE shift, BYTE ctrl, BYTE alt, BYTE caps, int result, WCHAR ch) {
 static auto translate = api<decltype(&ToUnicode)>("ToUnicode");
 for (int capacity = 1; capacity <= 2; ++capacity) {
  BYTE state[256] = {}; state[VK_SHIFT] = shift; state[VK_CONTROL] = ctrl; state[VK_MENU] = alt; state[VK_CAPITAL] = caps;
  WCHAR out[3] = {0xaaaa, 0xbbbb, 0xcccc};
  SetLastError(0xdead);
  int got = translate(vk, 0, state, out, capacity, 0);
  if (got != result || (result > 0 && out[0] != ch))
   printf("vk=%u shift=%u ctrl=%u alt=%u caps=%u: want %d/%04x, got %d/%04x\n", vk, shift, ctrl, alt, caps, result, ch, got, out[0]);
  CHECK(got == result); CHECK(result > 0 ? out[0] == ch : out[0] == 0xaaaa);
  CHECK(out[capacity] == (capacity == 1 ? 0xbbbb : 0xcccc)); CHECK(GetLastError() == 0xdead);
 }
}

static unsigned keyboard() {
 unsigned n = 0;
 const struct { UINT vk; char plain, shifted; } keys[] = {
  {'0','0',')'},{'1','1','!'},{'2','2','@'},{'3','3','#'},{'4','4','$'},{'5','5','%'},{'6','6','^'},{'7','7','&'},
  {'8','8','*'},{'9','9','('},{VK_OEM_MINUS,'-','_'},{VK_OEM_PLUS,'=','+'},{VK_OEM_4,'[','{'},{VK_OEM_6,']','}'},
  {VK_OEM_1,';',':'},{VK_OEM_7,'\'','"'},{VK_OEM_3,'`','~'},{VK_OEM_5,'\\','|'},{VK_OEM_COMMA,',','<'},
  {VK_OEM_PERIOD,'.','>'},{VK_OEM_2,'/','?'},{VK_SPACE,' ',' '}};
 for (BYTE shift : {0, 0x80}) for (BYTE caps : {0, 1}) {
  for (UINT vk = 'A'; vk <= 'Z'; ++vk) {
   bool upper = (shift != 0) != (caps != 0);
   expect(vk, shift, 0, 0, caps, 1, WCHAR(upper ? vk : vk + 32)); // Caps Lock inverts Shift
   expect(vk, shift, 0x80, 0, caps, 1, WCHAR(vk - 'A' + 1));      // Ctrl letters: control codes
   expect(vk, shift, 0x80, 0x80, caps, 0, 0);                     // Ctrl+Alt: no character
   n += 3;
  }
  for (auto k : keys) { expect(k.vk, shift, 0, 0, caps, 1, WCHAR(shift ? k.shifted : k.plain)); ++n; }
  const struct { UINT vk; WCHAR ch; } fixed[] = {{VK_MULTIPLY,'*'},{VK_ADD,'+'},{VK_SUBTRACT,'-'},{VK_DIVIDE,'/'},
   {VK_BACK,'\b'},{VK_TAB,'\t'},{VK_RETURN,'\r'},{VK_ESCAPE,0x1b}};
  for (auto f : fixed) for (BYTE alt : {0, 0x80}) {
   if (alt && f.vk <= VK_DIVIDE && f.vk >= VK_MULTIPLY) continue; // Alt keypad operators: not claimed
   expect(f.vk, shift, 0, alt, caps, 1, f.ch); ++n;
  }
  expect(VK_F1, shift, 0, 0, caps, 0, 0); ++n;
 }
 auto map = api<decltype(&MapVirtualKeyW)>("MapVirtualKeyW");
 const struct { UINT vk, ch; } chars[] = {{VK_BACK,'\b'},{VK_TAB,'\t'},{VK_RETURN,'\r'},{VK_ESCAPE,0x1b},{VK_MULTIPLY,'*'},
  {VK_ADD,'+'},{VK_SUBTRACT,'-'},{VK_DECIMAL,'.'},{VK_DIVIDE,'/'},{'A','A'},{'0','0'},{VK_OEM_MINUS,'-'},{VK_SPACE,' '},
  {VK_F1,0},{0xffff,0}};
 for (auto c : chars) { SetLastError(0xdead); CHECK(map(c.vk, MAPVK_VK_TO_CHAR) == c.ch); CHECK(GetLastError() == 0xdead); ++n; }
 CHECK(map(VK_BACK, MAPVK_VK_TO_VSC) == 0x0e && map(0x0e, MAPVK_VSC_TO_VK) == VK_BACK);
 CHECK(map(VK_NUMPAD0, MAPVK_VK_TO_VSC) == 0x52 && map(0x52, MAPVK_VSC_TO_VK_EX) == VK_NUMPAD0);
 // Lock keys latch the toggle bit on a fresh press only; repeats and releases keep it.
 auto key = api<void (WINAPI*)(int, BOOL)>("uwph_u32c_key_event");
 auto state = api<SHORT (WINAPI*)(int)>("GetKeyState");
 for (int vk : {VK_CAPITAL, VK_NUMLOCK, VK_SCROLL}) {
  CHECK(state(vk) == 0);
  for (int cycle = 0; cycle < 4; ++cycle) {
   SHORT toggle = SHORT((cycle + 1) & 1);
   key(vk, TRUE); CHECK(state(vk) == SHORT(0x8000 | toggle));
   key(vk, TRUE); CHECK(state(vk) == SHORT(0x8000 | toggle));
   key(vk, FALSE); CHECK(state(vk) == toggle); ++n;
  }
 }
 key('A', TRUE); CHECK(state('A') == SHORT(0x8000)); key('A', FALSE); CHECK(state('A') == 0);
 return n;
}

// LoadStringW reads string tables (parity_strings.rc, linked into this test)
// from a module's resource directory; GetKeyboardType reports one keyboard.
static unsigned resources() {
 auto load = api<decltype(&LoadStringW)>("LoadStringW");
 auto type = api<decltype(&GetKeyboardType)>("GetKeyboardType");
 HINSTANCE self = GetModuleHandleW(nullptr); unsigned n = 0;
 for (UINT id : {1u, 2u, 3u, 16u, 17u, 31u, 4000u}) for (int max : {64, 4}) {   // (max 1: Wine leaves the buffer as is, Windows writes "")
  WCHAR a[64], b[64]; wmemset(a, L'x', 64); wmemset(b, L'x', 64);
  int ra = load(self, id, a, max), rb = LoadStringW(self, id, b, max);
  CHECK(ra == rb); CHECK(!memcmp(a, b, sizeof a)); ++n;
 }
 for (UINT id : {1u, 3u, 31u}) {   // max 0: a read-only pointer into the table
  const WCHAR *a = nullptr, *b = nullptr;
  int ra = load(self, id, (LPWSTR)&a, 0), rb = LoadStringW(self, id, (LPWSTR)&b, 0);
  CHECK(ra == rb && a == b && (id == 3 ? !ra : ra > 0)); ++n;
 }
 for (int t : {0, 1, 2}) { CHECK(type(t) == GetKeyboardType(t)); ++n; }
 return n;
}
// DPI_AWARENESS_CONTEXT family: the stateless conversions and predicates are
// compared against host Wine user32 over the public constants and a set of
// encoded NTUSER_DPI_CONTEXT values (valid, invalid version, GDISCALED and
// PROCESS flags, and the "no context" 0). The process/thread state machine is
// first-choice-wins and irreversible, so it is covered by dpi-context-test.sh
// in a fresh process instead.
static unsigned dpi() {
 auto equal = api<decltype(&AreDpiAwarenessContextsEqual)>("AreDpiAwarenessContextsEqual");
 auto aware = api<decltype(&GetAwarenessFromDpiAwarenessContext)>("GetAwarenessFromDpiAwarenessContext");
 auto from = api<decltype(&GetDpiFromDpiAwarenessContext)>("GetDpiFromDpiAwarenessContext");
 auto valid = api<decltype(&IsValidDpiAwarenessContext)>("IsValidDpiAwarenessContext");
 auto thread = api<decltype(&GetThreadDpiAwarenessContext)>("GetThreadDpiAwarenessContext");
 auto process = api<decltype(&IsProcessDPIAware)>("IsProcessDPIAware");
 const DPI_AWARENESS_CONTEXT contexts[] = {
  DPI_AWARENESS_CONTEXT_UNAWARE, DPI_AWARENESS_CONTEXT_SYSTEM_AWARE,
  DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE, DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2,
  DPI_AWARENESS_CONTEXT_UNAWARE_GDISCALED,
  (DPI_AWARENESS_CONTEXT)(UINT_PTR)0, (DPI_AWARENESS_CONTEXT)(UINT_PTR)0x6010,
  (DPI_AWARENESS_CONTEXT)(UINT_PTR)0x6110, (DPI_AWARENESS_CONTEXT)(UINT_PTR)0x20,
  (DPI_AWARENESS_CONTEXT)(UINT_PTR)0x10, (DPI_AWARENESS_CONTEXT)(UINT_PTR)0x6011,
  (DPI_AWARENESS_CONTEXT)(UINT_PTR)0x40006010, (DPI_AWARENESS_CONTEXT)(UINT_PTR)0x80006010,
  (DPI_AWARENESS_CONTEXT)(UINT_PTR)0x1234, (DPI_AWARENESS_CONTEXT)(UINT_PTR)0xffffffffffffffff,
 };
 unsigned n = 0;
 for (DPI_AWARENESS_CONTEXT c : contexts) {
  SetLastError(0xdead);
  CHECK(valid(c) == IsValidDpiAwarenessContext(c)); CHECK(GetLastError() == 0xdead);
  CHECK(aware(c) == GetAwarenessFromDpiAwarenessContext(c));
  CHECK(from(c) == GetDpiFromDpiAwarenessContext(c)); ++n;
 }
 for (DPI_AWARENESS_CONTEXT a : contexts) for (DPI_AWARENESS_CONTEXT b : contexts) {
  SetLastError(0xdead);
  CHECK(equal(a, b) == AreDpiAwarenessContextsEqual(a, b)); CHECK(GetLastError() == 0xdead); ++n;
 }
 // Neither side has chosen a process context in this test process.
 CHECK(thread() == GetThreadDpiAwarenessContext()); CHECK(process() == IsProcessDPIAware()); n += 2;
 return n;
}
// Touch input: no pointer device exists, so no touch handle is ever issued and
// Wine answers ERROR_CALL_NOT_IMPLEMENTED from its unimplemented stubs.
static unsigned touch() {
 auto get = api<decltype(&GetTouchInputInfo)>("GetTouchInputInfo");
 auto close = api<decltype(&CloseTouchInputHandle)>("CloseTouchInputHandle");
 auto devices = api<decltype(&GetPointerDevices)>("GetPointerDevices");
 unsigned n = 0;
 for (HTOUCHINPUT handle : {HTOUCHINPUT(nullptr), HTOUCHINPUT(1), HTOUCHINPUT(0x1234)}) {
  SetLastError(0xdead);
  CHECK(get(handle, 0, nullptr, sizeof(TOUCHINPUT)) == GetTouchInputInfo(handle, 0, nullptr, sizeof(TOUCHINPUT)));
  CHECK(GetLastError() == ERROR_CALL_NOT_IMPLEMENTED);
  SetLastError(0xdead);
  CHECK(close(handle) == CloseTouchInputHandle(handle)); CHECK(GetLastError() == ERROR_CALL_NOT_IMPLEMENTED); ++n;
 }
 // The console exposes no pointer devices at all.
 UINT32 count = 0xffffffff; SetLastError(0xdead);
 CHECK(devices(&count, nullptr)); CHECK(count == 0 && GetLastError() == 0xdead);
 SetLastError(0xdead); CHECK(!devices(nullptr, nullptr)); CHECK(GetLastError() == ERROR_INVALID_PARAMETER);
 return n + 2;
}

static int WINAPI parity_box_presenter(LPCWSTR text, LPCWSTR caption, UINT type) {
 return (text && !wcscmp(text, L"first") && caption && !wcscmp(caption, L"ParityCap") && type == MB_OKCANCEL) ? IDOK : IDCANCEL;
}

static unsigned owned_routes() {
 unsigned n = 0;

 // IntersectRect differential checks
 {
  auto gIntersect = api<decltype(&IntersectRect)>("IntersectRect");
  const RECT cases[][2] = {
   {{10, 20, 100, 80}, {50, 40, 150, 120}},
   {{10, 20, 100, 80}, {100, 20, 200, 80}},
   {{10, 20, 100, 80}, {0, 0, 5, 5}},
   {{10, 20, 10, 80}, {0, 0, 100, 100}},
  };
  for (const auto& c : cases) {
   RECT ga{}, ha{};
   CHECK(gIntersect(&ga, &c[0], &c[1]) == IntersectRect(&ha, &c[0], &c[1]));
   CHECK(!memcmp(&ga, &ha, sizeof ga));
   ++n;
  }
  RECT ga = cases[0][0], ha = cases[0][0];
  CHECK(gIntersect(&ga, &ga, &cases[0][1]) == IntersectRect(&ha, &ha, &cases[0][1]));
  CHECK(!memcmp(&ga, &ha, sizeof ga));
  ++n;
 }

 // DisableProcessWindowsGhosting: guest preserves LastError cleanly
 {
  auto gGhost = api<void (WINAPI*)()>("DisableProcessWindowsGhosting");
  SetLastError(0xdead);
  gGhost();
  CHECK(GetLastError() == 0xdead);
  ++n;
 }

 // RegisterClipboardFormatA + GetClipboardFormatNameW differential checks
 {
  auto gRegA = api<decltype(&RegisterClipboardFormatA)>("RegisterClipboardFormatA");
  auto gRegW = api<decltype(&RegisterClipboardFormatW)>("RegisterClipboardFormatW");
  auto gNameW = api<decltype(&GetClipboardFormatNameW)>("GetClipboardFormatNameW");
  UINT g1 = gRegA("U32cParityClipFmt"), h1 = RegisterClipboardFormatA("U32cParityClipFmt");
  UINT g2 = gRegA("u32cparityclipfmt"), h2 = RegisterClipboardFormatA("u32cparityclipfmt");
  CHECK(g1 >= 0xc000 && g1 == g2 && g1 == gRegW(L"U32CPARITYCLIPFMT"));
  CHECK(h1 >= 0xc000 && h1 == h2 && h1 == RegisterClipboardFormatW(L"U32CPARITYCLIPFMT"));
  WCHAR gn[32]{}, hn[32]{};
  CHECK(gNameW(g1, gn, 32) == GetClipboardFormatNameW(h1, hn, 32) && !wcscmp(gn, hn));
  SetLastError(0xdead);
  BOOL gEmpty = gRegA("") == 0 && GetLastError() == ERROR_INVALID_NAME;
  SetLastError(0xdead);
  BOOL hEmpty = RegisterClipboardFormatA("") == 0 && GetLastError() == ERROR_INVALID_NAME;
  CHECK(gEmpty && hEmpty);
  n += 3;
 }

 // ToAscii / ToAsciiEx against US layout expectations + break-scan no-clobber parity
 {
  auto gToAscii = api<decltype(&ToAscii)>("ToAscii");
  auto gToAsciiEx = api<decltype(&ToAsciiEx)>("ToAsciiEx");
  auto gLayout = api<decltype(&GetKeyboardLayout)>("GetKeyboardLayout");
  BYTE ks[256]{}; WORD gOut = 0, hOut = 0;
  CHECK(gToAscii('A', 0x1e, ks, &gOut, 0) == 1 && LOBYTE(gOut) == 'a');
  ks[VK_SHIFT] = 0x80; gOut = 0;
  CHECK(gToAscii('A', 0x1e, ks, &gOut, 0) == 1 && LOBYTE(gOut) == 'A');
  gOut = 0x5a5a; hOut = 0x5a5a;
  CHECK(gToAscii('A', 0x801e, ks, &gOut, 0) == ToAscii('A', 0x801e, ks, &hOut, 0) && gOut == 0x5a5a && hOut == 0x5a5a);
  CHECK(gToAsciiEx(VK_F1, 0x3b, ks, &gOut, 0, gLayout(0)) == 0);
  n += 2;
 }

 // GetKeyNameTextA fixed US-layout names + truncation
 {
  auto gKeyName = api<decltype(&GetKeyNameTextA)>("GetKeyNameTextA");
  char kn[32]{};
  CHECK(gKeyName(0x1eL << 16, kn, sizeof kn) == 1 && !strcmp(kn, "A"));
  CHECK(gKeyName(0x1cL << 16, kn, sizeof kn) == 5 && !strcmp(kn, "Enter"));
  CHECK(gKeyName((0x1cL << 16) | (1L << 24), kn, sizeof kn) == 9 && !strcmp(kn, "Num Enter"));
  CHECK(gKeyName((0x1cL << 16) | (1L << 24), kn, 4) == 3 && !strcmp(kn, "Num"));
  CHECK(gKeyName(0x36L << 16, kn, sizeof kn) == 11 && !strcmp(kn, "Right Shift"));
  CHECK(gKeyName((0x36L << 16) | (1L << 25), kn, sizeof kn) == 5 && !strcmp(kn, "Shift"));
  CHECK(gKeyName(0x7fL << 16, kn, sizeof kn) == 0);
  n += 2;
 }

 // LoadStringA differential checks on parity_strings.rc
 {
  auto gLoadA = api<decltype(&LoadStringA)>("LoadStringA");
  HINSTANCE self = GetModuleHandleW(nullptr);
  for (UINT id : {1u, 2u, 17u, 31u, 4000u}) for (int max : {64, 4}) {
   char a[64], b[64]; memset(a, 'x', sizeof a); memset(b, 'x', sizeof b);
   int ra = gLoadA(self, id, a, max), rb = LoadStringA(self, id, b, max);
   CHECK(ra == rb && !memcmp(a, b, sizeof a));
   ++n;
  }
 }

 // ChangeDisplaySettingsW / ChangeDisplaySettingsExW invalid mode/device parity
 {
  auto gCds = api<decltype(&ChangeDisplaySettingsW)>("ChangeDisplaySettingsW");
  auto gCdsEx = api<decltype(&ChangeDisplaySettingsExW)>("ChangeDisplaySettingsExW");
  DEVMODEW dm{};
  CHECK(gCds(&dm, CDS_TEST) == ChangeDisplaySettingsW(&dm, CDS_TEST));
  dm.dmSize = sizeof dm;
  dm.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | DM_BITSPERPEL | DM_DISPLAYFREQUENCY;
  dm.dmPelsWidth = 1; dm.dmPelsHeight = 1; dm.dmBitsPerPel = 1; dm.dmDisplayFrequency = 1;
  CHECK(gCds(&dm, CDS_TEST) == ChangeDisplaySettingsW(&dm, CDS_TEST));
  CHECK(gCdsEx(L"\\\\.\\NO_SUCH_DISPLAY_99", nullptr, nullptr, 0, nullptr) ==
        ChangeDisplaySettingsExW(L"\\\\.\\NO_SUCH_DISPLAY_99", nullptr, nullptr, 0, nullptr));
  n += 3;
 }

 // Window object APIs: GetWindowRect, GetWindowInfo, GetClassNameA, SetWindowTextA,
 // GetWindowTextLengthA, FindWindowW, FindWindowExA, GetCapture, WindowFromPoint,
 // SetWindowPlacement, GetSystemMenu, GetLastActivePopup
 {
  auto gReg = api<decltype(&RegisterClassW)>("RegisterClassW");
  auto gUnreg = api<decltype(&UnregisterClassW)>("UnregisterClassW");
  auto gCreate = api<decltype(&CreateWindowExW)>("CreateWindowExW");
  auto gDestroy = api<decltype(&DestroyWindow)>("DestroyWindow");
  auto gDef = api<decltype(&DefWindowProcW)>("DefWindowProcW");
  auto gDesk = api<decltype(&GetDesktopWindow)>("GetDesktopWindow");
  auto gRect = api<decltype(&GetWindowRect)>("GetWindowRect");
  auto gInfo = api<decltype(&GetWindowInfo)>("GetWindowInfo");
  auto gClassA = api<decltype(&GetClassNameA)>("GetClassNameA");
  auto gSetTextA = api<decltype(&SetWindowTextA)>("SetWindowTextA");
  auto gTextLenA = api<decltype(&GetWindowTextLengthA)>("GetWindowTextLengthA");
  auto gFindW = api<decltype(&FindWindowW)>("FindWindowW");
  auto gFindExA = api<decltype(&FindWindowExA)>("FindWindowExA");
  auto gGetCap = api<decltype(&GetCapture)>("GetCapture");
  auto gPtWin = api<decltype(&WindowFromPoint)>("WindowFromPoint");
  auto gGetPlace = api<decltype(&GetWindowPlacement)>("GetWindowPlacement");
  auto gSetPlace = api<decltype(&SetWindowPlacement)>("SetWindowPlacement");
  auto gSysMenu = api<decltype(&GetSystemMenu)>("GetSystemMenu");
  auto gEnableMenu = api<decltype(&EnableMenuItem)>("EnableMenuItem");
  auto gPopup = api<decltype(&GetLastActivePopup)>("GetLastActivePopup");

  WNDCLASSW gwc{}; gwc.lpfnWndProc = gDef; gwc.lpszClassName = L"ParityOwnedCls";
  WNDCLASSW hwc{}; hwc.lpfnWndProc = DefWindowProcW; hwc.lpszClassName = L"ParityOwnedCls";
  CHECK(gReg(&gwc) != 0 && RegisterClassW(&hwc) != 0);
  HWND gw = gCreate(0, L"ParityOwnedCls", L"Init", WS_OVERLAPPEDWINDOW, 10, 20, 300, 200, 0, 0, 0, 0);
  HWND hw = CreateWindowExW(0, L"ParityOwnedCls", L"Init", WS_OVERLAPPEDWINDOW, 10, 20, 300, 200, 0, 0, 0, 0);
  CHECK(gw && hw);

  RECT gr{}, hr{};
  CHECK(gRect(gw, &gr) && GetWindowRect(hw, &hr));
  CHECK((gr.right - gr.left) == (hr.right - hr.left) && (gr.bottom - gr.top) == (hr.bottom - hr.top));

  WINDOWINFO gwi{}, hwi{}; gwi.cbSize = sizeof gwi; hwi.cbSize = sizeof hwi;
  CHECK(gInfo(gw, &gwi) && GetWindowInfo(hw, &hwi));
  CHECK(gwi.cbSize == hwi.cbSize && gwi.dwStyle == hwi.dwStyle && gwi.dwExStyle == hwi.dwExStyle &&
        gwi.wCreatorVersion == hwi.wCreatorVersion);
  WINDOWINFO gdwi{}, hdwi{}; gdwi.cbSize = sizeof gdwi; hdwi.cbSize = sizeof hdwi;
  CHECK(gInfo(gDesk(), &gdwi) && GetWindowInfo(GetDesktopWindow(), &hdwi));
  CHECK(gdwi.atomWindowType == hdwi.atomWindowType);

  char gcn[32]{}, hcn[32]{};
  CHECK(gClassA(gw, gcn, sizeof gcn) == GetClassNameA(hw, hcn, sizeof hcn) && !strcmp(gcn, hcn));
  CHECK(gClassA(gw, gcn, 5) == GetClassNameA(hw, hcn, 5) && !strcmp(gcn, hcn));
  CHECK(gClassA(gDesk(), gcn, sizeof gcn) == GetClassNameA(GetDesktopWindow(), hcn, sizeof hcn) && !strcmp(gcn, hcn));

  CHECK(gSetTextA(gw, "Ansi Parity") == SetWindowTextA(hw, "Ansi Parity"));
  CHECK(gTextLenA(gw) == GetWindowTextLengthA(hw));
  CHECK(gFindW(L"parityownedcls", L"ansi parity") == gw && FindWindowW(L"parityownedcls", L"ansi parity") == hw);

  HWND gc = gCreate(0, L"ParityOwnedCls", L"Child", WS_CHILD, 5, 5, 40, 20, gw, (HMENU)7, 0, 0);
  HWND hc = CreateWindowExW(0, L"ParityOwnedCls", L"Child", WS_CHILD, 5, 5, 40, 20, hw, (HMENU)7, 0, 0);
  CHECK(gc && hc);
  CHECK(gFindW(L"ParityOwnedCls", L"Child") == 0 && FindWindowW(L"ParityOwnedCls", L"Child") == 0);
  CHECK(gFindExA(gw, 0, "parityownedcls", "child") == gc && FindWindowExA(hw, 0, "parityownedcls", "child") == hc);
  CHECK(gFindExA(gw, 0, "", "child") == 0 && FindWindowExA(hw, 0, "", "child") == 0);

  CHECK(gGetCap() == GetCapture() && gGetCap() == nullptr);
  CHECK(gPtWin(POINT{-10000, -10000}) == WindowFromPoint(POINT{-10000, -10000}));

  WINDOWPLACEMENT badWp{};
  SetLastError(0xdead);
  BOOL gBadWp = !gSetPlace(gw, &badWp) && GetLastError() == ERROR_INVALID_PARAMETER;
  SetLastError(0xdead);
  BOOL hBadWp = !SetWindowPlacement(hw, &badWp) && GetLastError() == ERROR_INVALID_PARAMETER;
  CHECK(gBadWp && hBadWp);
  WINDOWPLACEMENT gwp{}, hwp{}; gwp.length = sizeof gwp; hwp.length = sizeof hwp;
  CHECK(gGetPlace(gw, &gwp) && GetWindowPlacement(hw, &hwp));
  CHECK((gwp.rcNormalPosition.right - gwp.rcNormalPosition.left) == (hwp.rcNormalPosition.right - hwp.rcNormalPosition.left));

  HMENU gSys = gSysMenu(gw, FALSE), hSys = GetSystemMenu(hw, FALSE);
  CHECK(gSys && hSys && gSysMenu(gw, FALSE) == gSys && GetSystemMenu(hw, FALSE) == hSys);
  CHECK(gEnableMenu(gSys, SC_CLOSE, MF_BYCOMMAND | MF_GRAYED) == EnableMenuItem(hSys, SC_CLOSE, MF_BYCOMMAND | MF_GRAYED));
  CHECK(gEnableMenu(gSys, SC_CLOSE, MF_BYCOMMAND | MF_ENABLED) == EnableMenuItem(hSys, SC_CLOSE, MF_BYCOMMAND | MF_ENABLED));
  CHECK(gSysMenu(gw, TRUE) == nullptr && GetSystemMenu(hw, TRUE) == nullptr);

  CHECK(gPopup(gw) == gw && GetLastActivePopup(hw) == hw);
  CHECK(gPopup(gDesk()) == gDesk() && GetLastActivePopup(GetDesktopWindow()) == GetDesktopWindow());
  SetLastError(0xdead);
  BOOL gNullPop = gPopup(nullptr) == nullptr && GetLastError() == ERROR_INVALID_WINDOW_HANDLE;
  SetLastError(0xdead);
  BOOL hNullPop = GetLastActivePopup(nullptr) == nullptr && GetLastError() == ERROR_INVALID_WINDOW_HANDLE;
  CHECK(gNullPop && hNullPop);

  CHECK(gDestroy(gc) && DestroyWindow(hc));
  CHECK(gDestroy(gw) && DestroyWindow(hw));
  CHECK(gUnreg(L"ParityOwnedCls", 0) && UnregisterClassW(L"ParityOwnedCls", 0));
  n += 12;
 }

 // MessageBoxIndirectA and MessageBoxTimeoutA on guest uwph-u32c.dll (host Wine would block headless GUI)
 {
  auto gSetBox = api<void (WINAPI*)(int (WINAPI*)(LPCWSTR, LPCWSTR, UINT))>("uwph_u32c_set_message_box");
  auto gBoxIndA = api<decltype(&MessageBoxIndirectA)>("MessageBoxIndirectA");
  auto gBoxToA = api<int (WINAPI*)(HWND, LPCSTR, LPCSTR, UINT, WORD, DWORD)>("MessageBoxTimeoutA");
  MSGBOXPARAMSA mbp{};
  SetLastError(0xdead);
  CHECK(gBoxIndA(&mbp) == 0 && GetLastError() == ERROR_INVALID_PARAMETER);
  mbp.cbSize = sizeof mbp;
  mbp.hInstance = GetModuleHandleW(nullptr);
  mbp.lpszText = MAKEINTRESOURCEA(1);
  mbp.lpszCaption = "ParityCap";
  mbp.dwStyle = MB_OKCANCEL;
  gSetBox(parity_box_presenter);
  CHECK(gBoxIndA(&mbp) == IDOK);
  CHECK(gBoxToA(nullptr, "first", "ParityCap", MB_OKCANCEL, 0, 50) == IDOK);
  gSetBox(nullptr);
  n += 3;
 }

 return n;
}

int main() {
 module = LoadLibraryW(L"uwph-u32c.dll"); CHECK(module);
 unsigned geometry = metrics(), object = objects(), parameter = parameters(), keys = keyboard(), strings = resources();
 unsigned awareness = dpi(), touches = touch(), owned = owned_routes();
 printf("PASS: Wine parity: %u metrics/geometry, %u object queries, %u parameters, %u keyboard checks, %u string/keyboard-type checks, %u DPI awareness checks, %u touch checks, %u owned-route checks (off-device)\n",
        geometry, object, parameter, keys, strings, awareness, touches, owned);
}
