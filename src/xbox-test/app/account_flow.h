// SPDX-License-Identifier: GPL-3.0-or-later
// Pure account-popup, authcode, login-screen, QR and session-staleness rules
// No Win32, WinRT or Winsock headers: main.cpp runs every side effect
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace account_flow {

constexpr int kMaxRestoreAttempts = 3;
constexpr double kQrRefreshSeconds = 270.0;
constexpr int64_t kDefaultRefreshMarginSec = 300;

// Refresh a token when access is empty or expires within marginSec
inline bool is_session_stale(bool accessTokenEmpty, int64_t expiresAt, int64_t nowEpoch,
                             int64_t marginSec = kDefaultRefreshMarginSec) {
    return accessTokenEmpty || (expiresAt > 0 && expiresAt - nowEpoch < marginSec);
}

// EResult 84 (RateLimitExceeded) backs off longer than transient errors
inline int restore_retry_ticks(int eresult) {
    return eresult == 84 ? 600 : 200;
}

inline bool qr_interval_valid(float intervalSec) {
    return intervalSec >= 1.0f && intervalSec <= 30.0f;
}

inline bool qr_expired(double nowSec, double startSec, double limitSec = kQrRefreshSeconds) {
    return (nowSec - startSec) > limitSec;
}

// Steam's finished library load never closes another store's open QR screen
inline bool steam_show_library_allowed(int screen, int loginScreen, bool steamLoginFlow) {
    return !(screen == loginScreen && !steamLoginFlow);
}

// Trim ASCII whitespace and surrounding quotes, matching store::trim_input
inline std::string trim_code_input(const std::string& input) {
    size_t lo = 0;
    size_t hi = input.size();
    auto is_ws = [](unsigned char c) {
        return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\v' || c == '\f';
    };
    auto is_q = [](char c) { return c == '"' || c == '\'' || c == '`'; };
    for (;;) {
        const size_t startLo = lo;
        const size_t startHi = hi;
        while (lo < hi && is_ws(static_cast<unsigned char>(input[lo]))) ++lo;
        while (hi > lo && is_ws(static_cast<unsigned char>(input[hi - 1]))) --hi;
        while (lo < hi && is_q(input[lo])) ++lo;
        while (hi > lo && is_q(input[hi - 1])) --hi;
        while (lo < hi && is_ws(static_cast<unsigned char>(input[lo]))) ++lo;
        while (hi > lo && is_ws(static_cast<unsigned char>(input[hi - 1]))) --hi;
        if (lo == startLo && hi == startHi) break;
    }
    return input.substr(lo, hi - lo);
}

enum class AuthcodeStatus { ok, bad_store, empty_code };

struct AuthcodeArg {
    AuthcodeStatus status = AuthcodeStatus::bad_store;
    std::string storeId;
    std::string code;
};

inline AuthcodeArg parse_authcode_arg(const std::string& arg) {
    AuthcodeArg out;
    const size_t sp = arg.find(' ');
    if (sp == std::string::npos) return out;
    const std::string id = arg.substr(0, sp);
    if (id != "epic" && id != "gog" && id != "amazon") return out;
    out.storeId = id;
    out.code = trim_code_input(arg.substr(sp + 1));
    out.status = out.code.empty() ? AuthcodeStatus::empty_code : AuthcodeStatus::ok;
    return out;
}

// Account popup row actions decoupled from ui_nav headers
enum class AccountTarget { info, cancel, steam, other_store };

enum class AccountOutcome {
    info_only,
    cancel,
    steam_sign_in,
    steam_sign_out,
    store_sign_in,
    store_sign_out,
    store_connecting,
};

inline AccountOutcome resolve_account_click(AccountTarget target, bool steamSignedIn,
                                            bool storeSignedIn, bool storeAvailable) {
    switch (target) {
    case AccountTarget::cancel:
        return AccountOutcome::cancel;
    case AccountTarget::steam:
        return steamSignedIn ? AccountOutcome::steam_sign_out : AccountOutcome::steam_sign_in;
    case AccountTarget::other_store:
        if (storeSignedIn) return AccountOutcome::store_sign_out;
        return storeAvailable ? AccountOutcome::store_sign_in : AccountOutcome::store_connecting;
    default:
        return AccountOutcome::info_only;
    }
}

enum class LoginKeyAction { none, back, epic_toggle_pair, refresh };

inline LoginKeyAction login_key_action(bool otherStore, bool isEpic,
                                       bool pressA, bool pressB, bool pressX) {
    if (pressB) return LoginKeyAction::back;
    if (otherStore && isEpic && pressX) return LoginKeyAction::epic_toggle_pair;
    if (pressA || pressX) return LoginKeyAction::refresh;
    return LoginKeyAction::none;
}

// Shared two-button Cancel-default confirmation sheet (Delete and Log out)
enum class ConfirmKind { none, toggle, cancel, confirm };

struct ConfirmStep {
    ConfirmKind kind = ConfirmKind::none;
    bool nextYes = false;
};

inline ConfirmStep step_confirm_sheet(bool leftOrRight, bool pressA, bool pressB, bool yes) {
    if (leftOrRight) return {ConfirmKind::toggle, !yes};
    if (pressA) return {yes ? ConfirmKind::confirm : ConfirmKind::cancel, yes};
    if (pressB) return {ConfirmKind::cancel, yes};
    return {ConfirmKind::none, yes};
}

// Updated dl_<appid>.done marker body written after moving a game to another root
inline std::string move_marker_text(uint32_t appid, const std::string& dstRoot,
                                    const std::string& dir, uint64_t bytes) {
    return "app " + std::to_string(appid) +
           (dstRoot.empty() ? std::string() : " root " + dstRoot) +
           " installdir " + dir + "\nbytes " + std::to_string(bytes) + "\n";
}

}  // namespace account_flow
