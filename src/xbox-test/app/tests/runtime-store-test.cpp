// SPDX-License-Identifier: GPL-3.0-or-later
// Offline host-runnable unit tests for session_store.h, cover_cache.h,
// library_ops.h and shader_trace.h
#include "../cover_cache.h"
#include "../library_ops.h"
#include "../session_store.h"
#include "../shader_trace.h"
#include "../steam_wire.h"

#include <atomic>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace {

struct MockSession {
    int store = 1;
    std::string accessToken;
    std::string refreshToken;
    std::string displayName;
    int64_t expiresAt = 0;
    bool valid() const { return !refreshToken.empty() || !accessToken.empty(); }
};

struct MockStoreGame {
    int store = 1;
    std::string id;
    std::string title;
    std::string coverUrl;
    std::string heroUrl;
    std::string developer;
};

struct MockGame {
    uint32_t appid = 0;
    std::string name;
    uint32_t playtime = 0;
    uint64_t lastPlayed = 0;
    std::atomic<int> cover{0};
    std::vector<uint32_t> pix;
    int store = 0;
    std::string storeId;
    std::string coverUrl;
    std::string heroUrl;
    std::string developer;
};

struct MockStorageRow {
    uint32_t appid = 0;
    std::string name;
};

void test_session_store_wire() {
    assert(session_store::steam_api_url("https://api.steampowered.com/", "IAuthenticationService", "BeginAuthSessionViaQR") ==
           "https://api.steampowered.com/IAuthenticationService/BeginAuthSessionViaQR/v1/");
    assert(session_store::steam_protobuf_form("abc%3D") == "input_protobuf_encoded=abc%3D");
    assert(session_store::is_transient_http_error(0));
    assert(session_store::is_transient_http_error(500));
    assert(session_store::is_transient_http_error(503));
    assert(!session_store::is_transient_http_error(200));
    assert(!session_store::is_transient_http_error(401));

    // Malformed >64-bit varint must fail cleanly without undefined shift
    const std::string badVarint(12u, '\x80');
    assert(pb_parse(badVarint).empty());

    // Wire-type 2 length overflow (len = UINT64_MAX) must fail cleanly without wraparound
    std::string badLen;
    pb_varint(badLen, (1ull << 3) | 2u);
    pb_varint(badLen, std::numeric_limits<uint64_t>::max());
    badLen.append("abc");
    assert(pb_parse(badLen).empty());

    // BeginAuthSessionViaQR request layout
    const std::string beginReq = session_store::build_begin_qr_request("Test Console");
    const auto reqFields = pb_parse(beginReq);
    const auto* ddField = pb_get(reqFields, 3);
    assert(ddField != nullptr && ddField->wt == 2);
    const auto dd = pb_parse(ddField->s);
    assert(pb_get(dd, 1)->s == "Test Console");
    assert(pb_get(dd, 2)->u == 1u);
    assert(pb_get(dd, 3)->u == 20u);
    assert(pb_get(dd, 4)->u == 1u);

    // BeginAuthSessionViaQR response parsing (valid + out-of-range interval)
    auto encode_fixed32_float = [](std::string& out, int field, float val) {
        pb_varint(out, (static_cast<uint64_t>(field) << 3) | 5u);
        uint32_t bits = 0;
        std::memcpy(&bits, &val, sizeof(bits));
        for (int i = 0; i < 4; ++i) out.push_back(static_cast<char>((bits >> (8 * i)) & 0xFFu));
    };
    std::string beginResp;
    pb_u(beginResp, 1, 987654321ull);
    pb_s(beginResp, 2, "https://s.team/q/1/abc");
    pb_s(beginResp, 3, "req-bytes");
    encode_fixed32_float(beginResp, 4, 7.5f);

    session_store::QrSession qr;
    assert(session_store::parse_begin_qr_response(beginResp, qr));
    assert(qr.clientId == 987654321ull);
    assert(qr.url == "https://s.team/q/1/abc");
    assert(qr.requestId == "req-bytes");
    assert(std::fabs(qr.interval - 7.5f) < 1e-5f);

    // Out-of-range interval keeps previous valid default
    std::string badIvResp;
    pb_u(badIvResp, 1, 111ull);
    pb_s(badIvResp, 2, "https://s.team/q/1/def");
    pb_s(badIvResp, 3, "req-2");
    encode_fixed32_float(badIvResp, 4, 99.0f);
    session_store::QrSession qrDefault;
    assert(session_store::parse_begin_qr_response(badIvResp, qrDefault));
    assert(std::fabs(qrDefault.interval - 5.0f) < 1e-5f);

    // Missing required field fails
    std::string incompleteResp;
    pb_u(incompleteResp, 1, 111ull);
    assert(!session_store::parse_begin_qr_response(incompleteResp, qrDefault));

    // PollAuthSessionStatus request & responses
    const std::string pollReq = session_store::build_poll_qr_request(qr.clientId, qr.requestId);
    const auto pollFields = pb_parse(pollReq);
    assert(pb_get(pollFields, 1)->u == 987654321ull);
    assert(pb_get(pollFields, 2)->s == "req-bytes");

    std::string refresh, access;
    {
        std::string waitBody;
        pb_u(waitBody, 1, 987654322ull);
        pb_s(waitBody, 2, "https://s.team/q/1/rotated");
        const auto res = session_store::parse_poll_qr_response(waitBody, qr, refresh, access);
        assert(res.result == session_store::PollResult::wait);
        assert(res.urlRotated);
        assert(qr.clientId == 987654322ull);
        assert(qr.url == "https://s.team/q/1/rotated");
    }
    {
        std::string scannedBody;
        pb_u(scannedBody, 5, 1u);
        const auto res = session_store::parse_poll_qr_response(scannedBody, qr, refresh, access);
        assert(res.result == session_store::PollResult::scanned);
        assert(!res.urlRotated);
    }
    {
        std::string okBody;
        pb_s(okBody, 3, "refresh-tok");
        pb_s(okBody, 4, "access-tok");
        const auto res = session_store::parse_poll_qr_response(okBody, qr, refresh, access);
        assert(res.result == session_store::PollResult::ok);
        assert(refresh == "refresh-tok");
        assert(access == "access-tok");
    }

    // GenerateAccessTokenForApp request & response (synthetic numeric id)
    const std::string genReq = session_store::build_gen_access_request("refresh-tok", 420001ull);
    const auto genFields = pb_parse(genReq);
    assert(pb_get(genFields, 1)->s == "refresh-tok");
    assert(pb_get(genFields, 2)->wt == 1);
    assert(pb_get(genFields, 2)->u == 420001ull);

    std::string genResp;
    pb_s(genResp, 1, "new-access");
    std::string parsedAccess;
    assert(session_store::parse_gen_access_response(genResp, parsedAccess));
    assert(parsedAccess == "new-access");
    assert(!session_store::parse_gen_access_response("", parsedAccess));

    // Token formatting & store metadata helpers
    assert(session_store::format_token_pair("r1", "") == "r1");
    assert(session_store::format_token_pair("r1", "a1") == "r1\na1");
    assert(!session_store::is_other_store_index(0));
    assert(session_store::is_other_store_index(1));
    assert(session_store::is_other_store_index(2));
    assert(session_store::is_other_store_index(3));
    assert(!session_store::is_other_store_index(4));
    assert(std::string(session_store::store_session_filename(0)).empty());
    assert(std::string(session_store::store_session_filename(1)) == "epic_session.json");
    assert(std::string(session_store::store_session_filename(2)) == "gog_session.json");
    assert(std::string(session_store::store_session_filename(3)) == "amazon_session.json");
    assert(session_store::needs_deregister_refresh(false, 1050, 1000, false));
    assert(!session_store::needs_deregister_refresh(false, 1100, 1000, false));
    assert(!session_store::needs_deregister_refresh(true, 1050, 1000, false));
    assert(!session_store::needs_deregister_refresh(false, 1050, 1000, true));
}

void test_pending_codes_and_store_runtime() {
    session_store::PendingCodes<4> codes;
    std::string taken;
    assert(!codes.take(1, taken));
    codes.put(1, "epic-code");
    assert(codes.take(1, taken) && taken == "epic-code");
    assert(!codes.take(1, taken));
    codes.put(99, "ignored");
    assert(!codes.take(99, taken));

    // Restore: missing session leaves signed out
    session_store::StoreRuntime<MockSession> rt;
    int logFails = 0;
    int logOks = 0;
    int saves = 0;
    rt.restore(
        [](MockSession&) { return false; },
        []() -> int64_t { return 1000; },
        [](MockSession&, std::string&) { return false; },
        [&](const MockSession&) { ++saves; },
        [](const std::string& e) { return "fmt:" + e; },
        [](int) { assert(false); },
        [&](const std::string&) { ++logFails; },
        [&]() { ++logOks; });
    assert(!rt.signedIn.load() && rt.state.load() == 0 && saves == 0);

    // Restore: stale session with no refresh token fails with state 3
    rt.restore(
        [](MockSession& s) {
            s.accessToken = "old";
            s.expiresAt = 1050;
            return true;
        },
        []() -> int64_t { return 1000; },
        [](MockSession&, std::string&) { return false; },
        [&](const MockSession&) { ++saves; },
        [](const std::string& e) { return "fmt:" + e; },
        [](int) { assert(false); },
        [&](const std::string&) { ++logFails; },
        [&]() { ++logOks; });
    assert(!rt.signedIn.load() && rt.state.load() == 3);
    assert(rt.copy_error() == "fmt:no refresh token");
    assert(logFails == 1);

    // Restore: stale session refreshes, saves, then loads library
    std::vector<MockStoreGame> committed;
    rt.restore(
        [](MockSession& s) {
            s.accessToken = "old";
            s.refreshToken = "rt-1";
            s.displayName = "Alice";
            s.expiresAt = 1050;
            return true;
        },
        []() -> int64_t { return 1000; },
        [](MockSession& s, std::string&) {
            s.accessToken = "fresh";
            s.refreshToken = "rt-2";
            s.expiresAt = 5000;
            return true;
        },
        [&](const MockSession& s) {
            assert(s.accessToken == "fresh");
            ++saves;
        },
        [](const std::string& e) { return e; },
        [&](int gen) {
            bool ok = rt.load_library<std::vector<MockStoreGame>>(
                gen,
                [](const MockSession& s, std::vector<MockStoreGame>& games, std::string&) {
                    assert(s.accessToken == "fresh");
                    games.push_back({1, "g1", "Game One", "", "", "Dev"});
                    games.push_back({1, "g2", "Game Two", "", "", "Dev"});
                    return true;
                },
                [](MockSession&, std::string&) { return false; },
                [&](const MockSession&) { ++saves; },
                [](const std::string& e) { return e; },
                [&](const std::vector<MockStoreGame>& g) { committed = g; },
                [](const std::string&) { assert(false); },
                [](size_t n) { assert(n == 2u); });
            assert(ok);
        },
        [&](const std::string&) { assert(false); },
        [&]() { ++logOks; });
    assert(rt.signedIn.load() && rt.state.load() == 2 && rt.count.load() == 2);
    assert(saves == 1 && logOks == 1 && committed.size() == 2u);
    std::string disp, errText;
    rt.copy_status_fields(disp, errText);
    assert(disp == "Alice" && errText.empty());

    // Load library: first fetch fails -> refresh -> retry succeeds
    int fetchCalls = 0;
    const bool retried = rt.load_library<std::vector<MockStoreGame>>(
        rt.generation(),
        [&](const MockSession& s, std::vector<MockStoreGame>& games, std::string& err) {
            ++fetchCalls;
            if (fetchCalls == 1) { err = "HTTP 401"; return false; }
            assert(s.accessToken == "fresh-2");
            games.push_back({1, "g3", "Game Three", "", "", ""});
            return true;
        },
        [](MockSession& s, std::string&) {
            s.accessToken = "fresh-2";
            return true;
        },
        [&](const MockSession&) { ++saves; },
        [](const std::string& e) { return e; },
        [&](const std::vector<MockStoreGame>& g) { committed = g; },
        [](const std::string&) { assert(false); },
        [](size_t n) { assert(n == 1u); });
    assert(retried && fetchCalls == 2 && saves == 2 && rt.count.load() == 1);
    assert(rt.copy_session().accessToken == "fresh-2");

    // Stale generation race: logout during fetch prevents save or commit resurrection
    const int staleGen = rt.generation();
    int savesBeforeRace = saves;
    bool logoutCalled = false;
    bool commitCalled = false;
    const bool raceOk = rt.load_library<std::vector<MockStoreGame>>(
        staleGen,
        [&](const MockSession&, std::vector<MockStoreGame>&, std::string& err) {
            // Simulate concurrent user logout while HTTP request is in flight
            MockSession old = rt.logout([&] { logoutCalled = true; committed.clear(); });
            assert(old.accessToken == "fresh-2");
            err = "HTTP 401";
            return false;
        },
        [](MockSession& s, std::string&) {
            s.accessToken = "zombie-token";
            return true;
        },
        [&](const MockSession&) { ++saves; },
        [](const std::string& e) { return e; },
        [&](const std::vector<MockStoreGame>&) { commitCalled = true; },
        [](const std::string&) { assert(false); },
        [](size_t) { assert(false); });
    assert(!raceOk && logoutCalled && !commitCalled);
    assert(saves == savesBeforeRace);
    assert(!rt.signedIn.load() && rt.state.load() == 0 && rt.count.load() == -1);
    assert(rt.copy_session().accessToken.empty());

    // Complete sign-in bumps generation, persists session and marks busy
    MockSession nextSession{2, "gog-tok", "gog-ref", "Bob", 9000};
    const int signedInGen = rt.complete_signin(nextSession, [&](const MockSession&) { ++saves; });
    assert(signedInGen == rt.generation());
    assert(rt.signedIn.load() && rt.state.load() == 1 && rt.count.load() == -1);
    assert(!rt.try_acquire_busy());
    rt.release_busy();
    assert(rt.try_acquire_busy());
    rt.release_busy();

    // StoreLoginState transitions and cancellation
    session_store::StoreLoginState login;
    const int lg1 = login.begin_other(1);
    assert(login.loginStore.load() == 1);
    assert(!login.is_cancelled(lg1, false, true));
    assert(login.is_cancelled(lg1, true, true));
    assert(login.is_cancelled(lg1, false, false));
    login.show("https://pair.local", "Scan", "ABCD-1234", "Hint", 42.5);
    const auto snap = login.snapshot();
    assert(snap.qrUrl == "https://pair.local" && snap.status == "Scan");
    assert(snap.userCode == "ABCD-1234" && snap.altHint == "Hint");
    assert(std::fabs(snap.expiry - 42.5) < 1e-6);
    assert(login.copy_qr_url() == "https://pair.local");
    login.cancel();
    assert(login.is_cancelled(lg1, false, true));
    assert(login.loginStore.load() == 0);
    bool leftCancelled = false;
    assert(!login.finish(lg1, true, true, [&] { leftCancelled = true; }));
    assert(!leftCancelled);

    // Finish must leave the login screen before loginStore resets to 0 (Steam)
    const int lg2 = login.begin_other(2);
    login.activeLogin.store(2);
    int storeSeenOnLeave = -1;
    assert(login.finish(lg2, true, true, [&] { storeSeenOnLeave = login.loginStore.load(); }));
    assert(storeSeenOnLeave == 2);
    assert(login.activeLogin.load() == -1 && login.loginStore.load() == 0);
}

void test_cover_cache() {
    const auto covUrls = cover_cache::steam_cover_urls(620u);
    assert(covUrls[0] == "https://cdn.cloudflare.steamstatic.com/steam/apps/620/library_600x900.jpg");
    assert(covUrls[1] == "https://cdn.cloudflare.steamstatic.com/steam/apps/620/header.jpg");

    const auto heroUrls = cover_cache::steam_hero_urls(620u);
    assert(heroUrls[0] == "https://cdn.fastly.steamstatic.com/steam/apps/620/library_hero.jpg");
    assert(heroUrls[1] == "https://cdn.fastly.steamstatic.com/steam/apps/620/header.jpg");

    assert(cover_cache::store_cover_cache_input("epic", "app1", "https://img") == "epic\napp1\nhttps://img");
    assert(cover_cache::store_cover_filename("epic", "0123456789abcdef0123456789abcdef") ==
           "epic_0123456789abcdef01234567.img");
    assert(cover_cache::store_cover_filename("gog", "short") == "gog_short.img");

    // SingleImageSlot lifecycle + snapshot lifetime safety across republish
    cover_cache::SingleImageSlot slot;
    assert(slot.state() == cover_cache::kStateNone);
    assert(!slot.snapshot().valid());
    assert(slot.update_key("hash1"));
    assert(!slot.update_key("hash1"));
    assert(slot.key() == "hash1");
    assert(slot.try_start_fetch(true));
    assert(!slot.try_start_fetch(true));
    slot.fail();
    assert(slot.state() == cover_cache::kStateFailed);
    assert(!slot.try_start_fetch(false));
    assert(slot.try_start_fetch(true));
    slot.publish({0xFF112233u, 0xFF445566u}, 2, 1);
    const auto firstSnap = slot.snapshot();
    assert(firstSnap.valid() && firstSnap.w == 2 && firstSnap.h == 1);
    assert(firstSnap.data()[0] == 0xFF112233u);

    // Replacing the slot buffer keeps previous snapshot alive (no UAF)
    slot.publish({0xFF778899u}, 1, 1);
    assert(firstSnap.data()[0] == 0xFF112233u);
    assert(slot.snapshot().data()[0] == 0xFF778899u);

    // LazyImageMap lifecycle + regression test for draw_launch_banner UAF after release()
    cover_cache::LazyImageMap heroes;
    bool shouldFetch = false;
    auto e0 = heroes.get_or_claim(480u, shouldFetch);
    assert(shouldFetch && e0.state == cover_cache::kStateLoading);
    auto e1 = heroes.get_or_claim(480u, shouldFetch);
    assert(!shouldFetch && e1.state == cover_cache::kStateLoading);
    heroes.publish(480u, {0xFFABCDEFu, 0xFF123456u, 0xFF654321u, 0xFF00FF00u}, 2, 2);

    auto heldBanner = heroes.get_or_claim(480u, shouldFetch);
    assert(!shouldFetch && heldBanner.state == cover_cache::kStateReady && heldBanner.img.valid());
    heroes.release(480u);
    assert(heroes.size() == 0u);
    // Held snapshot remains valid and readable after release() under ASan
    assert(heldBanner.img.data()[0] == 0xFFABCDEFu);
    assert(heldBanner.img.data()[3] == 0xFF00FF00u);

    // Re-claiming after release triggers a fresh fetch instead of returning dangling data
    auto reclaimed = heroes.get_or_claim(480u, shouldFetch);
    assert(shouldFetch && reclaimed.state == cover_cache::kStateLoading && !reclaimed.img.valid());
    heroes.fail(480u);
    auto failed = heroes.get_or_claim(480u, shouldFetch);
    assert(!shouldFetch && failed.state == cover_cache::kStateFailed);

    // Visible cover window matches list_nav::cover_window exactly ((top+3)*cols upper bound)
    const auto emptyWin = cover_cache::compute_window(0, 7, 0);
    assert(emptyWin.lo == 0 && emptyWin.hi == 0);

    const auto top0Win = cover_cache::compute_window(0, 7, 100);
    const auto nav0 = list_nav::cover_window(0, 7, 100);
    assert(top0Win.lo == 0 && top0Win.hi == 21);
    assert(top0Win.lo == nav0.lo && top0Win.hi == nav0.hi);

    const auto midWin = cover_cache::compute_window(2, 7, 50);
    const auto nav2 = list_nav::cover_window(2, 7, 50);
    assert(midWin.lo == 7 && midWin.hi == 35);
    assert(midWin.lo == nav2.lo && midWin.hi == nav2.hi);

    const auto deepWin = cover_cache::compute_window(5, 7, 100);
    const auto nav5 = list_nav::cover_window(5, 7, 100);
    assert(deepWin.lo == 28 && deepWin.hi == 56);
    assert(deepWin.lo == nav5.lo && deepWin.hi == nav5.hi);

    std::vector<std::shared_ptr<MockGame>> allGames;
    for (int i = 0; i < 46; ++i) {
        auto g = std::make_shared<MockGame>();
        g->appid = static_cast<uint32_t>(100 + i);
        g->store = (i < 42) ? 0 : 1;
        allGames.push_back(std::move(g));
    }
    // Pre-populate covers outside [7, 35): before lo, right at hi (35), and on another store tab
    allGames[0]->cover.store(1);
    allGames[0]->pix = {1, 2, 3};
    allGames[35]->cover.store(1);
    allGames[35]->pix = {7, 8, 9};
    allGames[44]->cover.store(1);
    allGames[44]->pix = {4, 5, 6};
    allGames[10]->cover.store(3);  // already in-flight

    std::vector<std::shared_ptr<MockGame>> shown(allGames.begin(), allGames.begin() + 42);
    std::vector<uint32_t> queuedIds;
    const size_t queued = cover_cache::sync_cover_window(
        shown, allGames, 2, 7, [&](const std::shared_ptr<MockGame>& g) { queuedIds.push_back(g->appid); });
    // Window for topRow=2, cols=7, size=42 is [7, 35) -> 28 slots, minus slot 10 already in flight = 27
    assert(queued == 27u && queuedIds.size() == 27u);
    assert(allGames[0]->cover.load() == 0 && allGames[0]->pix.empty());
    assert(allGames[35]->cover.load() == 0 && allGames[35]->pix.empty());
    assert(allGames[44]->cover.load() == 0 && allGames[44]->pix.empty());
    assert(allGames[10]->cover.load() == 3);
    assert(allGames[7]->cover.load() == 3);
    assert(allGames[34]->cover.load() == 3);
}

void test_cover_cache_multithreaded_stress() {
    // Concurrent writers and readers on SingleImageSlot (verified under ASan + TSan)
    {
        cover_cache::SingleImageSlot slot;
        std::atomic<bool> stop{false};

        auto writer = [&](uint32_t baseColor) {
            for (uint32_t iter = 0; iter < 200u; ++iter) {
                slot.update_key("key-" + std::to_string(baseColor + (iter & 7u)));
                (void)slot.try_start_fetch(true);
                if ((iter & 3u) == 0u) {
                    slot.fail();
                } else {
                    const uint32_t color = 0xFF000000u | (baseColor << 16) | iter;
                    slot.publish(std::vector<uint32_t>(16u, color), 4, 4);
                }
            }
        };

        auto reader = [&]() {
            while (!stop.load(std::memory_order_acquire)) {
                (void)slot.key();
                (void)slot.state();
                const auto snap = slot.snapshot();
                if (snap.valid()) {
                    assert(snap.w == 4 && snap.h == 4);
                    assert(snap.pix->size() == 16u);
                    const uint32_t first = snap.data()[0];
                    assert(snap.data()[15] == first);
                }
            }
        };

        std::thread r1(reader);
        std::thread r2(reader);
        std::thread w1(writer, 1u);
        std::thread w2(writer, 2u);
        w1.join();
        w2.join();
        stop.store(true, std::memory_order_release);
        r1.join();
        r2.join();
    }

    // Concurrent writers and readers on LazyImageMap (verified under ASan + TSan)
    {
        cover_cache::LazyImageMap cache;
        std::atomic<bool> stop{false};

        auto writer = [&](uint32_t tag) {
            for (uint32_t iter = 0; iter < 200u; ++iter) {
                const uint32_t appid = 1u + (iter % 12u);
                bool shouldFetch = false;
                auto entry = cache.get_or_claim(appid, shouldFetch);
                if (entry.state == cover_cache::kStateReady && entry.img.valid()) {
                    assert(entry.img.data()[0] == entry.img.data()[entry.img.pix->size() - 1u]);
                }
                if ((iter % 7u) == 0u) {
                    cache.fail(appid);
                } else {
                    const uint32_t color = 0xFF000000u | (tag << 16) | iter;
                    cache.publish(appid, std::vector<uint32_t>(9u, color), 3, 3);
                }
                if ((iter % 5u) == 0u) cache.release(appid);
                if (iter == 100u && tag == 1u) cache.clear();
            }
        };

        auto reader = [&]() {
            uint32_t step = 0;
            while (!stop.load(std::memory_order_acquire)) {
                const uint32_t appid = 1u + (step++ % 12u);
                bool shouldFetch = false;
                auto entry = cache.get_or_claim(appid, shouldFetch);
                if (entry.state == cover_cache::kStateReady && entry.img.valid()) {
                    assert(entry.img.w == 3 && entry.img.h == 3);
                    assert(entry.img.data()[0] == entry.img.data()[8]);
                }
                (void)cache.size();
            }
        };

        std::thread r1(reader);
        std::thread r2(reader);
        std::thread w1(writer, 1u);
        std::thread w2(writer, 2u);
        w1.join();
        w2.join();
        stop.store(true, std::memory_order_release);
        r1.join();
        r2.join();
    }
}

void test_library_ops() {
    // CM Player.GetOwnedGames#1 request & response
    const std::string req = library_ops::build_owned_games_cm_request(123456ull);
    const auto rf = pb_parse(req);
    assert(pb_get(rf, 1)->u == 123456ull);
    assert(pb_get(rf, 2)->u == 1u);
    assert(pb_get(rf, 3)->u == 1u);
    assert(pb_get(rf, 5)->u == 1u);
    assert(pb_get(rf, 7)->s == "english");

    std::string g1;
    pb_u(g1, 1, 620u);
    pb_s(g1, 2, "Portal 2");
    pb_u(g1, 4, 120u);
    pb_u(g1, 11, 1700000000ull);

    std::string g2;
    pb_u(g2, 1, 480u);  // unnamed -> "App 480"

    std::string resp;
    pb_u(resp, 1, 2u);
    pb_s(resp, 2, g1);
    pb_s(resp, 2, g2);

    uint32_t ownedCount = 0;
    std::vector<library_ops::OwnedGame> recs;
    library_ops::parse_owned_games_cm_response(resp, ownedCount, recs);
    assert(ownedCount == 2u && recs.size() == 2u);
    assert(recs[0].appid == 620u && recs[0].name == "Portal 2" && recs[0].playtime == 120u && recs[0].lastPlayed == 1700000000ull);
    assert(recs[1].appid == 480u && recs[1].name == "App 480");

    // Demo catalog
    const auto demo = library_ops::build_demo_games<MockGame>();
    assert(demo.size() == 14u);
    assert(demo[0]->appid == 3405340u && demo[0]->name == "Megabonk");

    // Multi-store replacement preserves other stores
    std::vector<std::shared_ptr<MockGame>> all = library_ops::from_owned_games<MockGame>(recs);
    std::vector<MockStoreGame> epicSrc{
        {1, "epic-1", "Alan Wake", "https://c", "https://h", "Remedy"},
        {1, "epic-2", "", "", "", ""},
    };
    int sortCalls = 0;
    library_ops::replace_store_games(all, 1, library_ops::from_store_games<MockGame>(epicSrc), [&] { ++sortCalls; });
    assert(sortCalls == 1);
    assert(library_ops::count_store_games(all, 0) == 2);
    assert(library_ops::count_store_games(all, 1) == 2);
    assert(library_ops::has_steam_game(all, 0, 620u));
    assert(!library_ops::has_steam_game(all, 0, 999u));
    assert(library_ops::find_steam_game_name(all, 0, 620u, [](uint32_t) { return std::string("fallback"); }) == "Portal 2");
    assert(library_ops::find_steam_game_name(all, 0, 999u, [](uint32_t id) { return "App " + std::to_string(id); }) == "App 999");

    // Verify empty store title fell back to storeId
    bool foundFallbackStoreTitle = false;
    for (const auto& g : all) {
        if (g->store == 1 && g->storeId == "epic-2" && g->name == "epic-2") foundFallbackStoreTitle = true;
    }
    assert(foundFallbackStoreTitle);

    // library.txt includes Steam entries only
    assert(library_ops::format_library_txt(all, 0) == "620\tPortal 2\n480\tApp 480\n");

    // Replacing Steam keeps Epic entries intact
    library_ops::replace_store_games(all, 0, {}, [&] { ++sortCalls; });
    assert(library_ops::count_store_games(all, 0) == 0);
    assert(library_ops::count_store_games(all, 1) == 2);

    // Case-insensitive stable sort for storage rows
    std::vector<MockStorageRow> srows{{1, "zeta"}, {2, "Alpha"}, {3, "beta"}, {4, "alpha"}};
    library_ops::sort_storage_game_rows(srows);
    assert(srows[0].appid == 2u && srows[1].appid == 4u && srows[2].appid == 3u && srows[3].appid == 1u);
}

void test_shader_trace() {
    assert(shader_trace::format_d3d12_sm_cap("6.5\n", 4u) == "6.5");
    assert(shader_trace::format_d3d12_sm_cap("6.0", 3u) == "6.0");
    assert(shader_trace::format_d3d12_sm_cap("bad", 3u).empty());
    assert(std::string(shader_trace::d3d12_sm_cap_label("")) == "off");
    assert(std::string(shader_trace::d3d12_sm_cap_label(nullptr)) == "off");
    assert(std::string(shader_trace::d3d12_sm_cap_label("6.5")) == "6.5");
    assert(shader_trace::format_d3d12_trace_cap("") == "d3d12 sm-cap=off");
    assert(shader_trace::format_d3d12_trace_cap("6.6") == "d3d12 sm-cap=6.6");

    const char dummy = 1;
    assert(!shader_trace::valid_dump_payload(nullptr, &dummy, 1u));
    assert(!shader_trace::valid_dump_payload("", &dummy, 1u));
    assert(!shader_trace::valid_dump_payload("vs", nullptr, 1u));
    assert(!shader_trace::valid_dump_payload("vs", &dummy, 0u));
    assert(shader_trace::valid_dump_payload("vs", &dummy, 4u));
    assert(shader_trace::format_d3d11_dump_filename("ps", 0x1234abcdULL) == "ps_000000001234abcd.dxbc");
    assert(shader_trace::format_d3d11_dump_filename("", 1ULL).empty());

    assert(shader_trace::format_present_pacing_log(false, true, 1u, 60u) == "present pacing: off");
    assert(shader_trace::format_present_pacing_log(true, true, 1u, 0u) == "present pacing: sync=1");
    assert(shader_trace::format_present_pacing_log(true, false, 0u, 60u) == "present pacing: fpscap=60");
    assert(shader_trace::format_present_pacing_log(true, true, 1u, 60u) == "present pacing: sync=1 fpscap=60");

    assert(std::fabs(shader_trace::present_silence_seconds(2500u, 1000u, 1000u, 11.0) - 1.5) < 1e-9);
    assert(std::fabs(shader_trace::present_silence_seconds(500u, 1000u, 1000u, 11.0) - 0.0) < 1e-9);
    assert(std::fabs(shader_trace::present_silence_seconds(2500u, 0u, 1000u, 11.0) - 11.0) < 1e-9);
    assert(std::fabs(shader_trace::present_silence_seconds(2500u, 1000u, 0u, 11.0) - 0.0) < 1e-9);

    // mkdirs planner & segment splitter
    const auto plan = shader_trace::plan_mkdirs("  a/b/c \r\n\n../escape\nC:\\abs\n/leading\nfoo*bar\nd\\e\n");
    assert(plan.paths.size() == 2u);
    assert(plan.paths[0] == "a\\b\\c");
    assert(plan.paths[1] == "d\\e");
    assert(plan.rejected == 4);
    const auto segs = shader_trace::split_rel_segments(plan.paths[0]);
    assert(segs.size() == 3u && segs[0] == "a" && segs[1] == "b" && segs[2] == "c");

    // frametimes.csv & FrameWindow aggregation
    const std::vector<shader_trace::FrameSample> batch{
        {100.0, 16.5, 1.2},
        {116.7, 16.7, 1.3},
        {145.0, 28.3, 2.0},
        {200.0, 55.0, 3.5},
    };
    const std::string csvHead = shader_trace::format_frametimes_csv(batch, true);
    assert(csvHead.rfind("at_ms,frame_ms,present_ms\n100.0,16.50,1.20\n", 0) == 0);
    const std::string csvNoHead = shader_trace::format_frametimes_csv(batch, false);
    assert(csvNoHead.rfind("100.0,16.50,1.20\n", 0) == 0);

    shader_trace::FrameWindow fw;
    assert(fw.flush_due(0.0));
    fw.mark_flushed(0.0);
    assert(!fw.flush_due(1.5));
    assert(fw.flush_due(2.0));
    fw.append(batch);
    std::string summary;
    assert(fw.build_summary_if_due(0.0, 2u, 1920u, 1080u, 3u, 0ul, summary));
    assert(summary.find("frames: n=4") != std::string::npos);
    assert(summary.find(">25ms=2 >50ms=1") != std::string::npos);
    assert(summary.find("present_int n=3") != std::string::npos);
    assert(summary.find("resizes=2 (last 1920x1080 count=3 hr=0x00000000)") != std::string::npos);
    assert(fw.samples.empty());
    assert(!fw.build_summary_if_due(5.0, 0u, 0u, 0u, 0u, 0ul, summary));

    // Software framebuffer fill + bitmap text clipping
    assert(shader_trace::fb_c3(0x12, 0x34, 0x56) == 0xFF123456u);
    std::vector<uint32_t> fb(16u * 16u, 0u);
    shader_trace::fb_fill(fb.data(), 16, 16, -2, -2, 6, 6, 0xFF010203u);
    assert(fb[0] == 0xFF010203u);
    assert(fb[3u * 16u + 3u] == 0xFF010203u);
    assert(fb[4u * 16u + 4u] == 0u);

    unsigned char miniFont[128][8]{};
    miniFont[static_cast<unsigned char>('A')][0] = 0x01u;
    miniFont[static_cast<unsigned char>('?')][0] = 0x02u;
    std::fill(fb.begin(), fb.end(), 0u);
    shader_trace::fb_text8(fb.data(), 16, 16, miniFont, 0, 0, "A\xFF", 1, 0xFFFFFFFFu);
    assert(fb[0] == 0xFFFFFFFFu);     // 'A' bit 0 at (0, 0)
    assert(fb[9] == 0xFFFFFFFFu);     // non-ASCII mapped to '?' bit 1 at (8 + 1, 0)
    assert(fb[8] == 0u);
}

}  // namespace

int main() {
    test_session_store_wire();
    test_pending_codes_and_store_runtime();
    test_cover_cache();
    test_cover_cache_multithreaded_stress();
    test_library_ops();
    test_shader_trace();
    std::printf("runtime-store-test: ok\n");
    return 0;
}
