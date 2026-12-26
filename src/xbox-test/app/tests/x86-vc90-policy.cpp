// SPDX-License-Identifier: GPL-3.0-or-later
// Offline check of the VC++ 2008 (msvcr90, msvcp90) donor routing policy.
#include <cstdio>
#include <string>
#include <vector>
#include "../host/x86/x86_pe.h"
using namespace x86;

static int failures = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #cond); ++failures; } } while (0)

int main() {
    CHECK(is_x86_runtime_dll("msvcr90.dll"));
    CHECK(is_x86_runtime_dll("MSVCP90.DLL"));
    CHECK(is_vc90_dll("Msvcr90.dll"));
    CHECK(!is_vc90_dll("msvcr100.dll"));
    CHECK(!is_vc90_dll("msvcr900.dll"));
    // The other helpers keep their meaning: VC90 is part of neither.
    CHECK(!is_vc100_dll("msvcr90.dll"));
    CHECK(!is_vc110_vc120_dll("msvcp90.dll"));
    CHECK(!is_x86_runtime_dll("msvcr80.dll"));

    std::vector<std::string> logged;
    DllOriginLogger log = [&logged](const std::string& name, const char* origin) {
        logged.push_back(name + "@" + origin);
    };
    const std::vector<uint8_t> gameBytes = {1}, runtimeBytes = {2, 2};
    int gameCalls = 0, runtimeCalls = 0;
    DllReader game = [&](const std::string& name) {
        ++gameCalls;
        return name == "msvcr90.dll" ? gameBytes : std::vector<uint8_t>{};
    };
    DllReader runtime = [&](const std::string& name) {
        ++runtimeCalls;
        return name == "msvcr90.dll" || name == "msvcp90.dll" ? runtimeBytes : std::vector<uint8_t>{};
    };
    DllSource source = make_vc110_vc120_source(game, runtime, log);

    CHECK(source("msvcr90.dll") == gameBytes);       // game dir wins
    CHECK(gameCalls == 1 && runtimeCalls == 0);
    CHECK(source("msvcp90.dll") == runtimeBytes);    // runtime/x86 fallback
    CHECK(gameCalls == 2 && runtimeCalls == 1);
    CHECK(source("msvcr80.dll").empty());            // not a donor, never read
    CHECK(gameCalls == 2 && runtimeCalls == 1);
    CHECK(logged.size() == 2);
    if (logged.size() == 2) {
        CHECK(logged[0] == "msvcr90.dll@game dir");
        CHECK(logged[1] == "msvcp90.dll@runtime");
    }

    if (failures == 0) std::printf("X86-VC90-POLICY PASS\n");
    return failures ? 1 : 0;
}
