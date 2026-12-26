// SPDX-License-Identifier: GPL-3.0-or-later
// Offline check of the VC++ 2010 (msvcr100, msvcp100) donor routing policy.
#include <cstdio>
#include <string>
#include <vector>
#include "../host/x86/x86_pe.h"
using namespace x86;

static int failures = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #cond); ++failures; } } while (0)

int main() {
    CHECK(is_x86_runtime_dll("msvcr100.dll"));
    CHECK(is_x86_runtime_dll("MSVCP100.DLL"));
    CHECK(is_vc100_dll("Msvcr100.dll"));
    CHECK(!is_vc100_dll("msvcr110.dll"));
    // The VC110/VC120 helper keeps its meaning: VC100 is not part of it.
    CHECK(!is_vc110_vc120_dll("msvcr100.dll"));
    for (const char* dll : {"msvcr110.dll", "msvcp110.dll", "MSVCR120.DLL", "msvcp120.dll"}) {
        CHECK(is_vc110_vc120_dll(dll));
        CHECK(is_x86_runtime_dll(dll));
    }
    CHECK(!is_vc100_dll("msvcr80.dll"));             // VC80 is its own donor family
    CHECK(!is_x86_runtime_dll("msvcr1000.dll"));

    std::vector<std::string> logged;
    DllOriginLogger log = [&logged](const std::string& name, const char* origin) {
        logged.push_back(name + "@" + origin);
    };
    const std::vector<uint8_t> gameBytes = {1}, runtimeBytes = {2, 2};
    int gameCalls = 0, runtimeCalls = 0;
    DllReader game = [&](const std::string& name) {
        ++gameCalls;
        return name == "msvcr100.dll" ? gameBytes : std::vector<uint8_t>{};
    };
    DllReader runtime = [&](const std::string& name) {
        ++runtimeCalls;
        return name == "msvcr100.dll" || name == "msvcp100.dll" ? runtimeBytes : std::vector<uint8_t>{};
    };
    DllSource source = make_vc110_vc120_source(game, runtime, log);

    CHECK(source("msvcr100.dll") == gameBytes);      // game dir wins
    CHECK(gameCalls == 1 && runtimeCalls == 0);
    CHECK(source("msvcp100.dll") == runtimeBytes);   // runtime/x86 fallback
    CHECK(gameCalls == 2 && runtimeCalls == 1);
    CHECK(source("msvcrt.dll").empty());             // not a donor, never read
    CHECK(gameCalls == 2 && runtimeCalls == 1);
    CHECK(logged.size() == 2);
    if (logged.size() == 2) {
        CHECK(logged[0] == "msvcr100.dll@game dir");
        CHECK(logged[1] == "msvcp100.dll@runtime");
    }

    if (failures == 0) std::printf("X86-VC100-POLICY PASS\n");
    return failures ? 1 : 0;
}
