// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// GOG client (gogdl/Heroic protocol): authorization-code sign-in, token
// refresh, and owned-library listing.  Transport is injected (store::HttpFn).
// GOG's OAuth client has no PKCE, so the LAN pairing page (store_qr_pair.h)
// carries the pasted login URL/code over the local network in plain HTTP.
#include "store_http.h"

namespace store::gog {

constexpr const char* kClientId = "46899977096215655";
constexpr const char* kClientSecret = "9d85c43b1482497dbbce61f6e4aa173a433796eeae2ca8c5f6129f2dc4de46d9";
constexpr const char* kRedirectUri = "https://embed.gog.com/on_login_success?origin=client";

constexpr const char* kTokenUrl = "https://auth.gog.com/token";
constexpr const char* kUserDataUrl = "https://embed.gog.com/userData.json";
constexpr const char* kFilteredProductsUrl = "https://embed.gog.com/account/getFilteredProducts";
constexpr const char* kOwnedUrl = "https://embed.gog.com/user/data/games";
constexpr const char* kProductsUrl = "https://api.gog.com/products";

constexpr int kMaxLibraryPages = 100;
constexpr size_t kProductsChunk = 50;

inline std::string login_url() {
    return "https://auth.gog.com/auth?client_id=46899977096215655&redirect_uri="
           "https%3A%2F%2Fembed.gog.com%2Fon_login_success%3Forigin%3Dclient&response_type=code&layout=galaxy";
}

// Accepts the pasted redirect URL (…on_login_success?origin=client&code=…) or a
// bare code.  Returns "" when nothing code-shaped is found.
inline std::string extract_auth_code(std::string_view input) {
    std::string_view t = trim_input(input);
    if (t.empty()) return {};
    if (t.find('=') != std::string_view::npos || t.find('?') != std::string_view::npos)
        return std::string(trim_input(query_param(t, "code")));
    for (char c : t) if (!is_alnum(c) && c != '-' && c != '_') return {};
    return std::string(t);
}

namespace detail {
inline HttpReq get(const std::string& url, const std::string& bearer = {}) {
    HttpReq r;
    r.method = "GET";
    r.url = url;
    if (!bearer.empty()) r.headers.emplace_back("Authorization", "Bearer " + bearer);
    return r;
}

inline std::string token_url(const std::string& grantQuery) {
    return std::string(kTokenUrl) + "?client_id=" + kClientId + "&client_secret=" + kClientSecret + "&" + grantQuery;
}

inline bool apply_token(const JsonVal& j, StoreSession& s, int64_t now) {
    std::string at = j.get("access_token").as_str();
    if (at.empty()) return false;
    s.store = StoreKind::Gog;
    s.accessToken = at;
    std::string rt = j.get("refresh_token").as_str();
    if (!rt.empty()) s.refreshToken = rt;
    std::string uid = j.get("user_id").as_str();
    if (!uid.empty()) s.accountId = uid;
    s.expiresAt = now + j.get("expires_in").as_i64(0);
    return true;
}
}  // namespace detail

inline bool fetch_user_profile(const HttpFn& http, StoreSession& session, std::string& err) {
    HttpResp r = http(detail::get(kUserDataUrl, session.accessToken));
    JsonVal j;
    if (!http_ok(r) || !json_parse(r.body, j) || !j.is_obj()) { err = describe_http_error("gog profile", r); return false; }
    std::string name = j.get("username").as_str();
    if (!name.empty()) session.displayName = name;
    if (session.accountId.empty()) session.accountId = j.get("userId").as_str();
    return true;
}

inline bool exchange_auth_code(const HttpFn& http, std::string_view rawInput, StoreSession& out, int64_t nowEpoch,
                               std::string& err) {
    std::string code = extract_auth_code(rawInput);
    if (code.empty()) { err = "gog: no authorization code found in the pasted text"; return false; }
    HttpResp r = http(detail::get(detail::token_url("grant_type=authorization_code&code=" + url_encode(code) +
                                                    "&redirect_uri=" + url_encode(kRedirectUri))));
    JsonVal j;
    StoreSession s;
    if (!http_ok(r) || !json_parse(r.body, j) || !detail::apply_token(j, s, nowEpoch)) {
        err = describe_http_error("gog auth code", r);
        return false;
    }
    std::string ignored;
    fetch_user_profile(http, s, ignored);  // display name is cosmetic; sign-in already succeeded
    out = std::move(s);
    return true;
}

inline bool refresh_session(const HttpFn& http, StoreSession& session, int64_t nowEpoch, std::string& err) {
    if (session.refreshToken.empty()) { err = "gog: no refresh token"; return false; }
    HttpResp r = http(detail::get(detail::token_url("grant_type=refresh_token&refresh_token=" + url_encode(session.refreshToken))));
    JsonVal j;
    StoreSession s = session;
    if (!http_ok(r) || !json_parse(r.body, j) || !detail::apply_token(j, s, nowEpoch)) {
        err = describe_http_error("gog refresh", r);
        return false;
    }
    session = std::move(s);
    return true;
}

// GOG image URLs are protocol-relative and often extensionless.  Existing
// .jpg/.png/.webp extensions are kept; otherwise a size suffix is appended.
inline std::string normalize_image_url(std::string_view img, bool vertical = false) {
    std::string u(trim_ws(img));
    if (u.empty()) return {};
    if (starts_with(u, "//")) u = "https:" + u;
    else if (starts_with(u, "http://")) u = "https://" + u.substr(7);
    size_t slash = u.find_last_of('/');
    std::string leaf = ascii_lower(u.substr(slash == std::string::npos ? 0 : slash + 1));
    for (const char* ext : {".jpg", ".jpeg", ".png", ".webp"}) {
        size_t n = std::strlen(ext);
        if (leaf.size() >= n && leaf.compare(leaf.size() - n, n, ext) == 0) return u;
    }
    return u + (vertical ? "_glx_vertical_cover.jpg" : ".jpg");
}

namespace detail {
inline bool filtered_products(const HttpFn& http, const std::string& token, std::vector<StoreGame>& games) {
    int64_t totalPages = 1;
    for (int page = 1; page <= totalPages && page <= kMaxLibraryPages; ++page) {
        HttpResp r = http(get(std::string(kFilteredProductsUrl) + "?mediaType=1&page=" + std::to_string(page), token));
        JsonVal j;
        if (!http_ok(r) || !json_parse(r.body, j) || !j.is_obj() || !j.get("products").is_arr()) return false;
        totalPages = j.get("totalPages").as_i64(1);
        const JsonVal& prods = j.get("products");
        for (size_t i = 0; i < prods.size(); ++i) {
            const JsonVal& p = prods.at(i);
            if (!p.get("isGame").is_null() && !p.get("isGame").as_bool()) continue;
            const JsonVal& works = p.get("worksOn");
            if (works.is_obj() && !works.get("Windows").as_bool()) continue;
            StoreGame g;
            g.store = StoreKind::Gog;
            g.id = p.get("id").as_str();
            g.title = p.get("title").as_str();
            if (g.id.empty() || g.title.empty()) continue;
            g.coverUrl = normalize_image_url(p.get("image").as_str(), /*vertical=*/false);
            games.push_back(std::move(g));
        }
    }
    return true;
}

inline bool owned_fallback(const HttpFn& http, const std::string& token, std::vector<StoreGame>& games,
                           std::string& err) {
    HttpResp o = http(get(kOwnedUrl, token));
    JsonVal oj;
    if (!http_ok(o) || !json_parse(o.body, oj) || !oj.get("owned").is_arr()) { err = describe_http_error("gog owned games", o); return false; }
    std::vector<std::string> ids;
    for (size_t i = 0; i < oj.get("owned").size(); ++i) {
        std::string id = oj.get("owned").at(i).as_str();
        if (!id.empty()) ids.push_back(id);
    }
    for (size_t at = 0; at < ids.size(); at += kProductsChunk) {
        size_t n = std::min(kProductsChunk, ids.size() - at);
        std::string csv;
        for (size_t k = 0; k < n; ++k) csv += (k ? "," : "") + ids[at + k];
        HttpResp r = http(get(std::string(kProductsUrl) + "?ids=" + csv, token));
        JsonVal j;
        if (!http_ok(r) || !json_parse(r.body, j) || !j.is_arr()) { err = describe_http_error("gog products", r); return false; }
        for (size_t i = 0; i < j.size(); ++i) {
            const JsonVal& p = j.at(i);
            std::string type = ascii_lower(p.get("game_type").as_str());
            if (!type.empty() && type != "game") continue;
            const JsonVal& compat = p.get("content_system_compatibility");
            if (compat.is_obj() && !compat.get("windows").is_null() && !compat.get("windows").as_bool()) continue;
            StoreGame g;
            g.store = StoreKind::Gog;
            g.id = p.get("id").as_str();
            g.title = p.get("title").as_str();
            if (g.id.empty() || g.title.empty()) continue;
            const JsonVal& im = p.get("images");
            for (const char* key : {"logo2x", "logo", "background"}) {
                g.coverUrl = normalize_image_url(im.get(key).as_str());
                if (!g.coverUrl.empty()) break;
            }
            g.heroUrl = normalize_image_url(im.get("background").as_str());
            games.push_back(std::move(g));
        }
    }
    return true;
}
}  // namespace detail

inline bool fetch_library(const HttpFn& http, const StoreSession& session, std::vector<StoreGame>& out,
                          std::string& err) {
    if (session.accessToken.empty()) { err = "gog: not signed in"; return false; }
    std::vector<StoreGame> games;
    if (!detail::filtered_products(http, session.accessToken, games)) {
        games.clear();
        if (!detail::owned_fallback(http, session.accessToken, games, err)) return false;
    }
    finish_games(games);
    out = std::move(games);
    return true;
}

}  // namespace store::gog
