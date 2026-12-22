// SPDX-License-Identifier: GPL-3.0-or-later
#include "route.h"
#include <usp10.h>
#include <cstdio>
#include <cstring>
#include <vector>

// Binary layout parity with the SDK header, then behavior, then a Wine differential
// on the argument contract (itemization itself is ours, so only its structure and
// boundaries are asserted, not Uniscribe's script numbering).
static_assert(sizeof(usp10_core::ScriptControl) == sizeof(SCRIPT_CONTROL), "SCRIPT_CONTROL size");
static_assert(sizeof(usp10_core::ScriptState) == sizeof(SCRIPT_STATE), "SCRIPT_STATE size");
static_assert(sizeof(usp10_core::ScriptAnalysis) == sizeof(SCRIPT_ANALYSIS), "SCRIPT_ANALYSIS size");
static_assert(sizeof(usp10_core::ScriptItem) == sizeof(SCRIPT_ITEM), "SCRIPT_ITEM size");
static_assert(sizeof(usp10_core::ScriptVisAttr) == sizeof(SCRIPT_VISATTR), "SCRIPT_VISATTR size");
static_assert(alignof(usp10_core::ScriptItem) == alignof(SCRIPT_ITEM), "SCRIPT_ITEM alignment");
static_assert(sizeof(usp10_core::SCRIPT_CACHE) == sizeof(SCRIPT_CACHE), "SCRIPT_CACHE size");
static_assert(usp10_core::script_not_in_font == USP_E_SCRIPT_NOT_IN_FONT, "USP_E_SCRIPT_NOT_IN_FONT");

static int checks, failures;
#define CHECK(x) do { ++checks; if (!(x)) { ++failures; std::printf("FAIL line %d: %s\n", __LINE__, #x); } } while (0)

// Every bit-field set in the SDK type must land on the same bits in ours.
template <class Ours, class Sdk> static bool same_bytes(const Ours& a, const Sdk& b) {
    return std::memcmp(&a, &b, sizeof(Ours)) == 0;
}
static void layout() {
    SCRIPT_CONTROL sc{}; usp10_core::ScriptControl oc{};
    sc.uDefaultLanguage = 0xBEEF; oc.uDefaultLanguage = 0xBEEF;
    sc.fContextDigits = oc.fContextDigits = 1; sc.fInvertPreBoundDir = oc.fInvertPreBoundDir = 1;
    sc.fLinkStringAfter = oc.fLinkStringAfter = 1; sc.fLegacyBidiClass = oc.fLegacyBidiClass = 1;
    sc.fMergeNeutralItems = oc.fMergeNeutralItems = 1;
    CHECK(same_bytes(oc, sc));
    SCRIPT_STATE ss{}; usp10_core::ScriptState os{};
    ss.uBidiLevel = os.uBidiLevel = 21; ss.fOverrideDirection = os.fOverrideDirection = 1;
    ss.fArabicNumContext = os.fArabicNumContext = 1; ss.fEngineReserved = os.fEngineReserved = 2;
    CHECK(same_bytes(os, ss));
    SCRIPT_ANALYSIS sa{}; usp10_core::ScriptAnalysis oa{};
    sa.eScript = oa.eScript = 0x3A5; sa.fRTL = oa.fRTL = 1; sa.fLogicalOrder = oa.fLogicalOrder = 1;
    sa.fNoGlyphIndex = oa.fNoGlyphIndex = 1; sa.s = ss; oa.s = os;
    CHECK(same_bytes(oa, sa));
    SCRIPT_ITEM si{}; usp10_core::ScriptItem oi{};
    si.iCharPos = oi.iCharPos = 0x01020304; si.a = sa; oi.a = oa;
    CHECK(same_bytes(oi, si));
    CHECK(std::memcmp(reinterpret_cast<const char*>(&oi) + 4, &sa, sizeof sa) == 0);   // a follows iCharPos at offset 4
    SCRIPT_VISATTR sv{}; usp10_core::ScriptVisAttr ov{};
    sv.uJustification = ov.uJustification = 9; sv.fZeroWidth = ov.fZeroWidth = 1; sv.fShapeReserved = ov.fShapeReserved = 0xA5;
    CHECK(same_bytes(ov, sv));
}

using Itemize = HRESULT(WINAPI*)(const WCHAR*, int, int, const SCRIPT_CONTROL*, const SCRIPT_STATE*, SCRIPT_ITEM*, int*);
using Shape = HRESULT(WINAPI*)(HDC, SCRIPT_CACHE*, const WCHAR*, int, int, SCRIPT_ANALYSIS*, WORD*, WORD*, SCRIPT_VISATTR*, int*);
using Free = HRESULT(WINAPI*)(SCRIPT_CACHE*);

static std::vector<int> starts(const SCRIPT_ITEM* items, int n) {
    std::vector<int> out;
    for (int i = 0; i <= n; ++i) out.push_back(items[i].iCharPos);
    return out;
}

int main() {
    static_assert(sizeof(void*) == 8, "x64 route");
    layout();
    CHECK(!usp10_core::resolve(nullptr, "ScriptItemize"));
    CHECK(!usp10_core::resolve("usp10.dll", nullptr));
    CHECK(!usp10_core::resolve("user32.dll", "ScriptItemize"));
    CHECK(!usp10_core::resolve("usp10.dll", "scriptitemize"));
    CHECK(!usp10_core::resolve("usp10.dll", "ScriptPlace"));
    auto itemize = reinterpret_cast<Itemize>(usp10_core::resolve("USP10.DLL", "ScriptItemize"));
    auto shape = reinterpret_cast<Shape>(usp10_core::resolve("usp10.dll", "ScriptShape"));
    auto release = reinterpret_cast<Free>(usp10_core::resolve("usp10.dll", "ScriptFreeCache"));
    CHECK(itemize && shape && release);
    if (!itemize || !shape || !release) { std::printf("USP10 TEST FAIL checks=%d failures=%d\n", checks, failures); return 1; }

    const WCHAR latin[] = {'H', 'e', 'l', 'l', 'o', ',', ' ', 'w', 'o', 'r', 'l', 'd', ' ', '4', '2'};
    SCRIPT_ITEM items[8];
    int count = 77;
    // Argument contract.
    CHECK(itemize(nullptr, 3, 8, nullptr, nullptr, items, &count) == E_INVALIDARG);
    CHECK(itemize(latin, 0, 8, nullptr, nullptr, items, &count) == E_INVALIDARG);
    CHECK(itemize(latin, -1, 8, nullptr, nullptr, items, &count) == E_INVALIDARG);
    CHECK(itemize(latin, 3, 1, nullptr, nullptr, items, &count) == E_INVALIDARG);
    CHECK(itemize(latin, 3, 8, nullptr, nullptr, nullptr, &count) == E_INVALIDARG);
    CHECK(itemize(latin, 3, 8, nullptr, nullptr, items, nullptr) == E_INVALIDARG);
    CHECK(count == 77);
    // One script: a single run plus the sentinel.
    const int latinLength = static_cast<int>(sizeof latin / sizeof latin[0]);
    CHECK(itemize(latin, latinLength, 8, nullptr, nullptr, items, &count) == S_OK);
    CHECK(count == 1 && items[0].iCharPos == 0 && items[1].iCharPos == latinLength);
    CHECK(items[0].a.eScript == usp10_core::latin && !items[0].a.fRTL && items[0].a.s.uBidiLevel == 0);
    // Mixed scripts: Latin, Hebrew (RTL), Greek; neutrals join the run before them.
    const WCHAR mixed[] = {'a', 'b', ' ', 0x05D0, 0x05D1, ' ', 0x03B1, 0x03B2};
    CHECK(itemize(mixed, 8, 8, nullptr, nullptr, items, &count) == S_OK);
    CHECK(count == 3 && starts(items, count) == (std::vector<int>{0, 3, 6, 8}));
    CHECK(items[0].a.eScript == usp10_core::latin && !items[0].a.fRTL);
    CHECK(items[1].a.eScript == usp10_core::hebrew && items[1].a.fRTL && items[1].a.fLayoutRTL && items[1].a.s.uBidiLevel == 1);
    CHECK(items[2].a.eScript == usp10_core::greek && !items[2].a.fRTL && items[2].a.s.uBidiLevel == 0);
    // Sentinel is zeroed except for its position.
    SCRIPT_ITEM zero{};
    zero.iCharPos = 8;
    CHECK(std::memcmp(&items[3], &zero, sizeof zero) == 0);
    // Leading neutrals take the first letter's script; all-neutral text is undefined.
    const WCHAR leading[] = {' ', ' ', 0x05D0, 'x'};
    CHECK(itemize(leading, 4, 8, nullptr, nullptr, items, &count) == S_OK);
    CHECK(count == 2 && items[0].iCharPos == 0 && items[0].a.eScript == usp10_core::hebrew && items[1].iCharPos == 3);
    const WCHAR digits[] = {'1', ' ', '2'};
    CHECK(itemize(digits, 3, 8, nullptr, nullptr, items, &count) == S_OK);
    CHECK(count == 1 && items[0].a.eScript == usp10_core::undefined && items[1].iCharPos == 3);
    // A surrogate pair of a Han extension character stays in one run with its neighbors' script.
    const WCHAR pair[] = {'a', 0xD840, 0xDC00, 'z'};
    CHECK(itemize(pair, 4, 8, nullptr, nullptr, items, &count) == S_OK);
    CHECK(count == 3 && starts(items, count) == (std::vector<int>{0, 1, 3, 4}));
    CHECK(items[1].a.eScript == usp10_core::han);
    // A right-to-left paragraph raises the levels.
    SCRIPT_STATE rtl{}; rtl.uBidiLevel = 1;
    CHECK(itemize(mixed, 8, 8, nullptr, &rtl, items, &count) == S_OK && count == 3);
    CHECK(items[0].a.s.uBidiLevel == 2 && items[1].a.s.uBidiLevel == 1 && items[2].a.s.uBidiLevel == 2);
    // E_OUTOFMEMORY when runs plus the sentinel exceed cMaxItems; nothing is written.
    SCRIPT_ITEM guard[4];
    std::memset(guard, 0xA5, sizeof guard);
    count = 77;
    CHECK(itemize(mixed, 8, 3, nullptr, nullptr, guard, &count) == E_OUTOFMEMORY);
    CHECK(count == 77);
    for (const auto& item : guard) CHECK(item.iCharPos == static_cast<int>(0xA5A5A5A5));
    CHECK(itemize(mixed, 8, 4, nullptr, nullptr, guard, &count) == S_OK && count == 3);
    // Runs partition the string in order for a long mixed string.
    std::vector<WCHAR> longText;
    for (int i = 0; i < 100; ++i) { longText.push_back('a'); longText.push_back(0x05D0); longText.push_back(' '); }
    std::vector<SCRIPT_ITEM> many(300);
    CHECK(itemize(longText.data(), static_cast<int>(longText.size()), 300, nullptr, nullptr, many.data(), &count) == S_OK);
    CHECK(count == 200 && many[count].iCharPos == 300);
    for (int i = 0; i < count; ++i) CHECK(many[i].iCharPos < many[i + 1].iCharPos);

    // ScriptShape: honest no-rasterizer contract.
    WORD glyphs[4], clusters[4];
    SCRIPT_VISATTR attrs[4];
    std::memset(glyphs, 0xA5, sizeof glyphs); std::memset(clusters, 0xA5, sizeof clusters); std::memset(attrs, 0xA5, sizeof attrs);
    SCRIPT_ANALYSIS analysis = items[0].a;
    SCRIPT_CACHE cache = nullptr;
    int produced = 99;
    const WCHAR text[] = {'a', 'b', 'c'};
    HDC fake = reinterpret_cast<HDC>(static_cast<uintptr_t>(0x1234));
    CHECK(shape(nullptr, &cache, nullptr, 3, 4, &analysis, glyphs, clusters, attrs, &produced) == E_INVALIDARG && produced == 0);
    produced = 99; CHECK(shape(nullptr, &cache, text, 0, 4, &analysis, glyphs, clusters, attrs, &produced) == E_INVALIDARG && produced == 0);
    produced = 99; CHECK(shape(nullptr, &cache, text, 3, 0, &analysis, glyphs, clusters, attrs, &produced) == E_INVALIDARG && produced == 0);
    produced = 99; CHECK(shape(nullptr, &cache, text, 3, 4, nullptr, glyphs, clusters, attrs, &produced) == E_INVALIDARG && produced == 0);
    produced = 99; CHECK(shape(nullptr, &cache, text, 3, 4, &analysis, nullptr, clusters, attrs, &produced) == E_INVALIDARG && produced == 0);
    produced = 99; CHECK(shape(nullptr, &cache, text, 3, 4, &analysis, glyphs, nullptr, attrs, &produced) == E_INVALIDARG && produced == 0);
    produced = 99; CHECK(shape(nullptr, &cache, text, 3, 4, &analysis, glyphs, clusters, nullptr, &produced) == E_INVALIDARG && produced == 0);
    CHECK(shape(nullptr, &cache, text, 3, 4, &analysis, glyphs, clusters, attrs, nullptr) == E_INVALIDARG);
    produced = 99; CHECK(shape(nullptr, &cache, text, 3, 4, &analysis, glyphs, clusters, attrs, &produced) == E_PENDING && produced == 0);
    produced = 99; CHECK(shape(nullptr, nullptr, text, 3, 4, &analysis, glyphs, clusters, attrs, &produced) == E_PENDING && produced == 0);
    produced = 99; CHECK(shape(fake, &cache, text, 3, 4, &analysis, glyphs, clusters, attrs, &produced) == USP_E_SCRIPT_NOT_IN_FONT && produced == 0);
    produced = 99; CHECK(shape(fake, nullptr, text, 3, 4, &analysis, glyphs, clusters, attrs, &produced) == USP_E_SCRIPT_NOT_IN_FONT && produced == 0);
    SCRIPT_CACHE foreign = reinterpret_cast<SCRIPT_CACHE>(static_cast<uintptr_t>(0x5678));
    produced = 99; CHECK(shape(nullptr, &foreign, text, 3, 4, &analysis, glyphs, clusters, attrs, &produced) == E_INVALIDARG && produced == 0);
    CHECK(cache == nullptr && foreign == reinterpret_cast<SCRIPT_CACHE>(static_cast<uintptr_t>(0x5678)));
    for (auto g : glyphs) CHECK(g == 0xA5A5);
    for (auto c : clusters) CHECK(c == 0xA5A5);
    for (auto& a : attrs) { WORD raw; std::memcpy(&raw, &a, sizeof raw); CHECK(raw == 0xA5A5); }
    // ScriptFreeCache.
    CHECK(release(nullptr) == E_INVALIDARG);
    SCRIPT_CACHE held = foreign;
    CHECK(release(&held) == S_OK && held == nullptr);
    CHECK(release(&held) == S_OK && held == nullptr);

    // Wine differential on the cases where Wine matches Windows. Wine is looser elsewhere
    // (S_OK for a null pcItems or ScriptFreeCache(NULL), cache checked before the other
    // ScriptShape arguments, punctuation splitting Latin runs); those follow the contract above.
    HMODULE reference = LoadLibraryA("usp10.dll");
    CHECK(reference);
    if (reference) {
        auto refItemize = reinterpret_cast<Itemize>(reinterpret_cast<uintptr_t>(GetProcAddress(reference, "ScriptItemize")));
        auto refShape = reinterpret_cast<Shape>(reinterpret_cast<uintptr_t>(GetProcAddress(reference, "ScriptShape")));
        auto refFree = reinterpret_cast<Free>(reinterpret_cast<uintptr_t>(GetProcAddress(reference, "ScriptFreeCache")));
        CHECK(refItemize && refShape && refFree);
        if (refItemize && refShape && refFree) {
            SCRIPT_ITEM a[8], b[8];
            int ca = 5, cb = 5;
            CHECK(refItemize(nullptr, 3, 8, nullptr, nullptr, b, &cb) == itemize(nullptr, 3, 8, nullptr, nullptr, a, &ca));
            CHECK(refItemize(latin, 0, 8, nullptr, nullptr, b, &cb) == itemize(latin, 0, 8, nullptr, nullptr, a, &ca));
            CHECK(refItemize(latin, 3, 1, nullptr, nullptr, b, &cb) == itemize(latin, 3, 1, nullptr, nullptr, a, &ca));
            CHECK(refItemize(latin, 3, 8, nullptr, nullptr, nullptr, &cb) == itemize(latin, 3, 8, nullptr, nullptr, nullptr, &ca));
            produced = 99; int refProduced = 99;
            SCRIPT_CACHE refCache = nullptr, ourCache = nullptr;
            CHECK(refShape(nullptr, &refCache, text, 3, 4, &analysis, glyphs, clusters, attrs, &refProduced) ==
                  shape(nullptr, &ourCache, text, 3, 4, &analysis, glyphs, clusters, attrs, &produced));
            SCRIPT_CACHE emptyRef = nullptr, emptyOurs = nullptr;
            CHECK(refFree(&emptyRef) == release(&emptyOurs) && emptyRef == emptyOurs);
        }
    }
    if (failures) { std::printf("USP10 TEST FAIL checks=%d failures=%d\n", checks, failures); return 1; }
    std::printf("USP10 TEST PASS checks=%d\n", checks);
    return 0;
}
