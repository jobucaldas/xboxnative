// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Epic Games Store client (Legendary protocol): device-code sign-in for QR
// pairing, an auth-code fallback, token refresh, and owned-library listing.
// Transport is injected (store::HttpFn); this header does no I/O of its own.
#include "store_http.h"
#include <map>
#include <set>

namespace store::epic {

constexpr const char* kLauncherClientId = "34a02cf8f4414e29b15921876da36f9a";
constexpr const char* kLauncherClientSecret = "daafbccc737745039dffe53d94fc76cf";
constexpr const char* kDeviceClientId = "98f7e42c2e3a4f86a74eb43fbb41ed39";
constexpr const char* kDeviceClientSecret = "0a2449a2-001a-451e-afec-3e812901c4d7";
constexpr const char* kUserAgent = "UELauncher/11.0.1-14907503+++Portal+Release-Live Windows/10.0.19041.1.256.64bit";

constexpr const char* kOauthToken = "https://account-public-service-prod03.ol.epicgames.com/account/api/oauth/token";
constexpr const char* kDeviceAuthorization = "https://account-public-service-prod03.ol.epicgames.com/account/api/oauth/deviceAuthorization";
constexpr const char* kExchange = "https://account-public-service-prod03.ol.epicgames.com/account/api/oauth/exchange";
constexpr const char* kAssets = "https://launcher-public-service-prod06.ol.epicgames.com/launcher/api/public/assets/Windows?label=Live";
constexpr const char* kLibrary = "https://library-service.live.use1a.on.epicgames.com/library/api/public/items?includeMetadata=true";
constexpr const char* kCatalogBulkPrefix = "https://catalog-public-service-prod06.ol.epicgames.com/catalog/api/shared/namespace/";

constexpr int kMaxLibraryPages = 50;
constexpr size_t kCatalogChunk = 50;

inline std::string basic_auth(std::string_view id, std::string_view secret) {
    return "Basic " + base64_encode(std::string(id) + ":" + std::string(secret));
}
inline std::string launcher_basic() { return basic_auth(kLauncherClientId, kLauncherClientSecret); }
inline std::string device_basic() { return basic_auth(kDeviceClientId, kDeviceClientSecret); }

namespace detail {
inline HttpReq post_form(const std::string& url, const std::string& auth, const std::string& body) {
    HttpReq r;
    r.method = "POST";
    r.url = url;
    r.headers = {{"Authorization", auth}, {"User-Agent", kUserAgent}};
    r.body = body;
    r.contentType = "application/x-www-form-urlencoded";
    return r;
}
inline HttpReq get_bearer(const std::string& url, const std::string& token) {
    HttpReq r;
    r.method = "GET";
    r.url = url;
    r.headers = {{"Authorization", "Bearer " + token}, {"User-Agent", kUserAgent}};
    return r;
}

// Fills a launcher session from an oauth token response.  Existing
// accountId/displayName are kept when the response omits them.
inline bool apply_token(const JsonVal& j, StoreSession& s, int64_t now) {
    std::string at = j.get("access_token").as_str();
    if (at.empty()) return false;
    s.store = StoreKind::Epic;
    s.accessToken = at;
    std::string rt = j.get("refresh_token").as_str();
    if (!rt.empty()) s.refreshToken = rt;
    std::string acct = j.get("account_id").as_str();
    if (!acct.empty()) s.accountId = acct;
    std::string name = j.get("displayName").as_str();
    if (!name.empty()) s.displayName = name;
    s.expiresAt = now + j.get("expires_in").as_i64(0);
    return true;
}

inline std::string error_code(const HttpResp& r) {
    JsonVal j;
    if (json_parse(r.body, j) && j.is_obj()) return j.get("errorCode").as_str(j.get("error").as_str());
    return {};
}
}  // namespace detail

// ---- device-code sign-in (QR) -----------------------------------------------------

struct DeviceAuth {
    std::string deviceCode;
    std::string userCode;
    std::string verificationUri;
    std::string verificationUriComplete;
    int intervalSec = 10;
    int expiresInSec = 600;
};

inline bool start_device_auth(const HttpFn& http, DeviceAuth& out, std::string& err) {
    HttpResp t = http(detail::post_form(kOauthToken, device_basic(), "grant_type=client_credentials"));
    JsonVal tj;
    if (!http_ok(t) || !json_parse(t.body, tj) || tj.get("access_token").as_str().empty()) {
        err = describe_http_error("epic client token", t);
        return false;
    }
    HttpResp d = http(detail::post_form(kDeviceAuthorization, "Bearer " + tj.get("access_token").as_str(), "prompt=login"));
    JsonVal dj;
    if (!http_ok(d) || !json_parse(d.body, dj) || dj.get("device_code").as_str().empty()) {
        err = describe_http_error("epic device authorization", d);
        return false;
    }
    DeviceAuth da;
    da.deviceCode = dj.get("device_code").as_str();
    da.userCode = dj.get("user_code").as_str();
    da.verificationUri = dj.get("verification_uri").as_str();
    da.verificationUriComplete = dj.get("verification_uri_complete").as_str();
    if (dj.get("interval").as_i64() > 0) da.intervalSec = static_cast<int>(std::min<int64_t>(dj.get("interval").as_i64(), 300));
    if (dj.get("expires_in").as_i64() > 0) da.expiresInSec = static_cast<int>(std::min<int64_t>(dj.get("expires_in").as_i64(), 86400));
    if (da.verificationUriComplete.empty() && !da.verificationUri.empty())
        da.verificationUriComplete = da.verificationUri + "?userCode=" + url_encode(da.userCode);
    out = std::move(da);
    return true;
}

enum class PollState { Pending, Authorized, Expired, Error };

// Exchanges a bearer token for a launcherAppClient2 session via an exchange code.
inline bool exchange_for_launcher(const HttpFn& http, const std::string& userAccessToken, StoreSession& out,
                                  int64_t now, std::string& err) {
    HttpResp x = http(detail::get_bearer(kExchange, userAccessToken));
    JsonVal xj;
    if (!http_ok(x) || !json_parse(x.body, xj) || xj.get("code").as_str().empty()) {
        err = describe_http_error("epic exchange code", x);
        return false;
    }
    HttpResp t = http(detail::post_form(kOauthToken, launcher_basic(),
                                        "grant_type=exchange_code&exchange_code=" + url_encode(xj.get("code").as_str()) +
                                            "&token_type=eg1"));
    JsonVal tj;
    StoreSession s;
    if (!http_ok(t) || !json_parse(t.body, tj) || !detail::apply_token(tj, s, now)) {
        err = describe_http_error("epic launcher token", t);
        return false;
    }
    out = std::move(s);
    return true;
}

inline PollState poll_device_auth(const HttpFn& http, const DeviceAuth& da, StoreSession& out, int64_t nowEpoch,
                                  std::string& err) {
    HttpResp t = http(detail::post_form(kOauthToken, device_basic(),
                                        "grant_type=device_code&device_code=" + url_encode(da.deviceCode)));
    if (t.status == 0) { err = describe_http_error("epic device poll", t); return PollState::Error; }
    if (!http_ok(t)) {
        std::string code = ascii_lower(detail::error_code(t));
        if (code.find("authorization_pending") != std::string::npos || code.find("slow_down") != std::string::npos)
            return PollState::Pending;
        if (code.find("not_found") != std::string::npos || code.find("expired") != std::string::npos ||
            code.find("access_denied") != std::string::npos || code.find("invalid_grant") != std::string::npos ||
            code.find("invalid_code") != std::string::npos ||
            code.find("denied") != std::string::npos) {
            err = describe_http_error("epic device code", t);
            return PollState::Expired;
        }
        err = describe_http_error("epic device poll", t);
        return PollState::Error;
    }
    JsonVal tj;
    if (!json_parse(t.body, tj) || tj.get("access_token").as_str().empty()) {
        err = "epic device poll: unreadable token response";
        return PollState::Error;
    }
    StoreSession s;
    if (!exchange_for_launcher(http, tj.get("access_token").as_str(), s, nowEpoch, err)) return PollState::Error;
    if (s.accountId.empty()) s.accountId = tj.get("account_id").as_str();
    if (s.displayName.empty()) s.displayName = tj.get("displayName").as_str();
    out = std::move(s);
    return PollState::Authorized;
}

// ---- auth-code fallback --------------------------------------------------------------

inline std::string auth_code_login_url() {
    return "https://www.epicgames.com/id/login?redirectUrl=https%3A%2F%2Fwww.epicgames.com%2Fid%2Fapi%2Fredirect"
           "%3FclientId%3D34a02cf8f4414e29b15921876da36f9a%26responseType%3Dcode";
}

// Accepts a bare code, the JSON Epic's redirect page shows, or a URL carrying
// code= / authorizationCode=.  Returns "" when nothing code-shaped is found.
inline std::string extract_auth_code(std::string_view input) {
    std::string_view t = trim_input(input);
    if (t.empty()) return {};
    JsonVal j;
    if (t.front() == '{' && json_parse(t, j) && j.is_obj()) {
        std::string c = j.get("authorizationCode").as_str();
        return c == "null" ? std::string() : c;
    }
    // Loose JSON snippet, e.g. `"authorizationCode":"abc..."` without braces.
    size_t k = t.find("authorizationCode");
    if (k != std::string_view::npos && t.find('=') == std::string_view::npos) {
        size_t colon = t.find(':', k);
        if (colon != std::string_view::npos) {
            std::string_view v = trim_input(t.substr(colon + 1));
            size_t e = 0;
            while (e < v.size() && is_alnum(v[e])) ++e;
            return std::string(v.substr(0, e));
        }
    }
    if (t.find('=') != std::string_view::npos || t.find('?') != std::string_view::npos) {
        std::string c = query_param(t, "authorizationCode");
        if (c.empty()) c = query_param(t, "code");
        return std::string(trim_input(c));
    }
    for (char c : t) if (!is_alnum(c)) return {};
    return std::string(t);
}

inline bool exchange_auth_code(const HttpFn& http, std::string_view rawInput, StoreSession& out, int64_t nowEpoch,
                               std::string& err) {
    std::string code = extract_auth_code(rawInput);
    if (code.empty()) { err = "epic: no authorization code found in the pasted text"; return false; }
    HttpResp t = http(detail::post_form(kOauthToken, launcher_basic(),
                                        "grant_type=authorization_code&code=" + url_encode(code) + "&token_type=eg1"));
    JsonVal tj;
    StoreSession s;
    if (!http_ok(t) || !json_parse(t.body, tj) || !detail::apply_token(tj, s, nowEpoch)) {
        err = describe_http_error("epic auth code", t);
        return false;
    }
    out = std::move(s);
    return true;
}

inline bool refresh_session(const HttpFn& http, StoreSession& session, int64_t nowEpoch, std::string& err) {
    if (session.refreshToken.empty()) { err = "epic: no refresh token"; return false; }
    HttpResp t = http(detail::post_form(kOauthToken, launcher_basic(),
                                        "grant_type=refresh_token&refresh_token=" + url_encode(session.refreshToken) +
                                            "&token_type=eg1"));
    JsonVal tj;
    StoreSession s = session;
    if (!http_ok(t) || !json_parse(t.body, tj) || !detail::apply_token(tj, s, nowEpoch)) {
        err = describe_http_error("epic refresh", t);
        return false;
    }
    session = std::move(s);
    return true;
}

// ---- library --------------------------------------------------------------------------

namespace detail {
struct Asset { std::string appName, buildVersion; };

inline bool has_category(const JsonVal& item, std::string_view path) {
    const JsonVal& cats = item.get("categories");
    for (size_t i = 0; i < cats.size(); ++i)
        if (cats.at(i).get("path").as_str() == path) return true;
    return false;
}

inline std::string pick_image(const JsonVal& keyImages, std::initializer_list<const char*> prefs, bool anyFallback) {
    for (const char* want : prefs)
        for (size_t i = 0; i < keyImages.size(); ++i)
            if (keyImages.at(i).get("type").as_str() == want && !keyImages.at(i).get("url").as_str().empty())
                return keyImages.at(i).get("url").as_str();
    if (anyFallback)
        for (size_t i = 0; i < keyImages.size(); ++i)
            if (!keyImages.at(i).get("url").as_str().empty()) return keyImages.at(i).get("url").as_str();
    return {};
}

inline std::string developer_of(const JsonVal& item) {
    std::string d = item.get("developer").as_str();
    if (d.empty()) d = item.get("developerDisplayName").as_str();
    return d;
}
}  // namespace detail

inline bool fetch_library(const HttpFn& http, const StoreSession& session, std::vector<StoreGame>& out,
                          std::string& err) {
    if (session.accessToken.empty()) { err = "epic: not signed in"; return false; }

    // 1. Windows assets: (namespace, catalogItemId) -> appName/build.
    HttpResp a = http(detail::get_bearer(kAssets, session.accessToken));
    JsonVal aj;
    if (!http_ok(a) || !json_parse(a.body, aj) || !aj.is_arr()) { err = describe_http_error("epic assets", a); return false; }
    std::map<std::pair<std::string, std::string>, detail::Asset> assets;
    for (size_t i = 0; i < aj.size(); ++i) {
        const JsonVal& e = aj.at(i);
        std::string ns = e.get("namespace").as_str(), cid = e.get("catalogItemId").as_str();
        if (ns.empty() || cid.empty()) continue;
        assets[{ns, cid}] = {e.get("appName").as_str(), e.get("buildVersion").as_str()};
    }

    // 2. Owned library items, paged by cursor.
    struct Owned { std::string appName, cid, ns; };
    std::vector<Owned> owned;
    std::set<std::pair<std::string, std::string>> seenOwned;
    std::string cursor;
    for (int page = 0; page < kMaxLibraryPages; ++page) {
        std::string url = kLibrary;
        if (!cursor.empty()) url += "&cursor=" + url_encode(cursor);
        HttpResp l = http(detail::get_bearer(url, session.accessToken));
        JsonVal lj;
        if (!http_ok(l) || !json_parse(l.body, lj) || !lj.is_obj()) { err = describe_http_error("epic library", l); return false; }
        const JsonVal& recs = lj.get("records");
        for (size_t i = 0; i < recs.size(); ++i) {
            const JsonVal& r = recs.at(i);
            std::string ns = r.get("namespace").as_str(), cid = r.get("catalogItemId").as_str();
            if (ns.empty() || cid.empty() || ns == "ue") continue;
            auto it = assets.find({ns, cid});
            if (it == assets.end()) continue;  // not a Windows build
            std::string app = r.get("appName").as_str(it->second.appName);
            if (app.empty() || !seenOwned.insert({ns, cid}).second) continue;
            owned.push_back({app, cid, ns});
        }
        std::string next = lj.get("responseMetadata").get("nextCursor").as_str();
        if (next.empty() || next == cursor) break;
        cursor = next;
    }

    // 3. Catalog metadata, per namespace in chunks.
    std::map<std::string, std::vector<const Owned*>> byNs;
    for (const auto& o : owned) byNs[o.ns].push_back(&o);
    std::vector<StoreGame> games;
    for (const auto& [ns, items] : byNs) {
        for (size_t at = 0; at < items.size(); at += kCatalogChunk) {
            size_t n = std::min(kCatalogChunk, items.size() - at);
            std::string url = std::string(kCatalogBulkPrefix) + url_encode(ns) + "/bulk/items?";
            for (size_t k = 0; k < n; ++k) url += "id=" + url_encode(items[at + k]->cid) + "&";
            url += "includeMainGameDetails=true&country=US&locale=en";
            HttpResp c = http(detail::get_bearer(url, session.accessToken));
            JsonVal cj;
            if (!http_ok(c) || !json_parse(c.body, cj) || !cj.is_obj()) { err = describe_http_error("epic catalog", c); return false; }
            for (size_t k = 0; k < n; ++k) {
                const Owned& o = *items[at + k];
                const JsonVal& item = cj.get(o.cid);
                if (!item.is_obj()) continue;
                // 4. Drop DLC, add-ons and engine content.
                if (item.get("mainGameItem").is_obj()) continue;
                bool game = detail::has_category(item, "games");
                if (!game && (detail::has_category(item, "addons") || detail::has_category(item, "engines") ||
                              detail::has_category(item, "plugins")))
                    continue;
                StoreGame g;
                g.store = StoreKind::Epic;
                g.id = o.appName;
                g.catalogId = o.cid;
                g.ns = o.ns;
                g.title = item.get("title").as_str(o.appName);
                g.developer = detail::developer_of(item);
                const JsonVal& imgs = item.get("keyImages");
                g.coverUrl = detail::pick_image(imgs, {"DieselGameBoxTall", "OfferImageTall", "DieselGameBox",
                                                       "DieselStoreFrontTall", "Thumbnail"}, true);
                g.heroUrl = detail::pick_image(imgs, {"DieselGameBoxWide", "OfferImageWide", "DieselStoreFrontWide"}, false);
                g.version = assets[{o.ns, o.cid}].buildVersion;
                games.push_back(std::move(g));
            }
        }
    }
    finish_games(games);
    out = std::move(games);
    return true;
}

}  // namespace store::epic
