// SPDX-License-Identifier: GPL-3.0-or-later
// Offline tests for the Epic / GOG / Amazon store clients and the LAN pairing page.
// All HTTP goes through scripted fakes; the pairing server runs on real loopback sockets.
#include "../store_amazon.h"
#include "../store_epic.h"
#include "../store_gog.h"
#include "../store_http.h"
#include "../store_qr_pair.h"
#include <chrono>
#include <cstdio>
#include <map>
#include <thread>

using namespace store;

static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); ++g_fail; } } while (0)
#define CHECK_EQ(a, b) do { std::string x_ = (a), y_ = (b); if (x_ != y_) { \
    std::printf("FAIL %s:%d: %s\n  got:  %s\n  want: %s\n", __FILE__, __LINE__, #a, x_.c_str(), y_.c_str()); ++g_fail; } } while (0)

// ---- scripted transport --------------------------------------------------------------

struct Fake {
    std::vector<HttpReq> log;
    std::function<HttpResp(const HttpReq&)> route;
    HttpFn fn() { return [this](const HttpReq& r) { log.push_back(r); return route(r); }; }
};
static HttpResp ok(std::string body) { HttpResp r; r.status = 200; r.body = std::move(body); return r; }
static HttpResp fail(int status, std::string body) { HttpResp r; r.status = status; r.body = std::move(body); return r; }
static bool has(const std::string& s, const std::string& sub) { return s.find(sub) != std::string::npos; }
static std::string header(const HttpReq& r, const char* name) {
    for (const auto& h : r.headers) if (ascii_lower(h.first) == ascii_lower(name)) return h.second;
    return "<missing>";
}

// ---- store_http.h ------------------------------------------------------------------------

static void test_http_helpers() {
    CHECK_EQ(sha256_hex(""), "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    CHECK_EQ(sha256_hex("abc"), "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    CHECK_EQ(sha256_hex("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq"),
             "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
    CHECK_EQ(sha256_hex("abcdefghbcdefghicdefghijdefghijkefghijklfghijklmghijklmnhijklmnoijklmnopjklmnopqklmnopqrlmnopqrsmnopqrstnopqrstu"),
             "cf5b16a778af8380036ce59e7b0492370b249b11e8f07a51afac45037afee9d1");
    CHECK_EQ(sha256_hex(std::string(1000000, 'a')), "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
    CHECK_EQ(sha256_hex("abc", true), "BA7816BF8F01CFEA414140DE5DAE2223B00361A396177A9CB410FF61F20015AD");
    // Padding boundaries: 55, 56 and 64 bytes straddle the one-/two-block tail split.
    CHECK_EQ(sha256_hex(std::string(55, 'a')), "9f4390f8d30c2dd92ec9f095b65e2b9ae9b0a925a5258e241c9f1e910f734318");
    CHECK_EQ(sha256_hex(std::string(56, 'a')), "b35439a4ac6f0948b6d6f9e3c6af0f5f590ce20f1bde7090ef7970686ec6738a");
    CHECK_EQ(sha256_hex(std::string(64, 'a')), "ffe054fe7ae0cb6dc65c3af9b61d5209f439851db43d0ba5997337df154668eb");

    CHECK_EQ(base64_encode("M"), "TQ==");
    CHECK_EQ(base64_encode("Ma"), "TWE=");
    CHECK_EQ(base64_encode("Man"), "TWFu");
    CHECK_EQ(base64_encode(""), "");
    const uint8_t b[] = {0xfb, 0xff};
    CHECK_EQ(base64_encode(b, 2), "+/8=");
    CHECK_EQ(base64url_encode(b, 2), "-_8");
    CHECK_EQ(base64url_encode("M"), "TQ");
    CHECK_EQ(hex_encode(b, 2), "fbff");
    CHECK_EQ(hex_encode(b, 2, true), "FBFF");

    CHECK_EQ(url_encode("a b&c=d/é~-_."), "a%20b%26c%3Dd%2F%C3%A9~-_.");
    CHECK_EQ(url_decode("a%20b+c%2"), "a b+c%2");
    CHECK_EQ(form_decode("a+b%26c%zz"), "a b&c%zz");
    CHECK_EQ(url_decode("%e2%82%ac"), "\xe2\x82\xac");

    CHECK_EQ(query_param("https://h/p?a=1&code=x%2By+z&b=2#code=frag", "code"), "x+y z");
    CHECK_EQ(query_param("a=1&b=%3D", "b"), "=");
    CHECK_EQ(query_param("https://h/p?a=1#code=frag", "code"), "");
    CHECK_EQ(query_param("https://h/p?flag&k=v", "flag"), "");
    CHECK_EQ(query_param("https://h/p?x=1", "code"), "");

    uint8_t r1[32] = {}, r2[32] = {};
    CHECK(random_bytes(r1, sizeof r1) && random_bytes(r2, sizeof r2));
    CHECK(std::memcmp(r1, r2, sizeof r1) != 0);

    StoreKind k;
    CHECK(store_from_id("gog", k) && k == StoreKind::Gog);
    CHECK(!store_from_id("nope", k));
    CHECK_EQ(store_id(StoreKind::Amazon), "amazon");
    CHECK_EQ(store_label(StoreKind::Epic), "Epic Games");
    CHECK_EQ(store_label(StoreKind::Amazon), "Amazon Games");
}

static void test_json() {
    JsonVal j;
    CHECK(json_parse(R"( {"a":[1,-2.5e1,true,null,"x"],"o":{"k":"v"},"e":{},"n":12345678901234} )", j));
    CHECK(j.is_obj() && j.get("a").is_arr() && j.get("a").size() == 5);
    CHECK(j.get("a").at(0).as_i64() == 1);
    CHECK(j.get("a").at(1).as_i64() == -25);
    CHECK(j.get("a").at(2).as_bool());
    CHECK(j.get("a").at(3).is_null());
    CHECK_EQ(j.get("o").get("k").as_str(), "v");
    CHECK_EQ(j.get("missing").get("deeper").as_str("dflt"), "dflt");
    CHECK(j.get("n").as_i64() == 12345678901234LL);
    CHECK(j.get("e").is_obj() && j.get("e").size() == 0);

    CHECK(json_parse(R"("a\"b\\c\/d\n\t\u00e9\u20ac\ud83d\ude00")", j));
    CHECK_EQ(j.as_str(), std::string("a\"b\\c/d\n\t\xc3\xa9\xe2\x82\xac\xf0\x9f\x98\x80"));
    CHECK(json_parse(R"("\ud83d x")", j));  // lone surrogate -> U+FFFD, not an error
    CHECK_EQ(j.as_str(), std::string("\xef\xbf\xbd x"));

    for (const char* bad : {"", "{", "[1,]", "{\"a\":1,}", "{'a':1}", "[1] x", "01", "1.", "\"\\x\"", "tru", "{\"a\" 1}",
                            "\"a\nb\"", "[1 2]", "-", "\"\\u12\"", "nul"})
        CHECK(!json_parse(bad, j));
    CHECK(j.is_null());

    std::string deep(64, '[');
    deep += std::string(64, ']');
    CHECK(json_parse(deep, j));
    std::string tooDeep(65, '[');
    tooDeep += std::string(65, ']');
    CHECK(!json_parse(tooDeep, j));
    CHECK(!json_parse(std::string(100000, '['), j));

    CHECK_EQ(json_escape("a\"b\\c\n\x01"), "a\\\"b\\\\c\\n\\u0001");
    JsonVal rt;
    CHECK(json_parse(json_str("q\"\\\n\t\x1f z"), rt) && rt.as_str() == "q\"\\\n\t\x1f z");
}

static void test_session_json() {
    StoreSession s;
    s.store = StoreKind::Amazon;
    s.accessToken = "at\"1";
    s.refreshToken = "rt\\2";
    s.accountId = "acct";
    s.displayName = "Zoë";
    s.expiresAt = 1790000000123LL;
    s.extraJson = "{\"device_serial\":\"S\"}";
    StoreSession back;
    CHECK(session_from_json(session_to_json(s), back));
    CHECK(back.store == StoreKind::Amazon);
    CHECK_EQ(back.accessToken, s.accessToken);
    CHECK_EQ(back.refreshToken, s.refreshToken);
    CHECK_EQ(back.accountId, s.accountId);
    CHECK_EQ(back.displayName, s.displayName);
    CHECK(back.expiresAt == s.expiresAt);
    CHECK_EQ(back.extraJson, s.extraJson);
    CHECK(back.valid());
    StoreSession empty;
    CHECK(!empty.valid());
    CHECK(!session_from_json("{\"store\":\"bogus\"}", back));
    CHECK(!session_from_json("nope", back));
}

// ---- Epic ---------------------------------------------------------------------------------------

static void test_epic_device_flow() {
    const std::string deviceAuth = "Basic OThmN2U0MmMyZTNhNGY4NmE3NGViNDNmYmI0MWVkMzk6MGEyNDQ5YTItMDAxYS00NTFlLWFmZWMtM2U4MTI5MDFjNGQ3";
    const std::string launcherAuth = "Basic MzRhMDJjZjhmNDQxNGUyOWIxNTkyMTg3NmRhMzZmOWE6ZGFhZmJjY2M3Mzc3NDUwMzlkZmZlNTNkOTRmYzc2Y2Y=";
    CHECK_EQ(epic::device_basic(), deviceAuth);
    CHECK_EQ(epic::launcher_basic(), launcherAuth);

    int pollMode = 0;  // 0 pending, 1 expired, 2 success, 3 invalid_client
    Fake f;
    f.route = [&](const HttpReq& r) -> HttpResp {
        if (r.url == epic::kOauthToken) {
            if (r.body == "grant_type=client_credentials") return ok(R"({"access_token":"client-at"})");
            if (has(r.body, "grant_type=device_code")) {
                if (pollMode == 0) return fail(400, R"({"errorCode":"errors.com.epicgames.account.oauth.authorization_pending"})");
                if (pollMode == 1) return fail(400, R"({"errorCode":"errors.com.epicgames.not_found"})");
                if (pollMode == 3) return fail(400, R"({"errorCode":"errors.com.epicgames.account.oauth.invalid_client"})");
                return ok(R"({"access_token":"user-at","account_id":"acct1","displayName":"Dev"})");
            }
            if (has(r.body, "grant_type=exchange_code"))
                return ok(R"({"access_token":"launcher-at","refresh_token":"launcher-rt","expires_in":7200,"account_id":"acct1","displayName":"Dev"})");
        }
        if (r.url == epic::kDeviceAuthorization)
            return ok(R"({"device_code":"DC","user_code":"UC","verification_uri":"https://www.epicgames.com/activate","verification_uri_complete":"https://www.epicgames.com/activate?userCode=UC","interval":5,"expires_in":300})");
        if (r.url == epic::kExchange) return ok(R"({"code":"xchg code"})");
        return fail(404, "{}");
    };
    epic::DeviceAuth da;
    std::string err;
    CHECK(epic::start_device_auth(f.fn(), da, err));
    CHECK_EQ(da.deviceCode, "DC");
    CHECK_EQ(da.userCode, "UC");
    CHECK_EQ(da.verificationUriComplete, "https://www.epicgames.com/activate?userCode=UC");
    CHECK(da.intervalSec == 5 && da.expiresInSec == 300);
    CHECK(f.log.size() == 2);
    CHECK_EQ(header(f.log[0], "Authorization"), deviceAuth);
    CHECK_EQ(f.log[0].body, "grant_type=client_credentials");
    CHECK_EQ(f.log[0].contentType, "application/x-www-form-urlencoded");
    CHECK_EQ(header(f.log[1], "Authorization"), "Bearer client-at");
    CHECK_EQ(f.log[1].body, "prompt=login");
    CHECK_EQ(header(f.log[1], "User-Agent"), epic::kUserAgent);

    StoreSession s;
    f.log.clear();
    CHECK(epic::poll_device_auth(f.fn(), da, s, 1000, err) == epic::PollState::Pending);
    CHECK(!s.valid());
    CHECK_EQ(header(f.log[0], "Authorization"), deviceAuth);
    CHECK_EQ(f.log[0].body, "grant_type=device_code&device_code=DC");
    pollMode = 1;
    CHECK(epic::poll_device_auth(f.fn(), da, s, 1000, err) == epic::PollState::Expired);
    pollMode = 3;
    CHECK(epic::poll_device_auth(f.fn(), da, s, 1000, err) == epic::PollState::Error);
    pollMode = 2;
    f.log.clear();
    CHECK(epic::poll_device_auth(f.fn(), da, s, 1000, err) == epic::PollState::Authorized);
    CHECK(f.log.size() == 3);
    CHECK_EQ(f.log[1].url, epic::kExchange);
    CHECK_EQ(f.log[1].method, "GET");
    CHECK_EQ(header(f.log[1], "Authorization"), "Bearer user-at");
    CHECK_EQ(header(f.log[2], "Authorization"), launcherAuth);
    CHECK_EQ(f.log[2].body, "grant_type=exchange_code&exchange_code=xchg%20code&token_type=eg1");
    CHECK(s.store == StoreKind::Epic);
    CHECK_EQ(s.accessToken, "launcher-at");
    CHECK_EQ(s.refreshToken, "launcher-rt");
    CHECK_EQ(s.accountId, "acct1");
    CHECK_EQ(s.displayName, "Dev");
    CHECK(s.expiresAt == 8200);

    Fake down;
    down.route = [](const HttpReq&) { HttpResp r; r.error = "offline"; return r; };
    CHECK(epic::poll_device_auth(down.fn(), da, s, 0, err) == epic::PollState::Error);
    CHECK(has(err, "offline"));
    CHECK(!epic::start_device_auth(down.fn(), da, err));
}

static void test_epic_auth_code() {
    CHECK_EQ(epic::extract_auth_code("  0123456789abcdef0123456789abcdef \n"), "0123456789abcdef0123456789abcdef");
    CHECK_EQ(epic::extract_auth_code("\"abc123DEF\""), "abc123DEF");
    CHECK_EQ(epic::extract_auth_code("https://www.epicgames.com/id/api/redirect?code=abc123&state=x"), "abc123");
    CHECK_EQ(epic::extract_auth_code("https://x/y?a=1&authorizationCode=zzz9"), "zzz9");
    CHECK_EQ(epic::extract_auth_code(R"({"redirectUrl":"https://localhost/launcher/authorized?code=qqq","authorizationCode":"abc123XYZ","sid":null})"), "abc123XYZ");
    CHECK_EQ(epic::extract_auth_code(R"("authorizationCode":"loose42")"), "loose42");
    CHECK_EQ(epic::extract_auth_code(R"({"authorizationCode":null})"), "");
    CHECK_EQ(epic::extract_auth_code("hello world"), "");
    CHECK_EQ(epic::extract_auth_code(""), "");
    CHECK(has(epic::auth_code_login_url(), "clientId%3D34a02cf8f4414e29b15921876da36f9a%26responseType%3Dcode"));

    Fake f;
    f.route = [](const HttpReq& r) -> HttpResp {
        if (has(r.body, "grant_type=authorization_code"))
            return ok(R"({"access_token":"at1","refresh_token":"rt1","expires_in":3600,"account_id":"A","displayName":"Me"})");
        if (has(r.body, "grant_type=refresh_token"))
            return ok(R"({"access_token":"at2","refresh_token":"rt2","expires_in":100})");  // no account/name
        return fail(400, R"({"errorCode":"errors.com.epicgames.oauth.corrective_action_required"})");
    };
    StoreSession s;
    std::string err;
    CHECK(epic::exchange_auth_code(f.fn(), R"({"authorizationCode":"Code+1"})", s, 50, err));
    CHECK_EQ(f.log[0].body, "grant_type=authorization_code&code=Code%2B1&token_type=eg1");
    CHECK_EQ(header(f.log[0], "Authorization"), epic::launcher_basic());
    CHECK_EQ(s.accessToken, "at1");
    CHECK(s.expiresAt == 3650);
    CHECK(!epic::exchange_auth_code(f.fn(), "not a code!", s, 50, err) && has(err, "no authorization code"));

    CHECK(epic::refresh_session(f.fn(), s, 1000, err));
    CHECK_EQ(f.log.back().body, "grant_type=refresh_token&refresh_token=rt1&token_type=eg1");
    CHECK_EQ(s.accessToken, "at2");
    CHECK_EQ(s.refreshToken, "rt2");
    CHECK_EQ(s.accountId, "A");       // preserved
    CHECK_EQ(s.displayName, "Me");    // preserved
    CHECK(s.expiresAt == 1100);

    Fake bad;
    bad.route = [](const HttpReq&) { return fail(400, R"({"errorCode":"errors.com.epicgames.account.invalid_account_credentials","errorMessage":"nope"})"); };
    StoreSession before = s;
    CHECK(!epic::refresh_session(bad.fn(), s, 0, err) && has(err, "invalid_account_credentials"));
    CHECK_EQ(s.accessToken, before.accessToken);
}

static std::string ep_item(const char* ns, const char* cid, const char* app) {
    return std::string(R"({"namespace":")") + ns + R"(","catalogItemId":")" + cid + R"(","appName":")" + app + R"("})";
}

static void test_epic_library() {
    Fake f;
    f.route = [&](const HttpReq& r) -> HttpResp {
        CHECK_EQ(header(r, "Authorization"), "Bearer tok");
        if (r.url == epic::kAssets)
            return ok(R"([{"appName":"Alpha","namespace":"nsA","catalogItemId":"cA","buildVersion":"1.0"},
                          {"appName":"Beta","namespace":"nsA","catalogItemId":"cB","buildVersion":"2.0"},
                          {"appName":"Dlc","namespace":"nsA","catalogItemId":"cD","buildVersion":"1"},
                          {"appName":"Gamma","namespace":"nsG","catalogItemId":"cG","buildVersion":"3"},
                          {"appName":"Eng","namespace":"ue","catalogItemId":"cE","buildVersion":"5"}])");
        if (r.url == epic::kLibrary)
            return ok("{\"records\":[" + ep_item("nsA", "cA", "Alpha") + "," + ep_item("nsA", "cB", "Beta") + "," + ep_item("nsA", "cD", "Dlc") +
                      "," + ep_item("nsMac", "cM", "MacOnly") + "," + ep_item("ue", "cE", "Eng") +
                      R"(],"responseMetadata":{"nextCursor":"cur sor/1"}})");
        if (r.url == std::string(epic::kLibrary) + "&cursor=cur%20sor%2F1")
            return ok("{\"records\":[" + ep_item("nsG", "cG", "Gamma") + "," + ep_item("nsA", "cA", "Alpha") + R"(],"responseMetadata":{}})");
        if (has(r.url, "/namespace/nsA/bulk/items?")) {
            CHECK(has(r.url, "id=cA&") && has(r.url, "id=cB&") && has(r.url, "id=cD&"));
            CHECK(has(r.url, "includeMainGameDetails=true&country=US&locale=en"));
            return ok(R"({
              "cA":{"title":"alpha game","developer":"Dev A","categories":[{"path":"games"},{"path":"applications"}],
                    "keyImages":[{"type":"Thumbnail","url":"https://i/thumb.jpg"},{"type":"DieselGameBox","url":"https://i/box.jpg"},
                                 {"type":"DieselGameBoxTall","url":"https://i/tall.jpg"},{"type":"DieselGameBoxWide","url":"https://i/wide.jpg"}]},
              "cB":{"title":"Beta","developerDisplayName":"Dev B","categories":[{"path":"games"}],
                    "keyImages":[{"type":"DieselGameBox","url":"https://i/boxB.jpg"},{"type":"Other","url":"https://i/x.jpg"}]},
              "cD":{"title":"Beta DLC","categories":[{"path":"addons"}],"mainGameItem":{"id":"cB"},"keyImages":[]}})");
        }
        if (has(r.url, "/namespace/nsG/bulk/items?"))
            return ok(R"({"cG":{"title":"Zeta Engine Plugin","categories":[{"path":"plugins"}]}})");
        return fail(404, "{}");
    };
    StoreSession s;
    s.accessToken = "tok";
    std::vector<StoreGame> games;
    std::string err;
    CHECK(epic::fetch_library(f.fn(), s, games, err));
    CHECK(games.size() == 2);
    if (games.size() == 2) {
        CHECK_EQ(games[0].title, "alpha game");
        CHECK_EQ(games[0].id, "Alpha");
        CHECK_EQ(games[0].catalogId, "cA");
        CHECK_EQ(games[0].ns, "nsA");
        CHECK_EQ(games[0].developer, "Dev A");
        CHECK_EQ(games[0].coverUrl, "https://i/tall.jpg");
        CHECK_EQ(games[0].heroUrl, "https://i/wide.jpg");
        CHECK_EQ(games[0].version, "1.0");
        CHECK(games[0].store == StoreKind::Epic);
        CHECK_EQ(games[1].title, "Beta");
        CHECK_EQ(games[1].coverUrl, "https://i/boxB.jpg");
        CHECK_EQ(games[1].developer, "Dev B");
        CHECK_EQ(games[1].heroUrl, "");
    }

    // Catalog lookups are chunked at 50 ids per request.
    std::string assets = "[", recs = "{\"records\":[";
    for (int i = 0; i < 120; ++i) {
        std::string cid = "c" + std::to_string(i);
        assets += (i ? "," : "") + std::string(R"({"appName":"a)") + std::to_string(i) + R"(","namespace":"big","catalogItemId":")" + cid + R"(","buildVersion":"1"})";
        recs += (i ? "," : "") + ep_item("big", cid.c_str(), ("a" + std::to_string(i)).c_str());
    }
    assets += "]";
    recs += "]}";
    int catalogCalls = 0;
    Fake big;
    big.route = [&](const HttpReq& r) -> HttpResp {
        if (r.url == epic::kAssets) return ok(assets);
        if (r.url == epic::kLibrary) return ok(recs);
        if (has(r.url, "/namespace/big/bulk/items?")) {
            ++catalogCalls;
            size_t ids = 0;
            for (size_t p = r.url.find("id="); p != std::string::npos; p = r.url.find("&id=", p + 1)) ++ids;
            CHECK(ids <= 50);
            std::string body = "{";
            size_t at = 0;
            bool first = true;
            while ((at = r.url.find("id=c", at)) != std::string::npos) {
                size_t e = r.url.find('&', at);
                std::string cid = r.url.substr(at + 3, e - at - 3);
                body += (first ? "" : ",") + std::string("\"") + cid + "\":{\"title\":\"T" + cid + "\",\"categories\":[{\"path\":\"games\"}]}";
                first = false;
                at = e;
            }
            return ok(body + "}");
        }
        return fail(404, "{}");
    };
    CHECK(epic::fetch_library(big.fn(), s, games, err));
    CHECK(catalogCalls == 3);
    CHECK(games.size() == 120);

    // Pagination is capped even if the server never stops returning a cursor.
    int libCalls = 0;
    Fake loop;
    loop.route = [&](const HttpReq& r) -> HttpResp {
        if (r.url == epic::kAssets) return ok("[]");
        ++libCalls;
        return ok("{\"records\":[],\"responseMetadata\":{\"nextCursor\":\"c" + std::to_string(libCalls) + "\"}}");
    };
    CHECK(epic::fetch_library(loop.fn(), s, games, err));
    CHECK(libCalls == epic::kMaxLibraryPages);
    CHECK(games.empty());

    Fake denied;
    denied.route = [](const HttpReq&) { return fail(401, R"({"errorCode":"errors.com.epicgames.common.authentication.token_verification_failed"})"); };
    CHECK(!epic::fetch_library(denied.fn(), s, games, err) && has(err, "401"));
    StoreSession none;
    CHECK(!epic::fetch_library(denied.fn(), none, games, err));
}

// ---- GOG ----------------------------------------------------------------------------------------------

static void test_gog() {
    CHECK_EQ(gog::login_url(), "https://auth.gog.com/auth?client_id=46899977096215655&redirect_uri="
                               "https%3A%2F%2Fembed.gog.com%2Fon_login_success%3Forigin%3Dclient&response_type=code&layout=galaxy");
    CHECK_EQ(gog::extract_auth_code("https://embed.gog.com/on_login_success?origin=client&code=AbC-123_x"), "AbC-123_x");
    CHECK_EQ(gog::extract_auth_code("  AbC-123_x\n"), "AbC-123_x");
    CHECK_EQ(gog::extract_auth_code("https://embed.gog.com/on_login_success?origin=client"), "");
    CHECK_EQ(gog::extract_auth_code("has space"), "");

    CHECK_EQ(gog::normalize_image_url("//images-1.gog-statics.com/abc"), "https://images-1.gog-statics.com/abc.jpg");
    CHECK_EQ(gog::normalize_image_url("//images-1.gog-statics.com/abc", true), "https://images-1.gog-statics.com/abc_glx_vertical_cover.jpg");
    CHECK_EQ(gog::normalize_image_url("//images-1.gog-statics.com/abc_196.jpg"), "https://images-1.gog-statics.com/abc_196.jpg");
    CHECK_EQ(gog::normalize_image_url("https://x/y.PNG", true), "https://x/y.PNG");
    CHECK_EQ(gog::normalize_image_url("//x/y.webp"), "https://x/y.webp");
    CHECK_EQ(gog::normalize_image_url(""), "");

    Fake f;
    f.route = [](const HttpReq& r) -> HttpResp {
        if (starts_with(r.url, gog::kTokenUrl)) {
            if (has(r.url, "grant_type=authorization_code"))
                return ok(R"({"access_token":"gat","refresh_token":"grt","user_id":"4711","expires_in":3600})");
            if (has(r.url, "grant_type=refresh_token"))
                return ok(R"({"access_token":"gat2","refresh_token":"grt2","user_id":"4711","expires_in":3600})");
        }
        if (r.url == gog::kUserDataUrl) return ok(R"({"username":"tester","userId":"4711"})");
        return fail(404, "{}");
    };
    StoreSession s;
    std::string err;
    CHECK(gog::exchange_auth_code(f.fn(), "https://embed.gog.com/on_login_success?origin=client&code=CODE9", s, 100, err));
    CHECK_EQ(f.log[0].method, "GET");
    CHECK(starts_with(f.log[0].url, "https://auth.gog.com/token?client_id=46899977096215655&client_secret=" + std::string(gog::kClientSecret)));
    CHECK(has(f.log[0].url, "&grant_type=authorization_code&code=CODE9&redirect_uri=https%3A%2F%2Fembed.gog.com%2Fon_login_success%3Forigin%3Dclient"));
    CHECK_EQ(header(f.log[1], "Authorization"), "Bearer gat");
    CHECK(s.store == StoreKind::Gog);
    CHECK_EQ(s.accessToken, "gat");
    CHECK_EQ(s.refreshToken, "grt");
    CHECK_EQ(s.accountId, "4711");
    CHECK_EQ(s.displayName, "tester");
    CHECK(s.expiresAt == 3700);
    CHECK(gog::refresh_session(f.fn(), s, 200, err));
    CHECK(has(f.log.back().url, "grant_type=refresh_token&refresh_token=grt"));
    CHECK_EQ(s.accessToken, "gat2");
    CHECK_EQ(s.refreshToken, "grt2");
    CHECK_EQ(s.displayName, "tester");
    CHECK(!gog::exchange_auth_code(f.fn(), "!!", s, 0, err));

    // Paged account listing.
    Fake lib;
    lib.route = [](const HttpReq& r) -> HttpResp {
        CHECK_EQ(header(r, "Authorization"), "Bearer gat2");
        if (r.url == std::string(gog::kFilteredProductsUrl) + "?mediaType=1&page=1")
            return ok(R"({"page":1,"totalPages":2,"products":[
              {"id":3,"title":"banana Quest","image":"//images-1.gog-statics.com/b1","isGame":true,"worksOn":{"Windows":true,"Mac":false}},
              {"id":1,"title":"Apple Tale","image":"//images-1.gog-statics.com/a1_196.jpg","worksOn":{"Windows":true}},
              {"id":9,"title":"Movie","image":"//x/m","isGame":false,"worksOn":{"Windows":true}},
              {"id":8,"title":"Mac Only","image":"//x/n","isGame":true,"worksOn":{"Windows":false,"Mac":true}}]})");
        if (r.url == std::string(gog::kFilteredProductsUrl) + "?mediaType=1&page=2")
            return ok(R"({"page":2,"totalPages":2,"products":[
              {"id":2,"title":"Cherry","image":"//x/c","isGame":true},{"id":3,"title":"banana Quest","image":"//x/dup","isGame":true}]})");
        return fail(404, "{}");
    };
    StoreSession ls;
    ls.accessToken = "gat2";
    std::vector<StoreGame> games;
    CHECK(gog::fetch_library(lib.fn(), ls, games, err));
    CHECK(games.size() == 3);
    if (games.size() == 3) {
        CHECK_EQ(games[0].title, "Apple Tale");
        CHECK_EQ(games[0].id, "1");
        CHECK_EQ(games[0].coverUrl, "https://images-1.gog-statics.com/a1_196.jpg");
        CHECK_EQ(games[1].title, "banana Quest");
        CHECK_EQ(games[1].coverUrl, "https://images-1.gog-statics.com/b1.jpg");
        CHECK_EQ(games[2].title, "Cherry");
        CHECK(games[2].store == StoreKind::Gog);
    }

    // Fallback when the filtered listing fails.
    Fake fb;
    fb.route = [](const HttpReq& r) -> HttpResp {
        if (starts_with(r.url, gog::kFilteredProductsUrl)) return fail(500, "oops");
        if (r.url == gog::kOwnedUrl) return ok(R"({"owned":[11,22,33,44,55]})");
        if (r.url == std::string(gog::kProductsUrl) + "?ids=11,22,33,44,55")
            return ok(R"([{"id":22,"title":"Zed","images":{"logo2x":"//i/z_logo_2x","background":"//i/zbg"}},
                          {"id":11,"title":"Alef","images":{"logo":"//i/a_logo.jpg"}},
                          {"id":33,"title":"Mid","images":{"background":"//i/mbg.png"}},
                          {"id":44,"title":"Some DLC","game_type":"dlc","images":{"logo":"//i/d"}},
                          {"id":55,"title":"Mac Only","game_type":"Game","content_system_compatibility":{"windows":false,"osx":true},"images":{"logo":"//i/m"}}])");
        return fail(404, "{}");
    };
    CHECK(gog::fetch_library(fb.fn(), ls, games, err));
    CHECK(games.size() == 3);
    if (games.size() == 3) {
        CHECK_EQ(games[0].title, "Alef");
        CHECK_EQ(games[0].coverUrl, "https://i/a_logo.jpg");
        CHECK_EQ(games[1].title, "Mid");
        CHECK_EQ(games[1].coverUrl, "https://i/mbg.png");
        CHECK_EQ(games[2].coverUrl, "https://i/z_logo_2x.jpg");
        CHECK_EQ(games[2].heroUrl, "https://i/zbg.jpg");
    }
    // Invalid JSON on the filtered listing also falls back.
    Fake junk;
    junk.route = [&](const HttpReq& r) -> HttpResp {
        if (starts_with(r.url, gog::kFilteredProductsUrl)) return ok("<html>");
        return fb.route(r);
    };
    CHECK(gog::fetch_library(junk.fn(), ls, games, err) && games.size() == 3);
    Fake none;
    none.route = [](const HttpReq&) { return fail(500, ""); };
    CHECK(!gog::fetch_library(none.fn(), ls, games, err));
}

// ---- Amazon ----------------------------------------------------------------------------------------------------

static void test_amazon() {
    const std::string serial = "ABCDEF0123456789ABCDEF0123456789";
    auto ch = amazon::make_auth_challenge_from(serial, "verifier-123");
    CHECK_EQ(ch.clientId, "4142434445463031323334353637383941424344454630313233343536373839234132554d56484f58375550345637");
    CHECK_EQ(ch.codeChallenge, "Ds3NpaREu9I2EYq6l0l3ZkFyv_Gt5O4EpGD6cZlY0Kg");
    CHECK(starts_with(ch.loginUrl, "https://www.amazon.com/ap/signin?"));
    CHECK_EQ(query_param(ch.loginUrl, "openid.oa2.client_id"), "device:" + ch.clientId);
    CHECK_EQ(query_param(ch.loginUrl, "openid.oa2.code_challenge"), ch.codeChallenge);
    CHECK_EQ(query_param(ch.loginUrl, "openid.oa2.code_challenge_method"), "S256");
    CHECK_EQ(query_param(ch.loginUrl, "openid.oa2.scope"), "device_auth_access");
    CHECK_EQ(query_param(ch.loginUrl, "openid.oa2.response_type"), "code");
    CHECK_EQ(query_param(ch.loginUrl, "openid.ns.oa2"), "http://www.amazon.com/ap/ext/oauth/2");
    CHECK_EQ(query_param(ch.loginUrl, "openid.assoc_handle"), "amzn_sonic_games_launcher");
    CHECK_EQ(query_param(ch.loginUrl, "pageId"), "amzn_sonic_games_launcher");
    CHECK_EQ(query_param(ch.loginUrl, "marketPlaceId"), "ATVPDKIKX0DER");
    CHECK_EQ(query_param(ch.loginUrl, "openid.return_to"), "https://www.amazon.com");
    CHECK_EQ(query_param(ch.loginUrl, "openid.mode"), "checkid_setup");
    CHECK_EQ(query_param(ch.loginUrl, "openid.pape.max_auth_age"), "0");
    CHECK_EQ(amazon::hardware_hash(serial), "3A6926F607353577A7979FA9B6182999CA9105AA5C61A24A6DCB108C54D22E3E");

    auto rnd = amazon::make_auth_challenge();
    CHECK(rnd.deviceSerial.size() == 32);
    for (char c : rnd.deviceSerial) CHECK((c >= '0' && c <= '9') || (c >= 'A' && c <= 'F'));
    CHECK(rnd.codeVerifier.size() == 43);  // 32 bytes, unpadded base64url
    CHECK_EQ(rnd.clientId, hex_encode(rnd.deviceSerial + "#A2UMVHOX7UP4V7"));
    CHECK(rnd.codeChallenge == base64url_encode(sha256(reinterpret_cast<const uint8_t*>(rnd.codeVerifier.data()), rnd.codeVerifier.size()).data(), 32));
    CHECK(amazon::make_auth_challenge().deviceSerial != rnd.deviceSerial);

    CHECK_EQ(amazon::extract_auth_code("https://www.amazon.com/?openid.oa2.authorization_code=AbC123xyz&openid.ns=x"), "AbC123xyz");
    CHECK_EQ(amazon::extract_auth_code(" AbC123xyz \n"), "AbC123xyz");
    CHECK_EQ(amazon::extract_auth_code("https://www.amazon.com/?other=1"), "");

    Fake f;
    f.route = [&](const HttpReq& r) -> HttpResp {
        if (r.url == amazon::kRegisterUrl)
            return ok(R"({"response":{"success":{
              "tokens":{"bearer":{"access_token":"Atna|a1","refresh_token":"Atnr|r1","expires_in":"3600"},
                        "mac_dms":{"adp_token":"adp","device_private_key":"key"}},
              "extensions":{"customer_info":{"user_id":"amzn1.account.X","name":"Pat"}}}}})");
        if (r.url == amazon::kTokenUrl) return ok(R"({"access_token":"Atna|a2","expires_in":3600,"token_type":"bearer"})");
        if (r.url == amazon::kDeregisterUrl) return ok(R"({"response":{"success":{}}})");
        return fail(404, "{}");
    };
    StoreSession s;
    std::string err;
    CHECK(amazon::register_device(f.fn(), ch, "https://www.amazon.com/?openid.oa2.authorization_code=AUTHCODE", s, 1000, err));
    JsonVal body;
    CHECK(json_parse(f.log[0].body, body));
    CHECK_EQ(f.log[0].contentType, "application/json");
    CHECK_EQ(body.get("auth_data").get("client_id").as_str(), ch.clientId);
    CHECK_EQ(body.get("auth_data").get("authorization_code").as_str(), "AUTHCODE");
    CHECK_EQ(body.get("auth_data").get("code_verifier").as_str(), "verifier-123");
    CHECK_EQ(body.get("auth_data").get("code_algorithm").as_str(), "SHA-256");
    CHECK_EQ(body.get("auth_data").get("client_domain").as_str(), "DeviceLegacy");
    const JsonVal& rd = body.get("registration_data");
    CHECK_EQ(rd.get("domain").as_str(), "Device");
    CHECK_EQ(rd.get("device_type").as_str(), "A2UMVHOX7UP4V7");
    CHECK_EQ(rd.get("device_name").as_str(), "%FIRST_NAME%'s Xbox");
    CHECK_EQ(rd.get("device_serial").as_str(), serial);
    CHECK_EQ(rd.get("device_model").as_str(), "Xbox");
    CHECK_EQ(rd.get("app_name").as_str(), "AGSLauncher for Windows");
    CHECK_EQ(rd.get("app_version").as_str(), "3.0.9202.1");
    CHECK_EQ(rd.get("os_version").as_str(), "Windows 10");
    CHECK_EQ(rd.get("software_version").as_str(), "1");
    CHECK(body.get("requested_extensions").size() == 2);
    CHECK_EQ(body.get("requested_token_type").at(0).as_str(), "bearer");
    CHECK_EQ(body.get("requested_token_type").at(1).as_str(), "mac_dms");
    CHECK(s.store == StoreKind::Amazon);
    CHECK_EQ(s.accessToken, "Atna|a1");
    CHECK_EQ(s.refreshToken, "Atnr|r1");
    CHECK_EQ(s.accountId, "amzn1.account.X");
    CHECK_EQ(s.displayName, "Pat");
    CHECK(s.expiresAt == 4600);
    JsonVal extra;
    CHECK(json_parse(s.extraJson, extra));
    CHECK_EQ(extra.get("device_serial").as_str(), serial);
    CHECK_EQ(extra.get("client_id").as_str(), ch.clientId);
    CHECK(extra.get("adp_token").is_null());
    CHECK(extra.get("device_private_key").is_null());

    CHECK(amazon::refresh_session(f.fn(), s, 5000, err));
    const HttpReq& rr = f.log.back();
    CHECK_EQ(header(rr, "x-amzn-identity-auth-domain"), "api.amazon.com");
    JsonVal rb;
    CHECK(json_parse(rr.body, rb));
    CHECK_EQ(rb.get("source_token").as_str(), "Atnr|r1");
    CHECK_EQ(rb.get("source_token_type").as_str(), "refresh_token");
    CHECK_EQ(rb.get("requested_token_type").as_str(), "access_token");
    CHECK_EQ(rb.get("app_name").as_str(), "AGSLauncher for Windows");
    CHECK_EQ(rb.get("app_version").as_str(), "3.0.9202.1");
    CHECK_EQ(s.accessToken, "Atna|a2");
    CHECK_EQ(s.refreshToken, "Atnr|r1");  // not rotated
    CHECK(s.expiresAt == 8600);

    CHECK(amazon::deregister_device(f.fn(), s, err));
    CHECK_EQ(f.log.back().url, amazon::kDeregisterUrl);
    CHECK_EQ(header(f.log.back(), "Authorization"), "Bearer Atna|a2");
    CHECK_EQ(f.log.back().body, R"({"requested_extensions":["device_info","customer_info"]})");

    Fake bad;
    bad.route = [](const HttpReq&) { return ok(R"({"response":{"error":{"code":"InvalidValue","message":"bad code"}}})"); };
    StoreSession untouched;
    CHECK(!amazon::register_device(bad.fn(), ch, "AUTHCODE", untouched, 0, err) && has(err, "bad code"));
    CHECK(!untouched.valid());
    CHECK(!amazon::register_device(bad.fn(), ch, "###", untouched, 0, err));

    // Entitlements, two pages with a duplicate.
    int page = 0;
    Fake lib;
    lib.route = [&](const HttpReq& r) -> HttpResp {
        CHECK_EQ(r.url, amazon::kEntitlementsUrl);
        CHECK_EQ(header(r, "X-Amz-Target"), "com.amazon.animusdistributionservice.entitlement.AnimusEntitlementsService.GetEntitlements");
        CHECK_EQ(header(r, "x-amzn-token"), "Atna|a2");
        CHECK_EQ(header(r, "Content-Encoding"), "amz-1.0");
        CHECK_EQ(header(r, "User-Agent"), "com.amazon.agslauncher.win/3.0.9202.1");
        CHECK_EQ(r.contentType, "application/json");
        JsonVal b;
        CHECK(json_parse(r.body, b));
        CHECK_EQ(b.get("Operation").as_str(), "GetEntitlements");
        CHECK_EQ(b.get("clientId").as_str(), "Sonic");
        CHECK(b.get("syncPoint").is_null());
        CHECK(b.get("productIdFilter").is_null());
        CHECK(b.get("maxResults").as_i64() == 50);
        CHECK_EQ(b.get("keyId").as_str(), "d5dc8b8b-86c8-4fc4-ae93-18c0def5314d");
        CHECK_EQ(b.get("hardwareHash").as_str(), amazon::hardware_hash(serial));
        if (page++ == 0) {
            CHECK(b.get("nextToken").is_null());
            return ok(R"({"entitlements":[
              {"product":{"id":"amzn1.adg.product.2","title":"zebra Run","productDetail":{"iconUrl":"https://i/z.png","details":{"developer":"Zed Co","backgroundUrl1":"https://i/zbg.jpg","logoUrl":"https://i/zl.png"}}}},
              {"product":{"id":"amzn1.adg.product.1","title":"Alpha","productDetail":{"details":{"logoUrl":"https://i/al.png"}}}}],
              "nextToken":"NT/1"})");
        }
        CHECK_EQ(b.get("nextToken").as_str(), "NT/1");
        return ok(R"({"entitlements":[
          {"product":{"id":"amzn1.adg.product.2","title":"zebra Run dup"}},
          {"product":{"id":"amzn1.adg.product.3","title":"Mango","productDetail":{"iconUrl":"https://i/m.png"}}}],"nextToken":null})");
    };
    std::vector<StoreGame> games;
    CHECK(amazon::fetch_library(lib.fn(), s, games, err));
    CHECK(page == 2);
    CHECK(games.size() == 3);
    if (games.size() == 3) {
        CHECK_EQ(games[0].title, "Alpha");
        CHECK_EQ(games[0].coverUrl, "https://i/al.png");
        CHECK_EQ(games[1].title, "Mango");
        CHECK_EQ(games[2].title, "zebra Run");
        CHECK_EQ(games[2].id, "amzn1.adg.product.2");
        CHECK_EQ(games[2].developer, "Zed Co");
        CHECK_EQ(games[2].coverUrl, "https://i/z.png");
        CHECK_EQ(games[2].heroUrl, "https://i/zbg.jpg");
        CHECK(games[2].store == StoreKind::Amazon);
    }
    // Without extraJson the account id is hashed instead.
    StoreSession bare;
    bare.accessToken = "T";
    bare.accountId = "acct-only";
    std::string seen;
    Fake bareLib;
    bareLib.route = [&](const HttpReq& r) { JsonVal b; json_parse(r.body, b); seen = b.get("hardwareHash").as_str(); return ok(R"({"entitlements":[]})"); };
    CHECK(amazon::fetch_library(bareLib.fn(), bare, games, err) && games.empty());
    CHECK_EQ(seen, amazon::hardware_hash("acct-only"));
    Fake denied;
    denied.route = [](const HttpReq&) { return fail(401, "{}"); };
    CHECK(!amazon::fetch_library(denied.fn(), s, games, err));
}

// ---- pairing page ---------------------------------------------------------------------------------------------------

static void test_pair_helpers() {
    using namespace store::qrpair;
    CHECK_EQ(html_escape("<a href=\"x\">'&</a>"), "&lt;a href=&quot;x&quot;&gt;&#39;&amp;&lt;/a&gt;");
    std::string page = render_pair_page(StoreKind::Gog, "https://auth.gog.com/auth?a=1&b=\"2\"", "/pair/n", "try <again>");
    CHECK(has(page, "GOG Sign-In for Xbox"));
    CHECK(has(page, "href=\"https://auth.gog.com/auth?a=1&amp;b=&quot;2&quot;\" target=\"_blank\" rel=\"noopener\""));
    CHECK(has(page, "<form method=\"POST\" action=\"/pair/n\">"));
    CHECK(has(page, "<textarea name=\"code\""));
    CHECK(has(page, "Send to Xbox"));
    CHECK(has(page, "try &lt;again&gt;") && !has(page, "<again>"));
    CHECK(has(render_pair_page(StoreKind::Epic, "https://e", "/p"), "authorizationCode"));
    CHECK(has(render_pair_page(StoreKind::Amazon, "https://a", "/p"), "openid.oa2.authorization_code"));
    CHECK(!has(render_pair_page(StoreKind::Epic, "javascript:alert(1)", "/p"), "javascript:"));
    CHECK(has(render_done_page(StoreKind::Epic, true, "Received <3"), "Received &lt;3"));
    CHECK(has(render_done_page(StoreKind::Epic, false, "x"), "class=\"bad\""));

    ParsedHttpRequest r;
    CHECK(parse_http_request("GET /pair/x HTTP/1.1\r\nHost: h\r\n\r\n", r));
    CHECK(r.method == "GET" && r.path == "/pair/x" && r.body.empty());
    CHECK(parse_http_request("POST /p HTTP/1.1\r\ncontent-LENGTH: 5\r\n\r\ncode=Xtrailing", r));
    CHECK(r.method == "POST" && r.body == "code=");
    CHECK(!parse_http_request("POST /p HTTP/1.1\r\nContent-Length: 10\r\n\r\nshort", r));   // body incomplete
    CHECK(!parse_http_request("GET /p HTTP/1.1\r\nHost: h\r\n", r));                       // headers incomplete
    CHECK(!parse_http_request("garbage\r\n\r\n", r));
    CHECK(!parse_http_request("POST /p HTTP/1.1\r\nContent-Length: abc\r\n\r\n", r));
    CHECK(!parse_http_request("POST /p HTTP/1.1\r\nContent-Length: 20000\r\n\r\n" + std::string(20000, 'a'), r));
    CHECK(!parse_http_request("GET /p HTTP/1.1\r\nX: " + std::string(40000, 'a') + "\r\n\r\n", r));

    CHECK_EQ(extract_form_field("a=1&code=https%3A%2F%2Fx%2F%3Fcode%3Dab%2Bc+d&z=", "code"), "https://x/?code=ab+c d");
    CHECK_EQ(extract_form_field("a=1&code=", "code"), "");
    CHECK_EQ(extract_form_field("a=1", "code"), "");
    CHECK_EQ(extract_form_field("code=x?y#z", "code"), "x?y#z");
}

static std::string http_exchange(uint16_t port, const std::string& request, size_t splitAt = 0) {
    int s = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(port);
    inet_pton(AF_INET, "127.0.0.1", &a.sin_addr);
    if (connect(s, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0) { close(s); return "CONNECT-FAILED"; }
    timeval tv{3, 0};
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    if (splitAt > 0 && splitAt < request.size()) {
        send(s, request.data(), splitAt, 0);
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        send(s, request.data() + splitAt, request.size() - splitAt, 0);
    } else {
        send(s, request.data(), request.size(), 0);
    }
    std::string out;
    char buf[4096];
    for (ssize_t n; (n = recv(s, buf, sizeof buf, 0)) > 0;) out.append(buf, size_t(n));
    close(s);
    return out;
}
static std::string req_get(const std::string& path) { return "GET " + path + " HTTP/1.1\r\nHost: x\r\n\r\n"; }
static std::string req_post(const std::string& path, const std::string& body) {
    return "POST " + path + " HTTP/1.1\r\nHost: x\r\nContent-Type: application/x-www-form-urlencoded\r\nContent-Length: " +
           std::to_string(body.size()) + "\r\n\r\n" + body;
}

static void test_pair_server() {
    using namespace store::qrpair;
    PairingServer srv;
    std::string url, err, code;
    CHECK(srv.start(StoreKind::Gog, gog::login_url(), url, err, true));
    CHECK(srv.nonce().size() == 32);
    CHECK_EQ(url, "http://127.0.0.1:" + std::to_string(srv.port()) + "/pair/" + srv.nonce());
    CHECK_EQ(srv.pair_url(), url);
    CHECK(srv.port() != 0);
    const std::string path = "/pair/" + srv.nonce();
    PairingServer second;
    std::string url2;
    CHECK(second.start(StoreKind::Epic, "https://e", url2, err, true) && second.nonce() != srv.nonce() && second.port() != srv.port());
    second.stop();

    std::string r = http_exchange(srv.port(), req_get("/pair/wrong-nonce"));
    CHECK(starts_with(r, "HTTP/1.1 404"));
    CHECK(starts_with(http_exchange(srv.port(), req_get("/")), "HTTP/1.1 404"));
    CHECK(starts_with(http_exchange(srv.port(), req_post("/pair/wrong", "code=x")), "HTTP/1.1 404"));
    CHECK(!srv.take_code(code));

    r = http_exchange(srv.port(), req_get(path));
    CHECK(starts_with(r, "HTTP/1.1 200"));
    CHECK(has(r, "Cache-Control: no-store"));
    CHECK(has(r, "https://auth.gog.com/auth?client_id=46899977096215655"));
    CHECK(has(r, "<form method=\"POST\" action=\"" + path + "\">"));

    r = http_exchange(srv.port(), req_post(path, "code="));
    CHECK(starts_with(r, "HTTP/1.1 400"));
    CHECK(starts_with(http_exchange(srv.port(), req_post(path, "other=1")), "HTTP/1.1 400"));
    CHECK(starts_with(http_exchange(srv.port(), "PUT " + path + " HTTP/1.1\r\n\r\n"), "HTTP/1.1 405"));
    CHECK(starts_with(http_exchange(srv.port(), "nonsense\r\n\r\n"), "HTTP/1.1 400"));
    CHECK(!srv.take_code(code));

    const std::string redirect = "https://embed.gog.com/on_login_success?origin=client&code=Ab-1_2";
    // Headers and body arrive in separate segments (exercises the NeedMore read loop).
    const std::string splitReq = req_post(path, "code=" + url_encode(redirect));
    r = http_exchange(srv.port(), splitReq, splitReq.find("\r\n\r\n") + 4);
    CHECK(starts_with(r, "HTTP/1.1 200"));
    CHECK(has(r, "Received! Check your Xbox."));
    CHECK(srv.take_code(code));
    CHECK_EQ(code, redirect);
    CHECK(!srv.take_code(code));

    // A second submission is acknowledged but cannot replace the first.
    r = http_exchange(srv.port(), req_post(path, "code=later"));
    CHECK(starts_with(r, "HTTP/1.1 200") && has(r, "Already received"));
    CHECK(!srv.take_code(code));

    // A stalled client must not keep stop() from returning promptly.
    int stall = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(srv.port());
    inet_pton(AF_INET, "127.0.0.1", &a.sin_addr);
    CHECK(connect(stall, reinterpret_cast<sockaddr*>(&a), sizeof a) == 0);
    send(stall, "GET /pa", 7, 0);
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    auto t0 = std::chrono::steady_clock::now();
    srv.stop();
    long ms = (long)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    close(stall);
    CHECK(ms < 400);
    srv.stop();  // idempotent
    CHECK_EQ(http_exchange(srv.port(), req_get(path)), "CONNECT-FAILED");

    // Destructor stops a running server too.
    {
        PairingServer tmp;
        CHECK(tmp.start(StoreKind::Amazon, "https://a", url, err, true));
    }
}

int main() {
    test_http_helpers();
    test_json();
    test_session_json();
    test_epic_device_flow();
    test_epic_auth_code();
    test_epic_library();
    test_gog();
    test_amazon();
    test_pair_helpers();
    test_pair_server();
    if (g_fail) { std::printf("MULTI-STORE FAIL: %d check(s)\n", g_fail); return 1; }
    std::printf("MULTI-STORE PASS\n");
    return 0;
}
