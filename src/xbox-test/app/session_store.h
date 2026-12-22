// SPDX-License-Identifier: GPL-3.0-or-later
// Pure Steam auth/session wire codecs, token formatting, pending authcode
// slots, multi-store runtime state and non-Steam login flow state
// No Win32, WinRT or Winsock headers: main.cpp runs every I/O side effect
#pragma once

#include "account_flow.h"
#include "steam_wire.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace session_store {

// Steam IAuthenticationService QR & access-token wire helpers
inline std::string steam_api_url(const std::string& apiBase, const char* iface, const char* method) {
    return apiBase + iface + "/" + method + "/v1/";
}

inline std::string steam_protobuf_form(const std::string& urlEncodedBase64) {
    return "input_protobuf_encoded=" + urlEncodedBase64;
}

inline bool is_transient_http_error(int status) {
    return status == 0 || status >= 500;
}

struct QrSession {
    uint64_t clientId = 0;
    std::string requestId;
    std::string url;
    float interval = 5.0f;
};

inline std::string build_begin_qr_request(const char* deviceName = "Xbox Native") {
    std::string deviceDetails;
    pb_s(deviceDetails, 1, deviceName ? deviceName : "Xbox Native");
    pb_u(deviceDetails, 2, 1u);   // EAuthTokenPlatformType.SteamClient
    pb_u(deviceDetails, 3, 20u);  // EOSType.Win11
    pb_u(deviceDetails, 4, 1u);   // gaming_device_type
    std::string req;
    pb_s(req, 3, deviceDetails);
    return req;
}

inline bool parse_begin_qr_response(const std::string& body, QrSession& out) {
    const auto fields = pb_parse(body);
    const auto* clientId = pb_get(fields, 1);
    const auto* url = pb_get(fields, 2);
    const auto* requestId = pb_get(fields, 3);
    if (!clientId || !url || !requestId) return false;

    out.clientId = clientId->u;
    out.url = url->s;
    out.requestId = requestId->s;

    if (const auto* iv = pb_get(fields, 4)) {
        const uint32_t bits = static_cast<uint32_t>(iv->u);
        float parsedInterval = 0.0f;
        std::memcpy(&parsedInterval, &bits, sizeof(parsedInterval));
        if (account_flow::qr_interval_valid(parsedInterval)) {
            out.interval = parsedInterval;
        }
    }
    return true;
}

inline std::string build_poll_qr_request(uint64_t clientId, const std::string& requestId) {
    std::string req;
    pb_u(req, 1, clientId);
    pb_s(req, 2, requestId);
    return req;
}

enum class PollResult { wait, scanned, ok, fail };

struct PollOutcome {
    PollResult result = PollResult::wait;
    bool urlRotated = false;
};

inline PollOutcome parse_poll_qr_response(const std::string& body, QrSession& session,
                                          std::string& refresh, std::string& access) {
    PollOutcome out;
    const auto fields = pb_parse(body);
    if (const auto* nextClient = pb_get(fields, 1)) session.clientId = nextClient->u;
    if (const auto* nextUrl = pb_get(fields, 2)) {
        session.url = nextUrl->s;
        out.urlRotated = true;
    }

    const auto* rt = pb_get(fields, 3);
    const auto* at = pb_get(fields, 4);
    const auto* ri = pb_get(fields, 5);
    if (rt && !rt->s.empty()) {
        refresh = rt->s;
        if (at) access = at->s;
        out.result = PollResult::ok;
        return out;
    }
    out.result = (ri && ri->u != 0u) ? PollResult::scanned : PollResult::wait;
    return out;
}

inline std::string build_gen_access_request(const std::string& refresh, uint64_t steamid) {
    std::string req;
    pb_s(req, 1, refresh);
    pb_fixed64(req, 2, steamid);
    return req;
}

inline bool parse_gen_access_response(const std::string& body, std::string& access) {
    const auto fields = pb_parse(body);
    const auto* tok = pb_get(fields, 1);
    if (!tok || tok->s.empty()) return false;
    access = tok->s;
    return true;
}

// Token and store session file helpers
inline std::string format_token_pair(const std::string& refresh, const std::string& access) {
    return access.empty() ? refresh : refresh + "\n" + access;
}

inline bool is_other_store_index(int storeIndex) {
    return storeIndex >= 1 && storeIndex <= 3;
}

inline const char* store_session_filename(int storeIndex) {
    switch (storeIndex) {
    case 1: return "epic_session.json";
    case 2: return "gog_session.json";
    case 3: return "amazon_session.json";
    default: return "";
    }
}

inline bool needs_deregister_refresh(bool accessEmpty, int64_t expiresAt, int64_t nowEpoch,
                                     bool refreshEmpty, int64_t marginSec = 60) {
    return !accessEmpty && expiresAt > 0 && (expiresAt - nowEpoch) < marginSec && !refreshEmpty;
}

// Thread-safe pending authcode slots (indexed by StoreKind)
template <size_t N = 4>
struct PendingCodes {
    std::mutex m;
    std::array<std::string, N> slots;

    void put(size_t index, std::string code) {
        if (index >= N) return;
        std::lock_guard<std::mutex> lock(m);
        slots[index] = std::move(code);
    }

    bool take(size_t index, std::string& out) {
        if (index >= N) return false;
        std::lock_guard<std::mutex> lock(m);
        std::string& slot = slots[index];
        if (slot.empty()) return false;
        out = std::move(slot);
        slot.clear();
        return true;
    }
};

// Multi-store runtime state (Epic / GOG / Amazon) with generation guards
template <class Session>
struct StoreRuntime {
    mutable std::mutex m;
    Session session;
    std::string error;
    std::atomic<bool> signedIn{false};
    std::atomic<int> state{0};   // 0 signed out, 1 connecting / loading, 2 ready, 3 failed
    std::atomic<int> count{-1};  // games listed, -1 = none yet
    std::atomic<int> gen{0};     // bumped by sign-in and logout; retires in-flight work
    std::atomic<bool> busy{false};

    bool try_acquire_busy() { return !busy.exchange(true); }
    void release_busy() { busy.store(false); }
    int generation() const { return gen.load(); }

    Session copy_session() const {
        std::lock_guard<std::mutex> lock(m);
        return session;
    }

    std::string copy_error() const {
        std::lock_guard<std::mutex> lock(m);
        return error;
    }

    void copy_status_fields(std::string& displayName, std::string& errOut) const {
        std::lock_guard<std::mutex> lock(m);
        displayName = session.displayName;
        errOut = error;
    }

    // `expectedGen` is the login generation the caller works for: a refresh that finishes
    // after a logout or a new sign-in must not write its session back to disk (it would
    // bring the signed-out account back). Epic rotates the refresh token, so the new one
    // must be persisted unless the login ended meanwhile.
    template <class SaveFn>
    bool save_if_current(int expectedGen, const Session& updated, SaveFn&& saveFn) {
        std::lock_guard<std::mutex> lock(m);
        if (gen.load() != expectedGen) return false;
        saveFn(updated);
        return true;
    }

    template <class SaveFn>
    bool save_and_store_if_current(int expectedGen, const Session& updated, SaveFn&& saveFn) {
        std::lock_guard<std::mutex> lock(m);
        if (gen.load() != expectedGen) return false;
        session = updated;
        saveFn(updated);
        return true;
    }

    template <class SaveFn>
    int complete_signin(const Session& newSession, SaveFn&& saveFn) {
        std::lock_guard<std::mutex> lock(m);
        const int nextGen = ++gen;
        session = newSession;
        error.clear();
        signedIn.store(true);
        state.store(1);
        count.store(-1);
        saveFn(newSession);
        busy.store(true);   // supersedes a stale restore thread (its writes are already gen-guarded)
        return nextGen;
    }

    // One m hold (then caller callback lock inside onLogout): a library load that already passed
    // its generation check finishes first. Lock order is always m -> caller callback lock.
    template <class OnLogoutFn>
    Session logout(OnLogoutFn&& onLogout) {
        Session old;
        std::lock_guard<std::mutex> lock(m);
        old = std::move(session);
        session = Session{};
        error.clear();
        ++gen;
        signedIn.store(false);
        state.store(0);
        count.store(-1);
        onLogout();
        return old;
    }

    // Fetches the library with the stored session. One refresh-and-retry covers a token that
    // looked fresh but was refused. `expectedGen` retires the work on sign-in or logout.
    template <class GameList, class FetchFn, class RefreshFn, class SaveFn,
              class FormatErrFn, class CommitGamesFn, class LogFailFn, class LogOkFn>
    bool load_library(int expectedGen, FetchFn&& fetchFn, RefreshFn&& refreshFn,
                      SaveFn&& saveFn, FormatErrFn&& formatErrFn,
                      CommitGamesFn&& commitGamesFn, LogFailFn&& logFailFn,
                      LogOkFn&& logOkFn) {
        Session cur = copy_session();
        GameList games;
        std::string err;
        bool ok = fetchFn(cur, games, err);
        if (!ok && !cur.refreshToken.empty()) {
            std::string refreshErr;
            Session refreshed = cur;
            if (refreshFn(refreshed, refreshErr)) {
                if (!save_and_store_if_current(expectedGen, refreshed, saveFn)) return false;
                ok = fetchFn(refreshed, games, err);
            } else {
                err = refreshErr;
            }
        }

        // The generation check and every commit below share one m hold, so a logout (which
        // bumps the generation and drops the games under the same lock) cannot slip in
        // between. Lock order is always m -> caller callback lock.
        std::lock_guard<std::mutex> lock(m);
        if (gen.load() != expectedGen) return false;   // signed out or in again meanwhile: stale
        if (!ok) {
            logFailFn(err);
            error = formatErrFn(err);
            state.store(3);
            return false;
        }
        count.store(static_cast<int>(games.size()));
        commitGamesFn(games);
        error.clear();
        state.store(2);
        logOkFn(games.size());
        return true;
    }

    template <class LoadFn, class NowFn, class RefreshFn, class SaveFn,
              class FormatErrFn, class LoadLibFn, class LogFailFn, class LogOkFn>
    void restore(LoadFn&& loadFn, NowFn&& nowFn, RefreshFn&& refreshFn, SaveFn&& saveFn,
                 FormatErrFn&& formatErrFn, LoadLibFn&& loadLibFn,
                 LogFailFn&& logFailFn, LogOkFn&& logOkFn) {
        // Taken before any disk or network work: a sign-in or logout meanwhile retires this restore
        const int expectedGen = gen.load();
        Session loaded;
        if (!loadFn(loaded)) {
            std::lock_guard<std::mutex> lock(m);
            if (gen.load() == expectedGen) {
                state.store(0);
                signedIn.store(false);
            }
            return;
        }
        {
            std::lock_guard<std::mutex> lock(m);
            if (gen.load() != expectedGen) return;
            state.store(1);
        }

        std::string err;
        bool ready = true;
        // A token that is missing, expired or within five minutes of expiring is refreshed first
        if (account_flow::is_session_stale(loaded.accessToken.empty(), loaded.expiresAt, nowFn())) {
            if (loaded.refreshToken.empty()) {
                err = "no refresh token";
                ready = false;
            } else {
                ready = refreshFn(loaded, err);
                if (ready) save_if_current(expectedGen, loaded, saveFn);
            }
        }

        if (!ready) {
            logFailFn(err);
            std::lock_guard<std::mutex> lock(m);
            if (gen.load() != expectedGen) return;
            error = formatErrFn(err);
            signedIn.store(false);
            state.store(3);   // the file stays: an offline start can retry, a sign-in replaces it
            return;
        }
        {
            std::lock_guard<std::mutex> lock(m);
            if (gen.load() != expectedGen) return;
            session = loaded;
            error.clear();
            signedIn.store(true);
        }
        logOkFn();
        loadLibFn(expectedGen);
    }
};

// Shared QR sign-in screen state for non-Steam stores (Epic / GOG / Amazon)
struct StoreLoginSnapshot {
    std::string qrUrl;
    std::string status;
    std::string userCode;
    std::string altHint;
    double expiry = 0.0;
};

struct StoreLoginState {
    mutable std::mutex m;
    std::string qrUrl;
    std::string status;
    std::string userCode;
    std::string altHint;
    std::atomic<int> loginStore{0};       // 0 = Steam, 1..3 = Epic/GOG/Amazon
    std::atomic<bool> epicPairFallback{false};  // X on Epic: LAN pairing instead of the device code
    std::atomic<bool> refreshReq{false};        // A: a fresh code / retry
    std::atomic<int> loginGen{0};               // bumped by every start and cancel: retires the previous flow
    std::atomic<int> activeLogin{-1};           // the StoreKind a flow is waiting on, -1 none
    std::atomic<int> qrGen{0};
    std::atomic<double> expiry{0.0};            // now_s() the code expires at, 0 = no countdown

    int begin_other(int storeIndex) {
        const int nextGen = ++loginGen;
        loginStore.store(storeIndex);
        epicPairFallback.store(false);
        refreshReq.store(false);
        expiry.store(0.0);
        {
            std::lock_guard<std::mutex> lock(m);
            qrUrl.clear();
            status = "Starting the sign-in...";
            userCode.clear();
            altHint.clear();
        }
        ++qrGen;
        return nextGen;
    }

    void cancel() {
        ++loginGen;
        loginStore.store(0);
    }

    void set_status(const std::string& nextStatus) {
        std::lock_guard<std::mutex> lock(m);
        status = nextStatus;
    }

    void show(const std::string& qr, const std::string& st, const std::string& code,
              const std::string& hint, double exp) {
        {
            std::lock_guard<std::mutex> lock(m);
            qrUrl = qr;
            status = st;
            userCode = code;
            altHint = hint;
        }
        expiry.store(exp);
        ++qrGen;
    }

    StoreLoginSnapshot snapshot() const {
        StoreLoginSnapshot snap;
        {
            std::lock_guard<std::mutex> lock(m);
            snap.qrUrl = qrUrl;
            snap.status = status;
            snap.userCode = userCode;
            snap.altHint = altHint;
        }
        snap.expiry = expiry.load(std::memory_order_relaxed);
        return snap;
    }

    std::string copy_qr_url() const {
        std::lock_guard<std::mutex> lock(m);
        return qrUrl;
    }

    bool is_cancelled(int expectedGen, bool quitting, bool onLoginScreen) const {
        return quitting || expectedGen != loginGen.load() || !onLoginScreen;
    }

    // Runs onLeaveLogin() before resetting loginStore so the UI never draws an
    // S_LOGIN frame with loginStore reset to Steam; returns true when visible
    template <class LeaveLoginFn>
    bool finish(int expectedGen, bool done, bool onLoginScreen, LeaveLoginFn&& onLeaveLogin) {
        activeLogin.store(-1);
        const bool current = expectedGen == loginGen.load();
        const bool visible = done && current && onLoginScreen;
        if (visible) onLeaveLogin();
        if (expectedGen == loginGen.load()) loginStore.store(0);
        return visible;
    }
};

}  // namespace session_store
