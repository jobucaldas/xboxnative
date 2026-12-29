// SPDX-License-Identifier: GPL-3.0-or-later
// The ownership gate (issues #178, #180): Steam must issue the signed-in account
// an ownership ticket for the app BEFORE anything is staged. Two halves:
//  1. Behaviour: the real x86::stage_owned against a real staging directory.
//     Every (signed in, ticket, stage) combination, the order of the calls, and
//     the proof that a refusal leaves no file or directory behind. The ticket
//     checks use the real steam_app_ticket::parse on valid and malformed bytes.
//  2. Source order: launch.h is Windows-only and CI does not compile it, so the
//     two staging functions are checked as text. owner_ticket() must come before
//     the first staging side effect, the side effects must exist nowhere else,
//     and owner_ticket() must keep every check that makes a ticket valid.
// Usage: steam_ownership_gate_test [path/to/launch.h]
#include "../host/steam_app_ticket.h"
#include "../host/x86/x86_pe.h"
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <random>
#include <sstream>
#include <string>
#include <vector>
namespace fs = std::filesystem;

static int checks, failures;
#define CHECK(x) do { ++checks; if (!(x)) { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #x); } } while (0)

// ---- 1. behaviour ----------------------------------------------------------
static std::string ticket_bytes(uint32_t signedLength, uint64_t steamid, uint32_t appid, size_t signature) {
    std::string t(signedLength + signature, '\0');
    memcpy(&t[0], &signedLength, 4); uint32_t version = 4; memcpy(&t[4], &version, 4);
    memcpy(&t[8], &steamid, 8); memcpy(&t[16], &appid, 4);
    return t;
}
// The same acceptance rule owner_ticket() applies to the bytes Steam returns.
static bool ticket_ok(const std::string& bytes, uint32_t appid, uint64_t steamid) {
    steam_app_ticket::Layout t;
    return steam_app_ticket::parse(bytes, t) && t.appid == appid && t.steamid == steamid;
}

struct Staging {
    fs::path root;
    std::vector<std::string> events;
    Staging() {
        std::random_device rd;
        root = fs::temp_directory_path() / ("xbn-ownership-gate-" + std::to_string(rd()) + "-" + std::to_string(rd()));
    }
    ~Staging() { std::error_code ec; fs::remove_all(root, ec); }
    // What launch.h stages: directories, the provider copy, its settings.
    bool stage() {
        events.push_back("stage");
        fs::create_directories(root / "steam" / "480" / "steam_settings");
        std::ofstream(root / "steam" / "480" / "steam_api.dll", std::ios::binary) << "provider";
        std::ofstream(root / "steam" / "480" / "steam_settings" / "steam_appid.txt") << "480\n";
        return true;
    }
    bool touched() const { std::error_code ec; return fs::exists(root, ec); }
};

static void behaviour() {
    const uint64_t steamid = 0x0110000100000001ULL;   // synthetic account
    const uint32_t appid = 480;
    const std::string good = ticket_bytes(50, steamid, appid, 128);

    // A valid ticket opens the gate: ownership first, staging second, files present.
    {
        Staging s;
        bool owned = x86::stage_owned(true, [&] { s.events.push_back("owner"); return ticket_ok(good, appid, steamid); }, [&] { return s.stage(); });
        CHECK(owned);
        CHECK((s.events == std::vector<std::string>{"owner", "stage"}));
        CHECK(fs::exists(s.root / "steam" / "480" / "steam_api.dll"));
        CHECK(fs::exists(s.root / "steam" / "480" / "steam_settings" / "steam_appid.txt"));
    }

    // Missing or invalid tickets: the check runs once, nothing is staged, the
    // staging root is never even created.
    struct Case { const char* name; std::string bytes; };
    const std::vector<Case> refused = {
        {"no ticket issued (not owned or offline)", ""},
        {"truncated ticket", good.substr(0, 20)},
        {"signed length covers the whole ticket", ticket_bytes(178, steamid, appid, 0)},
        {"ticket for another app", ticket_bytes(50, steamid, 1259790, 128)},
        {"ticket for another account", ticket_bytes(50, steamid + 1, appid, 128)},
        {"ticket without an account", ticket_bytes(50, 0, appid, 128)},
        {"ticket without an app", ticket_bytes(50, steamid, 0, 128)},
    };
    for (const auto& c : refused) {
        Staging s;
        bool owned = x86::stage_owned(true, [&] { s.events.push_back("owner"); return ticket_ok(c.bytes, appid, steamid); }, [&] { return s.stage(); });
        if (owned || s.events != std::vector<std::string>{"owner"} || s.touched()) std::printf("FAIL refusal case: %s\n", c.name);
        CHECK(!owned);
        CHECK((s.events == std::vector<std::string>{"owner"}));
        CHECK(!s.touched());
    }

    // No signed-in account: the ticket is not even requested.
    {
        Staging s;
        bool owned = x86::stage_owned(false, [&] { s.events.push_back("owner"); return true; }, [&] { return s.stage(); });
        CHECK(!owned);
        CHECK(s.events.empty());
        CHECK(!s.touched());
    }

    // Every combination: staging runs only after a passing ticket, never before,
    // and the result is the AND of all three.
    for (int mask = 0; mask < 8; ++mask) {
        const bool signedIn = mask & 1, ticket = mask & 2, stageOk = mask & 4;
        std::vector<std::string> events;
        bool ownerPassedAtStage = false;
        bool ownerPassed = false;
        bool result = x86::stage_owned(signedIn,
            [&] { events.push_back("owner"); ownerPassed = ticket; return ticket; },
            [&] { events.push_back("stage"); ownerPassedAtStage = ownerPassed; return stageOk; });
        CHECK(result == (signedIn && ticket && stageOk));
        CHECK((std::count(events.begin(), events.end(), "owner") == (signedIn ? 1 : 0)));
        CHECK((std::count(events.begin(), events.end(), "stage") == (signedIn && ticket ? 1 : 0)));
        if (signedIn && ticket) { CHECK((events == std::vector<std::string>{"owner", "stage"})); CHECK(ownerPassedAtStage); }
    }

    // A staging failure after a valid ticket still asked ownership first.
    {
        Staging s;
        bool owned = x86::stage_owned(true, [&] { s.events.push_back("owner"); return true; }, [&] { s.events.push_back("stage"); return false; });
        CHECK(!owned);
        CHECK((s.events == std::vector<std::string>{"owner", "stage"}));
    }
}

// ---- 2. source order in launch.h -------------------------------------------
static std::string read_all(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    std::ostringstream out; out << f.rdbuf(); return out.str();
}
// The text of `static <signature>` up to the next top-level `static`.
static std::string body_of(const std::string& src, const std::string& signature) {
    size_t at = src.find("static " + signature);
    if (at == std::string::npos) return {};
    size_t end = src.find("\nstatic ", at + 1);
    return src.substr(at, end == std::string::npos ? std::string::npos : end - at);
}
static size_t count_of(const std::string& hay, const std::string& needle) {
    size_t n = 0;
    for (size_t at = hay.find(needle); at != std::string::npos; at = hay.find(needle, at + needle.size())) ++n;
    return n;
}

static void source_order(const std::string& launch_h) {
    const std::string src = read_all(launch_h);
    CHECK(!src.empty());
    if (src.empty()) { std::printf("FAIL cannot read %s\n", launch_h.c_str()); return; }

    // Everything that stages or installs a provider, per function.
    const std::vector<std::string> x64 = {"CreateDirectoryW", "valve_client()", "load_token2(", "genuine_steam_call(", "CopyFile2(",
        "write_text(", "play_runtime::set_steam_client(", "play_runtime::set_app_ticket(", "play_runtime::set_steam_provider(", "g_signedClient="};
    const std::vector<std::string> x86 = {"CreateDirectoryW", "CopyFile2(", "write_text(", "x86::set_steam_client_registry(", "x86::set_staged_module_path("};
    struct Fn { const char* name; std::string signature; const std::vector<std::string>* effects; };
    const Fn fns[] = {{"stage_steam_provider", "bool stage_steam_provider(uint32_t appid", &x64},
                      {"stage_steam_provider_x86", "bool stage_steam_provider_x86(uint32_t appid", &x86}};
    // Scan every call expression before the gate in a staging function and
    // require it to be on the read-only allowlist so new side effects (e.g.
    // MoveFileExW or create_directories) cannot slip in before owner_ticket().
    auto check_pre_gate_calls = [](const char* fn_name, const std::string& pre) {
        static const std::vector<std::string> allowed = {
            "stage_steam_provider", "stage_steam_provider_x86", "if",
            "GetModuleFileNameW", "package", "resize", "find_last_of",
            "steamstub_wrapped", "GetFileAttributesW", "c_str",
            "user_session", "lp_sink", "stage_owned"
        };
        for (size_t i = 0; i < pre.size(); ++i) {
            if (pre[i] != '(') continue;
            // Skip string literals by scanning only non-quoted code (pre-gate lines have simple literals).
            size_t quotes = 0;
            for (size_t q = 0; q < i; ++q) if (pre[q] == '"' && (q == 0 || pre[q - 1] != '\\')) ++quotes;
            if (quotes % 2 == 1) continue;
            size_t end = i;
            while (end > 0 && (pre[end - 1] == ' ' || pre[end - 1] == '\t')) --end;
            size_t start = end;
            while (start > 0 && (std::isalnum(static_cast<unsigned char>(pre[start - 1])) || pre[start - 1] == '_')) --start;
            if (start == end) continue;
            const std::string name = pre.substr(start, end - start);
            bool ok = false;
            for (const auto& a : allowed) if (a == name) { ok = true; break; }
            if (!ok) std::printf("FAIL %s: non-allowlisted call `%s(` before ownership gate\n", fn_name, name.c_str());
            CHECK(ok);
        }
    };

    std::string bodies;
    for (const Fn& fn : fns) {
        const std::string body = body_of(src, fn.signature);
        bodies += body;
        CHECK(!body.empty());
        // Require the exact gating statement (not just a bare owner_ticket() call
        // whose result could be ignored or bypassed with `&& false`).
        size_t gate_start = std::string::npos;
        size_t gate_end = std::string::npos;
        if (std::string(fn.name) == "stage_steam_provider") {
            const std::string head = "if(!owner_ticket(appid,ticket)){";
            gate_start = body.find(head);
            CHECK(gate_start != std::string::npos);
            if (gate_start != std::string::npos) {
                const size_t ret = body.find("return false;}", gate_start + head.size());
                const size_t nl = body.find('\n', gate_start);
                CHECK(ret != std::string::npos && (nl == std::string::npos || ret < nl));
                gate_end = (ret != std::string::npos) ? ret + std::string("return false;}").size() : std::string::npos;
            }
        } else {
            const std::string head = "x86::stage_owned(signedIn,[&]{ownershipPassed=owner_ticket(appid,ticket);return ownershipPassed;},[&]{";
            gate_start = body.find(head);
            CHECK(gate_start != std::string::npos);
            if (gate_start != std::string::npos) gate_end = gate_start + head.size();
        }
        if (gate_start != std::string::npos) check_pre_gate_calls(fn.name, body.substr(0, gate_start));
        for (const std::string& effect : *fn.effects) {
            const size_t at = body.find(effect);
            if (at == std::string::npos || gate_end == std::string::npos || at < gate_end)
                std::printf("FAIL %s: `%s` %s\n", fn.name, effect.c_str(), at == std::string::npos ? "is gone (update this guard)" : "runs before ownership gate completes");
            CHECK(at != std::string::npos && gate_end != std::string::npos && at >= gate_end);
        }
    }
    const std::string b86 = body_of(src, "bool stage_steam_provider_x86(uint32_t appid");
    CHECK(b86.find("if(!owned)return false;") != std::string::npos);

    // No third path: these installers appear nowhere else in launch.h. The
    // registry setter is matched in its publishing form (a real SteamID); the
    // (0,"") calls before each launch only clear it.
    for (const char* effect : {"play_runtime::set_steam_client(", "play_runtime::set_app_ticket(", "play_runtime::set_steam_provider(",
                               "x86::set_steam_client_registry(uint32_t(", "x86::set_staged_module_path("}) {
        const size_t total = count_of(src, effect);
        if (total != count_of(bodies, effect)) std::printf("FAIL `%s` is used outside the gated staging functions\n", effect);
        CHECK(total == count_of(bodies, effect));
        CHECK(total >= 1);
    }
    // Only the gated entry points call these helpers: native once, and x86 twice
    // (PE32 launches and managed launches that carry an app-local PE32 DLL).
    CHECK(count_of(src, "stage_steam_provider(c.appid,") == 1);
    CHECK(count_of(src, "stage_steam_provider_x86(c.appid,") == 2);

    // owner_ticket() keeps every check that makes a ticket valid and only
    // publishes the bytes on success.
    const std::string owner = body_of(src, "bool owner_ticket(uint32_t appid,std::string& ticket)");
    CHECK(!owner.empty());
    size_t at = 0;
    for (const char* needle : {"ticket.clear();", "session->anon||!session->steamid", "session->call(857,", "m.emsg!=858",
                               "eresult!=1", "app!=appid", "steam_app_ticket::parse(bytes,t)", "t.appid!=appid",
                               "t.steamid!=session->steamid", "ticket=bytes; return true;"}) {
        const size_t found = owner.find(needle, at);
        if (found == std::string::npos) std::printf("FAIL owner_ticket lost or reordered: %s\n", needle);
        CHECK(found != std::string::npos);
        if (found != std::string::npos) at = found;
    }
}

int main(int argc, char** argv) {
    behaviour();
    std::string launch_h = argc > 1 ? argv[1] : (fs::path(__FILE__).parent_path() / ".." / "launch.h").string();
    source_order(launch_h);
    std::printf("STEAM OWNERSHIP GATE checks=%d failures=%d\n", checks, failures);
    return failures ? 1 : 0;
}
