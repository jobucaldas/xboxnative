// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Amazon Games client (nile/Heroic protocol): PKCE device registration,
// token refresh, deregistration and entitlement listing.  Transport is
// injected (store::HttpFn); this header does no I/O of its own.
#include "store_http.h"

namespace store::amazon {

constexpr const char* kDeviceType = "A2UMVHOX7UP4V7";
constexpr const char* kMarketplaceId = "ATVPDKIKX0DER";
constexpr const char* kAssocHandle = "amzn_sonic_games_launcher";
constexpr const char* kKeyId = "d5dc8b8b-86c8-4fc4-ae93-18c0def5314d";
constexpr const char* kUserAgent = "com.amazon.agslauncher.win/3.0.9202.1";
constexpr const char* kAppVersion = "3.0.9202.1";
constexpr const char* kAppName = "AGSLauncher for Windows";

constexpr const char* kRegisterUrl = "https://api.amazon.com/auth/register";
constexpr const char* kTokenUrl = "https://api.amazon.com/auth/token";
constexpr const char* kDeregisterUrl = "https://api.amazon.com/auth/deregister";
constexpr const char* kEntitlementsUrl = "https://gaming.amazon.com/api/distribution/entitlements";
constexpr const char* kEntitlementsTarget =
    "com.amazon.animusdistributionservice.entitlement.AnimusEntitlementsService.GetEntitlements";

constexpr int kMaxLibraryPages = 50;

struct AuthChallenge {
    std::string deviceSerial;
    std::string clientId;
    std::string codeVerifier;
    std::string codeChallenge;
    std::string loginUrl;
};

// Deterministic form, so tests can assert exact PKCE and URL output.
inline AuthChallenge make_auth_challenge_from(std::string_view deviceSerial, std::string_view codeVerifier) {
    AuthChallenge c;
    c.deviceSerial = std::string(deviceSerial);
    c.clientId = hex_encode(std::string(deviceSerial) + "#" + kDeviceType, false);
    c.codeVerifier = std::string(codeVerifier);
    auto digest = sha256(reinterpret_cast<const uint8_t*>(codeVerifier.data()), codeVerifier.size());
    c.codeChallenge = base64url_encode(digest.data(), digest.size());
    const std::pair<const char*, std::string> params[] = {
        {"openid.ns", "http://specs.openid.net/auth/2.0"},
        {"openid.claimed_id", "http://specs.openid.net/auth/2.0/identifier_select"},
        {"openid.identity", "http://specs.openid.net/auth/2.0/identifier_select"},
        {"openid.mode", "checkid_setup"},
        {"openid.oa2.scope", "device_auth_access"},
        {"openid.ns.oa2", "http://www.amazon.com/ap/ext/oauth/2"},
        {"openid.oa2.response_type", "code"},
        {"openid.oa2.code_challenge_method", "S256"},
        {"openid.oa2.client_id", "device:" + c.clientId},
        {"language", "en_US"},
        {"marketPlaceId", kMarketplaceId},
        {"openid.return_to", "https://www.amazon.com"},
        {"openid.pape.max_auth_age", "0"},
        {"openid.assoc_handle", kAssocHandle},
        {"pageId", kAssocHandle},
        {"openid.oa2.code_challenge", c.codeChallenge},
    };
    c.loginUrl = "https://www.amazon.com/ap/signin";
    char sep = '?';
    for (const auto& p : params) {
        c.loginUrl += sep;
        c.loginUrl += p.first;
        c.loginUrl += '=';
        c.loginUrl += url_encode(p.second);
        sep = '&';
    }
    return c;
}

// Random 16-byte serial (32 upper-case hex) and 32-byte verifier.  An empty
// result (empty serial) means no secure random source was available.
inline AuthChallenge make_auth_challenge() {
    uint8_t serial[16], verifier[32];
    if (!random_bytes(serial, sizeof serial) || !random_bytes(verifier, sizeof verifier)) return {};
    return make_auth_challenge_from(hex_encode(serial, sizeof serial, true), base64url_encode(verifier, sizeof verifier));
}

// Accepts the redirected URL (…?openid.oa2.authorization_code=…) or a bare code.
inline std::string extract_auth_code(std::string_view input) {
    std::string_view t = trim_input(input);
    if (t.empty()) return {};
    if (t.find('=') != std::string_view::npos || t.find('?') != std::string_view::npos)
        return std::string(trim_input(query_param(t, "openid.oa2.authorization_code")));
    for (char c : t) if (!is_alnum(c) && c != '-' && c != '_' && c != '.' && c != '~') return {};
    return std::string(t);
}

inline std::string hardware_hash(std::string_view deviceSerial) { return sha256_hex(deviceSerial, true); }

namespace detail {
inline HttpReq post_json(const char* url, std::string body) {
    HttpReq r;
    r.method = "POST";
    r.url = url;
    r.headers = {{"User-Agent", kUserAgent}};
    r.body = std::move(body);
    r.contentType = "application/json";
    return r;
}

inline std::string error_message(const JsonVal& j) {
    std::string m = j.get("response").get("error").get("message").as_str();
    if (m.empty()) m = j.get("error_description").as_str();
    if (m.empty()) m = j.get("message").as_str();
    return m;
}
}  // namespace detail

inline bool register_device(const HttpFn& http, const AuthChallenge& ch, std::string_view rawInput, StoreSession& out,
                            int64_t nowEpoch, std::string& err) {
    std::string code = extract_auth_code(rawInput);
    if (code.empty()) { err = "amazon: no authorization code found in the pasted text"; return false; }
    std::string body = "{\"auth_data\":{\"client_id\":" + json_str(ch.clientId) +
        ",\"authorization_code\":" + json_str(code) +
        ",\"code_verifier\":" + json_str(ch.codeVerifier) +
        ",\"code_algorithm\":\"SHA-256\",\"client_domain\":\"DeviceLegacy\"}" +
        ",\"registration_data\":{\"domain\":\"Device\",\"app_version\":" + json_str(kAppVersion) +
        ",\"device_type\":" + json_str(kDeviceType) +
        ",\"device_name\":\"%FIRST_NAME%'s Xbox\",\"os_version\":\"Windows 10\"" +
        ",\"device_serial\":" + json_str(ch.deviceSerial) +
        ",\"device_model\":\"Xbox\",\"app_name\":" + json_str(kAppName) +
        ",\"software_version\":\"1\"}" +
        ",\"requested_extensions\":[\"customer_info\",\"device_info\"]" +
        ",\"requested_token_type\":[\"bearer\",\"mac_dms\"]}";
    HttpResp r = http(detail::post_json(kRegisterUrl, std::move(body)));
    JsonVal j;
    if (!http_ok(r) || !json_parse(r.body, j)) { err = describe_http_error("amazon register", r); return false; }
    const JsonVal& ok = j.get("response").get("success");
    const JsonVal& bearer = ok.get("tokens").get("bearer");
    if (bearer.get("access_token").as_str().empty() || bearer.get("refresh_token").as_str().empty()) {
        std::string m = detail::error_message(j);
        err = "amazon register: " + (m.empty() ? std::string("no tokens in response") : m.substr(0, 160));
        return false;
    }
    StoreSession s;
    s.store = StoreKind::Amazon;
    s.accessToken = bearer.get("access_token").as_str();
    s.refreshToken = bearer.get("refresh_token").as_str();
    s.expiresAt = nowEpoch + bearer.get("expires_in").as_i64(0);
    const JsonVal& info = ok.get("extensions").get("customer_info");
    s.accountId = info.get("user_id").as_str();
    s.displayName = info.get("name").as_str();
    std::string extra = "{\"device_serial\":" + json_str(ch.deviceSerial) + ",\"client_id\":" + json_str(ch.clientId);
    const JsonVal& dms = ok.get("tokens").get("mac_dms");
    if (!dms.get("adp_token").as_str().empty()) extra += ",\"adp_token\":" + json_str(dms.get("adp_token").as_str());
    if (!dms.get("device_private_key").as_str().empty())
        extra += ",\"device_private_key\":" + json_str(dms.get("device_private_key").as_str());
    s.extraJson = extra + "}";
    out = std::move(s);
    return true;
}

// Amazon does not rotate the refresh token; only the access token changes.
inline bool refresh_session(const HttpFn& http, StoreSession& session, int64_t nowEpoch, std::string& err) {
    if (session.refreshToken.empty()) { err = "amazon: no refresh token"; return false; }
    std::string body = "{\"source_token\":" + json_str(session.refreshToken) +
        ",\"source_token_type\":\"refresh_token\",\"requested_token_type\":\"access_token\"" +
        ",\"app_name\":" + json_str(kAppName) + ",\"app_version\":" + json_str(kAppVersion) + "}";
    HttpReq req = detail::post_json(kTokenUrl, std::move(body));
    req.headers.emplace_back("x-amzn-identity-auth-domain", "api.amazon.com");
    HttpResp r = http(req);
    JsonVal j;
    if (!http_ok(r) || !json_parse(r.body, j) || j.get("access_token").as_str().empty()) {
        err = describe_http_error("amazon refresh", r);
        return false;
    }
    session.accessToken = j.get("access_token").as_str();
    session.expiresAt = nowEpoch + j.get("expires_in").as_i64(0);
    return true;
}

inline bool deregister_device(const HttpFn& http, const StoreSession& session, std::string& err) {
    HttpReq req = detail::post_json(kDeregisterUrl, "{\"requested_extensions\":[\"device_info\",\"customer_info\"]}");
    req.headers.emplace_back("Authorization", "Bearer " + session.accessToken);
    HttpResp r = http(req);
    if (!http_ok(r)) { err = describe_http_error("amazon deregister", r); return false; }
    return true;
}

inline bool fetch_library(const HttpFn& http, const StoreSession& session, std::vector<StoreGame>& out,
                          std::string& err) {
    if (session.accessToken.empty()) { err = "amazon: not signed in"; return false; }
    std::string serial;
    JsonVal extra;
    if (!session.extraJson.empty() && json_parse(session.extraJson, extra)) serial = extra.get("device_serial").as_str();
    if (serial.empty()) serial = session.accountId;
    const std::string hash = hardware_hash(serial);

    std::vector<StoreGame> games;
    std::string next;
    for (int page = 0; page < kMaxLibraryPages; ++page) {
        std::string body = "{\"Operation\":\"GetEntitlements\",\"clientId\":\"Sonic\",\"syncPoint\":null,\"nextToken\":" +
            (next.empty() ? std::string("null") : json_str(next)) +
            ",\"maxResults\":50,\"productIdFilter\":null,\"keyId\":" + json_str(kKeyId) +
            ",\"hardwareHash\":" + json_str(hash) + "}";
        HttpReq req = detail::post_json(kEntitlementsUrl, std::move(body));
        req.headers.emplace_back("X-Amz-Target", kEntitlementsTarget);
        req.headers.emplace_back("x-amzn-token", session.accessToken);
        req.headers.emplace_back("Content-Encoding", "amz-1.0");
        HttpResp r = http(req);
        JsonVal j;
        if (!http_ok(r) || !json_parse(r.body, j) || !j.is_obj()) { err = describe_http_error("amazon entitlements", r); return false; }
        const JsonVal& ents = j.get("entitlements");
        for (size_t i = 0; i < ents.size(); ++i) {
            const JsonVal& p = ents.at(i).get("product");
            StoreGame g;
            g.store = StoreKind::Amazon;
            g.id = p.get("id").as_str();
            g.title = p.get("title").as_str();
            if (g.id.empty() || g.title.empty()) continue;
            const JsonVal& pd = p.get("productDetail");
            const JsonVal& det = pd.get("details");
            g.developer = det.get("developer").as_str();
            g.coverUrl = pd.get("iconUrl").as_str();
            if (g.coverUrl.empty()) g.coverUrl = det.get("logoUrl").as_str();
            g.heroUrl = det.get("backgroundUrl1").as_str();
            games.push_back(std::move(g));
        }
        std::string token = j.get("nextToken").as_str();
        if (token.empty() || token == next) break;
        next = token;
    }
    finish_games(games);
    out = std::move(games);
    return true;
}

}  // namespace store::amazon
