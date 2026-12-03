// SPDX-License-Identifier: GPL-3.0-or-later
// Bounded IAudioClient recovery for AUDCLNT_E_DEVICE_INVALIDATED.
//
// The Xbox WASAPI guidance says an audio client can be invalidated at any
// time, including while it is being activated or initialized. The fix is to
// drop the client and everything derived from it, then build it again from
// the endpoint. This header is the state machine for that loop. It has no
// Windows or CRT dependency so the host build can test every transition.
//
//   Endpoint -> Activate -> GetMixFormat -> Initialize -> Ready (Render calls)
//
// Invalidation at any step sends the machine back to Endpoint, at most
// max_reactivations times in a row. A successful Render call proves the
// rebuilt client works and resets that run. Any other failure is fatal and
// keeps the real HRESULT.
#pragma once
#include <stdint.h>

namespace wasapi_resilience {

// HRESULT values, kept as int32_t so the host test does not need windows.h.
constexpr int32_t kDeviceInvalidated = int32_t(0x88890004u);  // AUDCLNT_E_DEVICE_INVALIDATED
constexpr int32_t kUnexpected = int32_t(0x8000FFFFu);         // E_UNEXPECTED
constexpr int32_t kPointer = int32_t(0x80004003u);            // E_POINTER

enum class Step : uint8_t { Endpoint, Activate, GetMixFormat, Initialize, Render };
enum class State : uint8_t { Endpoint, Activate, GetMixFormat, Initialize, Ready, Failed };
enum class Action : uint8_t { Continue, Reactivate, Fail };

constexpr bool hr_failed(int32_t hr) { return hr < 0; }
constexpr bool transient(int32_t hr) { return hr == kDeviceInvalidated; }

inline const char* step_name(Step step) {
    switch (step) {
    case Step::Endpoint: return "Endpoint";
    case Step::Activate: return "Activate";
    case Step::GetMixFormat: return "GetMixFormat";
    case Step::Initialize: return "Initialize";
    case Step::Render: return "Render";
    }
    return "Unknown";
}

inline const char* action_name(Action action) {
    switch (action) {
    case Action::Continue: return "continue";
    case Action::Reactivate: return "reactivate";
    case Action::Fail: return "fail";
    }
    return "unknown";
}

class Recovery {
public:
    explicit constexpr Recovery(unsigned max_reactivations) : max_(max_reactivations) {}

    State state() const { return state_; }
    bool ready() const { return state_ == State::Ready; }
    bool done() const { return state_ == State::Ready || state_ == State::Failed; }
    bool failed() const { return state_ == State::Failed; }
    // The HRESULT that ended the session; 0 while it is still live.
    int32_t error() const { return error_; }
    Step failed_step() const { return failed_step_; }
    // Invalidations since the last successful Render call.
    unsigned consecutive() const { return consecutive_; }
    // Every reactivation this session took.
    unsigned reactivations() const { return total_; }
    unsigned max_reactivations() const { return max_; }

    // The step the caller should run next. Only valid while !failed()
    Step next() const {
        switch (state_) {
        case State::Activate: return Step::Activate;
        case State::GetMixFormat: return Step::GetMixFormat;
        case State::Initialize: return Step::Initialize;
        case State::Ready: return Step::Render;
        default: return Step::Endpoint;
        }
    }

    // Delay before the next attempt after a Reactivate: 10, 20, 40, then 80 ms.
    unsigned backoff_ms() const {
        unsigned shift = consecutive_ ? consecutive_ - 1 : 0;
        return shift >= 3 ? 80u : 10u << shift;
    }

    // Feed back the result of running `step`. On Reactivate the caller must
    // release the client, its mix format and the endpoint before going on.
    Action report(Step step, int32_t hr) {
        if (state_ == State::Failed) return Action::Fail;
        if (!expected(step)) return fail(step, kUnexpected);
        if (!hr_failed(hr)) {
            if (step == Step::Render) consecutive_ = 0;
            else state_ = State(uint8_t(state_) + 1);
            return Action::Continue;
        }
        if (!transient(hr) || consecutive_ >= max_) return fail(step, hr);
        ++consecutive_;
        ++total_;
        state_ = State::Endpoint;
        return Action::Reactivate;
    }

private:
    bool expected(Step step) const {
        return step == Step::Render ? state_ == State::Ready : uint8_t(step) == uint8_t(state_);
    }
    Action fail(Step step, int32_t hr) {
        state_ = State::Failed;
        error_ = hr;
        failed_step_ = step;
        return Action::Fail;
    }

    unsigned max_;
    unsigned consecutive_ = 0;
    unsigned total_ = 0;
    int32_t error_ = 0;
    State state_ = State::Endpoint;
    Step failed_step_ = Step::Endpoint;
};

}  // namespace wasapi_resilience
