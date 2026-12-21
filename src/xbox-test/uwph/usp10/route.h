// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <windows.h>
#include <cstdint>
#include <cstring>

// Uniscribe for guests. Itemization is real and needs no host handle. Shaping
// needs a font rasterizer and glyph tables this backend does not have, so it
// says so and never invents glyphs. No guest HDC or cache handle is ever passed
// to the host usp10.
// <usp10.h> is a desktop header the UWP partition omits, so the ABI types are
// declared here and test.cpp checks their bytes against the SDK's.
namespace usp10_core {
using SCRIPT_CACHE = void*;
// Bit layouts follow usp10.h (bit-fields pack low to high).
struct ScriptControl {
    DWORD uDefaultLanguage : 16, fContextDigits : 1, fInvertPreBoundDir : 1, fInvertPostBoundDir : 1,
          fLinkStringBefore : 1, fLinkStringAfter : 1, fNeutralOverride : 1, fNumericOverride : 1,
          fLegacyBidiClass : 1, fMergeNeutralItems : 1, fUseStandardBidi : 1, fReserved : 6;
};
struct ScriptState {
    WORD uBidiLevel : 5, fOverrideDirection : 1, fInhibitSymSwap : 1, fCharShape : 1, fDigitSubstitute : 1,
         fInhibitLigate : 1, fDisplayZWG : 1, fArabicNumContext : 1, fGcpClusters : 1, fReserved : 1,
         fEngineReserved : 2;
};
struct ScriptAnalysis {
    WORD eScript : 10, fRTL : 1, fLayoutRTL : 1, fLinkBefore : 1, fLinkAfter : 1, fLogicalOrder : 1, fNoGlyphIndex : 1;
    ScriptState s;
};
struct ScriptItem {
    int iCharPos;
    ScriptAnalysis a;
};
struct ScriptVisAttr {
    WORD uJustification : 4, fClusterStart : 1, fDiacritic : 1, fZeroWidth : 1, fReserved : 1, fShapeReserved : 8;
};
// USP_E_SCRIPT_NOT_IN_FONT = MAKE_HRESULT(SEVERITY_ERROR, FACILITY_ITF, 0x200).
inline constexpr HRESULT script_not_in_font = static_cast<HRESULT>(0x80040200u);

// Our own script labels, not Uniscribe's ScriptGetProperties indices: eScript is
// a stable run label here. Zero (SCRIPT_UNDEFINED) means no letter at all.
enum Script : WORD { undefined = 0, latin = 1, greek, cyrillic, hebrew, arabic, devanagari, thai,
                     hangul, hiragana, katakana, han };
inline bool right_to_left(WORD script) { return script == hebrew || script == arabic; }
// Script of a code point; undefined for neutrals (digits, spaces, punctuation,
// marks, symbols), which join the run before them.
inline WORD classify(unsigned long cp) {
    if ((cp >= 'A' && cp <= 'Z') || (cp >= 'a' && cp <= 'z') || cp == 0xAA || cp == 0xBA ||
        (cp >= 0xC0 && cp <= 0x24F && cp != 0xD7 && cp != 0xF7) || (cp >= 0x1E00 && cp <= 0x1EFF)) return latin;
    if ((cp >= 0x370 && cp <= 0x3FF) || (cp >= 0x1F00 && cp <= 0x1FFF)) return greek;
    if (cp >= 0x400 && cp <= 0x52F) return cyrillic;
    if (cp >= 0x590 && cp <= 0x5FF) return hebrew;
    if ((cp >= 0x600 && cp <= 0x6FF && !(cp >= 0x660 && cp <= 0x669)) || (cp >= 0x750 && cp <= 0x77F) ||
        (cp >= 0x8A0 && cp <= 0x8FF) || (cp >= 0xFB50 && cp <= 0xFDFF) || (cp >= 0xFE70 && cp <= 0xFEFF)) return arabic;
    if (cp >= 0x900 && cp <= 0x97F) return devanagari;
    if (cp >= 0xE00 && cp <= 0xE7F) return thai;
    if ((cp >= 0x1100 && cp <= 0x11FF) || (cp >= 0x3130 && cp <= 0x318F) || (cp >= 0xAC00 && cp <= 0xD7AF)) return hangul;
    if (cp >= 0x3040 && cp <= 0x309F) return hiragana;
    if (cp >= 0x30A0 && cp <= 0x30FF) return katakana;
    if ((cp >= 0x3400 && cp <= 0x4DBF) || (cp >= 0x4E00 && cp <= 0x9FFF) || (cp >= 0x20000 && cp <= 0x2FFFF)) return han;
    return undefined;
}
// Embedding level of a run in a paragraph of level `base`: RTL scripts take an
// odd level, the rest an even one, never below the paragraph's.
inline WORD run_level(WORD script, WORD base) {
    const WORD level = right_to_left(script) == bool(base & 1) ? base : static_cast<WORD>(base + 1);
    return level > 31 ? 31 : level;
}
// Code point at chars[i], and whether it was a surrogate pair (two units).
inline unsigned long code_point(const WCHAR* chars, int count, int i, bool& pair) {
    unsigned long cp = chars[i];
    pair = cp >= 0xD800 && cp < 0xDC00 && i + 1 < count && chars[i + 1] >= 0xDC00 && chars[i + 1] < 0xE000;
    if (pair) cp = 0x10000 + ((cp - 0xD800) << 10) + (chars[i + 1] - 0xDC00);
    return cp;
}
// Calls emit(start, script, level) once per run, in order, and returns the count.
// A new run starts when a letter of another script appears; neutrals extend the
// current run and leading neutrals take the first letter's script. A surrogate
// pair never splits.
template <class Emit>
inline int itemize(const WCHAR* chars, int count, WORD base, Emit emit) {
    WORD current = undefined;
    for (int i = 0; i < count && current == undefined;) {
        bool pair = false;
        current = classify(code_point(chars, count, i, pair));
        i += pair ? 2 : 1;
    }
    int runs = 0;
    WORD level = run_level(current, base);
    emit(0, current, level);
    ++runs;
    for (int i = 0; i < count;) {
        bool pair = false;
        const WORD script = classify(code_point(chars, count, i, pair));
        if (i && script != undefined && script != current) {
            current = script;
            level = run_level(script, base);
            emit(i, current, level);
            ++runs;
        }
        i += pair ? 2 : 1;
    }
    return runs;
}
// ScriptItemize: E_INVALIDARG for bad pointers or sizes. Room for every run plus
// the sentinel item is checked before anything is written, so E_OUTOFMEMORY
// leaves pItems and *pcItems untouched. pControl is not consulted.
inline HRESULT WINAPI script_itemize(const WCHAR* chars, int count, int max_items, const ScriptControl*,
                                     const ScriptState* state, ScriptItem* items, int* items_out) {
    if (!chars || count <= 0 || max_items < 2 || !items || !items_out) return E_INVALIDARG;
    const WORD base = state ? static_cast<WORD>(state->uBidiLevel) : 0;
    const int runs = itemize(chars, count, base, [](int, WORD, WORD) {});
    if (runs + 1 > max_items) return E_OUTOFMEMORY;
    int index = 0;
    itemize(chars, count, base, [&](int start, WORD script, WORD level) {
        ScriptItem item;
        std::memset(&item, 0, sizeof item);
        item.iCharPos = start;
        item.a.eScript = script;
        item.a.fRTL = item.a.fLayoutRTL = right_to_left(script);
        item.a.s.uBidiLevel = level;
        items[index++] = item;
    });
    std::memset(&items[runs], 0, sizeof items[runs]);
    items[runs].iCharPos = count;
    *items_out = runs;
    return S_OK;
}
// ScriptShape has no glyph source: no font, no glyph tables, no cache to fill.
// Arguments are validated as Uniscribe does. Without an HDC and without a cache
// Uniscribe asks the caller to retry with one (E_PENDING); with an HDC the
// script cannot be shaped from that font (USP_E_SCRIPT_NOT_IN_FONT). Output
// arrays are never written and *pcGlyphs is zero on every failure.
inline HRESULT WINAPI script_shape(HDC dc, SCRIPT_CACHE* cache, const WCHAR* chars, int count, int max_glyphs,
                                   ScriptAnalysis* analysis, WORD* glyphs, WORD* clusters, ScriptVisAttr* attrs,
                                   int* glyphs_out) {
    if (glyphs_out) *glyphs_out = 0;
    if (!chars || count <= 0 || max_glyphs <= 0 || !analysis || !glyphs || !clusters || !attrs || !glyphs_out)
        return E_INVALIDARG;
    if (dc) return script_not_in_font;
    if (!cache || !*cache) return E_PENDING;
    return E_INVALIDARG;   // this backend never issues a cache, so a non-null one is foreign
}
// No cache is ever issued, so there is nothing to free beyond clearing the caller's handle.
inline HRESULT WINAPI script_free_cache(SCRIPT_CACHE* cache) {
    if (!cache) return E_INVALIDARG;
    *cache = nullptr;
    return S_OK;
}
inline uintptr_t resolve(const char* dll, const char* name) {
    if (!dll || !name || _stricmp(dll, "usp10.dll")) return 0;
    if (!strcmp(name, "ScriptItemize")) return reinterpret_cast<uintptr_t>(&script_itemize);
    if (!strcmp(name, "ScriptShape")) return reinterpret_cast<uintptr_t>(&script_shape);
    if (!strcmp(name, "ScriptFreeCache")) return reinterpret_cast<uintptr_t>(&script_free_cache);
    return 0;
}
}
