// SPDX-License-Identifier: GPL-3.0-or-later
// Host test for the AUDCLNT_E_DEVICE_INVALIDATED recovery state machine.
#include "../wasapi_resilience.h"
#include <cstdio>

using namespace wasapi_resilience;

static int failures;
#define CHECK(cond) do { if (!(cond)) { std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); ++failures; } } while (0)

constexpr int32_t kOk = 0;
constexpr int32_t kFalse = 1;                               // S_FALSE is still success
constexpr int32_t kOutOfMemory = int32_t(0x8007000Eu);      // E_OUTOFMEMORY
constexpr int32_t kNotFound = int32_t(0x80070490u);         // HRESULT_FROM_WIN32(ERROR_NOT_FOUND)
constexpr int32_t kUnsupportedFormat = int32_t(0x88890008u);  // AUDCLNT_E_UNSUPPORTED_FORMAT
constexpr int32_t kServiceNotRunning = int32_t(0x88890010u);  // AUDCLNT_E_SERVICE_NOT_RUNNING
constexpr int32_t kXAudio2Invalidated = int32_t(0x88960004u); // not a WASAPI code

static const Step kSetup[] = {Step::Endpoint, Step::Activate, Step::GetMixFormat, Step::Initialize};

static void reach_ready(Recovery& r) {
    for (Step step : kSetup) {
        CHECK(r.next() == step);
        CHECK(r.report(step, kOk) == Action::Continue);
    }
    CHECK(r.ready());
}

static void happy_path() {
    Recovery r(3);
    CHECK(r.state() == State::Endpoint && !r.done() && r.error() == 0);
    reach_ready(r);
    CHECK(r.done() && !r.failed() && r.next() == Step::Render);
    CHECK(r.report(Step::Render, kOk) == Action::Continue);
    CHECK(r.report(Step::Render, kFalse) == Action::Continue);
    CHECK(r.ready() && r.reactivations() == 0 && r.error() == 0);
}

// One invalidation at each setup step goes back to Endpoint and recovers.
static void invalidation_at_each_setup_step() {
    for (unsigned at = 0; at < 4; ++at) {
        Recovery r(3);
        for (unsigned i = 0; i < at; ++i) CHECK(r.report(kSetup[i], kOk) == Action::Continue);
        CHECK(r.next() == kSetup[at]);
        CHECK(r.report(kSetup[at], kDeviceInvalidated) == Action::Reactivate);
        CHECK(r.state() == State::Endpoint && r.next() == Step::Endpoint);
        CHECK(r.consecutive() == 1 && r.reactivations() == 1 && r.error() == 0);
        CHECK(r.backoff_ms() == 10);
        reach_ready(r);
        CHECK(r.reactivations() == 1);
    }
}

// Invalidation while rendering rebuilds the client; a working Render call
// then resets the consecutive run but keeps the lifetime count.
static void invalidation_while_rendering() {
    Recovery r(2);
    reach_ready(r);
    CHECK(r.report(Step::Render, kOk) == Action::Continue);
    CHECK(r.report(Step::Render, kDeviceInvalidated) == Action::Reactivate);
    CHECK(r.state() == State::Endpoint && r.consecutive() == 1);
    reach_ready(r);
    CHECK(r.report(Step::Render, kDeviceInvalidated) == Action::Reactivate);
    CHECK(r.consecutive() == 2);
    reach_ready(r);
    CHECK(r.report(Step::Render, kOk) == Action::Continue);
    CHECK(r.consecutive() == 0 && r.reactivations() == 2);
    // The budget is available again after real progress.
    CHECK(r.report(Step::Render, kDeviceInvalidated) == Action::Reactivate);
    CHECK(r.consecutive() == 1 && r.reactivations() == 3);
}

// Reaching Ready is not progress: Initialize keeps succeeding but every
// Render is invalidated, so the run still hits the bound.
static void ready_without_render_is_not_progress() {
    Recovery r(2);
    for (unsigned i = 0; i < 2; ++i) {
        reach_ready(r);
        CHECK(r.report(Step::Render, kDeviceInvalidated) == Action::Reactivate);
    }
    reach_ready(r);
    CHECK(r.report(Step::Render, kDeviceInvalidated) == Action::Fail);
    CHECK(r.failed() && r.error() == kDeviceInvalidated && r.failed_step() == Step::Render);
}

// Persistent invalidation fails with the real HRESULT after the bound.
static void persistent_invalidation_is_fatal() {
    for (unsigned at = 0; at < 4; ++at) {
        Recovery r(3);
        unsigned reactivated = 0;
        for (;;) {
            for (unsigned i = 0; i < at; ++i) CHECK(r.report(kSetup[i], kOk) == Action::Continue);
            Action a = r.report(kSetup[at], kDeviceInvalidated);
            if (a == Action::Fail) break;
            CHECK(a == Action::Reactivate);
            ++reactivated;
            CHECK(reactivated <= 3);
            if (reactivated > 3) break;
        }
        CHECK(reactivated == 3 && r.reactivations() == 3);
        CHECK(r.failed() && r.done() && !r.ready());
        CHECK(r.error() == kDeviceInvalidated && r.failed_step() == kSetup[at]);
    }
}

// A zero budget means no retry at all.
static void zero_budget() {
    Recovery r(0);
    CHECK(r.report(Step::Endpoint, kOk) == Action::Continue);
    CHECK(r.report(Step::Activate, kDeviceInvalidated) == Action::Fail);
    CHECK(r.error() == kDeviceInvalidated && r.failed_step() == Step::Activate && r.reactivations() == 0);
}

// Non-transient failures are fatal at once and keep their own HRESULT.
static void non_transient_errors_are_fatal() {
    struct Case { Step step; int32_t hr; } cases[] = {
        {Step::Endpoint, kNotFound}, {Step::Activate, kOutOfMemory}, {Step::Activate, kPointer},
        {Step::GetMixFormat, kServiceNotRunning}, {Step::Initialize, kUnsupportedFormat},
        {Step::Initialize, kXAudio2Invalidated},
    };
    for (const Case& c : cases) {
        Recovery r(3);
        for (Step step : kSetup) {
            if (step == c.step) break;
            CHECK(r.report(step, kOk) == Action::Continue);
        }
        CHECK(r.report(c.step, c.hr) == Action::Fail);
        CHECK(r.failed() && r.error() == c.hr && r.failed_step() == c.step && r.reactivations() == 0);
    }
    Recovery render(3);
    reach_ready(render);
    CHECK(render.report(Step::Render, kOutOfMemory) == Action::Fail);
    CHECK(render.error() == kOutOfMemory && render.failed_step() == Step::Render);
}

// A transient failure that turns into a hard one keeps the hard HRESULT.
static void invalidation_then_hard_error() {
    Recovery r(3);
    CHECK(r.report(Step::Endpoint, kOk) == Action::Continue);
    CHECK(r.report(Step::Activate, kDeviceInvalidated) == Action::Reactivate);
    CHECK(r.report(Step::Endpoint, kNotFound) == Action::Fail);
    CHECK(r.error() == kNotFound && r.failed_step() == Step::Endpoint && r.reactivations() == 1);
}

// Failed is terminal: later reports change nothing.
static void failed_is_sticky() {
    Recovery r(3);
    CHECK(r.report(Step::Endpoint, kOutOfMemory) == Action::Fail);
    CHECK(r.report(Step::Endpoint, kOk) == Action::Fail);
    CHECK(r.report(Step::Activate, kDeviceInvalidated) == Action::Fail);
    CHECK(r.failed() && r.error() == kOutOfMemory && r.failed_step() == Step::Endpoint);
}

// Running steps out of order is a caller bug, reported as E_UNEXPECTED.
static void out_of_order_is_unexpected() {
    Recovery skip(3);
    CHECK(skip.report(Step::Initialize, kOk) == Action::Fail);
    CHECK(skip.error() == kUnexpected && skip.failed_step() == Step::Initialize);
    Recovery early(3);
    CHECK(early.report(Step::Endpoint, kOk) == Action::Continue);
    CHECK(early.report(Step::Render, kOk) == Action::Fail);
    CHECK(early.error() == kUnexpected);
    // An invalidation reported for the wrong step is not retried either.
    Recovery wrong(3);
    CHECK(wrong.report(Step::GetMixFormat, kDeviceInvalidated) == Action::Fail);
    CHECK(wrong.error() == kUnexpected && wrong.reactivations() == 0);
    Recovery again(3);
    reach_ready(again);
    CHECK(again.report(Step::Initialize, kOk) == Action::Fail);
    CHECK(again.error() == kUnexpected);
}

static void backoff_is_bounded() {
    Recovery r(8);
    const unsigned expected[] = {10, 20, 40, 80, 80, 80, 80, 80};
    for (unsigned want : expected) {
        CHECK(r.report(Step::Endpoint, kDeviceInvalidated) == Action::Reactivate);
        CHECK(r.backoff_ms() == want);
    }
    CHECK(r.report(Step::Endpoint, kDeviceInvalidated) == Action::Fail);
}

static void names() {
    CHECK(step_name(Step::Activate)[0] == 'A' && step_name(Step::GetMixFormat)[0] == 'G');
    CHECK(step_name(Step::Initialize)[0] == 'I' && step_name(Step::Render)[0] == 'R');
    CHECK(action_name(Action::Reactivate)[0] == 'r' && action_name(Action::Fail)[0] == 'f');
    CHECK(transient(kDeviceInvalidated) && !transient(kXAudio2Invalidated) && !transient(kOk));
    CHECK(hr_failed(kDeviceInvalidated) && !hr_failed(kFalse));
}

int main() {
    happy_path();
    invalidation_at_each_setup_step();
    invalidation_while_rendering();
    ready_without_render_is_not_progress();
    persistent_invalidation_is_fatal();
    zero_budget();
    non_transient_errors_are_fatal();
    invalidation_then_hard_error();
    failed_is_sticky();
    out_of_order_is_unexpected();
    backoff_is_bounded();
    names();
    if (failures) return 1;
    std::puts("PASS: WASAPI AUDCLNT_E_DEVICE_INVALIDATED bounded reactivation and fatal propagation");
}
