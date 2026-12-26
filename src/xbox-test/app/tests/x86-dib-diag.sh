#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# CreateDIBSection at 1, 4, 8, 16, 24 and 32bpp (DWORD rows, orientation, color table, rejections and
# the size cap), and the bounded PE32 diagnostic lines (OutputDebugStringA/W, first-chance exceptions,
# TerminateProcess, int 0x29), through the interpreter, built with ASan+UBSan. Deterministic and
# console-free.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
cc32="${I686_CC:-$(command -v i686-w64-mingw32-gcc || true)}"
if [[ -z $cc32 ]]; then
  cc32=$(ls -d /nix/store/*-i686-w64-mingw32-gcc-wrapper-*/bin/i686-w64-mingw32-gcc 2>/dev/null | head -n1 || true)
fi
cc=("$cc32")
if [[ -z $cc32 ]]; then
  # No mingw: clang can still link this freestanding fixture against Wine's import libraries.
  command -v clang >/dev/null && [[ -d /usr/lib/wine/i386-windows ]] || { echo "x86-dib-diag: no i686 PE toolchain (set I686_CC)" >&2; exit 1; }
  cc=(clang --target=i686-w64-windows-gnu -fuse-ld=lld -L/usr/lib/wine/i386-windows)
fi
tmp=$(mktemp -d "${TMPDIR:-/tmp}/x86-dib-diag.XXXXXX"); trap 'rm -rf "$tmp"' EXIT
"${CXX:-c++}" -std=c++17 -O1 -g -mno-red-zone -fsanitize=address,undefined -fno-sanitize-recover=undefined -Wall -Wextra -Werror \
  "$here/x86-dib-diag.cpp" -o "$tmp/x86-dib-diag"
cat > "$tmp/x86-dib-diag.c" <<'FIXTURE'
/* SPDX-License-Identifier: GPL-3.0-or-later
 * Freestanding i686 (PE32) fixture for x86-dib-diag.sh; MODE picks the scenario.
 * 0: CreateDIBSection at each depth and its rejections, OutputDebugStringA/W text, a rate-limit
 *    burst, and a RaiseException that the top-level filter continues.
 * 1: an unhandled write to address 0. 2: TerminateProcess on this process.
 * 3: int 0x29 with the fast-fail code in ECX. */
#ifndef MODE
#define MODE 0
#endif
typedef unsigned int u32;
typedef int i32;
typedef unsigned short u16;
typedef unsigned char u8;
#define WINAPI __attribute__((stdcall))
#define IMP __declspec(dllimport)
IMP void* WINAPI GetStdHandle(u32);
IMP int WINAPI WriteFile(void*, const void*, u32, u32*, void*);
IMP void WINAPI ExitProcess(u32);
IMP void WINAPI OutputDebugStringA(const char*);
IMP void WINAPI OutputDebugStringW(const u16*);
IMP void* WINAPI GetCurrentProcess(void);
IMP int WINAPI TerminateProcess(void*, u32);
IMP void WINAPI RaiseException(u32, u32, u32, const u32*);
IMP void* WINAPI SetUnhandledExceptionFilter(long (WINAPI*)(void*));
IMP u32 WINAPI GetLastError(void);
IMP void* WINAPI CreateCompatibleDC(void*);
IMP void* WINAPI CreateCompatibleBitmap(void*, int, int);
IMP void* WINAPI CreateDIBSection(void*, const void*, u32, void**, void*, u32);
IMP int WINAPI GetObjectA(void*, int, void*);
IMP int WINAPI GetDIBits(void*, void*, u32, u32, void*, void*, u32);
IMP int WINAPI DeleteObject(void*);
IMP void* WINAPI CreatePatternBrush(void*);

#if MODE == 0
typedef struct { u32 size; i32 width, height; u16 planes, bpp; u32 compression, image_size; i32 xppm, yppm; u32 clr_used, clr_important; } hdr_t;
typedef struct { hdr_t h; u32 colors[256]; } info_t;  /* RGBQUADs, or 16-bit indices under DIB_PAL_COLORS */
typedef struct { hdr_t h; u32 masks[3]; } query_t;    /* GetDIBits writes the masks past the 40-byte header */
typedef struct { i32 type, width, height, width_bytes; u16 planes, bpp; void* bits; } bitmap_t;

static u32 checks, fails;
static u32 slen(const char* s) { u32 n = 0; while (s[n]) ++n; return n; }
static void put(const char* s) { u32 n = 0; WriteFile(GetStdHandle((u32)-11), s, slen(s), &n, 0); }
static void num(u32 v) { char b[12]; u32 i = 11; b[i] = 0; do { b[--i] = (char)('0' + v % 10); v /= 10; } while (v); put(b + i); }
static void zero(void* p, u32 n) { volatile u8* b = p; while (n--) *b++ = 0; }
static void fill(volatile char* p, char c, u32 n) { while (n--) *p++ = c; }
static void check(int ok, const char* tag) { ++checks; if (!ok) ++fails; put(ok ? "OK " : "FAIL "); put(tag); put("\n"); }

/* A good case: the object reports the requested height, width, pitch and depth, its pixel block takes
 * a write to the last byte, and the header query returns the requested orientation. */
static void good(const char* tag, void* dc, i32 w, i32 h, u32 bpp, u32 usage, u32 clr_used, u32 stride) {
    info_t in; bitmap_t bm; query_t q; void* bits = 0;
    const i32 abs_h = h < 0 ? -h : h;
    zero(&in, sizeof in); in.h.size = 40; in.h.width = w; in.h.height = h; in.h.planes = 1; in.h.bpp = (u16)bpp; in.h.clr_used = clr_used;
    void* hb = CreateDIBSection(dc, &in, usage, &bits, 0, 0);
    int ok = hb && bits;
    zero(&bm, sizeof bm);
    ok = ok && GetObjectA(hb, sizeof bm, &bm) == (int)sizeof bm && bm.width == w && bm.height == abs_h &&
         bm.width_bytes == (i32)stride && bm.bpp == (u16)bpp && bm.bits == bits;
    if (ok) { volatile u8* last = (volatile u8*)bits + stride * (u32)abs_h - 1; *last = 0x5a; }
    zero(&q, sizeof q); q.h.size = 40;
    GetDIBits(dc, hb, 0, 0, 0, &q, 0);
    ok = ok && q.h.height == h && q.h.bpp == (u16)bpp && q.h.compression == ((bpp == 16 || bpp == 32) ? 3u : 0u);
    if (bpp == 32) ok = ok && q.masks[0] == 0x00ff0000u && q.masks[1] == 0x0000ff00u && q.masks[2] == 0x000000ffu;
    if (bpp == 16) ok = ok && q.masks[0] == 0x7c00u && q.masks[1] == 0x03e0u && q.masks[2] == 0x001fu;
    if (hb) DeleteObject(hb);
    check(ok, tag);
}

/* A rejected case: CreateDIBSection fails with ERROR_INVALID_PARAMETER (87) and makes no object. */
static void bad(const char* tag, void* dc, i32 w, i32 h, u32 bpp, u32 usage, u32 clr_used, u32 header_size) {
    info_t in; void* bits = 0;
    zero(&in, sizeof in); in.h.size = header_size; in.h.width = w; in.h.height = h; in.h.planes = 1; in.h.bpp = (u16)bpp; in.h.clr_used = clr_used;
    void* hb = CreateDIBSection(dc, &in, usage, &bits, 0, 0);
    u32 err = GetLastError();
    if (hb) DeleteObject(hb);
    check(!hb && err == 87, tag);
}

static void dib_checks(void) {
    void* dc = CreateCompatibleDC(0);
    void* cb = CreateCompatibleBitmap(dc, 3, 2);
    bitmap_t bm; zero(&bm, sizeof bm);
    check(cb && GetObjectA(cb, sizeof bm, &bm) == (int)sizeof bm && bm.width_bytes == 12 && bm.bpp == 32,
          "CreateCompatibleBitmap keeps 32bpp with 12-byte rows");
    void* brush = cb ? CreatePatternBrush(cb) : 0;
    check(brush != 0, "CreatePatternBrush accepts a 32bpp bitmap");
    if (brush) DeleteObject(brush);
    if (cb) DeleteObject(cb);
    {
        info_t in; void* bits = 0;
        zero(&in, sizeof in); in.h.size = 40; in.h.width = 3; in.h.height = 2; in.h.planes = 1; in.h.bpp = 8;
        void* d8 = CreateDIBSection(dc, &in, 0, &bits, 0, 0);
        void* p8 = d8 ? CreatePatternBrush(d8) : 0;
        u32 err = GetLastError();
        if (p8) DeleteObject(p8);
        if (d8) DeleteObject(d8);
        check(d8 && !p8 && err == 120, "CreatePatternBrush fails cleanly on an 8bpp DIB");
    }
    {
        info_t in; bitmap_t bm; query_t q; void* bits = 0;
        zero(&in, sizeof in); in.h.size = 40; in.h.width = 3; in.h.height = -2; in.h.planes = 1; in.h.bpp = 16; in.h.compression = 3;
        in.colors[0] = 0xf800u; in.colors[1] = 0x07e0u; in.colors[2] = 0x001fu;
        void* hb = CreateDIBSection(dc, &in, 0, &bits, 0, 0);
        zero(&bm, sizeof bm); zero(&q, sizeof q); q.h.size = 40;
        int ok = hb && bits && GetObjectA(hb, sizeof bm, &bm) == (int)sizeof bm && bm.width_bytes == 8 && bm.bpp == 16;
        if (ok) { GetDIBits(dc, hb, 0, 0, 0, &q, 0); ok = q.h.compression == 3 && q.masks[0] == 0xf800u && q.masks[1] == 0x07e0u && q.masks[2] == 0x001fu; }
        if (hb) DeleteObject(hb);
        check(ok, "16bpp BI_BITFIELDS keeps its 565 masks and reports them on query");
    }
    {
        info_t in; void* bits = 0;
        zero(&in, sizeof in); in.h.size = 40; in.h.width = 3; in.h.height = 2; in.h.planes = 1; in.h.bpp = 16; in.h.compression = 3;
        in.colors[0] = 0xf800u; in.colors[1] = 0x0800u; in.colors[2] = 0x001fu;
        void* hb = CreateDIBSection(dc, &in, 0, &bits, 0, 0);
        u32 err = GetLastError();
        if (hb) DeleteObject(hb);
        check(!hb && err == 87, "16bpp BI_BITFIELDS with overlapping masks rejected");
    }
    good("1bpp top-down 5x3, stride 4", dc, 5, -3, 1, 0, 0, 4);
    good("1bpp bottom-up 33x2 rounds to 8 bytes", dc, 33, 2, 1, 0, 0, 8);
    good("4bpp bottom-up 9x2, stride 8", dc, 9, 2, 4, 0, 0, 8);
    good("8bpp bottom-up 7x4, stride 8, 256-entry table", dc, 7, 4, 8, 0, 0, 8);
    good("8bpp biClrUsed 4 entries, stride 4", dc, 3, -2, 8, 0, 4, 4);
    good("8bpp DIB_PAL_COLORS, stride 4", dc, 3, -2, 8, 1, 0, 4);
    good("4bpp biClrUsed 17 clamps to 16, stride 8", dc, 9, 2, 4, 0, 17, 8);
    good("8bpp biClrUsed 257 clamps to 256, stride 4", dc, 3, -2, 8, 0, 257, 4);
    good("16bpp top-down 3x2, stride 8", dc, 3, -2, 16, 0, 0, 8);
    good("16bpp bottom-up 5x2, stride 12", dc, 5, 2, 16, 0, 0, 12);
    good("24bpp bottom-up 5x2, stride 16", dc, 5, 2, 24, 0, 0, 16);
    good("24bpp top-down 3x3, stride 12", dc, 3, -3, 24, 0, 0, 12);
    good("32bpp bottom-up 2x2, stride 8", dc, 2, 2, 32, 0, 0, 8);
    good("32bpp top-down 1x1, stride 4", dc, 1, -1, 32, 0, 0, 4);
    bad("bpp 2 rejected", dc, 4, 4, 2, 0, 0, 40);
    bad("bpp 15 rejected", dc, 4, 4, 15, 0, 0, 40);
    bad("zero width rejected", dc, 0, 4, 32, 0, 0, 40);
    bad("zero height rejected", dc, 4, 0, 32, 0, 0, 40);
    bad("negative width rejected", dc, -4, 4, 8, 0, 0, 40);
    bad("INT_MIN height rejected", dc, 4, (i32)0x80000000u, 32, 0, 0, 40);
    bad("16384x16384 at 32bpp over the size cap", dc, 16384, 16384, 32, 0, 0, 40);
    bad("usage 2 rejected", dc, 3, 2, 8, 2, 0, 40);
    bad("8bpp header under 40 bytes rejected", dc, 3, 2, 8, 0, 0, 12);
}

static long WINAPI keep_going(void* p) { (void)p; return -1; }  /* EXCEPTION_CONTINUE_EXECUTION */
static void debug_text(void) {
    static const char ansi[] = "dbg\x01tab\tend\n";
    static const char slash[] = "a\\b";
    static const u16 wide[] = {'w', 'i', 'd', 'e', 0x7f, 0xe9, 0x3042, 0};
    static char longtext[601];
    OutputDebugStringA(ansi);
    OutputDebugStringW(wide);
    fill(longtext, 'A', 600);
    OutputDebugStringA(longtext);
    OutputDebugStringA(slash);
    OutputDebugStringA(0);                      /* NULL: traces nothing */
    OutputDebugStringA((const char*)0x10);      /* unmapped: <unreadable>, no fault */
    OutputDebugStringW((const u16*)0x10);
    for (u32 i = 0; i < 100; ++i) OutputDebugStringA("spam");
    OutputDebugStringA((const char*)0x10);      /* past the budget: suppressed before any read */
}

void __attribute__((stdcall)) fixture_start(void) {
    dib_checks();
    debug_text();
    SetUnhandledExceptionFilter(keep_going);
    RaiseException(0xE0000001u, 0, 0, 0);
    put("raise resumed\n");
    put("dib checks="); num(checks); put(" fails="); num(fails); put("\n");
    ExitProcess(fails ? 1 : 0);
}
#elif MODE == 1
void __attribute__((stdcall)) fixture_start(void) {
    volatile u32* nowhere = (volatile u32*)0;
    *nowhere = 1;
    ExitProcess(9);
}
#elif MODE == 2
void __attribute__((stdcall)) fixture_start(void) {
    TerminateProcess(GetCurrentProcess(), 0x40000015u);
    ExitProcess(9);
}
#elif MODE == 3
void __attribute__((stdcall)) fixture_start(void) {
    __asm__ __volatile__("movl $0x40000015, %%ecx\n\tint $0x29" : : : "ecx");
    ExitProcess(9);
}
#endif
FIXTURE
run() {  # fixture mode, runner mode
  "${cc[@]}" -O1 -Wall -Wextra -Werror -ffreestanding -fno-builtin -fno-stack-protector -fno-asynchronous-unwind-tables \
    -mno-sse -mno-mmx -mno-80387 -nostdlib -Wl,--entry,_fixture_start@0 -Wl,--subsystem,console -Wl,--no-seh -DMODE="$1" \
    -o "$tmp/m$1.exe" "$tmp/x86-dib-diag.c" -lkernel32 -lgdi32
  "$tmp/x86-dib-diag" "$tmp/m$1.exe" "$2" || { echo "X86-DIB-DIAG FAIL: mode $2"; exit 1; }
}
run 0 dib
run 0 quiet
run 1 unhandled
run 2 terminate
run 3 fastfail
echo "X86-DIB-DIAG PASS: CreateDIBSection 1/4/8/16/24/32bpp, debug text, first-chance, TerminateProcess and int 0x29"
