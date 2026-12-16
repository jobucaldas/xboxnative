// SPDX-License-Identifier: GPL-3.0-or-later
// Host and Wine regression for audio_routes api-ms-win-mm-time-l1-1-0.dll routing
#if defined(_WIN32) && !defined(NOMINMAX)
#define NOMINMAX
#endif
#include "../routes.h"
#include <cstdio>
#include <cstring>

#define CHECK(expr)                                                               \
    do {                                                                          \
        if (!(expr)) {                                                            \
            std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #expr);          \
            return 1;                                                             \
        }                                                                         \
    } while (0)

int main() {
    using namespace audio_routes;

    auto fake_lookup = [](const char* sym) -> uintptr_t {
        if (!strcmp(sym, "timeBeginPeriod")) return 0x1001u;
        if (!strcmp(sym, "timeEndPeriod")) return 0x1002u;
        if (!strcmp(sym, "timeGetDevCaps")) return 0x1003u;
        if (!strcmp(sym, "timeGetTime")) return 0x1004u;
        return 0x9999u;
    };
    auto missing_lookup = [](const char*) -> uintptr_t { return 0; };

    CHECK(resolve_mm_time("api-ms-win-mm-time-l1-1-0.dll", "timeBeginPeriod", fake_lookup) == 0x1001u);
    CHECK(resolve_mm_time("API-MS-WIN-MM-TIME-L1-1-0.DLL", "timeEndPeriod", fake_lookup) == 0x1002u);
    CHECK(resolve_mm_time("api-ms-win-mm-time-l1-1-0.dll", "timeGetDevCaps", fake_lookup) == 0x1003u);
    CHECK(resolve_mm_time("api-ms-win-mm-time-l1-1-0.dll", "timeGetTime", fake_lookup) == 0x1004u);

    // Non-time exports, wrong DLLs, null arguments, and winmm load failures stay 0
    CHECK(resolve_mm_time("api-ms-win-mm-time-l1-1-0.dll", "waveOutOpen", fake_lookup) == 0);
    CHECK(resolve_mm_time("api-ms-win-mm-time-l1-1-0.dll", "timeSetEvent", fake_lookup) == 0);
    CHECK(resolve_mm_time("api-ms-win-mm-time-l1-1-0.dll", "joyGetPos", fake_lookup) == 0);
    CHECK(resolve_mm_time("api-ms-win-mm-time-l1-1-0.dll", "", fake_lookup) == 0);
    CHECK(resolve_mm_time("winmm.dll", "timeGetTime", fake_lookup) == 0);
    CHECK(resolve_mm_time(nullptr, "timeGetTime", fake_lookup) == 0);
    CHECK(resolve_mm_time("api-ms-win-mm-time-l1-1-0.dll", nullptr, fake_lookup) == 0);
    CHECK(resolve_mm_time("api-ms-win-mm-time-l1-1-0.dll", "timeGetTime", missing_lookup) == 0);

#ifdef _WIN32
    HMODULE winmm = LoadLibraryW(L"winmm.dll");
    CHECK(winmm != nullptr);
    const char* syms[] = {"timeBeginPeriod", "timeEndPeriod", "timeGetDevCaps", "timeGetTime"};
    for (const char* s : syms) {
        const uintptr_t resolved = resolve("api-ms-win-mm-time-l1-1-0.dll", s);
        CHECK(resolved != 0);
        CHECK(resolved == reinterpret_cast<uintptr_t>(GetProcAddress(winmm, s)));
        CHECK(resolved == resolve("winmm.dll", s));
    }
    CHECK(resolve("API-MS-WIN-MM-TIME-L1-1-0.DLL", "timeGetTime") == resolve("winmm.dll", "timeGetTime"));
    CHECK(resolve("api-ms-win-mm-time-l1-1-0.dll", "waveOutOpen") == 0);
    CHECK(resolve("api-ms-win-mm-time-l1-1-0.dll", "timeSetEvent") == 0);
    CHECK(resolve(nullptr, "timeGetTime") == 0);

    using GetTime = DWORD (WINAPI*)();
    using GetCaps = MMRESULT (WINAPI*)(LPTIMECAPS, UINT);
    using Period = MMRESULT (WINAPI*)(UINT);
    auto fn_time = reinterpret_cast<GetTime>(resolve("api-ms-win-mm-time-l1-1-0.dll", "timeGetTime"));
    auto fn_caps = reinterpret_cast<GetCaps>(resolve("api-ms-win-mm-time-l1-1-0.dll", "timeGetDevCaps"));
    auto fn_begin = reinterpret_cast<Period>(resolve("api-ms-win-mm-time-l1-1-0.dll", "timeBeginPeriod"));
    auto fn_end = reinterpret_cast<Period>(resolve("api-ms-win-mm-time-l1-1-0.dll", "timeEndPeriod"));

    TIMECAPS caps{};
    CHECK(fn_caps(&caps, sizeof(caps)) == TIMERR_NOERROR);
    CHECK(caps.wPeriodMin > 0 && caps.wPeriodMin <= caps.wPeriodMax);
    CHECK(fn_begin(caps.wPeriodMin) == TIMERR_NOERROR);
    CHECK(fn_end(caps.wPeriodMin) == TIMERR_NOERROR);
    const DWORD t0 = fn_time();
    CHECK(fn_time() >= t0);
#endif

    std::puts("PASS audio api-ms-win-mm-time-l1-1-0.dll route: time exports, load-failure guard, unknown export refusal");
    return 0;
}
