// SPDX-License-Identifier: GPL-3.0-or-later
// Native regression for the flat-C-API interface inventory tap (issue #180):
// the three SteamInternal_* lookups pass through to the provider untouched, and
// each distinct (export, version, result) is logged and reported once per launch.
#include "../steam_interfaces.h"
#include <cstdio>
#include <cstdlib>
#include <stdexcept>
#include <vector>

#define CHECK(cond) do { if (!(cond)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); exit(1); } } while (0)

namespace {

constexpr const char* kUser = "SteamInternal_FindOrCreateUserInterface";
constexpr const char* kServer = "SteamInternal_FindOrCreateGameServerInterface";
constexpr const char* kCreate = "SteamInternal_CreateInterface";

// ---- the provider's exports, faked with plain functions and recorded calls
struct Call { int32_t user; const char* version; };
std::vector<Call> calls;
int fake_a, fake_b;
void* answer = &fake_a;   // what the fake provider returns next

void* real_user(int32_t user, const char* version) { calls.push_back({user, version}); return answer; }
void* real_server(int32_t user, const char* version) { calls.push_back({user, version}); return answer; }
void* real_create(const char* version) { calls.push_back({-1, version}); return answer; }
void* other_real_user(int32_t, const char*) { return &fake_b; }   // a later launch maps the provider elsewhere

std::vector<std::string> logs;
void log_line(const char* line) { logs.push_back(line); }
struct Seen { std::string exportName, version; bool nonNull; };
std::vector<Seen> tapped;

using UserFn = void* (*)(int32_t, const char*);
using CreateFn = void* (*)(const char*);

void fresh() {
    steam_interfaces::reset();
    steam_interfaces::set_log(log_line);
    steam_interfaces::set_tap([](const std::string& e, const std::string& v, bool n) { tapped.push_back({e, v, n}); });
    calls.clear(); logs.clear(); tapped.clear();
    answer = &fake_a;
}

void test_hook_selection() {
    fresh();
    CHECK(steam_interfaces::hook("SteamAPI_Init", (uintptr_t)&real_user) == 0);
    CHECK(steam_interfaces::hook(nullptr, (uintptr_t)&real_user) == 0);
    CHECK(steam_interfaces::hook(kUser, 0) == 0);
    CHECK(steam_interfaces::hook(kUser, (uintptr_t)&real_user) != 0);
    CHECK(steam_interfaces::hook(kServer, (uintptr_t)&real_server) != 0);
    CHECK(steam_interfaces::hook(kCreate, (uintptr_t)&real_create) != 0);
    puts("IFACE-HOOK-OK: only the three lookups are wrapped");
}

void test_passthrough() {
    fresh();
    auto user = (UserFn)steam_interfaces::hook(kUser, (uintptr_t)&real_user);
    auto server = (UserFn)steam_interfaces::hook(kServer, (uintptr_t)&real_server);
    auto create = (CreateFn)steam_interfaces::hook(kCreate, (uintptr_t)&real_create);
    const char* v1 = "SteamUser023";
    CHECK(user(42, v1) == &fake_a);
    CHECK(calls.size() == 1 && calls[0].user == 42 && calls[0].version == v1);   // same pointer, not a copy
    CHECK(server(7, "SteamGameServer015") == &fake_a);
    CHECK(calls.size() == 2 && calls[1].user == 7 && !strcmp(calls[1].version, "SteamGameServer015"));
    CHECK(create("STEAMCLIENT_INTERFACE_VERSION021") == &fake_a);
    CHECK(calls.size() == 3 && !strcmp(calls[2].version, "STEAMCLIENT_INTERFACE_VERSION021"));
    answer = nullptr;   // the provider refuses: the game gets null, not a substitute
    CHECK(user(42, "SteamUnknown999") == nullptr);
    CHECK(server(0, "SteamUnknown999") == nullptr);
    CHECK(create("SteamUnknown999") == nullptr);
    puts("IFACE-PASSTHROUGH-OK: arguments and the provider's pointer, null included, are unchanged");
}

void test_dedup() {
    fresh();
    auto user = (UserFn)steam_interfaces::hook(kUser, (uintptr_t)&real_user);
    auto server = (UserFn)steam_interfaces::hook(kServer, (uintptr_t)&real_server);
    auto create = (CreateFn)steam_interfaces::hook(kCreate, (uintptr_t)&real_create);
    for (int i = 0; i < 5; ++i) user(1, "SteamUser023");
    CHECK(logs.size() == 1 && tapped.size() == 1);
    CHECK(logs[0] == "STEAM interface: SteamInternal_FindOrCreateUserInterface version=SteamUser023 result=ok");
    CHECK(tapped[0].exportName == kUser && tapped[0].version == "SteamUser023" && tapped[0].nonNull);
    user(99, "SteamUser023");                      // another handle, same lookup: still one entry
    CHECK(logs.size() == 1);
    answer = nullptr;
    user(1, "SteamUser023");                       // same version, now null: distinct entry
    CHECK(logs.size() == 2 && logs[1].find("result=null") != std::string::npos && !tapped[1].nonNull);
    answer = &fake_a;
    server(1, "SteamUser023");                     // same version, other export
    create("SteamUser023");
    CHECK(logs.size() == 4 && tapped.size() == 4);
    CHECK(tapped[2].exportName == kServer && tapped[3].exportName == kCreate);
    CHECK(logs[3] == "STEAM interface: SteamInternal_CreateInterface version=SteamUser023 result=ok");
    puts("IFACE-DEDUP-OK: one report per (export, version, result)");
}

void test_null_version() {
    fresh();
    auto user = (UserFn)steam_interfaces::hook(kUser, (uintptr_t)&real_user);
    auto create = (CreateFn)steam_interfaces::hook(kCreate, (uintptr_t)&real_create);
    CHECK(user(1, nullptr) == &fake_a);
    CHECK(calls.size() == 1 && calls[0].version == nullptr);   // the provider still decides
    CHECK(create(nullptr) == &fake_a);
    CHECK(logs.size() == 2 && logs[0].find("version=(null) result=ok") != std::string::npos);
    CHECK(tapped[0].version == "(null)");
    user(1, nullptr);
    CHECK(logs.size() == 2);
    // Literal "(null)" is distinct from a null pointer in the dedup set.
    CHECK(user(1, "(null)") == &fake_a);
    CHECK(logs.size() == 3 && tapped.size() == 3 && tapped[2].version == "(null)");
    // Without a tap or a log the hooks still pass through.
    steam_interfaces::set_tap(nullptr);
    steam_interfaces::set_log(nullptr);
    CHECK(user(1, "SteamUser099") == &fake_a);
    // Exact kMaxVersion and overlong strings sharing that prefix stay distinct and labeled.
    steam_interfaces::set_log(log_line);
    std::string exact(steam_interfaces::kMaxVersion, 'x');
    std::string longest(1000, 'x');
    user(1, exact.c_str());
    CHECK(logs.size() == 4);
    CHECK(logs.back().find("version=" + exact + " result=ok") != std::string::npos);
    user(1, longest.c_str());
    CHECK(logs.size() == 5);
    CHECK(logs.back().find("version=" + exact + "...(truncated) result=ok") != std::string::npos);
    CHECK(logs.back().find(std::string(steam_interfaces::kMaxVersion + 1, 'x')) == std::string::npos);
    puts("IFACE-NULL-OK: null vs literal (null) and exact vs truncated versions are distinct");
}

void test_throwing_observers() {
    fresh();
    auto user = (UserFn)steam_interfaces::hook(kUser, (uintptr_t)&real_user);
    steam_interfaces::set_tap([](const std::string&, const std::string&, bool) {
        throw std::runtime_error("tap failure");
    });
    CHECK(user(1, "SteamThrowTap001") == &fake_a);
    CHECK(logs.size() == 1 && logs[0].find("SteamThrowTap001") != std::string::npos);
    steam_interfaces::set_log([](const char*) { throw std::runtime_error("log failure"); });
    CHECK(user(1, "SteamThrowBoth001") == &fake_a);
    puts("IFACE-THROW-OK: throwing tap or log does not drop the provider's pointer");
}

void test_cap() {
    fresh();
    auto user = (UserFn)steam_interfaces::hook(kUser, (uintptr_t)&real_user);
    const size_t cap = steam_interfaces::kMaxEntries;
    for (size_t i = 0; i < cap + 50; ++i) CHECK(user(1, ("SteamFlood" + std::to_string(i)).c_str()) == &fake_a);
    CHECK(tapped.size() == cap);
    CHECK(logs.size() == cap + 1);   // every entry, then one line saying the rest is dropped
    CHECK(logs.back().find("inventory full") != std::string::npos);
    CHECK(calls.size() == cap + 50);   // the game's calls still all reach the provider
    user(1, "SteamFlood0");            // known entries stay quiet
    user(1, "SteamFlood9999");         // unknown ones are not recorded and not repeated
    CHECK(logs.size() == cap + 1 && tapped.size() == cap);
    puts("IFACE-CAP-OK: the inventory is bounded");
}

void test_reset_and_remap() {
    fresh();
    auto first = (UserFn)steam_interfaces::hook(kUser, (uintptr_t)&real_user);
    CHECK(first(1, "SteamUser023") == &fake_a);
    CHECK(logs.size() == 1);
    // A new launch: reset, then the provider resolves again at another address.
    steam_interfaces::reset();
    CHECK(first(1, "SteamUser023") == nullptr);   // a stale hook never calls the old provider
    steam_interfaces::set_log(log_line);
    auto second = (UserFn)steam_interfaces::hook(kUser, (uintptr_t)&other_real_user);
    CHECK(second == first);                       // one stable hook, new target
    CHECK(second(1, "SteamUser023") == &fake_b);
    CHECK(logs.size() == 2 && tapped.size() == 1);   // logged again; the old tap was dropped by reset
    steam_interfaces::set_tap([](const std::string&, const std::string&, bool) {});
    // Re-resolving mid-launch also retargets without losing the dedup state.
    steam_interfaces::hook(kUser, (uintptr_t)&real_user);
    CHECK(second(1, "SteamUser023") == &fake_a);
    CHECK(logs.size() == 2);
    puts("IFACE-RESET-OK: relaunch starts clean and follows the provider's new address");
}

}  // namespace

int main() {
    test_hook_selection();
    test_passthrough();
    test_dedup();
    test_null_version();
    test_throwing_observers();
    test_cap();
    test_reset_and_remap();
    puts("STEAM-INTERFACE-TAP-OK");
    return 0;
}
