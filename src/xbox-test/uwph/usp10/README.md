# Uniscribe without a font rasterizer

`route.h` answers three `usp10.dll` imports for desktop guests. No guest HDC or
script cache is ever passed to the host `usp10`.

`ScriptItemize` is a real, deterministic itemizer over UTF-16. A run is a stretch
of one script at one bidi level. A new run starts at a letter of another script;
digits, spaces, punctuation and marks extend the run before them, leading
neutrals take the first letter's script, and a surrogate pair never splits.
Right-to-left scripts (Hebrew, Arabic) get an odd level, the rest an even one,
never below the level in `pState->uBidiLevel`. The output is the runs followed by
a sentinel item whose `iCharPos` is `cInChars`; `*pcItems` is the run count.
`E_INVALIDARG` covers a null string, output or count pointer, `cInChars <= 0` and
`cMaxItems < 2`. `E_OUTOFMEMORY` is returned when the runs plus the sentinel do not
fit in `cMaxItems`, before anything is written. `eScript` is a stable label of this
route, not an index into Uniscribe's `ScriptGetProperties` table, and `pControl`
is not consulted.

`ScriptShape` never fakes glyphs: there is no font and no glyph table behind it.
Required pointers and positive counts are validated (`E_INVALIDARG`). Without an
HDC and without a cache it returns `E_PENDING`, Uniscribe's documented cache-miss
answer. With an HDC it returns `USP_E_SCRIPT_NOT_IN_FONT` (`0x80040200`). A
non-null foreign cache is `E_INVALIDARG`, since none is ever issued. `*pcGlyphs` is
zero on every failure and the caller's glyph, cluster and attribute arrays are not
touched.

`ScriptFreeCache` clears `*psc` and returns `S_OK`; a null pointer is `E_INVALIDARG`.

`<usp10.h>` is a desktop header the UWP partition omits, so `route.h` declares
`SCRIPT_CONTROL`, `SCRIPT_STATE`, `SCRIPT_ANALYSIS`, `SCRIPT_ITEM` and
`SCRIPT_VISATTR` itself. `test.cpp` checks their size, alignment and bit-field
positions against the SDK header.

Run `bash src/xbox-test/uwph/usp10/test.sh` (mingw-w64 and Wine). Wine is
compared on the argument contract where it agrees with Windows. It is looser in
places (a null `pcItems` or `ScriptFreeCache(NULL)` succeed, and punctuation
splits Latin runs), so those cases follow the contract above instead. This is
Wine evidence on the development machine, not Windows or Xbox execution proof.
