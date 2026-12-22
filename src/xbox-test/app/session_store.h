// SPDX-License-Identifier: GPL-3.0-or-later
// Pure Steam auth/session wire codecs, token formatting, pending authcode
// slots, multi-store runtime state and non-Steam login flow state
// No Win32, WinRT or Winsock headers: main.cpp runs every I/O side effect
#pragma once

#include "account_flow.h"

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

// Minimal -Wconversion-clean protobuf codec matching steam_wire.h wire layout
namespace pb {

inline void varint(std::string& out, uint64_t value) {
    while (value >= 0x80u) {
        out.push_back(static_cast<char>((value & 0x7Fu) | 0x80u));
        value >>= 7;
    }
    out.push_back(static_cast<char>(value));
}

inline void u(std::string& out, int field, uint64_t value) {
    varint(out, static_cast<uint64_t>(field) << 3);
    varint(out, value);
}

inline void s(std::string& out, int field, const std::string& value) {
    varint(out, (static_cast<uint64_t>(field) << 3) | 2u);
    varint(out, static_cast<uint64_t>(value.size()));
    out.append(value);
}

inline void fixed64(std::string& out, int field, uint64_t value) {
    varint(out, (static_cast<uint64_t>(field) << 3) | 1u);
    for (int i = 0; i < 8; ++i) {
        out.push_back(static_cast<char>((value >> (8 * i)) & 0xFFu));
    }
}

struct Field {
    int f = 0;
    int wt = 0;
    uint64_t u = 0;
    std::string s;
};

inline std::vector<Field> parse(const std::string& data) {
    std::vector<Field> out;
    size_t i = 0;
    auto read_varint = [&](uint64_t& value) -> bool {
        value = 0;
        unsigned shift = 0;
        while (i < data.size()) {
            if (shift >= 64u) return false;
            const uint8_t b = static_cast<uint8_t>(data[i++]);
            value |= static_cast<uint64_t>(b & 0x7Fu) << shift;
            if ((b & 0x80u) == 0u) return true;
            shift += 7u;
        }
        return false;
    };

    while (i < data.size()) {
        uint64_t tag = 0;
        if (!read_varint(tag)) break;
        Field field;
        field.f = static_cast<int>(tag >> 3);
        field.wt = static_cast<int>(tag & 7u);
        if (field.wt == 0) {
            if (!read_varint(field.u)) break;
        } else if (field.wt == 2) {
            uint64_t len = 0;
            if (!read_varint(len) || len > data.size() - i) break;
            field.s.assign(data, i, static_cast<size_t>(len));
            i += static_cast<size_t>(len);
        } else if (field.wt == 1) {
            if (data.size() - i < 8u) break;
            std::memcpy(&field.u, data.data() + i, 8u);
            i += 8u;
        } else if (field.wt == 5) {
            if (data.size() - i < 4u) break;
            uint32_t v = 0;
            std::memcpy(&v, data.data() + i, 4u);
            field.u = v;
            i += 4u;
        } else {
            break;
        }
        out.push_back(std::move(field));
    }
    return out;
}

inline const Field* get(const std::vector<Field>& fields, int fieldNumber) {
    for (const auto& f : fields) {
        if (f.f == fieldNumber) return &f;
    }
    return nullptr;
}

}  // namespace pb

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
    pb::s(deviceDetails, 1, deviceName ? deviceName : "Xbox Native");
    pb::u(deviceDetails, 2, 1u);   // EAuthTokenPlatformType.SteamClient
    pb::u(deviceDetails, 3, 20u);  // EOSType.Win11
    pb::u(deviceDetails, 4, 1u);   // gaming_device_type
    std::string req;
    pb::s(req, 3, deviceDetails);
    return req;
}

inline bool parse_begin_qr_response(const std::string& body, QrSession& out) {
    const auto fields = pb::parse(body);
    const auto* clientId = pb::get(fields, 1);
    const auto* url = pb::get(fields, 2);
    const auto* requestId = pb::get(fields, 3);
    if (!clientId || !url || !requestId) return false;

    out.clientId = clientId->u;
    out.url = url->s;
    out.requestId = requestId->s;

    if (const auto* iv = pb::get(fields, 4)) {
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
    pb::u(req, 1, clientId);
    pb::s(req, 2, requestId);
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
    const auto fields = pb::parse(body);
    if (const auto* nextClient = pb::get(fields, 1)) session.clientId = nextClient->u;
    if (const auto* nextUrl = pb::get(fields, 2)) {
        session.url = nextUrl->s;
        out.urlRotated = true;
    }

    const auto* rt = pb::get(fields, 3);
    const auto* at = pb::get(fields, 4);
    const auto* ri = pb::get(fields, 5);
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
    pb::s(req, 1, refresh);
    pb::fixed64(req, 2, steamid);
    return req;
}

inline bool parse_gen_access_response(const std::string& body, std::string& access) {
    const auto fields = pb::parse(body);
    const auto* tok = pb::get(fields, 1);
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
        busy.store(true);
        return nextGen;
    }

    // Clears state and invokes onLogout under m to preserve lock ordering (r.m -> g_gm)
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

        // Generation check and commit share one mutex hold (lock order r.m -> g_gm)
        std::lock_guard<std::mutex> lock(m);
        if (gen.load() != expectedGen) return false;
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
            state.store(3);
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
    std::atomic<bool> epicPairFallback{false};
    std::atomic<bool> refreshReq{false};
    std::atomic<int> loginGen{0};
    std::atomic<int> activeLogin{-1};
    std::atomic<int> qrGen{0};
    std::atomic<double> expiry{0.0};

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

    // Returns true when the caller should switch the UI back to the library tab
    bool finish(int expectedGen, bool done, bool onLoginScreen) {
        activeLogin.store(-1);
        const bool current = expectedGen == loginGen.load();
        if (done) {
            if (current) loginStore.store(0);
            return current && onLoginScreen;
        }
        if (current) loginStore.store(0);
        return false;
    }
};

}  // namespace session_store
